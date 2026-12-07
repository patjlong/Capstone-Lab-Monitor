#pragma once

#include "display_hal.h"
#include "telemetry_model.h"

namespace llm {

constexpr uint8_t STAR_COUNT = 36;
constexpr uint32_t UI_UNIT_PAGE_INTERVAL_MS = 2500UL;
constexpr uint32_t UI_HOST_PAGE_INTERVAL_MS = 3500UL;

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

private:
    StarPoint stars_[STAR_COUNT];
    float radar_angle_ = 0.0f;
    float sweep_wipe_ = 0.0f;
    MonitorState last_seen_state_ = STATE_OFFLINE_DEMO;
    uint8_t last_seen_page_ = 0;
    uint32_t page1_entered_ms_ = 0;
    uint32_t page6_entered_ms_ = 0;
    uint32_t boot_ms_ = 0;
    uint32_t frame_count_ = 0;

    void step_animations(const MonitorRuntime& rt, uint32_t now_ms, float dt_s);
    void draw_emblem(DisplayHAL& hal, FactionTheme faction, int cx, int cy, int r, uint16_t fg, uint16_t accent);
    void draw_page_icon(DisplayHAL& hal, UiPage page, FactionTheme faction, int x, int y, uint16_t pri, uint16_t acc);
    void draw_header(DisplayHAL& hal, UiPage page, FactionTheme faction, const char* title, uint16_t title_col, uint16_t pri, uint16_t acc);
    void draw_footer(DisplayHAL& hal, const char* txt, uint16_t fg_col, uint16_t border_col);
    void draw_radar(DisplayHAL& hal, const MonitorRuntime& rt, int cx, int cy, int r, uint16_t ring_c, uint16_t sweep_c);
    void draw_gauge(DisplayHAL& hal, int x, int y, int w, int h, const char* label, float pct, bool valid, uint16_t fill_c, uint16_t border_c, uint16_t text_c);
    void render_oled(DisplayHAL& hal, const MonitorRuntime& rt, uint32_t now_ms);
    void render_tft(DisplayHAL& hal, const MonitorRuntime& rt, uint32_t now_ms);
};

}  // namespace llm
