#pragma once

#include <stdint.h>
#include <stddef.h>

typedef enum { MBEDTLS_MD_SHA256 = 6 } mbedtls_md_type_t;
struct mbedtls_md_info_t { int dummy; };
struct mbedtls_md_context_t { int dummy; };

inline const mbedtls_md_info_t* mbedtls_md_info_from_type(mbedtls_md_type_t) {
    static mbedtls_md_info_t info{1};
    return &info;
}
inline void mbedtls_md_init(mbedtls_md_context_t*) {}
inline int mbedtls_md_setup(mbedtls_md_context_t*, const mbedtls_md_info_t*, int) { return 0; }
inline void mbedtls_md_free(mbedtls_md_context_t*) {}
