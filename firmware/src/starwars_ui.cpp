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

}  // namespace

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
        return static_cast<uint8_t>(rt.host_subpage % 2);
    }
    uint32_t elapsed = (now_ms >= page6_entered_ms_) ? (now_ms - page6_entered_ms_) : now_ms;
    return static_cast<uint8_t>((elapsed / UI_HOST_PAGE_INTERVAL_MS) % 2);
}

void StarWarsUI::step_animations(const MonitorRuntime& rt, uint32_t now_ms, float dt_s) {
    if (boot_ms_ == 0) boot_ms_ = now_ms;
    if (rt.ui_page == UI_PAGE_UNITS && last_seen_page_ != UI_PAGE_UNITS) {
        page1_entered_ms_ = now_ms;
    }
    if (rt.ui_page == UI_PAGE_HOST && last_seen_page_ != UI_PAGE_HOST) {
        page6_entered_ms_ = now_ms;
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
    uint16_t fill_c, uint16_t border_c, uint16_t text_c) {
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
    const int bar_h = h;
    if (bar_w >= 18) {
        hal.draw_rect(bar_x, bar_y, bar_w, bar_h, border_c);
        if (valid) {
            int inner_w = bar_w - 2;
            int fill_w = static_cast<int>((inner_w * pct) / 100.0f);
            if (fill_w < 0) fill_w = 0;
            if (fill_w > inner_w) fill_w = inner_w;
            uint16_t c = pct >= 90.0f ? C_CRIT : (pct >= 75.0f ? C_WARN : fill_c);
            if (fill_w > 0) hal.fill_rect(bar_x + 1, bar_y + 1, fill_w, bar_h - 2, c);
        }
    }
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
    hal.draw_text(48, 52, rt.snapshot.host, 1, 1);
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
                draw_gauge(hal, gx, 23, gw, 10, "CPU", rt.disp_cpu, rt.snapshot.cpu.busy_pct.valid, pri, C_DIM, C_WHITE);
                draw_gauge(hal, gx, 44, gw, 10, "RAM", rt.disp_ram, rt.summary.ram_used_pct.valid, acc, C_DIM, C_WHITE);
                draw_gauge(hal, gx, 65, gw, 10, "DSK", rt.disp_disk, rt.summary.disk_used_pct.valid, pri, C_DIM, C_WHITE);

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
                uint8_t step = (rt.selected_team_step < total_steps) ? rt.selected_team_step : 0;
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
                         static_cast<unsigned>(step + 1),
                         static_cast<unsigned>(total_steps));
                draw_footer(hal, foot, C_MUTED, C_DIM);
            }
        } else if (page == UI_PAGE_TEMP_CPU || page == UI_PAGE_TEMP_GPU || page == UI_PAGE_TEMP_DIE) {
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
            } else if (page == UI_PAGE_TEMP_GPU) {
                const bool valid = rt.snapshot.temperatures.present && rt.snapshot.temperatures.gpu_c.valid;
                const char* src_tag = valid ? (is_sim ? "SIM" : "MEAS") : "N/A";
                snprintf(hdr, sizeof(hdr), "SRV GPU %s", src_tag);
                snprintf(lbl, sizeof(lbl), "HOST GPU (%s)", valid ? (is_sim ? "SIMULATED" : "MEASURED") : "UNAVAIL");
                if (valid) {
                    float c = rt.snapshot.temperatures.gpu_c.value;
                    const char* bdg = (c >= 85.0f) ? "HOT" : ((c >= 70.0f) ? "WRM" : "OK");
                    snprintf(val, sizeof(val), "%.1f C [%s]", static_cast<double>(c), bdg);
                    vcol = (c >= 85.0f) ? C_CRIT : ((c >= 70.0f) ? C_WARN : C_OK);
                } else {
                    snprintf(val, sizeof(val), "N/A");
                    vcol = C_MUTED;
                }
                snprintf(cross_ln, sizeof(cross_ln), "CPU:%s  DIE:%s", cpu_s, die_s);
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

            if (sub == 0) {
                draw_header(hal, UI_PAGE_HOST, fac, "HOST INFO 1/2", acc, pri, acc);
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
                draw_header(hal, UI_PAGE_HOST, fac, "PWR & PROF 2/2", acc, pri, acc);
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
