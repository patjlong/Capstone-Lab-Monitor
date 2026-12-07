#pragma once

#include <stdint.h>
#include <stddef.h>

#define MSBFIRST 1
#define SPI_MODE0 0

struct SPISettings {
    SPISettings(uint32_t, int, int) {}
};

struct SPIClass {
    void begin(int8_t, int8_t, int8_t, int8_t) {}
    void end() {}
    void beginTransaction(SPISettings) {}
    void endTransaction() {}
    uint8_t transfer(uint8_t) { return 0; }
    void writeBytes(const uint8_t*, size_t) {}
};

extern SPIClass SPI;
