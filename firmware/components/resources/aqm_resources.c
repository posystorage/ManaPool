#include "aqm_resources.h"
#include "esp_partition.h"
#include "psa/crypto.h"
#include <stdint.h>
#include <string.h>

static const uint8_t *image;
static esp_partition_mmap_handle_t mapping;
static uint32_t count;
static uint32_t u32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}
static bool hash_matches(const void *p, size_t n, const uint8_t *expected) {
    uint8_t hash[32];
    size_t length=0;
    return psa_hash_compute(PSA_ALG_SHA_256,p,n,hash,sizeof(hash),&length)==PSA_SUCCESS &&
        length==sizeof(hash) && memcmp(hash, expected, sizeof(hash))==0;
}
bool aqm_resources_ready(void) { return image != NULL; }
const char *aqm_resources_hash(void) { return image ? AQM_RESOURCE_SHA256 : ""; }
esp_err_t aqm_resources_init(void) {
    if(image) return ESP_OK;
    if(psa_crypto_init()!=PSA_SUCCESS) return ESP_FAIL;
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "resources");
    if(!p || p->address != 0x820000 || p->size != 0x700000 || AQM_RESOURCE_SIZE > p->size)
        return ESP_ERR_INVALID_SIZE;
    const void *mapped = NULL;
    esp_err_t err = esp_partition_mmap(p, 0, AQM_RESOURCE_SIZE, ESP_PARTITION_MMAP_DATA, &mapped, &mapping);
    if(err != ESP_OK) return err;
    const uint8_t *b = mapped;
    uint32_t n = u32(b+12), total = u32(b+16), index = u32(b+20);
    uint8_t expected[32];
    const char *hex = AQM_RESOURCE_SHA256;
    for(unsigned i=0;i<32;i++) {
        unsigned a = hex[i*2], c = hex[i*2+1];
        expected[i] = ((a <= '9' ? a-'0' : a-'a'+10)<<4) | (c <= '9' ? c-'0' : c-'a'+10);
    }
    bool ok = memcmp(b,"AQMRES1\0",8)==0 && u32(b+8)==1 && n>0 && n<=64 &&
        total==AQM_RESOURCE_SIZE && index==n*64 && 64+index<=total &&
        hash_matches(b,total,expected) && hash_matches(b+64,total-64,b+24);
    uint32_t end = 64+index;
    for(uint32_t i=0;ok && i<n;i++) {
        const uint8_t *e = b+64+i*64;
        uint32_t off=u32(e+24), size=u32(e+28);
        ok = e[0] && memchr(e,0,24) && off%4==0 && off>=end && off<=total && size<=total-off;
        for(uint32_t j=0;ok && j<i;j++) ok = strncmp((const char *)e,(const char *)(b+64+j*64),24)!=0;
        if(ok) ok=hash_matches(b+off,size,e+32);
        end=off+size;
    }
    if(!ok) { esp_partition_munmap(mapping); return ESP_ERR_INVALID_CRC; }
    count=n;
    image=b;
    return ESP_OK;
}
bool aqm_resource_find(const char *name, const void **data, size_t *size) {
    if(!image || !name || !data || !size) return false;
    for(uint32_t i=0;i<count;i++) {
        const uint8_t *e=image+64+i*64;
        if(strcmp(name,(const char *)e)==0) {
            *data=image+u32(e+24); *size=u32(e+28); return true;
        }
    }
    return false;
}
