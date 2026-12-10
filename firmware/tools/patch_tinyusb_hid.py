"""Build the reviewed TinyUSB HID class with application-controlled OUT flow."""
import argparse
import hashlib
from pathlib import Path

from patch_tinyusb import replace_once


EXPECTED_SHA256 = "a168e91cac81135905a52eb7da2a2b113134afb5b32ac04307de486146696132"
EXPECTED_USBD_SHA256 = "38de54351d81878e6543f2b022d0c39f45d28c8f0888491796398dec45e727be"


def patch_control_length(source):
    if hashlib.sha256(source.encode()).hexdigest() != EXPECTED_USBD_SHA256:
        raise ValueError("Review the upstream TinyUSB control-transfer state before applying this overlay")
    source = replace_once(source, """  uint16_t total_xferred;
  usbd_control_xfer_cb_t complete_cb;""", """  uint16_t total_xferred;
  bool data_valid;
  usbd_control_xfer_cb_t complete_cb;""")
    source = replace_once(source, """  ctrl_xfer->buffer = (uint8_t*) buffer;
  ctrl_xfer->data_len = tu_min16(len, ctrl_xfer->request.wLength);""", """  ctrl_xfer->buffer = (uint8_t*) buffer;
  ctrl_xfer->data_len = tu_min16(len, ctrl_xfer->request.wLength);
  ctrl_xfer->data_valid = true;""")
    source = replace_once(source, """  // Data stage progress
  if (ctrl_xfer->request.bmRequestType_bit.direction == TUSB_DIR_OUT) {
    TU_VERIFY(ctrl_xfer->buffer);""", """  // Data stage progress
  if (ctrl_xfer->request.bmRequestType_bit.direction == TUSB_DIR_OUT) {
    TU_VERIFY(ctrl_xfer->buffer);
    uint16_t remaining = ctrl_xfer->data_len - ctrl_xfer->total_xferred;
    if (result != XFER_RESULT_SUCCESS || xferred_bytes > remaining)
    {
      ctrl_xfer->data_valid = false;
    }""")
    return replace_once(source, "// Callback when a transaction completes on the DATA stage or Status stage of EP0",
                        """/* Read by the HID class from its CONTROL_STAGE_DATA callback. */
bool aqm_tud_control_data_complete(uint16_t expected);
bool aqm_tud_control_data_complete(uint16_t expected)
{
    return _usbd_dev.ctrl_xfer.data_valid && _usbd_dev.ctrl_xfer.total_xferred == expected;
}

// Callback when a transaction completes on the DATA stage or Status stage of EP0""")


def patch_source(source):
    if hashlib.sha256(source.encode()).hexdigest() != EXPECTED_SHA256:
        raise ValueError("Review the upstream TinyUSB HID class before applying this overlay")
    source = replace_once(source, '#include "hid_device.h"', """#include "class/hid/hid_device.h"

extern bool aqm_hid_out_ready(uint8_t instance);
extern bool aqm_hid_receive(uint8_t instance, uint8_t id, hid_report_type_t type,
                            uint8_t const *data, uint16_t length, bool interrupt_out);
extern void aqm_hid_bus_reset(void);
extern bool aqm_tud_control_data_complete(uint16_t expected);
void aqm_hid_rearm_out(void *unused);""")
    source = replace_once(source, "void hidd_reset(uint8_t rhport) {", """/* Only run in the TinyUSB task. The worker requests this via usbd_defer_func. */
static bool arm_out(uint8_t rhport, uint8_t instance)
{
    uint8_t endpoint = _hidd_itf[instance].ep_out;
    if (endpoint == 0)
    {
        return true;
    }
    bool busy = usbd_edpt_busy(rhport, endpoint);
    if (busy)
    {
        return true;
    }
    bool ready = aqm_hid_out_ready(instance);
    if (!ready)
    {
        return true;
    }
    bool queued = usbd_edpt_xfer(rhport, endpoint, _hidd_epbuf[instance].epout,
                                CFG_TUD_HID_EP_BUFSIZE, false);
    return queued;
}

void aqm_hid_rearm_out(void *unused)
{
    (void)unused;
    for (uint8_t instance = 0; instance < CFG_TUD_HID; instance++)
    {
        bool queued = arm_out(0, instance);
        TU_ASSERT(queued,);
    }
}

void hidd_reset(uint8_t rhport) {""")
    source = replace_once(source, "  tu_memclr(_hidd_itf, sizeof(_hidd_itf));", """  if (_hidd_itf[0].ep_in != 0)
  {
    aqm_hid_bus_reset();
  }
  tu_memclr(_hidd_itf, sizeof(_hidd_itf));""")
    source = replace_once(source, "  hidd_epbuf_t *p_epbuf = &_hidd_epbuf[hid_id];\n", "")
    source = replace_once(source, """  if (p_hid->ep_out) {
    TU_ASSERT(usbd_edpt_xfer(rhport, p_hid->ep_out, p_epbuf->epout, CFG_TUD_HID_EP_BUFSIZE, false), drv_len);
  }""", """  bool queued = arm_out(rhport, hid_id);
  TU_ASSERT(queued, drv_len);""")
    source = replace_once(source, """      case HID_REQ_CONTROL_SET_REPORT:
        if (stage == CONTROL_STAGE_SETUP) {
          TU_VERIFY(request->wLength <= CFG_TUD_HID_EP_BUFSIZE);
          tud_control_xfer(rhport, request, p_epbuf->ctrl, request->wLength);
        } else if (stage == CONTROL_STAGE_ACK) {
          uint8_t const report_type = tu_u16_high(request->wValue);
          uint8_t const report_id = tu_u16_low(request->wValue);

          uint8_t const* report_buf = p_epbuf->ctrl;
          uint16_t report_len = tu_min16(request->wLength, CFG_TUD_HID_EP_BUFSIZE);

          // If host request a specific Report ID, extract report ID in buffer before invoking callback
          if ((report_id != HID_REPORT_TYPE_INVALID) && (report_len > 1) && (report_id == report_buf[0])) {
            report_buf++;
            report_len--;
          }

          tud_hid_set_report_cb(hid_itf, report_id, (hid_report_type_t) report_type, report_buf, report_len);
        }
        break;""", """      case HID_REQ_CONTROL_SET_REPORT:
        if (stage == CONTROL_STAGE_SETUP)
        {
          uint8_t report_type = tu_u16_high(request->wValue);
          uint8_t report_id = tu_u16_low(request->wValue);
          TU_VERIFY(request->bmRequestType_bit.direction == TUSB_DIR_OUT);
          TU_VERIFY(request->wLength == 64 && request->wLength <= sizeof(p_epbuf->ctrl));
          TU_VERIFY(report_type == HID_REPORT_TYPE_OUTPUT && report_id == 0);
          bool started = tud_control_xfer(rhport, request, p_epbuf->ctrl, request->wLength);
          TU_VERIFY(started);
        }
        else if (stage == CONTROL_STAGE_DATA)
        {
          bool complete = aqm_tud_control_data_complete(request->wLength);
          TU_VERIFY(complete);
          bool accepted = aqm_hid_receive(hid_itf, 0, HID_REPORT_TYPE_OUTPUT,
                                          p_epbuf->ctrl, request->wLength, false);
          TU_VERIFY(accepted);
        }
        break;""")
    source = replace_once(source,
        "      tud_hid_set_report_cb(instance, 0, HID_REPORT_TYPE_OUTPUT, p_epbuf->epout, (uint16_t)xferred_bytes);",
        """      bool accepted = aqm_hid_receive(instance, 0, HID_REPORT_TYPE_OUTPUT,
                                      p_epbuf->epout, (uint16_t)xferred_bytes, true);
      TU_ASSERT(accepted);""")
    return replace_once(source,
        "    TU_ASSERT(usbd_edpt_xfer(rhport, p_hid->ep_out, p_epbuf->epout, CFG_TUD_HID_EP_BUFSIZE, false));",
        """    bool queued = arm_out(rhport, instance);
    TU_ASSERT(queued);""")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--control-length", action="store_true")
    args = parser.parse_args()
    if args.source.resolve() == args.output.resolve():
        parser.error("Overlay must not overwrite upstream")
    patch = patch_control_length if args.control_length else patch_source
    result = patch(args.source.read_text(encoding="utf-8"))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    if not args.output.exists() or args.output.read_text(encoding="utf-8") != result:
        args.output.write_text(result, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
