#pragma once

#include "display_hal.h"
#include "telemetry_model.h"

namespace llm {

constexpr size_t MIN_VAULT_PASSPHRASE_LEN = 12;
constexpr size_t MAX_VAULT_PASSPHRASE_LEN = 63;

// Zeroes sensitive memory in a way the compiler may not optimize away.
void secure_zero(void* ptr, size_t len);

// Encrypted credential & configuration store backed by ESP32 NVS.
// - Wi-Fi PSKs and optional API tokens are NEVER stored in cleartext.
// - Persistent NVS sealing (AES-256-GCM + PBKDF2-HMAC-SHA256) REQUIRES a strong
//   user-supplied passphrase (`has_pin() == true`). Device MAC alone is NEVER
//   used to protect persisted secrets.
// - Before a passphrase is set, credentials may be held in RAM ONLY for the
//   current power session (lost on reboot/lock) until a strong passphrase is set.
// - WiFi.persistent(false) is enforced by net_sync so ESP-IDF never writes plaintext PSK to nvs.net80211.
class CredVault {
public:
    bool begin();

    bool has_pin() const { return pin_configured_; }
    bool is_unlocked() const { return pin_configured_ && unlocked_; }
    bool has_ram_secret(uint8_t profile_id, const char* kind) const;

    static bool validate_passphrase_strength(const char* passphrase, char* err_out = nullptr, size_t err_len = 0);

    // Unlock using user passphrase (when passphrase is configured).
    bool unlock_with_pin(const char* passphrase);
    void lock();

    // Establish initial strong passphrase without erasing profile metadata;
    // promotes any RAM-only pending secrets into encrypted NVS.
    bool set_vault_pin(const char* new_passphrase, RoomProfileMeta profiles[NUM_ROOM_PROFILES], char* err_out = nullptr, size_t err_len = 0);

    // Rotate passphrase while preserving all profile metadata and re-wrapping NVS secrets.
    bool change_vault_pin(const char* old_passphrase, const char* new_passphrase, char* err_out = nullptr, size_t err_len = 0);

    // Trusted-device mode (opt-in, explicit CONFIRM): replaces the vault passphrase with a
    // random hardware-RNG passphrase kept in this stick's NVS so the vault unlocks itself at
    // boot and live sync survives power cycles. Anyone holding the physical stick can then
    // read its secrets; untrust_device() removes the stored passphrase (vault boots LOCKED).
    // current_passphrase is required only when a passphrase is already configured.
    bool trust_device(const char* current_passphrase, RoomProfileMeta profiles[NUM_ROOM_PROFILES], char* err_out = nullptr, size_t err_len = 0);
    bool untrust_device();
    bool is_trusted_device() const { return trusted_device_; }

    // Lab profiles (0 = Lab A, 1 = Lab B)
    bool load_profiles(RoomProfileMeta out[NUM_ROOM_PROFILES], int8_t& active_profile);
    bool save_profile_meta(const RoomProfileMeta& meta);
    bool save_active_profile(int8_t profile_idx);

    // Secret storage: encrypted AES-256-GCM in NVS if passphrase configured & unlocked,
    // or RAM-only pending/session storage if no passphrase is configured yet.
    bool store_secret(uint8_t profile_id, const char* kind, const char* plaintext, bool* persisted_to_nvs_out = nullptr);
    bool load_secret(uint8_t profile_id, const char* kind, char* out_buf, size_t out_sz);
    bool clear_secrets(uint8_t profile_id);
    bool wipe_secrets_only();
    bool wipe_all();

    // CA PEM (public trust anchor, non-secret, stored per profile)
    bool store_ca_pem(uint8_t profile_id, const char* pem);
    bool load_ca_pem(uint8_t profile_id, char* out_buf, size_t out_sz);

    // Verified display configuration (default DISPLAY_NONE, verified=false)
    bool load_display_config(DisplayConfig& out);
    bool save_display_config(const DisplayConfig& cfg);

    // Preferences
    bool load_theme(FactionTheme& out);
    bool save_theme(FactionTheme t);

private:
    bool pin_configured_ = false;
    bool unlocked_ = false;
    bool trusted_device_ = false;
    uint8_t active_slot_ = 0;
    char active_pin_[64] = {0};

    // Ephemeral RAM-only credential storage used when no passphrase is configured.
    bool ram_psk_set_[NUM_ROOM_PROFILES] = {false, false};
    bool ram_tok_set_[NUM_ROOM_PROFILES] = {false, false};
    char ram_psk_[NUM_ROOM_PROFILES][128] = {{0}, {0}};
    char ram_tok_[NUM_ROOM_PROFILES][160] = {{0}, {0}};

    void clear_ram_secrets();
    static bool derive_key_for_pin(const char* pin, const uint8_t salt[16], uint8_t out_key[32]);
    static bool encrypt_record_for_pin(const char* pin, const char* plaintext, uint8_t* out_blob, size_t max_blob, size_t& out_len);
    static bool decrypt_record_for_pin(const char* pin, const uint8_t* blob, size_t blob_len, char* out_plain, size_t max_plain);
    bool derive_key(const uint8_t salt[16], uint8_t out_key[32]) const;
    bool encrypt_record(const char* plaintext, uint8_t* out_blob, size_t max_blob, size_t& out_len) const;
    bool decrypt_record(const uint8_t* blob, size_t blob_len, char* out_plain, size_t max_plain) const;
};

}  // namespace llm
