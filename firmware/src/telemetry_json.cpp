#include "telemetry_json.h"

#include <ArduinoJson.h>
#include <math.h>
#include <new>
#include <stdio.h>
#include <string.h>

namespace llm {

namespace {

constexpr uint64_t MAX_JSON_EXACT_INT = 9007199254740991ULL;

void copy_s(char* dst, size_t sz, const char* src) {
    if (!dst || sz == 0) return;
    snprintf(dst, sz, "%s", src ? src : "");
}

bool is_ascii_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool has_single_ascii_json_object(const char* buf, size_t len) {
    if (!buf || len == 0) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(buf[i]);
        if (c == 0 || c > 0x7F) return false;
    }

    size_t i = 0;
    while (i < len && is_ascii_ws(buf[i])) ++i;
    if (i >= len || buf[i] != '{') return false;

    int depth = 0;
    bool in_str = false;
    bool esc = false;
    for (; i < len; ++i) {
        char c = buf[i];
        if (in_str) {
            if (esc) {
                esc = false;
            } else if (c == '\\') {
                esc = true;
            } else if (c == '"') {
                in_str = false;
            }
            continue;
        }
        if (c == '"') {
            in_str = true;
        } else if (c == '{') {
            ++depth;
        } else if (c == '}') {
            --depth;
            if (depth == 0) {
                ++i;
                break;
            }
            if (depth < 0) return false;
        }
    }
    if (depth != 0 || in_str) return false;
    while (i < len) {
        if (!is_ascii_ws(buf[i])) return false;
        ++i;
    }
    return true;
}

bool read_required_u64(JsonVariantConst v, uint64_t& out) {
    if (v.isUnbound() || v.isNull() || v.is<bool>() || v.is<const char*>()) {
        return false;
    }
    if (v.is<uint64_t>()) {
        uint64_t val = v.as<uint64_t>();
        if (val > MAX_JSON_EXACT_INT) return false;
        out = val;
        return true;
    }
    if (v.is<int64_t>()) {
        int64_t sv = v.as<int64_t>();
        if (sv < 0) return false;
        uint64_t val = static_cast<uint64_t>(sv);
        if (val > MAX_JSON_EXACT_INT) return false;
        out = val;
        return true;
    }
    return false;
}

bool read_nullable_u64(JsonVariantConst v, NullableU64& out) {
    if (v.isUnbound()) return false;
    if (v.isNull()) {
        out = {false, 0};
        return true;
    }
    uint64_t val = 0;
    if (!read_required_u64(v, val)) return false;
    out = {true, val};
    return true;
}

bool read_nullable_float(JsonVariantConst v, NullableFloat& out) {
    if (v.isUnbound()) return false;
    if (v.isNull()) {
        out = {false, 0.0f};
        return true;
    }
    if (v.is<bool>() || v.is<const char*>()) return false;
    if (!(v.is<double>() || v.is<float>() || v.is<int64_t>() || v.is<uint64_t>())) {
        return false;
    }
    double d = v.as<double>();
    if (!isfinite(d)) return false;
    out = {true, static_cast<float>(d)};
    return true;
}

bool read_nullable_nonneg_float(JsonVariantConst v, NullableFloat& out, float max_val = -1.0f) {
    if (v.isUnbound()) return false;
    if (v.isNull()) {
        out = {false, 0.0f};
        return true;
    }
    if (v.is<bool>() || v.is<const char*>()) return false;
    if (!(v.is<double>() || v.is<float>() || v.is<int64_t>() || v.is<uint64_t>())) {
        return false;
    }
    double d = v.as<double>();
    if (!isfinite(d) || d < 0.0) return false;
    if (max_val >= 0.0f && d > static_cast<double>(max_val)) return false;
    out = {true, static_cast<float>(d)};
    return true;
}

bool read_required_string(JsonVariantConst v, char* dst, size_t dst_sz, size_t max_chars) {
    if (v.isUnbound() || !v.is<const char*>()) return false;
    const char* s = v.as<const char*>();
    if (!s) return false;
    size_t len = strlen(s);
    if (len > max_chars || len >= dst_sz) return false;
    copy_s(dst, dst_sz, s);
    return true;
}

bool printable_ascii(const char* s) {
    if (!s || !s[0]) return false;
    for (; *s; ++s) {
        if (*s < 0x20 || *s > 0x7E) return false;
    }
    return true;
}

bool valid_account_name(const char* s) {
    if (!s || !s[0]) return false;
    if (!((s[0] >= 'a' && s[0] <= 'z') || s[0] == '_')) return false;
    for (const char* p = s + 1; *p; ++p) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

bool read_nullable_u32_max(JsonVariantConst v, NullableU32& out, uint32_t max_val) {
    NullableU64 tmp;
    if (!read_nullable_u64(v, tmp) || (tmp.valid && tmp.value > max_val)) return false;
    out = {tmp.valid, static_cast<uint32_t>(tmp.value)};
    return true;
}

// Optional activity fields on one team (docs/GPU-TEAMS-CONTRACT.md).
bool parse_team_usage(JsonObjectConst t_obj, TeamEntry& td, char* err_out, size_t err_len) {
    JsonVariantConst total_v = t_obj["accounts_total"];
    if (total_v.isUnbound() || total_v.isNull()) {
        td.usage_present = false;
        return true;
    }
    uint64_t total = 0;
    if (!read_required_u64(total_v, total) || total > MAX_TEAM_ACCOUNTS) {
        copy_s(err_out, err_len, "Invalid team accounts_total");
        return false;
    }
    td.accounts_total = static_cast<uint8_t>(total);
    auto opt_u32 = [&](const char* key, NullableU32& dst, uint32_t max_val) {
        JsonVariantConst v = t_obj[key];
        if (v.isUnbound()) { dst = {false, 0}; return true; }
        return read_nullable_u32_max(v, dst, max_val);
    };
    if (!opt_u32("accounts_online", td.accounts_online, td.accounts_total) ||
        !opt_u32("sessions", td.sessions, 10000) ||
        !opt_u32("gpu_procs", td.gpu_procs, 10000)) {
        copy_s(err_out, err_len, "Invalid team accounts_online/sessions/gpu_procs");
        return false;
    }
    JsonVariantConst mem_v = t_obj["gpu_mem_bytes"];
    if (!mem_v.isUnbound() && !read_nullable_u64(mem_v, td.gpu_mem_bytes)) {
        copy_s(err_out, err_len, "Invalid team gpu_mem_bytes");
        return false;
    }
    td.online_count = 0;
    JsonVariantConst online_v = t_obj["online"];
    if (!online_v.isUnbound() && !online_v.isNull()) {
        if (!online_v.is<JsonArrayConst>() || online_v.as<JsonArrayConst>().size() > MAX_TEAM_ACCOUNTS) {
            copy_s(err_out, err_len, "team online must be an array of at most 4");
            return false;
        }
        for (JsonVariantConst n_v : online_v.as<JsonArrayConst>()) {
            char* dst = td.online[td.online_count];
            if (!read_required_string(n_v, dst, MAX_ACCOUNT_NAME_LEN + 1, MAX_ACCOUNT_NAME_LEN) ||
                !valid_account_name(dst)) {
                copy_s(err_out, err_len, "Invalid online account name");
                return false;
            }
            ++td.online_count;
        }
    }
    if (td.accounts_online.valid && td.online_count > td.accounts_online.value) {
        copy_s(err_out, err_len, "online list longer than accounts_online");
        return false;
    }
    td.usage_present = true;
    return true;
}

bool parse_active_state(JsonVariantConst v, SystemdActiveState& out) {
    if (v.isUnbound()) return false;
    if (v.isNull()) { out = UNIT_NULL; return true; }
    if (!v.is<const char*>()) return false;
    const char* s = v.as<const char*>();
    if (strcmp(s, "active") == 0) { out = UNIT_ACTIVE; return true; }
    if (strcmp(s, "reloading") == 0) { out = UNIT_RELOADING; return true; }
    if (strcmp(s, "inactive") == 0) { out = UNIT_INACTIVE; return true; }
    if (strcmp(s, "failed") == 0) { out = UNIT_FAILED; return true; }
    if (strcmp(s, "activating") == 0) { out = UNIT_ACTIVATING; return true; }
    if (strcmp(s, "deactivating") == 0) { out = UNIT_DEACTIVATING; return true; }
    if (strcmp(s, "maintenance") == 0) { out = UNIT_MAINTENANCE; return true; }
    if (strcmp(s, "refreshing") == 0) { out = UNIT_REFRESHING; return true; }
    return false;
}

bool parse_listen(JsonVariantConst v, TcpListenState& out) {
    if (v.isUnbound() || !v.is<const char*>()) return false;
    const char* s = v.as<const char*>();
    if (!s) return false;
    if (strcmp(s, "listening") == 0) { out = LISTEN_LISTENING; return true; }
    if (strcmp(s, "not_listening") == 0) { out = LISTEN_NOT_LISTENING; return true; }
    if (strcmp(s, "unknown") == 0) { out = LISTEN_UNKNOWN; return true; }
    return false;
}

bool parse_attribution(JsonVariantConst v, TcpAttribution& out) {
    if (v.isUnbound() || !v.is<const char*>()) return false;
    const char* s = v.as<const char*>();
    if (!s) return false;
    if (strcmp(s, "unit_main_pid") == 0) { out = ATTR_UNIT_MAIN_PID; return true; }
    if (strcmp(s, "unknown") == 0) { out = ATTR_UNKNOWN; return true; }
    return false;
}

bool parse_tcp_visibility(JsonVariantConst v, TcpVisibility& out) {
    if (v.isUnbound() || !v.is<const char*>()) return false;
    const char* s = v.as<const char*>();
    if (!s) return false;
    if (strcmp(s, "complete") == 0) { out = TCP_VIS_COMPLETE; return true; }
    if (strcmp(s, "partial") == 0) { out = TCP_VIS_PARTIAL; return true; }
    if (strcmp(s, "unknown") == 0) { out = TCP_VIS_UNKNOWN; return true; }
    return false;
}

}  // namespace

bool parse_telemetry_json(
    const char* json_buf,
    size_t json_len,
    uint32_t now_ms,
    TelemetrySnapshot& out,
    char* err_out,
    size_t err_len) {
    if (!json_buf || json_len == 0 || json_len > MAX_PAYLOAD_BYTES) {
        copy_s(err_out, err_len, "Payload empty or exceeds 8192B cap");
        return false;
    }
    if (!has_single_ascii_json_object(json_buf, json_len)) {
        copy_s(err_out, err_len, "Payload must be a single ASCII JSON object");
        return false;
    }

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, json_buf, json_len);
    if (err) {
        snprintf(err_out, err_len, "JSON parse error: %s", err.c_str());
        return false;
    }

    if (!doc.is<JsonObjectConst>()) {
        copy_s(err_out, err_len, "Root JSON must be an object");
        return false;
    }

    JsonObjectConst root = doc.as<JsonObjectConst>();
    JsonVariantConst ver_v = root["schema_version"];
    if (ver_v.isUnbound() || ver_v.is<bool>() || ver_v.is<const char*>() ||
        !(ver_v.is<int64_t>() || ver_v.is<uint64_t>()) ||
        !validate_schema_version_int(ver_v.as<int>())) {
        copy_s(err_out, err_len, "Unsupported or non-integer schema_version");
        return false;
    }

    JsonVariantConst prof_v = root["profile"];
    if (prof_v.isUnbound() || !prof_v.is<const char*>()) {
        copy_s(err_out, err_len, "Missing or non-string profile");
        return false;
    }
    const char* profile_s = prof_v.as<const char*>();
    SnapshotProfile prof = PROFILE_SYNTHETIC;
    if (strcmp(profile_s, "local") == 0) prof = PROFILE_LOCAL;
    else if (strcmp(profile_s, "synthetic") == 0) prof = PROFILE_SYNTHETIC;
    else {
        copy_s(err_out, err_len, "Invalid profile (expected local|synthetic)");
        return false;
    }

    uint64_t captured_at = 0;
    if (!read_required_u64(root["captured_at"], captured_at)) {
        copy_s(err_out, err_len, "Missing or invalid integer captured_at");
        return false;
    }

    TelemetrySnapshot* tmp_ptr = new (std::nothrow) TelemetrySnapshot();
    if (!tmp_ptr) {
        copy_s(err_out, err_len, "Out of memory allocating telemetry snapshot");
        return false;
    }
    struct SnapshotGuard {
        TelemetrySnapshot* ptr;
        ~SnapshotGuard() { delete ptr; }
    } tmp_guard{tmp_ptr};
    TelemetrySnapshot& tmp = *tmp_ptr;
    tmp.schema_version = ver_v.as<int>();
    tmp.profile = prof;
    tmp.captured_at = captured_at;
    tmp.from_network = true;
    tmp.received_uptime_ms = now_ms;

    if (!read_required_string(root["host"], tmp.host, sizeof(tmp.host), 32)) {
        copy_s(err_out, err_len, "Missing or invalid host string (max 32)");
        return false;
    }

    if (!read_nullable_u64(root["uptime_s"], tmp.uptime_s) ||
        !read_nullable_u64(root["boot_at"], tmp.boot_at)) {
        copy_s(err_out, err_len, "Missing or invalid uptime_s / boot_at");
        return false;
    }

    if (!root["cpu"].is<JsonObjectConst>() ||
        !root["ram"].is<JsonObjectConst>() ||
        !root["root_disk"].is<JsonObjectConst>() ||
        !root["units"].is<JsonArrayConst>()) {
        copy_s(err_out, err_len, "Missing or invalid cpu, ram, root_disk, or units");
        return false;
    }

    JsonObjectConst cpu_obj = root["cpu"].as<JsonObjectConst>();
    JsonObjectConst ram_obj = root["ram"].as<JsonObjectConst>();
    JsonObjectConst disk_obj = root["root_disk"].as<JsonObjectConst>();
    JsonArrayConst units_arr = root["units"].as<JsonArrayConst>();

    if (!read_nullable_nonneg_float(cpu_obj["load_1m"], tmp.cpu.load_1m) ||
        !read_nullable_nonneg_float(cpu_obj["load_5m"], tmp.cpu.load_5m) ||
        !read_nullable_nonneg_float(cpu_obj["load_15m"], tmp.cpu.load_15m) ||
        !read_nullable_nonneg_float(cpu_obj["busy_pct"], tmp.cpu.busy_pct, 100.0f)) {
        copy_s(err_out, err_len, "Missing or invalid cpu metrics");
        return false;
    }

    if (!read_nullable_u64(ram_obj["total_bytes"], tmp.ram.total_bytes) ||
        !read_nullable_u64(ram_obj["available_bytes"], tmp.ram.available_bytes)) {
        copy_s(err_out, err_len, "Missing or invalid ram metrics");
        return false;
    }

    if (!read_nullable_u64(disk_obj["total_bytes"], tmp.root_disk.total_bytes) ||
        !read_nullable_u64(disk_obj["used_bytes"], tmp.root_disk.used_bytes) ||
        !read_nullable_u64(disk_obj["available_bytes"], tmp.root_disk.available_bytes)) {
        copy_s(err_out, err_len, "Missing or invalid root_disk metrics");
        return false;
    }

    if (units_arr.size() > MAX_UNITS) {
        copy_s(err_out, err_len, "units array exceeds max 8");
        return false;
    }

    uint8_t ucount = 0;
    for (JsonVariantConst u_v : units_arr) {
        if (!u_v.is<JsonObjectConst>()) {
            copy_s(err_out, err_len, "Unit entry must be an object");
            return false;
        }
        JsonObjectConst u = u_v.as<JsonObjectConst>();
        UnitEntry& dst = tmp.units[ucount];
        if (!read_required_string(u["id"], dst.id, sizeof(dst.id), 24) ||
            !read_required_string(u["team"], dst.team, sizeof(dst.team), 32) ||
            !read_required_string(u["unit"], dst.unit, sizeof(dst.unit), 64)) {
            copy_s(err_out, err_len, "Invalid or oversized unit id/team/unit");
            return false;
        }
        if (!parse_active_state(u["systemd_active_state"], dst.active_state)) {
            copy_s(err_out, err_len, "Missing or invalid systemd_active_state");
            return false;
        }
        if (!read_nullable_u64(u["latest_activation_at"], dst.latest_activation_at)) {
            copy_s(err_out, err_len, "Missing or invalid latest_activation_at");
            return false;
        }
        JsonVariantConst obs_v = u["activations_observed"];
        if (obs_v.isUnbound()) {
            copy_s(err_out, err_len, "Missing activations_observed");
            return false;
        }
        if (obs_v.isNull()) {
            dst.activations_observed = {false, 0};
        } else if (!obs_v.is<bool>() && !obs_v.is<const char*>() &&
                   (obs_v.is<uint64_t>() || obs_v.is<int64_t>()) &&
                   obs_v.as<int64_t>() == 1) {
            dst.activations_observed = {true, 1};
        } else {
            copy_s(err_out, err_len, "Invalid activations_observed (must be 1 or null)");
            return false;
        }

        JsonVariantConst tcp_v = u["tcp"];
        if (tcp_v.isUnbound() || !tcp_v.is<JsonArrayConst>()) {
            copy_s(err_out, err_len, "Missing or non-array tcp field");
            return false;
        }
        JsonArrayConst tcp_arr = tcp_v.as<JsonArrayConst>();
        if (tcp_arr.size() > MAX_TCP_PORTS) {
            copy_s(err_out, err_len, "tcp array exceeds max 4");
            return false;
        }
        uint8_t pcount = 0;
        for (JsonVariantConst p_v : tcp_arr) {
            if (!p_v.is<JsonObjectConst>()) {
                copy_s(err_out, err_len, "TCP entry must be an object");
                return false;
            }
            JsonObjectConst p = p_v.as<JsonObjectConst>();
            uint64_t port_num = 0;
            if (!read_required_u64(p["port"], port_num) || port_num < 1 || port_num > 65535) {
                copy_s(err_out, err_len, "TCP port missing or out of 1..65535 range");
                return false;
            }
            dst.tcp[pcount].port = static_cast<uint16_t>(port_num);
            if (!parse_listen(p["listen"], dst.tcp[pcount].listen) ||
                !parse_attribution(p["attribution"], dst.tcp[pcount].attribution)) {
                copy_s(err_out, err_len, "Missing or invalid tcp listen/attribution enum");
                return false;
            }
            ++pcount;
        }
        dst.tcp_count = pcount;
        ++ucount;
    }
    tmp.unit_count = ucount;

    // Optional v1 top-level field: temperatures:{cpu_c:number|null, gpu_c:number|null}
    JsonVariantConst temps_v = root["temperatures"];
    if (!temps_v.isUnbound()) {
        if (!temps_v.is<JsonObjectConst>()) {
            copy_s(err_out, err_len, "Invalid temperatures object");
            return false;
        }
        JsonObjectConst t_obj = temps_v.as<JsonObjectConst>();
        if (!read_nullable_float(t_obj["cpu_c"], tmp.temperatures.cpu_c) ||
            !read_nullable_float(t_obj["gpu_c"], tmp.temperatures.gpu_c)) {
            copy_s(err_out, err_len, "Missing or invalid temperatures cpu_c/gpu_c");
            return false;
        }
        tmp.temperatures.present = true;
    }

    // Optional v1 top-level field: teams:[{name, port_first, port_last, observed_tcp, tcp_visibility}]
    JsonVariantConst teams_v = root["teams"];
    if (!teams_v.isUnbound()) {
        if (!teams_v.is<JsonArrayConst>()) {
            copy_s(err_out, err_len, "teams must be an array");
            return false;
        }
        JsonArrayConst teams_arr = teams_v.as<JsonArrayConst>();
        if (teams_arr.size() > MAX_TEAMS) {
            copy_s(err_out, err_len, "teams array exceeds max 8");
            return false;
        }
        tmp.teams_present = true;
        uint8_t tcount = 0;
        for (JsonVariantConst t_v : teams_arr) {
            if (!t_v.is<JsonObjectConst>()) {
                copy_s(err_out, err_len, "Team entry must be an object");
                return false;
            }
            JsonObjectConst t_obj = t_v.as<JsonObjectConst>();
            TeamEntry& td = tmp.teams[tcount];
            if (!read_required_string(t_obj["name"], td.name, sizeof(td.name), MAX_TEAM_NAME_LEN) || td.name[0] == '\0') {
                copy_s(err_out, err_len, "Invalid or empty team name");
                return false;
            }
            uint64_t p_first = 0;
            uint64_t p_last = 0;
            if (!read_required_u64(t_obj["port_first"], p_first) ||
                !read_required_u64(t_obj["port_last"], p_last) ||
                p_first < 1 || p_last > 65535 || p_first > p_last ||
                (p_last - p_first + 1) > MAX_TEAM_BLOCK_PORTS) {
                copy_s(err_out, err_len, "Invalid team port block (1..65535, <=100 ports)");
                return false;
            }
            td.port_first = static_cast<uint16_t>(p_first);
            td.port_last = static_cast<uint16_t>(p_last);

            if (!parse_tcp_visibility(t_obj["tcp_visibility"], td.tcp_visibility)) {
                copy_s(err_out, err_len, "Missing or invalid tcp_visibility");
                return false;
            }

            JsonVariantConst obs_arr_v = t_obj["observed_tcp"];
            if (obs_arr_v.isUnbound() || !obs_arr_v.is<JsonArrayConst>()) {
                copy_s(err_out, err_len, "Missing or non-array observed_tcp");
                return false;
            }
            JsonArrayConst obs_arr = obs_arr_v.as<JsonArrayConst>();
            if (obs_arr.size() > MAX_TEAM_TCP_RANGES) {
                copy_s(err_out, err_len, "observed_tcp exceeds max 50 ranges");
                return false;
            }
            uint8_t rcount = 0;
            for (JsonVariantConst r_v : obs_arr) {
                if (!r_v.is<JsonArrayConst>()) {
                    copy_s(err_out, err_len, "observed_tcp item must be [first,last]");
                    return false;
                }
                JsonArrayConst r_pair = r_v.as<JsonArrayConst>();
                if (r_pair.size() != 2) {
                    copy_s(err_out, err_len, "observed_tcp range must have 2 elements");
                    return false;
                }
                uint64_t r_first = 0;
                uint64_t r_last = 0;
                if (!read_required_u64(r_pair[0], r_first) ||
                    !read_required_u64(r_pair[1], r_last) ||
                    r_first > r_last ||
                    r_first < td.port_first ||
                    r_last > td.port_last) {
                    copy_s(err_out, err_len, "observed_tcp range outside assigned block or invalid");
                    return false;
                }
                td.observed_tcp[rcount++] = {static_cast<uint16_t>(r_first), static_cast<uint16_t>(r_last)};
            }
            td.observed_tcp_count = rcount;
            if (!parse_team_usage(t_obj, td, err_out, err_len)) return false;
            ++tcount;
        }
        tmp.team_count = tcount;
    }

    // Optional additive fields: gpus[], gpu_procs_visible, gpu_other_mem_bytes
    JsonVariantConst gpus_v = root["gpus"];
    if (!gpus_v.isUnbound() && !gpus_v.isNull()) {
        if (!gpus_v.is<JsonArrayConst>() || gpus_v.as<JsonArrayConst>().size() > MAX_GPUS) {
            copy_s(err_out, err_len, "gpus must be an array of at most 4");
            return false;
        }
        uint8_t gcount = 0;
        for (JsonVariantConst g_v : gpus_v.as<JsonArrayConst>()) {
            if (!g_v.is<JsonObjectConst>()) {
                copy_s(err_out, err_len, "GPU entry must be an object");
                return false;
            }
            JsonObjectConst g = g_v.as<JsonObjectConst>();
            GpuEntry& gd = tmp.gpus[gcount];
            uint64_t index = 0;
            if (!read_required_u64(g["index"], index) || index > 15 ||
                !read_required_string(g["name"], gd.name, sizeof(gd.name), MAX_GPU_NAME_LEN) ||
                !printable_ascii(gd.name) ||
                !read_nullable_nonneg_float(g["util_pct"], gd.util_pct, 100.0f) ||
                !read_nullable_u64(g["mem_used_bytes"], gd.mem_used_bytes) ||
                !read_nullable_u64(g["mem_total_bytes"], gd.mem_total_bytes) ||
                !read_nullable_nonneg_float(g["power_w"], gd.power_w, 5000.0f) ||
                !read_nullable_nonneg_float(g["power_limit_w"], gd.power_limit_w, 5000.0f) ||
                !read_nullable_float(g["temp_c"], gd.temp_c) ||
                !read_nullable_nonneg_float(g["fan_pct"], gd.fan_pct, 100.0f)) {
                copy_s(err_out, err_len, "Invalid GPU entry fields");
                return false;
            }
            if (gd.temp_c.valid && (gd.temp_c.value < -40.0f || gd.temp_c.value > 150.0f)) {
                copy_s(err_out, err_len, "GPU temp_c out of range");
                return false;
            }
            if (gd.mem_used_bytes.valid && gd.mem_total_bytes.valid &&
                gd.mem_used_bytes.value > gd.mem_total_bytes.value) {
                copy_s(err_out, err_len, "GPU mem_used exceeds mem_total");
                return false;
            }
            gd.index = static_cast<uint8_t>(index);
            ++gcount;
        }
        tmp.gpu_count = gcount;
    }
    JsonVariantConst vis_v = root["gpu_procs_visible"];
    if (!vis_v.isUnbound() && !vis_v.isNull()) {
        if (!vis_v.is<bool>()) {
            copy_s(err_out, err_len, "gpu_procs_visible must be boolean");
            return false;
        }
        tmp.gpu_procs_visible = vis_v.as<bool>();
    }
    JsonVariantConst other_v = root["gpu_other_mem_bytes"];
    if (!other_v.isUnbound() && !read_nullable_u64(other_v, tmp.gpu_other_mem_bytes)) {
        copy_s(err_out, err_len, "Invalid gpu_other_mem_bytes");
        return false;
    }

    out = tmp;
    copy_s(err_out, err_len, "OK");
    return true;
}

}  // namespace llm
