#include "telemetry_model.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace llm {

namespace {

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

float lerp_clamp(float cur, float target, float alpha) {
    if (alpha < 0.0f) alpha = 0.0f;
    if (alpha > 1.0f) alpha = 1.0f;
    float next = cur + (target - cur) * alpha;
    if (next < 0.0f) next = 0.0f;
    if (next > 100.0f) next = 100.0f;
    return next;
}

bool parse_https_url_parts(
    const char* url,
    size_t& host_off_out,
    size_t& host_len_out,
    uint16_t& port_out,
    const char*& path_ptr_out,
    char* err_out,
    size_t err_len) {
    if (!url || url[0] == '\0') {
        if (err_out && err_len) snprintf(err_out, err_len, "Empty endpoint URL");
        return false;
    }
    size_t len = strlen(url);
    if (len < 10 || len >= MAX_ENDPOINT_URL_BYTES) {
        if (err_out && err_len) snprintf(err_out, err_len, "Endpoint URL length out of bounds (10..255)");
        return false;
    }
    if (!starts_with_ci(url, "https://")) {
        if (err_out && err_len) snprintf(err_out, err_len, "Only https:// endpoints are permitted");
        return false;
    }
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(url[i]);
        if (c <= 0x20 || c >= 0x7f) {
            if (err_out && err_len) snprintf(err_out, err_len, "Whitespace or control characters prohibited");
            return false;
        }
        if (c == '@' || c == '#' || c == '\\' || c == '*') {
            if (err_out && err_len) snprintf(err_out, err_len, "Credentials, fragments, backslashes, or wildcards prohibited");
            return false;
        }
    }

    const char* authority = url + 8;
    const char* slash = strchr(authority, '/');
    size_t auth_len = slash ? static_cast<size_t>(slash - authority) : strlen(authority);
    if (auth_len == 0 || auth_len > 128) {
        if (err_out && err_len) snprintf(err_out, err_len, "Missing or oversized host authority");
        return false;
    }

    const char* colon = nullptr;
    for (size_t i = 0; i < auth_len; ++i) {
        if (authority[i] == ':') {
            if (colon != nullptr) {
                if (err_out && err_len) snprintf(err_out, err_len, "Multiple colons in host authority");
                return false;
            }
            colon = authority + i;
        }
    }

    size_t host_len = colon ? static_cast<size_t>(colon - authority) : auth_len;
    if (host_len == 0 || host_len >= MAX_ENDPOINT_HOST_BYTES) {
        if (err_out && err_len) snprintf(err_out, err_len, "Empty or oversized hostname");
        return false;
    }
    if (authority[0] == '.' || authority[host_len - 1] == '.') {
        if (err_out && err_len) snprintf(err_out, err_len, "Invalid leading/trailing dot in hostname");
        return false;
    }
    for (size_t i = 0; i < host_len; ++i) {
        char c = authority[i];
        bool ok = isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-';
        if (!ok) {
            if (err_out && err_len) snprintf(err_out, err_len, "Invalid hostname character");
            return false;
        }
        if (c == '.' && i + 1 < host_len && authority[i + 1] == '.') {
            if (err_out && err_len) snprintf(err_out, err_len, "Consecutive dots in hostname");
            return false;
        }
    }

    uint16_t port = 443;
    if (colon) {
        size_t port_len = auth_len - host_len - 1;
        if (port_len == 0 || port_len > 5) {
            if (err_out && err_len) snprintf(err_out, err_len, "Invalid port specification");
            return false;
        }
        long pval = 0;
        for (size_t i = 1; i <= port_len; ++i) {
            char c = colon[i];
            if (!isdigit(static_cast<unsigned char>(c))) {
                if (err_out && err_len) snprintf(err_out, err_len, "Non-numeric port");
                return false;
            }
            pval = pval * 10 + (c - '0');
        }
        if (pval < 1 || pval > 65535) {
            if (err_out && err_len) snprintf(err_out, err_len, "Port out of range 1..65535");
            return false;
        }
        port = static_cast<uint16_t>(pval);
    }

    const char* path_ptr = slash ? slash : "/";
    if (strlen(path_ptr) >= MAX_ENDPOINT_PATH_BYTES) {
        if (err_out && err_len) snprintf(err_out, err_len, "Endpoint path exceeds buffer");
        return false;
    }

    host_off_out = 8;
    host_len_out = host_len;
    port_out = port;
    path_ptr_out = path_ptr;
    return true;
}

}  // namespace

const char* state_name(MonitorState s) {
    switch (s) {
        case STATE_OFFLINE_DEMO: return "OFFLINE_DEMO";
        case STATE_SYNTHETIC_SAMPLE: return "SYNTHETIC_DEMO";
        case STATE_WIFI_CONNECTING: return "WIFI_CONNECTING";
        case STATE_WIFI_FAILED: return "WIFI_FAILED";
        case STATE_SYNCING: return "SYNCING";
        case STATE_ONLINE_NOMINAL: return "ONLINE_NOMINAL";
        case STATE_ONLINE_DEGRADED: return "ONLINE_DEGRADED";
        case STATE_ONLINE_CRITICAL: return "ONLINE_CRITICAL";
        case STATE_STALE_DATA: return "STALE_DATA";
        case STATE_TLS_ERROR: return "TLS_ERROR";
        case STATE_HTTP_ERROR: return "HTTP_ERROR";
        case STATE_SIM_REBOOT: return "SIM_REBOOT";
        case STATE_SIM_CONFIG: return "SIM_CONFIG";
        default: return "UNKNOWN";
    }
}

const char* overall_status_name(OverallStatus s) {
    switch (s) {
        case OVERALL_NOMINAL: return "nominal";
        case OVERALL_DEGRADED: return "degraded";
        case OVERALL_CRITICAL: return "critical";
        default: return "unknown";
    }
}

const char* systemd_state_name(SystemdActiveState s) {
    switch (s) {
        case UNIT_ACTIVE: return "active";
        case UNIT_RELOADING: return "reloading";
        case UNIT_INACTIVE: return "inactive";
        case UNIT_FAILED: return "failed";
        case UNIT_ACTIVATING: return "activating";
        case UNIT_DEACTIVATING: return "deactivating";
        case UNIT_MAINTENANCE: return "maintenance";
        case UNIT_REFRESHING: return "refreshing";
        case UNIT_NULL:
        default: return "null";
    }
}

const char* listen_state_name(TcpListenState s) {
    switch (s) {
        case LISTEN_LISTENING: return "listening";
        case LISTEN_NOT_LISTENING: return "not_listening";
        case LISTEN_UNKNOWN:
        default: return "unknown";
    }
}

const char* attribution_name(TcpAttribution a) {
    switch (a) {
        case ATTR_UNIT_MAIN_PID: return "unit_main_pid";
        case ATTR_UNKNOWN:
        default: return "unknown";
    }
}

const char* faction_name(FactionTheme t) {
    switch (t) {
        case THEME_REBEL: return "REBEL";
        case THEME_IMPERIAL: return "IMPERIAL";
        case THEME_AUTO:
        default: return "AUTO";
    }
}

const char* tcp_visibility_name(TcpVisibility v) {
    switch (v) {
        case TCP_VIS_COMPLETE: return "complete";
        case TCP_VIS_PARTIAL: return "partial";
        case TCP_VIS_UNKNOWN:
        default: return "unknown";
    }
}

const char* ui_page_name(uint8_t page) {
    switch (page) {
        case UI_PAGE_RADAR: return "RADAR";
        case UI_PAGE_UNITS: return "UNITS";
        case UI_PAGE_TEAMS: return "TEAMS";
        case UI_PAGE_TEMP_CPU: return "TEMP_CPU";
        case UI_PAGE_TEMP_GPU: return "TEMP_GPU";
        case UI_PAGE_TEMP_DIE: return "TEMP_DIE";
        case UI_PAGE_HOST: return "HOST";
        default: return "UNKNOWN";
    }
}

uint8_t team_range_steps(const TeamEntry& t) {
    return (t.observed_tcp_count > 0) ? t.observed_tcp_count : 1;
}

uint8_t team_usage_steps(const TeamEntry& t) {
    // USAGE summary card, then the online-accounts list.
    return t.usage_present ? 2 : 0;
}

uint8_t team_total_steps(const TeamEntry& t) {
    // [usage steps] then each observed TCP range (or NONE/UNK), then the
    // final step with full unclipped team/block/visibility details.
    return static_cast<uint8_t>(team_usage_steps(t) + team_range_steps(t) + 1);
}

NullableFloat gpu_mem_pct(const GpuEntry& g) {
    if (!g.mem_used_bytes.valid || !g.mem_total_bytes.valid || g.mem_total_bytes.value == 0) {
        return {false, 0.0f};
    }
    return {true, static_cast<float>(100.0 * static_cast<double>(g.mem_used_bytes.value) /
                                     static_cast<double>(g.mem_total_bytes.value))};
}

uint8_t gpu_view_count(const TelemetrySnapshot& snap) {
    return static_cast<uint8_t>(3 + (snap.gpu_count > 1 ? snap.gpu_count - 1 : 0));
}

void step_gpu_view(MonitorRuntime& rt, uint32_t now_ms) {
    rt.gpu_view = static_cast<uint8_t>((rt.gpu_view + 1) % gpu_view_count(rt.snapshot));
    rt.gpu_manual_until_ms = now_ms + 15000UL;
}

void history_reset(MetricHistory& h) {
    h = MetricHistory{};
}

namespace {
float nullable_or_nan(const NullableFloat& v) {
    return v.valid ? v.value : NAN;
}
}  // namespace

void history_record(MetricHistory& h, const TelemetrySnapshot& snap) {
    if (snap.captured_at != 0 && h.count > 0 && snap.captured_at == h.last_captured_at) {
        return;
    }
    const GpuEntry* g = snap.gpu_count > 0 ? &snap.gpus[0] : nullptr;
    float gpu_temp = NAN;
    if (g && g->temp_c.valid) {
        gpu_temp = g->temp_c.value;
    } else if (snap.temperatures.present && snap.temperatures.gpu_c.valid) {
        gpu_temp = snap.temperatures.gpu_c.value;
    }
    float ram = NAN;
    if (snap.ram.total_bytes.valid && snap.ram.available_bytes.valid && snap.ram.total_bytes.value > 0) {
        ram = static_cast<float>(100.0 * (1.0 - static_cast<double>(snap.ram.available_bytes.value) /
                                                   static_cast<double>(snap.ram.total_bytes.value)));
    }
    uint8_t i = h.head;
    h.gpu_util[i] = g ? nullable_or_nan(g->util_pct) : NAN;
    h.gpu_temp[i] = gpu_temp;
    h.gpu_mem_pct[i] = g ? nullable_or_nan(gpu_mem_pct(*g)) : NAN;
    h.cpu_busy[i] = nullable_or_nan(snap.cpu.busy_pct);
    h.ram_pct[i] = ram;
    h.head = static_cast<uint8_t>((h.head + 1) % HISTORY_LEN);
    if (h.count < HISTORY_LEN) ++h.count;
    h.last_captured_at = snap.captured_at;
}

float history_at(const MetricHistory& h, const float* series, uint8_t i) {
    if (!series || i >= h.count) return NAN;
    uint8_t oldest = static_cast<uint8_t>((h.head + HISTORY_LEN - h.count) % HISTORY_LEN);
    return series[(oldest + i) % HISTORY_LEN];
}

void clamp_team_selection(MonitorRuntime& rt) {
    if (rt.snapshot.team_count == 0) {
        rt.selected_team_idx = 0;
        rt.selected_team_step = 0;
        return;
    }
    if (rt.selected_team_idx >= rt.snapshot.team_count) {
        rt.selected_team_idx = 0;
        rt.selected_team_step = 0;
    }
    uint8_t max_steps = team_total_steps(rt.snapshot.teams[rt.selected_team_idx]);
    if (rt.selected_team_step >= max_steps) {
        rt.selected_team_step = 0;
    }
}

void step_team_view(MonitorRuntime& rt) {
    clamp_team_selection(rt);
    if (rt.snapshot.team_count == 0) {
        return;
    }
    uint8_t total = team_total_steps(rt.snapshot.teams[rt.selected_team_idx]);
    if (rt.selected_team_step + 1 < total) {
        ++rt.selected_team_step;
    } else {
        rt.selected_team_step = 0;
        rt.selected_team_idx = static_cast<uint8_t>((rt.selected_team_idx + 1) % rt.snapshot.team_count);
    }
}

bool select_team_view(MonitorRuntime& rt, uint8_t team_idx, uint8_t step_idx) {
    if (rt.snapshot.team_count == 0 || team_idx >= rt.snapshot.team_count) {
        return false;
    }
    uint8_t total = team_total_steps(rt.snapshot.teams[team_idx]);
    if (step_idx >= total) {
        return false;
    }
    rt.selected_team_idx = team_idx;
    rt.selected_team_step = step_idx;
    return true;
}

namespace {
uint8_t wrapped_line_count(size_t prefix_len, const char* s, size_t max_cols) {
    size_t total = prefix_len + (s ? strlen(s) : 0);
    if (total == 0) return 1;
    return static_cast<uint8_t>((total + max_cols - 1) / max_cols);
}
}  // namespace

uint8_t unit_detail_pages(const UnitEntry& u) {
    if (strlen(u.team) <= 19 && strlen(u.unit) <= 19 && strlen(u.id) <= 6) {
        return 0;
    }
    uint8_t lines = static_cast<uint8_t>(
        wrapped_line_count(4, u.id, 25) +
        wrapped_line_count(6, u.team, 25) +
        wrapped_line_count(5, u.unit, 25));
    return static_cast<uint8_t>((lines + 3) / 4);
}

uint8_t unit_total_steps(const UnitEntry& u) {
    return static_cast<uint8_t>(2 + unit_detail_pages(u));
}

void clamp_unit_selection(MonitorRuntime& rt) {
    if (rt.snapshot.unit_count == 0) {
        rt.selected_unit_idx = 0;
        rt.selected_unit_step = 0;
        return;
    }
    if (rt.selected_unit_idx >= rt.snapshot.unit_count) {
        rt.selected_unit_idx = 0;
        rt.selected_unit_step = 0;
    }
    uint8_t max_steps = unit_total_steps(rt.snapshot.units[rt.selected_unit_idx]);
    if (rt.selected_unit_step >= max_steps) {
        rt.selected_unit_step = 0;
    }
}

void step_unit_view(MonitorRuntime& rt, uint32_t now_ms) {
    clamp_unit_selection(rt);
    if (rt.snapshot.unit_count == 0) {
        return;
    }
    uint8_t total = unit_total_steps(rt.snapshot.units[rt.selected_unit_idx]);
    if (rt.selected_unit_step + 1 < total) {
        ++rt.selected_unit_step;
    } else {
        rt.selected_unit_step = 0;
        rt.selected_unit_idx = static_cast<uint8_t>((rt.selected_unit_idx + 1) % rt.snapshot.unit_count);
    }
    rt.unit_manual_until_ms = now_ms + 15000UL;
}

void step_host_view(MonitorRuntime& rt, uint32_t now_ms) {
    rt.host_subpage = static_cast<uint8_t>((rt.host_subpage + 1) % 3);
    rt.host_manual_until_ms = now_ms + 15000UL;
}

void init_default_room_profiles(RoomProfileMeta profiles[NUM_ROOM_PROFILES]) {
    for (int i = 0; i < NUM_ROOM_PROFILES; ++i) {
        profiles[i] = RoomProfileMeta{};
    }

    profiles[0].id = 0;
    snprintf(profiles[0].label, sizeof(profiles[0].label), "Lab A");
    profiles[0].ssid[0] = '\0';
    profiles[0].auth_mode = AUTH_SHARED_PSK;
    profiles[0].poll_interval_s = 15;
    profiles[0].stale_warn_s = 60;
    profiles[0].stale_crit_s = 180;
    profiles[0].enabled = false;

    profiles[1].id = 1;
    snprintf(profiles[1].label, sizeof(profiles[1].label), "Lab B");
    profiles[1].ssid[0] = '\0';
    profiles[1].auth_mode = AUTH_SHARED_PSK;
    profiles[1].poll_interval_s = 15;
    profiles[1].stale_warn_s = 60;
    profiles[1].stale_crit_s = 180;
    profiles[1].enabled = false;
}

bool validate_https_endpoint(const char* url, char* err_out, size_t err_len) {
    size_t host_off = 0;
    size_t host_len = 0;
    uint16_t port = 443;
    const char* path_ptr = nullptr;
    if (!parse_https_url_parts(url, host_off, host_len, port, path_ptr, err_out, err_len)) {
        return false;
    }
    if (err_out && err_len) snprintf(err_out, err_len, "OK");
    return true;
}

bool split_https_url(
    const char* url,
    char* host_out,
    size_t host_sz,
    uint16_t& port_out,
    char* path_out,
    size_t path_sz,
    char* err_out,
    size_t err_len) {
    if (!host_out || host_sz == 0 || !path_out || path_sz == 0) {
        if (err_out && err_len) snprintf(err_out, err_len, "Invalid URL output buffer");
        return false;
    }
    host_out[0] = '\0';
    path_out[0] = '\0';

    size_t host_off = 0;
    size_t host_len = 0;
    uint16_t port = 443;
    const char* path_ptr = nullptr;
    if (!parse_https_url_parts(url, host_off, host_len, port, path_ptr, err_out, err_len)) {
        return false;
    }
    if (host_len >= host_sz) {
        if (err_out && err_len) snprintf(err_out, err_len, "Endpoint host exceeds buffer");
        return false;
    }
    size_t path_len = strlen(path_ptr);
    if (path_len == 0 || path_len >= path_sz) {
        if (err_out && err_len) snprintf(err_out, err_len, "Endpoint path exceeds buffer");
        return false;
    }

    memcpy(host_out, url + host_off, host_len);
    host_out[host_len] = '\0';
    port_out = port;
    memcpy(path_out, path_ptr, path_len + 1);
    if (err_out && err_len) snprintf(err_out, err_len, "OK");
    return true;
}

bool format_https_get_request(
    const char* host,
    uint16_t port,
    const char* path,
    const char* bearer_token,
    char* out_buf,
    size_t out_sz,
    size_t& out_len,
    char* err_out,
    size_t err_len) {
    out_len = 0;
    if (!out_buf || out_sz == 0 || !host || host[0] == '\0' || !path || path[0] != '/') {
        if (err_out && err_len) snprintf(err_out, err_len, "Invalid HTTP request arguments");
        return false;
    }
    out_buf[0] = '\0';

    char port_suffix[12] = {0};
    if (port != 443) {
        snprintf(port_suffix, sizeof(port_suffix), ":%u", static_cast<unsigned>(port));
    }

    int n = 0;
    if (bearer_token && bearer_token[0] != '\0') {
        n = snprintf(
            out_buf, out_sz,
            "GET %s HTTP/1.1\r\n"
            "Host: %s%s\r\n"
            "User-Agent: LoughLabMonitor/1.0\r\n"
            "Accept: application/json\r\n"
            "Accept-Encoding: identity\r\n"
            "Connection: close\r\n"
            "Authorization: Bearer %s\r\n\r\n",
            path, host, port_suffix, bearer_token);
    } else {
        n = snprintf(
            out_buf, out_sz,
            "GET %s HTTP/1.1\r\n"
            "Host: %s%s\r\n"
            "User-Agent: LoughLabMonitor/1.0\r\n"
            "Accept: application/json\r\n"
            "Accept-Encoding: identity\r\n"
            "Connection: close\r\n\r\n",
            path, host, port_suffix);
    }
    if (n <= 0 || static_cast<size_t>(n) >= out_sz) {
        memset(out_buf, 0, out_sz);
        if (err_out && err_len) snprintf(err_out, err_len, "Outgoing HTTP request truncated");
        return false;
    }
    out_len = static_cast<size_t>(n);
    if (err_out && err_len) snprintf(err_out, err_len, "OK");
    return true;
}

bool validate_sha256_hex(const char* hex) {
    if (!hex || strlen(hex) != 64) return false;
    for (size_t i = 0; i < 64; ++i) {
        if (!isxdigit(static_cast<unsigned char>(hex[i]))) return false;
    }
    return true;
}

bool validate_schema_version_int(int ver) {
    return ver == SCHEMA_SUPPORTED_VERSION;
}

SnapshotSummary summarize_snapshot(const TelemetrySnapshot& snap) {
    SnapshotSummary s;
    s.registered_units = snap.unit_count;

    if (snap.ram.total_bytes.valid && snap.ram.available_bytes.valid && snap.ram.total_bytes.value > 0) {
        double tot = static_cast<double>(snap.ram.total_bytes.value);
        double avail = static_cast<double>(snap.ram.available_bytes.value);
        double used = (avail <= tot) ? (tot - avail) : 0.0;
        s.ram_used_pct.valid = true;
        s.ram_used_pct.value = static_cast<float>((used / tot) * 100.0);
    }

    if (snap.root_disk.total_bytes.valid && snap.root_disk.used_bytes.valid && snap.root_disk.total_bytes.value > 0) {
        double tot = static_cast<double>(snap.root_disk.total_bytes.value);
        double used = static_cast<double>(snap.root_disk.used_bytes.value);
        s.disk_used_pct.valid = true;
        s.disk_used_pct.value = static_cast<float>((used / tot) * 100.0);
    }

    bool any_degraded = false;
    bool any_critical = false;

    if (!snap.cpu.busy_pct.valid || !snap.ram.total_bytes.valid || !snap.uptime_s.valid) {
        any_degraded = true;
    }
    if (snap.cpu.busy_pct.valid && snap.cpu.busy_pct.value >= 92.0f) {
        any_critical = true;
    } else if (snap.cpu.busy_pct.valid && snap.cpu.busy_pct.value >= 78.0f) {
        any_degraded = true;
    }
    if (s.ram_used_pct.valid && s.ram_used_pct.value >= 95.0f) {
        any_critical = true;
    }

    for (uint8_t i = 0; i < snap.unit_count; ++i) {
        const UnitEntry& u = snap.units[i];
        bool unit_active = (u.active_state == UNIT_ACTIVE ||
                            u.active_state == UNIT_RELOADING ||
                            u.active_state == UNIT_REFRESHING);
        if (u.active_state == UNIT_NULL) {
            ++s.unavailable_units;
            any_degraded = true;
        } else {
            ++s.known_state_units;
        }
        if (unit_active && u.activations_observed.valid && u.activations_observed.value == 1) {
            ++s.confirmed_active_units;
        }
        if (u.active_state == UNIT_FAILED) {
            ++s.failed_units;
            any_critical = true;
        } else if (u.active_state == UNIT_INACTIVE) {
            ++s.inactive_units;
            any_degraded = true;
        } else if (u.active_state == UNIT_ACTIVATING ||
                   u.active_state == UNIT_DEACTIVATING ||
                   u.active_state == UNIT_MAINTENANCE) {
            any_degraded = true;
        }

        bool has_pid_listener = false;
        for (uint8_t p = 0; p < u.tcp_count; ++p) {
            ++s.total_ports;
            if (u.tcp[p].listen == LISTEN_LISTENING) {
                ++s.listening_ports;
                if (u.tcp[p].attribution == ATTR_UNIT_MAIN_PID) {
                    has_pid_listener = true;
                } else {
                    any_degraded = true;
                }
            } else if (u.tcp[p].listen == LISTEN_UNKNOWN) {
                ++s.unknown_ports;
                any_degraded = true;
            } else {
                any_degraded = true;
            }
        }
        if (has_pid_listener) {
            ++s.confirmed_pid_listeners;
        }
    }

    if (s.registered_units > 0 && s.known_state_units > 0) {
        s.active_units_pct.valid = true;
        s.active_units_pct.value = (100.0f * static_cast<float>(s.confirmed_active_units)) /
                                   static_cast<float>(s.registered_units);
    }

    if (snap.unit_count > 0 && s.confirmed_active_units == 0 && s.failed_units == 0 &&
        s.inactive_units == snap.unit_count) {
        any_critical = true;
    }

    if (any_critical) s.derived_status = OVERALL_CRITICAL;
    else if (any_degraded) s.derived_status = OVERALL_DEGRADED;
    else s.derived_status = OVERALL_NOMINAL;

    return s;
}

namespace {
// Value-initialized once in static storage. Assigning from it avoids building a
// multi-KB TelemetrySnapshot temporary on small task stacks (the serial command
// path overflowed its stack doing `= TelemetrySnapshot{}`).
const TelemetrySnapshot& empty_snapshot() {
    static const TelemetrySnapshot kEmpty{};
    return kEmpty;
}
}  // namespace

void populate_offline_demo_snapshot(TelemetrySnapshot& snap, uint32_t uptime_s, uint32_t sim_reboot_count) {
    snap = empty_snapshot();
    snap.schema_version = 1;
    snap.profile = PROFILE_SYNTHETIC;
    snap.captured_at = 1785589200ULL + uptime_s;
    snprintf(snap.host, sizeof(snap.host), "Example Lab (Demo)");

    snap.uptime_s = {true, 3600ULL + uptime_s};
    snap.boot_at = {true, 1785585600ULL + (sim_reboot_count * 60ULL)};
    snap.from_network = false;
    snap.received_uptime_ms = uptime_s * 1000UL;

    uint32_t phase = uptime_s % 45;
    float wave = sinf(static_cast<float>(uptime_s) * 0.25f);
    float wave2 = cosf(static_cast<float>(uptime_s) * 0.17f);

    float busy = 28.0f + 18.0f * (0.5f + 0.5f * wave);
    if (phase >= 24 && phase < 36) busy += 36.0f;
    if (busy > 96.0f) busy = 96.0f;

    snap.cpu.load_1m = {true, 0.65f + (busy / 45.0f)};
    snap.cpu.load_5m = {true, 0.75f};
    snap.cpu.load_15m = {true, 0.50f};
    snap.cpu.busy_pct = {true, busy};

    uint64_t ram_tot = 8589934592ULL;
    uint64_t ram_avail = static_cast<uint64_t>(ram_tot * (0.72 - 0.15 * (0.5 + 0.5 * wave2)));
    snap.ram.total_bytes = {true, ram_tot};
    snap.ram.available_bytes = {true, ram_avail};

    snap.root_disk.total_bytes = {true, 102400000000ULL};
    snap.root_disk.used_bytes = {true, 61440000000ULL};
    snap.root_disk.available_bytes = {true, 38912000000ULL};

    snap.unit_count = 3;

    // Unit 0: Team Heron (confirmed active + main PID listening)
    snprintf(snap.units[0].id, sizeof(snap.units[0].id), "web");
    snprintf(snap.units[0].team, sizeof(snap.units[0].team), "Team Heron");
    snprintf(snap.units[0].unit, sizeof(snap.units[0].unit), "demo-web.service");
    snap.units[0].active_state = UNIT_ACTIVE;
    snap.units[0].latest_activation_at = {true, 1785587400ULL};
    snap.units[0].activations_observed = {true, 1};
    snap.units[0].tcp_count = 2;
    snap.units[0].tcp[0] = {8080, LISTEN_LISTENING, ATTR_UNIT_MAIN_PID};
    snap.units[0].tcp[1] = {8443, (phase >= 12 && phase < 24) ? LISTEN_LISTENING : LISTEN_NOT_LISTENING,
                            (phase >= 12 && phase < 24) ? ATTR_UNIT_MAIN_PID : ATTR_UNKNOWN};

    // Unit 1: Team Kestrel (active, worker listener unattributed)
    snprintf(snap.units[1].id, sizeof(snap.units[1].id), "worker");
    snprintf(snap.units[1].team, sizeof(snap.units[1].team), "Team Kestrel");
    snprintf(snap.units[1].unit, sizeof(snap.units[1].unit), "demo-worker.service");
    snap.units[1].active_state = (phase >= 28 && phase < 36) ? UNIT_FAILED : UNIT_ACTIVE;
    snap.units[1].latest_activation_at = {true, 1785588300ULL};
    snap.units[1].activations_observed = {true, 1};
    snap.units[1].tcp_count = 2;
    snap.units[1].tcp[0] = {8080, LISTEN_LISTENING, ATTR_UNKNOWN};
    snap.units[1].tcp[1] = {9000, LISTEN_LISTENING, ATTR_UNKNOWN};

    // Unit 2: Team Finch (registered, inactive/idle)
    snprintf(snap.units[2].id, sizeof(snap.units[2].id), "idle");
    snprintf(snap.units[2].team, sizeof(snap.units[2].team), "Team Finch");
    snprintf(snap.units[2].unit, sizeof(snap.units[2].unit), "demo-idle.service");
    snap.units[2].active_state = (phase >= 10 && phase < 20) ? UNIT_ACTIVATING : UNIT_INACTIVE;
    snap.units[2].latest_activation_at = {false, 0};
    snap.units[2].activations_observed = {false, 0};
    snap.units[2].tcp_count = 1;
    snap.units[2].tcp[0] = {9443, LISTEN_NOT_LISTENING, ATTR_UNKNOWN};

    // Simulated server temperatures (strictly marked simulated in synthetic/demo mode)
    snap.temperatures.present = true;
    snap.temperatures.cpu_c = {true, 54.0f + 8.0f * (0.5f + 0.5f * wave)};
    snap.temperatures.gpu_c = {true, 46.0f + 10.0f * (0.5f + 0.5f * wave2)};

    // Full six-team synthetic dataset (assigned 100-port blocks & observed local TCP listener ranges)
    snap.teams_present = true;
    snap.team_count = 6;

    snprintf(snap.teams[0].name, sizeof(snap.teams[0].name), "Team Alpha");
    snap.teams[0].port_first = 8100;
    snap.teams[0].port_last = 8199;
    snap.teams[0].tcp_visibility = TCP_VIS_COMPLETE;
    snap.teams[0].observed_tcp_count = 3;
    snap.teams[0].observed_tcp[0] = {8100, 8100};
    snap.teams[0].observed_tcp[1] = {8120, 8122};
    snap.teams[0].observed_tcp[2] = {8180, 8181};

    snprintf(snap.teams[1].name, sizeof(snap.teams[1].name), "Team Bravo");
    snap.teams[1].port_first = 8200;
    snap.teams[1].port_last = 8299;
    snap.teams[1].tcp_visibility = TCP_VIS_COMPLETE;
    snap.teams[1].observed_tcp_count = 2;
    snap.teams[1].observed_tcp[0] = {8201, 8201};
    snap.teams[1].observed_tcp[1] = {8244, 8244};

    snprintf(snap.teams[2].name, sizeof(snap.teams[2].name), "Team Charlie-Extended-Gateway-Node");
    snap.teams[2].port_first = 8300;
    snap.teams[2].port_last = 8399;
    snap.teams[2].tcp_visibility = TCP_VIS_PARTIAL;
    snap.teams[2].observed_tcp_count = 1;
    snap.teams[2].observed_tcp[0] = {8310, 8315};

    snprintf(snap.teams[3].name, sizeof(snap.teams[3].name), "Team Delta");
    snap.teams[3].port_first = 8400;
    snap.teams[3].port_last = 8499;
    snap.teams[3].tcp_visibility = TCP_VIS_COMPLETE;
    snap.teams[3].observed_tcp_count = 0;

    snprintf(snap.teams[4].name, sizeof(snap.teams[4].name), "Team Echo");
    snap.teams[4].port_first = 8500;
    snap.teams[4].port_last = 8599;
    snap.teams[4].tcp_visibility = TCP_VIS_UNKNOWN;
    snap.teams[4].observed_tcp_count = 0;

    snprintf(snap.teams[5].name, sizeof(snap.teams[5].name), "Team Foxtrot");
    snap.teams[5].port_first = 8600;
    snap.teams[5].port_last = 8699;
    snap.teams[5].tcp_visibility = TCP_VIS_COMPLETE;
    snap.teams[5].observed_tcp_count = 2;
    snap.teams[5].observed_tcp[0] = {8600, 8603};
    snap.teams[5].observed_tcp[1] = {8650, 8650};

    // Synthetic GPU: a training burst every 45 s drives utilisation, memory and heat.
    const uint64_t gib = 1073741824ULL;
    float burst = (phase >= 20 && phase < 38) ? 1.0f : 0.0f;
    float util = 22.0f + 14.0f * (0.5f + 0.5f * wave) + 55.0f * burst;
    if (util > 99.0f) util = 99.0f;
    snap.gpu_count = 1;
    GpuEntry& g = snap.gpus[0];
    g.index = 0;
    snprintf(g.name, sizeof(g.name), "Demo GPU 16G");
    g.util_pct = {true, util};
    g.mem_total_bytes = {true, 16ULL * gib};
    g.temp_c = {true, 44.0f + 0.34f * util};
    g.power_w = {true, 38.0f + 1.05f * util};
    g.power_limit_w = {true, 140.0f};
    g.fan_pct = {true, 30.0f + 0.5f * util};
    snap.temperatures.gpu_c = g.temp_c;
    snap.gpu_procs_visible = true;

    struct DemoUsage { uint8_t total, online; const char* names[3]; uint8_t sessions, procs; uint64_t mem_mib; };
    const DemoUsage usage[6] = {
        {3, 2, {"rey", "finn", nullptr}, 3, 2, 3072},
        {2, 1, {"poe", nullptr, nullptr}, 1, 1, 1536},
        {3, 3, {"leia", "luke", "han"}, 4, 1, 1024},
        {2, 0, {nullptr, nullptr, nullptr}, 0, 0, 0},
        {2, 1, {"lando", nullptr, nullptr}, 1, 0, 0},
        {3, 1, {"ahsoka", nullptr, nullptr}, 2, 1, 512},
    };
    uint64_t used = 0;
    for (uint8_t i = 0; i < 6; ++i) {
        TeamEntry& t = snap.teams[i];
        const DemoUsage& u = usage[i];
        t.usage_present = true;
        t.accounts_total = u.total;
        t.accounts_online = {true, u.online};
        t.online_count = u.online;
        for (uint8_t n = 0; n < u.online; ++n) {
            snprintf(t.online[n], sizeof(t.online[n]), "%s", u.names[n]);
        }
        t.sessions = {true, u.sessions};
        t.gpu_procs = {true, u.procs};
        // Team Alpha's job grows during the burst.
        uint64_t mem = u.mem_mib * 1048576ULL;
        if (i == 0 && burst > 0.0f) mem += 6ULL * gib;
        t.gpu_mem_bytes = {true, mem};
        used += mem;
    }
    snap.gpu_other_mem_bytes = {true, 512ULL * 1048576ULL};
    used += snap.gpu_other_mem_bytes.value;
    g.mem_used_bytes = {true, used};
}

void set_trusted_wall_clock(MonitorRuntime& rt, uint64_t epoch_s, uint32_t now_ms) {
    if (epoch_s > 1700000000ULL) {
        // Snapshot existing capture age floor before updating wall clock so a backwards
        // resync can never shrink or falsely freshen an identical captured_at.
        if (rt.has_live_capture && rt.snapshot.profile != PROFILE_SYNTHETIC && rt.snapshot.from_network) {
            CaptureAgeInfo cur = compute_capture_age(rt, now_ms);
            uint64_t best_s = 0;
            if (rt.has_capture_age_floor) {
                uint32_t el = (static_cast<int32_t>(now_ms - rt.capture_age_floor_ms) >= 0)
                                  ? (now_ms - rt.capture_age_floor_ms) : 0;
                best_s = static_cast<uint64_t>(rt.capture_age_floor_s) + static_cast<uint64_t>(el / 1000UL);
            }
            uint32_t hold_ms = (static_cast<int32_t>(now_ms - rt.capture_first_seen_ms) >= 0)
                                   ? (now_ms - rt.capture_first_seen_ms) : 0;
            uint64_t hold_s = hold_ms / 1000UL;
            if (hold_s > best_s) best_s = hold_s;
            if (cur.valid && cur.age_s > best_s) best_s = cur.age_s;
            if (cur.valid || rt.has_capture_age_floor) {
                rt.has_capture_age_floor = true;
                rt.capture_age_floor_s = best_s > 0xFFFFFFFFULL ? 0xFFFFFFFFUL : static_cast<uint32_t>(best_s);
                rt.capture_age_floor_ms = now_ms;
            }
        }
        rt.clock_trusted = true;
        rt.device_epoch_s = epoch_s;
        rt.device_epoch_sync_ms = now_ms;
    }
}

void clear_trusted_wall_clock(MonitorRuntime& rt) {
    rt.clock_trusted = false;
    rt.device_epoch_s = 0;
    rt.device_epoch_sync_ms = 0;
}

NullableU64 current_wall_epoch_s(const MonitorRuntime& rt, uint32_t now_ms) {
    if (!rt.clock_trusted || rt.device_epoch_s <= 1700000000ULL) {
        return {false, 0};
    }
    uint32_t elapsed_ms = (static_cast<int32_t>(now_ms - rt.device_epoch_sync_ms) >= 0)
                              ? (now_ms - rt.device_epoch_sync_ms) : 0;
    return {true, rt.device_epoch_s + static_cast<uint64_t>(elapsed_ms / 1000UL)};
}

CaptureAgeInfo compute_capture_age(const MonitorRuntime& rt, uint32_t now_ms) {
    CaptureAgeInfo info;
    if (rt.snapshot.profile == PROFILE_SYNTHETIC || rt.active_profile < 0 || !rt.snapshot.from_network) {
        // PROTOCOL.md: synthetic examples are excluded from live freshness decisions.
        return info;
    }
    uint64_t hold_s = 0;
    if (rt.has_live_capture) {
        uint32_t hold_ms = (static_cast<int32_t>(now_ms - rt.capture_first_seen_ms) >= 0)
                               ? (now_ms - rt.capture_first_seen_ms) : 0;
        hold_s = hold_ms / 1000UL;
        info.observed_hold_s = hold_s > 0xFFFFFFFFULL ? 0xFFFFFFFFUL : static_cast<uint32_t>(hold_s);
        info.repeated_capture = rt.duplicate_capture_seen;
    }

    uint64_t floor_s = hold_s;
    if (rt.has_capture_age_floor) {
        uint32_t f_el = (static_cast<int32_t>(now_ms - rt.capture_age_floor_ms) >= 0)
                            ? (now_ms - rt.capture_age_floor_ms) : 0;
        uint64_t f_val = static_cast<uint64_t>(rt.capture_age_floor_s) + static_cast<uint64_t>(f_el / 1000UL);
        if (f_val > floor_s) floor_s = f_val;
    }

    NullableU64 wall = current_wall_epoch_s(rt, now_ms);
    if (!wall.valid) {
        // Without a trusted clock, source capture age is unknown (never fabricated as 0s).
        return info;
    }

    if (rt.snapshot.captured_at > wall.value) {
        if (rt.has_capture_age_floor) {
            // Backwards clock resync pushed wall behind an already-aged identical capture:
            // retain monotonic floor so age never decreases or becomes falsely fresh.
            info.valid = true;
            info.age_s = floor_s > 0xFFFFFFFFULL ? 0xFFFFFFFFUL : static_cast<uint32_t>(floor_s);
            return info;
        }
        info.is_future = true;
        info.future_skew_s = rt.snapshot.captured_at - wall.value;
        return info;
    }

    uint64_t diff = wall.value - rt.snapshot.captured_at;
    if (rt.has_live_capture && floor_s > diff) {
        diff = floor_s;
    }
    info.valid = true;
    info.age_s = diff > 0xFFFFFFFFULL ? 0xFFFFFFFFUL : static_cast<uint32_t>(diff);
    return info;
}

NullableU32 compute_fetch_age_s(const MonitorRuntime& rt, uint32_t now_ms) {
    if (rt.active_profile < 0 || !rt.snapshot.from_network || rt.last_fetch_ok_ms == 0) {
        return {false, 0};
    }
    return {true, static_cast<uint32_t>((now_ms - rt.last_fetch_ok_ms) / 1000UL)};
}

bool should_accept_fetch_result(const FetchResult& res, uint32_t active_gen, int8_t active_profile) {
    if (active_profile < 0) return false;
    if (res.request_seq != active_gen) return false;
    if (static_cast<int8_t>(res.profile_id) != active_profile) return false;
    return true;
}

bool apply_fetch_result(MonitorRuntime& rt, const FetchResult& res, uint32_t active_gen, uint32_t now_ms) {
    if (!should_accept_fetch_result(res, active_gen, rt.active_profile)) {
        return false;
    }

    rt.last_http_code = res.http_code;
    if (!res.ok) {
        rt.last_tls_error = res.tls_error;
        rt.last_http_error = res.http_error;
        snprintf(rt.last_error, sizeof(rt.last_error), "%s", res.error);
        return false;
    }

    rt.last_tls_error = false;
    rt.last_http_error = false;
    char rec_err[96] = {0};
    if (!record_fetched_snapshot(rt, res.snapshot, now_ms, rec_err, sizeof(rec_err))) {
        rt.last_http_error = true;
        snprintf(rt.last_error, sizeof(rt.last_error), "%s", rec_err);
        return false;
    }
    rt.last_error[0] = '\0';
    return true;
}

void reset_live_capture_state(MonitorRuntime& rt) {
    rt.last_fetch_ok_ms = 0;
    rt.last_sync_attempt_ms = 0;
    rt.capture_first_seen_ms = 0;
    rt.last_live_captured_at = 0;
    rt.has_live_capture = false;
    rt.has_capture_age_floor = false;
    rt.capture_age_floor_s = 0;
    rt.capture_age_floor_ms = 0;
    rt.duplicate_capture_seen = false;
    rt.duplicate_capture_count = 0;
    rt.last_capture_future = false;
    rt.last_future_skew_s = 0;
    rt.last_http_code = 0;
    rt.last_tls_error = false;
    rt.last_http_error = false;
    rt.last_wifi_error = false;
    rt.last_error[0] = '\0';
    // Never carry demo/example (or another profile's) teams into a live session:
    // show an empty "awaiting transmission" capture until the server answers.
    rt.snapshot = empty_snapshot();  // static source: no multi-KB stack temporary (serial task stack)
    snprintf(rt.snapshot.host, sizeof(rt.snapshot.host), "Awaiting transmission");
    rt.snapshot.from_network = false;
    rt.summary = summarize_snapshot(rt.snapshot);
    rt.selected_team_idx = 0;
    rt.selected_team_step = 0;
    rt.selected_unit_idx = 0;
    rt.selected_unit_step = 0;
    rt.gpu_view = 0;
    history_reset(rt.history);
}

bool record_fetched_snapshot(
    MonitorRuntime& rt,
    const TelemetrySnapshot& parsed,
    uint32_t now_ms,
    char* err_out,
    size_t err_len) {
    if (parsed.profile == PROFILE_SYNTHETIC) {
        rt.snapshot = parsed;
        rt.snapshot.from_network = true;
        rt.summary = summarize_snapshot(rt.snapshot);
        rt.last_fetch_ok_ms = now_ms;
        rt.has_live_capture = false;
        rt.last_live_captured_at = 0;
        rt.capture_first_seen_ms = 0;
        rt.has_capture_age_floor = false;
        rt.capture_age_floor_s = 0;
        rt.capture_age_floor_ms = 0;
        rt.duplicate_capture_seen = false;
        rt.duplicate_capture_count = 0;
        rt.last_capture_future = false;
        rt.last_future_skew_s = 0;
        history_record(rt.history, rt.snapshot);
        if (rt.gpu_view >= gpu_view_count(rt.snapshot)) rt.gpu_view = 0;
        clamp_team_selection(rt);
        clamp_unit_selection(rt);
        if (err_out && err_len) snprintf(err_out, err_len, "OK");
        return true;
    }

    if (rt.has_live_capture && parsed.captured_at < rt.last_live_captured_at) {
        rt.last_http_error = true;
        if (err_out && err_len) {
            snprintf(err_out, err_len, "Regressing captured_at rejected");
        }
        return false;
    }

    bool same_capture = (rt.has_live_capture && parsed.captured_at == rt.last_live_captured_at);
    rt.snapshot = parsed;
    rt.snapshot.from_network = true;
    rt.summary = summarize_snapshot(rt.snapshot);
    rt.last_fetch_ok_ms = now_ms;
    rt.last_tls_error = false;
    rt.last_http_error = false;

    if (same_capture) {
        rt.duplicate_capture_seen = true;
        ++rt.duplicate_capture_count;
        // Preserve capture_first_seen_ms and capture_age_floor: repeating the same capture cannot relabel it fresh.
    } else {
        rt.has_live_capture = true;
        rt.last_live_captured_at = parsed.captured_at;
        rt.capture_first_seen_ms = now_ms;
        rt.has_capture_age_floor = false;
        rt.capture_age_floor_s = 0;
        rt.capture_age_floor_ms = now_ms;
        rt.duplicate_capture_seen = false;
        rt.duplicate_capture_count = 0;
    }

    NullableU64 wall = current_wall_epoch_s(rt, now_ms);
    if (wall.valid && parsed.captured_at <= wall.value) {
        uint64_t wall_diff = wall.value - parsed.captured_at;
        uint32_t hold_ms = (static_cast<int32_t>(now_ms - rt.capture_first_seen_ms) >= 0)
                               ? (now_ms - rt.capture_first_seen_ms) : 0;
        uint64_t hold_s = hold_ms / 1000UL;
        uint64_t cur_floor = 0;
        if (rt.has_capture_age_floor) {
            uint32_t f_el = (static_cast<int32_t>(now_ms - rt.capture_age_floor_ms) >= 0)
                                ? (now_ms - rt.capture_age_floor_ms) : 0;
            cur_floor = static_cast<uint64_t>(rt.capture_age_floor_s) + static_cast<uint64_t>(f_el / 1000UL);
        }
        uint64_t best = wall_diff;
        if (hold_s > best) best = hold_s;
        if (cur_floor > best) best = cur_floor;
        rt.has_capture_age_floor = true;
        rt.capture_age_floor_s = best > 0xFFFFFFFFULL ? 0xFFFFFFFFUL : static_cast<uint32_t>(best);
        rt.capture_age_floor_ms = now_ms;
        rt.last_capture_future = false;
        rt.last_future_skew_s = 0;
    } else if (wall.valid && parsed.captured_at > wall.value) {
        if (rt.has_capture_age_floor) {
            rt.last_capture_future = false;
            rt.last_future_skew_s = 0;
        } else {
            rt.last_capture_future = true;
            rt.last_future_skew_s = parsed.captured_at - wall.value;
        }
    } else {
        rt.last_capture_future = false;
        rt.last_future_skew_s = 0;
    }

    if (!same_capture) history_record(rt.history, rt.snapshot);
    if (rt.gpu_view >= gpu_view_count(rt.snapshot)) rt.gpu_view = 0;
    clamp_team_selection(rt);
    clamp_unit_selection(rt);
    if (err_out && err_len) snprintf(err_out, err_len, "OK");
    return true;
}

MonitorState evaluate_monitor_state(
    const MonitorRuntime& rt,
    uint32_t now_ms,
    bool wifi_connected,
    bool sync_in_flight,
    bool has_valid_snapshot,
    uint16_t stale_warn_s) {
    if (rt.sim_until_ms > now_ms) {
        return rt.sim_kind;
    }
    if (rt.active_profile < 0) {
        return STATE_OFFLINE_DEMO;
    }
    if (sync_in_flight) {
        return STATE_SYNCING;
    }
    if (!wifi_connected) {
        return rt.last_wifi_error ? STATE_WIFI_FAILED : STATE_WIFI_CONNECTING;
    }
    if (rt.last_tls_error) {
        return STATE_TLS_ERROR;
    }
    if (rt.last_http_error) {
        return STATE_HTTP_ERROR;
    }
    if (!has_valid_snapshot || rt.last_fetch_ok_ms == 0) {
        return STATE_SYNCING;
    }
    // PROTOCOL.md rule: synthetic data is labeled as demo and excluded from live status & freshness decisions.
    if (rt.snapshot.profile == PROFILE_SYNTHETIC) {
        return STATE_SYNTHETIC_SAMPLE;
    }

    CaptureAgeInfo age = compute_capture_age(rt, now_ms);
    if (rt.has_live_capture && age.observed_hold_s > stale_warn_s) {
        return STATE_STALE_DATA;
    }
    if (age.is_future) {
        if (age.future_skew_s > 5ULL) {
            return STATE_STALE_DATA;
        }
        return (rt.summary.derived_status == OVERALL_CRITICAL)
                   ? STATE_ONLINE_CRITICAL
                   : STATE_ONLINE_DEGRADED;
    }
    if (age.valid) {
        if (age.age_s > stale_warn_s) {
            return STATE_STALE_DATA;
        }
    }

    switch (rt.summary.derived_status) {
        case OVERALL_CRITICAL: return STATE_ONLINE_CRITICAL;
        case OVERALL_DEGRADED: return STATE_ONLINE_DEGRADED;
        case OVERALL_NOMINAL:
        default: return STATE_ONLINE_NOMINAL;
    }
}

FactionTheme effective_faction(const MonitorRuntime& rt) {
    if (rt.theme != THEME_AUTO) {
        return rt.theme;
    }
    switch (rt.state) {
        case STATE_ONLINE_CRITICAL:
        case STATE_ONLINE_DEGRADED:
        case STATE_TLS_ERROR:
        case STATE_HTTP_ERROR:
        case STATE_WIFI_FAILED:
        case STATE_STALE_DATA:
        case STATE_SIM_REBOOT:
            return THEME_IMPERIAL;
        default:
            return THEME_REBEL;
    }
}

void step_animated_gauges(MonitorRuntime& rt, float dt_s) {
    float alpha = dt_s * 5.0f;
    rt.disp_cpu = rt.snapshot.cpu.busy_pct.valid
                      ? lerp_clamp(rt.disp_cpu, rt.snapshot.cpu.busy_pct.value, alpha)
                      : 0.0f;
    rt.disp_ram = rt.summary.ram_used_pct.valid
                      ? lerp_clamp(rt.disp_ram, rt.summary.ram_used_pct.value, alpha)
                      : 0.0f;
    rt.disp_disk = rt.summary.disk_used_pct.valid
                       ? lerp_clamp(rt.disp_disk, rt.summary.disk_used_pct.value, alpha)
                       : 0.0f;
    rt.disp_health = rt.summary.active_units_pct.valid
                         ? lerp_clamp(rt.disp_health, rt.summary.active_units_pct.value, alpha)
                         : 0.0f;
}

}  // namespace llm
