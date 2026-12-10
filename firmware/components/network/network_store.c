#include "network_store.h"
#include "device_storage.h"
#ifdef ESP_PLATFORM
#include "ota_service.h"
#include "esp_vfs_fat.h"
#endif
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifndef NETWORK_CONFIG_DIR
#define NETWORK_CONFIG_DIR "/cfg/config"
#endif
#define CURRENT NETWORK_CONFIG_DIR "/wifi.conf"
#define BACKUP NETWORK_CONFIG_DIR "/wifi.conf.bak"
#define TEMP NETWORK_CONFIG_DIR "/wifi.conf.tmp"
static bool read_file(const char *path, network_credentials_t *out, bool *missing)
{
    FILE *f = fopen(path, "rb");
    if (missing)
    {
        *missing = !f && errno == ENOENT;
    }
    if (!f)
    {
        return false;
    }
    char data[385];
    size_t n = fread(data, 1, sizeof(data), f);
    bool good = !ferror(f) && n < sizeof(data);
    fclose(f);
    if (!good)
    {
        return false;
    }
    while (n && (data[n - 1] == '\n' || data[n - 1] == '\r'))
    {
        n--;
    }
    bool parsed = net_parse_credentials(data, n, out);
    return parsed;
}
esp_err_t network_store_load_status(network_credentials_t *out, bool *confirmed_missing)
{
    if (confirmed_missing)
    {
        *confirmed_missing = false;
    }
    if (!out)
    {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    esp_err_t ret = device_storage_config_begin(100);
    if (ret != ESP_OK)
    {
        return ret;
    }
    bool current_missing = false;
    bool backup_missing = false;
    bool found = read_file(CURRENT, out, &current_missing);
    if (!found)
    {
        found = read_file(BACKUP, out, &backup_missing);
    }
    device_storage_config_end();
    if (confirmed_missing)
    {
        *confirmed_missing = current_missing && backup_missing;
    }
    return found ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t network_store_load(network_credentials_t *out)
{
    esp_err_t ret = network_store_load_status(out, NULL);
    return ret;
}
esp_err_t network_store_save(const network_credentials_t *c) {
#ifdef ESP_PLATFORM
    if(ota_service_busy())return ESP_ERR_INVALID_STATE;
#endif
    char encoded[384];
    if (!net_encode_credentials(c, encoded, sizeof(encoded)))
        return ESP_ERR_INVALID_ARG;
    esp_err_t ret = device_storage_config_begin(250);
    if (ret != ESP_OK)
        return ret;
#ifdef ESP_PLATFORM
    uint64_t total_bytes,free_bytes;
    if(ota_service_busy()||esp_vfs_fat_info("/cfg",&total_bytes,&free_bytes)!=ESP_OK||free_bytes<65536+12288){
        memset(encoded,0,sizeof(encoded));device_storage_config_end();return ESP_ERR_NO_MEM;
    }
#endif
    if (mkdir(NETWORK_CONFIG_DIR, 0700) != 0 && errno != EEXIST) {
        ret = ESP_FAIL;
        goto done;
    }
    FILE *f = fopen(TEMP, "wb");
    if (!f) {
        ret = ESP_FAIL;
        goto done;
    }
    size_t length = strlen(encoded);
    bool written = fwrite(encoded, 1, length, f) == length;
    if (written)
        written = fflush(f) == 0;
    if (written)
        written = fsync(fileno(f)) == 0;
    if (fclose(f) != 0)
        written = false;
    network_credentials_t check;
    if (!written || !read_file(TEMP, &check, NULL) || strcmp(check.ssid, c->ssid) ||
        strcmp(check.password, c->password)) {
        ret = ESP_FAIL;
        remove(TEMP);
        goto done;
    }
    /* Existing valid credentials survive until the replacement is verified and promoted. */
    network_credentials_t old;
    bool previous = read_file(CURRENT, &old, NULL);
    if (previous) {
        if (remove(BACKUP) != 0 && errno != ENOENT) {
            ret = ESP_FAIL;
            goto done;
        }
        if (rename(CURRENT, BACKUP) != 0) {
            ret = ESP_FAIL;
            goto done;
        }
    } else if (remove(CURRENT) != 0 && errno != ENOENT) {
        ret = ESP_FAIL;
        goto done;
    }
    if (rename(TEMP, CURRENT) != 0) {
        if (previous)
            (void)rename(BACKUP, CURRENT);
        ret = ESP_FAIL;
        goto done;
    }
    ret = ESP_OK;
done:
    memset(encoded, 0, sizeof(encoded));
    device_storage_config_end();
    return ret;
}
