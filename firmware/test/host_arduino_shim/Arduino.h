#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <string>

#define F(x) x

#ifndef FW_VERSION
#define FW_VERSION "1.2.0"
#endif

class String {
public:
    String() = default;
    String(const char* s) : s_(s ? s : "") {}
    const char* c_str() const { return s_.c_str(); }
    size_t length() const { return s_.size(); }
private:
    std::string s_;
};

class MockSerial {
public:
    std::string rx;
    size_t rx_pos = 0;
    std::string tx;

    void begin(unsigned long) {}
    void feed_input(const char* s) { rx += (s ? s : ""); }
    void clear_output() { tx.clear(); }

    int available() {
        return static_cast<int>(rx.size() - rx_pos);
    }
    int read() {
        if (rx_pos >= rx.size()) return -1;
        return static_cast<unsigned char>(rx[rx_pos++]);
    }
    size_t print(const char* s) {
        if (!s) return 0;
        tx += s;
        return strlen(s);
    }
    size_t println() {
        tx += '\n';
        return 1;
    }
    size_t println(const char* s) {
        size_t n = print(s);
        tx += '\n';
        return n + 1;
    }
    int printf(const char* fmt, ...) {
        char buf[1024];
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        if (n > 0) tx.append(buf, static_cast<size_t>(n) < sizeof(buf) ? static_cast<size_t>(n) : sizeof(buf) - 1);
        return n;
    }
};

extern MockSerial Serial;

#ifndef OUTPUT
#define OUTPUT 1
#endif
#ifndef HIGH
#define HIGH 1
#endif
#ifndef LOW
#define LOW 0
#endif

inline uint32_t millis() { return 0; }
inline void delay(uint32_t) {}
inline void pinMode(uint8_t, uint8_t) {}
inline void digitalWrite(uint8_t, uint8_t) {}

class EspClass {
public:
    uint64_t getEfuseMac() const { return 0x112233445566ULL; }
};
extern EspClass ESP;

inline void esp_fill_random(void* buf, size_t len) {
    static uint32_t s = 0x13579BDFUL;
    uint8_t* p = static_cast<uint8_t*>(buf);
    for (size_t i = 0; i < len; ++i) {
        s = s * 1664525UL + 1013904223UL;
        p[i] = static_cast<uint8_t>((s >> 24) ^ (i * 17));
    }
}
