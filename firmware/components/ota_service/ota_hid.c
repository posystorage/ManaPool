#include "aqm_frame.h"
#include "ota_service.h"
#include "usb_device.h"
#include <string.h>

enum
{
    OTA_REPORT_VERSION = 2,
    OTA_BLOCK_BEGIN = 0x30,
    OTA_BLOCK_DATA = 0x31,
    OTA_BLOCK_END = 0x32,
    OTA_BLOCK_RESULT = 0x33,
    OTA_TOKEN_SIZE = 32
};

static bool ota_report(uint32_t generation, const uint8_t *data, uint8_t *response)
{
    uint16_t block_index = (uint16_t)(data[4] | data[5] << 8);
    if (data[3] == OTA_BLOCK_DATA)
    {
        ota_service_usb_data(block_index, data[6], data + 8, data[7], generation);
        return false;
    }
    char token[OTA_TOKEN_SIZE + 1] = {0};
    if (data[3] == OTA_BLOCK_BEGIN)
    {
        memcpy(token, data + 16, OTA_TOKEN_SIZE);
        uint16_t length = (uint16_t)(data[6] | data[7] << 8);
        uint32_t offset = aqm_u32(data + 8);
        uint32_t crc = aqm_u32(data + 12);
        bool opened = ota_service_usb_block_begin(token, block_index, offset, length, crc, generation);
        (void)opened;
        return false;
    }
    if (data[3] != OTA_BLOCK_END)
    {
        ota_service_usb_invalidate(generation);
        return false;
    }
    memcpy(token, data + 8, OTA_TOKEN_SIZE);
    uint32_t offset = 0;
    bool valid = data[6] == 0 && data[7] == 0;
    ota_usb_block_result_t status = ota_service_usb_block_end(token, block_index, generation, valid, &offset);
    response[0] = 0x41;
    response[1] = 0x51;
    response[2] = OTA_REPORT_VERSION;
    response[3] = OTA_BLOCK_RESULT;
    response[4] = data[4];
    response[5] = data[5];
    response[6] = (uint8_t)status;
    aqm_put32(response + 8, offset);
    return true;
}

void ota_service_bind_usb(void)
{
    static const usb_device_stream_handler_t handler = {
        .version = OTA_REPORT_VERSION,
        .report = ota_report,
        .interrupted = ota_service_usb_invalidate,
        .disconnected = ota_service_usb_disconnected,
    };
    usb_device_set_stream_handler(&handler);
}
