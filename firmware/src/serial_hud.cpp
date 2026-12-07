#include "serial_hud.h"

#include <Arduino.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace llm {

namespace {

struct ScopedZero {
    void* ptr;
    size_t len;
    ~ScopedZero() { secure_zero(ptr, len); }
};

void format_bar(float pct, bool valid, int width, char* out, size_t out_sz) {
    if (!valid) {
        int i = 0;
        out[i++] = '[';
        for (int k = 0; k < width && i + 2 < static_cast<int>(out_sz); ++k) out[i++] = '?';
        out[i++] = ']';
        out[i] = '\0';
        return;
    }
    int filled = static_cast<int>((pct * width) / 100.0f + 0.5f);
    if (filled < 0) filled = 0;
    if (filled > width) filled = width;
    int idx = 0;
    out[idx++] = '[';
    for (int k = 0; k < width && idx + 2 < static_cast<int>(out_sz); ++k) {
        out[idx++] = (k < filled) ? '#' : '-';
    }
    out[idx++] = ']';
    out[idx] = '\0';
}

const char* ansi_state_color(MonitorState s) {
    switch (s) {
        case STATE_ONLINE_NOMINAL: return "\x1b[92m";
        case STATE_OFFLINE_DEMO:
        case STATE_SYNTHETIC_SAMPLE: return "\x1b[96m";
        case STATE_SYNCING:
        case STATE_WIFI_CONNECTING:
        case STATE_SIM_CONFIG: return "\x1b[93m";
        case STATE_ONLINE_DEGRADED:
        case STATE_STALE_DATA: return "\x1b[33m";
        default: return "\x1b[91m";
    }
}

const char* listen_short(TcpListenState l) {
    switch (l) {
        case LISTEN_LISTENING: return "LST";
        case LISTEN_NOT_LISTENING: return "OFF";
        case LISTEN_UNKNOWN:
        default: return "UNK";
    }
}

const char* attr_short(TcpAttribution a) {
    switch (a) {
        case ATTR_UNIT_MAIN_PID: return "PID";
        case ATTR_UNKNOWN:
        default: return "UNK";
    }
}

void format_source_age_str(const MonitorRuntime& rt, uint32_t now_ms, char* out, size_t out_sz) {
    if (rt.snapshot.profile == PROFILE_SYNTHETIC) {
        snprintf(out, out_sz, "DEMO");
        return;
    }
    CaptureAgeInfo age = compute_capture_age(rt, now_ms);
    if (age.is_future) {
        snprintf(out, out_sz, "FUT+%llus", static_cast<unsigned long long>(age.future_skew_s));
    } else if (age.valid) {
        snprintf(out, out_sz, "%lus%s", static_cast<unsigned long>(age.age_s),
                 age.repeated_capture ? "*" : "");
    } else {
        snprintf(out, out_sz, "UNK");
    }
}

void format_fetch_age_str(const MonitorRuntime& rt, uint32_t now_ms, char* out, size_t out_sz) {
    NullableU32 f = compute_fetch_age_s(rt, now_ms);
    if (f.valid) {
        snprintf(out, out_sz, "%lus", static_cast<unsigned long>(f.value));
    } else {
        snprintf(out, out_sz, "UNK");
    }
}

void build_radar_row(int row_idx, uint32_t tick, const MonitorRuntime& rt, char out[28]) {
    static const char* STARS[7] = {
        " .   *    .    +  ",
        "   +    .   *     ",
        " *   .     +   .  ",
        "   .   +     *    ",
        " +   *   .     .  ",
        "  .    +   *  .   ",
        " *   .    .   +   "
    };
    char buf[20];
    int shift = static_cast<int>(tick % 18);
    for (int c = 0; c < 18; ++c) {
        buf[c] = STARS[row_idx][(c + shift) % 18];
    }
    buf[18] = '\0';

    int dy = row_idx - 3;
    for (int dx = -4; dx <= 4; ++dx) {
        int col = 9 + dx;
        int d2 = dx * dx + dy * dy * 2;
        if (dx == 0 && dy == 0) {
            buf[col] = '+';
        } else if (d2 >= 14 && d2 <= 20) {
            buf[col] = 'o';
        } else if (d2 < 14) {
            uint32_t sector = tick % 8;
            bool on_beam = false;
            if (sector == 0 && dy == 0 && dx > 0) on_beam = true;
            else if (sector == 1 && dy > 0 && dx > 0) on_beam = true;
            else if (sector == 2 && dx == 0 && dy > 0) on_beam = true;
            else if (sector == 3 && dy > 0 && dx < 0) on_beam = true;
            else if (sector == 4 && dy == 0 && dx < 0) on_beam = true;
            else if (sector == 5 && dy < 0 && dx < 0) on_beam = true;
            else if (sector == 6 && dx == 0 && dy < 0) on_beam = true;
            else if (sector == 7 && dy < 0 && dx > 0) on_beam = true;
            if (on_beam) buf[col] = (sector % 4 == 0) ? '-' : ((sector % 4 == 2) ? '|' : (sector % 4 == 1 ? '\\' : '/'));
        }
    }

    static const int bx[4] = {12, 6, 11, 7};
    static const int by[4] = {2, 4, 5, 1};
    for (uint8_t i = 0; i < rt.snapshot.unit_count && i < 4; ++i) {
        if (by[i] == row_idx) {
            char mark = '*';
            if (rt.snapshot.units[i].active_state == UNIT_FAILED) mark = '!';
            else if (rt.snapshot.units[i].active_state == UNIT_ACTIVE) mark = '@';
            else mark = '.';
            buf[bx[i]] = mark;
        }
    }

    snprintf(out, 28, " %s ", buf);
}

void format_unit_ports_line(const UnitEntry& u, char* out, size_t out_sz) {
    out[0] = '\0';
    if (u.tcp_count == 0) {
        snprintf(out, out_sz, "(none)");
        return;
    }
    size_t pos = 0;
    for (uint8_t p = 0; p < u.tcp_count; ++p) {
        int n = snprintf(out + pos, out_sz - pos, "%s%u:%s/%s",
                         (p > 0 ? " " : ""),
                         u.tcp[p].port,
                         listen_short(u.tcp[p].listen),
                         attr_short(u.tcp[p].attribution));
        if (n < 0 || pos + static_cast<size_t>(n) >= out_sz) break;
        pos += static_cast<size_t>(n);
    }
}

const char* server_temp_source_name(const MonitorRuntime& rt) {
    if (!rt.snapshot.temperatures.present ||
        (!rt.snapshot.temperatures.cpu_c.valid && !rt.snapshot.temperatures.gpu_c.valid)) {
        return "unavailable";
    }
    return (rt.snapshot.profile == PROFILE_SYNTHETIC) ? "simulated" : "measured";
}

const char* mcu_die_source_name(const MonitorRuntime& rt) {
    return (rt.esp_die_temp_supported && rt.esp_die_temp_c.valid) ? "measured" : "unavailable";
}

void format_selected_team_details(
    const MonitorRuntime& rt,
    char* team_name_out,
    size_t team_name_sz,
    char* range_out,
    size_t range_sz,
    char* blk_out,
    size_t blk_sz,
    const char*& vis_out,
    uint8_t& tidx_out,
    uint8_t& step_out,
    uint8_t& total_steps_out) {
    tidx_out = 0;
    step_out = 0;
    total_steps_out = 0;
    vis_out = "unknown";
    if (rt.snapshot.team_count == 0) {
        snprintf(team_name_out, team_name_sz, "NONE");
        snprintf(range_out, range_sz, "NONE");
        snprintf(blk_out, blk_sz, "NONE");
        return;
    }
    tidx_out = (rt.selected_team_idx < rt.snapshot.team_count) ? rt.selected_team_idx : 0;
    const TeamEntry& t = rt.snapshot.teams[tidx_out];
    uint8_t r_steps = team_range_steps(t);
    total_steps_out = team_total_steps(t);
    step_out = (rt.selected_team_step < total_steps_out) ? rt.selected_team_step : 0;

    snprintf(team_name_out, team_name_sz, "%s", t.name);
    snprintf(blk_out, blk_sz, "%u-%u", static_cast<unsigned>(t.port_first), static_cast<unsigned>(t.port_last));
    vis_out = tcp_visibility_name(t.tcp_visibility);

    const uint8_t u_steps = team_usage_steps(t);
    if (step_out < u_steps) {
        snprintf(range_out, range_sz, "%s", step_out == 0 ? "USAGE" : "ONLINE");
    } else if (step_out - u_steps >= r_steps) {
        snprintf(range_out, range_sz, "DETAIL");
    } else if (t.observed_tcp_count > 0) {
        const TcpPortRange& r = t.observed_tcp[step_out - u_steps];
        if (r.first == r.last) {
            snprintf(range_out, range_sz, "%u", static_cast<unsigned>(r.first));
        } else {
            snprintf(range_out, range_sz, "%u-%u", static_cast<unsigned>(r.first), static_cast<unsigned>(r.last));
        }
    } else if (t.tcp_visibility != TCP_VIS_COMPLETE) {
        snprintf(range_out, range_sz, "UNKNOWN");
    } else {
        snprintf(range_out, range_sz, "NONE");
    }
}

void fmt_nullable_f(char* out, size_t sz, const NullableFloat& v) {
    if (v.valid) snprintf(out, sz, "%.1f", static_cast<double>(v.value));
    else snprintf(out, sz, "N/A");
}

void fmt_nullable_u32(char* out, size_t sz, const NullableU32& v) {
    if (v.valid) snprintf(out, sz, "%lu", static_cast<unsigned long>(v.value));
    else snprintf(out, sz, "N/A");
}

void fmt_nullable_mib(char* out, size_t sz, const NullableU64& v) {
    if (v.valid) snprintf(out, sz, "%lu", static_cast<unsigned long>(v.value / 1048576ULL));
    else snprintf(out, sz, "N/A");
}

}  // namespace

// One [GPU] line per GPU plus one [TEAMUSE] line per team that reports activity.
void print_gpu_status(const MonitorRuntime& rt) {
    const TelemetrySnapshot& s = rt.snapshot;
    Serial.printf("[GPU] count=%u view=%u/%u procs_visible=%u history=%u\n",
                  static_cast<unsigned>(s.gpu_count), static_cast<unsigned>(rt.gpu_view),
                  static_cast<unsigned>(gpu_view_count(s)), s.gpu_procs_visible ? 1U : 0U,
                  static_cast<unsigned>(rt.history.count));
    for (uint8_t i = 0; i < s.gpu_count; ++i) {
        const GpuEntry& g = s.gpus[i];
        char util[16], temp[16], pw[16], used[24], total[24];
        fmt_nullable_f(util, sizeof(util), g.util_pct);
        fmt_nullable_f(temp, sizeof(temp), g.temp_c);
        fmt_nullable_f(pw, sizeof(pw), g.power_w);
        fmt_nullable_mib(used, sizeof(used), g.mem_used_bytes);
        fmt_nullable_mib(total, sizeof(total), g.mem_total_bytes);
        Serial.printf("[GPU] idx=%u name=%s util=%s%% temp=%sC power=%sW mem=%s/%sMiB\n",
                      static_cast<unsigned>(g.index), g.name, util, temp, pw, used, total);
    }
    for (uint8_t i = 0; i < s.team_count; ++i) {
        const TeamEntry& t = s.teams[i];
        if (!t.usage_present) continue;
        char mem[24], on[12], ses[12], procs[12];
        fmt_nullable_mib(mem, sizeof(mem), t.gpu_mem_bytes);
        fmt_nullable_u32(on, sizeof(on), t.accounts_online);
        fmt_nullable_u32(ses, sizeof(ses), t.sessions);
        fmt_nullable_u32(procs, sizeof(procs), t.gpu_procs);
        Serial.printf("[TEAMUSE] team=%u(%s) online=%s/%u sessions=%s gpu_procs=%s gpu_mem=%sMiB names=",
                      static_cast<unsigned>(i), t.name, on, static_cast<unsigned>(t.accounts_total),
                      ses, procs, mem);
        for (uint8_t n = 0; n < t.online_count; ++n) {
            Serial.printf("%s%s", n ? "," : "", t.online[n]);
        }
        Serial.printf("\n");
    }
}

namespace {

void print_nav_status(const MonitorRuntime& rt) {
    char tname[MAX_TEAM_NAME_LEN + 1];
    char rstr[20];
    char bstr[20];
    const char* vis = "unknown";
    uint8_t tidx = 0, step = 0, total_steps = 0;
    format_selected_team_details(rt, tname, sizeof(tname), rstr, sizeof(rstr), bstr, sizeof(bstr), vis, tidx, step, total_steps);

    char cpu_s[16], gpu_s[16], die_s[16];
    if (rt.snapshot.temperatures.present && rt.snapshot.temperatures.cpu_c.valid) {
        snprintf(cpu_s, sizeof(cpu_s), "%.1fC", static_cast<double>(rt.snapshot.temperatures.cpu_c.value));
    } else {
        snprintf(cpu_s, sizeof(cpu_s), "N/A");
    }
    if (rt.snapshot.temperatures.present && rt.snapshot.temperatures.gpu_c.valid) {
        snprintf(gpu_s, sizeof(gpu_s), "%.1fC", static_cast<double>(rt.snapshot.temperatures.gpu_c.value));
    } else {
        snprintf(gpu_s, sizeof(gpu_s), "N/A");
    }
    if (rt.esp_die_temp_supported && rt.esp_die_temp_c.valid) {
        snprintf(die_s, sizeof(die_s), "%.1fC", static_cast<double>(rt.esp_die_temp_c.value));
    } else {
        snprintf(die_s, sizeof(die_s), "N/A");
    }

    Serial.printf(
        "[NAV] page=%u/%u(%s) team=%u/%u(%s) step=%u/%u range=%s blk=%s vis=%s "
        "srv_cpu=%s(%s) srv_gpu=%s(%s) mcu_die=%s(%s)\n",
        static_cast<unsigned>(rt.ui_page + 1),
        static_cast<unsigned>(NUM_UI_PAGES),
        ui_page_name(rt.ui_page),
        rt.snapshot.team_count > 0 ? static_cast<unsigned>(tidx + 1) : 0U,
        static_cast<unsigned>(rt.snapshot.team_count),
        tname,
        total_steps > 0 ? static_cast<unsigned>(step + 1) : 0U,
        static_cast<unsigned>(total_steps),
        rstr,
        bstr,
        vis,
        cpu_s, server_temp_source_name(rt),
        gpu_s, server_temp_source_name(rt),
        die_s, mcu_die_source_name(rt));
}

}  // namespace

void SerialHUD::redact_command_preview(const char* raw_cmd, char* out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!raw_cmd) return;

    // Parse token boundaries without modifying raw_cmd
    const char* p = raw_cmd;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p == '\0') return;

    const char* t0_s = p;
    while (*p && *p != ' ' && *p != '\t') ++p;
    size_t t0_l = static_cast<size_t>(p - t0_s);

    while (*p == ' ' || *p == '\t') ++p;
    const char* t1_s = p;
    while (*p && *p != ' ' && *p != '\t') ++p;
    size_t t1_l = static_cast<size_t>(p - t1_s);

    bool redact_after_t1 = false;
    bool redact_after_t2 = false;
    if (t0_l == 5 && strncmp(t0_s, "vault", 5) == 0) {
        if ((t1_l == 7 && strncmp(t1_s, "set-pin", 7) == 0) ||
            (t1_l == 6 && strncmp(t1_s, "unlock", 6) == 0) ||
            (t1_l == 10 && strncmp(t1_s, "change-pin", 10) == 0) ||
            (t1_l == 12 && strncmp(t1_s, "trust-device", 12) == 0)) {
            redact_after_t1 = true;
        }
    } else if (t0_l == 7 && strncmp(t0_s, "profile", 7) == 0) {
        if ((t1_l == 7 && strncmp(t1_s, "set-psk", 7) == 0) ||
            (t1_l == 9 && strncmp(t1_s, "set-token", 9) == 0)) {
            redact_after_t2 = true;
        }
    }

    if (redact_after_t1) {
        const char* after_t1 = t1_s + t1_l;
        const char* rest = after_t1;
        while (*rest == ' ' || *rest == '\t') ++rest;
        if (*rest != '\0') {
            size_t prefix_len = static_cast<size_t>(rest - raw_cmd);
            if (prefix_len >= out_sz) prefix_len = out_sz - 1;
            memcpy(out, raw_cmd, prefix_len);
            out[prefix_len] = '\0';
            snprintf(out + prefix_len, out_sz - prefix_len, "[REDACTED]");
            return;
        }
    } else if (redact_after_t2) {
        while (*p == ' ' || *p == '\t') ++p;
        const char* t2_s = p;
        while (*p && *p != ' ' && *p != '\t') ++p;
        if (p > t2_s) {
            const char* rest = p;
            while (*rest == ' ' || *rest == '\t') ++rest;
            if (*rest != '\0') {
                size_t prefix_len = static_cast<size_t>(rest - raw_cmd);
                if (prefix_len >= out_sz) prefix_len = out_sz - 1;
                memcpy(out, raw_cmd, prefix_len);
                out[prefix_len] = '\0';
                snprintf(out + prefix_len, out_sz - prefix_len, "[REDACTED]");
                return;
            }
        }
    }

    snprintf(out, out_sz, "%s", raw_cmd);
}

void SerialHUD::begin() {
    Serial.println();
    Serial.println(F("=== LOUGH LAB MONITOR v1.0 (ESP32-S3) ==="));
    Serial.println(F("Offline Star Wars Demo active. Type 'help' + Enter for provisioning/display commands."));
    first_ansi_ = true;
}

void SerialHUD::print_help() {
    Serial.println(F("\n--- Lough Lab Monitor Commands ---"));
    Serial.println(F("  help                                 Show this command list"));
    Serial.println(F("  status                               Print immediate status snapshot"));
    Serial.println(F("  mode ansi|plain|json                 Switch USB Serial output mode"));
    Serial.println(F("  theme auto|rebel|imperial            Select Star Wars faction palette"));
    Serial.println(F("  page <0..6|radar|units|teams|cpu|gpu|die|host>  Switch LCD page"));
    Serial.println(F("  team status | team next | team select <i> [s]  Inspect/step teams & ranges"));
    Serial.println(F("  gpu status                           GPU metrics, chart history and team activity"));
    Serial.println(F("  btn a | btn b                        Trigger short BtnA/BtnB action"));
    Serial.println(F("  demo                                 Switch to Offline Demo (disconnects Wi-Fi)"));
    Serial.println(F("  profile list                         Show Lab A (0) & Lab B (1) profiles"));
    Serial.println(F("  profile use <0|1>                    Activate Lab profile (0 or 1)"));
    Serial.println(F("  profile set-ssid <0|1> <ssid>        Set private Wi-Fi SSID (stored in NVS)"));
    Serial.println(F("  profile set-psk <0|1> <pass>         Set Wi-Fi PSK (NVS if passphrase set, else RAM-only)"));
    Serial.println(F("  profile set-url <0|1> <https://...>  Set validated single HTTPS GET endpoint"));
    Serial.println(F("  profile set-sha256 <0|1> <64hex>     Pin server cert SHA-256 fingerprint"));
    Serial.println(F("  profile set-ca <0|1>                 Paste Root CA PEM (end with END_PEM)"));
    Serial.println(F("  profile set-token <0|1> <token>      Set optional Bearer token (NVS or RAM-only)"));
    Serial.println(F("  profile enterprise-info              Explain 802.1X enterprise Wi-Fi limits"));
    Serial.println(F("  vault status                         Show passphrase/lock/RAM-secret state"));
    Serial.println(F("  vault set-pin <passphrase>           Establish passphrase (>=12 chars, >=4 distinct) before NVS sealing"));
    Serial.println(F("  vault change-pin <old> <new>         Rotate passphrase without erasing profiles or secrets"));
    Serial.println(F("  vault unlock <passphrase>            Unlock NVS vault on boot"));
    Serial.println(F("  vault lock                           Lock vault, clear RAM secrets, switch to Demo"));
    Serial.println(F("  vault trust-device CONFIRM [pass]    Random passphrase kept on-stick; auto-unlock + reconnect at boot"));
    Serial.println(F("  vault untrust-device                 Remove auto-unlock (vault then boots LOCKED)"));
    Serial.println(F("  vault wipe CONFIRM                   Clear PIN/secrets only (keeps profile URLs/SSIDs/CA)"));
    Serial.println(F("  vault factory-reset CONFIRM          Erase all vault secrets AND profile settings"));
    Serial.println(F("  display status                       Show hardware display verification & active state"));
    Serial.println(F("  display off                          Disable display (safe USB Serial HUD only)"));
#if !defined(HW_PROFILE_STICKS3) || (HW_PROFILE_STICKS3 == 0)
    Serial.println(F("  display preset <name>                Stage generic board preset"));
    Serial.println(F("  display verify CONFIRM               Confirm generic board wiring before driving pins"));
#endif
    Serial.println(F("  sync                                 Trigger immediate HTTPS GET poll"));
    Serial.println(F("  diag stack                           Offline worker max-snapshot parse & stack HWM check"));
    Serial.println(F("  sim reboot | sim config              Locally simulated animation only"));
    Serial.println(F("----------------------------------\n"));
}

void SerialHUD::print_profiles(const RoomProfileMeta profiles[NUM_ROOM_PROFILES], int8_t active, const CredVault& vault) {
    Serial.printf("\nVault: %s (Passphrase: %s)\n",
                  vault.has_pin() ? (vault.is_unlocked() ? "UNLOCKED" : "LOCKED") : "RAM-ONLY (NO PASSPHRASE)",
                  vault.has_pin() ? "SET" : "UNSET");
    for (int i = 0; i < NUM_ROOM_PROFILES; ++i) {
        const RoomProfileMeta& p = profiles[i];
        const char* psk_st = p.has_psk ? "SEALED(NVS)" : (p.ram_psk ? "RAM-ONLY" : "UNSET");
        const char* tok_st = p.has_token ? "SEALED(NVS)" : (p.ram_token ? "RAM-ONLY" : "NONE");
        Serial.printf("  [%d]%s %s | SSID=%s | Auth=WPA2-PSK | PSK=%s | TOK=%s | TLS=%s | URL=%s\n",
                      i, (active == i ? "*" : " "), p.label,
                      p.ssid[0] ? p.ssid : "(unset)",
                      psk_st,
                      tok_st,
                      p.has_ca_pem ? "CA_PEM" : (validate_sha256_hex(p.cert_sha256) ? "SHA256" : "NONE"),
                      p.endpoint_url[0] ? p.endpoint_url : "(unset)");
    }
    Serial.println();
}

void SerialHUD::handle_command(
    const char* raw_line,
    MonitorRuntime& rt,
    RoomProfileMeta profiles[NUM_ROOM_PROFILES],
    DisplayConfig& disp_cfg,
    DisplayHAL& disp_hal,
    CredVault& vault,
    NetSync& net,
    uint32_t& active_gen,
    bool& sync_requested,
    uint32_t now_ms) {
    char line[320];
    ScopedZero zero_line{line, sizeof(line)};
    snprintf(line, sizeof(line), "%s", raw_line ? raw_line : "");

    char* tok[8] = {nullptr};
    int argc = 0;
    char* p = line;
    while (*p && argc < 8) {
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '\0') break;
        tok[argc++] = p;
        while (*p && *p != ' ' && *p != '\t') ++p;
        if (*p) { *p = '\0'; ++p; }
    }
    if (argc == 0) return;

    if (strcmp(tok[0], "help") == 0) {
        print_help();
    } else if (strcmp(tok[0], "status") == 0) {
        render_plain(rt, disp_hal, now_ms);
    } else if (strcmp(tok[0], "mode") == 0 && argc >= 2) {
        if (strcmp(tok[1], "ansi") == 0) { mode_ = SERIAL_MODE_ANSI; first_ansi_ = true; }
        else if (strcmp(tok[1], "plain") == 0) { mode_ = SERIAL_MODE_PLAIN; }
        else if (strcmp(tok[1], "json") == 0) { mode_ = SERIAL_MODE_JSON; }
        Serial.printf("Serial mode -> %s\n", tok[1]);
    } else if (strcmp(tok[0], "theme") == 0 && argc >= 2) {
        FactionTheme prev_theme = rt.theme;
        if (strcmp(tok[1], "auto") == 0) rt.theme = THEME_AUTO;
        else if (strcmp(tok[1], "rebel") == 0) rt.theme = THEME_REBEL;
        else if (strcmp(tok[1], "imperial") == 0) rt.theme = THEME_IMPERIAL;
        else {
            Serial.println(F("Unknown theme (use auto|rebel|imperial)."));
            return;
        }
        if (vault.save_theme(rt.theme)) {
            Serial.printf("Theme -> %s\n", faction_name(rt.theme));
        } else {
            rt.theme = prev_theme;
            Serial.println(F("Failed to persist theme to NVS; previous theme preserved."));
        }
    } else if (strcmp(tok[0], "page") == 0 && argc >= 2) {
        int pg = -1;
        if (strcmp(tok[1], "radar") == 0) pg = UI_PAGE_RADAR;
        else if (strcmp(tok[1], "units") == 0) pg = UI_PAGE_UNITS;
        else if (strcmp(tok[1], "teams") == 0) pg = UI_PAGE_TEAMS;
        else if (strcmp(tok[1], "cpu") == 0) pg = UI_PAGE_TEMP_CPU;
        else if (strcmp(tok[1], "gpu") == 0) pg = UI_PAGE_TEMP_GPU;
        else if (strcmp(tok[1], "die") == 0) pg = UI_PAGE_TEMP_DIE;
        else if (strcmp(tok[1], "host") == 0) pg = UI_PAGE_HOST;
        else if (tok[1][0] >= '0' && tok[1][0] <= '9' && tok[1][1] == '\0') pg = atoi(tok[1]);

        if (pg >= 0 && pg < NUM_UI_PAGES) {
            rt.ui_page = static_cast<uint8_t>(pg);
            rt.unit_manual_until_ms = 0;
            rt.host_manual_until_ms = 0;
            Serial.printf("UI page -> %d (%s)\n", pg, ui_page_name(rt.ui_page));
            print_nav_status(rt);
        } else {
            Serial.println(F("Invalid page (use 0..6 or radar|units|teams|cpu|gpu|die|host)."));
        }
    } else if (strcmp(tok[0], "gpu") == 0 && argc >= 2 && strcmp(tok[1], "status") == 0) {
        print_gpu_status(rt);
    } else if (strcmp(tok[0], "team") == 0 && argc >= 2) {
        if (strcmp(tok[1], "status") == 0) {
            print_nav_status(rt);
        } else if (strcmp(tok[1], "next") == 0) {
            step_team_view(rt);
            print_nav_status(rt);
        } else if (strcmp(tok[1], "select") == 0 && argc >= 3) {
            int ti = atoi(tok[2]);
            int si = (argc >= 4) ? atoi(tok[3]) : 0;
            if (ti >= 0 && si >= 0 && select_team_view(rt, static_cast<uint8_t>(ti), static_cast<uint8_t>(si))) {
                print_nav_status(rt);
            } else {
                Serial.println(F("Invalid team or step index."));
            }
        } else {
            Serial.println(F("Usage: team status | team next | team select <team_idx> [step_idx]"));
        }
    } else if (strcmp(tok[0], "btn") == 0 && argc >= 2) {
        if (strcmp(tok[1], "a") == 0) {
            rt.ui_page = static_cast<uint8_t>((rt.ui_page + 1) % NUM_UI_PAGES);
            rt.unit_manual_until_ms = 0;
            rt.host_manual_until_ms = 0;
            print_nav_status(rt);
        } else if (strcmp(tok[1], "b") == 0) {
            if (rt.ui_page == UI_PAGE_TEAMS) {
                step_team_view(rt);
            } else if (rt.ui_page == UI_PAGE_UNITS) {
                step_unit_view(rt, now_ms);
            } else if (rt.ui_page == UI_PAGE_HOST) {
                step_host_view(rt, now_ms);
            } else if (rt.ui_page == UI_PAGE_TEMP_GPU) {
                step_gpu_view(rt, now_ms);
            } else {
                int8_t next_p = -1;
                for (int step = 1; step <= 3; ++step) {
                    int cand = ((rt.active_profile + 1 + step) % 3) - 1;
                    if (cand == -1) { next_p = -1; break; }
                    const bool has_psk = profiles[cand].has_psk || profiles[cand].ram_psk;
                    if (profiles[cand].ssid[0] != '\0' && has_psk && profiles[cand].endpoint_url[0] != '\0' && !rt.vault_locked) {
                        next_p = static_cast<int8_t>(cand);
                        break;
                    }
                }
                if (next_p == rt.active_profile && next_p >= 0) {
                    sync_requested = true;
                } else {
                    ++active_gen;
                    net.cancel_stale(active_gen);
                    rt.active_profile = next_p;
                    reset_live_capture_state(rt);
                    vault.save_active_profile(rt.active_profile);
                    if (rt.active_profile < 0) net.disconnect();
                }
            }
            print_nav_status(rt);
        } else {
            Serial.println(F("Usage: btn a | btn b"));
        }
    } else if (strcmp(tok[0], "demo") == 0) {
        ++active_gen;
        net.cancel_stale(active_gen);
        rt.active_profile = -1;
        bool saved = vault.save_active_profile(-1);
        net.disconnect();
        reset_live_capture_state(rt);
        if (saved) {
            Serial.println(F("Switched to OFFLINE DEMO (Wi-Fi disabled)."));
        } else {
            Serial.println(F("Switched to OFFLINE DEMO in RAM (NVS active profile save failed)."));
        }
    } else if (strcmp(tok[0], "sync") == 0) {
        sync_requested = true;
        Serial.println(F("Immediate HTTPS GET sync queued."));
    } else if (strcmp(tok[0], "diag") == 0 && argc >= 2 && strcmp(tok[1], "stack") == 0) {
        WorkerStackDiag diag;
        bool ok = net.run_offline_stack_diag(diag);
        Serial.printf(
            "[DIAG_STACK] ok=%d worker=llm_net_fetch payload_bytes=%lu units=%u ports=%u "
            "stack_total_bytes=%lu stack_hwm_bytes=%lu stack_peak_used_bytes=%lu free_heap_bytes=%lu err=%s\n",
            ok ? 1 : 0,
            static_cast<unsigned long>(diag.payload_bytes),
            static_cast<unsigned>(diag.parsed_units),
            static_cast<unsigned>(diag.parsed_ports),
            static_cast<unsigned long>(diag.stack_total_bytes),
            static_cast<unsigned long>(diag.stack_hwm_bytes),
            static_cast<unsigned long>(diag.stack_peak_used_bytes),
            static_cast<unsigned long>(diag.free_heap_bytes),
            diag.error);
    } else if (strcmp(tok[0], "sim") == 0 && argc >= 2) {
        if (strcmp(tok[1], "reboot") == 0) {
            ++rt.sim_reboot_count;
            rt.sim_kind = STATE_SIM_REBOOT;
            rt.sim_until_ms = now_ms + 3000UL;
            Serial.println(F("SIMULATED LOCAL REBOOT CONFIRMED (lab hosts untouched)."));
        } else if (strcmp(tok[1], "config") == 0) {
            ++rt.sim_config_count;
            rt.sim_kind = STATE_SIM_CONFIG;
            rt.sim_until_ms = now_ms + 2500UL;
            Serial.println(F("SIMULATED LOCAL CONFIG RELOAD CONFIRMED (lab hosts untouched)."));
        }
    } else if (strcmp(tok[0], "profile") == 0 && argc >= 2) {
        if (strcmp(tok[1], "list") == 0) {
            print_profiles(profiles, rt.active_profile, vault);
        } else if (strcmp(tok[1], "enterprise-info") == 0) {
            Serial.println(F("Enterprise 802.1X (PEAP/EAP-TLS) is outside shared-password lab profiles."));
            Serial.println(F("Both lab profiles (Lab A / Lab B) use WPA2-PSK shared passwords configured via USB Serial."));
        } else if (strcmp(tok[1], "use") == 0 && argc >= 3) {
            int idx = atoi(tok[2]);
            if (idx >= 0 && idx < NUM_ROOM_PROFILES) {
                ++active_gen;
                net.cancel_stale(active_gen);
                rt.active_profile = static_cast<int8_t>(idx);
                reset_live_capture_state(rt);
                bool saved = vault.save_active_profile(rt.active_profile);
                net.disconnect();
                Serial.printf("Activated profile %d (%s | SSID=%s)%s\n",
                              idx, profiles[idx].label,
                              profiles[idx].ssid[0] ? profiles[idx].ssid : "(unset)",
                              saved ? "" : " [NVS save failed]");
            }
        } else if (argc >= 4) {
            int idx = atoi(tok[2]);
            if (idx < 0 || idx >= NUM_ROOM_PROFILES) {
                Serial.println(F("Invalid profile index (use 0 or 1)."));
                return;
            }
            RoomProfileMeta& pm = profiles[idx];
            if (strcmp(tok[1], "set-ssid") == 0) {
                if (strlen(tok[3]) >= sizeof(pm.ssid)) {
                    Serial.println(F("Rejected SSID: exceeds 32-char limit."));
                    return;
                }
                RoomProfileMeta backup = pm;
                snprintf(pm.ssid, sizeof(pm.ssid), "%s", tok[3]);
                if (vault.save_profile_meta(pm)) {
                    ++active_gen;
                    net.cancel_stale(active_gen);
                    Serial.printf("Profile %d SSID updated.\n", idx);
                } else {
                    pm = backup;
                    Serial.println(F("Failed to persist SSID to NVS; previous profile preserved."));
                }
            } else if (strcmp(tok[1], "set-url") == 0) {
                char err[96] = {0};
                if (validate_https_endpoint(tok[3], err, sizeof(err))) {
                    RoomProfileMeta backup = pm;
                    snprintf(pm.endpoint_url, sizeof(pm.endpoint_url), "%s", tok[3]);
                    if (vault.save_profile_meta(pm)) {
                        ++active_gen;
                        net.cancel_stale(active_gen);
                        Serial.printf("Profile %d HTTPS endpoint saved.\n", idx);
                    } else {
                        pm = backup;
                        Serial.println(F("Failed to persist HTTPS endpoint to NVS; previous URL preserved."));
                    }
                } else {
                    Serial.printf("Rejected URL: %s\n", err);
                }
            } else if (strcmp(tok[1], "set-sha256") == 0) {
                if (validate_sha256_hex(tok[3])) {
                    RoomProfileMeta backup = pm;
                    snprintf(pm.cert_sha256, sizeof(pm.cert_sha256), "%s", tok[3]);
                    if (vault.save_profile_meta(pm)) {
                        ++active_gen;
                        net.cancel_stale(active_gen);
                        Serial.printf("Profile %d cert SHA-256 pinned.\n", idx);
                    } else {
                        pm = backup;
                        Serial.println(F("Failed to persist cert SHA-256 to NVS; previous pin preserved."));
                    }
                } else {
                    Serial.println(F("Invalid SHA-256: must be 64 hex characters."));
                }
            } else if (strcmp(tok[1], "set-psk") == 0) {
                bool persisted = false;
                if (vault.store_secret(static_cast<uint8_t>(idx), "psk", tok[3], &persisted)) {
                    ++active_gen;
                    net.cancel_stale(active_gen);
                    pm.has_psk = persisted;
                    pm.ram_psk = !persisted;
                    if (persisted) vault.save_profile_meta(pm);
                    if (persisted) {
                        Serial.printf("Profile %d PSK sealed in AES-256-GCM NVS vault (never echoed).\n", idx);
                    } else {
                        Serial.printf("Profile %d PSK stored in RAM ONLY (ephemeral, lost on reboot); run 'vault set-pin <passphrase>' to persist.\n", idx);
                    }
                } else {
                    Serial.println(F("Failed to store PSK (unlock vault first, check length, or NVS write failed)."));
                }
            } else if (strcmp(tok[1], "set-token") == 0) {
                bool persisted = false;
                if (vault.store_secret(static_cast<uint8_t>(idx), "tok", tok[3], &persisted)) {
                    ++active_gen;
                    net.cancel_stale(active_gen);
                    pm.has_token = persisted;
                    pm.ram_token = !persisted;
                    if (persisted) vault.save_profile_meta(pm);
                    if (persisted) {
                        Serial.printf("Profile %d Bearer token sealed in NVS vault.\n", idx);
                    } else {
                        Serial.printf("Profile %d Bearer token stored in RAM ONLY (ephemeral, lost on reboot).\n", idx);
                    }
                } else {
                    Serial.println(F("Failed to store token (unlock vault first, check length, or NVS write failed)."));
                }
            }
        } else if (strcmp(tok[1], "set-ca") == 0 && argc >= 3) {
            int idx = atoi(tok[2]);
            if (idx >= 0 && idx < NUM_ROOM_PROFILES) {
                reading_pem_ = true;
                pem_overflow_ = false;
                pem_profile_ = static_cast<uint8_t>(idx);
                pem_len_ = 0;
                pem_buf_[0] = '\0';
                Serial.println(F("Paste Root CA PEM lines now, then send a line containing END_PEM:"));
            }
        }
    } else if (strcmp(tok[0], "vault") == 0 && argc >= 2) {
        if (strcmp(tok[1], "status") == 0) {
            Serial.printf("Vault: %s | Passphrase: %s | Trusted device: %s\n",
                          vault.has_pin() ? (vault.is_unlocked() ? "UNLOCKED" : "LOCKED") : "RAM-ONLY",
                          vault.has_pin() ? "CONFIGURED" : "UNSET (no persistent NVS secrets)",
                          vault.is_trusted_device() ? "YES (auto-unlock at boot)" : "NO");
        } else if (strcmp(tok[1], "lock") == 0) {
            ++active_gen;
            net.cancel_stale(active_gen);
            vault.lock();
            for (int i = 0; i < NUM_ROOM_PROFILES; ++i) {
                profiles[i].ram_psk = false;
                profiles[i].ram_token = false;
            }
            rt.vault_locked = vault.has_pin();
            rt.active_profile = -1;
            net.disconnect();
            reset_live_capture_state(rt);
            Serial.println(F("Vault locked & RAM secrets cleared; reverted to Offline Demo."));
        } else if (strcmp(tok[1], "wipe") == 0) {
            if (argc >= 3 && strcmp(tok[2], "CONFIRM") == 0) {
                if (vault.wipe_secrets_only()) {
                    ++active_gen;
                    net.cancel_stale(active_gen);
                    for (int i = 0; i < NUM_ROOM_PROFILES; ++i) {
                        profiles[i].has_psk = false;
                        profiles[i].has_token = false;
                        profiles[i].ram_psk = false;
                        profiles[i].ram_token = false;
                        vault.save_profile_meta(profiles[i]);
                    }
                    rt.vault_locked = false;
                    rt.active_profile = -1;
                    net.disconnect();
                    reset_live_capture_state(rt);
                    Serial.println(F("Vault passphrase and secrets wiped (non-secret profile URLs/SSIDs/CA preserved)."));
                } else {
                    Serial.println(F("Failed to wipe NVS vault; existing state preserved."));
                }
            } else {
                Serial.println(F("Confirm destructive wipe with: vault wipe CONFIRM"));
            }
        } else if (strcmp(tok[1], "factory-reset") == 0) {
            if (argc >= 3 && strcmp(tok[2], "CONFIRM") == 0) {
                if (vault.wipe_all()) {
                    ++active_gen;
                    net.cancel_stale(active_gen);
                    init_default_room_profiles(profiles);
                    rt.vault_locked = false;
                    rt.active_profile = -1;
                    net.disconnect();
                    reset_live_capture_state(rt);
                    Serial.println(F("All vault secrets and profile settings factory-reset."));
                } else {
                    Serial.println(F("Failed to factory-reset NVS; existing state preserved."));
                }
            } else {
                Serial.println(F("Confirm full reset with: vault factory-reset CONFIRM"));
            }
        } else if (strcmp(tok[1], "set-pin") == 0 && argc >= 3) {
            char err[96] = {0};
            if (vault.set_vault_pin(tok[2], profiles, err, sizeof(err))) {
                rt.vault_locked = false;
                Serial.println(F("Vault passphrase configured (profiles preserved; RAM secrets sealed to NVS)."));
            } else {
                Serial.printf("Cannot set passphrase: %s\n", err);
            }
        } else if (strcmp(tok[1], "change-pin") == 0 && argc >= 4) {
            char err[96] = {0};
            if (vault.change_vault_pin(tok[2], tok[3], err, sizeof(err))) {
                Serial.println(F("Vault passphrase rotated (profiles and NVS secrets preserved)."));
            } else {
                Serial.printf("Cannot change passphrase: %s\n", err);
            }
        } else if (strcmp(tok[1], "trust-device") == 0) {
            if (argc >= 3 && strcmp(tok[2], "CONFIRM") == 0) {
                char err[96] = {0};
                if (vault.trust_device(argc >= 4 ? tok[3] : nullptr, profiles, err, sizeof(err))) {
                    rt.vault_locked = false;
                    Serial.println(F("Trusted device: vault re-keyed with a random passphrase stored on this stick; it unlocks itself and reconnects after power loss."));
                } else {
                    Serial.printf("Cannot trust device: %s\n", err);
                }
            } else {
                Serial.println(F("Anyone holding this stick could then read its Wi-Fi/token secrets. Confirm with: vault trust-device CONFIRM [current-passphrase]"));
            }
        } else if (strcmp(tok[1], "untrust-device") == 0) {
            if (vault.untrust_device()) {
                Serial.println(F("Auto-unlock removed; the vault boots LOCKED. Run 'vault factory-reset CONFIRM' or re-provision to recover."));
            } else {
                Serial.println(F("Failed to remove auto-unlock."));
            }
        } else if (strcmp(tok[1], "unlock") == 0 && argc >= 3) {
            if (vault.unlock_with_pin(tok[2])) {
                rt.vault_locked = false;
                Serial.println(F("Vault unlocked."));
            } else {
                Serial.println(F("Incorrect vault passphrase (or no passphrase configured)."));
            }
        }
    } else if (strcmp(tok[0], "display") == 0 && argc >= 2) {
        if (strcmp(tok[1], "status") == 0) {
            Serial.printf("Display: preset=%s variant=%s verified=%s active=%s (%ux%u)\n",
                          disp_cfg.preset_name, DisplayHAL::variant_name(disp_cfg.variant),
                          disp_cfg.verified ? "YES" : "NO",
                          disp_hal.is_active() ? "YES" : "NO",
                          disp_cfg.width, disp_cfg.height);
        } else if (strcmp(tok[1], "off") == 0) {
            DisplayHAL::load_preset_template("none", disp_cfg);
            disp_hal.end();
            vault.save_display_config(disp_cfg);
            Serial.println(F("Display disabled (safe none mode, USB Serial HUD active)."));
#if !defined(HW_PROFILE_STICKS3) || (HW_PROFILE_STICKS3 == 0)
        } else if (strcmp(tok[1], "preset") == 0 && argc >= 3) {
            DisplayConfig staged;
            if (DisplayHAL::load_preset_template(tok[2], staged)) {
                disp_cfg = staged;
                disp_hal.end();
                vault.save_display_config(disp_cfg);
                Serial.printf("Staged preset '%s' (%ux%u). Hardware NOT driven yet; run 'display verify CONFIRM' after physical inspection.\n",
                              disp_cfg.preset_name, disp_cfg.width, disp_cfg.height);
            } else {
                Serial.println(F("Unknown preset name."));
            }
        } else if (strcmp(tok[1], "verify") == 0 && argc >= 3 && strcmp(tok[2], "CONFIRM") == 0) {
            if (disp_cfg.variant == DISPLAY_NONE) {
                Serial.println(F("Select a display preset first before confirming."));
            } else {
                disp_cfg.verified = true;
                vault.save_display_config(disp_cfg);
                bool ok = disp_hal.begin(disp_cfg);
                Serial.printf("Hardware verified & DisplayHAL initialized: %s\n", ok ? "OK" : "FAILED");
            }
#endif
        }
    } else {
        Serial.println(F("Unknown command. Type 'help' for commands."));
    }
}

void SerialHUD::poll_input(
    MonitorRuntime& rt,
    RoomProfileMeta profiles[NUM_ROOM_PROFILES],
    DisplayConfig& disp_cfg,
    DisplayHAL& disp_hal,
    CredVault& vault,
    NetSync& net,
    uint32_t& active_gen,
    bool& sync_requested,
    uint32_t now_ms) {
    while (Serial.available() > 0) {
        int ch = Serial.read();
        if (ch < 0) break;
        pause_redraw_until_ms_ = now_ms + 8000UL;

        if (ch == '\r') continue;
        if (ch == '\n') {
            cmd_buf_[cmd_len_] = '\0';
            if (cmd_overflow_) {
                cmd_overflow_ = false;
                if (reading_pem_) {
                    pem_overflow_ = true;
                } else {
                    Serial.println(F("Command rejected: input exceeded 319-char buffer (no truncation)."));
                }
            } else if (reading_pem_) {
                if (strcmp(cmd_buf_, "END_PEM") == 0) {
                    reading_pem_ = false;
                    if (pem_overflow_) {
                        pem_overflow_ = false;
                        Serial.println(F("Rejected CA PEM: exceeded buffer size (no truncation)."));
                    } else if (vault.store_ca_pem(pem_profile_, pem_buf_)) {
                        ++active_gen;
                        net.cancel_stale(active_gen);
                        profiles[pem_profile_].has_ca_pem = true;
                        vault.save_profile_meta(profiles[pem_profile_]);
                        Serial.printf("Saved Root CA PEM for profile %u (%u bytes).\n",
                                      pem_profile_, static_cast<unsigned>(pem_len_));
                    } else {
                        Serial.println(F("Failed to store CA PEM."));
                    }
                    secure_zero(pem_buf_, sizeof(pem_buf_));
                    pem_len_ = 0;
                } else if (!pem_overflow_) {
                    size_t add = strlen(cmd_buf_);
                    if (pem_len_ + add + 2 < sizeof(pem_buf_)) {
                        memcpy(pem_buf_ + pem_len_, cmd_buf_, add);
                        pem_len_ += add;
                        pem_buf_[pem_len_++] = '\n';
                        pem_buf_[pem_len_] = '\0';
                    } else {
                        pem_overflow_ = true;
                    }
                }
            } else {
                handle_command(cmd_buf_, rt, profiles, disp_cfg, disp_hal, vault, net, active_gen, sync_requested, now_ms);
            }
            secure_zero(cmd_buf_, sizeof(cmd_buf_));
            cmd_len_ = 0;
        } else if (ch == 0x08 || ch == 0x7f) {
            if (cmd_len_ > 0 && !cmd_overflow_) {
                --cmd_len_;
                cmd_buf_[cmd_len_] = '\0';
            }
        } else if (ch >= 0x20 && ch < 0x7f) {
            if (!cmd_overflow_ && cmd_len_ + 1 < sizeof(cmd_buf_)) {
                cmd_buf_[cmd_len_++] = static_cast<char>(ch);
                cmd_buf_[cmd_len_] = '\0';
            } else {
                cmd_overflow_ = true;
            }
        }
    }
}

void SerialHUD::render_plain(const MonitorRuntime& rt, const DisplayHAL& disp_hal, uint32_t now_ms) {
    char src_s[20], fetch_s[16];
    format_source_age_str(rt, now_ms, src_s, sizeof(src_s));
    format_fetch_age_str(rt, now_ms, fetch_s, sizeof(fetch_s));

    char cpu_s[12], ram_s[12], dsk_s[12];
    if (rt.snapshot.cpu.busy_pct.valid) snprintf(cpu_s, sizeof(cpu_s), "%.1f%%", rt.snapshot.cpu.busy_pct.value);
    else snprintf(cpu_s, sizeof(cpu_s), "N/A");
    if (rt.summary.ram_used_pct.valid) snprintf(ram_s, sizeof(ram_s), "%.1f%%", rt.summary.ram_used_pct.value);
    else snprintf(ram_s, sizeof(ram_s), "N/A");
    if (rt.summary.disk_used_pct.valid) snprintf(dsk_s, sizeof(dsk_s), "%.1f%%", rt.summary.disk_used_pct.value);
    else snprintf(dsk_s, sizeof(dsk_s), "N/A");

    char tname[MAX_TEAM_NAME_LEN + 1];
    char rstr[20];
    char bstr[20];
    const char* vis = "unknown";
    uint8_t tidx = 0, step = 0, total_steps = 0;
    format_selected_team_details(rt, tname, sizeof(tname), rstr, sizeof(rstr), bstr, sizeof(bstr), vis, tidx, step, total_steps);

    char tcpu_s[12], tgpu_s[12], tdie_s[12];
    if (rt.snapshot.temperatures.present && rt.snapshot.temperatures.cpu_c.valid) snprintf(tcpu_s, sizeof(tcpu_s), "%.1fC", static_cast<double>(rt.snapshot.temperatures.cpu_c.value));
    else snprintf(tcpu_s, sizeof(tcpu_s), "N/A");
    if (rt.snapshot.temperatures.present && rt.snapshot.temperatures.gpu_c.valid) snprintf(tgpu_s, sizeof(tgpu_s), "%.1fC", static_cast<double>(rt.snapshot.temperatures.gpu_c.value));
    else snprintf(tgpu_s, sizeof(tgpu_s), "N/A");
    if (rt.esp_die_temp_supported && rt.esp_die_temp_c.valid) snprintf(tdie_s, sizeof(tdie_s), "%.1fC", static_cast<double>(rt.esp_die_temp_c.value));
    else snprintf(tdie_s, sizeof(tdie_s), "N/A");

    Serial.printf("[LOUGH] state=%s profile=%s host=%s cpu=%s ram=%s disk=%s units=%u/%u(unk=%u) pid=%u src_age=%s fetch_age=%s disp=%s page=%u/%u(%s) team=%u/%u(%s) range=%s(%u/%u) srv_cpu=%s(%s) srv_gpu=%s(%s) mcu_die=%s(%s)\n",
                  state_name(rt.state),
                  rt.snapshot.profile == PROFILE_SYNTHETIC ? "synthetic" : "local",
                  rt.snapshot.host,
                  cpu_s, ram_s, dsk_s,
                  rt.summary.confirmed_active_units,
                  rt.summary.registered_units,
                  rt.summary.unavailable_units,
                  rt.summary.confirmed_pid_listeners,
                  src_s,
                  fetch_s,
                  disp_hal.is_active() ? DisplayHAL::variant_name(disp_hal.config().variant) : "serial-only",
                  static_cast<unsigned>(rt.ui_page + 1),
                  static_cast<unsigned>(NUM_UI_PAGES),
                  ui_page_name(rt.ui_page),
                  rt.snapshot.team_count > 0 ? static_cast<unsigned>(tidx + 1) : 0U,
                  static_cast<unsigned>(rt.snapshot.team_count),
                  tname,
                  rstr,
                  total_steps > 0 ? static_cast<unsigned>(step + 1) : 0U,
                  static_cast<unsigned>(total_steps),
                  tcpu_s, server_temp_source_name(rt),
                  tgpu_s, server_temp_source_name(rt),
                  tdie_s, mcu_die_source_name(rt));
}

void SerialHUD::render_json(const MonitorRuntime& rt, const DisplayHAL& disp_hal, uint32_t now_ms) {
    CaptureAgeInfo cage = compute_capture_age(rt, now_ms);
    NullableU32 fage = compute_fetch_age_s(rt, now_ms);

    char src_age_json[20];
    char fetch_age_json[20];
    if (cage.valid) snprintf(src_age_json, sizeof(src_age_json), "%lu", static_cast<unsigned long>(cage.age_s));
    else snprintf(src_age_json, sizeof(src_age_json), "null");
    if (fage.valid) snprintf(fetch_age_json, sizeof(fetch_age_json), "%lu", static_cast<unsigned long>(fage.value));
    else snprintf(fetch_age_json, sizeof(fetch_age_json), "null");

    char tname[MAX_TEAM_NAME_LEN + 1];
    char rstr[20];
    char bstr[20];
    const char* vis = "unknown";
    uint8_t tidx = 0, step = 0, total_steps = 0;
    format_selected_team_details(rt, tname, sizeof(tname), rstr, sizeof(rstr), bstr, sizeof(bstr), vis, tidx, step, total_steps);

    char cpu_c_json[16], gpu_c_json[16], die_c_json[16];
    if (rt.snapshot.temperatures.present && rt.snapshot.temperatures.cpu_c.valid) snprintf(cpu_c_json, sizeof(cpu_c_json), "%.1f", static_cast<double>(rt.snapshot.temperatures.cpu_c.value));
    else snprintf(cpu_c_json, sizeof(cpu_c_json), "null");
    if (rt.snapshot.temperatures.present && rt.snapshot.temperatures.gpu_c.valid) snprintf(gpu_c_json, sizeof(gpu_c_json), "%.1f", static_cast<double>(rt.snapshot.temperatures.gpu_c.value));
    else snprintf(gpu_c_json, sizeof(gpu_c_json), "null");
    if (rt.esp_die_temp_supported && rt.esp_die_temp_c.valid) snprintf(die_c_json, sizeof(die_c_json), "%.1f", static_cast<double>(rt.esp_die_temp_c.value));
    else snprintf(die_c_json, sizeof(die_c_json), "null");

    Serial.printf("{\"fw\":\"%s\",\"state\":\"%s\",\"faction\":\"%s\",\"profile\":\"%s\",\"host\":\"%s\",\"confirmed_units\":%u,\"registered_units\":%u,\"unavailable_units\":%u,\"source_age_s\":%s,\"fetch_age_s\":%s,\"clock_trusted\":%s,\"capture_future\":%s,\"repeated_capture\":%s,\"display_active\":%s,\"ui_page\":%u,\"page_name\":\"%s\",\"team_count\":%u,\"selected_team_idx\":%u,\"selected_team_name\":\"%s\",\"selected_team_step\":%u,\"selected_range\":\"%s\",\"team_block\":\"%s\",\"team_visibility\":\"%s\",\"server_temp_source\":\"%s\",\"server_cpu_c\":%s,\"server_gpu_c\":%s,\"mcu_die_temp_source\":\"%s\",\"mcu_die_c\":%s}\n",
                  FW_VERSION,
                  state_name(rt.state),
                  faction_name(effective_faction(rt)),
                  rt.snapshot.profile == PROFILE_SYNTHETIC ? "synthetic" : "local",
                  rt.snapshot.host,
                  rt.summary.confirmed_active_units,
                  rt.summary.registered_units,
                  rt.summary.unavailable_units,
                  src_age_json,
                  fetch_age_json,
                  rt.clock_trusted ? "true" : "false",
                  cage.is_future ? "true" : "false",
                  cage.repeated_capture ? "true" : "false",
                  disp_hal.is_active() ? "true" : "false",
                  static_cast<unsigned>(rt.ui_page),
                  ui_page_name(rt.ui_page),
                  static_cast<unsigned>(rt.snapshot.team_count),
                  static_cast<unsigned>(tidx),
                  tname,
                  static_cast<unsigned>(step),
                  rstr,
                  bstr,
                  vis,
                  server_temp_source_name(rt),
                  cpu_c_json,
                  gpu_c_json,
                  mcu_die_source_name(rt),
                  die_c_json);
}

void SerialHUD::render_ansi(
    const MonitorRuntime& rt,
    const RoomProfileMeta profiles[NUM_ROOM_PROFILES],
    const DisplayConfig& disp_cfg,
    const DisplayHAL& disp_hal,
    const NetSync& net,
    uint32_t now_ms) {
    FactionTheme fac = effective_faction(rt);
    const char* fcol = (fac == THEME_IMPERIAL) ? "\x1b[91m" : "\x1b[96m";
    const char* scol = ansi_state_color(rt.state);
    const char* rst = "\x1b[0m";

    if (first_ansi_) {
        Serial.print(F("\x1b[2J\x1b[?25l"));
        first_ansi_ = false;
    }
    Serial.print(F("\x1b[H"));

    const char* badge = (fac == THEME_IMPERIAL) ? "(*) IMPERIAL TACTICAL" : "(V) REBEL RECON";
    const char* room_tag = rt.active_profile < 0
                               ? "OFFLINE-DEMO"
                               : (profiles[rt.active_profile].ssid[0]
                                      ? profiles[rt.active_profile].ssid
                                      : profiles[rt.active_profile].label);

    Serial.printf("%s+==============================================================================+\x1b[K%s\r\n", fcol, rst);
    Serial.printf("%s|%s %-22s // LOUGH LAB MONITOR v%-6s [%s%-14.14s%s]%s|\x1b[K%s\r\n",
                  fcol, "\x1b[97m", badge, FW_VERSION, "\x1b[93m", room_tag, "\x1b[97m", fcol, rst);

    char src_s[16], get_s[12];
    format_source_age_str(rt, now_ms, src_s, sizeof(src_s));
    format_fetch_age_str(rt, now_ms, get_s, sizeof(get_s));
    char ip_s[20] = {0};
    net.local_ip_str(ip_s, sizeof(ip_s));
    Serial.printf("%s|%s STATE:%s%-15s%s PROF:%-5s HOST:%-14.14s SRC:%-7s GET:%-5s %s|\x1b[K%s\r\n",
                  fcol, rst, scol, state_name(rt.state), rst,
                  rt.snapshot.profile == PROFILE_SYNTHETIC ? "SYNTH" : "LOCAL",
                  rt.snapshot.host, src_s, get_s, fcol, rst);
    Serial.printf("%s+----------------------+-------------------------------------------------------+\x1b[K%s\r\n", fcol, rst);

    char cpu_bar[18], ram_bar[18], dsk_bar[18], act_bar[18];
    format_bar(rt.disp_cpu, rt.snapshot.cpu.busy_pct.valid, 14, cpu_bar, sizeof(cpu_bar));
    format_bar(rt.disp_ram, rt.summary.ram_used_pct.valid, 14, ram_bar, sizeof(ram_bar));
    format_bar(rt.disp_disk, rt.summary.disk_used_pct.valid, 14, dsk_bar, sizeof(dsk_bar));
    format_bar(rt.disp_health, rt.summary.active_units_pct.valid, 14, act_bar, sizeof(act_bar));

    for (int r = 0; r < 7; ++r) {
        char rad[28];
        build_radar_row(r, anim_tick_, rt, rad);
        char right[72] = {0};
        if (r == 0) {
            char cpup[10], l1p[12];
            if (rt.snapshot.cpu.busy_pct.valid) snprintf(cpup, sizeof(cpup), "%5.1f%%", rt.disp_cpu);
            else snprintf(cpup, sizeof(cpup), "  N/A ");
            if (rt.snapshot.cpu.load_1m.valid) snprintf(l1p, sizeof(l1p), "%.2f", rt.snapshot.cpu.load_1m.value);
            else snprintf(l1p, sizeof(l1p), "UNK");
            snprintf(right, sizeof(right), "CPU  %-16s %s Load: %s", cpu_bar, cpup, l1p);
        } else if (r == 1) {
            char ramp[10];
            if (rt.summary.ram_used_pct.valid) snprintf(ramp, sizeof(ramp), "%5.1f%%", rt.disp_ram);
            else snprintf(ramp, sizeof(ramp), "  N/A ");
            snprintf(right, sizeof(right), "RAM  %-16s %s", ram_bar, ramp);
        } else if (r == 2) {
            char dskp[10];
            if (rt.summary.disk_used_pct.valid) snprintf(dskp, sizeof(dskp), "%5.1f%%", rt.disp_disk);
            else snprintf(dskp, sizeof(dskp), "  N/A ");
            snprintf(right, sizeof(right), "DISK %-16s %s", dsk_bar, dskp);
        } else if (r == 3) {
            if (rt.summary.active_units_pct.valid) {
                snprintf(right, sizeof(right), "ACTV %-16s %u/%u units (PID:%u)",
                         act_bar, rt.summary.confirmed_active_units, rt.summary.registered_units,
                         rt.summary.confirmed_pid_listeners);
            } else {
                snprintf(right, sizeof(right), "ACTV %-16s UNK/%u units (PID:%u)",
                         act_bar, rt.summary.registered_units,
                         rt.summary.confirmed_pid_listeners);
            }
        } else if (r == 4) {
            char ups[16], bts[22];
            if (rt.snapshot.uptime_s.valid) snprintf(ups, sizeof(ups), "%lus", static_cast<unsigned long>(rt.snapshot.uptime_s.value));
            else snprintf(ups, sizeof(ups), "UNK");
            if (rt.snapshot.boot_at.valid) snprintf(bts, sizeof(bts), "%llu", static_cast<unsigned long long>(rt.snapshot.boot_at.value));
            else snprintf(bts, sizeof(bts), "UNK");
            snprintf(right, sizeof(right), "Up:%s  BootAt:%s  SimRbt:%lu",
                     ups, bts, static_cast<unsigned long>(rt.sim_reboot_count));
        } else if (r == 5) {
            snprintf(right, sizeof(right), "Display: %-18.18s Active:%s IP:%s",
                     DisplayHAL::variant_name(disp_cfg.variant),
                     disp_hal.is_active() ? "YES" : "NO", ip_s);
        } else {
            snprintf(right, sizeof(right), "Msg: %-49.49s",
                     rt.last_error[0] ? rt.last_error : (rt.snapshot.profile == PROFILE_SYNTHETIC ? "Synthetic demo (excluded from live)" : "Telemetry nominal"));
        }
        Serial.printf("%s|%s%-20s%s|%s %-53.53s %s|\x1b[K%s\r\n",
                      fcol, "\x1b[93m", rad, fcol, rst, right, fcol, rst);
    }

    Serial.printf("%s+----------------------+-------------------------------------------------------+\x1b[K%s\r\n", fcol, rst);

    // Page through ALL registered units (3 per page, auto-cycling every ~3s if >3) and ALL ports
    uint8_t total_units = rt.snapshot.unit_count;
    uint8_t per_page = 3;
    uint8_t num_pages = (total_units == 0) ? 1 : static_cast<uint8_t>((total_units + per_page - 1) / per_page);
    uint8_t page_idx = static_cast<uint8_t>((now_ms / 3000UL) % num_pages);
    uint8_t start_u = static_cast<uint8_t>(page_idx * per_page);
    uint8_t end_u = start_u + per_page;
    if (end_u > total_units) end_u = total_units;

    Serial.printf("%s|%s UNIT REGISTRY [%u/%u] (TEAM | SVC | ACTUAL_STATE | OBS | LAST_ACT | PORTS)   %s|\x1b[K%s\r\n",
                  fcol, "\x1b[97m", page_idx + 1, num_pages, fcol, rst);

    if (total_units == 0) {
        Serial.printf("%s|%s (no units registered)                                                      %s|\x1b[K%s\r\n",
                      fcol, rst, fcol, rst);
    } else {
        for (uint8_t i = start_u; i < end_u; ++i) {
            const UnitEntry& u = rt.snapshot.units[i];
            char last_act[18];
            if (u.latest_activation_at.valid) {
                snprintf(last_act, sizeof(last_act), "@%llu",
                         static_cast<unsigned long long>(u.latest_activation_at.value));
            } else {
                snprintf(last_act, sizeof(last_act), "@UNK");
            }
            const char* st_s = (u.active_state == UNIT_NULL) ? "unknown" : systemd_state_name(u.active_state);
            Serial.printf("%s|%s %-7.7s %-13.13s %-18.18s %-12.12s obs=%-4s %-12.12s %s|\x1b[K%s\r\n",
                          fcol, rst, u.id, u.team, u.unit, st_s,
                          u.activations_observed.valid ? "1" : "null",
                          last_act, fcol, rst);

            char ports_line[68];
            format_unit_ports_line(u, ports_line, sizeof(ports_line));
            Serial.printf("%s|%s   ports: %-67.67s %s|\x1b[K%s\r\n",
                          fcol, rst, ports_line, fcol, rst);
        }
    }

    Serial.printf("%s+==============================================================================+\x1b[K%s\r\n", fcol, rst);
    Serial.printf("Cmds: help | demo | profile use 0|1 | vault status | sim reboot | mode plain|json\x1b[K\r\n");

    char safe_preview[320];
    redact_command_preview(cmd_buf_, safe_preview, sizeof(safe_preview));
    Serial.printf("cmd> %s\x1b[K", safe_preview);
    secure_zero(safe_preview, sizeof(safe_preview));
}

void SerialHUD::tick_render(
    const MonitorRuntime& rt,
    const RoomProfileMeta profiles[NUM_ROOM_PROFILES],
    const DisplayConfig& disp_cfg,
    const DisplayHAL& disp_hal,
    const NetSync& net,
    uint32_t now_ms) {
    if (reading_pem_) return;

    if (mode_ == SERIAL_MODE_ANSI) {
        if (now_ms < pause_redraw_until_ms_) return;
        if (now_ms - last_render_ms_ < 180UL) return;
        last_render_ms_ = now_ms;
        ++anim_tick_;
        render_ansi(rt, profiles, disp_cfg, disp_hal, net, now_ms);
    } else {
        bool state_changed = (rt.state != last_plain_state_);
        if (!state_changed && (now_ms - last_render_ms_ < 5000UL)) return;
        last_plain_state_ = rt.state;
        last_render_ms_ = now_ms;
        if (mode_ == SERIAL_MODE_JSON) render_json(rt, disp_hal, now_ms);
        else render_plain(rt, disp_hal, now_ms);
    }
}

}  // namespace llm
