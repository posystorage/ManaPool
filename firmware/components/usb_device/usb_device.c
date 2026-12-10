#include "usb_device.h"
#include "board.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_pm.h"
#include "esp_private/usb_phy.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_sig_map.h"
#include "tinyusb.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_default_config.h"
#include "usb_hid.h"
#include "usb_sleep_policy.h"
#include "device/dcd.h"
#include "ui_events.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "usb_device";
static atomic_bool s_running, s_connected;
static usb_phy_handle_t s_phy;
static bool s_phy_vbus;
static esp_pm_lock_handle_t s_usb_clock;
static atomic_bool s_usb_clock_held, s_host_seen;
static usb_sleep_policy_t s_sleep_policy;
static SemaphoreHandle_t s_lifecycle;
static SemaphoreHandle_t s_vbus_wake;
static bool s_monitor_started;
static char s_serial[24];
static const char *s_strings[] = {"\x09\x04",     "ManaPool",
                                  "ManaPool",   s_serial,
                                  "Debug output", "Account management"};
/* Development VID/PID only. Production hardware needs its own assigned
 * identity. */
static const tusb_desc_device_t s_device_descriptor = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = 64,
    .idVendor = 0x303a,
    .idProduct = 0x4004,
    .bcdDevice = 0x0600,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1};
static const uint8_t s_config_descriptor[] = {
    TUD_CONFIG_DESCRIPTOR(1, 3, 0,
                          TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN +
                              TUD_HID_INOUT_DESC_LEN,
                          TUSB_DESC_CONFIG_ATT_SELF_POWERED, 100),
    TUD_CDC_DESCRIPTOR(0, 4, 0x81, 8, 0x02, 0x82, 64),
    TUD_HID_INOUT_DESCRIPTOR(2, 5, HID_ITF_PROTOCOL_NONE,
                             sizeof(aqm_hid_descriptor), 0x03, 0x83, 64, 1),
};
static void phy_vbus(bool present)
{
  if (present && !s_phy_vbus)
  {
    esp_err_t acquired = esp_pm_lock_acquire(s_usb_clock);
    ESP_ERROR_CHECK(acquired);
    atomic_store(&s_host_seen, false);
    atomic_store(&s_usb_clock_held, true);
  }
  gpio_ll_set_input_signal_matrix_source(
      GPIO_LL_GET_HW(0), USB_SRP_BVALID_IN_IDX,
      present ? GPIO_MATRIX_CONST_ONE_INPUT : GPIO_MATRIX_CONST_ZERO_INPUT,
      false);
  if (!present && s_phy_vbus)
  {
    esp_err_t released = esp_pm_lock_release(s_usb_clock);
    ESP_ERROR_CHECK(released);
    atomic_store(&s_usb_clock_held, false);
  }
  s_phy_vbus = present;
}

/* TinyUSB invokes this hook as soon as reset completes, ahead of enumeration.
 * Keep the FS clock even if the host is slow to configure the composite device. */
void IRAM_ATTR tud_event_hook_cb(uint8_t rhport, uint32_t event_id, bool in_isr)
{
  (void)rhport;
  (void)in_isr;
  if (event_id == DCD_EVENT_BUS_RESET || event_id == DCD_EVENT_SETUP_RECEIVED)
  {
    atomic_store_explicit(&s_host_seen, true, memory_order_relaxed);
  }
}

bool usb_device_light_sleep_blocked(void)
{
  bool held = atomic_load(&s_usb_clock_held);
  return held;
}
enum { USB_VBUS_LOSS_GRACE_US = 100000 };

static bool vbus_attachment_requested(bool attached, bool fresh, bool present,
                                      int64_t now, int64_t valid_through_us)
{
  if (fresh)
  {
    return present;
  }
  /* Keep the existing grace for a transient ADC stall after the strict
   * freshness window. A fresh low reading always detaches immediately. */
  return attached && valid_through_us > 0 && now < valid_through_us + USB_VBUS_LOSS_GRACE_US;
}

static void wake_vbus_monitor(void)
{
  if (s_vbus_wake)
  {
    BaseType_t posted = xSemaphoreGive(s_vbus_wake);
    (void)posted;
  }
}

static void vbus_monitor(void *arg)
{
  (void)arg;
  for (;;)
  {
    TickType_t delay = portMAX_DELAY;
    bool changed = false;
    BaseType_t locked = xSemaphoreTake(s_lifecycle, portMAX_DELAY);
    if (locked == pdTRUE)
    {
      bool running = atomic_load(&s_running);
      bool attach = false;
      if (s_phy && running)
      {
        bool present;
        int64_t valid_through_us;
        bool fresh = board_vbus_read_state(&present, &valid_through_us);
        int64_t now = esp_timer_get_time();
        bool powered = vbus_attachment_requested(s_sleep_policy.powered, fresh, present,
                                                 now, valid_through_us);
        bool standby = board_online_standby();
        bool host_seen = atomic_load(&s_host_seen);
        usb_sleep_policy_update(&s_sleep_policy, powered, standby, host_seen, now);
        board_set_usb_probe_parked(s_sleep_policy.parked);
        /* An older reading can maintain an existing attachment within grace,
         * but must never be used to assert BVALID for a new attachment. */
        attach = powered && !s_sleep_policy.parked && (fresh || s_phy_vbus);
        if (powered)
        {
          /* The ADC sends edges; this watchdog also covers a stopped producer. */
          int64_t remaining_us = valid_through_us + USB_VBUS_LOSS_GRACE_US - now;
          if (!attach && !s_sleep_policy.parked)
          {
            remaining_us = 2000;
          }
          else if (s_sleep_policy.parked)
          {
            /* The PHY is disconnected. Wait for ADC edges or the next host probe. */
            remaining_us = s_sleep_policy.next_change_us - now;
          }
          TickType_t ticks = pdMS_TO_TICKS((remaining_us + 999) / 1000);
          delay = ticks ? ticks : 1;
        }
        else if (!fresh && present)
        {
          /* The ADC task itself may have stalled. Its first recovered sample
           * can still say "present", which would not generate an edge. */
          delay = pdMS_TO_TICKS(50);
        }
      }
      if (s_phy && attach != s_phy_vbus)
      {
        phy_vbus(attach);
        changed = true;
      }
      xSemaphoreGive(s_lifecycle);
    }
    if (changed)
    {
      ui_events_post(UI_EVENT_DATA);
    }
    BaseType_t signaled = xSemaphoreTake(s_vbus_wake, delay);
    (void)signaled;
  }
}
static void usb_event_cb(tinyusb_event_t *event, void *arg)
{
  (void)arg;
  bool attached = event->id == TINYUSB_EVENT_ATTACHED;
  bool prior = atomic_exchange(&s_connected, attached);
  if (attached)
  {
    usb_hid_mounted();
  }
  else
  {
    usb_hid_disconnected();
  }
  if (prior != attached)
  {
    ui_events_post(UI_EVENT_DATA);
  }
}
/* Output-only debug interface. All received bytes are discarded without
 * logging/echo. */
static void cdc_rx_cb(int itf, cdcacm_event_t *event) {
  if (event->type != CDC_EVENT_RX)
    return;
  uint8_t bytes[64];
  size_t n;
  do {
    n = 0;
    if (tinyusb_cdcacm_read(itf, bytes, sizeof(bytes), &n) != ESP_OK)
      break;
  } while (n);
}
void usb_device_debug_write(const char *text) {
  if (!s_lifecycle || xSemaphoreTake(s_lifecycle, 0) != pdTRUE)
    return;
  if (atomic_load(&s_running) && atomic_load(&s_connected)) {
    size_t n = strlen(text);
    if (n > 256)
      n = 256;
    tinyusb_cdcacm_write_queue(TINYUSB_CDC_ACM_0, (const uint8_t *)text, n);
    (void)tinyusb_cdcacm_write_flush(TINYUSB_CDC_ACM_0, 0);
  }
  xSemaphoreGive(s_lifecycle);
}
static esp_err_t start_device(void) {
  if (atomic_load(&s_running))
    return ESP_OK;
  if (s_phy)
    return ESP_ERR_INVALID_STATE;
  if (!s_usb_clock)
  {
    /* On ESP32-S3 this also excludes Light-sleep; keep the APB at its transfer
     * clock throughout enumeration, HID/CDC reception and host suspend. */
    esp_err_t created = esp_pm_lock_create(ESP_PM_APB_FREQ_MAX, 0, "usb_data", &s_usb_clock);
    if (created != ESP_OK)
    {
      return created;
    }
  }
  s_sleep_policy = (usb_sleep_policy_t){0};
  board_set_usb_probe_parked(false);
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  snprintf(s_serial, sizeof(s_serial), "AQM-%02X%02X%02X%02X%02X%02X", mac[0],
           mac[1], mac[2], mac[3], mac[4], mac[5]);
  const usb_phy_config_t phy_cfg = {.controller = USB_PHY_CTRL_OTG,
                                    .target = USB_PHY_TARGET_INT,
                                    .otg_mode = USB_OTG_MODE_DEVICE,
                                    .otg_speed = USB_PHY_SPEED_FULL};
  esp_err_t ret = usb_new_phy(&phy_cfg, &s_phy);
  if (ret != ESP_OK)
    return ret;
  phy_vbus(false);
  tinyusb_config_t cfg = TINYUSB_DEFAULT_CONFIG();
  cfg.phy.skip_setup = true;
  cfg.phy.self_powered = true;
  cfg.phy.vbus_monitor_io = -1;
  cfg.event_cb = usb_event_cb;
  cfg.descriptor.device = &s_device_descriptor;
  cfg.descriptor.string = s_strings;
  cfg.descriptor.string_count = 6;
  cfg.descriptor.full_speed_config = s_config_descriptor;
  ret = tinyusb_driver_install(&cfg);
  if (ret != ESP_OK)
    goto fail_phy;
  const tinyusb_config_cdcacm_t cdc = {.cdc_port = TINYUSB_CDC_ACM_0,
                                       .callback_rx = cdc_rx_cb};
  ret = tinyusb_cdcacm_init(&cdc);
  if (ret != ESP_OK) {
    if (tinyusb_driver_uninstall() != ESP_OK)
      return ret;
    goto fail_phy;
  }
  usb_hid_active(true);
  atomic_store(&s_running, true);
  phy_vbus(board_vbus_present());
  ESP_LOGI(TAG, "USB CDC debug + HID management; no MSC interfaces");
  return ESP_OK;
fail_phy:
  usb_del_phy(s_phy);
  s_phy = NULL;
  return ret;
}
bool usb_device_is_running(void) { return atomic_load(&s_running); }
usb_status_t usb_device_status(void)
{
  bool running = atomic_load(&s_running);
  bool connected = atomic_load(&s_connected);
  bool vbus = board_vbus_present();
  return (usb_status_t){.running = running, .connected = connected, .vbus = vbus};
}
esp_err_t usb_device_init(void)
{
  if (!s_lifecycle)
  {
    s_lifecycle = xSemaphoreCreateMutex();
  }
  if (!s_lifecycle)
  {
    return ESP_ERR_NO_MEM;
  }
  esp_err_t result = usb_hid_init();
  if (result != ESP_OK)
  {
    return result;
  }
  if (!s_monitor_started)
  {
    s_vbus_wake = xSemaphoreCreateBinary();
    if (!s_vbus_wake)
    {
      return ESP_ERR_NO_MEM;
    }
    BaseType_t started = xTaskCreate(vbus_monitor, "usb_vbus", 3072, NULL, 11, NULL);
    if (started != pdPASS)
    {
      vSemaphoreDelete(s_vbus_wake);
      s_vbus_wake = NULL;
      return ESP_ERR_NO_MEM;
    }
    s_monitor_started = true;
    board_set_vbus_callback(wake_vbus_monitor);
  }
  BaseType_t locked = xSemaphoreTake(s_lifecycle, pdMS_TO_TICKS(2000));
  if (locked != pdTRUE)
  {
    return ESP_ERR_TIMEOUT;
  }
  result = start_device();
  xSemaphoreGive(s_lifecycle);
  wake_vbus_monitor();
  if (result == ESP_OK)
  {
    ui_events_post(UI_EVENT_DATA);
  }
  return result;
}

esp_err_t usb_device_prepare_shutdown(void)
{
  if (!s_lifecycle)
  {
    return ESP_OK;
  }
  BaseType_t locked = xSemaphoreTake(s_lifecycle, pdMS_TO_TICKS(1000));
  if (locked != pdTRUE)
  {
    return ESP_ERR_TIMEOUT;
  }

  bool idle = usb_hid_pause_if_idle();
  esp_err_t result = ESP_ERR_INVALID_STATE;
  if (idle)
  {
    result = ESP_OK;
    bool running = atomic_load(&s_running);
    if (running)
    {
      bool attached = s_phy_vbus;
      phy_vbus(false);
      result = tinyusb_driver_uninstall();
      if (result == ESP_OK)
      {
        atomic_store(&s_running, false);
        atomic_store(&s_connected, false);
        esp_err_t cdc_result = tinyusb_cdcacm_deinit(TINYUSB_CDC_ACM_0);
        (void)cdc_result;
      }
      else
      {
        phy_vbus(attached);
        usb_hid_active(true);
      }
    }
    if (result == ESP_OK && s_phy)
    {
      result = usb_del_phy(s_phy);
      if (result == ESP_OK)
      {
        s_phy = NULL;
      }
    }
  }
  xSemaphoreGive(s_lifecycle);
  wake_vbus_monitor();
  if (result == ESP_OK)
  {
    ui_events_post(UI_EVENT_DATA);
  }
  return result;
}
