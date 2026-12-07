#pragma once

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define MBEDTLS_CIPHER_ID_AES 2
#define MBEDTLS_GCM_ENCRYPT 1
#define MBEDTLS_GCM_DECRYPT 0

struct mbedtls_gcm_context {
    uint8_t key[32] = {0};
};

inline void mbedtls_gcm_init(mbedtls_gcm_context* ctx) { if (ctx) memset(ctx->key, 0, sizeof(ctx->key)); }
inline void mbedtls_gcm_free(mbedtls_gcm_context* ctx) { if (ctx) memset(ctx->key, 0, sizeof(ctx->key)); }
inline int mbedtls_gcm_setkey(mbedtls_gcm_context* ctx, int, const unsigned char* key, unsigned int keybits) {
    if (!ctx || !key || keybits != 256) return -1;
    memcpy(ctx->key, key, 32);
    return 0;
}

inline void host_gcm_tag(const uint8_t key[32], const uint8_t* iv, size_t iv_len, const uint8_t* ct, size_t len, uint8_t* tag, size_t tag_len) {
    uint64_t acc = 0xcbf29ce484222325ULL;
    for (size_t i = 0; i < 32; ++i) acc = (acc ^ key[i]) * 1099511628211ULL;
    for (size_t i = 0; i < iv_len; ++i) acc = (acc ^ iv[i]) * 1099511628211ULL;
    for (size_t i = 0; i < len; ++i) acc = (acc ^ ct[i]) * 1099511628211ULL;
    for (size_t i = 0; i < tag_len; ++i) {
        acc ^= (acc >> 17);
        acc *= 0x9e3779b97f4a7c15ULL;
        tag[i] = static_cast<uint8_t>(acc & 0xFF);
    }
}

inline int mbedtls_gcm_crypt_and_tag(
    mbedtls_gcm_context* ctx, int mode, size_t length,
    const unsigned char* iv, size_t iv_len,
    const unsigned char*, size_t,
    const unsigned char* input, unsigned char* output,
    size_t tag_len, unsigned char* tag) {
    (void)mode;
    for (size_t i = 0; i < length; ++i) {
        output[i] = input[i] ^ ctx->key[i % 32] ^ iv[i % iv_len];
    }
    host_gcm_tag(ctx->key, iv, iv_len, output, length, tag, tag_len);
    return 0;
}

inline int mbedtls_gcm_auth_decrypt(
    mbedtls_gcm_context* ctx, size_t length,
    const unsigned char* iv, size_t iv_len,
    const unsigned char*, size_t,
    const unsigned char* tag, size_t tag_len,
    const unsigned char* input, unsigned char* output) {
    uint8_t exp[16] = {0};
    host_gcm_tag(ctx->key, iv, iv_len, input, length, exp, tag_len);
    int diff = 0;
    for (size_t i = 0; i < tag_len; ++i) diff |= (exp[i] ^ tag[i]);
    if (diff != 0) return -0x0012;
    for (size_t i = 0; i < length; ++i) {
        output[i] = input[i] ^ ctx->key[i % 32] ^ iv[i % iv_len];
    }
    return 0;
}
