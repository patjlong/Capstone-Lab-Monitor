#pragma once

#include "cred_vault.h"
#include "display_hal.h"
#include "net_sync.h"
#include "telemetry_model.h"

namespace llm {

enum SerialMode : uint8_t {
    SERIAL_MODE_ANSI = 0,
    SERIAL_MODE_PLAIN = 1,
    SERIAL_MODE_JSON = 2
};

// Prints [GPU] and [TEAMUSE] lines for the current snapshot (serial `gpu status`).
void print_gpu_status(const MonitorRuntime& rt);

class SerialHUD {
public:
    void begin();

    // Redacts secret-bearing arguments from interactive command input for safe display.
    static void redact_command_preview(const char* raw_cmd, char* out, size_t out_sz);

    // Reads incoming USB serial commands without blocking; pauses ANSI redraws while typing.
    void poll_input(
        MonitorRuntime& rt,
        RoomProfileMeta profiles[NUM_ROOM_PROFILES],
        DisplayConfig& disp_cfg,
        DisplayHAL& disp_hal,
        CredVault& vault,
        NetSync& net,
        uint32_t& active_gen,
        bool& sync_requested,
        uint32_t now_ms);

    // Renders animated Star Wars USB serial dashboard (ANSI) or plain/JSON telemetry line.
    void tick_render(
        const MonitorRuntime& rt,
        const RoomProfileMeta profiles[NUM_ROOM_PROFILES],
        const DisplayConfig& disp_cfg,
        const DisplayHAL& disp_hal,
        const NetSync& net,
        uint32_t now_ms);

    // Exposed for direct verification / testing
    void render_plain(const MonitorRuntime& rt, const DisplayHAL& disp_hal, uint32_t now_ms);
    void render_json(const MonitorRuntime& rt, const DisplayHAL& disp_hal, uint32_t now_ms);
    void render_ansi(
        const MonitorRuntime& rt,
        const RoomProfileMeta profiles[NUM_ROOM_PROFILES],
        const DisplayConfig& disp_cfg,
        const DisplayHAL& disp_hal,
        const NetSync& net,
        uint32_t now_ms);

    SerialMode mode() const { return mode_; }

private:
    SerialMode mode_ = SERIAL_MODE_ANSI;
    char cmd_buf_[320] = {0};
    size_t cmd_len_ = 0;
    bool cmd_overflow_ = false;
    bool first_ansi_ = true;
    uint32_t last_render_ms_ = 0;
    uint32_t pause_redraw_until_ms_ = 0;
    uint32_t anim_tick_ = 0;
    MonitorState last_plain_state_ = STATE_OFFLINE_DEMO;

    // Multi-line CA PEM ingestion state
    bool reading_pem_ = false;
    bool pem_overflow_ = false;
    uint8_t pem_profile_ = 0;
    char pem_buf_[2500] = {0};
    size_t pem_len_ = 0;

    void handle_command(
        const char* line,
        MonitorRuntime& rt,
        RoomProfileMeta profiles[NUM_ROOM_PROFILES],
        DisplayConfig& disp_cfg,
        DisplayHAL& disp_hal,
        CredVault& vault,
        NetSync& net,
        uint32_t& active_gen,
        bool& sync_requested,
        uint32_t now_ms);

    void print_help();
    void print_profiles(const RoomProfileMeta profiles[NUM_ROOM_PROFILES], int8_t active, const CredVault& vault);
};

}  // namespace llm
