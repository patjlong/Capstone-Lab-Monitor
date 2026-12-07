#pragma once

#include "md.h"
#include <string.h>

inline int mbedtls_pkcs5_pbkdf2_hmac(
    mbedtls_md_context_t*,
    const unsigned char* password, size_t plen,
    const unsigned char* salt, size_t slen,
    unsigned int iterations,
    uint32_t keylen, unsigned char* output) {
    // Host deterministic KDF shim for unit testing CredVault wrapping/auth logic
    uint64_t h[4] = {
        0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL,
        0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL
    };
    for (size_t i = 0; i < plen; ++i) {
        h[i % 4] = (h[i % 4] * 1099511628211ULL) ^ password[i] ^ (i * 31ULL);
    }
    for (size_t i = 0; i < slen; ++i) {
        h[(i + 1) % 4] = (h[(i + 1) % 4] * 1099511628211ULL) ^ salt[i] ^ (i * 17ULL);
    }
    h[0] ^= iterations;
    for (int r = 0; r < 8; ++r) {
        h[r % 4] ^= (h[(r + 1) % 4] << 13) | (h[(r + 1) % 4] >> 51);
        h[r % 4] *= 0x9e3779b97f4a7c15ULL;
    }
    for (uint32_t i = 0; i < keylen; ++i) {
        output[i] = static_cast<unsigned char>((h[(i / 8) % 4] >> ((i % 8) * 8)) & 0xFF);
    }
    return 0;
}
