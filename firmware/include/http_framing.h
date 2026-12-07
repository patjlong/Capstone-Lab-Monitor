#pragma once

#include <stddef.h>
#include <stdint.h>

#include "telemetry_model.h"

namespace llm {

constexpr size_t HTTP_MAX_HEADER_LINE_BYTES = 512;
constexpr size_t HTTP_MAX_HEADER_LINES = 48;
constexpr size_t HTTP_MAX_HEADER_TOTAL_BYTES = 4096;

class ByteStream {
public:
    virtual ~ByteStream() = default;
    virtual bool connected() = 0;
    virtual int available() = 0;
    virtual int read_byte() = 0;
    virtual int read_bytes(uint8_t* dst, size_t max_len) = 0;
    virtual uint32_t now_ms() = 0;
    virtual void sleep_ms(uint32_t ms) = 0;
    virtual bool aborted() { return false; }
};

struct HttpResponseMeta {
    int status_code = 0;
    bool is_redirect = false;
    bool has_content_type = false;
    bool content_type_json = false;
    bool has_content_encoding = false;
    bool content_encoding_identity = true;
    bool has_transfer_encoding = false;
    bool transfer_encoding_identity = true;
    bool has_content_length = false;
    size_t content_length = 0;
    size_t header_bytes = 0;
    size_t header_lines = 0;
};

// Reads and strictly validates a bounded HTTP/1.x response (status line, headers, and body <= 8192B).
// Returns true iff status==200, framing/content headers are valid, and complete body was read within deadline.
bool read_bounded_http_response(
    ByteStream& stream,
    uint32_t deadline_ms,
    char* body_out,
    size_t body_cap,
    size_t& body_len_out,
    HttpResponseMeta& meta_out,
    char* err_out,
    size_t err_len);

}  // namespace llm
