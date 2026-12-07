#include "starwars_ui.h"
#include "ui_fonts.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

namespace llm {

namespace {

constexpr float PI_F = 3.14159265f;

constexpr uint16_t C_SPACE_BG   = rgb565(3, 6, 12);
constexpr uint16_t C_PANEL_BG   = rgb565(12, 20, 34);
constexpr uint16_t C_CARD_BG    = rgb565(8, 14, 24);
constexpr uint16_t C_DIM        = rgb565(56, 74, 98);
constexpr uint16_t C_WHITE      = rgb565(242, 247, 255);
constexpr uint16_t C_MUTED      = rgb565(142, 162, 188);
constexpr uint16_t C_REBEL_PRI  = rgb565(56, 189, 248);
constexpr uint16_t C_REBEL_ACC  = rgb565(250, 204, 21);
constexpr uint16_t C_IMP_PRI    = rgb565(239, 68, 68);
constexpr uint16_t C_IMP_ACC    = rgb565(245, 158, 11);
constexpr uint16_t C_OK         = rgb565(34, 197, 94);
constexpr uint16_t C_WARN       = rgb565(245, 158, 11);
constexpr uint16_t C_CRIT       = rgb565(239, 68, 68);

uint32_t lcg_next(uint32_t& s) {
    s = s * 1664525UL + 1013904223UL;
    return s;
}

uint16_t state_accent_color(MonitorState s) {
    switch (s) {
        case STATE_ONLINE_NOMINAL: return C_OK;
        case STATE_OFFLINE_DEMO:
        case STATE_SYNTHETIC_SAMPLE: return C_REBEL_PRI;
        case STATE_SYNCING:
        case STATE_WIFI_CONNECTING:
        case STATE_SIM_CONFIG: return C_REBEL_ACC;
        case STATE_ONLINE_DEGRADED:
        case STATE_STALE_DATA: return C_WARN;
        case STATE_ONLINE_CRITICAL:
        case STATE_TLS_ERROR:
        case STATE_HTTP_ERROR:
        case STATE_WIFI_FAILED:
        case STATE_SIM_REBOOT:
        default: return C_CRIT;
    }
}

const char* short_state_tag(MonitorState s) {
    switch (s) {
        case STATE_OFFLINE_DEMO: return "DEMO";
        case STATE_SYNTHETIC_SAMPLE: return "SYNTH";
        case STATE_WIFI_CONNECTING: return "WIFICONN";
        case STATE_WIFI_FAILED: return "WIFIFAIL";
        case STATE_SYNCING: return "SYNCING";
        case STATE_ONLINE_NOMINAL: return "NOMINAL";
        case STATE_ONLINE_DEGRADED: return "DEGRADED";
        case STATE_ONLINE_CRITICAL: return "CRITICAL";
        case STATE_STALE_DATA: return "STALE";
        case STATE_TLS_ERROR: return "TLS_ERR";
        case STATE_HTTP_ERROR: return "HTTP_ERR";
        case STATE_SIM_REBOOT: return "SIM_RBT";
        case STATE_SIM_CONFIG: return "SIM_CFG";
        default: return "UNK";
    }
}

const char* short_listen_tag(TcpListenState l) {
    switch (l) {
        case LISTEN_LISTENING: return "LST";
        case LISTEN_NOT_LISTENING: return "OFF";
        case LISTEN_UNKNOWN:
        default: return "UNK";
    }
}

const char* short_attr_tag(TcpAttribution a) {
    switch (a) {
        case ATTR_UNIT_MAIN_PID: return "PID";
        case ATTR_UNKNOWN:
        default: return "UNK";
    }
}

void format_src_tag(const MonitorRuntime& rt, uint32_t now_ms, char* out, size_t out_sz) {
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

void format_fetch_tag(const MonitorRuntime& rt, uint32_t now_ms, char* out, size_t out_sz) {
    NullableU32 f = compute_fetch_age_s(rt, now_ms);
    if (f.valid) {
        snprintf(out, out_sz, "%lus", static_cast<unsigned long>(f.value));
    } else {
        snprintf(out, out_sz, "UNK");
    }
}

void format_short_temp(const NullableFloat& t, char* out, size_t out_sz) {
    if (!t.valid) {
        snprintf(out, out_sz, "N/A");
    } else {
        snprintf(out, out_sz, "%.1fC", static_cast<double>(t.value));
    }
}

const char* short_vis_tag(TcpVisibility v) {
    switch (v) {
        case TCP_VIS_COMPLETE: return "COMP";
        case TCP_VIS_PARTIAL: return "PART";
        case TCP_VIS_UNKNOWN:
        default: return "UNK";
    }
}

const char* profile_short_tag(const MonitorRuntime& rt) {
    if (rt.active_profile < 0) return "DEMO";
    return (rt.active_profile == 0) ? "LAB_A" : "LAB_B";
}

// Twenty-four 9-pixel character cells fit inside the 240-pixel card (4 + 24*9 = 220px).
void split_team_name(const char* name, char (&lines)[2][25]) {
    memset(lines, 0, sizeof(lines));
    if (!name) return;
    const size_t length = strlen(name);
    for (size_t row = 0; row < 2; ++row) {
        const size_t offset = row * 24;
        if (offset >= length) break;
        const size_t count = (length - offset < 24) ? (length - offset) : 24;
        memcpy(lines[row], name + offset, count);
        lines[row][count] = '\0';
    }
}

void append_wrapped_prefixed(
    const char* prefix,
    const char* value,
    char lines_out[][26],
    uint8_t& line_count,
    uint8_t max_lines,
    size_t cols) {
    char full[128];
    snprintf(full, sizeof(full), "%s%s", prefix ? prefix : "", value ? value : "");
    size_t len = strlen(full);
    if (len == 0 && line_count < max_lines) {
        lines_out[line_count][0] = '\0';
        ++line_count;
        return;
    }
    for (size_t off = 0; off < len && line_count < max_lines; off += cols) {
        size_t n = (len - off < cols) ? (len - off) : cols;
        memcpy(lines_out[line_count], full + off, n);
        lines_out[line_count][n] = '\0';
        ++line_count;
    }
}

void append_word_wrapped(
    const char* text,
    char lines_out[][26],
    uint8_t& line_count,
    uint8_t max_lines,
    size_t cols) {
    if (!text || text[0] == '\0') return;
    size_t len = strlen(text);
    size_t off = 0;
    while (off < len && line_count < max_lines) {
        while (off < len && text[off] == ' ') ++off;
        if (off >= len) break;
        size_t rem = len - off;
        size_t take = (rem <= cols) ? rem : cols;
        if (rem > cols) {
            size_t sp = take;
            while (sp > 0 && text[off + sp - 1] != ' ') --sp;
            if (sp > 0) take = sp;
        }
        while (take > 0 && text[off + take - 1] == ' ') --take;
        if (take == 0) take = (rem <= cols) ? rem : cols;
        memcpy(lines_out[line_count], text + off, take);
        lines_out[line_count][take] = '\0';
        ++line_count;
        off += take;
    }
}

void draw_star_ribbon(DisplayHAL& hal, int y, int h, int W, const StarPoint stars[STAR_COUNT], uint16_t pri, bool is_hyperspace) {
    hal.fill_rect(0, y, W, h, C_SPACE_BG);
    hal.draw_hline(0, y, W, C_DIM);
    for (uint8_t i = 0; i < STAR_COUNT; ++i) {
        int sx = stars[i].x % W;
        int sy = y + 1 + (stars[i].y % (h > 2 ? h - 2 : 1));
        uint16_t scol = stars[i].z == 3 ? C_WHITE : (stars[i].z == 2 ? pri : C_MUTED);
        if (is_hyperspace) {
            int len = 5 * stars[i].z;
            if (sx + len > W) len = W - sx;
            if (len > 0) hal.draw_hline(sx, sy, len, scol);
        } else {
            hal.draw_pixel(sx, sy, scol);
        }
    }
}

void resolve_unit_auto_slot(const MonitorRuntime& rt, uint32_t elapsed_ms, uint8_t& uidx_out, uint8_t& step_out) {
    uidx_out = 0;
    step_out = 0;
    if (rt.snapshot.unit_count == 0) return;

    uint16_t total_slots = 0;
    for (uint8_t i = 0; i < rt.snapshot.unit_count; ++i) {
        total_slots += unit_total_steps(rt.snapshot.units[i]);
    }
    if (total_slots == 0) return;

    uint16_t slot = static_cast<uint16_t>((elapsed_ms / UI_UNIT_PAGE_INTERVAL_MS) % total_slots);
    for (uint8_t i = 0; i < rt.snapshot.unit_count; ++i) {
        uint8_t steps = unit_total_steps(rt.snapshot.units[i]);
        if (slot < steps) {
            uidx_out = i;
            step_out = static_cast<uint8_t>(slot);
            return;
        }
        slot = static_cast<uint16_t>(slot - steps);
    }
}

constexpr uint16_t C_HILT       = rgb565(150, 156, 166);
constexpr uint16_t C_HILT_DK    = rgb565(66, 70, 80);
constexpr uint16_t C_HILT_LT    = rgb565(214, 218, 226);
constexpr uint16_t C_SABER_BLUE = rgb565(64, 156, 255);
constexpr uint16_t C_SABER_GRN  = rgb565(74, 222, 128);
constexpr uint16_t C_SABER_RED  = rgb565(255, 46, 46);
constexpr uint16_t C_TRACK      = rgb565(26, 36, 52);

// Team colours for the VRAM diagram, indexed by team position.
constexpr uint16_t TEAM_COLORS[8] = {
    rgb565(64, 156, 255), rgb565(250, 204, 21), rgb565(74, 222, 128), rgb565(217, 70, 239),
    rgb565(45, 212, 191), rgb565(251, 146, 60), rgb565(167, 139, 250), rgb565(244, 114, 182),
};

uint16_t blend565(uint16_t a, uint16_t b, uint8_t wa) {
    const uint32_t ra = (a >> 11) & 0x1F, ga = (a >> 5) & 0x3F, ba = a & 0x1F;
    const uint32_t rb = (b >> 11) & 0x1F, gb = (b >> 5) & 0x3F, bb = b & 0x1F;
    const uint32_t wb = 255U - wa;
    const uint32_t r = (ra * wa + rb * wb) / 255U;
    const uint32_t g = (ga * wa + gb * wb) / 255U;
    const uint32_t bl = (ba * wa + bb * wb) / 255U;
    return static_cast<uint16_t>((r << 11) | (g << 5) | bl);
}

// Deterministic 0..3 flicker phase for a blade at position x.
uint8_t flicker_phase(uint32_t now_ms, int x) {
    uint32_t v = (now_ms / 70U) * 2654435761UL + static_cast<uint32_t>(x) * 40503UL;
    return static_cast<uint8_t>((v >> 28) & 3U);
}

// Short legend label: drop a leading "Team " / "Team-" so "Team Alpha" reads "Alpha".
void short_team_label(const char* name, char* out, size_t out_sz, size_t max_chars) {
    if (!name) name = "";
    if ((name[0] == 'T' || name[0] == 't') && (name[1] == 'e' || name[1] == 'E') &&
        (name[2] == 'a' || name[2] == 'A') && (name[3] == 'm' || name[3] == 'M') &&
        (name[4] == ' ' || name[4] == '-' || name[4] == '_') && name[5] != '\0') {
        name += 5;
    }
    snprintf(out, out_sz, "%.*s", static_cast<int>(max_chars), name);
}

float clamp01(float v) {
    if (!(v > 0.0f)) return 0.0f;  // also maps NAN to 0
    return v > 1.0f ? 1.0f : v;
}

void format_gib(uint64_t bytes, char* out, size_t out_sz) {
    const double g = static_cast<double>(bytes) / 1073741824.0;
    if (g < 10.0) snprintf(out, out_sz, "%.1fG", g);
    else if (g < 1000.0) snprintf(out, out_sz, "%.0fG", g);
    else snprintf(out, out_sz, "%.0fT", g / 1024.0);
}

// Combined GPU memory (all GPUs) for share bars.
bool total_vram(const TelemetrySnapshot& s, uint64_t& total, uint64_t& used, bool& used_valid) {
    total = 0;
    used = 0;
    used_valid = s.gpu_count > 0;
    for (uint8_t i = 0; i < s.gpu_count && i < MAX_GPUS; ++i) {
        if (s.gpus[i].mem_total_bytes.valid) total += s.gpus[i].mem_total_bytes.value;
        if (s.gpus[i].mem_used_bytes.valid) used += s.gpus[i].mem_used_bytes.value;
        else used_valid = false;
    }
    return total > 0;
}

// 0 calm, 1 uneasy, 2 critical, -1 unknown.
int gpu_load_level(const GpuEntry* g, const NullableFloat& legacy_temp) {
    bool any = false;
    int level = 0;
    NullableFloat temp = g ? g->temp_c : legacy_temp;
    if (temp.valid) {
        any = true;
        if (temp.value >= 85.0f) level = 2;
        else if (temp.value >= 70.0f) level = 1;
    }
    if (g) {
        if (g->util_pct.valid) {
            any = true;
            if (g->util_pct.value >= 90.0f) level = 2;
            else if (g->util_pct.value >= 75.0f && level < 1) level = 1;
        }
        NullableFloat m = gpu_mem_pct(*g);
        if (m.valid) {
            any = true;
            if (m.value >= 95.0f) level = 2;
            else if (m.value >= 85.0f && level < 1) level = 1;
        }
    }
    return any ? level : -1;
}

void draw_arc_points(DisplayHAL& hal, int cx, int cy, int r, float a0, float a1, uint16_t col) {
    if (r <= 0) return;
    const float step = 0.8f / static_cast<float>(r);
    for (float a = a0; a <= a1; a += step) {
        hal.draw_pixel(cx + static_cast<int>(lroundf(cosf(a) * r)), cy + static_cast<int>(lroundf(sinf(a) * r)), col);
    }
}

}  // namespace

uint16_t saber_color_for(float pct, FactionTheme faction, bool alt_blade) {
    if (pct >= 90.0f) return C_SABER_RED;
    if (pct >= 75.0f) return C_WARN;
    if (faction == THEME_IMPERIAL) return C_SABER_RED;
    return alt_blade ? C_SABER_GRN : C_SABER_BLUE;
}

const char* force_status_line(FactionTheme faction, int level) {
    const bool sith = (faction == THEME_IMPERIAL);
    switch (level) {
        case 0: return sith ? "THE EMPIRE IS WATCHING" : "THE FORCE IS CALM";
        case 1: return sith ? "THE EMPIRE GROWS UNEASY" : "DISTURBANCE IN THE FORCE";
        case 2: return sith ? "REACTOR OVERLOAD" : "IT'S A TRAP!";
        default: return sith ? "SENSORS ARE BLIND" : "THE FORCE IS CLOUDED";
    }
}

void draw_lightsaber_bar(DisplayHAL& hal, int x, int y, int len, int h, float fill_frac,
                         uint16_t blade, uint32_t now_ms, float ignite) {
    if (len < 16 || h < 4) return;
    // Hilt: pommel, grip ridges, activation button, bright emitter shroud.
    const int hilt_w = 13;
    hal.fill_rect(x, y + 1, hilt_w, h - 2, C_HILT);
    hal.draw_vline(x, y + 2, h - 4, C_HILT_DK);
    for (int gx = x + 3; gx <= x + 7; gx += 2) hal.draw_vline(gx, y + 2, h - 4, C_HILT_DK);
    hal.draw_pixel(x + 9, y + 1, C_CRIT);
    hal.draw_pixel(x + 9, y + 2, C_CRIT);
    hal.fill_rect(x + hilt_w - 2, y, 2, h, C_HILT_LT);

    const int bx = x + hilt_w;
    const int bmax = len - hilt_w;
    const int mid = y + h / 2;
    // Unlit scale track so the full length stays readable.
    hal.draw_hline(bx, mid, bmax, C_TRACK);
    const int bl = static_cast<int>(lroundf(static_cast<float>(bmax) * clamp01(fill_frac) * clamp01(ignite)));
    if (bl <= 0) return;

    const uint8_t ph = flicker_phase(now_ms, x);
    const uint16_t core = blend565(C_WHITE, blade, 215);
    const uint16_t glow = blend565(blade, C_CARD_BG, ph == 0 ? 210 : 150);
    const uint16_t faint = blend565(blade, C_CARD_BG, 70);
    const float half = static_cast<float>(h) / 2.0f;
    for (int r = 0; r < h; ++r) {
        const float d = fabsf(static_cast<float>(r) + 0.5f - half) / half;  // 0 centre .. ~1 edge
        uint16_t col;
        if (d < 0.25f) col = core;
        else if (d < 0.6f) col = blade;
        else if (d < 0.85f) col = glow;
        else {
            if (ph == 3) continue;  // flicker: outermost glow drops out briefly
            col = faint;
        }
        const int tip_cut = static_cast<int>(d * d * 3.0f);  // rounded tip
        const int row_len = bl - tip_cut;
        if (row_len > 0) hal.draw_hline(bx, y + r, row_len, col);
    }
}

void draw_lightsaber_vbar(DisplayHAL& hal, int x, int y_top, int len, int w, float fill_frac,
                          uint16_t blade, uint32_t now_ms, float ignite) {
    if (len < 16 || w < 3) return;
    const int hilt_h = 12;
    const int hy = y_top + len - hilt_h;
    hal.fill_rect(x, hy, w, hilt_h, C_HILT);
    for (int gy = hy + 4; gy < hy + hilt_h - 1; gy += 2) hal.draw_hline(x, gy, w, C_HILT_DK);
    hal.fill_rect(x - 1 < 0 ? 0 : x - 1, hy, w + 2, 2, C_HILT_LT);
    const int bmax = len - hilt_h;
    const int mid = x + w / 2;
    hal.draw_vline(mid, y_top, bmax, C_TRACK);
    const int bl = static_cast<int>(lroundf(static_cast<float>(bmax) * clamp01(fill_frac) * clamp01(ignite)));
    if (bl <= 0) return;
    const uint8_t ph = flicker_phase(now_ms, x + 7);
    const uint16_t core = blend565(C_WHITE, blade, 215);
    const uint16_t glow = blend565(blade, C_SPACE_BG, ph == 0 ? 210 : 140);
    for (int c = 0; c < w; ++c) {
        const bool centre = (c == w / 2);
        const bool edge = (c == 0 || c == w - 1);
        const uint16_t col = centre ? core : (edge ? glow : blade);
        const int cut = edge ? 2 : (centre ? 0 : 1);
        if (bl - cut > 0) hal.draw_vline(x + c, hy - (bl - cut), bl - cut, col);
    }
}

void draw_line_chart(DisplayHAL& hal, int x, int y, int w, int h, const MetricHistory& hist,
                     const float* series, float vmax, uint16_t color) {
    if (w < 4 || h < 4 || vmax <= 0.0f || hist.count < 1) return;
    const uint16_t glow = blend565(color, C_CARD_BG, 90);
    const int n = hist.count;
    bool have_prev = false;
    int px = 0, py = 0;
    for (int i = 0; i < n; ++i) {
        const float v = history_at(hist, series, static_cast<uint8_t>(i));
        const int slot = static_cast<int>(HISTORY_LEN) - n + i;
        const int cx = x + (slot * (w - 1)) / static_cast<int>(HISTORY_LEN - 1);
        if (isnan(v)) {
            have_prev = false;
            continue;
        }
        float f = v / vmax;
        if (f < 0.0f) f = 0.0f;
        if (f > 1.0f) f = 1.0f;
        const int cy = y + (h - 1) - static_cast<int>(lroundf(f * static_cast<float>(h - 1)));
        if (have_prev) {
            hal.draw_line(px, py + 1, cx, cy + 1, glow);
            hal.draw_line(px, py, cx, cy, color);
        } else {
            hal.draw_pixel(cx, cy, color);
        }
        have_prev = true;
        px = cx;
        py = cy;
    }
    if (have_prev) hal.fill_circle(px, py, 2, color);  // newest sample marker
}

void draw_stacked_bar(DisplayHAL& hal, int x, int y, int w, int h, const uint64_t* values,
                      const uint16_t* colors, uint8_t n, uint64_t total) {
    if (w < 4 || h < 3) return;
    hal.draw_rect(x, y, w, h, C_DIM);
    const int iw = w - 2;
    const int ih = h - 2;
    hal.fill_rect(x + 1, y + 1, iw, ih, C_TRACK);
    // Hyperspace streaks across the unlit track.
    for (int sx = x + 3; sx < x + w - 6; sx += 11) hal.draw_hline(sx, y + 1 + ((sx * 7) % (ih > 0 ? ih : 1)), 4, C_DIM);
    if (total == 0) return;
    int cursor = x + 1;
    uint64_t acc_bytes = 0;
    for (uint8_t i = 0; i < n; ++i) {
        acc_bytes += values[i];
        int end = x + 1 + static_cast<int>((static_cast<double>(acc_bytes > total ? total : acc_bytes) /
                                            static_cast<double>(total)) * iw);
        if (end > x + 1 + iw) end = x + 1 + iw;
        const int seg = end - cursor;
        if (seg > 0) {
            hal.fill_rect(cursor, y + 1, seg, ih, colors[i]);
            hal.draw_hline(cursor, y + 1 + ih / 2, seg, blend565(C_WHITE, colors[i], 150));  // glowing core
            if (seg > 2) hal.draw_vline(end - 1, y + 1, ih, C_SPACE_BG);                  // segment separator
        }
        cursor = end;
    }
}

void draw_arc_gauge(DisplayHAL& hal, int cx, int cy, int r, float value, float vmin, float vmax,
                    bool valid, uint16_t needle_color, uint32_t now_ms) {
    const float a0 = 0.75f * PI_F;   // 135 deg, lower left
    const float sweep = 1.5f * PI_F; // 270 deg, open at the bottom
    // Track.
    draw_arc_points(hal, cx, cy, r, a0, a0 + sweep, C_DIM);
    draw_arc_points(hal, cx, cy, r - 4, a0, a0 + sweep, C_TRACK);
    // Zone streaks (hyperspace dashes): calm, warm (>=70C), hot (>=85C) scale positions.
    for (int k = 0; k <= 45; ++k) {
        const float f = static_cast<float>(k) / 45.0f;
        const float a = a0 + f * sweep;
        const float t = vmin + f * (vmax - vmin);
        uint16_t zc = (t >= 85.0f) ? C_SABER_RED : ((t >= 70.0f) ? C_WARN : C_OK);
        const bool lit = valid && t <= value;
        const uint16_t col = lit ? zc : blend565(zc, C_CARD_BG, 60);
        const int r_in = r - 3;
        hal.draw_line(cx + static_cast<int>(lroundf(cosf(a) * r_in)), cy + static_cast<int>(lroundf(sinf(a) * r_in)),
                      cx + static_cast<int>(lroundf(cosf(a) * (r - 1))), cy + static_cast<int>(lroundf(sinf(a) * (r - 1))), col);
    }
    // Ticks every 20 degrees C, outside the arc.
    for (int tv = static_cast<int>(vmin); tv <= static_cast<int>(vmax); tv += 20) {
        const float f = (static_cast<float>(tv) - vmin) / (vmax - vmin);
        const float a = a0 + f * sweep;
        hal.draw_line(cx + static_cast<int>(lroundf(cosf(a) * (r + 1))), cy + static_cast<int>(lroundf(sinf(a) * (r + 1))),
                      cx + static_cast<int>(lroundf(cosf(a) * (r + 3))), cy + static_cast<int>(lroundf(sinf(a) * (r + 3))), C_MUTED);
    }
    // Saber needle from a small hilt at the centre.
    hal.fill_circle(cx, cy, 4, C_HILT);
    hal.draw_circle(cx, cy, 4, C_HILT_DK);
    hal.draw_pixel(cx, cy, C_CRIT);
    if (!valid) return;
    float f = (value - vmin) / (vmax - vmin);
    f = clamp01(f);
    const float a = a0 + f * sweep;
    const float ca = cosf(a), sa = sinf(a);
    const int x0 = cx + static_cast<int>(lroundf(ca * 5));
    const int y0 = cy + static_cast<int>(lroundf(sa * 5));
    const int x1 = cx + static_cast<int>(lroundf(ca * (r - 7)));
    const int y1 = cy + static_cast<int>(lroundf(sa * (r - 7)));
    const int ox = static_cast<int>(lroundf(-sa));
    const int oy = static_cast<int>(lroundf(ca));
    const uint8_t ph = flicker_phase(now_ms, cx);
    const uint16_t glow = blend565(needle_color, C_CARD_BG, ph == 0 ? 200 : 120);
    hal.draw_line(x0 + 2 * ox, y0 + 2 * oy, x1 + 2 * ox, y1 + 2 * oy, glow);
    hal.draw_line(x0 - 2 * ox, y0 - 2 * oy, x1 - 2 * ox, y1 - 2 * oy, glow);
    hal.draw_line(x0 + ox, y0 + oy, x1 + ox, y1 + oy, needle_color);
    hal.draw_line(x0 - ox, y0 - oy, x1 - ox, y1 - oy, needle_color);
    hal.draw_line(x0, y0, x1, y1, blend565(C_WHITE, needle_color, 220));
}

void draw_kyber_crystal(DisplayHAL& hal, int cx, int cy, bool lit, uint16_t color) {
    // 7x11 elongated diamond.
    static const int8_t half_w[11] = {0, 1, 1, 2, 3, 3, 3, 2, 1, 1, 0};
    for (int r = 0; r < 11; ++r) {
        const int hw = half_w[r];
        const int yy = cy - 5 + r;
        if (lit) {
            hal.draw_hline(cx - hw, yy, 2 * hw + 1, (r >= 3 && r <= 6) ? blend565(C_WHITE, color, 160) : color);
        } else {
            hal.draw_pixel(cx - hw, yy, C_DIM);
            hal.draw_pixel(cx + hw, yy, C_DIM);
        }
    }
    if (lit) {
        hal.draw_pixel(cx - 5, cy, blend565(color, C_CARD_BG, 110));
        hal.draw_pixel(cx + 5, cy, blend565(color, C_CARD_BG, 110));
    }
}

void draw_dome_droid(DisplayHAL& hal, int x, int y, uint16_t body, uint16_t accent) {
    // Generic 12x14 astromech-style droid: dome, eye, body panels, two legs.
    for (int r = 0; r < 5; ++r) {
        const int hw = (r == 0) ? 3 : (r == 1 ? 4 : 5);
        hal.draw_hline(x + 6 - hw, y + r, 2 * hw, body);
    }
    hal.fill_rect(x + 3, y + 2, 2, 2, C_SPACE_BG);      // eye
    hal.draw_pixel(x + 3, y + 2, accent);
    hal.draw_hline(x + 7, y + 3, 3, accent);             // dome stripe
    hal.fill_rect(x + 2, y + 5, 8, 6, C_WHITE);          // body
    hal.fill_rect(x + 4, y + 6, 4, 2, accent);           // panel
    hal.draw_hline(x + 4, y + 9, 4, C_MUTED);
    hal.fill_rect(x, y + 5, 2, 8, body);                 // legs
    hal.fill_rect(x + 10, y + 5, 2, 8, body);
    hal.draw_hline(x, y + 13, 3, C_MUTED);               // feet
    hal.draw_hline(x + 9, y + 13, 3, C_MUTED);
}

void draw_starfighter(DisplayHAL& hal, int x, int y, uint16_t color) {
    // Generic 11x8 delta fighter seen from above, nose to the right.
    hal.draw_hline(x + 2, y + 4, 8, color);              // fuselage
    hal.draw_hline(x + 3, y + 3, 6, color);
    hal.draw_pixel(x + 10, y + 4, C_WHITE);              // nose
    hal.draw_line(x + 7, y + 3, x + 3, y, color);        // upper wing
    hal.draw_line(x + 7, y + 4, x + 3, y + 7, color);    // lower wing
    hal.draw_hline(x + 2, y, 2, color);
    hal.draw_hline(x + 2, y + 7, 2, color);
    hal.draw_pixel(x + 1, y + 3, C_REBEL_ACC);           // engine glow
    hal.draw_pixel(x + 1, y + 4, C_REBEL_ACC);
    hal.draw_pixel(x, y + 4, blend565(C_REBEL_ACC, C_CARD_BG, 120));
}

void StarWarsUI::init() {
    uint32_t seed = 0x5A17BEEFUL;
    for (uint8_t i = 0; i < STAR_COUNT; ++i) {
        stars_[i].x = static_cast<int16_t>(lcg_next(seed) % 320);
        stars_[i].y = static_cast<int16_t>(lcg_next(seed) % 280);
        stars_[i].z = static_cast<uint8_t>((i % 3) + 1);
    }
    radar_angle_ = 0.0f;
    sweep_wipe_ = 1.0f;
    last_seen_page_ = 0;
    page1_entered_ms_ = 0;
    page6_entered_ms_ = 0;
    boot_ms_ = 0;
    frame_count_ = 0;
}

uint8_t StarWarsUI::active_unit_index(const MonitorRuntime& rt, uint32_t now_ms) const {
    if (rt.snapshot.unit_count == 0) return 0;
    if (rt.unit_manual_until_ms > now_ms) {
        return (rt.selected_unit_idx < rt.snapshot.unit_count) ? rt.selected_unit_idx : 0;
    }
    uint32_t elapsed = (now_ms >= page1_entered_ms_) ? (now_ms - page1_entered_ms_) : now_ms;
    uint8_t uidx = 0;
    uint8_t step = 0;
    resolve_unit_auto_slot(rt, elapsed, uidx, step);
    return uidx;
}

uint8_t StarWarsUI::active_unit_step(const MonitorRuntime& rt, uint32_t now_ms) const {
    if (rt.snapshot.unit_count == 0) return 0;
    if (rt.unit_manual_until_ms > now_ms) {
        uint8_t uidx = (rt.selected_unit_idx < rt.snapshot.unit_count) ? rt.selected_unit_idx : 0;
        uint8_t max_s = unit_total_steps(rt.snapshot.units[uidx]);
        return (rt.selected_unit_step < max_s) ? rt.selected_unit_step : 0;
    }
    uint32_t elapsed = (now_ms >= page1_entered_ms_) ? (now_ms - page1_entered_ms_) : now_ms;
    uint8_t uidx = 0;
    uint8_t step = 0;
    resolve_unit_auto_slot(rt, elapsed, uidx, step);
    return step;
}

uint8_t StarWarsUI::active_host_subpage(const MonitorRuntime& rt, uint32_t now_ms) const {
    if (rt.host_manual_until_ms > now_ms) {
        return static_cast<uint8_t>(rt.host_subpage % UI_HOST_SUBPAGES);
    }
    uint32_t elapsed = (now_ms >= page6_entered_ms_) ? (now_ms - page6_entered_ms_) : now_ms;
    return static_cast<uint8_t>((elapsed / UI_HOST_PAGE_INTERVAL_MS) % UI_HOST_SUBPAGES);
}

uint8_t StarWarsUI::active_gpu_view(const MonitorRuntime& rt, uint32_t now_ms) const {
    const uint8_t count = gpu_view_count(rt.snapshot);
    if (count == 0) return 0;
    if (rt.gpu_manual_until_ms > now_ms) {
        return static_cast<uint8_t>(rt.gpu_view % count);
    }
    uint32_t elapsed = (now_ms >= gpu_page_entered_ms_) ? (now_ms - gpu_page_entered_ms_) : now_ms;
    return static_cast<uint8_t>((elapsed / UI_GPU_PAGE_INTERVAL_MS) % count);
}

float StarWarsUI::ignite_frac(uint32_t now_ms) const {
    if (now_ms < page_changed_ms_) return 1.0f;
    const uint32_t dt = now_ms - page_changed_ms_;
    if (dt >= UI_SABER_IGNITE_MS) return 1.0f;
    // Ease-out ignition, never fully dark so a still frame keeps its reading.
    const float f = static_cast<float>(dt) / static_cast<float>(UI_SABER_IGNITE_MS);
    return 0.25f + 0.75f * (1.0f - (1.0f - f) * (1.0f - f));
}

void StarWarsUI::step_animations(const MonitorRuntime& rt, uint32_t now_ms, float dt_s) {
    if (boot_ms_ == 0) boot_ms_ = now_ms;
    if (rt.ui_page == UI_PAGE_UNITS && last_seen_page_ != UI_PAGE_UNITS) {
        page1_entered_ms_ = now_ms;
    }
    if (rt.ui_page == UI_PAGE_HOST && last_seen_page_ != UI_PAGE_HOST) {
        page6_entered_ms_ = now_ms;
    }
    if (rt.ui_page == UI_PAGE_TEMP_GPU && last_seen_page_ != UI_PAGE_TEMP_GPU) {
        gpu_page_entered_ms_ = now_ms;
    }
    if (rt.ui_page != last_seen_page_) {
        page_changed_ms_ = now_ms;
    }
    last_seen_page_ = rt.ui_page;

    if (rt.state != last_seen_state_) {
        last_seen_state_ = rt.state;
        sweep_wipe_ = 1.0f;
    }
    if (sweep_wipe_ > 0.0f) {
        sweep_wipe_ -= dt_s * 1.4f;
        if (sweep_wipe_ < 0.0f) sweep_wipe_ = 0.0f;
    }

    float warp_mult = (rt.state == STATE_SIM_REBOOT || (now_ms - boot_ms_) < 2000) ? 5.5f : 1.0f;
    for (uint8_t i = 0; i < STAR_COUNT; ++i) {
        float dx = static_cast<float>(stars_[i].z) * 28.0f * warp_mult * dt_s;
        if (dx < 1.0f) dx = 1.0f;
        stars_[i].x -= static_cast<int16_t>(dx);
        if (stars_[i].x < 0) {
            stars_[i].x = 319;
            stars_[i].y = static_cast<int16_t>((stars_[i].y + 73) % 240);
        }
    }

    radar_angle_ += dt_s * 2.3f;
    if (radar_angle_ >= 2.0f * PI_F) radar_angle_ -= 2.0f * PI_F;
    ++frame_count_;
}

void StarWarsUI::draw_emblem(DisplayHAL& hal, FactionTheme faction, int cx, int cy, int r, uint16_t fg, uint16_t accent) {
    hal.draw_circle(cx, cy, r, fg);
    if (faction == THEME_IMPERIAL) {
        hal.draw_circle(cx, cy, r / 2, accent);
        for (int k = 0; k < 6; ++k) {
            float a = k * (PI_F / 3.0f);
            int x1 = cx + static_cast<int>(cosf(a) * (r - 1));
            int y1 = cy + static_cast<int>(sinf(a) * (r - 1));
            hal.draw_line(cx, cy, x1, y1, accent);
        }
        hal.fill_circle(cx, cy, 2, C_SPACE_BG);
    } else {
        hal.draw_line(cx, cy - r + 2, cx, cy + r - 2, accent);
        hal.draw_line(cx, cy + 2, cx - r + 3, cy - r / 2, fg);
        hal.draw_line(cx, cy + 2, cx + r - 3, cy - r / 2, fg);
        hal.draw_line(cx - r / 2, cy - r / 3, cx, cy - r + 2, accent);
        hal.draw_line(cx + r / 2, cy - r / 3, cx, cy - r + 2, accent);
    }
}

void StarWarsUI::draw_page_icon(DisplayHAL& hal, UiPage page, FactionTheme faction, int x, int y, uint16_t pri, uint16_t acc) {
    // Distinct 14x14 icons inside (x..x+13, y..y+13)
    switch (page) {
        case UI_PAGE_RADAR:
            draw_emblem(hal, faction, x + 7, y + 7, 7, pri, acc);
            break;
        case UI_PAGE_UNITS:
            // Stacked service nodes with status dots
            hal.draw_rect(x + 1, y + 1, 12, 4, pri);
            hal.fill_rect(x + 3, y + 2, 2, 2, acc);
            hal.draw_rect(x + 1, y + 6, 12, 4, pri);
            hal.fill_rect(x + 3, y + 7, 2, 2, C_OK);
            hal.fill_rect(x + 1, y + 11, 12, 2, C_MUTED);
            break;
        case UI_PAGE_TEAMS:
            // Hex/shield team badge
            hal.draw_line(x + 7, y + 1, x + 13, y + 4, pri);
            hal.draw_line(x + 13, y + 4, x + 13, y + 9, pri);
            hal.draw_line(x + 13, y + 9, x + 7, y + 13, pri);
            hal.draw_line(x + 7, y + 13, x + 1, y + 9, pri);
            hal.draw_line(x + 1, y + 9, x + 1, y + 4, pri);
            hal.draw_line(x + 1, y + 4, x + 7, y + 1, pri);
            hal.fill_rect(x + 5, y + 5, 5, 4, acc);
            break;
        case UI_PAGE_TEMP_CPU:
            // CPU package with pins
            hal.draw_rect(x + 3, y + 3, 8, 8, pri);
            hal.fill_rect(x + 5, y + 5, 4, 4, acc);
            hal.draw_vline(x + 5, y + 1, 2, C_WHITE);
            hal.draw_vline(x + 8, y + 1, 2, C_WHITE);
            hal.draw_vline(x + 5, y + 11, 2, C_WHITE);
            hal.draw_vline(x + 8, y + 11, 2, C_WHITE);
            hal.draw_hline(x + 1, y + 5, 2, C_WHITE);
            hal.draw_hline(x + 1, y + 8, 2, C_WHITE);
            hal.draw_hline(x + 11, y + 5, 2, C_WHITE);
            hal.draw_hline(x + 11, y + 8, 2, C_WHITE);
            break;
        case UI_PAGE_TEMP_GPU:
            // GPU fan/vector core
            hal.draw_circle(x + 7, y + 7, 6, pri);
            hal.draw_line(x + 7, y + 2, x + 7, y + 12, acc);
            hal.draw_line(x + 2, y + 7, x + 12, y + 7, acc);
            hal.fill_circle(x + 7, y + 7, 2, C_WHITE);
            break;
        case UI_PAGE_TEMP_DIE:
            // Thermometer / MCU die sensor
            hal.draw_rect(x + 5, y + 1, 4, 9, pri);
            hal.fill_circle(x + 7, y + 11, 3, acc);
            hal.fill_rect(x + 6, y + 5, 2, 5, acc);
            hal.draw_hline(x + 10, y + 3, 3, C_WHITE);
            hal.draw_hline(x + 10, y + 6, 2, C_WHITE);
            break;
        case UI_PAGE_HOST:
        default:
            // Server/power battery icon
            hal.draw_rect(x + 1, y + 3, 11, 8, pri);
            hal.fill_rect(x + 12, y + 5, 2, 4, pri);
            hal.fill_rect(x + 3, y + 5, 4, 4, C_OK);
            hal.fill_rect(x + 8, y + 5, 2, 4, acc);
            break;
    }
}

void StarWarsUI::draw_header(
    DisplayHAL& hal,
    UiPage page,
    FactionTheme faction,
    const char* title,
    uint16_t title_col,
    uint16_t pri,
    uint16_t acc) {
    const int W = hal.width();
    hal.fill_rect(0, 0, W, 19, C_PANEL_BG);
    hal.draw_hline(0, 19, W, pri);
    draw_page_icon(hal, page, faction, 3, 2, pri, acc);
    hal.draw_text_med(21, 2, title, title_col);

    char pg[8];
    snprintf(pg, sizeof(pg), "P%u/%u", static_cast<unsigned>(page + 1), static_cast<unsigned>(NUM_UI_PAGES));
    hal.draw_text_med(W - 39, 2, pg, C_MUTED);
}

void StarWarsUI::draw_footer(DisplayHAL& hal, const char* txt, uint16_t fg_col, uint16_t border_col) {
    const int W = hal.width();
    const int H = hal.height();
    hal.draw_hline(0, H - 19, W, border_col);
    hal.fill_rect(0, H - 18, W, 18, C_PANEL_BG);
    hal.draw_text_med(4, H - 17, txt, fg_col);
}

void StarWarsUI::draw_radar(DisplayHAL& hal, const MonitorRuntime& rt, int cx, int cy, int r, uint16_t ring_c, uint16_t sweep_c) {
    hal.draw_circle(cx, cy, r, ring_c);
    hal.draw_circle(cx, cy, (r * 2) / 3, C_DIM);
    hal.draw_circle(cx, cy, r / 3, C_DIM);
    hal.draw_hline(cx - r, cy, r * 2 + 1, C_DIM);
    hal.draw_vline(cx, cy - r, r * 2 + 1, C_DIM);

    for (int t = 3; t >= 0; --t) {
        float a = radar_angle_ - static_cast<float>(t) * 0.14f;
        int sx = cx + static_cast<int>(cosf(a) * (r - 1));
        int sy = cy + static_cast<int>(sinf(a) * (r - 1));
        uint16_t col = (t == 0) ? sweep_c : (t == 1 ? ring_c : C_DIM);
        hal.draw_line(cx, cy, sx, sy, col);
    }

    for (uint8_t i = 0; i < rt.snapshot.unit_count; ++i) {
        const UnitEntry& u = rt.snapshot.units[i];
        float ang = (static_cast<float>(i) * 2.0f * PI_F / (rt.snapshot.unit_count > 0 ? rt.snapshot.unit_count : 1)) + 0.45f;
        int dist = (r * (45 + (i * 17) % 40)) / 100;
        int bx = cx + static_cast<int>(cosf(ang) * dist);
        int by = cy + static_cast<int>(sinf(ang) * dist);

        uint16_t blip_c = C_WARN;
        if (u.active_state == UNIT_FAILED) blip_c = C_CRIT;
        else if (u.active_state == UNIT_ACTIVE && u.activations_observed.valid && u.activations_observed.value == 1) blip_c = C_OK;
        else if (u.active_state == UNIT_INACTIVE || u.active_state == UNIT_NULL) blip_c = C_MUTED;

        hal.fill_circle(bx, by, 2, blip_c);
        if (u.active_state == UNIT_FAILED && ((frame_count_ / 6) % 2 == 0)) {
            hal.draw_circle(bx, by, 4, C_CRIT);
        }
    }
}

void StarWarsUI::draw_gauge(
    DisplayHAL& hal, int x, int y, int w, int h,
    const char* label, float pct, bool valid,
    FactionTheme faction, bool alt_blade, uint16_t text_c, uint32_t now_ms) {
    char buf[16];
    if (valid) {
        int ip = static_cast<int>(pct + 0.5f);
        if (ip >= 100) snprintf(buf, sizeof(buf), "%-3s100%%", label);
        else snprintf(buf, sizeof(buf), "%-3s%3d%%", label, ip);
    } else {
        snprintf(buf, sizeof(buf), "%-3s N/A", label);
    }

    hal.draw_text_med(x, y, buf, valid ? text_c : C_MUTED);
    const int bar_x = x + 66;
    const int bar_w = w - 66;
    const int bar_y = y + 2;
    if (bar_w >= 18) {
        draw_lightsaber_bar(hal, bar_x, bar_y, bar_w, h, valid ? pct / 100.0f : 0.0f,
                            saber_color_for(pct, faction, alt_blade), now_ms, ignite_frac(now_ms));
    }
}

void StarWarsUI::render_trace(DisplayHAL& hal, const MetricHistory& hist, const float* a, const float* b,
                              const char* a_label, const char* b_label, bool b_is_temp,
                              uint16_t a_col, uint16_t b_col) {
    // Legend row with latest values (y 22..38).
    char la[16], lb[16];
    const float av = hist.count ? history_at(hist, a, static_cast<uint8_t>(hist.count - 1)) : NAN;
    const float bv = hist.count ? history_at(hist, b, static_cast<uint8_t>(hist.count - 1)) : NAN;
    if (isnan(av)) snprintf(la, sizeof(la), "%s N/A", a_label);
    else snprintf(la, sizeof(la), "%s %d%%", a_label, static_cast<int>(lroundf(av)));
    if (isnan(bv)) snprintf(lb, sizeof(lb), "%s N/A", b_label);
    else if (b_is_temp) snprintf(lb, sizeof(lb), "%s %dC", b_label, static_cast<int>(lroundf(bv)));
    else snprintf(lb, sizeof(lb), "%s %d%%", b_label, static_cast<int>(lroundf(bv)));
    hal.fill_rect(4, 28, 6, 3, a_col);
    hal.draw_text_med(13, 22, la, isnan(av) ? C_MUTED : a_col);
    hal.fill_rect(124, 28, 6, 3, b_col);
    hal.draw_text_med(133, 22, lb, isnan(bv) ? C_MUTED : b_col);

    // Plot area x 32..236, y 41..105; y axis 0..100 (% and degrees C share it).
    const int px = 32, py = 41, pw = 205, ph = 65;
    hal.draw_text_med(2, 40, "100", C_MUTED);
    hal.draw_text_med(20, 89, "0", C_MUTED);
    hal.draw_vline(px - 1, py, ph, C_DIM);
    hal.draw_hline(px - 1, py + ph - 1, pw + 1, C_DIM);
    for (int q = 1; q <= 3; ++q) {
        const int gy = py + (ph - 1) - (q * (ph - 1)) / 4;
        for (int gx = px; gx < px + pw; gx += 4) hal.draw_pixel(gx, gy, C_DIM);
    }
    for (int t = 0; t < static_cast<int>(HISTORY_LEN); t += 12) {  // time ticks every 12 samples
        const int tx = px + (t * (pw - 1)) / static_cast<int>(HISTORY_LEN - 1);
        hal.draw_vline(tx, py + ph, 2, C_MUTED);
    }
    hal.draw_vline(px + pw - 1, py + ph, 2, C_MUTED);
    if (hist.count < 2) {
        hal.draw_text_med(px + 44, 64, "AWAITING DATA", C_MUTED);
        return;
    }
    draw_line_chart(hal, px, py, pw, ph, hist, b, 100.0f, b_col);
    draw_line_chart(hal, px, py, pw, ph, hist, a, 100.0f, a_col);
}

void StarWarsUI::render_team_usage(DisplayHAL& hal, const MonitorRuntime& rt, const TeamEntry& t, uint8_t tidx,
                                   uint8_t step, uint8_t total_steps, uint32_t now_ms,
                                   FactionTheme fac, uint16_t pri, uint16_t acc) {
    const bool sith = (fac == THEME_IMPERIAL);
    const uint16_t kyber = sith ? C_SABER_RED : C_SABER_GRN;
    char hdr[24];
    snprintf(hdr, sizeof(hdr), "T%u/%u %s",
             static_cast<unsigned>(tidx + 1), static_cast<unsigned>(rt.snapshot.team_count),
             step == 0 ? "USAGE" : "ACCOUNTS");
    draw_header(hal, UI_PAGE_TEAMS, fac, hdr, acc, pri, acc);

    char name_lines[2][25] = {};
    split_team_name(t.name, name_lines);
    hal.draw_text_med(4, 22, name_lines[0], C_WHITE);

    const unsigned total = t.accounts_total;
    const bool online_known = t.accounts_online.valid;
    const unsigned online = online_known ? t.accounts_online.value : 0;

    if (step == 0) {
        char on_ln[24];
        if (total == 0) {
            snprintf(on_ln, sizeof(on_ln), "NO ACCOUNTS LISTED");
        } else if (online_known) {
            snprintf(on_ln, sizeof(on_ln), "%s ONLINE %u/%u", sith ? "SITH" : "JEDI", online, total);
        } else {
            snprintf(on_ln, sizeof(on_ln), "%s ONLINE ?/%u", sith ? "SITH" : "JEDI", total);
        }
        hal.draw_text_med(4, 43, on_ln, (online_known && online > 0) ? kyber : C_MUTED);
        for (unsigned i = 0; i < total && i < MAX_TEAM_ACCOUNTS; ++i) {
            draw_kyber_crystal(hal, 160 + static_cast<int>(i) * 14, 51, online_known && i < online, kyber);
        }

        char ses[6], prc[6], use_ln[28];
        if (t.sessions.valid) snprintf(ses, sizeof(ses), "%u", static_cast<unsigned>(t.sessions.value > 999 ? 999 : t.sessions.value));
        else snprintf(ses, sizeof(ses), "?");
        if (t.gpu_procs.valid) snprintf(prc, sizeof(prc), "%u", static_cast<unsigned>(t.gpu_procs.value > 999 ? 999 : t.gpu_procs.value));
        else snprintf(prc, sizeof(prc), "?");
        snprintf(use_ln, sizeof(use_ln), "SESS:%s  GPU PROCS:%s", ses, prc);
        hal.draw_text_med(4, 64, use_ln, C_WHITE);

        uint64_t vram_total = 0, vram_used = 0;
        bool used_valid = false;
        total_vram(rt.snapshot, vram_total, vram_used, used_valid);
        char mem_ln[16];
        float frac = 0.0f;
        if (t.gpu_mem_bytes.valid) {
            char g[10];
            format_gib(t.gpu_mem_bytes.value, g, sizeof(g));
            snprintf(mem_ln, sizeof(mem_ln), "VRAM %s", g);
            if (vram_total > 0) frac = static_cast<float>(static_cast<double>(t.gpu_mem_bytes.value) / static_cast<double>(vram_total));
        } else {
            snprintf(mem_ln, sizeof(mem_ln), "VRAM N/A");
        }
        hal.draw_text_med(4, 85, mem_ln, t.gpu_mem_bytes.valid ? C_WHITE : C_MUTED);
        draw_lightsaber_bar(hal, 100, 88, 136, 10, frac, saber_color_for(frac * 100.0f, fac, true),
                            now_ms, ignite_frac(now_ms));
    } else {
        draw_dome_droid(hal, 224, 22, pri, acc);
        if (!online_known) {
            hal.draw_text_med(4, 50, "SESSIONS UNREADABLE", C_WARN);
        } else if (t.online_count == 0) {
            hal.draw_text_med(4, 50, sith ? "THE THRONE IS EMPTY" : "THE COUNCIL IS EMPTY", acc);
        } else {
            for (uint8_t i = 0; i < t.online_count && i < MAX_TEAM_ACCOUNTS; ++i) {
                const int col = i % 2;
                const int row = i / 2;
                const int bx = col ? 126 : 6;
                const int by = 43 + row * 21;
                draw_kyber_crystal(hal, bx, by + 8, true, kyber);
                char nm[12];
                snprintf(nm, sizeof(nm), "%.11s", t.online[i]);
                hal.draw_text_med(bx + 8, by, nm, C_WHITE);
            }
        }
        char cnt_ln[24];
        if (online_known) snprintf(cnt_ln, sizeof(cnt_ln), "%u OF %u ONLINE", online, total);
        else snprintf(cnt_ln, sizeof(cnt_ln), "? OF %u ONLINE", total);
        hal.draw_text_med(4, 85, cnt_ln, (online_known && online > 0) ? kyber : C_MUTED);
    }

    draw_star_ribbon(hal, hal.height() - 26, 7, hal.width(), stars_, pri, false);
    char foot[30];
    snprintf(foot, sizeof(foot), "A:VIEW  B:STEP %u/%u",
             static_cast<unsigned>(step + 1), static_cast<unsigned>(total_steps));
    draw_footer(hal, foot, C_MUTED, C_DIM);
}

void StarWarsUI::render_gpu_page(DisplayHAL& hal, const MonitorRuntime& rt, uint32_t now_ms,
                                 FactionTheme fac, uint16_t pri, uint16_t acc) {
    const TelemetrySnapshot& s = rt.snapshot;
    const int W = hal.width();
    const int H = hal.height();
    const bool is_sim = (s.profile == PROFILE_SYNTHETIC);
    const uint8_t views = gpu_view_count(s);
    const uint8_t view = active_gpu_view(rt, now_ms);
    hal.fill_rect(0, 20, W, H - 46, C_CARD_BG);

    char hdr[24];
    char foot[32];
    snprintf(foot, sizeof(foot), "A:VIEW  B:VIEW %u/%u", static_cast<unsigned>(view + 1), static_cast<unsigned>(views));
    uint16_t foot_col = C_MUTED;

    if (view == 1) {
        snprintf(hdr, sizeof(hdr), "GPU TRACE %u/%u", static_cast<unsigned>(view + 1), static_cast<unsigned>(views));
        draw_header(hal, UI_PAGE_TEMP_GPU, fac, hdr, acc, pri, acc);
        render_trace(hal, rt.history, rt.history.gpu_util, rt.history.gpu_temp, "UTL", "TMP", true,
                     fac == THEME_IMPERIAL ? C_SABER_RED : C_SABER_BLUE, C_WARN);
    } else if (view == 2) {
        snprintf(hdr, sizeof(hdr), "VRAM BY TEAM %u/%u", static_cast<unsigned>(view + 1), static_cast<unsigned>(views));
        draw_header(hal, UI_PAGE_TEMP_GPU, fac, hdr, acc, pri, acc);
        uint64_t total = 0, used = 0;
        bool used_valid = false;
        const bool have_total = total_vram(s, total, used, used_valid);

        // Entries: teams with reported GPU memory, then OTHER (unregistered + unattributed).
        uint64_t vals[MAX_TEAMS + 1];
        uint16_t cols[MAX_TEAMS + 1];
        const char* names[MAX_TEAMS + 1];
        uint8_t n = 0;
        uint64_t team_sum = 0;
        if (s.gpu_procs_visible) {
            for (uint8_t i = 0; i < s.team_count && i < MAX_TEAMS; ++i) {
                const TeamEntry& t = s.teams[i];
                if (t.usage_present && t.gpu_mem_bytes.valid && t.gpu_mem_bytes.value > 0) {
                    vals[n] = t.gpu_mem_bytes.value;
                    cols[n] = TEAM_COLORS[i % 8];
                    names[n] = t.name;
                    team_sum += t.gpu_mem_bytes.value;
                    ++n;
                }
            }
        }
        uint64_t other = s.gpu_other_mem_bytes.valid ? s.gpu_other_mem_bytes.value : 0;
        if (used_valid && used > team_sum + other) other = used - team_sum;  // unattributed use
        if (!s.gpu_procs_visible && used_valid) other = used;
        if (other > 0) {
            vals[n] = other;
            cols[n] = C_MUTED;
            names[n] = "OTHER";
            ++n;
        }
        // Sort descending (n <= 9).
        for (uint8_t i = 1; i < n; ++i) {
            for (uint8_t j = i; j > 0 && vals[j] > vals[j - 1]; --j) {
                uint64_t tv = vals[j]; vals[j] = vals[j - 1]; vals[j - 1] = tv;
                uint16_t tc = cols[j]; cols[j] = cols[j - 1]; cols[j - 1] = tc;
                const char* tn = names[j]; names[j] = names[j - 1]; names[j - 1] = tn;
            }
        }
        draw_stacked_bar(hal, 4, 23, 232, 15, vals, cols, n, have_total ? total : 0);

        if (!have_total) {
            hal.draw_text_med(4, 45, "NO VRAM DATA", C_MUTED);
            hal.draw_text_med(4, 66, "COLLECTOR: NO GPU", C_MUTED);
        } else if (!s.gpu_procs_visible) {
            char u[10], tt[10], ln[28];
            format_gib(used, u, sizeof(u));
            format_gib(total, tt, sizeof(tt));
            hal.draw_text_med(4, 45, "PER-TEAM N/A", C_WARN);
            snprintf(ln, sizeof(ln), "USED %s/%s", used_valid ? u : "?", tt);
            hal.draw_text_med(4, 66, ln, C_WHITE);
            hal.draw_text_med(4, 87, "PROCS NOT VISIBLE", C_MUTED);
        } else if (n == 0) {
            hal.draw_text_med(4, 45, "NO FIGHTERS LAUNCHED", C_MUTED);
            hal.draw_text_med(4, 66, "GPU MEMORY IDLE", C_MUTED);
        } else {
            const uint8_t per_page = 6;
            const uint8_t pages = static_cast<uint8_t>((n + per_page - 1) / per_page);
            const uint8_t first = static_cast<uint8_t>(((now_ms / 4000U) % pages) * per_page);
            for (uint8_t k = 0; k < per_page && first + k < n; ++k) {
                const uint8_t e = static_cast<uint8_t>(first + k);
                const int col = k % 2;
                const int row = k / 2;
                const int fx = col ? 123 : 3;
                const int ty = 43 + row * 21;
                draw_starfighter(hal, fx, ty + 4, cols[e]);
                char g[10], ln[16], lbl[8];
                format_gib(vals[e], g, sizeof(g));
                short_team_label(names[e], lbl, sizeof(lbl), 5);
                snprintf(ln, sizeof(ln), "%s %s", lbl, g);
                hal.draw_text_med(fx + 13, ty, ln, cols[e] == C_MUTED ? C_MUTED : C_WHITE);
            }
        }
        if (have_total && used_valid && total >= used) {
            char fr[10];
            format_gib(total - used, fr, sizeof(fr));
            snprintf(foot, sizeof(foot), "B:VIEW %u/%u  FREE %s",
                     static_cast<unsigned>(view + 1), static_cast<unsigned>(views), fr);
        }
    } else {
        // Gauges for one GPU: view 0 -> GPU 0, view >= 3 -> GPU view-2.
        const uint8_t gi = (view == 0) ? 0 : static_cast<uint8_t>(view - 2);
        const GpuEntry* g = (gi < s.gpu_count) ? &s.gpus[gi] : nullptr;
        NullableFloat temp = g ? g->temp_c : (s.temperatures.present ? s.temperatures.gpu_c : NullableFloat());
        if (g && !temp.valid && gi == 0 && s.temperatures.present) temp = s.temperatures.gpu_c;

        if (!g && !temp.valid) {
            snprintf(hdr, sizeof(hdr), "GPU N/A %u/%u", static_cast<unsigned>(view + 1), static_cast<unsigned>(views));
            draw_header(hal, UI_PAGE_TEMP_GPU, fac, hdr, acc, pri, acc);
            hal.draw_text_emph(6, 28, "NO GPU REPORTED", C_MUTED);
            hal.draw_text_med(6, 60, "COLLECTOR: NO GPU", C_WHITE);
            hal.draw_text_med(6, 82, "CHECK NVIDIA-SMI", C_MUTED);
            foot_col = C_MUTED;
        } else {
            const char* nm = (g && g->name[0]) ? g->name : "GPU";
            snprintf(hdr, sizeof(hdr), "G%u/%u %s%.*s",
                     static_cast<unsigned>(gi + 1), static_cast<unsigned>(s.gpu_count > 0 ? s.gpu_count : 1),
                     is_sim ? "SIM " : "", is_sim ? 9 : 13, nm);
            draw_header(hal, UI_PAGE_TEMP_GPU, fac, hdr, acc, pri, acc);

            const int level = gpu_load_level(g, temp);
            const uint16_t needle = (temp.valid && temp.value >= 85.0f) ? C_SABER_RED
                                    : ((temp.valid && temp.value >= 70.0f) ? C_WARN
                                       : (fac == THEME_IMPERIAL ? C_SABER_RED : C_SABER_BLUE));
            draw_arc_gauge(hal, 46, 58, 33, temp.valid ? temp.value : 0.0f, 20.0f, 100.0f, temp.valid, needle, now_ms);
            char tv[8];
            if (temp.valid) snprintf(tv, sizeof(tv), "%dC", static_cast<int>(lroundf(temp.value)));
            else snprintf(tv, sizeof(tv), "N/A");
            const int tw = (static_cast<int>(strlen(tv)) - 1) * FONT_EMPH_PITCH + FONT_EMPH_W;
            const int tx = 46 - tw / 2;
            hal.fill_rect(tx - 2, 77, tw + 4, 19, C_CARD_BG);
            uint16_t tcol = C_MUTED;
            if (temp.valid) tcol = (temp.value >= 85.0f) ? C_CRIT : ((temp.value >= 70.0f) ? C_WARN : C_OK);
            hal.draw_text_emph(tx, 78, tv, tcol);

            const int gx = 94;
            const int gw = W - gx - 4;
            const bool util_ok = g && g->util_pct.valid;
            const NullableFloat mem = g ? gpu_mem_pct(*g) : NullableFloat();
            draw_gauge(hal, gx, 23, gw, 10, "UTL", util_ok ? g->util_pct.value : 0.0f, util_ok, fac, false, C_WHITE, now_ms);
            draw_gauge(hal, gx, 44, gw, 10, "VRM", mem.valid ? mem.value : 0.0f, mem.valid, fac, true, C_WHITE, now_ms);

            char vr[24];
            if (g && g->mem_used_bytes.valid && g->mem_total_bytes.valid) {
                char u[10], tt[10];
                format_gib(g->mem_used_bytes.value, u, sizeof(u));
                format_gib(g->mem_total_bytes.value, tt, sizeof(tt));
                snprintf(vr, sizeof(vr), "MEM %s/%s", u, tt);
            } else {
                snprintf(vr, sizeof(vr), "MEM N/A");
            }
            hal.draw_text_med(gx, 65, vr, (g && g->mem_used_bytes.valid) ? pri : C_MUTED);

            char pw[24];
            if (g && g->power_w.valid && g->power_limit_w.valid) {
                snprintf(pw, sizeof(pw), "PWR %d/%dW", static_cast<int>(lroundf(g->power_w.value)),
                         static_cast<int>(lroundf(g->power_limit_w.value)));
            } else if (g && g->power_w.valid) {
                snprintf(pw, sizeof(pw), "PWR %dW", static_cast<int>(lroundf(g->power_w.value)));
            } else {
                snprintf(pw, sizeof(pw), "PWR N/A");
            }
            hal.draw_text_med(gx, 86, pw, (g && g->power_w.valid) ? C_WHITE : C_MUTED);

            snprintf(foot, sizeof(foot), "%s", force_status_line(fac, level));
            foot_col = (level == 2) ? C_CRIT : ((level == 1) ? C_WARN : (level < 0 ? C_MUTED : acc));
        }
    }

    draw_star_ribbon(hal, H - 26, 7, W, stars_, pri, false);
    draw_footer(hal, foot, foot_col, C_DIM);
}

void StarWarsUI::render_oled(DisplayHAL& hal, const MonitorRuntime& rt, uint32_t now_ms) {
    hal.begin_strip(0, 0);
    for (uint8_t i = 0; i < 16; ++i) {
        hal.draw_pixel(stars_[i].x % 128, stars_[i].y % 64, 1);
    }
    char hdr[24];
    snprintf(hdr, sizeof(hdr), "LOUGH %s", short_state_tag(rt.state));
    hdr[21] = '\0';
    hal.draw_text(2, 2, hdr, 1, 1);
    hal.draw_hline(0, 11, 128, 1);
    draw_radar(hal, rt, 22, 37, 18, 1, 1);

    char l1[24], l2[24], l3[24];
    if (rt.snapshot.cpu.busy_pct.valid) snprintf(l1, sizeof(l1), "CPU:%3d%%", static_cast<int>(rt.disp_cpu + 0.5f));
    else snprintf(l1, sizeof(l1), "CPU: N/A");
    if (rt.summary.active_units_pct.valid) {
        snprintf(l2, sizeof(l2), "ACT:%u/%u", rt.summary.confirmed_active_units, rt.summary.registered_units);
    } else {
        snprintf(l2, sizeof(l2), "ACT:UNK/%u", rt.summary.registered_units);
    }

    if (rt.snapshot.profile == PROFILE_SYNTHETIC) {
        snprintf(l3, sizeof(l3), "DEMO/SYNTH");
    } else {
        char src_s[16];
        format_src_tag(rt, now_ms, src_s, sizeof(src_s));
        snprintf(l3, sizeof(l3), "S:%s", src_s);
    }

    hal.draw_text(48, 16, l1, 1, 1);
    hal.draw_text(48, 28, l2, 1, 1);
    hal.draw_text(48, 40, l3, 1, 1);
    if (rt.snapshot.gpu_count > 0) {
        char l4[24];
        const GpuEntry& g = rt.snapshot.gpus[0];
        char u[6], t[6];
        if (g.util_pct.valid) snprintf(u, sizeof(u), "%d%%", static_cast<int>(lroundf(g.util_pct.value)));
        else snprintf(u, sizeof(u), "N/A");
        if (g.temp_c.valid) snprintf(t, sizeof(t), "%dC", static_cast<int>(lroundf(g.temp_c.value)));
        else snprintf(t, sizeof(t), "N/A");
        snprintf(l4, sizeof(l4), "GPU:%s %s", u, t);
        hal.draw_text(48, 52, l4, 1, 1);
    } else {
        hal.draw_text(48, 52, rt.snapshot.host, 1, 1);
    }
}

void StarWarsUI::render_tft(DisplayHAL& hal, const MonitorRuntime& rt, uint32_t now_ms) {
    const int W = hal.width();
    const int H = hal.height();
    const FactionTheme fac = effective_faction(rt);
    const uint16_t pri = (fac == THEME_IMPERIAL) ? C_IMP_PRI : C_REBEL_PRI;
    const uint16_t acc = (fac == THEME_IMPERIAL) ? C_IMP_ACC : C_REBEL_ACC;
    const uint16_t st_col = state_accent_color(rt.state);
    const bool is_boot = (now_ms >= boot_ms_) && ((now_ms - boot_ms_) < 2000);
    const bool is_hyperspace = (rt.state == STATE_SIM_REBOOT) || is_boot;
    const bool is_sim_config = (rt.state == STATE_SIM_CONFIG);
    const UiPage page = (rt.ui_page < NUM_UI_PAGES) ? static_cast<UiPage>(rt.ui_page) : UI_PAGE_RADAR;

    const int strips = hal.strip_count();
    for (int s = 0; s < strips; ++s) {
        hal.begin_strip(s, C_SPACE_BG);

        if (is_hyperspace) {
            for (uint8_t i = 0; i < STAR_COUNT; ++i) {
                int sx = stars_[i].x % W;
                int sy = 20 + (stars_[i].y % (H - 39));
                uint16_t scol = stars_[i].z == 3 ? C_WHITE : (stars_[i].z == 2 ? pri : C_MUTED);
                int len = 6 * stars_[i].z;
                if (sx + len > W) len = W - sx;
                if (len > 0) hal.draw_hline(sx, sy, len, scol);
            }
            draw_header(hal, page, fac,
                        rt.state == STATE_SIM_REBOOT ? "SIM REBOOT" : "STICKS3 BOOT",
                        acc, pri, acc);

            hal.fill_rect(8, 27, W - 16, 76, C_PANEL_BG);
            hal.draw_rect(8, 27, W - 16, 76, acc);
            const char* headline = (rt.state == STATE_SIM_REBOOT) ? "HYPERDRIVE REBOOT" : "STICKS3 READY";
            int hx = (W - static_cast<int>(strlen(headline)) * FONT_EMPH_PITCH) / 2;
            if (hx < 14) hx = 14;
            hal.draw_text_emph(hx, 35, headline, acc);
            hal.draw_text_med(16, 60,
                              rt.state == STATE_SIM_REBOOT ? "SIMULATED LOCAL ONLY" : "OFFLINE DEMO ONLINE",
                              C_WHITE);
            hal.draw_text_med(16, 80,
                              rt.state == STATE_SIM_REBOOT ? "LAB HOSTS UNTOUCHED" : "A:VIEW  B:ACT/PROF",
                              C_MUTED);
            draw_star_ribbon(hal, H - 26, 7, W, stars_, pri, true);
            draw_footer(hal,
                        rt.state == STATE_SIM_REBOOT ? "SIMULATED LOCAL ONLY" : "LOUGH LAB MONITOR v1.0",
                        acc, C_DIM);
        } else if (is_sim_config) {
            draw_header(hal, page, fac, "SIM CONFIG", C_WARN, pri, acc);
            hal.fill_rect(0, 20, W, H - 46, C_SPACE_BG);
            hal.fill_rect(8, 27, W - 16, 76, C_PANEL_BG);
            hal.draw_rect(8, 27, W - 16, 76, C_WARN);
            hal.draw_text_emph(60, 35, "SIM CONFIG", C_WARN);
            hal.draw_text_med(16, 60, "LOCAL RELOAD TEST", C_WHITE);
            hal.draw_text_med(16, 80, "LAB HOSTS UNTOUCHED", C_MUTED);
            draw_star_ribbon(hal, H - 26, 7, W, stars_, pri, false);
            draw_footer(hal, "SIMULATED LOCAL ONLY", C_WARN, C_DIM);
        } else if (page == UI_PAGE_RADAR) {
            char hdr[24];
            snprintf(hdr, sizeof(hdr), "RADAR %s", short_state_tag(rt.state));
            draw_header(hal, UI_PAGE_RADAR, fac, hdr, st_col, pri, acc);

            // Left pane: Radar graphics + subtle stars kept strictly inside left pane (x < 86)
            hal.fill_rect(0, 20, W, H - 46, C_SPACE_BG);
            for (uint8_t i = 0; i < 12; ++i) {
                int sx = stars_[i].x % 86;
                int sy = 22 + (stars_[i].y % (H - 50));
                hal.draw_pixel(sx, sy, stars_[i].z == 3 ? C_MUTED : C_DIM);
            }
            const int radar_r = 37;
            const int rcx = 44;
            const int rcy = 64;
            draw_radar(hal, rt, rcx, rcy, radar_r, pri, acc);
            // Compact vertical saber for GPU 0 utilisation between radar and data pane (graphics only).
            if (rt.snapshot.gpu_count > 0 && rt.snapshot.gpus[0].util_pct.valid) {
                const float u = rt.snapshot.gpus[0].util_pct.value;
                draw_lightsaber_vbar(hal, 83, 24, 82, 5, u / 100.0f, saber_color_for(u, fac, false),
                                     now_ms, ignite_frac(now_ms));
            }

            // Right pane: solid high-contrast telemetry or offline/error card
            hal.fill_rect(90, 20, W - 90, H - 46, C_CARD_BG);
            hal.draw_vline(89, 20, H - 46, C_DIM);

            const bool no_live_yet = (rt.active_profile >= 0) && !rt.snapshot.from_network;
            if (no_live_yet) {
                const char* status_ttl = "AWAITING SYNC";
                if (rt.state == STATE_WIFI_CONNECTING) status_ttl = "WIFI CONNECTING";
                else if (rt.state == STATE_WIFI_FAILED) status_ttl = "WIFI FAILED";
                else if (rt.state == STATE_SYNCING) status_ttl = "SYNCING HTTPS";
                else if (rt.state == STATE_TLS_ERROR) status_ttl = "TLS VERIFY ERR";
                else if (rt.state == STATE_HTTP_ERROR) status_ttl = "HTTP FETCH ERR";
                hal.draw_text_med(94, 24, status_ttl, st_col);

                const char* detail = (rt.last_error[0] != '\0')
                                         ? rt.last_error
                                         : (rt.vault_locked ? "VAULT LOCKED" : "NO LIVE SNAPSHOT");
                char err_lines[12][26] = {};
                uint8_t ecnt = 0;
                append_word_wrapped(detail, err_lines, ecnt, 12, 16);
                const unsigned pages = (ecnt + 2U) / 3U;
                const unsigned first = pages ? ((now_ms / 4500U) % pages) * 3U : 0;
                for (unsigned row = 0; row < 3 && first + row < ecnt; ++row) {
                    hal.draw_text_med(94, 45 + 20 * row, err_lines[first + row], C_WHITE);
                }
            } else {
                const int gx = 93;
                const int gw = W - gx - 4;
                draw_gauge(hal, gx, 23, gw, 10, "CPU", rt.disp_cpu, rt.snapshot.cpu.busy_pct.valid, fac, false, C_WHITE, now_ms);
                draw_gauge(hal, gx, 44, gw, 10, "RAM", rt.disp_ram, rt.summary.ram_used_pct.valid, fac, true, C_WHITE, now_ms);
                draw_gauge(hal, gx, 65, gw, 10, "DSK", rt.disp_disk, rt.summary.disk_used_pct.valid, fac, false, C_WHITE, now_ms);

                char act_buf[16];
                if (rt.summary.registered_units == 0) {
                    snprintf(act_buf, sizeof(act_buf), "ACT 0/0");
                } else if (rt.summary.known_state_units == 0) {
                    snprintf(act_buf, sizeof(act_buf), "ACT UNK");
                } else {
                    snprintf(act_buf, sizeof(act_buf), "ACT %u/%u",
                             static_cast<unsigned>(rt.summary.confirmed_active_units),
                             static_cast<unsigned>(rt.summary.registered_units));
                }
                const int bar_x = gx + 66;
                const int bar_w = gw - 66;
                hal.draw_text_med(gx, 86, act_buf, rt.summary.active_units_pct.valid ? C_WHITE : C_MUTED);
                if (bar_w >= 18) {
                    hal.draw_rect(bar_x, 88, bar_w, 10, C_DIM);
                    if (rt.summary.active_units_pct.valid) {
                        int inner_w = bar_w - 2;
                        int fill_w = static_cast<int>((inner_w * rt.disp_health) / 100.0f);
                        if (fill_w < 0) fill_w = 0;
                        if (fill_w > inner_w) fill_w = inner_w;
                        uint16_t c = (rt.disp_health < 50.0f) ? C_CRIT : ((rt.disp_health < 99.0f) ? C_WARN : C_OK);
                        if (fill_w > 0) hal.fill_rect(bar_x + 1, 89, fill_w, 8, c);
                    }
                }
            }

            draw_star_ribbon(hal, H - 26, 7, W, stars_, pri, false);
            char foot[30];
            if (rt.state == STATE_TLS_ERROR || rt.state == STATE_HTTP_ERROR ||
                rt.state == STATE_WIFI_FAILED || rt.state == STATE_STALE_DATA) {
                snprintf(foot, sizeof(foot), "%-8s A:VIEW B:PROF", short_state_tag(rt.state));
            } else {
                snprintf(foot, sizeof(foot), "%-5s A:VIEW  B:PROF", profile_short_tag(rt));
            }
            draw_footer(hal, foot, st_col, C_DIM);
        } else if (page == UI_PAGE_UNITS) {
            hal.fill_rect(0, 20, W, H - 46, C_CARD_BG);
            if (rt.snapshot.unit_count == 0) {
                draw_header(hal, UI_PAGE_UNITS, fac, "UNITS 0/0", acc, pri, acc);
                hal.draw_text_emph(10, 26, "NO UNITS", acc);
                hal.draw_text_med(6, 54, "0 UNITS IN SNAPSHOT", C_WHITE);
                hal.draw_text_med(6, 78, "CHECK COLLECTOR / DEMO", C_MUTED);
                draw_star_ribbon(hal, H - 26, 7, W, stars_, pri, false);
                draw_footer(hal, "A:VIEW  B:NO UNITS", C_MUTED, C_DIM);
            } else {
                const uint8_t uidx = active_unit_index(rt, now_ms);
                const UnitEntry& u = rt.snapshot.units[uidx];
                const uint8_t step = active_unit_step(rt, now_ms);
                const uint8_t total_steps = unit_total_steps(u);

                char hdr[24];
                if (step == 0) {
                    snprintf(hdr, sizeof(hdr), "U%u/%u SVC [%.6s]",
                             static_cast<unsigned>(uidx + 1),
                             static_cast<unsigned>(rt.snapshot.unit_count),
                             u.id);
                } else if (step == 1) {
                    snprintf(hdr, sizeof(hdr), "U%u/%u PORTS [%.4s]",
                             static_cast<unsigned>(uidx + 1),
                             static_cast<unsigned>(rt.snapshot.unit_count),
                             u.id);
                } else {
                    snprintf(hdr, sizeof(hdr), "U%u/%u NAME %u/%u",
                             static_cast<unsigned>(uidx + 1),
                             static_cast<unsigned>(rt.snapshot.unit_count),
                             static_cast<unsigned>(step - 1),
                             static_cast<unsigned>(total_steps - 2));
                }
                draw_header(hal, UI_PAGE_UNITS, fac, hdr, acc, pri, acc);

                if (step == 0) {
                    char team_ln[32], svc_ln[32], st_ln[32], act_ln[32];
                    snprintf(team_ln, sizeof(team_ln), "TEAM: %.19s", u.team);
                    snprintf(svc_ln, sizeof(svc_ln), "SVC : %.19s", u.unit);

                    uint16_t sc = C_WARN;
                    if (u.active_state == UNIT_FAILED) sc = C_CRIT;
                    else if (u.active_state == UNIT_ACTIVE) sc = C_OK;
                    else if (u.active_state == UNIT_NULL || u.active_state == UNIT_INACTIVE) sc = C_MUTED;

                    const char* act_str = (u.active_state == UNIT_NULL) ? "unk(null)" : systemd_state_name(u.active_state);
                    snprintf(st_ln, sizeof(st_ln), "ST:%-11s OBS:%s",
                             act_str, u.activations_observed.valid ? "1" : "null");
                    if (u.latest_activation_at.valid) {
                        snprintf(act_ln, sizeof(act_ln), "ACT : %llu",
                                 static_cast<unsigned long long>(u.latest_activation_at.value));
                    } else {
                        snprintf(act_ln, sizeof(act_ln), "ACT : unknown (null)");
                    }

                    hal.draw_text_med(6, 23, team_ln, C_WHITE);
                    hal.draw_text_med(6, 44, svc_ln, pri);
                    hal.draw_text_med(6, 65, st_ln, sc);
                    hal.draw_text_med(6, 86, act_ln, u.latest_activation_at.valid ? C_WHITE : C_MUTED);
                } else if (step == 1) {
                    if (u.tcp_count == 0) {
                        char svc_ln[32];
                        snprintf(svc_ln, sizeof(svc_ln), "SVC: %.20s", u.unit);
                        hal.draw_text_med(6, 25, svc_ln, pri);
                        hal.draw_text_emph(10, 50, "NO PORTS", C_MUTED);
                        hal.draw_text_med(6, 78, "NONE DECLARED IN UNIT", C_MUTED);
                    } else {
                        for (uint8_t p = 0; p < u.tcp_count && p < MAX_TCP_PORTS; ++p) {
                            char pln[32];
                            snprintf(pln, sizeof(pln), "P%u: %-5u  %s / %s",
                                     static_cast<unsigned>(p + 1),
                                     static_cast<unsigned>(u.tcp[p].port),
                                     short_listen_tag(u.tcp[p].listen),
                                     short_attr_tag(u.tcp[p].attribution));
                            uint16_t pcol = C_MUTED;
                            if (u.tcp[p].listen == LISTEN_LISTENING) {
                                pcol = (u.tcp[p].attribution == ATTR_UNIT_MAIN_PID) ? C_OK : C_WARN;
                            } else if (u.tcp[p].listen == LISTEN_NOT_LISTENING) {
                                pcol = C_WARN;
                            }
                            hal.draw_text_med(6, 23 + static_cast<int>(p) * 21, pln, pcol);
                        }
                    }
                } else {
                    char all_lines[10][26] = {};
                    uint8_t total_lines = 0;
                    append_wrapped_prefixed("ID: ", u.id, all_lines, total_lines, 10, 25);
                    append_wrapped_prefixed("TEAM: ", u.team, all_lines, total_lines, 10, 25);
                    append_wrapped_prefixed("SVC: ", u.unit, all_lines, total_lines, 10, 25);
                    uint8_t dpage = static_cast<uint8_t>(step - 2);
                    uint8_t start_line = static_cast<uint8_t>(dpage * 4);
                    for (uint8_t r = 0; r < 4; ++r) {
                        uint8_t li = static_cast<uint8_t>(start_line + r);
                        if (li < total_lines) {
                            hal.draw_text_med(6, 23 + static_cast<int>(r) * 21, all_lines[li], C_WHITE);
                        }
                    }
                }

                draw_star_ribbon(hal, H - 26, 7, W, stars_, pri, false);
                char foot[40];
                snprintf(foot, sizeof(foot), "A:VIEW B:STEP U%u/%u %u/%u",
                         static_cast<unsigned>(uidx + 1),
                         static_cast<unsigned>(rt.snapshot.unit_count),
                         static_cast<unsigned>(step + 1),
                         static_cast<unsigned>(total_steps));
                draw_footer(hal, foot, C_MUTED, C_DIM);
            }
        } else if (page == UI_PAGE_TEAMS) {
            hal.fill_rect(0, 20, W, H - 46, C_CARD_BG);
            if (rt.snapshot.team_count == 0) {
                draw_header(hal, UI_PAGE_TEAMS, fac, "TEAMS 0/0", acc, pri, acc);
                hal.draw_text_med(6, 25, "NO TEAMS IN SNAPSHOT", C_WHITE);
                hal.draw_text_emph(10, 50, "N/A", C_MUTED);
                hal.draw_text_med(6, 78, "USE A FOR UNITS/HOST", C_MUTED);
                draw_star_ribbon(hal, H - 26, 7, W, stars_, pri, false);
                draw_footer(hal, "A:VIEW  B:NO TEAMS", C_MUTED, C_DIM);
            } else {
                uint8_t tidx = (rt.selected_team_idx < rt.snapshot.team_count) ? rt.selected_team_idx : 0;
                const TeamEntry& t = rt.snapshot.teams[tidx];
                uint8_t r_steps = team_range_steps(t);
                uint8_t total_steps = team_total_steps(t);
                uint8_t full_step = (rt.selected_team_step < total_steps) ? rt.selected_team_step : 0;
                const uint8_t usage_steps = team_usage_steps(t);
                if (full_step < usage_steps) {
                    render_team_usage(hal, rt, t, tidx, full_step, total_steps, now_ms, fac, pri, acc);
                } else {
                uint8_t step = static_cast<uint8_t>(full_step - usage_steps);
                bool is_detail = (step >= r_steps);

                char hdr[24];
                if (is_detail) {
                    snprintf(hdr, sizeof(hdr), "T%u/%u INFO",
                             static_cast<unsigned>(tidx + 1),
                             static_cast<unsigned>(rt.snapshot.team_count));
                } else {
                    snprintf(hdr, sizeof(hdr), "T%u/%u R%u/%u",
                             static_cast<unsigned>(tidx + 1),
                             static_cast<unsigned>(rt.snapshot.team_count),
                             static_cast<unsigned>(step + 1),
                             static_cast<unsigned>(r_steps));
                }
                draw_header(hal, UI_PAGE_TEAMS, fac, hdr, acc, pri, acc);

                char name_lines[2][25] = {};
                split_team_name(t.name, name_lines);
                const bool two_line_name = (name_lines[1][0] != '\0');

                char blk_ln[28];
                snprintf(blk_ln, sizeof(blk_ln), "BLK %u-%u %s",
                         static_cast<unsigned>(t.port_first),
                         static_cast<unsigned>(t.port_last),
                         short_vis_tag(t.tcp_visibility));

                if (!is_detail) {
                    hal.draw_text_med(4, 22, name_lines[0], C_WHITE);
                    if (two_line_name) {
                        hal.draw_text_med(4, 39, name_lines[1], C_WHITE);
                    } else {
                        hal.draw_text_med(4, 42, blk_ln, pri);
                    }

                    char val_ln[24];
                    uint16_t vcol = C_OK;
                    if (t.observed_tcp_count > 0) {
                        const TcpPortRange& r = t.observed_tcp[step];
                        if (r.first == r.last) {
                            snprintf(val_ln, sizeof(val_ln), "%u", static_cast<unsigned>(r.first));
                        } else {
                            snprintf(val_ln, sizeof(val_ln), "%u-%u",
                                     static_cast<unsigned>(r.first),
                                     static_cast<unsigned>(r.last));
                        }
                        vcol = (t.tcp_visibility == TCP_VIS_PARTIAL) ? C_WARN : C_OK;
                    } else if (t.tcp_visibility != TCP_VIS_COMPLETE) {
                        snprintf(val_ln, sizeof(val_ln), "UNKNOWN");
                        vcol = C_WARN;
                    } else {
                        snprintf(val_ln, sizeof(val_ln), "NONE");
                        vcol = C_MUTED;
                    }
                    hal.draw_text_emph(6, two_line_name ? 60 : 62, val_ln, vcol);

                    if (two_line_name) {
                        hal.draw_text_med(4, 85, blk_ln, pri);
                    } else {
                        hal.draw_text_med(4, 86, "OBS TCP (NOT OWN)", C_MUTED);
                    }
                } else {
                    char vis_ln[28];
                    snprintf(vis_ln, sizeof(vis_ln), "VIS:%s  RNG:%u",
                             short_vis_tag(t.tcp_visibility),
                             static_cast<unsigned>(t.observed_tcp_count));
                    if (two_line_name) {
                        hal.draw_text_med(4, 21, name_lines[0], C_WHITE);
                        hal.draw_text_med(4, 38, name_lines[1], C_WHITE);
                        hal.draw_text_med(4, 55, blk_ln, pri);
                        hal.draw_text_med(4, 72, vis_ln, C_WHITE);
                        hal.draw_text_med(4, 89, "OBS ONLY (NO OWN)", acc);
                    } else {
                        hal.draw_text_med(4, 23, name_lines[0], C_WHITE);
                        hal.draw_text_med(4, 44, blk_ln, pri);
                        hal.draw_text_med(4, 65, vis_ln, C_WHITE);
                        hal.draw_text_med(4, 86, "OBS ONLY (NO OWN)", acc);
                    }
                }

                draw_star_ribbon(hal, H - 26, 7, W, stars_, pri, false);
                char foot[30];
                snprintf(foot, sizeof(foot), "A:VIEW  B:STEP %u/%u",
                         static_cast<unsigned>(full_step + 1),
                         static_cast<unsigned>(total_steps));
                draw_footer(hal, foot, C_MUTED, C_DIM);
                }  // range/detail steps
            }
        } else if (page == UI_PAGE_TEMP_GPU) {
            render_gpu_page(hal, rt, now_ms, fac, pri, acc);
        } else if (page == UI_PAGE_TEMP_CPU || page == UI_PAGE_TEMP_DIE) {
            hal.fill_rect(0, 20, W, H - 46, C_CARD_BG);
            const bool is_sim = (rt.snapshot.profile == PROFILE_SYNTHETIC);
            char hdr[24];
            char lbl[28];
            char val[20];
            char cross_ln[30];
            char meta_ln[30];
            uint16_t vcol = C_OK;

            char cpu_s[10], gpu_s[10], die_s[10];
            format_short_temp(rt.snapshot.temperatures.cpu_c, cpu_s, sizeof(cpu_s));
            format_short_temp(rt.snapshot.temperatures.gpu_c, gpu_s, sizeof(gpu_s));
            format_short_temp(rt.esp_die_temp_c, die_s, sizeof(die_s));

            if (page == UI_PAGE_TEMP_CPU) {
                const bool valid = rt.snapshot.temperatures.present && rt.snapshot.temperatures.cpu_c.valid;
                const char* src_tag = valid ? (is_sim ? "SIM" : "MEAS") : "N/A";
                snprintf(hdr, sizeof(hdr), "SRV CPU %s", src_tag);
                snprintf(lbl, sizeof(lbl), "HOST CPU (%s)", valid ? (is_sim ? "SIMULATED" : "MEASURED") : "UNAVAIL");
                if (valid) {
                    float c = rt.snapshot.temperatures.cpu_c.value;
                    const char* bdg = (c >= 85.0f) ? "HOT" : ((c >= 70.0f) ? "WRM" : "OK");
                    snprintf(val, sizeof(val), "%.1f C [%s]", static_cast<double>(c), bdg);
                    vcol = (c >= 85.0f) ? C_CRIT : ((c >= 70.0f) ? C_WARN : C_OK);
                } else {
                    snprintf(val, sizeof(val), "N/A");
                    vcol = C_MUTED;
                }
                snprintf(cross_ln, sizeof(cross_ln), "GPU:%s  DIE:%s", gpu_s, die_s);
                snprintf(meta_ln, sizeof(meta_ln), "HOST: %.19s", rt.snapshot.host);
            } else {
                const bool valid = rt.esp_die_temp_supported && rt.esp_die_temp_c.valid;
                snprintf(hdr, sizeof(hdr), "MCU DIE %s", valid ? "MEAS" : "N/A");
                snprintf(lbl, sizeof(lbl), "MCU DIE NOT AMBIENT");
                if (valid) {
                    float c = rt.esp_die_temp_c.value;
                    const char* bdg = (c >= 75.0f) ? "HOT" : ((c >= 60.0f) ? "WRM" : "OK");
                    snprintf(val, sizeof(val), "%.1f C [%s]", static_cast<double>(c), bdg);
                    vcol = (c >= 75.0f) ? C_CRIT : ((c >= 60.0f) ? C_WARN : pri);
                } else {
                    snprintf(val, sizeof(val), "N/A");
                    vcol = C_MUTED;
                }
                snprintf(cross_ln, sizeof(cross_ln), "ESP32-S3 CHIP %s", valid ? "OK" : "N/A");
                snprintf(meta_ln, sizeof(meta_ln), "CPU:%s  GPU:%s", cpu_s, gpu_s);
            }

            draw_header(hal, page, fac, hdr, acc, pri, acc);
            hal.draw_text_med(6, 23, lbl, C_WHITE);
            hal.draw_text_emph(8, 45, val, vcol);
            hal.draw_text_med(6, 69, cross_ln, pri);
            hal.draw_text_med(6, 88, meta_ln, C_MUTED);

            draw_star_ribbon(hal, H - 26, 7, W, stars_, pri, false);
            char foot[30];
            snprintf(foot, sizeof(foot), "%-5s A:VIEW  B:PROF", profile_short_tag(rt));
            draw_footer(hal, foot, C_MUTED, C_DIM);
        } else {
            // Page 6: Host, M5PM1 Power & Lab Profile (2 clean subpages)
            hal.fill_rect(0, 20, W, H - 46, C_CARD_BG);
            const uint8_t sub = active_host_subpage(rt, now_ms);

            if (sub == 1) {
                draw_header(hal, UI_PAGE_HOST, fac, "HOST TRACE 2/3", acc, pri, acc);
                render_trace(hal, rt.history, rt.history.cpu_busy, rt.history.ram_pct, "CPU", "RAM", false,
                             fac == THEME_IMPERIAL ? C_SABER_RED : C_SABER_BLUE, C_SABER_GRN);
            } else if (sub == 0) {
                draw_header(hal, UI_PAGE_HOST, fac, "HOST INFO 1/3", acc, pri, acc);
                char up_s[16], ld_s[12];
                if (!rt.snapshot.uptime_s.valid) snprintf(up_s, sizeof(up_s), "UNK");
                else if (rt.snapshot.uptime_s.value < 86400) snprintf(up_s, sizeof(up_s), "%us", static_cast<unsigned>(rt.snapshot.uptime_s.value));
                else snprintf(up_s, sizeof(up_s), "%.3gd", static_cast<double>(rt.snapshot.uptime_s.value) / 86400.0);
                if (rt.snapshot.cpu.load_1m.valid) snprintf(ld_s, sizeof(ld_s), "%.4g", static_cast<double>(rt.snapshot.cpu.load_1m.value));
                else snprintf(ld_s, sizeof(ld_s), "UNK");

                char up_ln[48], age_ln[48], st_ln[48];
                snprintf(up_ln, sizeof(up_ln), "UP:%s LD:%s", up_s, ld_s);
                char src_s[14], get_s[10];
                format_src_tag(rt, now_ms, src_s, sizeof(src_s));
                format_fetch_tag(rt, now_ms, get_s, sizeof(get_s));
                snprintf(age_ln, sizeof(age_ln), "SRC:%-7s GET:%s", src_s, get_s);
                snprintf(st_ln, sizeof(st_ln), "STATE: %s", short_state_tag(rt.state));

                if (strlen(rt.snapshot.host) <= 19) {
                    char h_ln[48];
                    snprintf(h_ln, sizeof(h_ln), "HOST: %.19s", rt.snapshot.host);
                    hal.draw_text_med(6, 23, h_ln, C_WHITE);
                    hal.draw_text_med(6, 44, up_ln, C_WHITE);
                    hal.draw_text_med(6, 65, age_ln, pri);
                    hal.draw_text_med(6, 86, st_ln, st_col);
                } else {
                    char h1[26], h2[26];
                    snprintf(h1, sizeof(h1), "HOST: %.19s", rt.snapshot.host);
                    snprintf(h2, sizeof(h2), "      %.19s", rt.snapshot.host + 19);
                    hal.draw_text_med(6, 22, h1, C_WHITE);
                    hal.draw_text_med(6, 39, h2, C_WHITE);
                    hal.draw_text_med(6, 61, up_ln, C_WHITE);
                    hal.draw_text_med(6, 84, age_ln, pri);
                }
            } else {
                draw_header(hal, UI_PAGE_HOST, fac, "PWR & PROF 3/3", acc, pri, acc);
                char batt_ln[40], chg_ln[32], prof_ln[32], vlt_ln[36];
                if (rt.battery_mv >= 0 && rt.battery_pct >= 0) {
                    snprintf(batt_ln, sizeof(batt_ln), "BATT:%d%% %dmV", rt.battery_pct, rt.battery_mv);
                    snprintf(chg_ln, sizeof(chg_ln), "%s",
                             rt.battery_charging ? "M5PM1: CHARGING" : "M5PM1: ON BATTERY");
                } else {
                    snprintf(batt_ln, sizeof(batt_ln), "BATT: USB / UNK");
                    snprintf(chg_ln, sizeof(chg_ln), "M5PM1: USB / NO BATT");
                }
                snprintf(prof_ln, sizeof(prof_ln), "PROF: %s",
                         rt.active_profile < 0 ? "OFFLINE DEMO" : (rt.active_profile == 0 ? "Lab A" : "Lab B"));
                snprintf(vlt_ln, sizeof(vlt_ln), "VAULT:%-6s RBT:%lu",
                         rt.vault_locked ? "LOCKED" : "OPEN",
                         static_cast<unsigned long>(rt.sim_reboot_count));

                uint16_t bcol = (rt.battery_pct >= 0 && rt.battery_pct <= 20) ? C_CRIT : pri;
                hal.draw_text_emph(6, 23, batt_ln, bcol);
                hal.draw_text_med(6, 47, chg_ln, acc);
                hal.draw_text_med(6, 67, prof_ln, st_col);
                hal.draw_text_med(6, 87, vlt_ln, C_MUTED);
            }

            draw_star_ribbon(hal, H - 26, 7, W, stars_, pri, false);
            draw_footer(hal, "A:VIEW B:SUB  HLD:RBT", C_MUTED, C_DIM);
        }

        if (sweep_wipe_ > 0.0f) {
            // Keep tactical transition wipe strictly on the header/ribbon divider lines, never across text.
            int wx = static_cast<int>((1.0f - sweep_wipe_) * static_cast<float>(W));
            if (wx > W) wx = W;
            if (wx > 0) {
                hal.draw_hline(0, 19, wx, acc);
                hal.draw_hline(W - wx, H - 26, wx, acc);
            }
        }

        hal.flush_strip(s);
    }
}

void StarWarsUI::render_frame(DisplayHAL& hal, const MonitorRuntime& rt, uint32_t now_ms, float dt_s) {
    step_animations(rt, now_ms, dt_s);
    if (!hal.is_active()) return;

    hal.begin_frame();
    if (hal.config().variant == DISPLAY_SSD1306_I2C) {
        render_oled(hal, rt, now_ms);
    } else {
        render_tft(hal, rt, now_ms);
    }
    hal.end_frame();
}

}  // namespace llm
