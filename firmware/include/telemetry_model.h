#pragma once

#include <stddef.h>
#include <stdint.h>

namespace llm {

constexpr const char* SCHEMA_CONTRACT_NAME = "lough.lab.telemetry.v1";
constexpr int SCHEMA_SUPPORTED_VERSION = 1;
constexpr size_t MAX_UNITS = 8;
constexpr size_t MAX_TCP_PORTS = 4;
constexpr size_t MAX_TEAMS = 8;
constexpr size_t MAX_TEAM_NAME_LEN = 48;
constexpr size_t MAX_TEAM_TCP_RANGES = 50;
constexpr size_t MAX_TEAM_BLOCK_PORTS = 100;
constexpr size_t MAX_PAYLOAD_BYTES = 8192;  // Strict cap from collector/PROTOCOL.md
constexpr int NUM_ROOM_PROFILES = 2;
constexpr size_t MAX_ENDPOINT_URL_BYTES = 256;
constexpr size_t MAX_ENDPOINT_HOST_BYTES = 129;
constexpr size_t MAX_ENDPOINT_PATH_BYTES = 256;

enum MonitorState : uint8_t {
    STATE_OFFLINE_DEMO = 0,
    STATE_SYNTHETIC_SAMPLE,
    STATE_WIFI_CONNECTING,
    STATE_WIFI_FAILED,
    STATE_SYNCING,
    STATE_ONLINE_NOMINAL,
    STATE_ONLINE_DEGRADED,
    STATE_ONLINE_CRITICAL,
    STATE_STALE_DATA,
    STATE_TLS_ERROR,
    STATE_HTTP_ERROR,
    STATE_SIM_REBOOT,
    STATE_SIM_CONFIG
};

enum FactionTheme : uint8_t {
    THEME_AUTO = 0,
    THEME_REBEL = 1,
    THEME_IMPERIAL = 2
};

enum SnapshotProfile : uint8_t {
    PROFILE_SYNTHETIC = 0,
    PROFILE_LOCAL = 1
};

enum OverallStatus : uint8_t {
    OVERALL_NOMINAL = 0,
    OVERALL_DEGRADED = 1,
    OVERALL_CRITICAL = 2
};

enum SystemdActiveState : uint8_t {
    UNIT_NULL = 0,
    UNIT_ACTIVE,
    UNIT_RELOADING,
    UNIT_INACTIVE,
    UNIT_FAILED,
    UNIT_ACTIVATING,
    UNIT_DEACTIVATING,
    UNIT_MAINTENANCE,
    UNIT_REFRESHING
};

enum TcpListenState : uint8_t {
    LISTEN_UNKNOWN = 0,
    LISTEN_LISTENING,
    LISTEN_NOT_LISTENING
};

enum TcpAttribution : uint8_t {
    ATTR_UNKNOWN = 0,
    ATTR_UNIT_MAIN_PID
};

enum AuthMode : uint8_t {
    AUTH_SHARED_PSK = 0,
    AUTH_ENTERPRISE_UNSUPPORTED = 1
};

enum TcpVisibility : uint8_t {
    TCP_VIS_UNKNOWN = 0,
    TCP_VIS_PARTIAL,
    TCP_VIS_COMPLETE
};

enum UiPage : uint8_t {
    UI_PAGE_RADAR = 0,
    UI_PAGE_UNITS = 1,
    UI_PAGE_TEAMS = 2,
    UI_PAGE_TEMP_CPU = 3,
    UI_PAGE_TEMP_GPU = 4,
    UI_PAGE_TEMP_DIE = 5,
    UI_PAGE_HOST = 6,
    NUM_UI_PAGES = 7
};

struct NullableU64 {
    bool valid = false;
    uint64_t value = 0;
    NullableU64() = default;
    NullableU64(bool v, uint64_t val) : valid(v), value(val) {}
};

struct NullableU32 {
    bool valid = false;
    uint32_t value = 0;
    NullableU32() = default;
    NullableU32(bool v, uint32_t val) : valid(v), value(val) {}
};

struct NullableFloat {
    bool valid = false;
    float value = 0.0f;
    NullableFloat() = default;
    NullableFloat(bool v, float val) : valid(v), value(val) {}
};

struct CpuMetrics {
    NullableFloat load_1m;
    NullableFloat load_5m;
    NullableFloat load_15m;
    NullableFloat busy_pct;
};

struct RamMetrics {
    NullableU64 total_bytes;
    NullableU64 available_bytes;
};

struct RootDiskMetrics {
    NullableU64 total_bytes;
    NullableU64 used_bytes;
    NullableU64 available_bytes;
};

struct TcpPortEntry {
    uint16_t port = 0;
    TcpListenState listen = LISTEN_UNKNOWN;
    TcpAttribution attribution = ATTR_UNKNOWN;
    TcpPortEntry() = default;
    TcpPortEntry(uint16_t p, TcpListenState l, TcpAttribution a) : port(p), listen(l), attribution(a) {}
};

struct TemperatureMetrics {
    bool present = false;
    NullableFloat cpu_c;
    NullableFloat gpu_c;
};

struct TcpPortRange {
    uint16_t first = 0;
    uint16_t last = 0;
    TcpPortRange() = default;
    TcpPortRange(uint16_t f, uint16_t l) : first(f), last(l) {}
};

constexpr size_t MAX_TEAM_ACCOUNTS = 4;
constexpr size_t MAX_ACCOUNT_NAME_LEN = 32;
constexpr size_t MAX_GPUS = 4;
constexpr size_t MAX_GPU_NAME_LEN = 32;
constexpr size_t HISTORY_LEN = 48;

struct TeamEntry {
    char name[MAX_TEAM_NAME_LEN + 1] = {0};
    uint16_t port_first = 0;
    uint16_t port_last = 0;
    uint8_t observed_tcp_count = 0;
    TcpPortRange observed_tcp[MAX_TEAM_TCP_RANGES];
    TcpVisibility tcp_visibility = TCP_VIS_UNKNOWN;

    // Optional activity fields (docs/GPU-TEAMS-CONTRACT.md). usage_present is
    // true only when the snapshot carried accounts_total for this team.
    bool usage_present = false;
    uint8_t accounts_total = 0;
    NullableU32 accounts_online;
    uint8_t online_count = 0;
    char online[MAX_TEAM_ACCOUNTS][MAX_ACCOUNT_NAME_LEN + 1] = {};
    NullableU32 sessions;
    NullableU32 gpu_procs;
    NullableU64 gpu_mem_bytes;
};

struct GpuEntry {
    uint8_t index = 0;
    char name[MAX_GPU_NAME_LEN + 1] = {0};
    NullableFloat util_pct;
    NullableU64 mem_used_bytes;
    NullableU64 mem_total_bytes;
    NullableFloat power_w;
    NullableFloat power_limit_w;
    NullableFloat temp_c;
    NullableFloat fan_pct;
};

// Ring buffer of the last HISTORY_LEN distinct captures. NAN marks a missing sample.
struct MetricHistory {
    float gpu_util[HISTORY_LEN] = {};
    float gpu_temp[HISTORY_LEN] = {};
    float gpu_mem_pct[HISTORY_LEN] = {};
    float cpu_busy[HISTORY_LEN] = {};
    float ram_pct[HISTORY_LEN] = {};
    uint8_t count = 0;   // valid samples, 0..HISTORY_LEN
    uint8_t head = 0;    // index of the next write
    uint64_t last_captured_at = 0;
};

struct UnitEntry {
    char id[25] = {0};
    char team[33] = {0};
    char unit[65] = {0};
    SystemdActiveState active_state = UNIT_NULL;
    NullableU64 latest_activation_at;
    NullableU32 activations_observed;
    uint8_t tcp_count = 0;
    TcpPortEntry tcp[MAX_TCP_PORTS];
};

struct TelemetrySnapshot {
    int schema_version = 1;
    SnapshotProfile profile = PROFILE_SYNTHETIC;
    uint64_t captured_at = 0;
    char host[33] = {0};
    NullableU64 uptime_s;
    NullableU64 boot_at;
    CpuMetrics cpu;
    RamMetrics ram;
    RootDiskMetrics root_disk;
    uint8_t unit_count = 0;
    UnitEntry units[MAX_UNITS];
    TemperatureMetrics temperatures;
    bool teams_present = false;
    uint8_t team_count = 0;
    TeamEntry teams[MAX_TEAMS];
    uint8_t gpu_count = 0;
    GpuEntry gpus[MAX_GPUS];
    bool gpu_procs_visible = false;
    NullableU64 gpu_other_mem_bytes;

    bool from_network = false;
    uint32_t received_uptime_ms = 0;
};

struct SnapshotSummary {
    uint8_t registered_units = 0;
    uint8_t confirmed_active_units = 0;
    uint8_t known_state_units = 0;
    uint8_t unavailable_units = 0;
    uint8_t confirmed_pid_listeners = 0;
    uint8_t failed_units = 0;
    uint8_t inactive_units = 0;
    uint8_t total_ports = 0;
    uint8_t listening_ports = 0;
    uint8_t unknown_ports = 0;
    OverallStatus derived_status = OVERALL_NOMINAL;
    NullableFloat ram_used_pct;
    NullableFloat disk_used_pct;
    NullableFloat active_units_pct;
};

struct CaptureAgeInfo {
    bool valid = false;
    uint32_t age_s = 0;
    bool is_future = false;
    uint64_t future_skew_s = 0;
    bool repeated_capture = false;
    uint32_t observed_hold_s = 0;
};

struct RoomProfileMeta {
    uint8_t id = 0;  // 0 = Lab A, 1 = Lab B
    char label[28] = {0};
    char ssid[33] = {0};
    AuthMode auth_mode = AUTH_SHARED_PSK;
    char endpoint_url[MAX_ENDPOINT_URL_BYTES] = {0};
    char cert_sha256[65] = {0};
    bool has_ca_pem = false;
    bool has_psk = false;       // Persistent sealed PSK in NVS
    bool has_token = false;     // Persistent sealed token in NVS
    bool ram_psk = false;       // Ephemeral RAM-only PSK (when no passphrase configured)
    bool ram_token = false;     // Ephemeral RAM-only token (when no passphrase configured)
    uint16_t poll_interval_s = 15;
    uint16_t stale_warn_s = 60;
    uint16_t stale_crit_s = 180;
    bool enabled = false;
};

struct MonitorRuntime {
    MonitorState state = STATE_OFFLINE_DEMO;
    MonitorState prev_state = STATE_OFFLINE_DEMO;
    uint32_t state_changed_ms = 0;
    FactionTheme theme = THEME_AUTO;
    uint8_t ui_page = UI_PAGE_RADAR;
    uint8_t selected_team_idx = 0;
    uint8_t selected_team_step = 0;
    uint8_t selected_unit_idx = 0;
    uint8_t selected_unit_step = 0;
    uint32_t unit_manual_until_ms = 0;
    uint8_t host_subpage = 0;          // 0 info, 1 CPU/RAM history chart, 2 stick power/profile
    uint32_t host_manual_until_ms = 0;
    uint8_t gpu_view = 0;              // see gpu_view_count()
    uint32_t gpu_manual_until_ms = 0;
    MetricHistory history;
    NullableFloat esp_die_temp_c;
    bool esp_die_temp_supported = false;
    int8_t active_profile = -1;  // -1 = Offline Demo, 0 = Group A, 1 = Group B
    bool vault_locked = false;
    int battery_pct = -1;
    int battery_mv = -1;
    bool battery_charging = false;
    uint32_t sim_reboot_count = 0;
    uint32_t sim_config_count = 0;
    uint32_t sim_until_ms = 0;
    MonitorState sim_kind = STATE_SIM_REBOOT;
    uint32_t last_fetch_ok_ms = 0;
    uint32_t last_sync_attempt_ms = 0;
    uint32_t capture_first_seen_ms = 0;
    uint64_t last_live_captured_at = 0;
    bool has_live_capture = false;
    bool has_capture_age_floor = false;
    uint32_t capture_age_floor_s = 0;
    uint32_t capture_age_floor_ms = 0;
    bool duplicate_capture_seen = false;
    uint32_t duplicate_capture_count = 0;
    bool last_capture_future = false;
    uint64_t last_future_skew_s = 0;
    int last_http_code = 0;
    char last_error[96] = {0};
    bool last_tls_error = false;
    bool last_http_error = false;
    bool last_wifi_error = false;
    bool clock_trusted = false;
    uint64_t device_epoch_s = 0;      // Trusted wall epoch at device_epoch_sync_ms (0 if unsynced)
    uint32_t device_epoch_sync_ms = 0;
    TelemetrySnapshot snapshot;
    SnapshotSummary summary;

    // Animated gauge display values (0..100 eased toward valid host metrics)
    float disp_cpu = 18.0f;
    float disp_ram = 25.0f;
    float disp_disk = 42.0f;
    float disp_health = 100.0f;
};

const char* state_name(MonitorState s);
const char* overall_status_name(OverallStatus s);
const char* systemd_state_name(SystemdActiveState s);
const char* listen_state_name(TcpListenState s);
const char* attribution_name(TcpAttribution a);
const char* faction_name(FactionTheme t);
const char* tcp_visibility_name(TcpVisibility v);
const char* ui_page_name(uint8_t page);

uint8_t team_range_steps(const TeamEntry& t);
uint8_t team_total_steps(const TeamEntry& t);
void clamp_team_selection(MonitorRuntime& rt);
void step_team_view(MonitorRuntime& rt);
bool select_team_view(MonitorRuntime& rt, uint8_t team_idx, uint8_t step_idx);

uint8_t unit_detail_pages(const UnitEntry& u);
uint8_t unit_total_steps(const UnitEntry& u);
void clamp_unit_selection(MonitorRuntime& rt);
void step_unit_view(MonitorRuntime& rt, uint32_t now_ms);
void step_host_view(MonitorRuntime& rt, uint32_t now_ms);

// GPU page views: 0 gauges (GPU 0), 1 history chart, 2 VRAM-by-team diagram,
// then 3..(2+gpu_count-1) gauges for GPU 1..n. Always at least 3 views.
uint8_t gpu_view_count(const TelemetrySnapshot& snap);
void step_gpu_view(MonitorRuntime& rt, uint32_t now_ms);

// Team steps: [USAGE if usage_present][ACCOUNTS if usage_present][port ranges...][DETAIL]
// team_has_usage_steps() tells how many leading usage steps a team has (0 or 2).
uint8_t team_usage_steps(const TeamEntry& t);

// History: append one sample when captured_at differs from the last one
// (always appends when captured_at == 0, as the offline demo does per tick).
void history_reset(MetricHistory& h);
void history_record(MetricHistory& h, const TelemetrySnapshot& snap);
// i = 0 is the oldest valid sample; returns NAN when out of range or missing.
float history_at(const MetricHistory& h, const float* series, uint8_t i);
NullableFloat gpu_mem_pct(const GpuEntry& g);

void init_default_room_profiles(RoomProfileMeta profiles[NUM_ROOM_PROFILES]);
bool validate_https_endpoint(const char* url, char* err_out, size_t err_len);
bool split_https_url(
    const char* url,
    char* host_out,
    size_t host_sz,
    uint16_t& port_out,
    char* path_out,
    size_t path_sz,
    char* err_out = nullptr,
    size_t err_len = 0);
bool format_https_get_request(
    const char* host,
    uint16_t port,
    const char* path,
    const char* bearer_token,
    char* out_buf,
    size_t out_sz,
    size_t& out_len,
    char* err_out = nullptr,
    size_t err_len = 0);
bool validate_sha256_hex(const char* hex);
bool validate_schema_version_int(int ver);

SnapshotSummary summarize_snapshot(const TelemetrySnapshot& snap);
void populate_offline_demo_snapshot(TelemetrySnapshot& snap, uint32_t uptime_s, uint32_t sim_reboot_count);

void set_trusted_wall_clock(MonitorRuntime& rt, uint64_t epoch_s, uint32_t now_ms);
void clear_trusted_wall_clock(MonitorRuntime& rt);
NullableU64 current_wall_epoch_s(const MonitorRuntime& rt, uint32_t now_ms);

CaptureAgeInfo compute_capture_age(const MonitorRuntime& rt, uint32_t now_ms);
NullableU32 compute_fetch_age_s(const MonitorRuntime& rt, uint32_t now_ms);

struct FetchResult {
    uint32_t request_seq = 0;
    uint8_t profile_id = 0;
    bool ok = false;
    bool tls_error = false;
    bool http_error = false;
    int http_code = 0;
    char error[96] = {0};
    uint32_t completed_ms = 0;
    TelemetrySnapshot snapshot;
};

bool should_accept_fetch_result(const FetchResult& res, uint32_t active_gen, int8_t active_profile);
bool apply_fetch_result(MonitorRuntime& rt, const FetchResult& res, uint32_t active_gen, uint32_t now_ms);

void reset_live_capture_state(MonitorRuntime& rt);
bool record_fetched_snapshot(
    MonitorRuntime& rt,
    const TelemetrySnapshot& parsed,
    uint32_t now_ms,
    char* err_out,
    size_t err_len);

MonitorState evaluate_monitor_state(
    const MonitorRuntime& rt,
    uint32_t now_ms,
    bool wifi_connected,
    bool sync_in_flight,
    bool has_valid_snapshot,
    uint16_t stale_warn_s);

FactionTheme effective_faction(const MonitorRuntime& rt);

void step_animated_gauges(MonitorRuntime& rt, float dt_s);

}  // namespace llm
