#pragma once
/* Test platform adapter: PSA-shaped API backed by Windows CNG, not a mock cipher.
 * Production builds use ESP-IDF PSA. NVS durability and ESP hardware crypto remain hardware tests. */
#include <windows.h>
#include <bcrypt.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
typedef int psa_status_t;
typedef struct {BCRYPT_ALG_HANDLE alg;BCRYPT_KEY_HANDLE key;} *psa_key_id_t;
typedef struct { int type; } psa_key_attributes_t;
#define PSA_KEY_ATTRIBUTES_INIT {0}
#define PSA_SUCCESS 0
#define PSA_ERROR_INVALID_SIGNATURE (-149)
#define PSA_ALG_SHA_256 1
#define PSA_ALG_GCM 2
#define PSA_KEY_TYPE_AES 3
#define PSA_KEY_USAGE_ENCRYPT 4
#define PSA_KEY_USAGE_DECRYPT 8
#define PSA_ECC_FAMILY_SECP_R1 1
#define PSA_KEY_TYPE_ECC_PUBLIC_KEY(family) (10 + (family))
#define PSA_ALG_ECDSA(hash) (20 + (hash))
#define PSA_KEY_USAGE_VERIFY_MESSAGE 32
static inline int psa_crypto_init(void){return 0;}
static inline void psa_set_key_type(psa_key_attributes_t *attributes, int type)
{
    attributes->type = type;
}
static inline void psa_set_key_bits(psa_key_attributes_t *attributes, int bits)
{
    (void)attributes;
    (void)bits;
}
static inline void psa_set_key_algorithm(psa_key_attributes_t *attributes, int algorithm)
{
    (void)attributes;
    (void)algorithm;
}
static inline void psa_set_key_usage_flags(psa_key_attributes_t *attributes, int flags)
{
    (void)attributes;
    (void)flags;
}
static inline int psa_import_p256_key(const uint8_t *bytes, size_t n, psa_key_id_t *out)
{
    if (n != 65 || bytes[0] != 4)
    {
        return -1;
    }
    psa_key_id_t id = calloc(1, sizeof(*id));
    if (!id)
    {
        return -1;
    }
    struct
    {
        BCRYPT_ECCKEY_BLOB header;
        uint8_t xy[64];
    } blob = {{BCRYPT_ECDSA_PUBLIC_P256_MAGIC, 32}, {0}};
    memcpy(blob.xy, bytes + 1, sizeof(blob.xy));
    NTSTATUS status = BCryptOpenAlgorithmProvider(&id->alg, BCRYPT_ECDSA_P256_ALGORITHM, NULL, 0);
    if (status == 0)
    {
        status = BCryptImportKeyPair(id->alg, NULL, BCRYPT_ECCPUBLIC_BLOB, &id->key,
                                     (PUCHAR)&blob, sizeof(blob), 0);
    }
    if (status != 0)
    {
        if (id->alg)
        {
            BCryptCloseAlgorithmProvider(id->alg, 0);
        }
        free(id);
        return -1;
    }
    *out = id;
    return PSA_SUCCESS;
}
static inline int psa_import_key(psa_key_attributes_t *attributes, const uint8_t *bytes,
                                 size_t length, psa_key_id_t *out)
{
    if (attributes->type == PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1))
    {
        int result = psa_import_p256_key(bytes, length, out);
        return result;
    }
    psa_key_id_t id = calloc(1, sizeof(*id));
    if (!id)
    {
        return -1;
    }
    NTSTATUS status = BCryptOpenAlgorithmProvider(&id->alg, BCRYPT_AES_ALGORITHM, NULL, 0);
    if (status == 0)
    {
        status = BCryptSetProperty(id->alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM,
                                   sizeof(BCRYPT_CHAIN_MODE_GCM), 0);
    }
    if (status == 0)
    {
        status = BCryptGenerateSymmetricKey(id->alg, &id->key, NULL, 0, (PUCHAR)bytes,
                                             (ULONG)length, 0);
    }
    if (status != 0)
    {
        if (id->alg)
        {
            BCryptCloseAlgorithmProvider(id->alg, 0);
        }
        free(id);
        return -1;
    }
    *out = id;
    return PSA_SUCCESS;
}
static inline void psa_destroy_key(psa_key_id_t id){BCryptDestroyKey(id->key);BCryptCloseAlgorithmProvider(id->alg,0);free(id);}
static inline int psa_hash_compute(int a,const void *b,size_t n,uint8_t *out,size_t cap,size_t *written){(void)a;if(cap<32)return -1;BCRYPT_ALG_HANDLE alg;if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,NULL,0))return -1;NTSTATUS e=BCryptHash(alg,NULL,0,(PUCHAR)b,(ULONG)n,out,32);BCryptCloseAlgorithmProvider(alg,0);*written=32;return e==0?0:-1;}
static inline int psa_verify_message(psa_key_id_t id, int algorithm, const uint8_t *message,
                                     size_t length, const uint8_t *signature, size_t signature_length)
{
    if (algorithm != PSA_ALG_ECDSA(PSA_ALG_SHA_256) || signature_length != 64)
    {
        return PSA_ERROR_INVALID_SIGNATURE;
    }
    uint8_t digest[32];
    size_t written = 0;
    int result = psa_hash_compute(PSA_ALG_SHA_256, message, length, digest, sizeof(digest), &written);
    if (result != PSA_SUCCESS || written != sizeof(digest))
    {
        return -1;
    }
    NTSTATUS status = BCryptVerifySignature(id->key, NULL, digest, sizeof(digest),
                                            (PUCHAR)signature, (ULONG)signature_length, 0);
    return status == 0 ? PSA_SUCCESS : PSA_ERROR_INVALID_SIGNATURE;
}
static inline int psa_aead_encrypt(psa_key_id_t id,int a,const uint8_t *nonce,size_t nn,const uint8_t *aad,size_t an,const uint8_t *in,size_t n,uint8_t *out,size_t cap,size_t *written){(void)a;if(cap<n+16)return -1;BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;BCRYPT_INIT_AUTH_MODE_INFO(info);info.pbNonce=(PUCHAR)nonce;info.cbNonce=(ULONG)nn;info.pbAuthData=(PUCHAR)aad;info.cbAuthData=(ULONG)an;info.pbTag=out+n;info.cbTag=16;ULONG size=0;NTSTATUS e=BCryptEncrypt(id->key,(PUCHAR)in,(ULONG)n,&info,NULL,0,out,(ULONG)n,&size,0);*written=size+16;return e==0?0:-1;}
static inline int psa_aead_decrypt(psa_key_id_t id, int a, const uint8_t *nonce, size_t nn,
                                   const uint8_t *aad, size_t an, const uint8_t *in, size_t n,
                                   uint8_t *out, size_t cap, size_t *written)
{
    (void)a;
    if (n < 16 || cap < n - 16)
    {
        return -1;
    }
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = (PUCHAR)nonce;
    info.cbNonce = (ULONG)nn;
    info.pbAuthData = (PUCHAR)aad;
    info.cbAuthData = (ULONG)an;
    info.pbTag = (PUCHAR)(in + n - 16);
    info.cbTag = 16;
    ULONG size = 0;
    NTSTATUS status = BCryptDecrypt(id->key, (PUCHAR)in, (ULONG)n - 16, &info, NULL, 0,
                                    out, (ULONG)cap, &size, 0);
    *written = size;
    if (status == 0)
    {
        return PSA_SUCCESS;
    }
    if ((uint32_t)status == 0xC000A002u)
    {
        return PSA_ERROR_INVALID_SIGNATURE;
    }
    return -1;
}
