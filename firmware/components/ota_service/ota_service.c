#include "ota_service.h"
#include "ui_events.h"
#include "display_st7305.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_rom_crc.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "psa/crypto.h"
#include "ota_public_key.h"
#include "nvs.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OTA_PRODUCT "manapool"
#define OTA_BOARD "esp32s3-monitor"
#define OTA_TARGET "esp32s3"
#define OTA_PROTOCOL 2U
#define OTA_MANIFEST_SCHEMA 2U
#define OTA_CONFIG_SCHEMA 1U
#define OTA_SIGNED_HEADER_SIZE 184U
#define OTA_SIGNATURE_SIZE 64U
#define OTA_SIGNATURE_ALGORITHM "ecdsa-p256-sha256"
#define OTA_KEY_MARKER "MANAPOOL_OTA_P256_KEY:"

#define CHUNK 4096U
#define USB_FRAME_PAYLOAD 56U
#define USB_BLOCK_WRITE_TIMEOUT_US (8LL * 1000000)
#define TIMEOUT_US (120LL * 1000000)
static const char *TAG = "ota_service";
typedef enum { IDLE, WAITING, PREPARING, RECEIVING, VERIFYING, READY, ACTIVATING, REBOOTING, FAILED, ABORTING, ABORTED } state_t;
typedef enum { JOB_PREPARE, JOB_WRITE, JOB_FINALIZE, JOB_ACTIVATE, JOB_ABORT } job_t;
static const char *names[] = {"idle","awaiting_confirmation","preparing","receiving","verifying","ready","activating","rebooting","failed","aborting","aborted"};
static SemaphoreHandle_t lock;
static SemaphoreHandle_t session_started;
static QueueHandle_t jobs;
static state_t state;
static char session[33], request_id[65], target_version[40], expected_hash[65], resources[65], boot_id[33], running_hash[65], failure[64];
static const char trusted_key_marker[] = OTA_KEY_MARKER MANAPOOL_OTA_PUBLIC_KEY_HEX;
static psa_key_id_t publisher_key;
static char publisher_key_sha256[65];
static ota_source_t owner;
static uint32_t total, committed, last_offset, last_length;
typedef struct
{
    uint8_t *data;
    uint32_t length;
    uint32_t crc;
    int64_t accepted_at_us;
    char hash[65];
} ota_block_t;
typedef struct
{
    uint32_t offset;
    uint32_t length;
    int64_t wait_us;
    int64_t flash_us;
    int64_t hash_us;
} ota_lan_write_timing_t;
static char last_hash[65];
static uint32_t last_crc;
static ota_block_t block, queued_block;
/* A reply can observe two completed blocks since the previous status. */
static ota_lan_write_timing_t lan_completed[2];
static ota_block_t usb_block;
static uint32_t usb_block_crc;
static uint16_t usb_block_index, usb_block_received;
static ota_usb_block_result_t usb_block_error = OTA_USB_BLOCK_DATA;
static bool pending, reserved, handle_valid, paused;
static bool usb_stream, usb_disconnected, lan_binary;
static bool desktop_confirmed;
static bool power_reserved;
static bool network_reserved;
static bool local_healthy;
static int64_t deadline, window_until;
static esp_ota_handle_t handle;
static const esp_partition_t *partition;
static ota_pause_fn pause_cb;
static ota_resume_fn resume_cb;
static ota_random_fn random_cb;
static psa_hash_operation_t sha = PSA_HASH_OPERATION_INIT;
static const char *boot_state = "confirmed";
static uint32_t boot_failed_checks;
static portMUX_TYPE watchdog_lock=portMUX_INITIALIZER_UNLOCKED;
static int64_t work_until;
static esp_timer_handle_t watchdog_timer;
static void work_deadline(int64_t value)
{
    portENTER_CRITICAL(&watchdog_lock);
    int64_t previous = work_until;
    work_until = value;
    portEXIT_CRITICAL(&watchdog_lock);
    if (value && !previous)
    {
        esp_err_t started = esp_timer_start_periodic(watchdog_timer, 1000000);
        ESP_ERROR_CHECK(started);
    }
    else if (!value && previous)
    {
        esp_err_t stopped = esp_timer_stop(watchdog_timer);
        ESP_ERROR_CHECK(stopped);
    }
}
static void watchdog(void *arg) {
    (void)arg;portENTER_CRITICAL(&watchdog_lock);int64_t until=work_until;portEXIT_CRITICAL(&watchdog_lock);
    /* A stuck flash/barrier operation cannot be cancelled from another task.
     * Reset after a fixed deadline; the rollback bootloader owns recovery. */
    if(until&&esp_timer_get_time()>until)esp_restart();
}
static char boot_target[65], boot_result[24];
/* A fixed, small event is persisted only at activation/self-test boundaries. */
static bool event_save(const char *target,const char *result) {
    nvs_handle_t n;esp_err_t e=nvs_open("aqm_ota",NVS_READWRITE,&n);if(e!=ESP_OK)return false;
    e=nvs_set_str(n,"target",target);if(e==ESP_OK)e=nvs_set_str(n,"result",result);
    if(e==ESP_OK)e=nvs_commit(n);
    nvs_close(n);return e==ESP_OK;
}
static void event_load(void) {
    nvs_handle_t n;if(nvs_open("aqm_ota",NVS_READONLY,&n)!=ESP_OK)return;
    size_t size=sizeof(boot_target);nvs_get_str(n,"target",boot_target,&size);
    size=sizeof(boot_result);nvs_get_str(n,"result",boot_result,&size);nvs_close(n);
    if(!strcmp(boot_result,"selected")&&strcmp(boot_target,running_hash))boot_state="rolled_back";
}
static const char *str(const cJSON *o,const char *k) { const cJSON *v=cJSON_GetObjectItemCaseSensitive(o,k); return cJSON_IsString(v)?v->valuestring:""; }
static bool integer(const cJSON *o,const char *k,uint32_t *out) {
    const cJSON *v=cJSON_GetObjectItemCaseSensitive(o,k);
    if(!cJSON_IsNumber(v)||!isfinite(v->valuedouble)||v->valuedouble<0||v->valuedouble>UINT32_MAX||floor(v->valuedouble)!=v->valuedouble)return false;
    *out=(uint32_t)v->valuedouble;return true;
}
static int nibble(char c) {return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;}
static bool unhex(const char *s,uint8_t *p,size_t n) {if(strlen(s)!=n*2)return false;for(size_t i=0;i<n;i++){int a=nibble(s[i*2]),b=nibble(s[i*2+1]);if(a<0||b<0)return false;p[i]=(a<<4)|b;}return true;}
static void hex(const uint8_t *p,size_t n,char *s) {static const char d[]="0123456789abcdef";for(size_t i=0;i<n;i++){s[i*2]=d[p[i]>>4];s[i*2+1]=d[p[i]&15];}s[n*2]=0;}
static bool digest_text(const char *s) {if(strlen(s)!=64)return false;for(int i=0;i<64;i++)if(nibble(s[i])<0)return false;return true;}
static void init_publisher_key(const char *public_key_hex)
{
    uint8_t public_key[65];
    bool decoded = unhex(public_key_hex, public_key, sizeof(public_key));
    if (!decoded || public_key[0] != 0x04)
    {
        return;
    }

    psa_status_t result = psa_crypto_init();
    if (result != PSA_SUCCESS)
    {
        return;
    }
    uint8_t fingerprint[32];
    size_t length = 0;
    result = psa_hash_compute(PSA_ALG_SHA_256, public_key, sizeof(public_key), fingerprint,
                              sizeof(fingerprint), &length);
    if (result != PSA_SUCCESS || length != sizeof(fingerprint))
    {
        return;
    }

    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attributes, 256);
    psa_set_key_algorithm(&attributes, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_VERIFY_MESSAGE);
    result = psa_import_key(&attributes, public_key, sizeof(public_key), &publisher_key);
    if (result == PSA_SUCCESS)
    {
        hex(fingerprint, sizeof(fingerprint), publisher_key_sha256);
    }
}

static bool ota_version_valid(const char *version, size_t length)
{
    if (length == 0 || length >= 32)
    {
        return false;
    }
    for (size_t i = 0; i < length; i++)
    {
        if (version[i] < 0x21 || version[i] > 0x7e)
        {
            return false;
        }
    }
    return true;
}

/* Reconstruct the signed bytes from parsed fields. The magic binds the
 * product, algorithm and manifest schema; compatibility fields are fixed
 * by the admission checks below and included in the signed bytes. */
static const char *verify_publisher_signature(const cJSON *manifest, uint32_t size,
                                               const char *version, size_t version_length,
                                               const char *hash, const char *resource_hash)
{
    const char *algorithm = str(manifest, "signature_algorithm");
    const char *signature_text = str(manifest, "signature");
    int algorithm_diff = strcmp(algorithm, OTA_SIGNATURE_ALGORITHM);
    if (algorithm_diff || !*signature_text)
    {
        return "SIGNED_RELEASE_REQUIRED";
    }
    if (!*publisher_key_sha256)
    {
        return "OTA_SIGNING_KEY_UNCONFIGURED";
    }
    const char *key_id = str(manifest, "signing_key_sha256");
    int key_diff = strcmp(key_id, publisher_key_sha256);
    if (key_diff)
    {
        return "OTA_SIGNING_KEY_MISMATCH";
    }

    uint8_t signature[OTA_SIGNATURE_SIZE];
    bool signature_valid = unhex(signature_text, signature, sizeof(signature));
    if (!signature_valid)
    {
        return "OTA_SIGNATURE_INVALID";
    }
    uint8_t header[OTA_SIGNED_HEADER_SIZE] = "MNPOTA2";
    for (unsigned i = 0; i < 4; i++)
    {
        header[8 + i] = (uint8_t)(size >> (i * 8));
    }
    memcpy(header + 12, version, version_length);
    bool hash_valid = unhex(hash, header + 44, 32);
    bool resource_valid = unhex(resource_hash, header + 76, 32);
    if (!hash_valid || !resource_valid)
    {
        return "MANIFEST_BASELINE_OR_FORMAT";
    }
    memcpy(header + 108, OTA_BOARD, sizeof(OTA_BOARD));
    memcpy(header + 124, OTA_TARGET, sizeof(OTA_TARGET));
    memcpy(header + 132, AQM_OTA_BASELINE, sizeof(AQM_OTA_BASELINE));
    memcpy(header + 148, AQM_OTA_LAYOUT, sizeof(AQM_OTA_LAYOUT));
    header[180] = OTA_CONFIG_SCHEMA;
    header[182] = OTA_PROTOCOL;
    psa_status_t verified = psa_verify_message(publisher_key, PSA_ALG_ECDSA(PSA_ALG_SHA_256),
                                               header, sizeof(header), signature, sizeof(signature));
    if (verified != PSA_SUCCESS)
    {
        return "OTA_SIGNATURE_INVALID";
    }
    return NULL;
}

static bool active(void) {return reserved;}
static bool cancellable(void) {return state==WAITING||state==RECEIVING||state==READY;}
static bool same_source(ota_source_t s) {return s.usb==owner.usb&&s.generation==owner.generation;}
static void clear_usb_block(void)
{
    free(usb_block.data);
    usb_block = (ota_block_t){0};
    usb_block_received = 0;
    usb_block_error = OTA_USB_BLOCK_DATA;
}
static bool valid_slot(const esp_partition_t *p) {
    return p&&p->size==0x400000&&
        ((p->address==0x20000&&!strcmp(p->label,"ota_0"))||(p->address==0x420000&&!strcmp(p->label,"ota_1")));
}
/* The caller holds the OTA state mutex. */
static void append_lan_write_timings(cJSON *status)
{
    if (!lan_completed[1].length)
    {
        return;
    }
    cJSON *completed = cJSON_AddArrayToObject(status, "completed_blocks");
    if (!completed)
    {
        return;
    }
    for (size_t index = 0; index < 2; ++index)
    {
        const ota_lan_write_timing_t *timing = &lan_completed[index];
        if (!timing->length)
        {
            continue;
        }
        cJSON *item = cJSON_CreateObject();
        if (!item)
        {
            break;
        }
        cJSON *offset = cJSON_AddNumberToObject(item, "offset", timing->offset);
        cJSON *length = cJSON_AddNumberToObject(item, "length", timing->length);
        cJSON *wait = cJSON_AddNumberToObject(item, "wait_us", (double)timing->wait_us);
        cJSON *flash = cJSON_AddNumberToObject(item, "flash_us", (double)timing->flash_us);
        cJSON *hash = cJSON_AddNumberToObject(item, "hash_us", (double)timing->hash_us);
        bool added = false;
        if (offset && length && wait && flash && hash)
        {
            added = cJSON_AddItemToArray(completed, item);
        }
        if (!added)
        {
            cJSON_Delete(item);
            break;
        }
    }
}
static cJSON *status(void)
{
    cJSON *o = cJSON_CreateObject();
    if (!o)
    {
        return NULL;
    }
    cJSON *state_field = cJSON_AddStringToObject(o, "state", names[state]);
    cJSON *session_field = cJSON_AddStringToObject(o, "session", session);
    cJSON *boot_field = cJSON_AddStringToObject(o, "boot_id", boot_id);
    cJSON *version_field = cJSON_AddStringToObject(o, "version", target_version);
    cJSON *error_field = cJSON_AddStringToObject(o, "error", failure);
    cJSON *target_field = cJSON_AddStringToObject(o, "target_slot", partition ? partition->label : "");
    cJSON *offset_field = cJSON_AddNumberToObject(o, "next_offset", committed);
    cJSON *committed_field = cJSON_AddNumberToObject(o, "committed_bytes", committed);
    uint32_t accepted = committed + block.length + queued_block.length;
    cJSON *accepted_field = cJSON_AddNumberToObject(o, "accepted_bytes", accepted);
    cJSON *window_field = cJSON_AddNumberToObject(o, "write_window", usb_stream ? 1 : 2);
    cJSON *total_field = cJSON_AddNumberToObject(o, "total", total);
    cJSON *chunk_field = cJSON_AddNumberToObject(o, "chunk_size", lan_binary ? AQM_OTA_LAN_BLOCK_SIZE : CHUNK);
    bool can_cancel = cancellable();
    cJSON *cancel_field = cJSON_AddBoolToObject(o, "can_cancel", can_cancel && !pending);
    cJSON *pending_field = cJSON_AddBoolToObject(o, "pending", pending);
    if (!state_field || !session_field || !boot_field || !version_field || !error_field || !target_field ||
        !offset_field || !committed_field || !accepted_field || !window_field || !total_field ||
        !chunk_field || !cancel_field || !pending_field)
    {
        cJSON_Delete(o);
        return NULL;
    }
    if (lan_binary)
    {
        append_lan_write_timings(o);
    }
    return o;
}
/* Called only by the worker, with the state mutex held. */
static void cleanup(void) {
    work_deadline(0);
    if(handle_valid){esp_ota_abort(handle);handle_valid=false;}
    free(block.data);
    free(queued_block.data);
    clear_usb_block();
    block = (ota_block_t){0};
    queued_block = (ota_block_t){0};
    psa_hash_abort(&sha);pending=false;reserved=false;
    if(paused){paused=false;if(resume_cb)resume_cb();}
}
static void fail(const char *why) {snprintf(failure,sizeof(failure),"%s",why);cleanup();state=FAILED;}
static void fail_api(const char *where,esp_err_t e) {char msg[64];snprintf(msg,sizeof(msg),"%s:%s",where,esp_err_to_name(e));fail(msg);}
static void abort_disconnected(void)
{
    cleanup();
    state = ABORTED;
    snprintf(failure, sizeof(failure), "%s", "USB_DISCONNECTED");
}
static bool image_header(void) {
    if (block.length < sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t))
    {
        return false;
    }
    const esp_image_header_t *h = (const void *)block.data;
    const esp_app_desc_t *a = (const void *)(block.data + sizeof(*h) + sizeof(esp_image_segment_header_t));
    return h->magic==ESP_IMAGE_HEADER_MAGIC&&h->chip_id==ESP_CHIP_ID_ESP32S3&&
        a->magic_word==ESP_APP_DESC_MAGIC_WORD&&memchr(a->version,0,sizeof(a->version))&&memchr(a->project_name,0,sizeof(a->project_name))&&
        !strcmp(a->version,target_version)&&!strcmp(a->project_name,OTA_PRODUCT);
}
/* The state is published after dropping the mutex so the UI can read it immediately. */
static void publish_state_and_unlock(void)
{
    static state_t published;
    bool changed = published != state;
    published = state;
    xSemaphoreGive(lock);
    if (changed)
    {
        ui_events_post(UI_EVENT_DATA);
    }
}

static void worker(void *arg)
{
    (void)arg;
    job_t job;
    for (;;)
    {
        xSemaphoreTake(lock, portMAX_DELAY);
        bool active_session = reserved;
        publish_state_and_unlock();
        if (!active_session)
        {
            xSemaphoreTake(session_started, portMAX_DELAY);
            continue;
        }
        BaseType_t received = xQueueReceive(jobs, &job, pdMS_TO_TICKS(250));
        if (received != pdTRUE)
        {
            xSemaphoreTake(lock, portMAX_DELAY);
            int64_t now = esp_timer_get_time();
            if (reserved && usb_disconnected && !pending)
            {
                abort_disconnected();
            }
            else if (reserved && !pending && now > deadline)
            {
                cleanup();
                state = ABORTED;
                snprintf(failure, sizeof(failure), "INACTIVITY_TIMEOUT");
            }
            publish_state_and_unlock();
            continue;
        }
        if(job==JOB_PREPARE)
        {
            /* Wait for the command to publish the queued session. */
            xSemaphoreTake(lock,portMAX_DELAY);
            publish_state_and_unlock();
            /* Never hold management or OTA mutex while waiting for other tasks. */
            ESP_LOGI(TAG, "Preparing OTA");
            const char *stage = "QUIESCE";
            esp_err_t e = ESP_OK;
            if (pause_cb)
            {
                e = pause_cb(&stage);
            }
            xSemaphoreTake(lock,portMAX_DELAY);
            if (e != ESP_OK)
            {
                fail_api(stage, e);
                ESP_LOGW(TAG, "OTA preparation failed: %s", failure);
                publish_state_and_unlock();
                continue;
            }
            paused=true;
            const esp_partition_t *run=esp_ota_get_running_partition(),*boot=esp_ota_get_boot_partition();
            partition=esp_ota_get_next_update_partition(NULL);
            if(!valid_slot(run)||boot!=run||!valid_slot(partition)||partition==run||partition==boot||total>partition->size||ota_service_pending_verify())fail("UNSAFE_TARGET_OR_BASELINE");
            else {
                publish_state_and_unlock();
                /* Writes are validated and committed in order, one 4 KiB chunk
                 * at a time. Avoid a bulk erase that stalls USB at ota.begin. */
                e = esp_ota_begin(partition, OTA_WITH_SEQUENTIAL_WRITES, &handle);
                xSemaphoreTake(lock,portMAX_DELAY);
                if (e != ESP_OK)
                {
                    fail_api("BEGIN", e);
                }
                else
                {
                    handle_valid = true;
                    sha = psa_hash_operation_init();
                    psa_status_t hash_result = psa_hash_setup(&sha, PSA_ALG_SHA_256);
                    if (hash_result != PSA_SUCCESS)
                    {
                        fail("HASH_INIT");
                    }
                    else
                    {
                        int64_t now = esp_timer_get_time();
                        state = RECEIVING;
                        pending = false;
                        deadline = now + TIMEOUT_US;
                        ESP_LOGI(TAG, "OTA ready for data");
                    }
                }
            }
        }
        else if (job == JOB_WRITE)
        {
            xSemaphoreTake(lock,portMAX_DELAY);
            bool header_valid = committed != 0;
            if (!header_valid)
            {
                header_valid = image_header();
            }
            if (!header_valid)
            {
                fail("IMAGE_HEADER_OR_VERSION");
            }
            while (block.data)
            {
                ota_lan_write_timing_t timing = {.offset = committed, .length = block.length};
                publish_state_and_unlock();
                int64_t flash_start = 0;
                if (lan_binary)
                {
                    flash_start = esp_timer_get_time();
                    timing.wait_us = flash_start - block.accepted_at_us;
                }
                esp_err_t result = esp_ota_write(handle, block.data, block.length);
                if (lan_binary)
                {
                    int64_t flash_end = esp_timer_get_time();
                    timing.flash_us = flash_end - flash_start;
                }
                xSemaphoreTake(lock, portMAX_DELAY);
                if (result != ESP_OK)
                {
                    fail_api("WRITE", result);
                    break;
                }
                int64_t hash_start = 0;
                if (lan_binary)
                {
                    hash_start = esp_timer_get_time();
                }
                psa_status_t hash_result = psa_hash_update(&sha, block.data, block.length);
                if (hash_result != PSA_SUCCESS)
                {
                    fail("HASH_UPDATE");
                    break;
                }
                last_offset = committed;
                last_length = block.length;
                last_crc = block.crc;
                memcpy(last_hash, block.hash, sizeof(last_hash));
                committed += block.length;
                if (lan_binary)
                {
                    int64_t hash_end = esp_timer_get_time();
                    timing.hash_us = hash_end - hash_start;
                    lan_completed[0] = lan_completed[1];
                    lan_completed[1] = timing;
                    if (timing.offset < 4 * AQM_OTA_LAN_BLOCK_SIZE || timing.flash_us >= 200000)
                    {
                        ESP_LOGI(TAG, "LAN write offset=%u length=%u wait_us=%lld flash_us=%lld hash_us=%lld",
                                 (unsigned)timing.offset, (unsigned)timing.length,
                                 (long long)timing.wait_us, (long long)timing.flash_us,
                                 (long long)timing.hash_us);
                    }
                }
                free(block.data);
                block = queued_block;
                queued_block = (ota_block_t){0};
                int64_t now = esp_timer_get_time();
                deadline = now + TIMEOUT_US;
                if (block.data)
                {
                    work_deadline(deadline);
                }
            }
            pending = false;
        }
        else if (job == JOB_FINALIZE)
        {
            xSemaphoreTake(lock, portMAX_DELAY);
            uint8_t digest[32];
            char actual[65];
            size_t written = 0;
            psa_status_t hash_status = psa_hash_finish(&sha, digest, sizeof(digest), &written);
            if (hash_status != PSA_SUCCESS || written != sizeof(digest))
            {
                fail("HASH_FINISH");
                publish_state_and_unlock();
                continue;
            }
            hex(digest, sizeof(digest), actual);
            int mismatch = strcmp(actual, expected_hash);
            if (mismatch)
            {
                fail("IMAGE_SHA256_MISMATCH");
                publish_state_and_unlock();
                continue;
            }
            publish_state_and_unlock();
            esp_err_t e=esp_ota_end(handle);
            xSemaphoreTake(lock,portMAX_DELAY);handle_valid=false;
            if (e != ESP_OK)
            {
                fail_api("END", e);
                publish_state_and_unlock();
                continue;
            }
            publish_state_and_unlock();
            esp_partition_pos_t pos={.offset=partition->address,.size=partition->size};
            esp_image_metadata_t metadata={0};
            e=esp_image_verify(ESP_IMAGE_VERIFY_SILENT,&pos,&metadata);
            if(e==ESP_OK&&metadata.image_len!=total)e=ESP_ERR_INVALID_SIZE;
            if (e != ESP_OK)
            {
                xSemaphoreTake(lock, portMAX_DELAY);
                fail_api("EXACT_IMAGE_LENGTH", e);
                publish_state_and_unlock();
                continue;
            }
            xSemaphoreTake(lock,portMAX_DELAY);
            esp_app_desc_t desc;
            if(esp_ota_get_partition_description(partition,&desc)!=ESP_OK||!memchr(desc.version,0,sizeof(desc.version))||!memchr(desc.project_name,0,sizeof(desc.project_name))||strcmp(desc.version,target_version)||strcmp(desc.project_name,OTA_PRODUCT))fail("APP_DESCRIPTION_MISMATCH");
            else {state=READY;pending=false;deadline=esp_timer_get_time()+TIMEOUT_US;}
        } else if(job==JOB_ACTIVATE){
            uint8_t digest[32];char target[65];
            esp_err_t e=esp_partition_get_sha256(partition,digest);
            if(e==ESP_OK)hex(digest,32,target);
            if(e==ESP_OK&&!event_save(target,"prepared"))e=ESP_FAIL;
            if(e==ESP_OK)e=esp_ota_set_boot_partition(partition);
            if(e==ESP_OK)(void)event_save(target,"selected");
            xSemaphoreTake(lock,portMAX_DELAY);
            if(e!=ESP_OK)fail_api("SET_BOOT",e);
            else
            {
                state = REBOOTING;
                pending = false;
                work_deadline(0);
                publish_state_and_unlock();
                esp_err_t blank_result = st7305_blank_for_restart();
                if (blank_result != ESP_OK)
                {
                    ESP_LOGW(TAG, "OTA screen clear failed (%d)", blank_result);
                }
                vTaskDelay(pdMS_TO_TICKS(1500));
                esp_restart();
                continue;
            }
        } else {
            xSemaphoreTake(lock,portMAX_DELAY);
            if (usb_disconnected)
            {
                abort_disconnected();
            }
            else
            {
                cleanup();
                state = ABORTED;
            }
        }
        if (reserved && usb_disconnected)
        {
            abort_disconnected();
        }
        work_deadline(0);
        publish_state_and_unlock();
    }
}
static bool enqueue(job_t job) {if(xQueueSend(jobs,&job,0)!=pdTRUE)return false;pending=true;work_deadline(esp_timer_get_time()+TIMEOUT_US);return true;}

/* Called under lock. DATA has no token, so it is bound by the owner and staged BEGIN. */
static bool usb_owner_matches(uint32_t generation)
{
    return usb_stream && !usb_disconnected && owner.usb && generation == owner.generation && *session;
}

static bool usb_token_matches(const char *token)
{
    if (token == NULL)
    {
        return false;
    }
    int mismatch = strcmp(token, session);
    return mismatch == 0;
}

bool ota_service_usb_block_begin(const char *token, uint16_t block_index, uint32_t offset,
                                 uint16_t length, uint32_t crc32, uint32_t generation)
{
    if (!lock)
    {
        return false;
    }

    xSemaphoreTake(lock, portMAX_DELAY);
    bool same_owner = usb_owner_matches(generation);
    bool opened = false;
    if (same_owner && state == RECEIVING && !pending)
    {
        /* DATA carries no token, so a rejected BEGIN on this connection
         * must also discard any previously staged DATA. */
        clear_usb_block();
        usb_block_index = block_index;
        bool same_session = usb_token_matches(token);
        if (!same_session)
        {
            usb_block_error = OTA_USB_BLOCK_SESSION;
        }
        else if (offset != committed || offset != (uint32_t)block_index * CHUNK ||
                 offset >= total || length == 0 || length > CHUNK || length > total - offset ||
                 (length != CHUNK && length != total - offset))
        {
            usb_block_error = OTA_USB_BLOCK_INVALID;
        }
        else
        {
            usb_block.data = malloc(length);
            if (usb_block.data)
            {
                usb_block.length = length;
                usb_block_crc = crc32;
                int64_t now = esp_timer_get_time();
                deadline = now + TIMEOUT_US;
                opened = true;
            }
            else
            {
                usb_block_error = OTA_USB_BLOCK_BUSY;
            }
        }
    }
    xSemaphoreGive(lock);
    return opened;
}

void ota_service_usb_data(uint16_t block_index, uint8_t frame_index, const uint8_t *data,
                          uint8_t length, uint32_t generation)
{
    if (!lock)
    {
        return;
    }

    xSemaphoreTake(lock, portMAX_DELAY);
    bool same_owner = usb_owner_matches(generation);
    if (same_owner && state == RECEIVING && !pending && usb_block.data)
    {
        uint32_t remaining = usb_block.length - usb_block_received;
        uint32_t expected_length = remaining > USB_FRAME_PAYLOAD ? USB_FRAME_PAYLOAD : remaining;
        uint32_t expected_frame = usb_block_received / USB_FRAME_PAYLOAD;
        if (data && block_index == usb_block_index && frame_index == expected_frame &&
            expected_length > 0 && length == expected_length)
        {
            memcpy(usb_block.data + usb_block_received, data, length);
            usb_block_received += length;
        }
        else
        {
            clear_usb_block();
        }
    }
    xSemaphoreGive(lock);
}

void ota_service_usb_invalidate(uint32_t generation)
{
    if (!lock)
    {
        return;
    }

    xSemaphoreTake(lock, portMAX_DELAY);
    bool same_owner = usb_owner_matches(generation);
    if (same_owner && usb_block.data)
    {
        clear_usb_block();
    }
    xSemaphoreGive(lock);
}

ota_usb_block_result_t ota_service_usb_block_end(const char *token, uint16_t block_index,
                                                uint32_t generation, bool report_valid,
                                                uint32_t *next_offset)
{
    *next_offset = 0;
    if (!lock)
    {
        return OTA_USB_BLOCK_BUSY;
    }

    int64_t now = esp_timer_get_time();
    int64_t until = now + USB_BLOCK_WRITE_TIMEOUT_US;
    uint32_t offset = (uint32_t)block_index * CHUNK;
    xSemaphoreTake(lock, portMAX_DELAY);
    bool same_owner = usb_owner_matches(generation);
    if (!same_owner)
    {
        xSemaphoreGive(lock);
        return OTA_USB_BLOCK_SESSION;
    }

    bool same_session = usb_token_matches(token);
    if (!same_session || !report_valid)
    {
        clear_usb_block();
        xSemaphoreGive(lock);
        return report_valid ? OTA_USB_BLOCK_SESSION : OTA_USB_BLOCK_MALFORMED_END;
    }

    *next_offset = committed;
    if ((state == RECEIVING || state == READY) && offset < committed)
    {
        /* A result query for a committed block must not touch a newer stage. */
        uint32_t end = offset + CHUNK;
        *next_offset = end < committed ? end : committed;
        xSemaphoreGive(lock);
        return OTA_USB_BLOCK_OK;
    }
    if (state != RECEIVING || offset != committed || offset >= total)
    {
        ota_usb_block_result_t result = state == FAILED ? OTA_USB_BLOCK_FLASH : OTA_USB_BLOCK_INVALID;
        clear_usb_block();
        xSemaphoreGive(lock);
        return result;
    }
    if (!pending)
    {
        ota_usb_block_result_t result = OTA_USB_BLOCK_DATA;
        if (!usb_block.data && usb_block_index == block_index)
        {
            result = usb_block_error;
        }
        else if (usb_block_index == block_index && usb_block_received == usb_block.length)
        {
            uint32_t crc = esp_rom_crc32_le(0, usb_block.data, usb_block.length);
            result = OTA_USB_BLOCK_CRC;
            if (crc == usb_block_crc)
            {
                bool queued = enqueue(JOB_WRITE);
                result = OTA_USB_BLOCK_BUSY;
                if (queued)
                {
                    block = usb_block;
                    usb_block = (ota_block_t){0};
                    result = OTA_USB_BLOCK_OK;
                }
            }
        }
        clear_usb_block();
        if (result != OTA_USB_BLOCK_OK)
        {
            xSemaphoreGive(lock);
            return result;
        }
    }

    /* Release the state lock while the Flash task is working. A repeated END
     * for this in-flight block observes the same write, without queuing it. */
    for (;;)
    {
        xSemaphoreGive(lock);
        now = esp_timer_get_time();
        if (now >= until)
        {
            return OTA_USB_BLOCK_TIMEOUT;
        }
        vTaskDelay(1);
        xSemaphoreTake(lock, portMAX_DELAY);
        same_owner = usb_owner_matches(generation);
        same_session = usb_token_matches(token);
        if (!same_owner || !same_session)
        {
            xSemaphoreGive(lock);
            return OTA_USB_BLOCK_SESSION;
        }
        *next_offset = committed;
        if (state == FAILED)
        {
            xSemaphoreGive(lock);
            return OTA_USB_BLOCK_FLASH;
        }
        if (committed > offset)
        {
            xSemaphoreGive(lock);
            return OTA_USB_BLOCK_OK;
        }
        if (state != RECEIVING || !pending)
        {
            xSemaphoreGive(lock);
            return OTA_USB_BLOCK_INVALID;
        }
    }
}

void ota_service_usb_disconnected(uint32_t generation)
{
    if (!lock)
    {
        return;
    }

    xSemaphoreTake(lock, portMAX_DELAY);
    if (reserved && usb_stream && owner.usb && generation == owner.generation &&
        state != ACTIVATING && state != REBOOTING)
    {
        usb_disconnected = true;
        clear_usb_block();
    }
    xSemaphoreGive(lock);
}

esp_err_t ota_service_init(const char *resource_sha256,ota_pause_fn pause,ota_resume_fn resume,ota_random_fn random) {
    if(lock)return ESP_OK;
    lock=xSemaphoreCreateMutex();jobs=xQueueCreate(1,sizeof(job_t));
    session_started = xSemaphoreCreateBinary();
    if (!lock || !jobs || !session_started)
    {
        return ESP_ERR_NO_MEM;
    }
    snprintf(resources,sizeof(resources),"%s",resource_sha256?resource_sha256:"");pause_cb=pause;resume_cb=resume;random_cb=random;
    uint8_t entropy[16],digest[32];
    if(!random_cb||!random_cb(entropy,sizeof(entropy)))return ESP_FAIL;
    hex(entropy,16,boot_id);
    init_publisher_key(trusted_key_marker + sizeof(OTA_KEY_MARKER) - 1);
    const esp_partition_t *run=esp_ota_get_running_partition();
    if(run&&esp_partition_get_sha256(run,digest)==ESP_OK)hex(digest,32,running_hash);
    boot_state=ota_service_pending_verify()?"pending_verify":"local_check";
    event_load();
    esp_timer_create_args_t timer_args={.callback=watchdog,.name="ota_watchdog"};
    esp_err_t e=esp_timer_create(&timer_args,&watchdog_timer);
    if(e!=ESP_OK)return e;
    return xTaskCreate(worker,"ota_worker",6144,NULL,4,NULL)==pdPASS?ESP_OK:ESP_ERR_NO_MEM;
}
esp_err_t ota_service_open_window(void) {
    if(!lock)return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(lock,portMAX_DELAY);
    esp_err_t e=reserved?ESP_ERR_INVALID_STATE:ESP_OK;
    if(e==ESP_OK)window_until=esp_timer_get_time()+TIMEOUT_US;
    xSemaphoreGive(lock);return e;
}
esp_err_t ota_service_confirm(void) {
    if(!lock)return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(lock,portMAX_DELAY);
    esp_err_t e=ESP_ERR_INVALID_STATE;
    if(state==WAITING&&esp_timer_get_time()<deadline&&enqueue(JOB_PREPARE)){state=PREPARING;e=ESP_OK;}
    publish_state_and_unlock();
    return e;
}
void ota_service_cancel_local(void) {
    if(!lock)return;
    xSemaphoreTake(lock,portMAX_DELAY);
    if(cancellable()&&!pending&&enqueue(JOB_ABORT))state=ABORTING;
    publish_state_and_unlock();
}
bool ota_service_busy(void) {if(!lock)return false;xSemaphoreTake(lock,portMAX_DELAY);bool b=active();xSemaphoreGive(lock);return b;}
bool ota_service_power_acquire(void) {if(!lock)return true;xSemaphoreTake(lock,portMAX_DELAY);bool ok=!reserved&&!power_reserved;if(ok)power_reserved=true;xSemaphoreGive(lock);return ok;}
void ota_service_power_release(void) {if(!lock)return;xSemaphoreTake(lock,portMAX_DELAY);power_reserved=false;xSemaphoreGive(lock);}
bool ota_service_network_acquire(void) {if(!lock)return true;xSemaphoreTake(lock,portMAX_DELAY);bool ok=!reserved&&!network_reserved;if(ok)network_reserved=true;xSemaphoreGive(lock);return ok;}
void ota_service_network_release(void) {if(!lock)return;xSemaphoreTake(lock,portMAX_DELAY);network_reserved=false;xSemaphoreGive(lock);}
ota_snapshot_t ota_service_snapshot(void) {
    ota_snapshot_t s={0};if(!lock)return s;xSemaphoreTake(lock,portMAX_DELAY);
    snprintf(s.state,sizeof(s.state),"%s",names[state]);snprintf(s.version,sizeof(s.version),"%s",target_version);
    snprintf(s.error,sizeof(s.error),"%s",failure);snprintf(s.sha256,sizeof(s.sha256),"%s",expected_hash);
    snprintf(s.source,sizeof(s.source),"%s",owner.usb?"USB":"Wi-Fi");s.committed=committed;s.total=total;
    if(!*session){
        snprintf(s.state,sizeof(s.state),"%s",boot_state);snprintf(s.version,sizeof(s.version),"%s",esp_app_get_description()->version);
        snprintf(s.source,sizeof(s.source),"-");snprintf(s.sha256,sizeof(s.sha256),"%s",running_hash);
        if(!strcmp(boot_state,"rolled_back"))snprintf(s.error,sizeof(s.error),"NEW_IMAGE_ROLLED_BACK");
    }
    s.busy=active();s.can_cancel=cancellable()&&!pending;s.window_open=esp_timer_get_time()<window_until;
    xSemaphoreGive(lock);return s;
}
cJSON *ota_service_lan_block(const char *token, uint32_t offset, uint32_t crc32,
                             uint8_t **data, size_t length, const char **error)
{
    if (!lock)
    {
        *error = "OTA_UNAVAILABLE";
        return NULL;
    }
    if (!data || !*data || length == 0 || length > AQM_OTA_LAN_BLOCK_SIZE ||
        offset % AQM_OTA_LAN_BLOCK_SIZE != 0)
    {
        *error = "CHUNK_OFFSET_OR_LENGTH";
        return NULL;
    }
    uint32_t crc = esp_rom_crc32_le(0, *data, (uint32_t)length);
    if (crc != crc32)
    {
        *error = "CHUNK_CRC32_MISMATCH";
        return NULL;
    }

    cJSON *out = NULL;
    xSemaphoreTake(lock, portMAX_DELAY);
    int token_diff = strcmp(token, session);
    if (token_diff || !*session || owner.usb)
    {
        *error = "OTA_SESSION_OR_SOURCE";
        goto done;
    }
    if (!lan_binary)
    {
        *error = "OTA_LAN_BINARY_MODE";
        goto done;
    }
    if (state == FAILED || state == ABORTED)
    {
        out = status();
        goto done;
    }
    if (offset >= total || length > total - offset ||
        (length != AQM_OTA_LAN_BLOCK_SIZE && length != total - offset))
    {
        *error = "CHUNK_OFFSET_OR_LENGTH";
        goto done;
    }
    uint32_t writing_end = committed + block.length;
    bool duplicate = (last_length && offset == last_offset && length == last_length && crc == last_crc) ||
                     (block.data && offset == committed && length == block.length && crc == block.crc) ||
                     (queued_block.data && offset == writing_end && length == queued_block.length && crc == queued_block.crc);
    if (duplicate && (state == RECEIVING || state == READY))
    {
        out = status();
        goto done;
    }
    if (state != RECEIVING || queued_block.data)
    {
        *error = "OTA_BUSY_OR_STATE";
        goto done;
    }
    if (offset != writing_end)
    {
        *error = "CHUNK_OFFSET_OR_LENGTH";
        goto done;
    }
    int64_t accepted_at_us = esp_timer_get_time();
    ota_block_t incoming = {.data = *data, .length = (uint32_t)length, .crc = crc,
                            .accepted_at_us = accepted_at_us};
    if (block.data)
    {
        queued_block = incoming;
    }
    else
    {
        bool queued = enqueue(JOB_WRITE);
        if (!queued)
        {
            *error = "OTA_BUSY";
            goto done;
        }
        block = incoming;
    }
    *data = NULL;
    out = status();
done:
    xSemaphoreGive(lock);
    return out;
}

cJSON *ota_service_command(const cJSON *q,ota_source_t source,const char **error) {
    if(!lock){*error="OTA_UNAVAILABLE";return NULL;}
    xSemaphoreTake(lock,portMAX_DELAY);
    const char *op=str(q,"op");cJSON *out=NULL;
    int begin_diff = strcmp(op, "ota.begin");
    if(begin_diff == 0)
    {
        const char *id = str(q, "client_request_id");
        const cJSON *manifest = cJSON_GetObjectItemCaseSensitive(q, "manifest");
        const cJSON *confirmation = cJSON_GetObjectItemCaseSensitive(q, "confirmation");
        const cJSON *stream_mode = cJSON_GetObjectItemCaseSensitive(q, "usb_stream");
        const cJSON *lan_mode = cJSON_GetObjectItemCaseSensitive(q, "lan_binary");
        bool confirmed = cJSON_IsTrue(confirmation);
        bool stream_requested = cJSON_IsTrue(stream_mode);
        bool stream_mode_valid = cJSON_IsBool(stream_mode);
        if ((stream_mode && !stream_mode_valid) || (stream_requested && !source.usb))
        {
            *error = "OTA_USB_STREAM_MODE";
            goto done;
        }
        bool lan_requested = cJSON_IsTrue(lan_mode);
        bool lan_mode_valid = cJSON_IsBool(lan_mode);
        if ((lan_mode && !lan_mode_valid) || (lan_requested && source.usb))
        {
            *error = "OTA_LAN_BINARY_MODE";
            goto done;
        }
        const char *version = str(manifest, "version");
        const char *hash = str(manifest, "sha256");
        const char *baseline = str(manifest, "baseline_id");
        const char *layout = str(manifest, "layout_id");
        const char *resource_hash = str(manifest, "resource_sha256");
        int baseline_diff = strcmp(baseline, AQM_OTA_BASELINE);
        int layout_diff = strcmp(layout, AQM_OTA_LAYOUT);
        int resource_diff = strcmp(resource_hash, resources);
        uint32_t size = 0;
        bool size_valid = integer(manifest, "size", &size);
        bool owner_matches = same_source(source);
        int request_diff = strcmp(id, request_id);
        bool existing_request = *session && request_diff == 0 && owner_matches;
        if (existing_request)
        {
            int version_diff = strcmp(version, target_version);
            int hash_diff = strcmp(hash, expected_hash);
            if(confirmed != desktop_confirmed || stream_requested != usb_stream || lan_requested != lan_binary ||
               !size_valid || size != total ||
               version_diff || hash_diff || baseline_diff || layout_diff || resource_diff)
            {
                *error = "OTA_REQUEST_ID_CONFLICT";
                goto done;
            }
        }
        if (!existing_request && (reserved || power_reserved || network_reserved))
        {
            *error = "OTA_BUSY";
            goto done;
        }
        if (!existing_request && !local_healthy)
        {
            *error = "LOCAL_SELF_TEST_REQUIRED";
            goto done;
        }
        int64_t now = esp_timer_get_time();
        if (!existing_request && !confirmed && now >= window_until)
        {
            *error = "PHYSICAL_WINDOW_REQUIRED";
            goto done;
        }
        uint32_t schema = 0;
        uint32_t config = 0;
        uint32_t protocol = 0;
        bool schema_valid = integer(manifest, "schema", &schema);
        bool config_valid = integer(manifest, "config_schema", &config);
        bool protocol_valid = integer(manifest, "ota_protocol", &protocol);
        const char *product = str(manifest, "product");
        const char *board = str(manifest, "board_id");
        const char *target = str(manifest, "target");
        int product_diff = strcmp(product, OTA_PRODUCT);
        int board_diff = strcmp(board, OTA_BOARD);
        int target_diff = strcmp(target, OTA_TARGET);
        bool hash_valid = digest_text(hash);
        bool resources_valid = digest_text(resources);
        size_t id_length = strlen(id);
        size_t version_length = strlen(version);
        bool version_valid = ota_version_valid(version, version_length);
        if (id_length == 0 || id_length >= sizeof(request_id) || !size_valid || size < CHUNK ||
            !schema_valid || schema != OTA_MANIFEST_SCHEMA || !config_valid || config != OTA_CONFIG_SCHEMA ||
            !protocol_valid || protocol != OTA_PROTOCOL || product_diff || board_diff || target_diff ||
            baseline_diff || layout_diff || !resources_valid || resource_diff || !hash_valid || !version_valid)
        {
            *error = "MANIFEST_BASELINE_OR_FORMAT";
            goto done;
        }
        const char *signature_error = verify_publisher_signature(manifest, size, version, version_length,
                                                                 hash, resource_hash);
        if (signature_error)
        {
            *error = signature_error;
            goto done;
        }
        if (existing_request)
        {
            out = status();
            goto done;
        }
        const esp_partition_t *p = esp_ota_get_next_update_partition(NULL);
        const esp_partition_t *running = esp_ota_get_running_partition();
        bool target_valid = valid_slot(p);
        bool running_valid = valid_slot(running);
        bool pending_verify = ota_service_pending_verify();
        if(!target_valid || !running_valid || size > p->size || pending_verify)
        {
            *error = "IMAGE_SIZE_OR_PENDING_VERIFY";
            goto done;
        }
        uint8_t token[16];
        bool entropy_ready = random_cb(token, sizeof(token));
        if(!entropy_ready)
        {
            *error = "OTA_ENTROPY_EXHAUSTED";
            goto done;
        }
        if(confirmed)
        {
            /* The worker takes this mutex before touching the session. A failed
             * queue send leaves the previous session and local window intact. */
            bool queued = enqueue(JOB_PREPARE);
            if(!queued)
            {
                *error = "OTA_BUSY";
                goto done;
            }
        }
        hex(token, sizeof(token), session);
        memcpy(request_id, id, id_length + 1);
        memcpy(target_version, version, version_length + 1);
        memcpy(expected_hash, hash, sizeof(expected_hash));
        owner = source;
        total = size;
        committed = 0;
        last_length = 0;
        last_hash[0] = 0;
        last_crc = 0;
        failure[0] = 0;
        desktop_confirmed = confirmed;
        usb_stream = stream_requested;
        lan_binary = lan_requested;
        memset(lan_completed, 0, sizeof(lan_completed));
        usb_disconnected = false;
        state = confirmed ? PREPARING : WAITING;
        reserved = true;
        xSemaphoreGive(session_started);
        partition = p;
        deadline = confirmed ? now + TIMEOUT_US : window_until;
        window_until = 0;
        out = status();
        goto done;
    }
    if(strcmp(str(q,"session"),session)||!*session){*error="OTA_SESSION_OR_SOURCE";goto done;}
    /* A USB reconnect changes its generation. It may observe the old session's
     * cleanup, but cannot resume writing, activate it, or cancel its worker. */
    if(!strcmp(op,"ota.status")&&(same_source(source)||(source.usb&&owner.usb))){out=status();goto done;}
    if(!same_source(source)){*error="OTA_SESSION_OR_SOURCE";goto done;}
    if (usb_disconnected)
    {
        *error = "USB_DISCONNECTED";
        goto done;
    }
    if(!strcmp(op,"ota.write")){
        if (usb_stream)
        {
            *error = "OTA_USB_STREAM_MODE";
            goto done;
        }
        if (lan_binary)
        {
            *error = "OTA_LAN_BINARY_MODE";
            goto done;
        }
        uint32_t offset,length;const char *hash=str(q,"sha256"),*data=str(q,"data");
        if(!integer(q,"offset",&offset)||!integer(q,"length",&length)||!length||length>CHUNK||!digest_text(hash)||strlen(data)!=(size_t)length*2){*error="CHUNK_FORMAT";goto done;}
        int previous_hash = strcmp(hash, last_hash);
        int writing_hash = strcmp(hash, block.hash);
        int queued_hash = strcmp(hash, queued_block.hash);
        bool duplicate = (last_length && offset == last_offset && length == last_length && previous_hash == 0) ||
                         (offset == committed && length == block.length && writing_hash == 0) ||
                         (offset == committed + block.length && length == queued_block.length && queued_hash == 0);
        if (state != RECEIVING && !(state == READY && duplicate && !pending))
        {
            *error = "OTA_BUSY_OR_STATE";
            goto done;
        }
        uint32_t accepted = committed + block.length + queued_block.length;
        if (!duplicate && (offset != accepted || offset > total || length > total - offset ||
            (length != CHUNK && offset + length != total)))
        {
            *error = "CHUNK_OFFSET_OR_LENGTH";
            goto done;
        }
        if (!duplicate && queued_block.data)
        {
            *error = "OTA_BUSY_OR_STATE";
            goto done;
        }
        ota_block_t incoming = {.length = length};
        incoming.data = malloc(length);
        if (!incoming.data)
        {
            *error = "OTA_NO_MEMORY";
            goto done;
        }
        uint8_t digest[32];
        size_t written = 0;
        bool decoded = unhex(data, incoming.data, length);
        psa_status_t hashed = PSA_ERROR_INVALID_ARGUMENT;
        if (decoded)
        {
            hashed = psa_hash_compute(PSA_ALG_SHA_256, incoming.data, length, digest, sizeof(digest), &written);
        }
        if (!decoded || hashed != PSA_SUCCESS || written != sizeof(digest))
        {
            free(incoming.data);
            *error = "CHUNK_HEX";
            goto done;
        }
        hex(digest, sizeof(digest), incoming.hash);
        int mismatch = strcmp(incoming.hash, hash);
        if (mismatch != 0 || duplicate)
        {
            free(incoming.data);
            if (mismatch != 0)
            {
                *error = "CHUNK_SHA256_MISMATCH";
            }
            else
            {
                out = status();
            }
            goto done;
        }
        if (block.data)
        {
            queued_block = incoming;
        }
        else
        {
            bool enqueued = enqueue(JOB_WRITE);
            if (!enqueued)
            {
                free(incoming.data);
                *error = "OTA_BUSY";
                goto done;
            }
            block = incoming;
        }
        out = status();
        goto done;
    }
    if(!strcmp(op,"ota.finalize")){
        if(state==READY||state==VERIFYING){out=status();goto done;}
        if(state!=RECEIVING||pending||committed!=total){*error="OTA_INCOMPLETE_OR_BUSY";goto done;}
        if(enqueue(JOB_FINALIZE)){state=VERIFYING;out=status();}else *error="OTA_BUSY";
    } else if(!strcmp(op,"ota.activate")){
        if(state==ACTIVATING||state==REBOOTING){out=status();goto done;}
        if(state!=READY||pending||!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(q,"confirmation"))){*error="OTA_READY_CONFIRMATION_REQUIRED";goto done;}
        if(enqueue(JOB_ACTIVATE)){state=ACTIVATING;out=status();}else *error="OTA_BUSY";
    } else if(!strcmp(op,"ota.abort")){
        if(state==ABORTED||state==ABORTING||state==FAILED){out=status();goto done;}
        if(!cancellable()||pending){*error="OTA_CANNOT_CANCEL";goto done;}
        if(enqueue(JOB_ABORT)){state=ABORTING;out=status();}else *error="OTA_BUSY";
    } else *error="UNKNOWN_OPERATION";
done:
    publish_state_and_unlock();
    return out;
}
void ota_service_add_identity(cJSON *o)
{
    /* Read-only recovery evidence is available through hello even when the
     * client lost its session/lease. Never grant ownership to a new source. */
    const char *reported_boot_state = "local_check";
    uint32_t failed_checks = 0;
    if(lock)
    {
        xSemaphoreTake(lock,portMAX_DELAY);
        cJSON_AddBoolToObject(o,"busy",reserved);cJSON_AddBoolToObject(o,"pending",pending);
        cJSON_AddStringToObject(o,"state",names[state]);
        reported_boot_state = boot_state;
        failed_checks = boot_failed_checks;
        xSemaphoreGive(lock);
    }
    cJSON_AddNumberToObject(o, "ota_protocol", OTA_PROTOCOL);
    cJSON_AddStringToObject(o, "product", OTA_PRODUCT);
    cJSON_AddStringToObject(o, "board_id", OTA_BOARD);
    cJSON_AddStringToObject(o, "target", OTA_TARGET);
    cJSON_AddStringToObject(o,"baseline_id",AQM_OTA_BASELINE);cJSON_AddStringToObject(o,"layout_id",AQM_OTA_LAYOUT);
    cJSON_AddNumberToObject(o, "config_schema", OTA_CONFIG_SCHEMA);
    cJSON_AddStringToObject(o, "resource_sha256", resources);
    cJSON_AddStringToObject(o,"running_sha256",running_hash);cJSON_AddStringToObject(o,"running_version",esp_app_get_description()->version);
    cJSON_AddStringToObject(o,"boot_id",boot_id);
    cJSON_AddStringToObject(o, "boot_state", reported_boot_state);
    static const struct
    {
        uint32_t mask;
        const char *key;
    } checks[] = {
        {OTA_BOOT_UI, "ui"},
        {OTA_BOOT_FONTS, "fonts"},
        {OTA_BOOT_RESOURCES, "resources"},
        {OTA_BOOT_SETTINGS, "settings"},
        {OTA_BOOT_MANAGEMENT, "management"},
        {OTA_BOOT_HEAP, "heap"},
    };
    cJSON *failed = cJSON_AddArrayToObject(o, "boot_failed_checks");
    if(failed)
    {
        for(size_t i = 0; i < sizeof(checks) / sizeof(checks[0]); i++)
        {
            if(failed_checks & checks[i].mask)
            {
                cJSON *key = cJSON_CreateString(checks[i].key);
                cJSON_AddItemToArray(failed, key);
            }
        }
    }
    cJSON_AddStringToObject(o,"last_target_sha256",boot_target);
    const esp_partition_t *run=esp_ota_get_running_partition(),*boot=esp_ota_get_boot_partition();
    cJSON_AddStringToObject(o,"running_slot",run?run->label:"");cJSON_AddStringToObject(o,"boot_slot",boot?boot->label:"");
    cJSON_AddBoolToObject(o, "desktop_confirmation", true);
    cJSON_AddBoolToObject(o, "usb_stream_v2", true);
    cJSON_AddBoolToObject(o, "lan_binary_v1", true);
    cJSON_AddBoolToObject(o, "ota_signed_release", *publisher_key_sha256 != '\0');
    cJSON_AddStringToObject(o, "signature_algorithm", OTA_SIGNATURE_ALGORITHM);
    cJSON_AddStringToObject(o, "signing_key_sha256", publisher_key_sha256);
}
bool ota_service_pending_verify(void) {
    esp_ota_img_states_t s;const esp_partition_t *p=esp_ota_get_running_partition();
    return p&&esp_ota_get_state_partition(p,&s)==ESP_OK&&s==ESP_OTA_IMG_PENDING_VERIFY;
}
static esp_err_t boot_check(bool healthy, uint32_t failed_checks)
{
    if(!lock)
    {
        return ESP_ERR_INVALID_STATE;
    }

    bool pending_verify = ota_service_pending_verify();
    esp_err_t result = healthy ? ESP_OK : ESP_ERR_INVALID_STATE;
    if(healthy && pending_verify)
    {
        result = esp_ota_mark_app_valid_cancel_rollback();
        if(result == ESP_OK)
        {
            (void)event_save(running_hash, "confirmed");
        }
    }

    xSemaphoreTake(lock, portMAX_DELAY);
    local_healthy = result == ESP_OK;
    boot_failed_checks = failed_checks;
    int rollback_state = strcmp(boot_state, "rolled_back");
    if(!local_healthy)
    {
        boot_state = "failed";
    }
    else if(pending_verify || rollback_state != 0)
    {
        boot_state = "confirmed";
    }
    xSemaphoreGive(lock);

    if(!healthy && pending_verify)
    {
        bool can_rollback = esp_ota_check_rollback_is_possible();
        if(can_rollback)
        {
            result = esp_ota_mark_app_invalid_rollback_and_reboot();
        }
    }
    return result;
}

esp_err_t ota_service_boot_check_report(uint32_t failed_checks)
{
    esp_err_t result = boot_check(failed_checks == 0, failed_checks);
    return result;
}

esp_err_t ota_service_boot_check(bool healthy)
{
    esp_err_t result = boot_check(healthy, 0);
    return result;
}
