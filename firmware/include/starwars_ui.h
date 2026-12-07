#pragma once

#include "display_hal.h"
#include "telemetry_model.h"

namespace llm {

constexpr uint8_t STAR_COUNT = 36;
constexpr uint32_t UI_UNIT_PAGE_INTERVAL_MS = 2500UL;
constexpr uint32_t UI_HOST_PAGE_INTERVAL_MS = 3500UL;
constexpr uint32_t UI_GPU_PAGE_INTERVAL_MS = 5000UL;
constexpr uint32_t UI_SABER_IGNITE_MS = 350UL;
constexpr uint8_t UI_HOST_SUBPAGES = 3;  // 0 info, 1 CPU/RAM trace, 2 power/profile

// Reusable drawing helpers (also used by tests). All are text-free graphics.
// Lightsaber bar: 13px metal hilt then a glowing blade ignited to fill_frac of
// the remaining length. h is the blade height (8..12 works best).
void draw_lightsaber_bar(DisplayHAL& hal, int x, int y, int len, int h, float fill_frac,
                         uint16_t blade_color, uint32_t now_ms, float ignite = 1.0f);
void draw_lightsaber_vbar(DisplayHAL& hal, int x, int y_top, int len, int w, float fill_frac,
                          uint16_t blade_color, uint32_t now_ms, float ignite = 1.0f);
// Line chart of a MetricHistory series (0..vmax on the y axis), NAN breaks the line.
void draw_line_chart(DisplayHAL& hal, int x, int y, int w, int h, const MetricHistory& hist,
                     const float* series, float vmax, uint16_t color);
// Horizontal stacked bar: values in any unit, scaled against total; the
// remainder up to total is drawn as an unlit track.
void draw_stacked_bar(DisplayHAL& hal, int x, int y, int w, int h, const uint64_t* values,
                      const uint16_t* colors, uint8_t n, uint64_t total);
// Hyperspace arc gauge (270 degree sweep, open at the bottom) with a saber needle.
void draw_arc_gauge(DisplayHAL& hal, int cx, int cy, int r, float value, float vmin, float vmax,
                    bool valid, uint16_t needle_color, uint32_t now_ms);
// Small original pixel icons.
void draw_kyber_crystal(DisplayHAL& hal, int cx, int cy, bool lit, uint16_t color);
void draw_dome_droid(DisplayHAL& hal, int x, int y, uint16_t body, uint16_t accent);
void draw_starfighter(DisplayHAL& hal, int x, int y, uint16_t color);
uint16_t saber_color_for(float pct, FactionTheme faction, bool alt_blade);
const char* force_status_line(FactionTheme faction, int level);

struct StarPoint {
    int16_t x;
    int16_t y;
    uint8_t z;  // 1 = slow far, 2 = mid, 3 = fast near
};

class StarWarsUI {
public:
    void init();
    void render_frame(DisplayHAL& hal, const MonitorRuntime& rt, uint32_t now_ms, float dt_s);

    // Deterministic animation state (exposed for unit tests / diagnostics)
    float radar_angle_rad() const { return radar_angle_; }
    uint32_t frame_counter() const { return frame_count_; }
    uint8_t active_unit_index(const MonitorRuntime& rt, uint32_t now_ms) const;
    uint8_t active_unit_step(const MonitorRuntime& rt, uint32_t now_ms) const;
    uint8_t active_host_subpage(const MonitorRuntime& rt, uint32_t now_ms) const;
    uint8_t active_gpu_view(const MonitorRuntime& rt, uint32_t now_ms) const;

private:
    StarPoint stars_[STAR_COUNT];
    float radar_angle_ = 0.0f;
    float sweep_wipe_ = 0.0f;
    MonitorState last_seen_state_ = STATE_OFFLINE_DEMO;
    uint8_t last_seen_page_ = 0;
    uint32_t page1_entered_ms_ = 0;
    uint32_t page6_entered_ms_ = 0;
    uint32_t gpu_page_entered_ms_ = 0;
    uint32_t page_changed_ms_ = 0;
    uint32_t boot_ms_ = 0;
    uint32_t frame_count_ = 0;

    void step_animations(const MonitorRuntime& rt, uint32_t now_ms, float dt_s);
    void draw_emblem(DisplayHAL& hal, FactionTheme faction, int cx, int cy, int r, uint16_t fg, uint16_t accent);
    void draw_page_icon(DisplayHAL& hal, UiPage page, FactionTheme faction, int x, int y, uint16_t pri, uint16_t acc);
    void draw_header(DisplayHAL& hal, UiPage page, FactionTheme faction, const char* title, uint16_t title_col, uint16_t pri, uint16_t acc);
    void draw_footer(DisplayHAL& hal, const char* txt, uint16_t fg_col, uint16_t border_col);
    void draw_radar(DisplayHAL& hal, const MonitorRuntime& rt, int cx, int cy, int r, uint16_t ring_c, uint16_t sweep_c);
    void draw_gauge(DisplayHAL& hal, int x, int y, int w, int h, const char* label, float pct, bool valid,
                    FactionTheme faction, bool alt_blade, uint16_t text_c, uint32_t now_ms);
    float ignite_frac(uint32_t now_ms) const;
    void render_gpu_page(DisplayHAL& hal, const MonitorRuntime& rt, uint32_t now_ms, FactionTheme fac, uint16_t pri, uint16_t acc);
    void render_team_usage(DisplayHAL& hal, const MonitorRuntime& rt, const TeamEntry& t, uint8_t tidx,
                           uint8_t step, uint8_t total_steps, uint32_t now_ms, FactionTheme fac, uint16_t pri, uint16_t acc);
    void render_trace(DisplayHAL& hal, const MetricHistory& hist, const float* a, const float* b,
                      const char* a_label, const char* b_label, bool b_is_temp, uint16_t a_col, uint16_t b_col);
    void render_oled(DisplayHAL& hal, const MonitorRuntime& rt, uint32_t now_ms);
    void render_tft(DisplayHAL& hal, const MonitorRuntime& rt, uint32_t now_ms);
};

}  // namespace llm
