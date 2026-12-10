/* Run the actual device resource validator against a host-mapped image.
 * Windows BCrypt supplies only the SHA primitive; all parsing is device code. */
#include "aqm_resources.h"
#include "esp_partition.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <bcrypt.h>
static uint8_t *bytes;
static size_t length;
static bool unmapped;
static esp_partition_t partition={0x820000,0x700000};
int psa_crypto_init(void) { return 0; }
int psa_hash_compute(int algorithm,const uint8_t *data,size_t size,uint8_t *hash,size_t capacity,size_t *out) {
    assert(algorithm==1 && capacity==32 && size<=0x700000);
    BCRYPT_ALG_HANDLE alg;
    assert(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,NULL,0)==0);
    NTSTATUS status=BCryptHash(alg,NULL,0,(PUCHAR)data,(ULONG)size,hash,32);
    BCryptCloseAlgorithmProvider(alg,0);
    *out=32; return status==0 ? 0 : -1;
}
const esp_partition_t *esp_partition_find_first(int type,int sub,const char *name) {
    assert(type==1 && sub==0x40 && !strcmp(name,"resources")); return &partition;
}
esp_err_t esp_partition_mmap(const esp_partition_t *p,size_t off,size_t size,int kind,const void **ptr,esp_partition_mmap_handle_t *handle) {
    assert(p==&partition && off==0 && kind==0);
    if(size>length) return ESP_ERR_INVALID_SIZE;
    *ptr=bytes; *handle=1; return ESP_OK;
}
void esp_partition_munmap(esp_partition_mmap_handle_t handle) { assert(handle==1); unmapped=true; }
int main(int argc,char **argv) {
    if(argc==2 && !strcmp(argv[1],"--hash-capacity")) {
        uint8_t *full=calloc(1,0x700000),hash[32];size_t written=0;assert(full);
        assert(psa_hash_compute(1,full,0x700000,hash,sizeof(hash),&written)==0 && written==32);
        free(full);puts("PASS resource hash adapter accepts exactly 7MiB");return 0;
    }
    assert(argc==3);
    FILE *file=fopen(argv[1],"rb"); assert(file);
    fseek(file,0,SEEK_END); length=ftell(file); rewind(file);
    bytes=malloc(length); assert(bytes); assert(fread(bytes,1,length,file)==length); fclose(file);
    bool valid=!strcmp(argv[2],"valid");
    if(!strcmp(argv[2],"corrupt")) bytes[length-1]^=1;
    else if(!strcmp(argv[2],"wrong-layout")) partition.address=0x830000;
    else if(!strcmp(argv[2],"truncated")) length--;
    else assert(valid);
    esp_err_t result=aqm_resources_init();
    assert((result==ESP_OK)==valid);
    assert(aqm_resources_ready()==valid);
    assert(!strcmp(aqm_resources_hash(),valid ? AQM_RESOURCE_SHA256 : ""));
    const void *ptr=NULL; size_t size=0;
    assert(aqm_resource_find("font/40",&ptr,&size)==valid);
    if(valid) assert(size>1000000 && aqm_resources_init()==ESP_OK);
    if(!strcmp(argv[2],"corrupt")) assert(unmapped);
    printf("PASS actual resource validator: %s (%d)\n",argv[2],result);
    free(bytes); return 0;
}
