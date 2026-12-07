#include "http_framing.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace llm {

namespace {

bool deadline_expired(uint32_t now_ms, uint32_t deadline_ms) {
    return static_cast<int32_t>(now_ms - deadline_ms) >= 0;
}

bool eq_ci(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (tolower(static_cast<unsigned char>(*a)) !=
            tolower(static_cast<unsigned char>(*b))) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

bool starts_with_ci(const char* s, const char* prefix) {
    if (!s || !prefix) return false;
    while (*prefix) {
        if (tolower(static_cast<unsigned char>(*s)) !=
            tolower(static_cast<unsigned char>(*prefix))) {
            return false;
        }
        ++s;
        ++prefix;
    }
    return true;
}

void trim_ows(char* s) {
    if (!s) return;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
    size_t start = 0;
    while (s[start] == ' ' || s[start] == '\t') {
        ++start;
    }
    if (start > 0) {
        memmove(s, s + start, len - start + 1);
    }
}

enum LineReadStatus {
    LINE_OK = 0,
    LINE_EOF,
    LINE_TIMEOUT,
    LINE_ABORTED,
    LINE_TOO_LONG,
    LINE_HEADER_BUDGET
};

LineReadStatus read_bounded_line(
    ByteStream& stream,
    uint32_t deadline_ms,
    char* out,
    size_t max_line,
    size_t& total_hdr_bytes,
    size_t max_total_hdr_bytes) {
    size_t pos = 0;
    bool got_lf = false;

    for (;;) {
        if (stream.aborted()) {
            out[0] = '\0';
            return LINE_ABORTED;
        }
        if (deadline_expired(stream.now_ms(), deadline_ms)) {
            out[0] = '\0';
            return LINE_TIMEOUT;
        }
        if (stream.available() > 0) {
            int ch = stream.read_byte();
            if (ch < 0) {
                continue;
            }
            if (total_hdr_bytes >= max_total_hdr_bytes) {
                out[0] = '\0';
                return LINE_HEADER_BUDGET;
            }
            ++total_hdr_bytes;

            if (ch == '\n') {
                got_lf = true;
                break;
            }
            if (ch == '\0') {
                out[0] = '\0';
                return LINE_TOO_LONG;
            }
            if (pos + 1 >= max_line) {
                out[0] = '\0';
                return LINE_TOO_LONG;
            }
            out[pos++] = static_cast<char>(ch);
        } else {
            if (!stream.connected()) {
                break;
            }
            stream.sleep_ms(5);
        }
    }

    if (!got_lf && pos == 0) {
        out[0] = '\0';
        return LINE_EOF;
    }
    if (!got_lf) {
        out[0] = '\0';
        return LINE_EOF;
    }
    if (pos > 0 && out[pos - 1] == '\r') {
        --pos;
    }
    out[pos] = '\0';
    return LINE_OK;
}

bool parse_status_line(const char* line, int& code_out) {
    code_out = 0;
    if (!line) return false;
    if (strncmp(line, "HTTP/1.1 ", 9) != 0 && strncmp(line, "HTTP/1.0 ", 9) != 0) {
        return false;
    }
    const char* p = line + 9;
    if (!isdigit(static_cast<unsigned char>(p[0])) ||
        !isdigit(static_cast<unsigned char>(p[1])) ||
        !isdigit(static_cast<unsigned char>(p[2]))) {
        return false;
    }
    if (p[3] != '\0' && p[3] != ' ') {
        return false;
    }
    code_out = (p[0] - '0') * 100 + (p[1] - '0') * 10 + (p[2] - '0');
    return true;
}

bool parse_content_type_json(const char* val) {
    if (!val) return false;
    const char* semi = strchr(val, ';');
    size_t main_len = semi ? static_cast<size_t>(semi - val) : strlen(val);
    while (main_len > 0 && (val[main_len - 1] == ' ' || val[main_len - 1] == '\t')) {
        --main_len;
    }
    if (main_len != strlen("application/json")) return false;
    for (size_t i = 0; i < main_len; ++i) {
        if (tolower(static_cast<unsigned char>(val[i])) != "application/json"[i]) {
            return false;
        }
    }
    if (!semi) return true;
    // Check optional parameters; if charset= is present, allow utf-8 or us-ascii only.
    const char* p = semi + 1;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ';') ++p;
        if (*p == '\0') break;
        const char* next = strchr(p, ';');
        size_t plen = next ? static_cast<size_t>(next - p) : strlen(p);
        if (starts_with_ci(p, "charset=")) {
            const char* cs = p + 8;
            char csbuf[32];
            size_t cslen = plen - 8;
            if (cslen >= sizeof(csbuf)) return false;
            memcpy(csbuf, cs, cslen);
            csbuf[cslen] = '\0';
            trim_ows(csbuf);
            // Strip optional quotes
            if (csbuf[0] == '"' && strlen(csbuf) >= 2 && csbuf[strlen(csbuf) - 1] == '"') {
                csbuf[strlen(csbuf) - 1] = '\0';
                memmove(csbuf, csbuf + 1, strlen(csbuf));
            }
            if (!eq_ci(csbuf, "utf-8") && !eq_ci(csbuf, "us-ascii")) {
                return false;
            }
        }
        if (!next) break;
        p = next + 1;
    }
    return true;
}

bool parse_strict_size(const char* val, size_t& out_sz) {
    if (!val || val[0] == '\0') return false;
    uint64_t acc = 0;
    for (size_t i = 0; val[i] != '\0'; ++i) {
        unsigned char c = static_cast<unsigned char>(val[i]);
        if (!isdigit(c)) return false;
        acc = acc * 10ULL + static_cast<uint64_t>(c - '0');
        if (acc > 0xFFFFFFFFULL) return false;
    }
    out_sz = static_cast<size_t>(acc);
    return true;
}

}  // namespace

bool read_bounded_http_response(
    ByteStream& stream,
    uint32_t deadline_ms,
    char* body_out,
    size_t body_cap,
    size_t& body_len_out,
    HttpResponseMeta& meta_out,
    char* err_out,
    size_t err_len) {
    body_len_out = 0;
    meta_out = HttpResponseMeta{};
    if (!body_out || body_cap < MAX_PAYLOAD_BYTES + 1) {
        if (err_out && err_len) snprintf(err_out, err_len, "Internal body buffer too small");
        return false;
    }
    body_out[0] = '\0';

    char line[HTTP_MAX_HEADER_LINE_BYTES];
    LineReadStatus st = read_bounded_line(
        stream, deadline_ms, line, sizeof(line),
        meta_out.header_bytes, HTTP_MAX_HEADER_TOTAL_BYTES);
    if (st == LINE_ABORTED) {
        if (err_out && err_len) snprintf(err_out, err_len, "HTTP request cancelled");
        return false;
    }
    if (st == LINE_TIMEOUT) {
        if (err_out && err_len) snprintf(err_out, err_len, "HTTP status read timeout");
        return false;
    }
    if (st == LINE_TOO_LONG || st == LINE_HEADER_BUDGET) {
        if (err_out && err_len) snprintf(err_out, err_len, "HTTP status line oversized");
        return false;
    }
    if (st != LINE_OK || !parse_status_line(line, meta_out.status_code)) {
        if (err_out && err_len) snprintf(err_out, err_len, "Malformed HTTP status line");
        return false;
    }

    if (meta_out.status_code >= 300 && meta_out.status_code < 400) {
        meta_out.is_redirect = true;
    }

    for (;;) {
        if (meta_out.header_lines >= HTTP_MAX_HEADER_LINES) {
            if (err_out && err_len) snprintf(err_out, err_len, "HTTP header count exceeded cap");
            return false;
        }
        st = read_bounded_line(
            stream, deadline_ms, line, sizeof(line),
            meta_out.header_bytes, HTTP_MAX_HEADER_TOTAL_BYTES);
        if (st == LINE_ABORTED) {
            if (err_out && err_len) snprintf(err_out, err_len, "HTTP request cancelled");
            return false;
        }
        if (st == LINE_TIMEOUT) {
            if (err_out && err_len) snprintf(err_out, err_len, "HTTP header read timeout");
            return false;
        }
        if (st == LINE_TOO_LONG || st == LINE_HEADER_BUDGET) {
            if (err_out && err_len) snprintf(err_out, err_len, "HTTP header size exceeded cap");
            return false;
        }
        if (st != LINE_OK) {
            if (err_out && err_len) snprintf(err_out, err_len, "Truncated HTTP headers");
            return false;
        }
        if (line[0] == '\0') {
            break;  // End of headers
        }
        ++meta_out.header_lines;

        char* colon = strchr(line, ':');
        if (!colon || colon == line) {
            if (err_out && err_len) snprintf(err_out, err_len, "Malformed HTTP header line");
            return false;
        }
        *colon = '\0';
        char* name = line;
        char* val = colon + 1;
        // Reject obs-fold / whitespace inside header field-name
        for (char* c = name; *c; ++c) {
            if (*c == ' ' || *c == '\t') {
                if (err_out && err_len) snprintf(err_out, err_len, "Invalid whitespace in header name");
                return false;
            }
        }
        trim_ows(val);

        if (eq_ci(name, "location")) {
            meta_out.is_redirect = true;
        } else if (eq_ci(name, "content-type")) {
            if (meta_out.has_content_type) {
                if (err_out && err_len) snprintf(err_out, err_len, "Duplicate Content-Type header");
                return false;
            }
            meta_out.has_content_type = true;
            meta_out.content_type_json = parse_content_type_json(val);
        } else if (eq_ci(name, "content-encoding")) {
            if (meta_out.has_content_encoding) {
                if (err_out && err_len) snprintf(err_out, err_len, "Duplicate Content-Encoding header");
                return false;
            }
            meta_out.has_content_encoding = true;
            meta_out.content_encoding_identity = eq_ci(val, "identity");
        } else if (eq_ci(name, "transfer-encoding")) {
            if (meta_out.has_transfer_encoding) {
                if (err_out && err_len) snprintf(err_out, err_len, "Duplicate Transfer-Encoding header");
                return false;
            }
            meta_out.has_transfer_encoding = true;
            meta_out.transfer_encoding_identity = eq_ci(val, "identity");
        } else if (eq_ci(name, "content-length")) {
            if (meta_out.has_content_length) {
                if (err_out && err_len) snprintf(err_out, err_len, "Duplicate Content-Length header");
                return false;
            }
            meta_out.has_content_length = true;
            if (!parse_strict_size(val, meta_out.content_length)) {
                if (err_out && err_len) snprintf(err_out, err_len, "Invalid Content-Length header");
                return false;
            }
        }
    }

    if (meta_out.is_redirect) {
        if (err_out && err_len) snprintf(err_out, err_len, "HTTP redirects prohibited (status %d)", meta_out.status_code);
        return false;
    }
    if (meta_out.status_code != 200) {
        if (err_out && err_len) snprintf(err_out, err_len, "HTTP status %d (expected 200)", meta_out.status_code);
        return false;
    }
    if (!meta_out.has_content_type || !meta_out.content_type_json) {
        if (err_out && err_len) snprintf(err_out, err_len, "Content-Type must be application/json");
        return false;
    }
    if (!meta_out.content_encoding_identity) {
        if (err_out && err_len) snprintf(err_out, err_len, "Compressed Content-Encoding rejected");
        return false;
    }
    if (!meta_out.transfer_encoding_identity) {
        if (err_out && err_len) snprintf(err_out, err_len, "Unsupported Transfer-Encoding rejected");
        return false;
    }
    if (meta_out.has_content_length) {
        if (meta_out.content_length == 0 || meta_out.content_length > MAX_PAYLOAD_BYTES) {
            if (err_out && err_len) {
                snprintf(err_out, err_len, "Content-Length %lu out of 1..8192B bounds",
                         static_cast<unsigned long>(meta_out.content_length));
            }
            return false;
        }
    }

    const size_t target_max = meta_out.has_content_length ? meta_out.content_length : MAX_PAYLOAD_BYTES;
    bool timed_out = false;
    for (;;) {
        if (stream.aborted()) {
            if (err_out && err_len) snprintf(err_out, err_len, "HTTP request cancelled");
            return false;
        }
        if (deadline_expired(stream.now_ms(), deadline_ms)) {
            timed_out = true;
            break;
        }
        int avail = stream.available();
        if (avail > 0) {
            if (body_len_out >= target_max) {
                // Consume 1 byte to check for overflow beyond Content-Length or 8192B cap
                int extra = stream.read_byte();
                if (extra >= 0) {
                    if (err_out && err_len) {
                        snprintf(err_out, err_len, meta_out.has_content_length ? "Body exceeded Content-Length" : "Body exceeded 8192B cap");
                    }
                    return false;
                }
                continue;
            }
            size_t want = target_max - body_len_out;
            if (static_cast<size_t>(avail) < want) {
                want = static_cast<size_t>(avail);
            }
            int got = stream.read_bytes(reinterpret_cast<uint8_t*>(body_out + body_len_out), want);
            if (got > 0) {
                body_len_out += static_cast<size_t>(got);
            }
            if (meta_out.has_content_length && body_len_out == meta_out.content_length) {
                // Ensure no immediate trailing data was already queued
                if (stream.available() > 0) {
                    if (err_out && err_len) snprintf(err_out, err_len, "Trailing bytes after Content-Length");
                    return false;
                }
                break;
            }
        } else {
            if (!stream.connected()) {
                break;
            }
            stream.sleep_ms(5);
        }
    }

    if (timed_out && (!meta_out.has_content_length || body_len_out < meta_out.content_length)) {
        if (err_out && err_len) snprintf(err_out, err_len, "HTTP body read timeout");
        return false;
    }
    if (body_len_out == 0) {
        if (err_out && err_len) snprintf(err_out, err_len, "Empty HTTP response body");
        return false;
    }
    if (meta_out.has_content_length && body_len_out != meta_out.content_length) {
        if (err_out && err_len) snprintf(err_out, err_len, "Truncated HTTP body vs Content-Length");
        return false;
    }

    body_out[body_len_out] = '\0';
    if (err_out && err_len) snprintf(err_out, err_len, "OK");
    return true;
}

}  // namespace llm
