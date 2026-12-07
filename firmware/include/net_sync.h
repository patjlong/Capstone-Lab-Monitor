#pragma once

#include "cred_vault.h"
#include "http_framing.h"
#include "telemetry_model.h"

namespace llm {

constexpr uint32_t TOTAL_FETCH_TIMEOUT_MS = 10000UL;
constexpr uint32_t NET_POLL_SLICE_MS = 20UL;
constexpr size_t NET_WORKER_STACK_BYTES = 24576;

struct FetchRequest {
    uint32_t request_seq = 0;
    uint8_t profile_id = 0;
    char endpoint_url[MAX_ENDPOINT_URL_BYTES] = {0};
    char cert_sha256[65] = {0};
    bool use_ca = false;
    bool use_pin = false;
    char ca_pem[2600] = {0};
    bool has_token = false;
    char token[160] = {0};
};

struct WorkerStackDiag {
    bool executed = false;
    bool ok = false;
    size_t payload_bytes = 0;
    uint8_t parsed_units = 0;
    uint8_t parsed_ports = 0;
    uint32_t stack_total_bytes = NET_WORKER_STACK_BYTES;
    uint32_t stack_hwm_bytes = 0;
    uint32_t stack_peak_used_bytes = 0;
    uint32_t free_heap_bytes = 0;
    char error[96] = {0};
};

enum class StepStatus : uint8_t {
    IN_PROGRESS = 0,
    DONE = 1,
    FAILED = 2
};

class AsyncFetchTransport {
public:
    virtual ~AsyncFetchTransport() = default;
    virtual uint32_t now_ms() = 0;
    virtual void sleep_ms(uint32_t ms) = 0;
    virtual bool is_cancelled() = 0;
    virtual StepStatus step_dns(const char* host, char* err, size_t err_len) = 0;
    virtual StepStatus step_tcp(uint16_t port, char* err, size_t err_len) = 0;
    virtual StepStatus step_tls_handshake(const FetchRequest& req, const char* host, char* err, size_t err_len) = 0;
    virtual bool verify_tls(const FetchRequest& req, char* err, size_t err_len) = 0;
    virtual StepStatus step_write(const char* data, size_t len, size_t& sent_offset, char* err, size_t err_len) = 0;
    virtual ByteStream& response_stream() = 0;
    virtual void cleanup() = 0;
};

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
    size_t body_sz);

bool build_max_synthetic_http_response(
    char* out_buf,
    size_t out_sz,
    size_t& total_len_out,
    size_t& json_len_out);

bool run_worker_parse_diag_on_buffers(
    char* http_buf,
    size_t http_buf_sz,
    char* body_buf,
    size_t body_sz,
    FetchResult& scratch_res,
    WorkerStackDiag& report_out);

struct WorkerStorage;

class NetSync {
public:
    void begin();
    void disconnect();
    void cancel_stale(uint32_t active_gen);

    bool is_wifi_connected() const;
    int wifi_rssi() const;
    void local_ip_str(char* out, size_t out_sz) const;

    // Connects to the selected shared-password room profile using PSK from CredVault (NVS or RAM-only).
    // Explicitly rejects non-shared-PSK (e.g., Enterprise 802.1X) with documented limit message.
    bool ensure_wifi(const RoomProfileMeta& profile, CredVault& vault, MonitorRuntime& rt, uint32_t now_ms);

    // Non-blocking background HTTPS GET dispatch & result handoff (never blocks UI loop).
    bool is_fetch_in_flight() const;
    bool start_fetch(uint32_t request_seq, const RoomProfileMeta& profile, CredVault& vault, MonitorRuntime& rt, uint32_t now_ms);
    bool take_completed_result(FetchResult& out);

    // Safe offline bench diagnostic: exercises the actual worker task parsing max supported
    // synthetic snapshot (8 units x 4 ports) and measures worker stack high-water mark (bytes).
    bool run_offline_stack_diag(WorkerStackDiag& out);

private:
    int8_t connected_profile_ = -1;
    uint32_t connect_started_ms_ = 0;
    bool connecting_ = false;
    bool sntp_configured_ = false;

    void* mutex_ = nullptr;
    void* wake_sem_ = nullptr;
    void* diag_sem_ = nullptr;
    void* worker_task_ = nullptr;
    WorkerStorage* storage_ = nullptr;
    volatile bool in_flight_ = false;
    volatile bool result_ready_ = false;
    volatile bool pending_fetch_ = false;
    volatile bool pending_diag_ = false;
    volatile bool cancel_all_ = false;
    volatile uint32_t latest_valid_seq_ = 0;

    static void worker_entry(void* arg);
    void worker_loop();
    void execute_fetch(FetchRequest& req, FetchResult& res);
    void execute_diag();
    bool is_req_cancelled(uint32_t seq) const;
};

}  // namespace llm
