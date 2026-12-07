#include "cred_vault.h"

#include <Arduino.h>
#include <Preferences.h>
#include <esp_system.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>
#include <mbedtls/sha256.h>
#include <stdio.h>
#include <string.h>
#include <new>

namespace llm {

void secure_zero(void* ptr, size_t len) {
    if (!ptr || len == 0) return;
    volatile uint8_t* p = reinterpret_cast<volatile uint8_t*>(ptr);
    while (len--) {
        *p++ = 0;
    }
}

namespace {

constexpr const char* NS_CFG = "llm_cfg";
constexpr const char* NS_VAULT = "llm_vault";
constexpr const char* NS_DISP = "llm_disp";
constexpr size_t SALT_LEN = 16;
constexpr size_t IV_LEN = 12;
constexpr size_t TAG_LEN = 16;
constexpr size_t HEADER_LEN = SALT_LEN + IV_LEN + TAG_LEN;
constexpr size_t PIN_HDR_LEN = 16 + 32;  // salt(16) || hash(32)
constexpr uint32_t PBKDF2_ITERS = 10000;
constexpr const char* VAULT_KDF_DOMAIN = "LLM-VAULT-V2:";
constexpr const char* AUTO_PIN_KEY = "auto_pin";  // trusted-device mode only

void make_hdr_key(uint8_t slot, char* out, size_t out_sz) {
    snprintf(out, out_sz, "hdr_%u", static_cast<unsigned>(slot & 1));
}

void make_slot_secret_key(uint8_t slot, uint8_t profile_id, const char* kind, char* out, size_t out_sz) {
    if ((slot & 1) == 0) {
        snprintf(out, out_sz, "p%u_%s", static_cast<unsigned>(profile_id), kind);
    } else {
        snprintf(out, out_sz, "s1_p%u_%s", static_cast<unsigned>(profile_id), kind);
    }
}

void purge_slot_keys(Preferences& prefs, uint8_t slot) {
    char hk[16];
    make_hdr_key(slot, hk, sizeof(hk));
    if (prefs.isKey(hk)) prefs.remove(hk);
    for (uint8_t i = 0; i < NUM_ROOM_PROFILES; ++i) {
        char ks[16], kt[16];
        make_slot_secret_key(slot, i, "psk", ks, sizeof(ks));
        make_slot_secret_key(slot, i, "tok", kt, sizeof(kt));
        if (prefs.isKey(ks)) prefs.remove(ks);
        if (prefs.isKey(kt)) prefs.remove(kt);
    }
}

bool hash_pin(const char* pin, const uint8_t salt[16], uint8_t out_hash[32]) {
    if (!pin) return false;
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    int rc = mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
    if (rc == 0) {
        rc = mbedtls_pkcs5_pbkdf2_hmac(&ctx,
                                       reinterpret_cast<const unsigned char*>(pin),
                                       strlen(pin),
                                       salt, 16,
                                       PBKDF2_ITERS,
                                       32, out_hash);
    }
    mbedtls_md_free(&ctx);
    return rc == 0;
}

bool verify_pin_against_nvs(uint8_t slot, const char* pin) {
    if (!pin || pin[0] == '\0') return false;
    Preferences prefs;
    if (!prefs.begin(NS_VAULT, true)) return false;

    uint8_t salt[16] = {0};
    uint8_t expected[32] = {0};
    bool loaded = false;

    char hk[16];
    make_hdr_key(slot, hk, sizeof(hk));
    uint8_t hdr[PIN_HDR_LEN] = {0};
    if (prefs.getBytesLength(hk) == PIN_HDR_LEN && prefs.getBytes(hk, hdr, PIN_HDR_LEN) == PIN_HDR_LEN) {
        memcpy(salt, hdr, 16);
        memcpy(expected, hdr + 16, 32);
        loaded = true;
    } else if (slot == 0) {
        size_t sl = prefs.getBytes("pin_salt", salt, 16);
        size_t hl = prefs.getBytes("pin_hash", expected, 32);
        loaded = (sl == 16 && hl == 32);
    }
    secure_zero(hdr, sizeof(hdr));
    prefs.end();
    if (!loaded) {
        secure_zero(expected, sizeof(expected));
        return false;
    }

    uint8_t actual[32] = {0};
    bool hashed = hash_pin(pin, salt, actual);
    int diff = 0;
    for (int i = 0; i < 32; ++i) diff |= (actual[i] ^ expected[i]);
    secure_zero(actual, sizeof(actual));
    secure_zero(expected, sizeof(expected));
    return hashed && (diff == 0);
}

}  // namespace

void CredVault::clear_ram_secrets() {
    for (int i = 0; i < NUM_ROOM_PROFILES; ++i) {
        ram_psk_set_[i] = false;
        ram_tok_set_[i] = false;
        secure_zero(ram_psk_[i], sizeof(ram_psk_[i]));
        secure_zero(ram_tok_[i], sizeof(ram_tok_[i]));
    }
}

bool CredVault::has_ram_secret(uint8_t profile_id, const char* kind) const {
    if (profile_id >= NUM_ROOM_PROFILES || !kind) return false;
    if (strcmp(kind, "psk") == 0) return ram_psk_set_[profile_id];
    if (strcmp(kind, "tok") == 0) return ram_tok_set_[profile_id];
    return false;
}

bool CredVault::validate_passphrase_strength(const char* passphrase, char* err_out, size_t err_len) {
    if (!passphrase) {
        if (err_out && err_len) snprintf(err_out, err_len, "Empty passphrase");
        return false;
    }
    size_t len = strlen(passphrase);
    if (len < MIN_VAULT_PASSPHRASE_LEN || len > MAX_VAULT_PASSPHRASE_LEN) {
        if (err_out && err_len) {
            snprintf(err_out, err_len, "Passphrase must be %u..%u chars",
                     static_cast<unsigned>(MIN_VAULT_PASSPHRASE_LEN),
                     static_cast<unsigned>(MAX_VAULT_PASSPHRASE_LEN));
        }
        return false;
    }
    uint8_t seen[96] = {0};
    int distinct = 0;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(passphrase[i]);
        if (c < 0x21 || c > 0x7E) {
            if (err_out && err_len) snprintf(err_out, err_len, "Use printable ASCII characters without spaces");
            return false;
        }
        if (seen[c - 0x20] == 0) {
            seen[c - 0x20] = 1;
            ++distinct;
        }
    }
    if (distinct < 4) {
        if (err_out && err_len) snprintf(err_out, err_len, "Passphrase too repetitive (need >=4 distinct chars)");
        return false;
    }
    if (err_out && err_len) snprintf(err_out, err_len, "OK");
    return true;
}

bool CredVault::begin() {
    clear_ram_secrets();
    secure_zero(active_pin_, sizeof(active_pin_));
    pin_configured_ = false;
    unlocked_ = false;
    active_slot_ = 0;

    Preferences prefs;
    if (!prefs.begin(NS_VAULT, false)) {
        return false;
    }

    if (prefs.isKey("active_slot")) {
        uint8_t slot = prefs.getUChar("active_slot", 0xFF);
        if (slot <= 1) {
            char hk[16];
            make_hdr_key(slot, hk, sizeof(hk));
            if (prefs.getBytesLength(hk) == PIN_HDR_LEN) {
                pin_configured_ = true;
                active_slot_ = slot;
                purge_slot_keys(prefs, static_cast<uint8_t>(1 - slot));
            }
        }
    } else if (prefs.getBool("pin_set", false) &&
               prefs.getBytesLength("pin_salt") == 16 &&
               prefs.getBytesLength("pin_hash") == 32) {
        // Legacy single-slot record: read-compatible on slot 0.
        pin_configured_ = true;
        active_slot_ = 0;
        purge_slot_keys(prefs, 1);
    }

    if (!pin_configured_) {
        // Purge any incomplete or legacy NVS secret blobs if no valid passphrase commit exists.
        purge_slot_keys(prefs, 0);
        purge_slot_keys(prefs, 1);
        if (prefs.isKey("pin_set")) prefs.remove("pin_set");
        if (prefs.isKey("pin_salt")) prefs.remove("pin_salt");
        if (prefs.isKey("pin_hash")) prefs.remove("pin_hash");
        if (prefs.isKey("active_slot")) prefs.remove("active_slot");
        if (prefs.isKey(AUTO_PIN_KEY)) prefs.remove(AUTO_PIN_KEY);
    }

    char auto_pin[MAX_VAULT_PASSPHRASE_LEN + 1] = {0};
    bool have_auto = pin_configured_ && prefs.isKey(AUTO_PIN_KEY) &&
                     prefs.getString(AUTO_PIN_KEY, auto_pin, sizeof(auto_pin)) > 0;
    prefs.end();

    trusted_device_ = false;
    if (have_auto && unlock_with_pin(auto_pin)) {
        trusted_device_ = true;
    }
    secure_zero(auto_pin, sizeof(auto_pin));
    return true;
}

bool CredVault::trust_device(const char* current_passphrase, RoomProfileMeta profiles[NUM_ROOM_PROFILES], char* err_out, size_t err_len) {
    static const char ALPHABET[] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789";
    constexpr size_t ALPHA_N = sizeof(ALPHABET) - 1;  // 57
    constexpr size_t GEN_LEN = 40;                    // ~233 bits
    char fresh[GEN_LEN + 1] = {0};
    for (size_t i = 0; i < GEN_LEN;) {
        uint8_t b = 0;
        esp_fill_random(&b, 1);
        if (b < (256 / ALPHA_N) * ALPHA_N) {  // rejection sampling: no modulo bias
            fresh[i++] = ALPHABET[b % ALPHA_N];
        }
    }

    bool ok;
    if (pin_configured_) {
        if (!current_passphrase || current_passphrase[0] == '\0') {
            if (trusted_device_ && unlocked_) {
                // Already trusted and auto-unlocked: rotate using the stored passphrase.
                char cur[sizeof(active_pin_)];
                snprintf(cur, sizeof(cur), "%s", active_pin_);
                ok = change_vault_pin(cur, fresh, err_out, err_len);
                secure_zero(cur, sizeof(cur));
            } else {
                if (err_out && err_len) snprintf(err_out, err_len, "Passphrase set; use 'vault trust-device CONFIRM <current>'");
                secure_zero(fresh, sizeof(fresh));
                return false;
            }
        } else {
            ok = change_vault_pin(current_passphrase, fresh, err_out, err_len);
        }
    } else {
        ok = set_vault_pin(fresh, profiles, err_out, err_len);
    }
    if (ok) {
        Preferences prefs;
        ok = prefs.begin(NS_VAULT, false) && prefs.putString(AUTO_PIN_KEY, fresh) > 0;
        prefs.end();
        if (!ok && err_out && err_len) {
            snprintf(err_out, err_len, "Vault re-keyed but auto-unlock save failed; vault stays unlocked until reboot");
        }
    }
    if (ok) {
        // Make sure the RAM copy matches what boot will read back.
        unlock_with_pin(fresh);
        trusted_device_ = true;
    }
    secure_zero(fresh, sizeof(fresh));
    return ok;
}

bool CredVault::untrust_device() {
    Preferences prefs;
    if (!prefs.begin(NS_VAULT, false)) return false;
    bool ok = !prefs.isKey(AUTO_PIN_KEY) || prefs.remove(AUTO_PIN_KEY);
    prefs.end();
    if (ok) trusted_device_ = false;
    return ok;
}

bool CredVault::derive_key_for_pin(const char* pin, const uint8_t salt[16], uint8_t out_key[32]) {
    if (!pin || pin[0] == '\0') {
        return false;
    }

    uint8_t ikm[96];
    memset(ikm, 0, sizeof(ikm));
    const size_t dom_len = strlen(VAULT_KDF_DOMAIN);
    size_t pin_len = strlen(pin);
    if (pin_len > MAX_VAULT_PASSPHRASE_LEN) pin_len = MAX_VAULT_PASSPHRASE_LEN;
    if (dom_len + pin_len > sizeof(ikm)) return false;
    memcpy(ikm, VAULT_KDF_DOMAIN, dom_len);
    memcpy(ikm + dom_len, pin, pin_len);
    const size_t ikm_len = dom_len + pin_len;

    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    int rc = mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
    if (rc == 0) {
        rc = mbedtls_pkcs5_pbkdf2_hmac(&ctx, ikm, ikm_len, salt, SALT_LEN, PBKDF2_ITERS, 32, out_key);
    }
    mbedtls_md_free(&ctx);
    secure_zero(ikm, sizeof(ikm));
    return rc == 0;
}

bool CredVault::encrypt_record_for_pin(const char* pin, const char* plaintext, uint8_t* out_blob, size_t max_blob, size_t& out_len) {
    if (!plaintext || !pin || pin[0] == '\0') return false;
    size_t plen = strlen(plaintext);
    if (plen == 0 || plen + HEADER_LEN > max_blob) return false;

    uint8_t salt[SALT_LEN];
    uint8_t iv[IV_LEN];
    uint8_t key[32];
    uint8_t tag[TAG_LEN];
    esp_fill_random(salt, SALT_LEN);
    esp_fill_random(iv, IV_LEN);

    if (!derive_key_for_pin(pin, salt, key)) return false;

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
    if (rc == 0) {
        rc = mbedtls_gcm_crypt_and_tag(
            &gcm, MBEDTLS_GCM_ENCRYPT, plen,
            iv, IV_LEN, nullptr, 0,
            reinterpret_cast<const unsigned char*>(plaintext),
            out_blob + HEADER_LEN,
            TAG_LEN, tag);
    }
    mbedtls_gcm_free(&gcm);
    secure_zero(key, sizeof(key));

    if (rc != 0) return false;
    memcpy(out_blob, salt, SALT_LEN);
    memcpy(out_blob + SALT_LEN, iv, IV_LEN);
    memcpy(out_blob + SALT_LEN + IV_LEN, tag, TAG_LEN);
    out_len = HEADER_LEN + plen;
    return true;
}

bool CredVault::decrypt_record_for_pin(const char* pin, const uint8_t* blob, size_t blob_len, char* out_plain, size_t max_plain) {
    if (!blob || !out_plain || !pin || pin[0] == '\0' || blob_len <= HEADER_LEN) return false;
    size_t clen = blob_len - HEADER_LEN;
    if (clen + 1 > max_plain) return false;

    const uint8_t* salt = blob;
    const uint8_t* iv = blob + SALT_LEN;
    const uint8_t* tag = blob + SALT_LEN + IV_LEN;
    const uint8_t* ct = blob + HEADER_LEN;

    uint8_t key[32];
    if (!derive_key_for_pin(pin, salt, key)) return false;

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
    if (rc == 0) {
        rc = mbedtls_gcm_auth_decrypt(
            &gcm, clen,
            iv, IV_LEN, nullptr, 0,
            tag, TAG_LEN,
            ct, reinterpret_cast<unsigned char*>(out_plain));
    }
    mbedtls_gcm_free(&gcm);
    secure_zero(key, sizeof(key));

    if (rc != 0) {
        secure_zero(out_plain, max_plain);
        return false;
    }
    out_plain[clen] = '\0';
    return true;
}

bool CredVault::derive_key(const uint8_t salt[16], uint8_t out_key[32]) const {
    if (!pin_configured_ || !unlocked_) return false;
    return derive_key_for_pin(active_pin_, salt, out_key);
}

bool CredVault::encrypt_record(const char* plaintext, uint8_t* out_blob, size_t max_blob, size_t& out_len) const {
    if (!pin_configured_ || !unlocked_) return false;
    return encrypt_record_for_pin(active_pin_, plaintext, out_blob, max_blob, out_len);
}

bool CredVault::decrypt_record(const uint8_t* blob, size_t blob_len, char* out_plain, size_t max_plain) const {
    if (!pin_configured_ || !unlocked_) return false;
    return decrypt_record_for_pin(active_pin_, blob, blob_len, out_plain, max_plain);
}

bool CredVault::unlock_with_pin(const char* passphrase) {
    if (!pin_configured_) {
        return false;
    }
    if (!verify_pin_against_nvs(active_slot_, passphrase)) {
        return false;
    }
    snprintf(active_pin_, sizeof(active_pin_), "%s", passphrase);
    unlocked_ = true;
    return true;
}

void CredVault::lock() {
    secure_zero(active_pin_, sizeof(active_pin_));
    clear_ram_secrets();
    unlocked_ = false;
}

bool CredVault::set_vault_pin(const char* new_passphrase, RoomProfileMeta profiles[NUM_ROOM_PROFILES], char* err_out, size_t err_len) {
    if (pin_configured_) {
        if (err_out && err_len) {
            snprintf(err_out, err_len, "Passphrase already set; use 'vault change-pin <old> <new>'");
        }
        return false;
    }
    if (!validate_passphrase_strength(new_passphrase, err_out, err_len)) {
        return false;
    }

    struct SetPinScratch {
        uint8_t hdr[PIN_HDR_LEN];
        uint8_t blobs_psk[NUM_ROOM_PROFILES][320];
        size_t blens_psk[NUM_ROOM_PROFILES];
        uint8_t blobs_tok[NUM_ROOM_PROFILES][320];
        size_t blens_tok[NUM_ROOM_PROFILES];
    };
    SetPinScratch* sc = new (std::nothrow) SetPinScratch();
    if (!sc) {
        if (err_out && err_len) snprintf(err_out, err_len, "Out of memory during vault setup");
        return false;
    }

    esp_fill_random(sc->hdr, 16);
    if (!hash_pin(new_passphrase, sc->hdr, sc->hdr + 16)) {
        secure_zero(sc, sizeof(*sc));
        delete sc;
        if (err_out && err_len) snprintf(err_out, err_len, "Failed to hash passphrase");
        return false;
    }

    for (uint8_t i = 0; i < NUM_ROOM_PROFILES; ++i) {
        if (ram_psk_set_[i] &&
            !encrypt_record_for_pin(new_passphrase, ram_psk_[i], sc->blobs_psk[i], sizeof(sc->blobs_psk[i]), sc->blens_psk[i])) {
            secure_zero(sc, sizeof(*sc));
            delete sc;
            if (err_out && err_len) snprintf(err_out, err_len, "Failed to encrypt pending PSK");
            return false;
        }
        if (ram_tok_set_[i] &&
            !encrypt_record_for_pin(new_passphrase, ram_tok_[i], sc->blobs_tok[i], sizeof(sc->blobs_tok[i]), sc->blens_tok[i])) {
            secure_zero(sc, sizeof(*sc));
            delete sc;
            if (err_out && err_len) snprintf(err_out, err_len, "Failed to encrypt pending token");
            return false;
        }
    }

    Preferences prefs;
    if (!prefs.begin(NS_VAULT, false)) {
        secure_zero(sc, sizeof(*sc));
        delete sc;
        if (err_out && err_len) snprintf(err_out, err_len, "NVS open failed; RAM secrets preserved");
        return false;
    }

    const uint8_t target_slot = 0;
    purge_slot_keys(prefs, target_slot);
    char hk[16];
    make_hdr_key(target_slot, hk, sizeof(hk));

    bool write_ok = (prefs.putBytes(hk, sc->hdr, PIN_HDR_LEN) == PIN_HDR_LEN);
    for (uint8_t i = 0; write_ok && i < NUM_ROOM_PROFILES; ++i) {
        if (ram_psk_set_[i]) {
            char ks[16];
            make_slot_secret_key(target_slot, i, "psk", ks, sizeof(ks));
            if (prefs.putBytes(ks, sc->blobs_psk[i], sc->blens_psk[i]) != sc->blens_psk[i]) {
                write_ok = false;
            }
        }
        if (write_ok && ram_tok_set_[i]) {
            char kt[16];
            make_slot_secret_key(target_slot, i, "tok", kt, sizeof(kt));
            if (prefs.putBytes(kt, sc->blobs_tok[i], sc->blens_tok[i]) != sc->blens_tok[i]) {
                write_ok = false;
            }
        }
    }

    if (write_ok) {
        // Atomic single-key commit only after verifier and all sealed secrets succeeded.
        write_ok = (prefs.putUChar("active_slot", target_slot) == 1);
    }

    if (!write_ok) {
        purge_slot_keys(prefs, target_slot);
        prefs.end();
        secure_zero(sc, sizeof(*sc));
        delete sc;
        if (err_out && err_len) snprintf(err_out, err_len, "NVS write failed; vault unchanged (RAM secrets preserved)");
        return false;
    }

    prefs.end();
    secure_zero(sc, sizeof(*sc));
    delete sc;

    active_slot_ = target_slot;
    pin_configured_ = true;
    snprintf(active_pin_, sizeof(active_pin_), "%s", new_passphrase);
    unlocked_ = true;

    for (uint8_t i = 0; i < NUM_ROOM_PROFILES; ++i) {
        bool meta_dirty = false;
        if (ram_psk_set_[i]) {
            profiles[i].has_psk = true;
            profiles[i].ram_psk = false;
            ram_psk_set_[i] = false;
            secure_zero(ram_psk_[i], sizeof(ram_psk_[i]));
            meta_dirty = true;
        }
        if (ram_tok_set_[i]) {
            profiles[i].has_token = true;
            profiles[i].ram_token = false;
            ram_tok_set_[i] = false;
            secure_zero(ram_tok_[i], sizeof(ram_tok_[i]));
            meta_dirty = true;
        }
        if (meta_dirty) {
            save_profile_meta(profiles[i]);
        }
    }

    if (err_out && err_len) snprintf(err_out, err_len, "OK");
    return true;
}

bool CredVault::change_vault_pin(const char* old_passphrase, const char* new_passphrase, char* err_out, size_t err_len) {
    if (!pin_configured_) {
        if (err_out && err_len) snprintf(err_out, err_len, "No passphrase set yet; use 'vault set-pin <passphrase>'");
        return false;
    }
    if (!verify_pin_against_nvs(active_slot_, old_passphrase)) {
        if (err_out && err_len) snprintf(err_out, err_len, "Current passphrase incorrect");
        return false;
    }
    if (!validate_passphrase_strength(new_passphrase, err_out, err_len)) {
        return false;
    }

    struct RotateScratch {
        char psk_plain[NUM_ROOM_PROFILES][128];
        char tok_plain[NUM_ROOM_PROFILES][160];
        bool has_psk[NUM_ROOM_PROFILES];
        bool has_tok[NUM_ROOM_PROFILES];
        uint8_t new_hdr[PIN_HDR_LEN];
        uint8_t blobs_psk[NUM_ROOM_PROFILES][320];
        size_t blens_psk[NUM_ROOM_PROFILES];
        uint8_t blobs_tok[NUM_ROOM_PROFILES][320];
        size_t blens_tok[NUM_ROOM_PROFILES];
        uint8_t read_blob[320];
    };
    RotateScratch* sc = new (std::nothrow) RotateScratch();
    if (!sc) {
        if (err_out && err_len) snprintf(err_out, err_len, "Out of memory during passphrase rotation");
        return false;
    }

    // Read & decrypt all committed secrets from active_slot_ without mutating member state.
    {
        Preferences ro;
        if (!ro.begin(NS_VAULT, true)) {
            secure_zero(sc, sizeof(*sc));
            delete sc;
            if (err_out && err_len) snprintf(err_out, err_len, "NVS read open failed; vault unchanged");
            return false;
        }
        for (uint8_t i = 0; i < NUM_ROOM_PROFILES; ++i) {
            char ks[16], kt[16];
            make_slot_secret_key(active_slot_, i, "psk", ks, sizeof(ks));
            make_slot_secret_key(active_slot_, i, "tok", kt, sizeof(kt));
            if (ro.isKey(ks)) {
                size_t bl = ro.getBytes(ks, sc->read_blob, sizeof(sc->read_blob));
                if (bl == 0 || !decrypt_record_for_pin(old_passphrase, sc->read_blob, bl, sc->psk_plain[i], sizeof(sc->psk_plain[i]))) {
                    ro.end();
                    secure_zero(sc, sizeof(*sc));
                    delete sc;
                    if (err_out && err_len) snprintf(err_out, err_len, "Failed to decrypt existing PSK; vault unchanged");
                    return false;
                }
                sc->has_psk[i] = true;
            }
            if (ro.isKey(kt)) {
                size_t bl = ro.getBytes(kt, sc->read_blob, sizeof(sc->read_blob));
                if (bl == 0 || !decrypt_record_for_pin(old_passphrase, sc->read_blob, bl, sc->tok_plain[i], sizeof(sc->tok_plain[i]))) {
                    ro.end();
                    secure_zero(sc, sizeof(*sc));
                    delete sc;
                    if (err_out && err_len) snprintf(err_out, err_len, "Failed to decrypt existing token; vault unchanged");
                    return false;
                }
                sc->has_tok[i] = true;
            }
        }
        ro.end();
    }

    esp_fill_random(sc->new_hdr, 16);
    if (!hash_pin(new_passphrase, sc->new_hdr, sc->new_hdr + 16)) {
        secure_zero(sc, sizeof(*sc));
        delete sc;
        if (err_out && err_len) snprintf(err_out, err_len, "Failed to hash new passphrase");
        return false;
    }

    bool enc_ok = true;
    for (uint8_t i = 0; i < NUM_ROOM_PROFILES; ++i) {
        if (sc->has_psk[i] &&
            !encrypt_record_for_pin(new_passphrase, sc->psk_plain[i], sc->blobs_psk[i], sizeof(sc->blobs_psk[i]), sc->blens_psk[i])) {
            enc_ok = false;
        }
        if (sc->has_tok[i] &&
            !encrypt_record_for_pin(new_passphrase, sc->tok_plain[i], sc->blobs_tok[i], sizeof(sc->blobs_tok[i]), sc->blens_tok[i])) {
            enc_ok = false;
        }
    }
    secure_zero(sc->psk_plain, sizeof(sc->psk_plain));
    secure_zero(sc->tok_plain, sizeof(sc->tok_plain));
    if (!enc_ok) {
        secure_zero(sc, sizeof(*sc));
        delete sc;
        if (err_out && err_len) snprintf(err_out, err_len, "Re-encryption failed; vault unchanged");
        return false;
    }

    Preferences prefs;
    if (!prefs.begin(NS_VAULT, false)) {
        secure_zero(sc, sizeof(*sc));
        delete sc;
        if (err_out && err_len) snprintf(err_out, err_len, "NVS open failed; vault unchanged");
        return false;
    }

    // Stage into the inactive slot while active_slot_ remains untouched.
    const uint8_t prev_slot = active_slot_;
    const uint8_t next_slot = static_cast<uint8_t>(1 - prev_slot);
    purge_slot_keys(prefs, next_slot);

    char next_hk[16];
    make_hdr_key(next_slot, next_hk, sizeof(next_hk));
    bool write_ok = (prefs.putBytes(next_hk, sc->new_hdr, PIN_HDR_LEN) == PIN_HDR_LEN);

    for (uint8_t i = 0; write_ok && i < NUM_ROOM_PROFILES; ++i) {
        if (sc->has_psk[i]) {
            char ks[16];
            make_slot_secret_key(next_slot, i, "psk", ks, sizeof(ks));
            if (prefs.putBytes(ks, sc->blobs_psk[i], sc->blens_psk[i]) != sc->blens_psk[i]) {
                write_ok = false;
            }
        }
        if (write_ok && sc->has_tok[i]) {
            char kt[16];
            make_slot_secret_key(next_slot, i, "tok", kt, sizeof(kt));
            if (prefs.putBytes(kt, sc->blobs_tok[i], sc->blens_tok[i]) != sc->blens_tok[i]) {
                write_ok = false;
            }
        }
    }

    if (write_ok) {
        // Single atomic slot switch commits rotated verifier + all re-wrapped secrets together.
        write_ok = (prefs.putUChar("active_slot", next_slot) == 1);
    }

    if (!write_ok) {
        purge_slot_keys(prefs, next_slot);
        prefs.end();
        secure_zero(sc, sizeof(*sc));
        delete sc;
        if (err_out && err_len) snprintf(err_out, err_len, "NVS write failed during rotation; previous passphrase/secrets preserved");
        return false;
    }

    // Best-effort cleanup of superseded slot keys (active_slot already points to next_slot).
    purge_slot_keys(prefs, prev_slot);
    if (prefs.isKey("pin_set")) prefs.remove("pin_set");
    if (prefs.isKey("pin_salt")) prefs.remove("pin_salt");
    if (prefs.isKey("pin_hash")) prefs.remove("pin_hash");
    prefs.end();

    secure_zero(sc, sizeof(*sc));
    delete sc;

    active_slot_ = next_slot;
    if (unlocked_) {
        snprintf(active_pin_, sizeof(active_pin_), "%s", new_passphrase);
    }
    if (err_out && err_len) snprintf(err_out, err_len, "OK");
    return true;
}

bool CredVault::store_secret(uint8_t profile_id, const char* kind, const char* plaintext, bool* persisted_to_nvs_out) {
    if (persisted_to_nvs_out) *persisted_to_nvs_out = false;
    if (profile_id >= NUM_ROOM_PROFILES || !kind || !plaintext || plaintext[0] == '\0') return false;

    const bool is_psk = (strcmp(kind, "psk") == 0);
    const bool is_tok = (strcmp(kind, "tok") == 0);
    if (!is_psk && !is_tok) return false;

    if (!pin_configured_) {
        // Never seal to NVS with MAC-only key; hold ephemeral secret in RAM only.
        size_t plen = strlen(plaintext);
        if (is_psk) {
            if (plen >= sizeof(ram_psk_[profile_id])) return false;
            snprintf(ram_psk_[profile_id], sizeof(ram_psk_[profile_id]), "%s", plaintext);
            ram_psk_set_[profile_id] = true;
        } else {
            if (plen >= sizeof(ram_tok_[profile_id])) return false;
            snprintf(ram_tok_[profile_id], sizeof(ram_tok_[profile_id]), "%s", plaintext);
            ram_tok_set_[profile_id] = true;
        }
        if (persisted_to_nvs_out) *persisted_to_nvs_out = false;
        return true;
    }

    if (!unlocked_) return false;

    uint8_t blob[320];
    size_t blob_len = 0;
    if (!encrypt_record(plaintext, blob, sizeof(blob), blob_len)) return false;

    char key[16];
    make_slot_secret_key(active_slot_, profile_id, kind, key, sizeof(key));
    Preferences prefs;
    if (!prefs.begin(NS_VAULT, false)) {
        secure_zero(blob, sizeof(blob));
        return false;
    }
    size_t written = prefs.putBytes(key, blob, blob_len);
    prefs.end();
    secure_zero(blob, sizeof(blob));
    if (written == blob_len) {
        if (persisted_to_nvs_out) *persisted_to_nvs_out = true;
        return true;
    }
    return false;
}

bool CredVault::load_secret(uint8_t profile_id, const char* kind, char* out_buf, size_t out_sz) {
    if (profile_id >= NUM_ROOM_PROFILES || !kind || !out_buf || out_sz == 0) return false;
    secure_zero(out_buf, out_sz);

    if (!pin_configured_) {
        if (strcmp(kind, "psk") == 0 && ram_psk_set_[profile_id]) {
            if (strlen(ram_psk_[profile_id]) >= out_sz) return false;
            snprintf(out_buf, out_sz, "%s", ram_psk_[profile_id]);
            return true;
        }
        if (strcmp(kind, "tok") == 0 && ram_tok_set_[profile_id]) {
            if (strlen(ram_tok_[profile_id]) >= out_sz) return false;
            snprintf(out_buf, out_sz, "%s", ram_tok_[profile_id]);
            return true;
        }
        return false;
    }

    if (!unlocked_) return false;

    char key[16];
    make_slot_secret_key(active_slot_, profile_id, kind, key, sizeof(key));
    Preferences prefs;
    if (!prefs.begin(NS_VAULT, true)) return false;
    uint8_t blob[320];
    size_t blen = prefs.getBytes(key, blob, sizeof(blob));
    prefs.end();
    if (blen == 0) {
        secure_zero(blob, sizeof(blob));
        return false;
    }
    bool ok = decrypt_record(blob, blen, out_buf, out_sz);
    secure_zero(blob, sizeof(blob));
    return ok;
}

bool CredVault::clear_secrets(uint8_t profile_id) {
    if (profile_id >= NUM_ROOM_PROFILES) return false;
    ram_psk_set_[profile_id] = false;
    ram_tok_set_[profile_id] = false;
    secure_zero(ram_psk_[profile_id], sizeof(ram_psk_[profile_id]));
    secure_zero(ram_tok_[profile_id], sizeof(ram_tok_[profile_id]));

    Preferences prefs;
    if (!prefs.begin(NS_VAULT, false)) return false;
    bool ok = true;
    for (uint8_t s = 0; s < 2; ++s) {
        char k1[16], k2[16];
        make_slot_secret_key(s, profile_id, "psk", k1, sizeof(k1));
        make_slot_secret_key(s, profile_id, "tok", k2, sizeof(k2));
        if (prefs.isKey(k1) && !prefs.remove(k1)) ok = false;
        if (prefs.isKey(k2) && !prefs.remove(k2)) ok = false;
    }
    prefs.end();
    return ok;
}

bool CredVault::wipe_secrets_only() {
    Preferences pv;
    if (!pv.begin(NS_VAULT, false)) {
        return false;
    }
    bool cleared = pv.clear();
    pv.end();
    if (!cleared) {
        return false;
    }
    clear_ram_secrets();
    secure_zero(active_pin_, sizeof(active_pin_));
    pin_configured_ = false;
    trusted_device_ = false;
    unlocked_ = false;
    active_slot_ = 0;
    return true;
}

bool CredVault::wipe_all() {
    if (!wipe_secrets_only()) {
        return false;
    }
    Preferences pc;
    if (!pc.begin(NS_CFG, false)) {
        return false;
    }
    bool cleared = pc.clear();
    pc.end();
    return cleared;
}

bool CredVault::store_ca_pem(uint8_t profile_id, const char* pem) {
    if (profile_id >= NUM_ROOM_PROFILES || !pem) return false;
    char key[16];
    snprintf(key, sizeof(key), "p%u_ca", static_cast<unsigned>(profile_id));
    Preferences prefs;
    if (!prefs.begin(NS_CFG, false)) return false;
    size_t w = prefs.putString(key, pem);
    prefs.end();
    return w > 0;
}

bool CredVault::load_ca_pem(uint8_t profile_id, char* out_buf, size_t out_sz) {
    if (profile_id >= NUM_ROOM_PROFILES || !out_buf || out_sz == 0) return false;
    char key[16];
    snprintf(key, sizeof(key), "p%u_ca", static_cast<unsigned>(profile_id));
    Preferences prefs;
    if (!prefs.begin(NS_CFG, true)) return false;
    String s = prefs.getString(key, "");
    prefs.end();
    if (s.length() == 0 || s.length() >= out_sz) return false;
    snprintf(out_buf, out_sz, "%s", s.c_str());
    return true;
}

bool CredVault::load_profiles(RoomProfileMeta out[NUM_ROOM_PROFILES], int8_t& active_profile) {
    init_default_room_profiles(out);
    active_profile = -1;

    Preferences pv;
    bool has_pv = pv.begin(NS_VAULT, true);

    Preferences pc;
    bool has_pc = pc.begin(NS_CFG, true);
    if (has_pc) {
        active_profile = static_cast<int8_t>(pc.getChar("active_p", -1));
        if (active_profile < -1 || active_profile >= NUM_ROOM_PROFILES) active_profile = -1;
    }

    for (uint8_t i = 0; i < NUM_ROOM_PROFILES; ++i) {
        if (has_pc) {
            char k[20];
            snprintf(k, sizeof(k), "p%u_meta", i);
            if (pc.getBytesLength(k) == sizeof(RoomProfileMeta)) {
                pc.getBytes(k, &out[i], sizeof(RoomProfileMeta));
            }
            snprintf(k, sizeof(k), "p%u_ca", i);
            out[i].has_ca_pem = pc.isKey(k);
        }
        if (pin_configured_ && has_pv) {
            char ks[16], kt[16];
            make_slot_secret_key(active_slot_, i, "psk", ks, sizeof(ks));
            make_slot_secret_key(active_slot_, i, "tok", kt, sizeof(kt));
            out[i].has_psk = pv.isKey(ks);
            out[i].has_token = pv.isKey(kt);
        } else {
            out[i].has_psk = false;
            out[i].has_token = false;
        }
        out[i].ram_psk = ram_psk_set_[i];
        out[i].ram_token = ram_tok_set_[i];
    }

    if (has_pc) pc.end();
    if (has_pv) pv.end();
    return true;
}

bool CredVault::save_profile_meta(const RoomProfileMeta& meta) {
    if (meta.id >= NUM_ROOM_PROFILES) return false;
    Preferences pc;
    if (!pc.begin(NS_CFG, false)) return false;
    char k[20];
    snprintf(k, sizeof(k), "p%u_meta", meta.id);
    size_t w = pc.putBytes(k, &meta, sizeof(RoomProfileMeta));
    pc.end();
    return w == sizeof(RoomProfileMeta);
}

bool CredVault::save_active_profile(int8_t profile_idx) {
    Preferences pc;
    if (!pc.begin(NS_CFG, false)) return false;
    size_t w = pc.putChar("active_p", profile_idx);
    pc.end();
    return w == 1;
}

bool CredVault::load_display_config(DisplayConfig& out) {
    out = DisplayConfig{};
#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
    DisplayHAL::load_preset_template("m5sticks3", out);
#else
    out.variant = static_cast<DisplayVariant>(DISPLAY_DEFAULT_VARIANT);
    out.verified = (DISPLAY_DEFAULT_VERIFIED != 0);
#endif

    Preferences pd;
    if (pd.begin(NS_DISP, true)) {
        if (pd.getBytesLength("disp_cfg") == sizeof(DisplayConfig)) {
            pd.getBytes("disp_cfg", &out, sizeof(DisplayConfig));
        }
        pd.end();
    }
    return true;
}

bool CredVault::save_display_config(const DisplayConfig& cfg) {
    Preferences pd;
    if (!pd.begin(NS_DISP, false)) return false;
    size_t w = pd.putBytes("disp_cfg", &cfg, sizeof(DisplayConfig));
    pd.end();
    return w == sizeof(DisplayConfig);
}

bool CredVault::load_theme(FactionTheme& out) {
    out = THEME_AUTO;
    Preferences pc;
    if (pc.begin(NS_CFG, true)) {
        out = static_cast<FactionTheme>(pc.getUChar("theme", THEME_AUTO));
        pc.end();
    }
    if (out > THEME_IMPERIAL) out = THEME_AUTO;
    return true;
}

bool CredVault::save_theme(FactionTheme t) {
    Preferences pc;
    if (!pc.begin(NS_CFG, false)) return false;
    size_t w = pc.putUChar("theme", static_cast<uint8_t>(t));
    pc.end();
    return w == 1;
}

}  // namespace llm
