#include "net_sync.h"
#include "cred_vault.h"
#include "http_framing.h"
#include "telemetry_json.h"

#include <stdio.h>
#include <string.h>

namespace llm {

namespace {

bool deadline_expired(uint32_t now_ms, uint32_t deadline_ms) {
    return static_cast<int32_t>(now_ms - deadline_ms) >= 0;
}

uint32_t remaining_slice(uint32_t now_ms, uint32_t deadline_ms, uint32_t max_slice_ms) {
    int32_t rem = static_cast<int32_t>(deadline_ms - now_ms);
    if (rem <= 0) return 0;
    uint32_t urem = static_cast<uint32_t>(rem);
    return (urem < max_slice_ms) ? urem : max_slice_ms;
}

class MemoryByteStream : public ByteStream {
public:
    MemoryByteStream(const char* data, size_t len) : data_(data), len_(len) {}

    bool connected() override { return pos_ < len_; }
    int available() override { return static_cast<int>(len_ - pos_); }
    int read_byte() override {
        if (pos_ >= len_) return -1;
        return static_cast<unsigned char>(data_[pos_++]);
    }
    int read_bytes(uint8_t* dst, size_t max_len) override {
        if (!dst || max_len == 0 || pos_ >= len_) return 0;
        size_t rem = len_ - pos_;
        size_t n = rem < max_len ? rem : max_len;
        memcpy(dst, data_ + pos_, n);
        pos_ += n;
        return static_cast<int>(n);
    }
    uint32_t now_ms() override { return now_; }
    void sleep_ms(uint32_t ms) override { now_ += ms; }

private:
    const char* data_;
    size_t len_;
    size_t pos_ = 0;
    uint32_t now_ = 1000;
};

}  // namespace

void run_bounded_fetch_lifecycle(
    AsyncFetchTransport& tx,
    FetchRequest& req,
    FetchResult& res,
    char* host_buf,
    size_t host_sz,
    char* path_buf,
    size_t path_sz,
    char* http_tx_buf,
    size_t http_tx_sz,
    char* body_buf,
    size_t body_sz) {
    res = FetchResult{};
    res.request_seq = req.request_seq;
    res.profile_id = req.profile_id;

    if (!host_buf || !path_buf || !http_tx_buf || !body_buf || body_sz < MAX_PAYLOAD_BYTES + 1) {
        secure_zero(req.token, sizeof(req.token));
        tx.cleanup();
        res.http_error = true;
        snprintf(res.error, sizeof(res.error), "Worker storage unavailable");
        res.completed_ms = tx.now_ms();
        return;
    }

    uint16_t port = 443;
    if (!split_https_url(req.endpoint_url, host_buf, host_sz, port, path_buf, path_sz, res.error, sizeof(res.error))) {
        secure_zero(req.token, sizeof(req.token));
        tx.cleanup();
        res.http_error = true;
        res.completed_ms = tx.now_ms();
        return;
    }

    if (!req.use_ca && !req.use_pin) {
        secure_zero(req.token, sizeof(req.token));
        tx.cleanup();
        res.tls_error = true;
        snprintf(res.error, sizeof(res.error), "TLS trust anchor missing");
        res.completed_ms = tx.now_ms();
        return;
    }

    const uint32_t start_ms = tx.now_ms();
    const uint32_t deadline_ms = start_ms + TOTAL_FETCH_TIMEOUT_MS;

    // 1. Bounded non-blocking DNS resolution
    for (;;) {
        if (tx.is_cancelled()) {
            secure_zero(req.token, sizeof(req.token));
            tx.cleanup();
            res.http_error = true;
            snprintf(res.error, sizeof(res.error), "Fetch cancelled");
            res.completed_ms = tx.now_ms();
            return;
        }
        uint32_t now = tx.now_ms();
        if (deadline_expired(now, deadline_ms)) {
            secure_zero(req.token, sizeof(req.token));
            tx.cleanup();
            res.tls_error = true;
            snprintf(res.error, sizeof(res.error), "DNS lookup exceeded 10s timeout");
            res.completed_ms = now;
            return;
        }
        StepStatus st = tx.step_dns(host_buf, res.error, sizeof(res.error));
        if (st == StepStatus::DONE) break;
        if (st == StepStatus::FAILED) {
            secure_zero(req.token, sizeof(req.token));
            tx.cleanup();
            res.tls_error = true;
            if (!res.error[0]) snprintf(res.error, sizeof(res.error), "DNS lookup failed");
            res.completed_ms = tx.now_ms();
            return;
        }
        uint32_t sl = remaining_slice(tx.now_ms(), deadline_ms, NET_POLL_SLICE_MS);
        if (sl > 0) tx.sleep_ms(sl);
    }

    // 2. Bounded non-blocking TCP connect
    for (;;) {
        if (tx.is_cancelled()) {
            secure_zero(req.token, sizeof(req.token));
            tx.cleanup();
            res.http_error = true;
            snprintf(res.error, sizeof(res.error), "Fetch cancelled");
            res.completed_ms = tx.now_ms();
            return;
        }
        uint32_t now = tx.now_ms();
        if (deadline_expired(now, deadline_ms)) {
            secure_zero(req.token, sizeof(req.token));
            tx.cleanup();
            res.tls_error = true;
            snprintf(res.error, sizeof(res.error), "TCP connect exceeded 10s timeout");
            res.completed_ms = now;
            return;
        }
        StepStatus st = tx.step_tcp(port, res.error, sizeof(res.error));
        if (st == StepStatus::DONE) break;
        if (st == StepStatus::FAILED) {
            secure_zero(req.token, sizeof(req.token));
            tx.cleanup();
            res.tls_error = true;
            if (!res.error[0]) snprintf(res.error, sizeof(res.error), "TCP connect failed");
            res.completed_ms = tx.now_ms();
            return;
        }
        uint32_t sl = remaining_slice(tx.now_ms(), deadline_ms, NET_POLL_SLICE_MS);
        if (sl > 0) tx.sleep_ms(sl);
    }

    // 3. Bounded non-blocking TLS handshake
    for (;;) {
        if (tx.is_cancelled()) {
            secure_zero(req.token, sizeof(req.token));
            tx.cleanup();
            res.http_error = true;
            snprintf(res.error, sizeof(res.error), "Fetch cancelled");
            res.completed_ms = tx.now_ms();
            return;
        }
        uint32_t now = tx.now_ms();
        if (deadline_expired(now, deadline_ms)) {
            secure_zero(req.token, sizeof(req.token));
            tx.cleanup();
            res.tls_error = true;
            snprintf(res.error, sizeof(res.error), "TLS handshake exceeded 10s timeout");
            res.completed_ms = now;
            return;
        }
        StepStatus st = tx.step_tls_handshake(req, host_buf, res.error, sizeof(res.error));
        if (st == StepStatus::DONE) break;
        if (st == StepStatus::FAILED) {
            secure_zero(req.token, sizeof(req.token));
            tx.cleanup();
            res.tls_error = true;
            if (!res.error[0]) snprintf(res.error, sizeof(res.error), "TLS handshake failed");
            res.completed_ms = tx.now_ms();
            return;
        }
        uint32_t sl = remaining_slice(tx.now_ms(), deadline_ms, NET_POLL_SLICE_MS);
        if (sl > 0) tx.sleep_ms(sl);
    }

    // 4. Strict TLS trust / SHA-256 pin verification BEFORE sending request or Bearer token
    if (tx.is_cancelled()) {
        secure_zero(req.token, sizeof(req.token));
        tx.cleanup();
        res.http_error = true;
        snprintf(res.error, sizeof(res.error), "Fetch cancelled");
        res.completed_ms = tx.now_ms();
        return;
    }
    if (deadline_expired(tx.now_ms(), deadline_ms)) {
        secure_zero(req.token, sizeof(req.token));
        tx.cleanup();
        res.tls_error = true;
        snprintf(res.error, sizeof(res.error), "TLS verify exceeded 10s timeout");
        res.completed_ms = tx.now_ms();
        return;
    }
    if (!tx.verify_tls(req, res.error, sizeof(res.error))) {
        secure_zero(req.token, sizeof(req.token));
        tx.cleanup();
        res.tls_error = true;
        if (!res.error[0]) snprintf(res.error, sizeof(res.error), "TLS peer cert verification failed");
        res.completed_ms = tx.now_ms();
        return;
    }

    // 5. Format exact HTTP/1.1 GET request without truncation and write non-blockingly
    size_t req_len = 0;
    bool req_ok = format_https_get_request(
        host_buf,
        port,
        path_buf,
        (req.has_token && req.token[0] != '\0') ? req.token : nullptr,
        http_tx_buf,
        http_tx_sz,
        req_len,
        res.error,
        sizeof(res.error));
    secure_zero(req.token, sizeof(req.token));
    if (!req_ok) {
        secure_zero(http_tx_buf, http_tx_sz);
        tx.cleanup();
        res.http_error = true;
        res.completed_ms = tx.now_ms();
        return;
    }

    size_t sent_offset = 0;
    while (sent_offset < req_len) {
        if (tx.is_cancelled()) {
            secure_zero(http_tx_buf, http_tx_sz);
            tx.cleanup();
            res.http_error = true;
            snprintf(res.error, sizeof(res.error), "Fetch cancelled");
            res.completed_ms = tx.now_ms();
            return;
        }
        uint32_t now = tx.now_ms();
        if (deadline_expired(now, deadline_ms)) {
            secure_zero(http_tx_buf, http_tx_sz);
            tx.cleanup();
            res.http_error = true;
            snprintf(res.error, sizeof(res.error), "HTTP write exceeded 10s timeout");
            res.completed_ms = now;
            return;
        }
        StepStatus st = tx.step_write(http_tx_buf, req_len, sent_offset, res.error, sizeof(res.error));
        if (st == StepStatus::DONE || sent_offset >= req_len) break;
        if (st == StepStatus::FAILED) {
            secure_zero(http_tx_buf, http_tx_sz);
            tx.cleanup();
            res.http_error = true;
            if (!res.error[0]) snprintf(res.error, sizeof(res.error), "HTTP write failed");
            res.completed_ms = tx.now_ms();
            return;
        }
        uint32_t sl = remaining_slice(tx.now_ms(), deadline_ms, NET_POLL_SLICE_MS);
        if (sl > 0) tx.sleep_ms(sl);
    }
    secure_zero(http_tx_buf, http_tx_sz);

    // 6. Bounded HTTP response framing & body read within same 10s deadline
    size_t body_len = 0;
    HttpResponseMeta meta;
    bool framed_ok = read_bounded_http_response(
        tx.response_stream(), deadline_ms, body_buf, body_sz, body_len, meta, res.error, sizeof(res.error));
    tx.cleanup();
    res.http_code = meta.status_code;

    if (!framed_ok) {
        secure_zero(body_buf, body_sz);
        res.http_error = true;
        res.completed_ms = tx.now_ms();
        return;
    }

    // 7. Strict v1 JSON validation & parse (using heap-backed snapshot storage)
    uint32_t done_ms = tx.now_ms();
    bool parsed_ok = parse_telemetry_json(
        body_buf, body_len, done_ms, res.snapshot, res.error, sizeof(res.error));
    secure_zero(body_buf, body_sz);

    res.completed_ms = done_ms;
    if (!parsed_ok) {
        res.http_error = true;
        return;
    }

    res.ok = true;
    res.error[0] = '\0';
}

bool build_max_synthetic_http_response(
    char* out_buf,
    size_t out_sz,
    size_t& total_len_out,
    size_t& json_len_out) {
    total_len_out = 0;
    json_len_out = 0;
    if (!out_buf || out_sz < 4096) return false;

    // Build JSON body in the tail or via a small header gap: format JSON first at offset 160,
    // or write JSON into out_buf after building it. Since Content-Length is <=4 digits, reserve 128 bytes
    // or build JSON at offset 0 then memmove after computing Content-Length.
    const size_t hdr_reserve = 128;
    if (out_sz <= hdr_reserve + 512) return false;
    char* json = out_buf + hdr_reserve;
    size_t jcap = out_sz - hdr_reserve;
    size_t pos = 0;

    int n = snprintf(
        json + pos, jcap - pos,
        "{\"schema_version\":1,\"profile\":\"synthetic\",\"captured_at\":1785589200,"
        "\"host\":\"diag-synthetic-bench-host-0001\","
        "\"uptime_s\":86400,\"boot_at\":1785502800,"
        "\"cpu\":{\"load_1m\":1.42,\"load_5m\":1.18,\"load_15m\":0.95,\"busy_pct\":48.5},"
        "\"ram\":{\"total_bytes\":8589934592,\"available_bytes\":4294967296},"
        "\"root_disk\":{\"total_bytes\":102400000000,\"used_bytes\":61440000000,\"available_bytes\":40960000000},"
        "\"units\":[");
    if (n <= 0 || pos + static_cast<size_t>(n) >= jcap) return false;
    pos += static_cast<size_t>(n);

    static const char* STATES[8] = {
        "active", "reloading", "inactive", "failed",
        "activating", "deactivating", "maintenance", "refreshing"
    };
    for (size_t i = 0; i < MAX_UNITS; ++i) {
        n = snprintf(
            json + pos, jcap - pos,
            "%s{\"id\":\"diag-unit-slot-00000000%u\","
            "\"team\":\"Diagnostic Synthetic Team Slot %u\","
            "\"unit\":\"diag-max-synthetic-unit-%02u-aaaaaaaaaaaaaaaaaaaaaaaaaaaaa.service\","
            "\"systemd_active_state\":\"%s\","
            "\"latest_activation_at\":178558740%u,"
            "\"activations_observed\":%s,"
            "\"tcp\":[",
            (i > 0 ? "," : ""),
            static_cast<unsigned>(i + 1),
            static_cast<unsigned>(i + 1),
            static_cast<unsigned>(i + 1),
            STATES[i % 8],
            static_cast<unsigned>(i),
            (i % 2 == 0) ? "1" : "null");
        if (n <= 0 || pos + static_cast<size_t>(n) >= jcap) return false;
        pos += static_cast<size_t>(n);

        for (size_t p = 0; p < MAX_TCP_PORTS; ++p) {
            uint16_t port_num = static_cast<uint16_t>(8000 + i * 10 + p);
            const char* lst = (p == 0) ? "listening" : ((p == 1) ? "not_listening" : "unknown");
            const char* attr = (p == 0) ? "unit_main_pid" : "unknown";
            n = snprintf(
                json + pos, jcap - pos,
                "%s{\"port\":%u,\"listen\":\"%s\",\"attribution\":\"%s\"}",
                (p > 0 ? "," : ""),
                static_cast<unsigned>(port_num),
                lst,
                attr);
            if (n <= 0 || pos + static_cast<size_t>(n) >= jcap) return false;
            pos += static_cast<size_t>(n);
        }

        n = snprintf(json + pos, jcap - pos, "]}");
        if (n <= 0 || pos + static_cast<size_t>(n) >= jcap) return false;
        pos += static_cast<size_t>(n);
    }

    n = snprintf(json + pos, jcap - pos, "]}");
    if (n <= 0 || pos + static_cast<size_t>(n) >= jcap) return false;
    pos += static_cast<size_t>(n);

    if (pos == 0 || pos > MAX_PAYLOAD_BYTES) return false;

    char hdr[128];
    int hlen = snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: %lu\r\n\r\n",
        static_cast<unsigned long>(pos));
    if (hlen <= 0 || static_cast<size_t>(hlen) >= hdr_reserve) return false;

    memmove(out_buf + hlen, json, pos);
    memcpy(out_buf, hdr, static_cast<size_t>(hlen));
    total_len_out = static_cast<size_t>(hlen) + pos;
    out_buf[total_len_out] = '\0';
    json_len_out = pos;
    return true;
}

bool run_worker_parse_diag_on_buffers(
    char* http_buf,
    size_t http_buf_sz,
    char* body_buf,
    size_t body_sz,
    FetchResult& scratch_res,
    WorkerStackDiag& report_out) {
    report_out = WorkerStackDiag{};
    report_out.executed = true;

    size_t http_len = 0;
    size_t json_len = 0;
    if (!build_max_synthetic_http_response(http_buf, http_buf_sz, http_len, json_len)) {
        snprintf(report_out.error, sizeof(report_out.error), "Failed to build max synthetic fixture");
        return false;
    }

    MemoryByteStream stream(http_buf, http_len);
    size_t body_len = 0;
    HttpResponseMeta meta;
    scratch_res = FetchResult{};
    bool framed_ok = read_bounded_http_response(
        stream, 5000UL, body_buf, body_sz, body_len, meta, report_out.error, sizeof(report_out.error));
    if (!framed_ok) {
        secure_zero(body_buf, body_sz);
        return false;
    }

    bool parsed_ok = parse_telemetry_json(
        body_buf, body_len, 1000UL, scratch_res.snapshot, report_out.error, sizeof(report_out.error));
    secure_zero(body_buf, body_sz);
    if (!parsed_ok) {
        return false;
    }

    SnapshotSummary sum = summarize_snapshot(scratch_res.snapshot);
    report_out.ok = (scratch_res.snapshot.unit_count == MAX_UNITS && sum.total_ports == MAX_UNITS * MAX_TCP_PORTS);
    report_out.payload_bytes = body_len;
    report_out.parsed_units = scratch_res.snapshot.unit_count;
    report_out.parsed_ports = sum.total_ports;
    if (!report_out.ok) {
        snprintf(report_out.error, sizeof(report_out.error), "Unexpected unit/port count");
    } else {
        snprintf(report_out.error, sizeof(report_out.error), "OK");
    }
    return report_out.ok;
}

}  // namespace llm
