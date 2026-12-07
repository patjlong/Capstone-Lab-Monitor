#pragma once

#include <stdint.h>
#include <stddef.h>

struct TwoWire {
    void begin(int8_t, int8_t, uint32_t) {}
    void end() {}
    void beginTransmission(uint8_t) {}
    size_t write(uint8_t) { return 1; }
    size_t write(const uint8_t*, size_t n) { return n; }
    uint8_t endTransmission() { return 0; }
};

extern TwoWire Wire;
