#pragma once

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <map>
#include <string>
#include <vector>

struct HostNvsStore {
    static std::map<std::string, std::map<std::string, std::vector<uint8_t>>>& db() {
        static std::map<std::string, std::map<std::string, std::vector<uint8_t>>> inst;
        return inst;
    }
    static std::string& fail_begin_ns() {
        static std::string s;
        return s;
    }
    static std::string& fail_write_key() {
        static std::string s;
        return s;
    }
    static int& fail_write_countdown() {
        static int c = -1;
        return c;
    }
    static std::string& fail_clear_ns() {
        static std::string s;
        return s;
    }
    static void clear_faults() {
        fail_begin_ns().clear();
        fail_write_key().clear();
        fail_write_countdown() = -1;
        fail_clear_ns().clear();
    }
    static void clear_all() {
        db().clear();
        clear_faults();
    }
};

class Preferences {
public:
    bool begin(const char* name, bool readOnly = false) {
        (void)readOnly;
        ns_ = name ? name : "";
        if (!HostNvsStore::fail_begin_ns().empty() && ns_ == HostNvsStore::fail_begin_ns()) {
            open_ = false;
            return false;
        }
        open_ = true;
        return true;
    }
    void end() { open_ = false; }
    bool clear() {
        if (!open_) return false;
        if (!HostNvsStore::fail_clear_ns().empty() && ns_ == HostNvsStore::fail_clear_ns()) {
            return false;
        }
        HostNvsStore::db()[ns_].clear();
        return true;
    }
    bool remove(const char* key) {
        if (!open_ || !key) return false;
        HostNvsStore::db()[ns_].erase(key);
        return true;
    }
    bool isKey(const char* key) {
        if (!open_ || !key) return false;
        auto& m = HostNvsStore::db()[ns_];
        return m.find(key) != m.end();
    }
    size_t getBytesLength(const char* key) {
        if (!open_ || !key) return 0;
        auto& m = HostNvsStore::db()[ns_];
        auto it = m.find(key);
        return (it == m.end()) ? 0 : it->second.size();
    }
    size_t putBytes(const char* key, const void* value, size_t len) {
        if (!open_ || !key || !value) return 0;
        if (!HostNvsStore::fail_write_key().empty() && HostNvsStore::fail_write_key() == key) {
            return 0;
        }
        if (HostNvsStore::fail_write_countdown() > 0) {
            --HostNvsStore::fail_write_countdown();
            if (HostNvsStore::fail_write_countdown() == 0) {
                HostNvsStore::fail_write_countdown() = -1;
                return 0;
            }
        }
        const uint8_t* p = static_cast<const uint8_t*>(value);
        HostNvsStore::db()[ns_][key] = std::vector<uint8_t>(p, p + len);
        return len;
    }
    size_t getBytes(const char* key, void* buf, size_t maxLen) {
        if (!open_ || !key || !buf) return 0;
        auto& m = HostNvsStore::db()[ns_];
        auto it = m.find(key);
        if (it == m.end() || it->second.size() > maxLen) return 0;
        memcpy(buf, it->second.data(), it->second.size());
        return it->second.size();
    }
    bool putBool(const char* key, bool value) {
        uint8_t b = value ? 1 : 0;
        return putBytes(key, &b, 1) == 1;
    }
    bool getBool(const char* key, bool defaultValue = false) {
        uint8_t b = 0;
        return getBytes(key, &b, 1) == 1 ? (b != 0) : defaultValue;
    }
    size_t putChar(const char* key, int8_t value) {
        return putBytes(key, &value, 1);
    }
    int8_t getChar(const char* key, int8_t defaultValue = 0) {
        int8_t v = 0;
        return getBytes(key, &v, 1) == 1 ? v : defaultValue;
    }
    size_t putUChar(const char* key, uint8_t value) {
        return putBytes(key, &value, 1);
    }
    uint8_t getUChar(const char* key, uint8_t defaultValue = 0) {
        uint8_t v = 0;
        return getBytes(key, &v, 1) == 1 ? v : defaultValue;
    }
    size_t putString(const char* key, const char* value) {
        if (!value) return 0;
        return putBytes(key, value, strlen(value) + 1);
    }
    String getString(const char* key, const char* defaultValue = "") {
        auto& m = HostNvsStore::db()[ns_];
        auto it = m.find(key ? key : "");
        if (it == m.end() || it->second.empty()) return String(defaultValue);
        return String(reinterpret_cast<const char*>(it->second.data()));
    }
    // Arduino-ESP32 semantics: copies into value, returns stored length incl. NUL, 0 on miss/too small.
    size_t getString(const char* key, char* value, size_t maxLen) {
        auto& m = HostNvsStore::db()[ns_];
        auto it = m.find(key ? key : "");
        if (it == m.end() || it->second.empty() || it->second.size() > maxLen || !value) return 0;
        memcpy(value, it->second.data(), it->second.size());
        return it->second.size();
    }

private:
    std::string ns_;
    bool open_ = false;
};
