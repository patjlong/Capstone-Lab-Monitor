#include <unity.h>

#include <Arduino.h>
#include <M5Unified.h>
#include <Preferences.h>
#include <SPI.h>
#include <Wire.h>

#include "cred_vault.h"
#include "display_hal.h"
#include "http_framing.h"
#include "net_sync.h"
#include "serial_hud.h"
#include "starwars_ui.h"
#include "telemetry_json.h"
#include "telemetry_model.h"

#include <stdlib.h>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

// Host mock definitions for Arduino / M5 / NetSync stubs
MockSerial Serial;
EspClass ESP;
SPIClass SPI;
TwoWire Wire;
HostM5MockState g_m5_mock;
M5UnifiedMock M5;

namespace llm {
void NetSync::begin() {}
void NetSync::disconnect() {}
void NetSync::cancel_stale(uint32_t) {}
bool NetSync::is_wifi_connected() const { return false; }
int NetSync::wifi_rssi() const { return 0; }
void NetSync::local_ip_str(char* out, size_t out_sz) const { snprintf(out, out_sz, "0.0.0.0"); }
bool NetSync::ensure_wifi(const RoomProfileMeta&, CredVault&, MonitorRuntime&, uint32_t) { return false; }
bool NetSync::is_fetch_in_flight() const { return false; }
bool NetSync::start_fetch(uint32_t, const RoomProfileMeta&, CredVault&, MonitorRuntime&, uint32_t) { return false; }
bool NetSync::take_completed_result(FetchResult&) { return false; }
bool NetSync::run_offline_stack_diag(WorkerStackDiag& out) {
    char* http_buf = new char[MAX_PAYLOAD_BYTES + 256];
    char* body_buf = new char[MAX_PAYLOAD_BYTES + 2];
    FetchResult* scratch = new FetchResult();
    bool ok = run_worker_parse_diag_on_buffers(http_buf, MAX_PAYLOAD_BYTES + 256, body_buf, MAX_PAYLOAD_BYTES + 2, *scratch, out);
    delete[] http_buf;
    delete[] body_buf;
    delete scratch;
    return ok;
}
}  // namespace llm

using namespace llm;

namespace {

std::string read_fixture(const char* sample_name, const char* fallback_path) {
    const char* env_dir = getenv("LOUGH_SAMPLES_DIR");
    if (env_dir && env_dir[0] != '\0') {
        std::string p = std::string(env_dir) + "/" + sample_name;
        std::ifstream f(p, std::ios::binary);
        if (f.good()) {
            std::ostringstream ss;
            ss << f.rdbuf();
            return ss.str();
        }
    }
    std::ifstream f(fallback_path, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

bool contains_text(const std::vector<std::string>& lines, const char* needle) {
    for (const auto& s : lines) {
        if (s.find(needle) != std::string::npos) return true;
    }
    return false;
}

class MockByteStream : public ByteStream {
public:
    MockByteStream(const std::string& data, uint32_t step_ms = 0, bool stay_connected = false)
        : data_(data), step_ms_(step_ms), stay_connected_(stay_connected) {}

    bool connected() override {
        return stay_connected_ || (pos_ < data_.size());
    }
    int available() override {
        return static_cast<int>(data_.size() - pos_);
    }
    int read_byte() override {
        if (pos_ >= data_.size()) return -1;
        return static_cast<unsigned char>(data_[pos_++]);
    }
    int read_bytes(uint8_t* dst, size_t max_len) override {
        size_t rem = data_.size() - pos_;
        size_t n = rem < max_len ? rem : max_len;
        if (n > 0) {
            memcpy(dst, data_.data() + pos_, n);
            pos_ += n;
        }
        return static_cast<int>(n);
    }
    uint32_t now_ms() override { return now_; }
    void sleep_ms(uint32_t ms) override { now_ += (step_ms_ > 0 ? step_ms_ : ms); }

private:
    std::string data_;
    size_t pos_ = 0;
    uint32_t now_ = 1000;
    uint32_t step_ms_ = 0;
    bool stay_connected_ = false;
};

}  // namespace

void setUp() {
    HostNvsStore::clear_all();
    Serial = MockSerial{};
    g_m5_mock = HostM5MockState{};
}
void tearDown() {}

// --- (1) DisplayHAL board detection, sprite failure fallback, strip bounds ---

void test_display_hal_board_mismatch_and_sprite_failure_stay_inactive() {
    DisplayConfig cfg;
    TEST_ASSERT_TRUE(DisplayHAL::load_preset_template("m5sticks3", cfg));

    // Case A: Non-StickS3 board detected -> must fail and remain inactive
    g_m5_mock.board = m5::board_t::board_unknown;
    g_m5_mock.disp_board = m5gfx::board_t::board_unknown;
    DisplayHAL hal;
    TEST_ASSERT_FALSE(hal.begin(cfg));
    TEST_ASSERT_FALSE(hal.is_active());
    TEST_ASSERT_FALSE(hal.is_sprite_ready());
    TEST_ASSERT_EQUAL_INT(0, hal.strip_count());

    // Case B: StickS3 board detected, but createSprite returns nullptr -> must remain inactive!
    g_m5_mock.board = m5::board_t::board_M5StickS3;
    g_m5_mock.disp_board = m5gfx::board_t::board_M5StickS3;
    g_m5_mock.sprite_alloc_fail = true;
    TEST_ASSERT_FALSE(hal.begin(cfg));
    TEST_ASSERT_FALSE(hal.is_active());
    TEST_ASSERT_FALSE(hal.is_sprite_ready());
    TEST_ASSERT_EQUAL_INT(0, hal.strip_count());

    // Even if drawing methods or UI are invoked while inactive, no 32400px strip write occurs and HAL stays safe
    hal.begin_frame();
    hal.begin_strip(0, 0x1234);
    hal.clear_strip(0x1234);
    hal.draw_pixel(10, 10, 0xFFFF);
    hal.fill_rect(0, 0, 240, 135, 0xFFFF);
    hal.flush_strip(0);
    hal.end_frame();
    TEST_ASSERT_EQUAL_INT(0, g_m5_mock.log.fill_sprites);
    TEST_ASSERT_EQUAL_INT(0, g_m5_mock.log.push_sprites);

    // USB Serial HUD fallback still renders cleanly while DisplayHAL is inactive
    MonitorRuntime rt;
    populate_offline_demo_snapshot(rt.snapshot, 5, 0);
    rt.summary = summarize_snapshot(rt.snapshot);
    SerialHUD hud;
    Serial.clear_output();
    hud.render_plain(rt, hal, 5000);
    TEST_ASSERT_TRUE(Serial.tx.find("disp=serial-only") != std::string::npos);

    // Case C: Valid StickS3 + sprite allocation succeeds
    g_m5_mock.sprite_alloc_fail = false;
    TEST_ASSERT_TRUE(hal.begin(cfg));
    TEST_ASSERT_TRUE(hal.is_active());
    TEST_ASSERT_TRUE(hal.is_sprite_ready());
    TEST_ASSERT_EQUAL_INT(240, hal.width());
    TEST_ASSERT_EQUAL_INT(135, hal.height());
    TEST_ASSERT_EQUAL_INT(1, hal.strip_count());
}

// --- (2) Capture age, wall clock monotonic advance, duplicate capture, future timestamps ---

void test_capture_age_unknown_without_trusted_clock_and_separates_fetch_age() {
    MonitorRuntime rt;
    rt.active_profile = 0;

    std::string mixed = read_fixture("mixed.json", "schema/telemetry.v1.sample.json");
    TelemetrySnapshot snap;
    char err[96];
    TEST_ASSERT_TRUE(parse_telemetry_json(mixed.c_str(), mixed.size(), 1000, snap, err, sizeof(err)));
    snap.profile = PROFILE_LOCAL;
    snap.captured_at = 1785589200ULL;

    TEST_ASSERT_TRUE(record_fetched_snapshot(rt, snap, 1000, err, sizeof(err)));

    // Without trusted wall clock, capture age MUST be unknown (not 0), while fetch age is valid
    CaptureAgeInfo cage = compute_capture_age(rt, 6000);
    TEST_ASSERT_FALSE(cage.valid);
    TEST_ASSERT_FALSE(cage.is_future);
    NullableU32 fage = compute_fetch_age_s(rt, 6000);
    TEST_ASSERT_TRUE(fage.valid);
    TEST_ASSERT_EQUAL_INT(5, fage.value);

    // Repeating the exact same capture at t=70s without a trusted clock cannot relabel it fresh!
    TEST_ASSERT_TRUE(record_fetched_snapshot(rt, snap, 70000, err, sizeof(err)));
    TEST_ASSERT_TRUE(rt.duplicate_capture_seen);
    fage = compute_fetch_age_s(rt, 70000);
    TEST_ASSERT_TRUE(fage.valid);
    TEST_ASSERT_EQUAL_INT(0, fage.value);  // Fetch just succeeded...
    cage = compute_capture_age(rt, 70000);
    TEST_ASSERT_FALSE(cage.valid);         // Source age still unknown...
    TEST_ASSERT_EQUAL_INT(69, cage.observed_hold_s);  // Held 69s > stale_warn_s(60)!
    TEST_ASSERT_EQUAL_INT(STATE_STALE_DATA, evaluate_monitor_state(rt, 70000, true, false, true, 60));

    // Renderer & serial output must show UNK for source age and 0s for fetch age separately
    DisplayHAL hal;
    SerialHUD hud;
    Serial.clear_output();
    hud.render_plain(rt, hal, 70000);
    TEST_ASSERT_TRUE(Serial.tx.find("src_age=UNK") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("fetch_age=0s") != std::string::npos);

    Serial.clear_output();
    hud.render_json(rt, hal, 70000);
    TEST_ASSERT_TRUE(Serial.tx.find("\"source_age_s\":null") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("\"fetch_age_s\":0") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("\"repeated_capture\":true") != std::string::npos);
}

void test_wall_clock_advances_monotonically_and_detects_future_timestamps() {
    MonitorRuntime rt;
    rt.active_profile = 0;

    std::string mixed = read_fixture("mixed.json", "schema/telemetry.v1.sample.json");
    TelemetrySnapshot snap;
    char err[96];
    TEST_ASSERT_TRUE(parse_telemetry_json(mixed.c_str(), mixed.size(), 1000, snap, err, sizeof(err)));
    snap.profile = PROFILE_LOCAL;
    snap.captured_at = 1785589200ULL;

    // Trusted clock synced at t=1000ms -> epoch 1785589210
    set_trusted_wall_clock(rt, 1785589210ULL, 1000);
    TEST_ASSERT_TRUE(record_fetched_snapshot(rt, snap, 1000, err, sizeof(err)));

    CaptureAgeInfo cage = compute_capture_age(rt, 1000);
    TEST_ASSERT_TRUE(cage.valid);
    TEST_ASSERT_EQUAL_INT(10, cage.age_s);
    TEST_ASSERT_EQUAL_INT(STATE_ONLINE_DEGRADED, evaluate_monitor_state(rt, 1000, true, false, true, 60));

    // Wall clock advances with monotonic elapsed even without new NTP sync
    cage = compute_capture_age(rt, 56000);
    TEST_ASSERT_TRUE(cage.valid);
    TEST_ASSERT_EQUAL_INT(65, cage.age_s);
    TEST_ASSERT_EQUAL_INT(STATE_STALE_DATA, evaluate_monitor_state(rt, 56000, true, false, true, 60));

    // Repeating same captured_at=1785589200 at t=56000 does NOT make it fresh!
    TEST_ASSERT_TRUE(record_fetched_snapshot(rt, snap, 56000, err, sizeof(err)));
    cage = compute_capture_age(rt, 56000);
    TEST_ASSERT_TRUE(cage.valid);
    TEST_ASSERT_EQUAL_INT(65, cage.age_s);
    TEST_ASSERT_TRUE(cage.repeated_capture);
    TEST_ASSERT_EQUAL_INT(STATE_STALE_DATA, evaluate_monitor_state(rt, 56000, true, false, true, 60));

    // Regressing captured_at is rejected
    TelemetrySnapshot older = snap;
    older.captured_at = 1785589100ULL;
    TEST_ASSERT_FALSE(record_fetched_snapshot(rt, older, 57000, err, sizeof(err)));

    // Future timestamp check (captured_at > current_wall_epoch_s)
    TelemetrySnapshot future_snap = snap;
    future_snap.captured_at = 1785589300ULL;  // +34s ahead of wall clock at 57000ms (1785589266)
    TEST_ASSERT_TRUE(record_fetched_snapshot(rt, future_snap, 57000, err, sizeof(err)));
    cage = compute_capture_age(rt, 57000);
    TEST_ASSERT_FALSE(cage.valid);
    TEST_ASSERT_TRUE(cage.is_future);
    TEST_ASSERT_EQUAL_INT(34, cage.future_skew_s);
    TEST_ASSERT_EQUAL_INT(STATE_STALE_DATA, evaluate_monitor_state(rt, 57000, true, false, true, 60));
}

// --- (3) CredVault & SerialHUD secret safety, passphrase, RAM-only mode ---

void test_vault_prevents_mac_only_nvs_and_preserves_profiles_on_pin_set_and_change() {
    CredVault vault;
    TEST_ASSERT_TRUE(vault.begin());
    TEST_ASSERT_FALSE(vault.has_pin());
    TEST_ASSERT_FALSE(vault.is_unlocked());

    RoomProfileMeta profiles[NUM_ROOM_PROFILES];
    init_default_room_profiles(profiles);
    snprintf(profiles[0].ssid, sizeof(profiles[0].ssid), "TestLabSSID_A");
    snprintf(profiles[0].endpoint_url, sizeof(profiles[0].endpoint_url), "https://collector.example.local/snap.json");
    snprintf(profiles[0].cert_sha256, sizeof(profiles[0].cert_sha256),
             "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    TEST_ASSERT_TRUE(vault.save_profile_meta(profiles[0]));

    // Before passphrase is set, storing secret goes ONLY to RAM (not NVS!)
    bool persisted = true;
    TEST_ASSERT_TRUE(vault.store_secret(0, "psk", "SharedLabSecret123", &persisted));
    TEST_ASSERT_FALSE(persisted);
    TEST_ASSERT_TRUE(vault.has_ram_secret(0, "psk"));
    TEST_ASSERT_FALSE(HostNvsStore::db()["llm_vault"].count("p0_psk") > 0);

    // Readable in RAM for current session
    char buf[128] = {0};
    TEST_ASSERT_TRUE(vault.load_secret(0, "psk", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("SharedLabSecret123", buf);
    secure_zero(buf, sizeof(buf));

    // Weak passphrases rejected
    char err[96];
    TEST_ASSERT_FALSE(vault.set_vault_pin("1234", profiles, err, sizeof(err)));
    TEST_ASSERT_FALSE(vault.set_vault_pin("aaaaaaaaaaaa", profiles, err, sizeof(err)));

    // Establish strong passphrase -> promotes RAM secret to encrypted NVS WITHOUT erasing profiles!
    TEST_ASSERT_TRUE(vault.set_vault_pin("StrongPassphrase#1", profiles, err, sizeof(err)));
    TEST_ASSERT_TRUE(vault.has_pin());
    TEST_ASSERT_TRUE(vault.is_unlocked());
    TEST_ASSERT_FALSE(vault.has_ram_secret(0, "psk"));
    TEST_ASSERT_TRUE(profiles[0].has_psk);
    TEST_ASSERT_TRUE(HostNvsStore::db()["llm_vault"].count("p0_psk") > 0);

    // Profile URL, SSID, SHA-256 must still be intact
    RoomProfileMeta reloaded[NUM_ROOM_PROFILES];
    int8_t act = -1;
    TEST_ASSERT_TRUE(vault.load_profiles(reloaded, act));
    TEST_ASSERT_EQUAL_STRING("TestLabSSID_A", reloaded[0].ssid);
    TEST_ASSERT_EQUAL_STRING("https://collector.example.local/snap.json", reloaded[0].endpoint_url);
    TEST_ASSERT_TRUE(reloaded[0].has_psk);

    // Setting PIN again while already set must fail (must use change_vault_pin)
    TEST_ASSERT_FALSE(vault.set_vault_pin("AnotherPassphrase#2", profiles, err, sizeof(err)));

    // Rotate passphrase -> preserves profiles AND re-wraps NVS secrets
    TEST_ASSERT_FALSE(vault.change_vault_pin("WrongOldPass#1", "NewStrongPass#2", err, sizeof(err)));
    TEST_ASSERT_TRUE(vault.change_vault_pin("StrongPassphrase#1", "NewStrongPass#2", err, sizeof(err)));

    vault.lock();
    TEST_ASSERT_FALSE(vault.is_unlocked());
    TEST_ASSERT_FALSE(vault.load_secret(0, "psk", buf, sizeof(buf)));
    TEST_ASSERT_FALSE(vault.unlock_with_pin("StrongPassphrase#1"));
    TEST_ASSERT_TRUE(vault.unlock_with_pin("NewStrongPass#2"));
    TEST_ASSERT_TRUE(vault.load_secret(0, "psk", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("SharedLabSecret123", buf);
    secure_zero(buf, sizeof(buf));
}

void test_serial_hud_redacts_secrets_in_preview_and_clears_buffers() {
    char out[128];
    SerialHUD::redact_command_preview("profile set-psk 0 SuperSecretPass!", out, sizeof(out));
    TEST_ASSERT_TRUE(strstr(out, "SuperSecretPass") == nullptr);
    TEST_ASSERT_EQUAL_STRING("profile set-psk 0 [REDACTED]", out);

    SerialHUD::redact_command_preview("profile set-token 1 BearerXYZ999", out, sizeof(out));
    TEST_ASSERT_TRUE(strstr(out, "BearerXYZ999") == nullptr);
    TEST_ASSERT_EQUAL_STRING("profile set-token 1 [REDACTED]", out);

    SerialHUD::redact_command_preview("vault set-pin MyLongPassphrase99", out, sizeof(out));
    TEST_ASSERT_TRUE(strstr(out, "MyLongPassphrase99") == nullptr);
    TEST_ASSERT_EQUAL_STRING("vault set-pin [REDACTED]", out);

    SerialHUD::redact_command_preview("vault change-pin OldPass12345 NewPass12345", out, sizeof(out));
    TEST_ASSERT_TRUE(strstr(out, "OldPass12345") == nullptr);
    TEST_ASSERT_TRUE(strstr(out, "NewPass12345") == nullptr);
    TEST_ASSERT_EQUAL_STRING("vault change-pin [REDACTED]", out);

    SerialHUD::redact_command_preview("vault unlock MyLongPassphrase99", out, sizeof(out));
    TEST_ASSERT_TRUE(strstr(out, "MyLongPassphrase99") == nullptr);
    TEST_ASSERT_EQUAL_STRING("vault unlock [REDACTED]", out);

    // Feed command through SerialHUD::poll_input and verify secret is never echoed and cmd preview stays clean
    CredVault vault;
    vault.begin();
    MonitorRuntime rt;
    RoomProfileMeta profiles[NUM_ROOM_PROFILES];
    init_default_room_profiles(profiles);
    DisplayConfig disp_cfg;
    DisplayHAL disp_hal;
    NetSync net;
    SerialHUD hud;
    uint32_t gen = 1;
    bool sync_req = false;

    Serial.clear_output();
    Serial.feed_input("profile set-psk 0 SecretPskValue99\n");
    hud.poll_input(rt, profiles, disp_cfg, disp_hal, vault, net, gen, sync_req, 100);
    TEST_ASSERT_TRUE(Serial.tx.find("SecretPskValue99") == std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("RAM ONLY") != std::string::npos);
}

// --- (4) Bounded HTTP framing, cross-profile rejection, strict v1 JSON parser ---

void test_http_framing_fault_paths() {
    char body[MAX_PAYLOAD_BYTES + 2];
    size_t body_len = 0;
    HttpResponseMeta meta;
    char err[96];

    // 1. Redirect 302 rejected
    {
        MockByteStream s("HTTP/1.1 302 Found\r\nLocation: https://other/x\r\nContent-Type: application/json\r\n\r\n{}");
        TEST_ASSERT_FALSE(read_bounded_http_response(s, 5000, body, sizeof(body), body_len, meta, err, sizeof(err)));
        TEST_ASSERT_TRUE(meta.is_redirect);
    }
    // 2. Chunked Transfer-Encoding rejected
    {
        MockByteStream s("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nTransfer-Encoding: chunked\r\n\r\n2\r\n{}\r\n0\r\n\r\n");
        TEST_ASSERT_FALSE(read_bounded_http_response(s, 5000, body, sizeof(body), body_len, meta, err, sizeof(err)));
    }
    // 3. Compressed Content-Encoding rejected
    {
        MockByteStream s("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Encoding: gzip\r\nContent-Length: 2\r\n\r\n{}");
        TEST_ASSERT_FALSE(read_bounded_http_response(s, 5000, body, sizeof(body), body_len, meta, err, sizeof(err)));
    }
    // 4. Truncated body vs Content-Length rejected
    {
        MockByteStream s("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 100\r\n\r\n{\"a\":1}");
        TEST_ASSERT_FALSE(read_bounded_http_response(s, 5000, body, sizeof(body), body_len, meta, err, sizeof(err)));
    }
    // 5. Duplicate Content-Length rejected
    {
        MockByteStream s("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 2\r\nContent-Length: 2\r\n\r\n{}");
        TEST_ASSERT_FALSE(read_bounded_http_response(s, 5000, body, sizeof(body), body_len, meta, err, sizeof(err)));
    }
    // 6. Oversized header line (>512B) rejected
    {
        std::string huge_hdr = "HTTP/1.1 200 OK\r\nX-Huge: " + std::string(600, 'A') + "\r\n\r\n{}";
        MockByteStream s(huge_hdr);
        TEST_ASSERT_FALSE(read_bounded_http_response(s, 5000, body, sizeof(body), body_len, meta, err, sizeof(err)));
    }
    // 7. Stalled stream hitting total deadline_ms rejected
    {
        MockByteStream s("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n", 50, true);
        TEST_ASSERT_FALSE(read_bounded_http_response(s, 1500, body, sizeof(body), body_len, meta, err, sizeof(err)));
    }
    // 8. Valid exact Content-Length response passes
    {
        std::string payload = "{\"ok\":true}";
        std::string raw = "HTTP/1.1 200 OK\r\nContent-Type: application/json; charset=utf-8\r\nContent-Length: " +
                          std::to_string(payload.size()) + "\r\n\r\n" + payload;
        MockByteStream s(raw);
        TEST_ASSERT_TRUE(read_bounded_http_response(s, 5000, body, sizeof(body), body_len, meta, err, sizeof(err)));
        TEST_ASSERT_EQUAL_INT(payload.size(), body_len);
    }
}

void test_cross_profile_and_stale_generation_late_results_rejected() {
    MonitorRuntime rt;
    rt.active_profile = 1;  // User switched to Profile 1
    uint32_t active_gen = 5;

    FetchResult late_p0;
    late_p0.request_seq = 4;  // Older generation
    late_p0.profile_id = 0;   // Wrong profile
    late_p0.ok = true;
    late_p0.snapshot.profile = PROFILE_LOCAL;
    late_p0.snapshot.captured_at = 1785589200ULL;
    TEST_ASSERT_FALSE(apply_fetch_result(rt, late_p0, active_gen, 5000));
    TEST_ASSERT_FALSE(rt.snapshot.from_network);

    // Even if profile_id matches but generation advanced (e.g., user ran demo -> back to profile 1), reject!
    FetchResult stale_gen = late_p0;
    stale_gen.profile_id = 1;
    stale_gen.request_seq = 4;
    TEST_ASSERT_FALSE(apply_fetch_result(rt, stale_gen, active_gen, 5000));

    // Matching generation and profile is accepted
    FetchResult current = stale_gen;
    current.request_seq = 5;
    TEST_ASSERT_TRUE(apply_fetch_result(rt, current, active_gen, 5000));
    TEST_ASSERT_TRUE(rt.snapshot.from_network);
}

void test_strict_v1_json_validation_and_integrated_fixtures() {
    std::string mixed = read_fixture("mixed.json", "schema/telemetry.v1.sample.json");
    std::string unavail = read_fixture("unavailable.json", "schema/telemetry.v1.unavailable.sample.json");

    TelemetrySnapshot snap;
    char err[96];
    TEST_ASSERT_TRUE(parse_telemetry_json(mixed.c_str(), mixed.size(), 1000, snap, err, sizeof(err)));
    TEST_ASSERT_EQUAL_UINT8(3, snap.unit_count);
    TEST_ASSERT_EQUAL_INT(1785587400, snap.units[0].latest_activation_at.value);

    TelemetrySnapshot usnap;
    TEST_ASSERT_TRUE(parse_telemetry_json(unavail.c_str(), unavail.size(), 1000, usnap, err, sizeof(err)));
    TEST_ASSERT_EQUAL_UINT8(3, usnap.unit_count);
    SnapshotSummary usum = summarize_snapshot(usnap);
    TEST_ASSERT_EQUAL_INT(OVERALL_DEGRADED, usum.derived_status);
    TEST_ASSERT_FALSE(usum.active_units_pct.valid);  // All UNIT_NULL -> gauge must be unavailable, not 0% or 100%!
    TEST_ASSERT_EQUAL_UINT8(3, usum.unavailable_units);
    TEST_ASSERT_EQUAL_UINT8(5, usum.unknown_ports);

    // Reject missing required key (uptime_s omitted)
    const char* missing_uptime =
        "{\"schema_version\":1,\"profile\":\"local\",\"captured_at\":1785589200,"
        "\"host\":\"H\",\"boot_at\":null,"
        "\"cpu\":{\"load_1m\":null,\"load_5m\":null,\"load_15m\":null,\"busy_pct\":null},"
        "\"ram\":{\"total_bytes\":null,\"available_bytes\":null},"
        "\"root_disk\":{\"total_bytes\":null,\"used_bytes\":null,\"available_bytes\":null},"
        "\"units\":[]}";
    TEST_ASSERT_FALSE(parse_telemetry_json(missing_uptime, strlen(missing_uptime), 1000, snap, err, sizeof(err)));

    // Reject out-of-range busy_pct (>100)
    const char* bad_cpu =
        "{\"schema_version\":1,\"profile\":\"local\",\"captured_at\":1785589200,"
        "\"host\":\"H\",\"uptime_s\":1,\"boot_at\":1,"
        "\"cpu\":{\"load_1m\":0.1,\"load_5m\":0.1,\"load_15m\":0.1,\"busy_pct\":105.0},"
        "\"ram\":{\"total_bytes\":null,\"available_bytes\":null},"
        "\"root_disk\":{\"total_bytes\":null,\"used_bytes\":null,\"available_bytes\":null},"
        "\"units\":[]}";
    TEST_ASSERT_FALSE(parse_telemetry_json(bad_cpu, strlen(bad_cpu), 1000, snap, err, sizeof(err)));

    // Reject trailing garbage after JSON object
    std::string trailing = mixed + "GARBAGE";
    TEST_ASSERT_FALSE(parse_telemetry_json(trailing.c_str(), trailing.size(), 1000, snap, err, sizeof(err)));
}

// --- (5) Renderer & SerialHUD output for unknown, all units/ports, activation ---

void test_renderer_shows_unknown_and_scrolls_all_units_and_ports() {
    DisplayConfig cfg;
    TEST_ASSERT_TRUE(DisplayHAL::load_preset_template("m5sticks3", cfg));
    g_m5_mock.board = m5::board_t::board_M5StickS3;
    g_m5_mock.disp_board = m5gfx::board_t::board_M5StickS3;
    DisplayHAL hal;
    TEST_ASSERT_TRUE(hal.begin(cfg));

    StarWarsUI ui;
    ui.init();

    // Part A: Unavailable fixture must render N/A / UNK (never 0% / 100% / IDLE / OFF)
    std::string unavail = read_fixture("unavailable.json", "schema/telemetry.v1.unavailable.sample.json");
    MonitorRuntime rt;
    rt.active_profile = 0;
    rt.ui_page = 0;
    char err[96];
    TEST_ASSERT_TRUE(parse_telemetry_json(unavail.c_str(), unavail.size(), 3000, rt.snapshot, err, sizeof(err)));
    rt.snapshot.profile = PROFILE_LOCAL;
    TEST_ASSERT_TRUE(record_fetched_snapshot(rt, rt.snapshot, 3000, err, sizeof(err)));
    rt.state = evaluate_monitor_state(rt, 3000, true, false, true, 60);
    step_animated_gauges(rt, 0.1f);

    // Step past initial 2-second boot hyperspace animation
    ui.render_frame(hal, rt, 100, 0.03f);
    g_m5_mock.log.texts.clear();
    g_m5_mock.log.text_runs.clear();
    ui.render_frame(hal, rt, 3000, 0.03f);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "CPU N/A"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "RAM N/A"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "DSK N/A"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "ACT UNK"));

    // Page 1 on unavailable unit must show unk(null), ACT : unknown (null), and UNK/UNK ports
    rt.ui_page = 1;
    g_m5_mock.log.texts.clear();
    ui.render_frame(hal, rt, 3000, 0.03f);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "unk(null)"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "OBS:null"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "ACT : unknown (null)"));

    g_m5_mock.log.texts.clear();
    ui.render_frame(hal, rt, 3000 + UI_UNIT_PAGE_INTERVAL_MS, 0.03f);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "P1: 8080   UNK / UNK"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "P2: 8443   UNK / UNK"));

    // Part B: 5 units, unit 4 has 4 TCP ports -> Page 1 scrolls to every unit and renders all 4 ports + LAST ACT
    rt.snapshot.unit_count = 5;
    snprintf(rt.snapshot.units[4].id, sizeof(rt.snapshot.units[4].id), "u5");
    snprintf(rt.snapshot.units[4].team, sizeof(rt.snapshot.units[4].team), "Team Falcon");
    snprintf(rt.snapshot.units[4].unit, sizeof(rt.snapshot.units[4].unit), "falcon.service");
    rt.snapshot.units[4].active_state = UNIT_ACTIVE;
    rt.snapshot.units[4].activations_observed = {true, 1};
    rt.snapshot.units[4].latest_activation_at = {true, 1785589000ULL};
    rt.snapshot.units[4].tcp_count = 4;
    rt.snapshot.units[4].tcp[0] = {8080, LISTEN_LISTENING, ATTR_UNIT_MAIN_PID};
    rt.snapshot.units[4].tcp[1] = {8443, LISTEN_NOT_LISTENING, ATTR_UNKNOWN};
    rt.snapshot.units[4].tcp[2] = {9000, LISTEN_LISTENING, ATTR_UNKNOWN};
    rt.snapshot.units[4].tcp[3] = {9443, LISTEN_UNKNOWN, ATTR_UNKNOWN};

    // Units 0..3 each have 2 subpages (SVC + PORTS) -> unit 4 SVC is slot 8, PORTS is slot 9 from page1_entered_ms_(3000)
    uint32_t u5_svc_time = 3000 + 8 * UI_UNIT_PAGE_INTERVAL_MS;
    g_m5_mock.log.texts.clear();
    ui.render_frame(hal, rt, u5_svc_time, 0.03f);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "U5/5 SVC [u5]"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "TEAM: Team Falcon"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "ACT : 1785589000"));

    uint32_t u5_ports_time = 3000 + 9 * UI_UNIT_PAGE_INTERVAL_MS;
    g_m5_mock.log.texts.clear();
    ui.render_frame(hal, rt, u5_ports_time, 0.03f);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "U5/5 PORTS [u5]"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "P1: 8080   LST / PID"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "P2: 8443   OFF / UNK"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "P3: 9000   LST / UNK"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "P4: 9443   UNK / UNK"));

    // SerialHUD ANSI paging also shows page 2/2 with unit 5 and all 4 ports
    SerialHUD hud;
    RoomProfileMeta profiles[NUM_ROOM_PROFILES];
    init_default_room_profiles(profiles);
    NetSync net;
    Serial.clear_output();
    hud.render_ansi(rt, profiles, cfg, hal, net, 3000);  // page 2 (3000/3000 % 2 == 1)
    TEST_ASSERT_TRUE(Serial.tx.find("UNIT REGISTRY [2/2]") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("Team Falcon") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("@1785589000") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("9443:UNK/UNK") != std::string::npos);
}

void test_default_room_profiles_have_neutral_labels_and_no_secrets() {
    RoomProfileMeta profiles[NUM_ROOM_PROFILES];
    init_default_room_profiles(profiles);
    TEST_ASSERT_EQUAL_STRING("Lab A", profiles[0].label);
    TEST_ASSERT_EQUAL_STRING("Lab B", profiles[1].label);
    TEST_ASSERT_EQUAL_STRING("", profiles[0].ssid);
    TEST_ASSERT_EQUAL_STRING("", profiles[1].ssid);
    TEST_ASSERT_FALSE(profiles[0].has_psk);
    TEST_ASSERT_FALSE(profiles[1].has_psk);
    TEST_ASSERT_EQUAL_INT(AUTH_SHARED_PSK, profiles[0].auth_mode);
}

// --- (6) Finding 1: Max synthetic 8x4 snapshot parse diagnostic & heap-backed worker buffers ---

void test_max_synthetic_worker_diag_and_stack_buffers() {
    std::vector<char> http_buf(MAX_PAYLOAD_BYTES + 256, 0);
    std::vector<char> body_buf(MAX_PAYLOAD_BYTES + 2, 0);
    FetchResult scratch;
    WorkerStackDiag diag;

    TEST_ASSERT_TRUE(run_worker_parse_diag_on_buffers(
        http_buf.data(), http_buf.size(), body_buf.data(), body_buf.size(), scratch, diag));
    TEST_ASSERT_TRUE(diag.executed);
    TEST_ASSERT_TRUE(diag.ok);
    TEST_ASSERT_EQUAL_UINT8(MAX_UNITS, diag.parsed_units);
    TEST_ASSERT_EQUAL_UINT8(MAX_UNITS * MAX_TCP_PORTS, diag.parsed_ports);
    TEST_ASSERT_TRUE(diag.payload_bytes > 0 && diag.payload_bytes <= MAX_PAYLOAD_BYTES);
    TEST_ASSERT_EQUAL_INT(PROFILE_SYNTHETIC, scratch.snapshot.profile);
    TEST_ASSERT_EQUAL_UINT8(MAX_UNITS, scratch.snapshot.unit_count);
    for (uint8_t i = 0; i < MAX_UNITS; ++i) {
        TEST_ASSERT_EQUAL_UINT8(MAX_TCP_PORTS, scratch.snapshot.units[i].tcp_count);
    }

    // Verify SerialHUD `diag stack` command runs offline without disturbing active profile/runtime
    CredVault vault;
    vault.begin();
    MonitorRuntime rt;
    rt.active_profile = -1;
    populate_offline_demo_snapshot(rt.snapshot, 10, 0);
    RoomProfileMeta profiles[NUM_ROOM_PROFILES];
    init_default_room_profiles(profiles);
    DisplayConfig disp_cfg;
    DisplayHAL disp_hal;
    NetSync net;
    SerialHUD hud;
    uint32_t gen = 1;
    bool sync_req = false;

    Serial.clear_output();
    Serial.feed_input("diag stack\n");
    hud.poll_input(rt, profiles, disp_cfg, disp_hal, vault, net, gen, sync_req, 200);
    TEST_ASSERT_TRUE(Serial.tx.find("[DIAG_STACK] ok=1") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("units=8 ports=32") != std::string::npos);
    TEST_ASSERT_EQUAL_INT(-1, rt.active_profile);
    TEST_ASSERT_FALSE(sync_req);
}

// --- (7) Finding 2: Provable finite transaction lifecycle (DNS/TCP/TLS/write/read), timeout, cancel, cleanup ---

class MockAsyncTransport : public AsyncFetchTransport {
public:
    class MockStream : public ByteStream {
    public:
        MockAsyncTransport& owner;
        std::string rx_data;
        size_t rx_pos = 0;
        explicit MockStream(MockAsyncTransport& o) : owner(o) {}
        bool connected() override { return owner.stream_hang || (rx_pos < rx_data.size()); }
        int available() override { return static_cast<int>(rx_data.size() - rx_pos); }
        int read_byte() override {
            if (rx_pos >= rx_data.size()) return -1;
            return static_cast<unsigned char>(rx_data[rx_pos++]);
        }
        int read_bytes(uint8_t* dst, size_t max_len) override {
            size_t rem = rx_data.size() - rx_pos;
            size_t n = rem < max_len ? rem : max_len;
            if (n > 0) { memcpy(dst, rx_data.data() + rx_pos, n); rx_pos += n; }
            return static_cast<int>(n);
        }
        uint32_t now_ms() override { return owner.clock_ms; }
        void sleep_ms(uint32_t ms) override { owner.clock_ms += ms; }
        bool aborted() override { return owner.is_cancelled(); }
    };

    uint32_t clock_ms = 1000;
    uint32_t dns_steps_needed = 1;
    uint32_t tcp_steps_needed = 1;
    uint32_t tls_steps_needed = 1;
    bool tls_verify_ok = true;
    uint32_t write_chunk_bytes = 4096;
    bool write_stall = false;
    bool stream_hang = false;
    uint32_t cancel_after_polls = 0;

    uint32_t poll_count = 0;
    uint32_t dns_calls = 0;
    uint32_t tcp_calls = 0;
    uint32_t tls_calls = 0;
    uint32_t verify_calls = 0;
    uint32_t write_calls = 0;
    uint32_t cleanup_calls = 0;
    std::string captured_tx;
    MockStream stream;

    MockAsyncTransport() : stream(*this) {}

    uint32_t now_ms() override { return clock_ms; }
    void sleep_ms(uint32_t ms) override { clock_ms += ms; }
    bool is_cancelled() override {
        ++poll_count;
        return (cancel_after_polls > 0 && poll_count >= cancel_after_polls);
    }
    StepStatus step_dns(const char*, char*, size_t) override {
        ++dns_calls;
        if (dns_calls < dns_steps_needed) return StepStatus::IN_PROGRESS;
        return StepStatus::DONE;
    }
    StepStatus step_tcp(uint16_t, char*, size_t) override {
        ++tcp_calls;
        if (tcp_calls < tcp_steps_needed) return StepStatus::IN_PROGRESS;
        return StepStatus::DONE;
    }
    StepStatus step_tls_handshake(const FetchRequest&, const char*, char*, size_t) override {
        ++tls_calls;
        if (tls_calls < tls_steps_needed) return StepStatus::IN_PROGRESS;
        return StepStatus::DONE;
    }
    bool verify_tls(const FetchRequest&, char* err, size_t err_len) override {
        ++verify_calls;
        if (!tls_verify_ok) {
            snprintf(err, err_len, "TLS pin mismatch");
            return false;
        }
        return true;
    }
    StepStatus step_write(const char* data, size_t len, size_t& sent_offset, char*, size_t) override {
        ++write_calls;
        if (write_stall) return StepStatus::IN_PROGRESS;
        size_t rem = len - sent_offset;
        size_t chunk = (rem < write_chunk_bytes) ? rem : write_chunk_bytes;
        captured_tx.append(data + sent_offset, chunk);
        sent_offset += chunk;
        return (sent_offset >= len) ? StepStatus::DONE : StepStatus::IN_PROGRESS;
    }
    ByteStream& response_stream() override { return stream; }
    void cleanup() override { ++cleanup_calls; }
};

void test_bounded_async_lifecycle_timeouts_cancel_and_no_stall() {
    char host[MAX_ENDPOINT_HOST_BYTES];
    char path[MAX_ENDPOINT_PATH_BYTES];
    char tx_buf[1024];
    char body_buf[MAX_PAYLOAD_BYTES + 2];

    auto make_req = []() {
        FetchRequest r;
        r.request_seq = 10;
        r.profile_id = 0;
        snprintf(r.endpoint_url, sizeof(r.endpoint_url), "https://collector.example.local/api/v1/snap.json");
        snprintf(r.cert_sha256, sizeof(r.cert_sha256), "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
        r.use_pin = true;
        r.has_token = true;
        snprintf(r.token, sizeof(r.token), "SecretTokenABC");
        return r;
    };

    // 1. Slow DNS > 10s must terminate cleanly at 10s, reclaim resources, scrub token
    {
        MockAsyncTransport tx;
        tx.dns_steps_needed = 10000;
        FetchRequest req = make_req();
        FetchResult res;
        run_bounded_fetch_lifecycle(tx, req, res, host, sizeof(host), path, sizeof(path), tx_buf, sizeof(tx_buf), body_buf, sizeof(body_buf));
        TEST_ASSERT_FALSE(res.ok);
        TEST_ASSERT_TRUE(res.tls_error);
        TEST_ASSERT_TRUE(res.completed_ms - 1000 <= TOTAL_FETCH_TIMEOUT_MS + NET_POLL_SLICE_MS);
        TEST_ASSERT_EQUAL_INT(1, tx.cleanup_calls);
        TEST_ASSERT_EQUAL_INT(0, tx.write_calls);
        TEST_ASSERT_EQUAL_STRING("", req.token);
    }

    // 2. Slow TCP connect > 10s must terminate within 10s budget & cleanup
    {
        MockAsyncTransport tx;
        tx.tcp_steps_needed = 10000;
        FetchRequest req = make_req();
        FetchResult res;
        run_bounded_fetch_lifecycle(tx, req, res, host, sizeof(host), path, sizeof(path), tx_buf, sizeof(tx_buf), body_buf, sizeof(body_buf));
        TEST_ASSERT_FALSE(res.ok);
        TEST_ASSERT_TRUE(res.completed_ms - 1000 <= TOTAL_FETCH_TIMEOUT_MS + NET_POLL_SLICE_MS);
        TEST_ASSERT_EQUAL_INT(1, tx.cleanup_calls);
        TEST_ASSERT_EQUAL_INT(0, tx.write_calls);
    }

    // 3. Slow TLS handshake > 10s must terminate within 10s budget & cleanup
    {
        MockAsyncTransport tx;
        tx.tls_steps_needed = 10000;
        FetchRequest req = make_req();
        FetchResult res;
        run_bounded_fetch_lifecycle(tx, req, res, host, sizeof(host), path, sizeof(path), tx_buf, sizeof(tx_buf), body_buf, sizeof(body_buf));
        TEST_ASSERT_FALSE(res.ok);
        TEST_ASSERT_TRUE(res.completed_ms - 1000 <= TOTAL_FETCH_TIMEOUT_MS + NET_POLL_SLICE_MS);
        TEST_ASSERT_EQUAL_INT(1, tx.cleanup_calls);
        TEST_ASSERT_EQUAL_INT(0, tx.write_calls);
    }

    // 4. Failed TLS verification must never transmit HTTP request or Bearer token
    {
        MockAsyncTransport tx;
        tx.tls_verify_ok = false;
        FetchRequest req = make_req();
        FetchResult res;
        run_bounded_fetch_lifecycle(tx, req, res, host, sizeof(host), path, sizeof(path), tx_buf, sizeof(tx_buf), body_buf, sizeof(body_buf));
        TEST_ASSERT_FALSE(res.ok);
        TEST_ASSERT_TRUE(res.tls_error);
        TEST_ASSERT_EQUAL_INT(0, tx.write_calls);
        TEST_ASSERT_EQUAL_INT(1, tx.cleanup_calls);
        TEST_ASSERT_EQUAL_STRING("", req.token);
    }

    // 5. Slow HTTP write > 10s must terminate within 10s budget & scrub tx_buf
    {
        MockAsyncTransport tx;
        tx.write_stall = true;
        FetchRequest req = make_req();
        FetchResult res;
        run_bounded_fetch_lifecycle(tx, req, res, host, sizeof(host), path, sizeof(path), tx_buf, sizeof(tx_buf), body_buf, sizeof(body_buf));
        TEST_ASSERT_FALSE(res.ok);
        TEST_ASSERT_TRUE(res.http_error);
        TEST_ASSERT_TRUE(res.completed_ms - 1000 <= TOTAL_FETCH_TIMEOUT_MS + NET_POLL_SLICE_MS);
        TEST_ASSERT_EQUAL_INT(1, tx.cleanup_calls);
        TEST_ASSERT_EQUAL_STRING("", tx_buf);
    }

    // 6. Slow HTTP read > 10s must terminate within 10s budget & cleanup
    {
        MockAsyncTransport tx;
        tx.stream_hang = true;
        tx.stream.rx_data = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 100\r\n\r\n{\"a\":1";
        FetchRequest req = make_req();
        FetchResult res;
        run_bounded_fetch_lifecycle(tx, req, res, host, sizeof(host), path, sizeof(path), tx_buf, sizeof(tx_buf), body_buf, sizeof(body_buf));
        TEST_ASSERT_FALSE(res.ok);
        TEST_ASSERT_TRUE(res.http_error);
        TEST_ASSERT_TRUE(res.completed_ms - 1000 <= TOTAL_FETCH_TIMEOUT_MS + NET_POLL_SLICE_MS);
        TEST_ASSERT_EQUAL_INT(1, tx.cleanup_calls);
    }

    // 7. Mid-flight cancel aborts immediately and subsequent sync succeeds without stalling
    {
        MockAsyncTransport tx_cancel;
        tx_cancel.dns_steps_needed = 1000;
        tx_cancel.cancel_after_polls = 3;
        FetchRequest req = make_req();
        FetchResult res;
        run_bounded_fetch_lifecycle(tx_cancel, req, res, host, sizeof(host), path, sizeof(path), tx_buf, sizeof(tx_buf), body_buf, sizeof(body_buf));
        TEST_ASSERT_FALSE(res.ok);
        TEST_ASSERT_TRUE(strstr(res.error, "cancelled") != nullptr);
        TEST_ASSERT_EQUAL_INT(1, tx_cancel.cleanup_calls);
        TEST_ASSERT_TRUE(tx_cancel.clock_ms < 1200);

        // Immediately run a valid sync using the same scratch buffers
        std::string mixed = read_fixture("mixed.json", "schema/telemetry.v1.sample.json");
        MockAsyncTransport tx_ok;
        tx_ok.stream.rx_data = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                               std::to_string(mixed.size()) + "\r\n\r\n" + mixed;
        FetchRequest req2 = make_req();
        req2.request_seq = 11;
        FetchResult res2;
        run_bounded_fetch_lifecycle(tx_ok, req2, res2, host, sizeof(host), path, sizeof(path), tx_buf, sizeof(tx_buf), body_buf, sizeof(body_buf));
        TEST_ASSERT_TRUE(res2.ok);
        TEST_ASSERT_EQUAL_INT(11, res2.request_seq);
        TEST_ASSERT_EQUAL_INT(1, tx_ok.cleanup_calls);
    }
}

// --- (8) Finding 3: Backwards clock resync must not decrease age or falsely freshen identical captured_at ---

void test_backwards_clock_resync_preserves_capture_age_and_staleness() {
    MonitorRuntime rt;
    rt.active_profile = 0;

    std::string mixed = read_fixture("mixed.json", "schema/telemetry.v1.sample.json");
    TelemetrySnapshot snap;
    char err[96];
    TEST_ASSERT_TRUE(parse_telemetry_json(mixed.c_str(), mixed.size(), 1000, snap, err, sizeof(err)));
    snap.profile = PROFILE_LOCAL;
    snap.captured_at = 1785589200ULL;

    // Wall clock is initially 50s ahead of captured_at; advance 20s -> age 70s (STALE)
    set_trusted_wall_clock(rt, 1785589250ULL, 1000);
    TEST_ASSERT_TRUE(record_fetched_snapshot(rt, snap, 1000, err, sizeof(err)));
    CaptureAgeInfo cage = compute_capture_age(rt, 21000);
    TEST_ASSERT_TRUE(cage.valid);
    TEST_ASSERT_EQUAL_INT(70, cage.age_s);
    TEST_ASSERT_EQUAL_INT(STATE_STALE_DATA, evaluate_monitor_state(rt, 21000, true, false, true, 60));

    // Backwards clock resync by -60s (wall jumps back to 1785589210, only 10s ahead of captured_at):
    // Age of identical captured_at MUST NOT decrease below 70s or become falsely fresh!
    set_trusted_wall_clock(rt, 1785589210ULL, 21000);
    cage = compute_capture_age(rt, 21000);
    TEST_ASSERT_TRUE(cage.valid);
    TEST_ASSERT_TRUE(cage.age_s >= 70);
    TEST_ASSERT_EQUAL_INT(STATE_STALE_DATA, evaluate_monitor_state(rt, 21000, true, false, true, 60));

    // Repeating identical captured_at after backwards resync still cannot make it fresh
    TEST_ASSERT_TRUE(record_fetched_snapshot(rt, snap, 22000, err, sizeof(err)));
    cage = compute_capture_age(rt, 22000);
    TEST_ASSERT_TRUE(cage.valid);
    TEST_ASSERT_TRUE(cage.age_s >= 71);
    TEST_ASSERT_TRUE(cage.repeated_capture);
    TEST_ASSERT_EQUAL_INT(STATE_STALE_DATA, evaluate_monitor_state(rt, 22000, true, false, true, 60));

    // Even if backwards clock resync puts wall 2s BEHIND captured_at, age must remain >= 71s (not future/fresh)
    set_trusted_wall_clock(rt, 1785589198ULL, 22000);
    cage = compute_capture_age(rt, 22000);
    TEST_ASSERT_TRUE(cage.valid);
    TEST_ASSERT_FALSE(cage.is_future);
    TEST_ASSERT_TRUE(cage.age_s >= 71);
    TEST_ASSERT_EQUAL_INT(STATE_STALE_DATA, evaluate_monitor_state(rt, 22000, true, false, true, 60));

    // A genuinely newer captured_at resets the floor cleanly
    TelemetrySnapshot newer = snap;
    newer.captured_at = 1785589205ULL;
    set_trusted_wall_clock(rt, 1785589215ULL, 23000);
    TEST_ASSERT_TRUE(record_fetched_snapshot(rt, newer, 23000, err, sizeof(err)));
    cage = compute_capture_age(rt, 23000);
    TEST_ASSERT_TRUE(cage.valid);
    TEST_ASSERT_EQUAL_INT(10, cage.age_s);
    TEST_ASSERT_EQUAL_INT(STATE_ONLINE_DEGRADED, evaluate_monitor_state(rt, 23000, true, false, true, 60));

    // Untrusted clock held for 69s, then wall synced to captured_at+10s -> still >= 69s & STALE
    MonitorRuntime rt2;
    rt2.active_profile = 0;
    TEST_ASSERT_TRUE(record_fetched_snapshot(rt2, snap, 1000, err, sizeof(err)));
    set_trusted_wall_clock(rt2, 1785589210ULL, 70000);
    cage = compute_capture_age(rt2, 70000);
    TEST_ASSERT_TRUE(cage.valid);
    TEST_ASSERT_TRUE(cage.age_s >= 69);
    TEST_ASSERT_EQUAL_INT(STATE_STALE_DATA, evaluate_monitor_state(rt2, 70000, true, false, true, 60));
}

// --- (9) Finding 4: Injected NVS write failures during vault setup, rotation, and store ---

void test_vault_injected_nvs_write_failures_preserve_state_and_secrets() {
    CredVault vault;
    TEST_ASSERT_TRUE(vault.begin());

    RoomProfileMeta profiles[NUM_ROOM_PROFILES];
    init_default_room_profiles(profiles);
    snprintf(profiles[0].ssid, sizeof(profiles[0].ssid), "TestLabSSID_A");
    snprintf(profiles[0].endpoint_url, sizeof(profiles[0].endpoint_url), "https://collector.example.local/snap.json");
    TEST_ASSERT_TRUE(vault.save_profile_meta(profiles[0]));

    // Store RAM-only PSK and token
    bool persisted = true;
    TEST_ASSERT_TRUE(vault.store_secret(0, "psk", "RamPskBeforePin#1", &persisted));
    TEST_ASSERT_FALSE(persisted);
    TEST_ASSERT_TRUE(vault.store_secret(0, "tok", "RamTokBeforePin#1", &persisted));
    TEST_ASSERT_FALSE(persisted);

    // 1. Inject NVS write failure during set_vault_pin (on p0_psk write & on active_slot commit)
    char err[96];
    HostNvsStore::fail_write_key() = "p0_psk";
    TEST_ASSERT_FALSE(vault.set_vault_pin("StrongPassphrase#1", profiles, err, sizeof(err)));
    HostNvsStore::clear_faults();
    TEST_ASSERT_FALSE(vault.has_pin());
    TEST_ASSERT_FALSE(vault.is_unlocked());
    TEST_ASSERT_TRUE(vault.has_ram_secret(0, "psk"));
    TEST_ASSERT_TRUE(vault.has_ram_secret(0, "tok"));
    TEST_ASSERT_FALSE(profiles[0].has_psk);
    TEST_ASSERT_FALSE(HostNvsStore::db()["llm_vault"].count("hdr_0") > 0);
    TEST_ASSERT_FALSE(HostNvsStore::db()["llm_vault"].count("active_slot") > 0);

    // Also fail on atomic commit key active_slot
    HostNvsStore::fail_write_key() = "active_slot";
    TEST_ASSERT_FALSE(vault.set_vault_pin("StrongPassphrase#1", profiles, err, sizeof(err)));
    HostNvsStore::clear_faults();
    TEST_ASSERT_FALSE(vault.has_pin());
    TEST_ASSERT_TRUE(vault.has_ram_secret(0, "psk"));

    // Verify RAM secrets are still intact and readable
    char buf[160] = {0};
    TEST_ASSERT_TRUE(vault.load_secret(0, "psk", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("RamPskBeforePin#1", buf);
    TEST_ASSERT_TRUE(vault.load_secret(0, "tok", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("RamTokBeforePin#1", buf);

    // Retry set_vault_pin with NVS healthy -> succeeds and promotes RAM secrets
    TEST_ASSERT_TRUE(vault.set_vault_pin("StrongPassphrase#1", profiles, err, sizeof(err)));
    TEST_ASSERT_TRUE(vault.has_pin());
    TEST_ASSERT_TRUE(profiles[0].has_psk);
    TEST_ASSERT_TRUE(profiles[0].has_token);

    // 2. Inject NVS write failures during change_vault_pin (at hdr_1, s1_p0_tok, and active_slot)
    HostNvsStore::fail_write_key() = "s1_p0_tok";
    TEST_ASSERT_FALSE(vault.change_vault_pin("StrongPassphrase#1", "RotatedPassphrase#2", err, sizeof(err)));
    HostNvsStore::clear_faults();

    // Old passphrase MUST still unlock and decrypt both secrets!
    vault.lock();
    TEST_ASSERT_FALSE(vault.unlock_with_pin("RotatedPassphrase#2"));
    TEST_ASSERT_TRUE(vault.unlock_with_pin("StrongPassphrase#1"));
    TEST_ASSERT_TRUE(vault.load_secret(0, "psk", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("RamPskBeforePin#1", buf);
    TEST_ASSERT_TRUE(vault.load_secret(0, "tok", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("RamTokBeforePin#1", buf);

    // Fail on active_slot commit during rotation (simulates power loss right before commit)
    HostNvsStore::fail_write_key() = "active_slot";
    TEST_ASSERT_FALSE(vault.change_vault_pin("StrongPassphrase#1", "RotatedPassphrase#2", err, sizeof(err)));
    HostNvsStore::clear_faults();

    // Reboot simulation (new CredVault::begin()) -> still unlocks with OLD passphrase and preserves secrets!
    CredVault rebooted;
    TEST_ASSERT_TRUE(rebooted.begin());
    TEST_ASSERT_TRUE(rebooted.has_pin());
    TEST_ASSERT_FALSE(rebooted.unlock_with_pin("RotatedPassphrase#2"));
    TEST_ASSERT_TRUE(rebooted.unlock_with_pin("StrongPassphrase#1"));
    TEST_ASSERT_TRUE(rebooted.load_secret(0, "psk", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("RamPskBeforePin#1", buf);

    // Now rotate cleanly -> succeeds and switches slot; reboot with new passphrase works
    TEST_ASSERT_TRUE(rebooted.change_vault_pin("StrongPassphrase#1", "RotatedPassphrase#2", err, sizeof(err)));
    CredVault rebooted2;
    TEST_ASSERT_TRUE(rebooted2.begin());
    TEST_ASSERT_FALSE(rebooted2.unlock_with_pin("StrongPassphrase#1"));
    TEST_ASSERT_TRUE(rebooted2.unlock_with_pin("RotatedPassphrase#2"));
    TEST_ASSERT_TRUE(rebooted2.load_secret(0, "psk", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("RamPskBeforePin#1", buf);

    // 3. Failed overwrite of sealed secret preserves old sealed secret
    HostNvsStore::fail_write_key() = "s1_p0_psk";
    TEST_ASSERT_FALSE(rebooted2.store_secret(0, "psk", "NewOverwrittenPsk!", &persisted));
    HostNvsStore::clear_faults();
    TEST_ASSERT_TRUE(rebooted2.load_secret(0, "psk", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("RamPskBeforePin#1", buf);

    // 4. Failed NVS save in SerialHUD does not falsely acknowledge or corrupt RAM profile
    MonitorRuntime rt;
    DisplayConfig disp_cfg;
    DisplayHAL disp_hal;
    NetSync net;
    SerialHUD hud;
    uint32_t gen = 1;
    bool sync_req = false;
    HostNvsStore::fail_begin_ns() = "llm_cfg";
    Serial.clear_output();
    Serial.feed_input("profile set-url 0 https://new.example.local/snap.json\n");
    hud.poll_input(rt, profiles, disp_cfg, disp_hal, rebooted2, net, gen, sync_req, 300);
    HostNvsStore::clear_faults();
    TEST_ASSERT_EQUAL_STRING("https://collector.example.local/snap.json", profiles[0].endpoint_url);
    TEST_ASSERT_TRUE(Serial.tx.find("Failed to persist") != std::string::npos);
    secure_zero(buf, sizeof(buf));
}

// --- (10) Finding 5: Exact accepted URL path preserved, buffer sizes aligned, truncation rejected ---

void test_exact_accepted_url_path_used_and_truncation_rejected() {
    // 1. Max-length 255-char URL with 230-char path & query string
    std::string long_path = "/" + std::string(221, 'p') + "?v=1&k=9";
    std::string url_255 = "https://col.example.local" + long_path;
    TEST_ASSERT_EQUAL_INT(255, static_cast<int>(url_255.size()));

    char err[96];
    TEST_ASSERT_TRUE(validate_https_endpoint(url_255.c_str(), err, sizeof(err)));

    char host[MAX_ENDPOINT_HOST_BYTES];
    char path[MAX_ENDPOINT_PATH_BYTES];
    uint16_t port = 0;
    TEST_ASSERT_TRUE(split_https_url(url_255.c_str(), host, sizeof(host), port, path, sizeof(path), err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("col.example.local", host);
    TEST_ASSERT_EQUAL_INT(443, port);
    TEST_ASSERT_EQUAL_STRING(long_path.c_str(), path);

    // Verify outgoing request over lifecycle carries the EXACT accepted URL path
    MockAsyncTransport tx;
    std::string mixed = read_fixture("mixed.json", "schema/telemetry.v1.sample.json");
    tx.stream.rx_data = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                        std::to_string(mixed.size()) + "\r\n\r\n" + mixed;
    FetchRequest req;
    req.request_seq = 1;
    req.profile_id = 0;
    snprintf(req.endpoint_url, sizeof(req.endpoint_url), "%s", url_255.c_str());
    snprintf(req.cert_sha256, sizeof(req.cert_sha256), "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    req.use_pin = true;
    FetchResult res;
    char tx_buf[1024];
    char body_buf[MAX_PAYLOAD_BYTES + 2];
    run_bounded_fetch_lifecycle(tx, req, res, host, sizeof(host), path, sizeof(path), tx_buf, sizeof(tx_buf), body_buf, sizeof(body_buf));
    TEST_ASSERT_TRUE(res.ok);
    std::string expected_req_line = "GET " + long_path + " HTTP/1.1\r\n";
    TEST_ASSERT_TRUE(tx.captured_tx.find(expected_req_line) != std::string::npos);

    // 2. Max 128-char hostname accepted by both validate_https_endpoint and split_https_url
    std::string host128 = std::string(61, 'a') + "." + std::string(60, 'b') + ".local";
    TEST_ASSERT_EQUAL_INT(128, static_cast<int>(host128.size()));
    std::string url_h128 = "https://" + host128 + "/telemetry";
    TEST_ASSERT_TRUE(validate_https_endpoint(url_h128.c_str(), err, sizeof(err)));
    TEST_ASSERT_TRUE(split_https_url(url_h128.c_str(), host, sizeof(host), port, path, sizeof(path), err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING(host128.c_str(), host);
    TEST_ASSERT_EQUAL_STRING("/telemetry", path);

    // 3. Undersized path/host/request buffers MUST reject instead of silently truncating
    char small_path[200];
    TEST_ASSERT_FALSE(split_https_url(url_255.c_str(), host, sizeof(host), port, small_path, sizeof(small_path), err, sizeof(err)));
    char small_host[128];
    TEST_ASSERT_FALSE(split_https_url(url_h128.c_str(), small_host, sizeof(small_host), port, path, sizeof(path), err, sizeof(err)));
    size_t req_len = 0;
    char small_req[64];
    TEST_ASSERT_FALSE(format_https_get_request("col.example.local", 443, long_path.c_str(), nullptr, small_req, sizeof(small_req), req_len, err, sizeof(err)));

    // 4. Overlong >=256-char URL and overlong >319-char SerialHUD line rejected without truncation
    std::string url_256 = url_255 + "x";
    TEST_ASSERT_FALSE(validate_https_endpoint(url_256.c_str(), err, sizeof(err)));

    CredVault vault;
    vault.begin();
    MonitorRuntime rt;
    RoomProfileMeta profiles[NUM_ROOM_PROFILES];
    init_default_room_profiles(profiles);
    DisplayConfig disp_cfg;
    DisplayHAL disp_hal;
    NetSync net;
    SerialHUD hud;
    uint32_t gen = 1;
    bool sync_req = false;
    std::string overlong_cmd = "profile set-url 0 https://col.example.local/" + std::string(310, 'q') + "\n";
    Serial.clear_output();
    Serial.feed_input(overlong_cmd.c_str());
    hud.poll_input(rt, profiles, disp_cfg, disp_hal, vault, net, gen, sync_req, 400);
    TEST_ASSERT_EQUAL_STRING("", profiles[0].endpoint_url);
    TEST_ASSERT_TRUE(Serial.tx.find("rejected") != std::string::npos);
}

// --- (11) Optional v1 temperatures & teams parser validation ---

void test_optional_teams_and_temperatures_json_validation() {
    std::string teams_json = read_fixture("teams_temps.json", "schema/telemetry.v1.teams_temps.sample.json");
    TelemetrySnapshot snap;
    char err[96];
    TEST_ASSERT_TRUE(parse_telemetry_json(teams_json.c_str(), teams_json.size(), 1000, snap, err, sizeof(err)));
    TEST_ASSERT_TRUE(snap.temperatures.present);
    TEST_ASSERT_TRUE(snap.temperatures.cpu_c.valid);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 58.4f, snap.temperatures.cpu_c.value);
    TEST_ASSERT_TRUE(snap.temperatures.gpu_c.valid);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 49.2f, snap.temperatures.gpu_c.value);
    TEST_ASSERT_TRUE(snap.teams_present);
    TEST_ASSERT_EQUAL_UINT8(6, snap.team_count);
    TEST_ASSERT_EQUAL_STRING("Team Alpha", snap.teams[0].name);
    TEST_ASSERT_EQUAL_INT(8100, snap.teams[0].port_first);
    TEST_ASSERT_EQUAL_INT(8199, snap.teams[0].port_last);
    TEST_ASSERT_EQUAL_UINT8(3, snap.teams[0].observed_tcp_count);
    TEST_ASSERT_EQUAL_INT(TCP_VIS_COMPLETE, snap.teams[0].tcp_visibility);
    TEST_ASSERT_EQUAL_INT(TCP_VIS_PARTIAL, snap.teams[2].tcp_visibility);
    TEST_ASSERT_EQUAL_INT(TCP_VIS_UNKNOWN, snap.teams[4].tcp_visibility);

    const char* samples_dir = getenv("LOUGH_SAMPLES_DIR");
    if (samples_dir && samples_dir[0] != '\0') {
        const std::string collector_teams = read_fixture("teams.json", "");
        TelemetrySnapshot collector;
        TEST_ASSERT_TRUE(parse_telemetry_json(collector_teams.c_str(), collector_teams.size(),
                                             1000, collector, err, sizeof(err)));
        TEST_ASSERT_TRUE(collector.temperatures.present);
        TEST_ASSERT_TRUE(collector.temperatures.gpu_c.valid);
        TEST_ASSERT_EQUAL_UINT8(1, collector.gpu_count);
        TEST_ASSERT_FLOAT_WITHIN(0.05f, collector.gpus[0].temp_c.value, collector.temperatures.gpu_c.value);
        TEST_ASSERT_TRUE(collector.teams_present);
        bool found_empty_partial = false;
        for (uint8_t i = 0; i < collector.team_count; ++i) {
            const TeamEntry& team = collector.teams[i];
            if (team.tcp_visibility == TCP_VIS_PARTIAL && team.observed_tcp_count == 0) {
                found_empty_partial = true;
            }
        }
        TEST_ASSERT_TRUE(found_empty_partial);
    }

    // Legacy payloads without temperatures/teams still parse cleanly with present=false
    std::string mixed = read_fixture("mixed.json", "schema/telemetry.v1.sample.json");
    TelemetrySnapshot legacy;
    TEST_ASSERT_TRUE(parse_telemetry_json(mixed.c_str(), mixed.size(), 1000, legacy, err, sizeof(err)));
    TEST_ASSERT_FALSE(legacy.temperatures.present);
    TEST_ASSERT_FALSE(legacy.teams_present);
    TEST_ASSERT_EQUAL_UINT8(0, legacy.team_count);

    // Reject block > 100 ports (8100..8200 = 101 ports)
    const char* bad_block =
        "{\"schema_version\":1,\"profile\":\"local\",\"captured_at\":1785589200,"
        "\"host\":\"H\",\"uptime_s\":1,\"boot_at\":1,"
        "\"cpu\":{\"load_1m\":0.1,\"load_5m\":0.1,\"load_15m\":0.1,\"busy_pct\":10.0},"
        "\"ram\":{\"total_bytes\":null,\"available_bytes\":null},"
        "\"root_disk\":{\"total_bytes\":null,\"used_bytes\":null,\"available_bytes\":null},"
        "\"units\":[],"
        "\"teams\":[{\"name\":\"A\",\"port_first\":8100,\"port_last\":8200,\"observed_tcp\":[],\"tcp_visibility\":\"complete\"}]}";
    TEST_ASSERT_FALSE(parse_telemetry_json(bad_block, strlen(bad_block), 1000, snap, err, sizeof(err)));

    // Reject observed_tcp range outside team's assigned block
    const char* out_of_block =
        "{\"schema_version\":1,\"profile\":\"local\",\"captured_at\":1785589200,"
        "\"host\":\"H\",\"uptime_s\":1,\"boot_at\":1,"
        "\"cpu\":{\"load_1m\":0.1,\"load_5m\":0.1,\"load_15m\":0.1,\"busy_pct\":10.0},"
        "\"ram\":{\"total_bytes\":null,\"available_bytes\":null},"
        "\"root_disk\":{\"total_bytes\":null,\"used_bytes\":null,\"available_bytes\":null},"
        "\"units\":[],"
        "\"teams\":[{\"name\":\"A\",\"port_first\":8100,\"port_last\":8199,\"observed_tcp\":[[8099,8100]],\"tcp_visibility\":\"complete\"}]}";
    TEST_ASSERT_FALSE(parse_telemetry_json(out_of_block, strlen(out_of_block), 1000, snap, err, sizeof(err)));

    // Reject invalid tcp_visibility
    const char* bad_vis =
        "{\"schema_version\":1,\"profile\":\"local\",\"captured_at\":1785589200,"
        "\"host\":\"H\",\"uptime_s\":1,\"boot_at\":1,"
        "\"cpu\":{\"load_1m\":0.1,\"load_5m\":0.1,\"load_15m\":0.1,\"busy_pct\":10.0},"
        "\"ram\":{\"total_bytes\":null,\"available_bytes\":null},"
        "\"root_disk\":{\"total_bytes\":null,\"used_bytes\":null,\"available_bytes\":null},"
        "\"units\":[],"
        "\"teams\":[{\"name\":\"A\",\"port_first\":8100,\"port_last\":8199,\"observed_tcp\":[],\"tcp_visibility\":\"owned\"}]}";
    TEST_ASSERT_FALSE(parse_telemetry_json(bad_vis, strlen(bad_vis), 1000, snap, err, sizeof(err)));

    // Reject malformed temperatures (missing gpu_c)
    const char* bad_temp =
        "{\"schema_version\":1,\"profile\":\"local\",\"captured_at\":1785589200,"
        "\"host\":\"H\",\"uptime_s\":1,\"boot_at\":1,"
        "\"cpu\":{\"load_1m\":0.1,\"load_5m\":0.1,\"load_15m\":0.1,\"busy_pct\":10.0},"
        "\"ram\":{\"total_bytes\":null,\"available_bytes\":null},"
        "\"root_disk\":{\"total_bytes\":null,\"used_bytes\":null,\"available_bytes\":null},"
        "\"units\":[],"
        "\"temperatures\":{\"cpu_c\":55.0}}";
    TEST_ASSERT_FALSE(parse_telemetry_json(bad_temp, strlen(bad_temp), 1000, snap, err, sizeof(err)));
}

// --- (12) Manual team browsing, stable selection, no-clipping long names, temperature views & USB nav ---

void test_manual_team_browsing_temperature_views_and_usb_nav() {
    DisplayConfig cfg;
    TEST_ASSERT_TRUE(DisplayHAL::load_preset_template("m5sticks3", cfg));
    g_m5_mock.board = m5::board_t::board_M5StickS3;
    g_m5_mock.disp_board = m5gfx::board_t::board_M5StickS3;
    DisplayHAL hal;
    TEST_ASSERT_TRUE(hal.begin(cfg));

    StarWarsUI ui;
    ui.init();

    MonitorRuntime rt;
    populate_offline_demo_snapshot(rt.snapshot, 10, 0);
    rt.summary = summarize_snapshot(rt.snapshot);
    TEST_ASSERT_EQUAL_UINT8(6, rt.snapshot.team_count);
    TEST_ASSERT_TRUE(rt.snapshot.temperatures.present);
    // This test covers the range-only team layout (collectors without accounts);
    // test_gpu_team_activity_model_and_parser covers the usage steps.
    for (uint8_t i = 0; i < rt.snapshot.team_count; ++i) rt.snapshot.teams[i].usage_present = false;

    // Step past 2s boot hyperspace
    ui.render_frame(hal, rt, 100, 0.03f);
    rt.ui_page = UI_PAGE_TEAMS;

    // Verify stable selection across long time advances (no autoplay)
    g_m5_mock.log.texts.clear();
    ui.render_frame(hal, rt, 3000, 0.03f);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "T1/6 R1/3"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "P3/7"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "Team Alpha"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "8100"));

    g_m5_mock.log.texts.clear();
    ui.render_frame(hal, rt, 45000, 0.03f);
    TEST_ASSERT_EQUAL_UINT8(0, rt.selected_team_idx);
    TEST_ASSERT_EQUAL_UINT8(0, rt.selected_team_step);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "T1/6 R1/3"));

    // Step through Team 0 ranges (0->1->2), then Detail (3), then Team 1
    step_team_view(rt);  // R2/3: 8120-8122
    g_m5_mock.log.texts.clear();
    ui.render_frame(hal, rt, 46000, 0.03f);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "8120-8122"));

    step_team_view(rt);  // R3/3: 8180-8181
    step_team_view(rt);  // Team 0 Detail
    g_m5_mock.log.texts.clear();
    ui.render_frame(hal, rt, 46100, 0.03f);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "T1/6 INFO"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "P3/7"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "OBS ONLY (NO OWN)"));

    step_team_view(rt);  // Advances to Team 1 (Team Bravo)
    TEST_ASSERT_EQUAL_UINT8(1, rt.selected_team_idx);
    TEST_ASSERT_EQUAL_UINT8(0, rt.selected_team_step);

    // All 48 printable label characters must be reachable at the native scale (2 lines x 24 chars).
    TeamEntry& long_team = rt.snapshot.teams[2];
    const char* chunks[] = {"123456789012345678901234", "ABCDEFGHIJKLMNOPQRSTUVWX"};
    snprintf(long_team.name, sizeof(long_team.name), "%s%s", chunks[0], chunks[1]);
    long_team.observed_tcp_count = 0;
    long_team.tcp_visibility = TCP_VIS_PARTIAL;
    for (uint8_t step = 0; step < 2; ++step) {
        TEST_ASSERT_TRUE(select_team_view(rt, 2, step));
        g_m5_mock.log.texts.clear();
        ui.render_frame(hal, rt, 46200 + step, 0.03f);
        for (const char* chunk : chunks) {
            TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, chunk));
        }
        if (step == 0) {
            TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "UNKNOWN"));
        }
    }

    // Wrap around from last team (Team 5) back to Team 0
    TEST_ASSERT_TRUE(select_team_view(rt, 5, team_total_steps(rt.snapshot.teams[5]) - 1));
    step_team_view(rt);
    TEST_ASSERT_EQUAL_UINT8(0, rt.selected_team_idx);
    TEST_ASSERT_EQUAL_UINT8(0, rt.selected_team_step);

    // Temperature Views (CPU SIM, GPU SIM, MCU DIE N/A vs MEAS)
    rt.ui_page = UI_PAGE_TEMP_CPU;
    g_m5_mock.log.texts.clear();
    ui.render_frame(hal, rt, 46300, 0.03f);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "SRV CPU SIM"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "P4/7"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "HOST CPU (SIMULATED)"));

    rt.ui_page = UI_PAGE_TEMP_DIE;
    g_m5_mock.log.texts.clear();
    ui.render_frame(hal, rt, 46400, 0.03f);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "MCU DIE N/A"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "P6/7"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "MCU DIE NOT AMBIENT"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "N/A"));

    rt.esp_die_temp_supported = true;
    rt.esp_die_temp_c = {true, 38.4f};
    g_m5_mock.log.texts.clear();
    ui.render_frame(hal, rt, 46500, 0.03f);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "MCU DIE MEAS"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "38.4 C"));

    // USB navigation & button parity (`btn a`, `btn b`, `page`, `team next`, `status`, `mode json`)
    CredVault vault;
    vault.begin();
    RoomProfileMeta profiles[NUM_ROOM_PROFILES];
    init_default_room_profiles(profiles);
    snprintf(profiles[0].ssid, sizeof(profiles[0].ssid), "LabNetA");
    snprintf(profiles[0].endpoint_url, sizeof(profiles[0].endpoint_url), "https://collector.example.local/snap.json");
    bool persisted = false;
    vault.store_secret(0, "psk", "SecretPassphrase1", &persisted);
    profiles[0].ram_psk = true;
    NetSync net;
    SerialHUD hud;
    uint32_t gen = 1;
    bool sync_req = false;

    // `page teams` + `btn b` steps team view without switching active_profile
    rt.active_profile = -1;
    Serial.clear_output();
    Serial.feed_input("page teams\nbtn b\n");
    hud.poll_input(rt, profiles, cfg, hal, vault, net, gen, sync_req, 50000);
    TEST_ASSERT_EQUAL_UINT8(UI_PAGE_TEAMS, rt.ui_page);
    TEST_ASSERT_EQUAL_UINT8(1, rt.selected_team_step);
    TEST_ASSERT_EQUAL_INT(-1, rt.active_profile);
    TEST_ASSERT_TRUE(Serial.tx.find("range=8120-8122") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("srv_cpu=") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("(simulated)") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("mcu_die=38.4C(measured)") != std::string::npos);

    // `page cpu` + `btn b` outside team view switches profile to 0!
    static TelemetrySnapshot before_switch;
    before_switch = rt.snapshot;
    const uint8_t team_idx_before = rt.selected_team_idx;
    const uint8_t team_step_before = rt.selected_team_step;
    Serial.clear_output();
    Serial.feed_input("page cpu\nbtn b\n");
    hud.poll_input(rt, profiles, cfg, hal, vault, net, gen, sync_req, 51000);
    TEST_ASSERT_EQUAL_UINT8(UI_PAGE_TEMP_CPU, rt.ui_page);
    TEST_ASSERT_EQUAL_INT(0, rt.active_profile);
    // The live profile starts empty ("awaiting transmission"): no demo/example teams carried over.
    TEST_ASSERT_EQUAL_UINT8(0, rt.snapshot.team_count);
    TEST_ASSERT_EQUAL_UINT8(0, rt.snapshot.unit_count);
    TEST_ASSERT_FALSE(rt.snapshot.from_network);
    // Stand in a received capture for the status/JSON checks below.
    rt.snapshot = before_switch;
    rt.summary = summarize_snapshot(rt.snapshot);
    rt.selected_team_idx = team_idx_before;
    rt.selected_team_step = team_step_before;

    // `status` and `mode json` expose selected team/range & measurement sources
    Serial.clear_output();
    hud.render_plain(rt, hal, 52000);
    TEST_ASSERT_TRUE(Serial.tx.find("team=1/6(Team Alpha)") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("range=8120-8122(2/4)") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("mcu_die=38.4C(measured)") != std::string::npos);

    Serial.clear_output();
    hud.render_json(rt, hal, 52000);
    TEST_ASSERT_TRUE(Serial.tx.find("\"selected_team_name\":\"Team Alpha\"") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("\"selected_range\":\"8120-8122\"") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("\"server_temp_source\":\"simulated\"") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("\"mcu_die_temp_source\":\"measured\"") != std::string::npos);
    TEST_ASSERT_TRUE(select_team_view(rt, 2, 0));
    Serial.clear_output();
    hud.render_json(rt, hal, 52010);
    TEST_ASSERT_TRUE(Serial.tx.find("\"selected_range\":\"UNKNOWN\"") != std::string::npos);
    long_team.tcp_visibility = TCP_VIS_COMPLETE;
    Serial.clear_output();
    hud.render_json(rt, hal, 52020);
    TEST_ASSERT_TRUE(Serial.tx.find("\"selected_range\":\"NONE\"") != std::string::npos);

}

static void assert_rendered_frame_clean(uint8_t page, bool is_overlay, bool check_radar_sep) {
    TEST_ASSERT_EQUAL_INT(240, g_m5_mock.log.fb_w);
    TEST_ASSERT_EQUAL_INT(135, g_m5_mock.log.fb_h);
    TEST_ASSERT_EQUAL_INT(240 * 135, static_cast<int>(g_m5_mock.log.presented_fb.size()));
    TEST_ASSERT_TRUE(!g_m5_mock.log.text_runs.empty());

    struct Box { int x0, y0, x1, y1; };
    std::vector<Box> boxes;
    boxes.reserve(g_m5_mock.log.text_runs.size());

    for (const auto& r : g_m5_mock.log.text_runs) {
        if (!(r.cap_ink_h >= 14 && r.cap_ink_h <= 18)) {
            printf("FAIL cap_ink_h=%d text='%s'\n", r.cap_ink_h, r.text.c_str());
        }
        TEST_ASSERT_TRUE(r.cap_ink_h >= 14 && r.cap_ink_h <= 18);
        TEST_ASSERT_TRUE(r.x >= 0);
        TEST_ASSERT_TRUE(r.y >= 0);
        TEST_ASSERT_TRUE(r.y + r.char_h <= 135);

        int run_w = r.text.empty() ? 0 : (static_cast<int>(r.text.size()) - 1) * r.pitch_x + r.char_w;
        int x1 = r.x + run_w;
        int y1 = r.y + r.char_h;
        if (x1 > 240) {
            printf("FAIL x1=%d text='%s'\n", x1, r.text.c_str());
        }
        TEST_ASSERT_TRUE(x1 <= 240);

        // Star ribbon sits at y = 109..115: no text may collide with it
        bool hits_ribbon = !(y1 <= 109 || r.y >= 116);
        if (hits_ribbon) {
            printf("FAIL hits_ribbon y=[%d..%d] text='%s'\n", r.y, y1, r.text.c_str());
        }
        TEST_ASSERT_FALSE(hits_ribbon);

        // Radar graphic sits at x < 89, y = 20..108 on Page 0 (when not modal overlay)
        if (check_radar_sep && page == UI_PAGE_RADAR && !is_overlay) {
            bool hits_radar = (r.x < 89) && !(y1 <= 20 || r.y >= 109);
            if (hits_radar) {
                printf("FAIL hits_radar x=%d y=[%d..%d] text='%s'\n", r.x, r.y, y1, r.text.c_str());
            }
            TEST_ASSERT_FALSE(hits_radar);
        }

        // Pairwise collision check against previous runs
        for (const auto& prev : boxes) {
            bool overlap_x = (r.x < prev.x1) && (x1 > prev.x0);
            bool overlap_y = (r.y < prev.y1) && (y1 > prev.y0);
            if (overlap_x && overlap_y) {
                printf("FAIL overlap text='%s' (%d,%d,%d,%d) vs (%d,%d,%d,%d)\n",
                       r.text.c_str(), r.x, r.y, x1, y1, prev.x0, prev.y0, prev.x1, prev.y1);
            }
            TEST_ASSERT_FALSE(overlap_x && overlap_y);
        }
        boxes.push_back(Box{r.x, r.y, x1, y1});
    }
}

static int measure_run_ink_height(const HostTextRun& r) {
    int min_y = 135;
    int max_y = -1;
    int x0 = std::max(0, r.x);
    int x1 = std::min(240, r.x + static_cast<int>(r.text.size()) * r.pitch_x);
    int y0 = std::max(0, r.y);
    int y1 = std::min(135, r.y + r.char_h);
    for (int py = y0; py < y1; ++py) {
        for (int px = x0; px < x1; ++px) {
            if (g_m5_mock.log.presented_fb[static_cast<size_t>(py) * 240U + static_cast<size_t>(px)] == r.fg565) {
                if (py < min_y) min_y = py;
                if (py > max_y) max_y = py;
            }
        }
    }
    return (max_y >= min_y) ? (max_y - min_y + 1) : 0;
}

void test_ui_typography_bounds_collisions_and_all_states() {
    DisplayConfig cfg;
    TEST_ASSERT_TRUE(DisplayHAL::load_preset_template("m5sticks3", cfg));
    g_m5_mock.board = m5::board_t::board_M5StickS3;
    g_m5_mock.disp_board = m5gfx::board_t::board_M5StickS3;
    DisplayHAL hal;
    TEST_ASSERT_TRUE(hal.begin(cfg));

    StarWarsUI ui;
    ui.init();

    MonitorRuntime rt;
    populate_offline_demo_snapshot(rt.snapshot, 10, 0);
    rt.summary = summarize_snapshot(rt.snapshot);
    rt.battery_pct = 86;
    rt.battery_mv = 4120;
    rt.battery_charging = true;
    rt.esp_die_temp_supported = true;
    rt.esp_die_temp_c = {true, 39.2f};

    // 1. Startup boot hyperspace screen
    g_m5_mock.log.texts.clear();
    g_m5_mock.log.text_runs.clear();
    ui.render_frame(hal, rt, 500, 0.03f);
    assert_rendered_frame_clean(0, true, false);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "STICKS3 READY"));

    // 2. All 7 pages in Offline Demo + actual pixel ink height measurement
    for (uint8_t p = 0; p < NUM_UI_PAGES; ++p) {
        rt.ui_page = p;
        g_m5_mock.log.texts.clear();
        g_m5_mock.log.text_runs.clear();
        ui.render_frame(hal, rt, 4000 + p * 100U, 0.03f);
        assert_rendered_frame_clean(p, false, true);

        if (p == UI_PAGE_TEMP_CPU) {
            bool measured_med = false;
            bool measured_emph = false;
            for (const auto& r : g_m5_mock.log.text_runs) {
                if (r.text == "HOST CPU (SIMULATED)") {
                    TEST_ASSERT_EQUAL_INT(14, measure_run_ink_height(r));
                    measured_med = true;
                }
                if (r.text.find(" C [") != std::string::npos) {
                    TEST_ASSERT_EQUAL_INT(17, measure_run_ink_height(r));
                    measured_emph = true;
                }
            }
            TEST_ASSERT_TRUE(measured_med);
            TEST_ASSERT_TRUE(measured_emph);
        }
    }

    // 3. Browse all 6 teams and all steps including Team Charlie long name, Team Delta NONE, Team Echo UNKNOWN
    rt.ui_page = UI_PAGE_TEAMS;
    bool saw_none = false;
    bool saw_unknown = false;
    bool saw_charlie_full = false;
    for (uint8_t ti = 0; ti < rt.snapshot.team_count; ++ti) {
        uint8_t steps = team_total_steps(rt.snapshot.teams[ti]);
        for (uint8_t st = 0; st < steps; ++st) {
            TEST_ASSERT_TRUE(select_team_view(rt, ti, st));
            g_m5_mock.log.texts.clear();
            g_m5_mock.log.text_runs.clear();
            ui.render_frame(hal, rt, 5000 + ti * 20U + st, 0.03f);
            assert_rendered_frame_clean(UI_PAGE_TEAMS, false, true);
            if (ti == 2 && st == team_usage_steps(rt.snapshot.teams[ti]) &&
                contains_text(g_m5_mock.log.texts, "Team Charlie-Extended-Ga") &&
                contains_text(g_m5_mock.log.texts, "teway-Node")) {
                saw_charlie_full = true;
            }
            if (ti == 3 && st == team_usage_steps(rt.snapshot.teams[ti]) && contains_text(g_m5_mock.log.texts, "NONE")) saw_none = true;
            if (ti == 4 && st == team_usage_steps(rt.snapshot.teams[ti]) && contains_text(g_m5_mock.log.texts, "UNKNOWN")) saw_unknown = true;
        }
    }
    TEST_ASSERT_TRUE(saw_charlie_full);
    TEST_ASSERT_TRUE(saw_none);
    TEST_ASSERT_TRUE(saw_unknown);

    // 4. Max-length Unit (24-char id, 32-char team, 64-char service, 4 ports) + manual BtnB stepping
    rt.ui_page = UI_PAGE_UNITS;
    UnitEntry& mu = rt.snapshot.units[0];
    snprintf(mu.id, sizeof(mu.id), "unit-id-max-24-chars-123");
    snprintf(mu.team, sizeof(mu.team), "Team-Max-32-Chars-Name-123456789");
    snprintf(mu.unit, sizeof(mu.unit), "max-length-systemd-service-name-64-chars-abcdefghijklmnopqrstuvw");
    mu.tcp_count = 4;
    mu.tcp[0] = {8100, LISTEN_LISTENING, ATTR_UNIT_MAIN_PID};
    mu.tcp[1] = {8101, LISTEN_NOT_LISTENING, ATTR_UNKNOWN};
    mu.tcp[2] = {8102, LISTEN_LISTENING, ATTR_UNKNOWN};
    mu.tcp[3] = {8103, LISTEN_UNKNOWN, ATTR_UNKNOWN};
    clamp_unit_selection(rt);
    uint8_t usteps = unit_total_steps(mu);
    TEST_ASSERT_TRUE(usteps >= 3);
    rt.selected_unit_idx = 0;
    rt.selected_unit_step = 0;
    rt.unit_manual_until_ms = 20000;

    std::string combined_detail;
    for (uint8_t s = 0; s < usteps; ++s) {
        rt.selected_unit_idx = 0;
        rt.selected_unit_step = s;
        g_m5_mock.log.texts.clear();
        g_m5_mock.log.text_runs.clear();
        ui.render_frame(hal, rt, 6000 + s * 100U, 0.03f);
        assert_rendered_frame_clean(UI_PAGE_UNITS, false, true);
        if (s >= 2) {
            for (const auto& t : g_m5_mock.log.texts) combined_detail += t;
        }
    }
    TEST_ASSERT_TRUE(combined_detail.find("unit-id-max-24-chars-123") != std::string::npos);
    TEST_ASSERT_TRUE(combined_detail.find("Team-Max-32-Chars-Name-123456789") != std::string::npos);
    TEST_ASSERT_TRUE(combined_detail.find("max-length-systemd-service-name-64-chars-abcdefghijklmnopqrstuvw") != std::string::npos);

    strcpy(mu.team, "Lab");
    strcpy(mu.unit, "lab.service");
    strcpy(mu.id, "lab-worker-east");
    TEST_ASSERT_TRUE(unit_total_steps(mu) >= 3);
    rt.selected_unit_step = 2;
    g_m5_mock.log.texts.clear();
    ui.render_frame(hal, rt, 6900, 0.03f);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "ID: lab-worker-east"));

    // `btn b` on Units and Host steps local subpages without changing active_profile
    CredVault vault;
    vault.begin();
    RoomProfileMeta profiles[NUM_ROOM_PROFILES];
    init_default_room_profiles(profiles);
    NetSync net;
    SerialHUD hud;
    uint32_t gen = 1;
    bool sync_req = false;
    rt.active_profile = -1;
    rt.selected_unit_idx = 0;
    rt.selected_unit_step = 0;
    Serial.clear_output();
    Serial.feed_input("page units\nbtn b\n");
    hud.poll_input(rt, profiles, cfg, hal, vault, net, gen, sync_req, 7000);
    TEST_ASSERT_EQUAL_UINT8(0, rt.selected_unit_idx);
    TEST_ASSERT_EQUAL_UINT8(1, rt.selected_unit_step);
    TEST_ASSERT_EQUAL_INT(-1, rt.active_profile);

    // 5. Host page max 32-char host + both subpages + USB/UNK battery + vault locked
    rt.ui_page = UI_PAGE_HOST;
    snprintf(rt.snapshot.host, sizeof(rt.snapshot.host), "lab-host-max-32-chars-0123456789");
    rt.host_subpage = 0;
    rt.host_manual_until_ms = 20000;
    g_m5_mock.log.text_runs.clear();
    ui.render_frame(hal, rt, 8000, 0.03f);
    assert_rendered_frame_clean(UI_PAGE_HOST, false, true);

    step_host_view(rt, 8100);  // CPU/RAM history chart
    step_host_view(rt, 8100);  // stick power and profile
    rt.battery_pct = -1;
    rt.battery_mv = -1;
    rt.vault_locked = true;
    g_m5_mock.log.texts.clear();
    g_m5_mock.log.text_runs.clear();
    ui.render_frame(hal, rt, 8100, 0.03f);
    assert_rendered_frame_clean(UI_PAGE_HOST, false, true);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "BATT: USB / UNK"));
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "VAULT:LOCKED RBT:0"));

    rt.host_subpage = 0;
    rt.host_manual_until_ms = 20000;
    rt.snapshot.uptime_s = {true, 1234567890ULL};
    rt.snapshot.cpu.load_1m = {true, 12345678.0f};
    g_m5_mock.log.text_runs.clear();
    ui.render_frame(hal, rt, 8200, 0.03f);
    assert_rendered_frame_clean(UI_PAGE_HOST, false, true);

    // 6. Empty states (0 units, 0 teams)
    rt.snapshot.unit_count = 0;
    rt.snapshot.team_count = 0;
    rt.summary = summarize_snapshot(rt.snapshot);
    rt.ui_page = UI_PAGE_UNITS;
    g_m5_mock.log.text_runs.clear();
    ui.render_frame(hal, rt, 9000, 0.03f);
    assert_rendered_frame_clean(UI_PAGE_UNITS, false, true);
    rt.ui_page = UI_PAGE_TEAMS;
    g_m5_mock.log.text_runs.clear();
    ui.render_frame(hal, rt, 9100, 0.03f);
    assert_rendered_frame_clean(UI_PAGE_TEAMS, false, true);

    // 7. Simulation overlays & error/offline/stale banners
    MonitorState special_states[] = {
        STATE_SIM_REBOOT,
        STATE_SIM_CONFIG,
        STATE_WIFI_CONNECTING,
        STATE_WIFI_FAILED,
        STATE_SYNCING,
        STATE_TLS_ERROR,
        STATE_HTTP_ERROR,
        STATE_STALE_DATA
    };
    rt.ui_page = UI_PAGE_RADAR;
    rt.active_profile = 0;
    rt.snapshot.from_network = false;
    snprintf(rt.last_error, sizeof(rt.last_error), "TLS SHA256 pin mismatch on host");
    for (size_t i = 0; i < sizeof(special_states) / sizeof(special_states[0]); ++i) {
        rt.state = special_states[i];
        if (rt.state == STATE_STALE_DATA) rt.snapshot.from_network = true;
        bool overlay = (rt.state == STATE_SIM_REBOOT || rt.state == STATE_SIM_CONFIG);
        g_m5_mock.log.text_runs.clear();
        ui.render_frame(hal, rt, 10000 + static_cast<uint32_t>(i) * 100U, 0.03f);
        assert_rendered_frame_clean(UI_PAGE_RADAR, overlay, true);
    }
    rt.state = STATE_WIFI_FAILED;
    rt.snapshot.from_network = false;
    strcpy(rt.last_error, "Profile 0 missing SSID or shared PSK");
    g_m5_mock.log.texts.clear();
    ui.render_frame(hal, rt, 12000, 0.03f);
    TEST_ASSERT_TRUE(contains_text(g_m5_mock.log.texts, "shared PSK"));
}

// --- GPU metrics, team activity, history ring and navigation ---

void test_trusted_device_auto_unlock_and_live_boot_without_demo() {
    HostNvsStore::clear_all();
    RoomProfileMeta profiles[NUM_ROOM_PROFILES];
    init_default_room_profiles(profiles);
    char err[96] = {0};

    CredVault vault;
    TEST_ASSERT_TRUE(vault.begin());
    TEST_ASSERT_FALSE(vault.is_trusted_device());
    TEST_ASSERT_TRUE(vault.store_secret(0, "psk", "SharedLabSecret123"));
    TEST_ASSERT_TRUE(vault.store_secret(0, "tok", "tok_abcdefghijklmnopqrstuvwxyz012345"));

    // First trust with no passphrase: seals RAM secrets under a random on-stick passphrase.
    TEST_ASSERT_TRUE(vault.trust_device(nullptr, profiles, err, sizeof(err)));
    TEST_ASSERT_TRUE(vault.is_trusted_device());
    TEST_ASSERT_TRUE(vault.is_unlocked());
    TEST_ASSERT_TRUE(HostNvsStore::db()["llm_vault"].count("auto_pin") > 0);

    // Power cycle: unlocks itself and secrets survive.
    CredVault rebooted;
    TEST_ASSERT_TRUE(rebooted.begin());
    TEST_ASSERT_TRUE(rebooted.is_trusted_device());
    TEST_ASSERT_TRUE(rebooted.is_unlocked());
    char buf[160] = {0};
    TEST_ASSERT_TRUE(rebooted.load_secret(0, "psk", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("SharedLabSecret123", buf);
    TEST_ASSERT_TRUE(rebooted.load_secret(0, "tok", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("tok_abcdefghijklmnopqrstuvwxyz012345", buf);
    secure_zero(buf, sizeof(buf));

    // Re-trusting a trusted, unlocked device rotates without the old passphrase.
    TEST_ASSERT_TRUE(rebooted.trust_device(nullptr, profiles, err, sizeof(err)));
    CredVault rebooted2;
    TEST_ASSERT_TRUE(rebooted2.begin());
    TEST_ASSERT_TRUE(rebooted2.is_unlocked());
    TEST_ASSERT_TRUE(rebooted2.load_secret(0, "psk", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("SharedLabSecret123", buf);

    // Untrust: next boot is LOCKED, secrets stay sealed.
    TEST_ASSERT_TRUE(rebooted2.untrust_device());
    CredVault rebooted3;
    TEST_ASSERT_TRUE(rebooted3.begin());
    TEST_ASSERT_TRUE(rebooted3.has_pin());
    TEST_ASSERT_FALSE(rebooted3.is_unlocked());
    TEST_ASSERT_FALSE(rebooted3.is_trusted_device());
    // A user passphrase vault needs the current passphrase to become trusted.
    TEST_ASSERT_FALSE(rebooted3.trust_device(nullptr, profiles, err, sizeof(err)));
    TEST_ASSERT_FALSE(rebooted3.trust_device("WrongPassphrase#9", profiles, err, sizeof(err)));

    // Wipe removes auto-unlock too.
    TEST_ASSERT_TRUE(rebooted3.wipe_secrets_only());
    TEST_ASSERT_FALSE(HostNvsStore::db()["llm_vault"].count("auto_pin") > 0);

    // Switching to a live profile never leaves demo/example teams on screen.
    MonitorRuntime rt;
    populate_offline_demo_snapshot(rt.snapshot, 10, 0);
    TEST_ASSERT_TRUE(rt.snapshot.team_count > 0);
    rt.active_profile = 0;
    reset_live_capture_state(rt);
    TEST_ASSERT_EQUAL_INT(0, rt.snapshot.team_count);
    TEST_ASSERT_EQUAL_INT(0, rt.snapshot.unit_count);
    TEST_ASSERT_EQUAL_INT(0, rt.snapshot.gpu_count);
    TEST_ASSERT_TRUE(strstr(rt.snapshot.host, "Demo") == nullptr);
    TEST_ASSERT_FALSE(rt.snapshot.from_network);
    HostNvsStore::clear_all();
}

void test_gpu_team_activity_model_and_parser() {
    char err[96];
    // Parser: the schema sample carries one GPU and per-team activity.
    std::string teams_json = read_fixture("teams_temps.json", "schema/telemetry.v1.teams_temps.sample.json");
    TelemetrySnapshot* snap = new TelemetrySnapshot();
    TEST_ASSERT_TRUE(parse_telemetry_json(teams_json.c_str(), teams_json.size(), 1000, *snap, err, sizeof(err)));
    TEST_ASSERT_EQUAL_UINT8(1, snap->gpu_count);
    TEST_ASSERT_TRUE(snap->gpus[0].util_pct.valid);
    TEST_ASSERT_TRUE(snap->gpus[0].mem_total_bytes.valid);
    TEST_ASSERT_TRUE(snap->gpu_procs_visible);
    TEST_ASSERT_TRUE(snap->teams[0].usage_present);
    TEST_ASSERT_EQUAL_UINT8(3, snap->teams[0].accounts_total);
    TEST_ASSERT_EQUAL_UINT8(2, snap->teams[0].online_count);
    TEST_ASSERT_EQUAL_STRING("alpha1", snap->teams[0].online[0]);
    NullableFloat pct = gpu_mem_pct(snap->gpus[0]);
    TEST_ASSERT_TRUE(pct.valid);
    TEST_ASSERT_TRUE(pct.value > 0.0f && pct.value < 100.0f);

    // Parser rejects inconsistent or malformed activity fields.
    const char* bad[] = {
        "\"gpus\":[{\"index\":0,\"name\":\"G\",\"util_pct\":101,\"mem_used_bytes\":null,\"mem_total_bytes\":null,"
        "\"power_w\":null,\"power_limit_w\":null,\"temp_c\":null,\"fan_pct\":null}]",
        "\"gpus\":[{\"index\":0,\"name\":\"G\",\"util_pct\":1,\"mem_used_bytes\":9,\"mem_total_bytes\":8,"
        "\"power_w\":null,\"power_limit_w\":null,\"temp_c\":null,\"fan_pct\":null}]",
        "\"gpus\":{}",
        "\"gpu_procs_visible\":1",
    };
    const std::string base =
        "{\"schema_version\":1,\"profile\":\"local\",\"captured_at\":1785589200,\"host\":\"h\","
        "\"uptime_s\":null,\"boot_at\":null,\"cpu\":{\"load_1m\":null,\"load_5m\":null,\"load_15m\":null,\"busy_pct\":null},"
        "\"ram\":{\"total_bytes\":null,\"available_bytes\":null},"
        "\"root_disk\":{\"total_bytes\":null,\"used_bytes\":null,\"available_bytes\":null},\"units\":[],";
    {
        std::string ok = base + "\"gpus\":[]}";
        TEST_ASSERT_TRUE(parse_telemetry_json(ok.c_str(), ok.size(), 1000, *snap, err, sizeof(err)));
        TEST_ASSERT_EQUAL_UINT8(0, snap->gpu_count);
    }
    for (const char* b : bad) {
        std::string doc = base + b + "}";
        TEST_ASSERT_FALSE(parse_telemetry_json(doc.c_str(), doc.size(), 1000, *snap, err, sizeof(err)));
    }
    const char* bad_team[] = {
        "\"accounts_total\":5",
        "\"accounts_total\":2,\"accounts_online\":3",
        "\"accounts_total\":2,\"accounts_online\":1,\"online\":[\"a\",\"b\"]",
        "\"accounts_total\":2,\"online\":[\"Bad Name\"]",
    };
    for (const char* b : bad_team) {
        std::string doc = base + "\"teams\":[{\"name\":\"T\",\"port_first\":8100,\"port_last\":8199,"
                                 "\"observed_tcp\":[],\"tcp_visibility\":\"complete\"," + b + "}]}";
        TEST_ASSERT_FALSE(parse_telemetry_json(doc.c_str(), doc.size(), 1000, *snap, err, sizeof(err)));
    }
    delete snap;

    // Model: demo data reports activity, so each team gains USAGE and ONLINE steps.
    MonitorRuntime* rt = new MonitorRuntime();
    populate_offline_demo_snapshot(rt->snapshot, 25, 0);  // inside the training burst
    TEST_ASSERT_EQUAL_UINT8(1, rt->snapshot.gpu_count);
    TEST_ASSERT_TRUE(rt->snapshot.gpus[0].util_pct.value > 70.0f);
    uint64_t team_sum = rt->snapshot.gpu_other_mem_bytes.value;
    for (uint8_t i = 0; i < rt->snapshot.team_count; ++i) team_sum += rt->snapshot.teams[i].gpu_mem_bytes.value;
    TEST_ASSERT_TRUE(team_sum == rt->snapshot.gpus[0].mem_used_bytes.value);
    const TeamEntry& alpha = rt->snapshot.teams[0];
    TEST_ASSERT_EQUAL_UINT8(2, team_usage_steps(alpha));
    TEST_ASSERT_EQUAL_UINT8(2 + 3 + 1, team_total_steps(alpha));
    TEST_ASSERT_EQUAL_UINT8(2 + 1 + 1, team_total_steps(rt->snapshot.teams[3]));

    // Serial labels follow the new step order.
    TEST_ASSERT_TRUE(select_team_view(*rt, 0, 0));
    Serial.tx.clear();
    print_gpu_status(*rt);
    TEST_ASSERT_TRUE(Serial.tx.find("[GPU] idx=0 name=Demo GPU 16G") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("[TEAMUSE] team=0(Team Alpha) online=2/3") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.tx.find("names=rey,finn") != std::string::npos);

    // GPU page views: gauges, history, VRAM diagram (+1 per extra GPU).
    TEST_ASSERT_EQUAL_UINT8(3, gpu_view_count(rt->snapshot));
    step_gpu_view(*rt, 1000);
    step_gpu_view(*rt, 1100);
    TEST_ASSERT_EQUAL_UINT8(2, rt->gpu_view);
    step_gpu_view(*rt, 1200);
    TEST_ASSERT_EQUAL_UINT8(0, rt->gpu_view);
    rt->snapshot.gpu_count = 3;
    TEST_ASSERT_EQUAL_UINT8(5, gpu_view_count(rt->snapshot));
    rt->snapshot.gpu_count = 1;

    // Host subpages now cycle info -> history chart -> power.
    rt->host_subpage = 0;
    step_host_view(*rt, 0);
    step_host_view(*rt, 0);
    step_host_view(*rt, 0);
    TEST_ASSERT_EQUAL_UINT8(0, rt->host_subpage);

    // History: distinct captures append, duplicates do not, ring wraps at HISTORY_LEN.
    history_reset(rt->history);
    for (uint32_t s = 0; s < HISTORY_LEN + 5; ++s) {
        populate_offline_demo_snapshot(rt->snapshot, s, 0);
        history_record(rt->history, rt->snapshot);
        history_record(rt->history, rt->snapshot);  // same captured_at: ignored
    }
    TEST_ASSERT_EQUAL_UINT8(HISTORY_LEN, rt->history.count);
    populate_offline_demo_snapshot(rt->snapshot, 5, 0);  // oldest retained sample is uptime 5
    TEST_ASSERT_FLOAT_WITHIN(0.01f, rt->snapshot.gpus[0].util_pct.value,
                             history_at(rt->history, rt->history.gpu_util, 0));
    populate_offline_demo_snapshot(rt->snapshot, HISTORY_LEN + 4, 0);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, rt->snapshot.gpus[0].temp_c.value,
                             history_at(rt->history, rt->history.gpu_temp, HISTORY_LEN - 1));
    TEST_ASSERT_TRUE(isnan(history_at(rt->history, rt->history.gpu_util, HISTORY_LEN)));

    // A snapshot without GPUs records gaps but keeps the CPU series.
    rt->snapshot.gpu_count = 0;
    rt->snapshot.temperatures.gpu_c = {false, 0.0f};
    rt->snapshot.captured_at += 1;
    history_record(rt->history, rt->snapshot);
    TEST_ASSERT_TRUE(isnan(history_at(rt->history, rt->history.gpu_util, HISTORY_LEN - 1)));
    TEST_ASSERT_FALSE(isnan(history_at(rt->history, rt->history.cpu_busy, HISTORY_LEN - 1)));

    // Switching profiles clears the charts.
    reset_live_capture_state(*rt);
    TEST_ASSERT_EQUAL_UINT8(0, rt->history.count);
    delete rt;
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_display_hal_board_mismatch_and_sprite_failure_stay_inactive);
    RUN_TEST(test_capture_age_unknown_without_trusted_clock_and_separates_fetch_age);
    RUN_TEST(test_wall_clock_advances_monotonically_and_detects_future_timestamps);
    RUN_TEST(test_vault_prevents_mac_only_nvs_and_preserves_profiles_on_pin_set_and_change);
    RUN_TEST(test_serial_hud_redacts_secrets_in_preview_and_clears_buffers);
    RUN_TEST(test_http_framing_fault_paths);
    RUN_TEST(test_cross_profile_and_stale_generation_late_results_rejected);
    RUN_TEST(test_strict_v1_json_validation_and_integrated_fixtures);
    RUN_TEST(test_renderer_shows_unknown_and_scrolls_all_units_and_ports);
    RUN_TEST(test_default_room_profiles_have_neutral_labels_and_no_secrets);
    RUN_TEST(test_max_synthetic_worker_diag_and_stack_buffers);
    RUN_TEST(test_bounded_async_lifecycle_timeouts_cancel_and_no_stall);
    RUN_TEST(test_backwards_clock_resync_preserves_capture_age_and_staleness);
    RUN_TEST(test_vault_injected_nvs_write_failures_preserve_state_and_secrets);
    RUN_TEST(test_exact_accepted_url_path_used_and_truncation_rejected);
    RUN_TEST(test_optional_teams_and_temperatures_json_validation);
    RUN_TEST(test_manual_team_browsing_temperature_views_and_usb_nav);
    RUN_TEST(test_ui_typography_bounds_collisions_and_all_states);
    RUN_TEST(test_gpu_team_activity_model_and_parser);
    RUN_TEST(test_trusted_device_auto_unlock_and_live_boot_without_demo);
    return UNITY_END();
}
