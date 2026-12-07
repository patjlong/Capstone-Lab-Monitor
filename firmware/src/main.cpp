#include <Arduino.h>

#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
#include <M5Unified.h>
#endif

#if defined(ESP32) && !defined(UNIT_TEST_HOST)
#include <driver/temp_sensor.h>
#include <math.h>
#endif

#include "cred_vault.h"
#include "display_hal.h"
#include "net_sync.h"
#include "serial_hud.h"
#include "starwars_ui.h"
#include "telemetry_model.h"

using namespace llm;

namespace {

MonitorRuntime g_rt;
RoomProfileMeta g_profiles[NUM_ROOM_PROFILES];
DisplayConfig g_disp_cfg;
DisplayHAL g_disp_hal;
CredVault g_vault;
NetSync g_net;
StarWarsUI g_ui;
SerialHUD g_hud;
FetchResult g_completed_res;

uint32_t g_active_gen = 1;
bool g_sync_requested = false;
uint32_t g_last_frame_ms = 0;
#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
uint32_t g_last_pwr_ms = 0;
#endif
#if defined(ESP32) && !defined(UNIT_TEST_HOST)
bool g_tsens_ready = false;
uint32_t g_last_temp_ms = 0;

void init_esp_die_temp_sensor() {
    temp_sensor_config_t cfg = TSENS_CONFIG_DEFAULT();
    if (temp_sensor_set_config(cfg) == ESP_OK && temp_sensor_start() == ESP_OK) {
        g_tsens_ready = true;
    } else {
        g_tsens_ready = false;
    }
    g_rt.esp_die_temp_supported = g_tsens_ready;
    g_rt.esp_die_temp_c = {false, 0.0f};
}

void sample_esp_die_temp(uint32_t now_ms) {
    if (!g_tsens_ready) {
        g_rt.esp_die_temp_supported = false;
        g_rt.esp_die_temp_c = {false, 0.0f};
        return;
    }
    if (g_last_temp_ms != 0 && (now_ms - g_last_temp_ms) < 1000UL) {
        return;
    }
    g_last_temp_ms = now_ms;
    float die_c = 0.0f;
    // TSENS_DAC_L2 valid measurement window is -10..80 C; reject out-of-range or ESP_ERR_INVALID_STATE.
    if (temp_sensor_read_celsius(&die_c) == ESP_OK && isfinite(die_c) && die_c >= -10.0f && die_c <= 80.0f) {
        g_rt.esp_die_temp_supported = true;
        g_rt.esp_die_temp_c = {true, die_c};
    } else {
        g_rt.esp_die_temp_c = {false, 0.0f};
    }
}
#endif

void handle_sticks3_buttons(uint32_t now_ms) {
#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
    M5.update();
    if (M5.getBoard() != m5::board_t::board_M5StickS3) {
        return;
    }

    if (M5.BtnA.wasClicked()) {
        g_rt.ui_page = static_cast<uint8_t>((g_rt.ui_page + 1) % NUM_UI_PAGES);
        g_rt.unit_manual_until_ms = 0;
        g_rt.host_manual_until_ms = 0;
    }
    if (M5.BtnA.wasHold()) {
        g_rt.theme = static_cast<FactionTheme>((static_cast<uint8_t>(g_rt.theme) + 1) % 3);
        g_vault.save_theme(g_rt.theme);
    }

    if (M5.BtnB.wasClicked()) {
        if (g_rt.ui_page == UI_PAGE_TEAMS) {
            // Manual team & observed-range stepping on Team View; selection stays stable until user acts.
            step_team_view(g_rt);
        } else if (g_rt.ui_page == UI_PAGE_UNITS) {
            // Manual unit / port / detail subpage stepping on Units View.
            step_unit_view(g_rt, now_ms);
        } else if (g_rt.ui_page == UI_PAGE_HOST) {
            // Manual Host / history chart / power subpages on Host View.
            step_host_view(g_rt, now_ms);
        } else if (g_rt.ui_page == UI_PAGE_TEMP_GPU) {
            // GPU gauges -> history chart -> VRAM-by-team diagram -> extra GPUs.
            step_gpu_view(g_rt, now_ms);
        } else {
            // On Radar & Temperature views, short B switches between configured live labs
            // (Lab A <-> Lab B). The offline demo is only reachable when no live lab is
            // configured, or explicitly via the serial 'demo' command.
            auto live_ready = [](int cand) {
                const bool has_psk = g_profiles[cand].has_psk || g_profiles[cand].ram_psk;
                return g_profiles[cand].ssid[0] != '\0' && has_psk &&
                       g_profiles[cand].endpoint_url[0] != '\0' && !g_rt.vault_locked;
            };
            int8_t next_p = -1;
            for (int step = 1; step <= 3; ++step) {
                int cand = ((g_rt.active_profile + 1 + step) % 3) - 1;  // cycles -1, 0, 1
                if (cand >= 0 && live_ready(cand)) {
                    next_p = static_cast<int8_t>(cand);
                    break;
                }
            }
            if (next_p == g_rt.active_profile && next_p >= 0) {
                g_sync_requested = true;
            } else {
                ++g_active_gen;
                g_net.cancel_stale(g_active_gen);
                g_rt.active_profile = next_p;
                reset_live_capture_state(g_rt);
                g_vault.save_active_profile(g_rt.active_profile);
                if (g_rt.active_profile < 0) {
                    g_net.disconnect();
                }
            }
        }
    }
    if (M5.BtnB.wasHold()) {
        ++g_rt.sim_reboot_count;
        g_rt.sim_kind = STATE_SIM_REBOOT;
        g_rt.sim_until_ms = now_ms + 3000UL;
    }

    if (now_ms - g_last_pwr_ms >= 1000UL) {
        g_last_pwr_ms = now_ms;
        g_rt.battery_pct = M5.Power.getBatteryLevel();
        g_rt.battery_mv = M5.Power.getBatteryVoltage();
        g_rt.battery_charging = (M5.Power.isCharging() == m5::Power_Class::is_charging_t::is_charging);
    }
#else
    (void)now_ms;
#endif
}

}  // namespace

void setup() {
#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
    auto cfg = M5.config();
    cfg.clear_display = true;
    cfg.output_power = true;
    M5.begin(cfg);
#endif

    Serial.begin(115200);
    delay(250);

    g_vault.begin();
    g_net.begin();
    g_ui.init();
    g_hud.begin();

    g_vault.load_profiles(g_profiles, g_rt.active_profile);
    g_vault.load_display_config(g_disp_cfg);
    g_vault.load_theme(g_rt.theme);

    if (g_vault.has_pin() && !g_vault.is_unlocked()) {
        g_rt.vault_locked = true;
        g_rt.active_profile = -1;
    }

    g_disp_hal.begin(g_disp_cfg);

#if defined(ESP32) && !defined(UNIT_TEST_HOST)
    init_esp_die_temp_sensor();
#endif

    if (g_rt.active_profile >= 0 && g_rt.active_profile < NUM_ROOM_PROFILES) {
        // Saved live profile: boot straight into it with no demo/example data on screen.
        reset_live_capture_state(g_rt);
        g_rt.state = STATE_WIFI_CONNECTING;
    } else {
        populate_offline_demo_snapshot(g_rt.snapshot, 0, g_rt.sim_reboot_count);
        g_rt.summary = summarize_snapshot(g_rt.snapshot);
        g_rt.state = STATE_OFFLINE_DEMO;
    }
    g_last_frame_ms = millis();
}

void loop() {
    uint32_t now_ms = millis();
    float dt_s = static_cast<float>(now_ms - g_last_frame_ms) / 1000.0f;
    if (dt_s < 0.001f) dt_s = 0.001f;
    if (dt_s > 0.25f) dt_s = 0.25f;
    g_last_frame_ms = now_ms;

    handle_sticks3_buttons(now_ms);
#if defined(ESP32) && !defined(UNIT_TEST_HOST)
    sample_esp_die_temp(now_ms);
#endif
    g_hud.poll_input(g_rt, g_profiles, g_disp_cfg, g_disp_hal, g_vault, g_net, g_active_gen, g_sync_requested, now_ms);

    // Harvest any completed background fetch result without blocking or cross-profile contamination.
    if (g_net.take_completed_result(g_completed_res)) {
        apply_fetch_result(g_rt, g_completed_res, g_active_gen, now_ms);
    }

    bool wifi_ok = false;
    uint16_t stale_warn_s = 60;
    const bool sync_in_flight = g_net.is_fetch_in_flight();

    if (g_rt.active_profile >= 0 && g_rt.active_profile < NUM_ROOM_PROFILES) {
        const RoomProfileMeta& active = g_profiles[g_rt.active_profile];
        stale_warn_s = active.stale_warn_s;
        wifi_ok = g_net.ensure_wifi(active, g_vault, g_rt, now_ms);

        bool interval_due = (g_rt.last_sync_attempt_ms == 0) ||
                            ((now_ms - g_rt.last_sync_attempt_ms) >= (static_cast<uint32_t>(active.poll_interval_s) * 1000UL));
        if (wifi_ok && !sync_in_flight && (g_sync_requested || interval_due) && now_ms >= g_rt.sim_until_ms) {
            g_sync_requested = false;
            g_net.start_fetch(g_active_gen, active, g_vault, g_rt, now_ms);
        }
    } else {
        static uint32_t last_demo_s = 0xFFFFFFFFUL;
        uint32_t up_s = now_ms / 1000UL;
        if (up_s != last_demo_s) {
            last_demo_s = up_s;
            populate_offline_demo_snapshot(g_rt.snapshot, up_s, g_rt.sim_reboot_count);
            g_rt.summary = summarize_snapshot(g_rt.snapshot);
            history_record(g_rt.history, g_rt.snapshot);
        }
    }

    MonitorState next_state = evaluate_monitor_state(
        g_rt,
        now_ms,
        wifi_ok,
        g_net.is_fetch_in_flight(),
        g_rt.snapshot.from_network,
        stale_warn_s);

    if (next_state != g_rt.state) {
        g_rt.prev_state = g_rt.state;
        g_rt.state = next_state;
        g_rt.state_changed_ms = now_ms;
    }

    step_animated_gauges(g_rt, dt_s);
    g_ui.render_frame(g_disp_hal, g_rt, now_ms, dt_s);
    g_hud.tick_render(g_rt, g_profiles, g_disp_cfg, g_disp_hal, g_net, now_ms);

    delay(25);
}
