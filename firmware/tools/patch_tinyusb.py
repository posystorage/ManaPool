"""Checked esp_tinyusb 2.0.1~1 overlay. Upstream files remain untouched."""
import argparse
import hashlib
from pathlib import Path
EXPECTED_SHA256 = "d8039801924bafe56edadfeffba6164401b6a33f0467a71e4ecdf3380a4e9302"

def replace_once(text, before, after, count=1):
    if text.count(before) != count:
        raise ValueError(f"Upstream anchor mismatch: {before[:70]!r}")
    return text.replace(before, after)

def replace_function(text, signature, replacement):
    if text.count(signature) != 1:
        raise ValueError(f"Function mismatch: {signature}")
    start = text.index(signature)
    end = text.index("\n}\n", start) + 3
    return text[:start] + replacement + "\n" + text[end:]

def patch_source(source):
    source = source.replace("\r\n", "\n")
    if hashlib.sha256(source.encode()).hexdigest() != EXPECTED_SHA256:
        raise ValueError("Unreviewed esp_tinyusb source: review and update the pinned overlay")
    s = replace_once(source, "    tinyusb_msc_mount_point_t mount_point;",
        "    bool host_ejected;  /* Independent of filesystem mount success. */\n    tinyusb_msc_mount_point_t mount_point;")
    s = replace_once(s, "exit:\n    storage->medium->unmount();",
        "exit:\n    storage->mount_point = TINYUSB_MSC_STORAGE_MOUNT_USB;\n    storage->medium->unmount();")
    s = replace_once(s, "map_err:\n    msc_storage_delete(storage);",
        "map_err:\n    MSC_ENTER_CRITICAL();\n    (void)_msc_storage_unmap_from_lun(storage);\n    MSC_EXIT_CRITICAL();\n    msc_storage_delete(storage);", count=2)
    s = replace_once(s, "            if (msc_storage_unmount(p_msc_driver->dynamic.storage[i]) != ESP_OK) {",
        "            p_msc_driver->dynamic.storage[i]->host_ejected = false;\n            if (msc_storage_unmount(p_msc_driver->dynamic.storage[i]) != ESP_OK) {")
    s = replace_once(s, "if (found && (storage != NULL) && (storage->mount_point == TINYUSB_MSC_STORAGE_MOUNT_USB))",
        "if (found && (storage != NULL) && !storage->host_ejected && (storage->mount_point == TINYUSB_MSC_STORAGE_MOUNT_USB))")
    for operation in ("read", "write"):
        target = "dest" if operation == "read" else "src"
        old = f"    ret = storage->medium->{operation}(lba, offset, size, {target});"
        s = replace_once(s, old,
            "    if (storage->host_ejected || storage->mount_point != TINYUSB_MSC_STORAGE_MOUNT_USB) {\n"
            "        xSemaphoreGive(storage->mux_lock);\n        return ESP_ERR_INVALID_STATE;\n    }\n" + old)
    s = replace_function(s, "bool tud_msc_start_stop_cb(", """bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject)
{
    (void)power_condition;
    if (!load_eject) return true;
    msc_storage_obj_t *storage = NULL;
    MSC_ENTER_CRITICAL();
    bool found = _msc_storage_get_by_lun(lun, &storage);
    MSC_EXIT_CRITICAL();
    if (!found || !storage) return false;
    esp_err_t ret = ESP_OK;
    if (start) {
        ret = msc_storage_unmount(storage);
        if (ret == ESP_OK) storage->host_ejected = false;
    } else {
        storage->host_ejected = true;
        if (!p_msc_driver->constant.flags.auto_mount_off) ret = msc_storage_mount(storage);
    }
    return ret == ESP_OK;
}""")
    s = replace_function(s, "int32_t tud_msc_write10_cb(", """int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t *buffer, uint32_t bufsize)
{
    /* Complete media write before ACK and report actual media failures. */
    if (bufsize > MSC_STORAGE_BUFFER_SIZE ||
        msc_storage_write_sector(lun, lba, offset, bufsize, buffer) != ESP_OK) {
        tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST,
            SCSI_CODE_ASC_INVALID_COMMAND_OPERATION_CODE, SCSI_CODE_ASCQ);
        return -1;
    }
    return (int32_t)bufsize;
}""")
    s = replace_function(s, "esp_err_t tinyusb_msc_set_storage_mount_point(", """esp_err_t tinyusb_msc_set_storage_mount_point(tinyusb_msc_storage_handle_t handle,
                                              tinyusb_msc_mount_point_t mount_point)
{
    ESP_RETURN_ON_FALSE(p_msc_driver != NULL && handle != NULL, ESP_ERR_INVALID_STATE, TAG, "Storage unavailable");
    msc_storage_obj_t *storage = (msc_storage_obj_t *)handle;
    if (mount_point == TINYUSB_MSC_STORAGE_MOUNT_APP) return msc_storage_mount(storage);
    if (mount_point != TINYUSB_MSC_STORAGE_MOUNT_USB) return ESP_ERR_INVALID_ARG;
    esp_err_t ret = msc_storage_unmount(storage);
    if (ret == ESP_OK) storage->host_ejected = false;
    return ret;
}""")
    # Deletion failures must propagate rather than aborting and freeing the backing medium.
    s = replace_once(s, "        ESP_ERROR_CHECK(msc_storage_unmount(storage));",
        '        ESP_RETURN_ON_ERROR(msc_storage_unmount(storage), TAG, "Storage unmount failed");')
    # App file leases and MSC ownership transitions share a recursive gate.
    for name in ("msc_storage_mount", "msc_storage_unmount"):
        signature = f"static esp_err_t {name}(msc_storage_obj_t *storage)"
        start = s.index(signature)
        end = s.index("\n}\n", start) + 3
        original = s[start:end].replace(signature, signature.replace(name, name + "_impl"), 1)
        wrapper = f"""
extern void aqm_msc_storage_lock(void);
extern void aqm_msc_storage_unlock(void);
static esp_err_t {name}(msc_storage_obj_t *storage)
{{
    aqm_msc_storage_lock();
    esp_err_t ret = {name}_impl(storage);
    aqm_msc_storage_unlock();
    return ret;
}}
"""
        s = s[:start] + original + wrapper + s[end:]
    return s

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.source.resolve() == args.output.resolve():
        parser.error("Overlay must not overwrite upstream")
    result = patch_source(args.source.read_text(encoding="utf-8"))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    if not args.output.exists() or args.output.read_text(encoding="utf-8") != result:
        args.output.write_text(result, encoding="utf-8", newline="\n")

if __name__ == "__main__":
    main()
