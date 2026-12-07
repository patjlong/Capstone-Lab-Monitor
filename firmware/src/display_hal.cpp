#include "display_hal.h"
#include "ui_fonts.h"

#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <stdlib.h>
#include <string.h>

#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
#include <M5Unified.h>
#endif

namespace llm {

namespace {

static const uint8_t FONT5X7[][5] = {
    {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},
    {0x14,0x7F,0x14,0x7F,0x14},{0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},
    {0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},{0x00,0x1C,0x22,0x41,0x00},
    {0x00,0x41,0x22,0x1C,0x00},{0x08,0x2A,0x1C,0x2A,0x08},{0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},
    {0x20,0x10,0x08,0x04,0x02},{0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},{0x18,0x14,0x12,0x7F,0x10},
    {0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},
    {0x00,0x56,0x36,0x00,0x00},{0x00,0x08,0x14,0x22,0x41},{0x14,0x14,0x14,0x14,0x14},
    {0x41,0x22,0x14,0x08,0x00},{0x02,0x01,0x51,0x09,0x06},{0x32,0x49,0x79,0x41,0x3E},
    {0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x01,0x01},
    {0x3E,0x41,0x41,0x51,0x32},{0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},
    {0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x04,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31},{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F},{0x7F,0x20,0x18,0x20,0x7F},{0x63,0x14,0x08,0x14,0x63},
    {0x03,0x04,0x78,0x04,0x03},{0x61,0x51,0x49,0x45,0x43},{0x00,0x00,0x7F,0x41,0x41},
    {0x02,0x04,0x08,0x10,0x20},{0x41,0x41,0x7F,0x00,0x00},{0x04,0x02,0x01,0x02,0x04},
    {0x40,0x40,0x40,0x40,0x40},{0x00,0x01,0x02,0x04,0x00},{0x20,0x54,0x54,0x54,0x78},
    {0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},{0x38,0x44,0x44,0x48,0x7F},
    {0x38,0x54,0x54,0x54,0x18},{0x08,0x7E,0x09,0x01,0x02},{0x08,0x14,0x54,0x54,0x3C},
    {0x7F,0x08,0x04,0x04,0x78},{0x00,0x44,0x7D,0x40,0x00},{0x20,0x40,0x44,0x3D,0x00},
    {0x00,0x7F,0x10,0x28,0x44},{0x00,0x41,0x7F,0x40,0x00},{0x7C,0x04,0x18,0x04,0x78},
    {0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},{0x7C,0x14,0x14,0x14,0x08},
    {0x08,0x14,0x14,0x18,0x7C},{0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},
    {0x04,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},
    {0x3C,0x40,0x30,0x40,0x3C},{0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},
    {0x44,0x64,0x54,0x4C,0x44},{0x00,0x08,0x36,0x41,0x00},{0x00,0x00,0x7F,0x00,0x00},
    {0x00,0x41,0x36,0x08,0x00},{0x08,0x08,0x2A,0x1C,0x08}
};

SPIClass* g_spi = &SPI;

#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
M5Canvas g_sprite(&M5.Display);
bool g_sprite_ready = false;
#endif

inline uint16_t bswap16(uint16_t v) {
    return static_cast<uint16_t>((v >> 8) | (v << 8));
}

}  // namespace

const char* DisplayHAL::variant_name(DisplayVariant v) {
    switch (v) {
        case DISPLAY_NONE: return "none (USB Serial only)";
        case DISPLAY_ST7789_SPI: return "st7789_spi";
        case DISPLAY_ILI9341_SPI: return "ili9341_spi";
        case DISPLAY_ST7735_SPI: return "st7735_spi";
        case DISPLAY_SSD1306_I2C: return "ssd1306_i2c";
        case DISPLAY_M5STICKS3: return "m5sticks3_st7789p3";
        default: return "unknown";
    }
}

bool DisplayHAL::is_sprite_ready() const {
#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
    return g_sprite_ready;
#else
    return false;
#endif
}

bool DisplayHAL::uses_full_sprite() const {
    return cfg_.variant == DISPLAY_M5STICKS3 || cfg_.variant == DISPLAY_SSD1306_I2C;
}

bool DisplayHAL::load_preset_template(const char* name, DisplayConfig& out) {
    if (!name) return false;
    DisplayConfig c;
    c.verified = false;
    if (strcmp(name, "none") == 0) {
        c.variant = DISPLAY_NONE;
        snprintf(c.preset_name, sizeof(c.preset_name), "none");
        c.width = 240;
        c.height = 135;
        out = c;
        return true;
    }
    if (strcmp(name, "m5sticks3") == 0) {
        c.variant = DISPLAY_M5STICKS3;
        c.verified = true;
        snprintf(c.preset_name, sizeof(c.preset_name), "m5sticks3");
        c.width = 240;
        c.height = 135;
        c.rotation = 1;
        out = c;
        return true;
    }
    if (strcmp(name, "waveshare_s3_169") == 0) {
        c.variant = DISPLAY_ST7789_SPI;
        snprintf(c.preset_name, sizeof(c.preset_name), "waveshare_s3_169");
        c.width = 240; c.height = 280; c.y_offset = 20; c.invert_colors = true;
        c.pin_sclk = 6; c.pin_mosi = 7; c.pin_cs = 5; c.pin_dc = 4; c.pin_rst = 8; c.pin_bl = 15;
        out = c;
        return true;
    }
    if (strcmp(name, "devkit_st7789_240") == 0) {
        c.variant = DISPLAY_ST7789_SPI;
        snprintf(c.preset_name, sizeof(c.preset_name), "devkit_st7789_240");
        c.width = 240; c.height = 240; c.invert_colors = true;
        c.pin_mosi = 11; c.pin_sclk = 12; c.pin_cs = 10; c.pin_dc = 9; c.pin_rst = 8; c.pin_bl = 14;
        out = c;
        return true;
    }
    if (strcmp(name, "devkit_ili9341_320") == 0) {
        c.variant = DISPLAY_ILI9341_SPI;
        snprintf(c.preset_name, sizeof(c.preset_name), "devkit_ili9341_320");
        c.width = 320; c.height = 240; c.rotation = 1; c.invert_colors = false;
        c.pin_mosi = 11; c.pin_sclk = 12; c.pin_cs = 10; c.pin_dc = 9; c.pin_rst = 8; c.pin_bl = 14;
        out = c;
        return true;
    }
    if (strcmp(name, "devkit_st7735_160") == 0) {
        c.variant = DISPLAY_ST7735_SPI;
        snprintf(c.preset_name, sizeof(c.preset_name), "devkit_st7735_160");
        c.width = 160; c.height = 128; c.rotation = 1; c.invert_colors = false;
        c.pin_mosi = 11; c.pin_sclk = 12; c.pin_cs = 10; c.pin_dc = 9; c.pin_rst = 8; c.pin_bl = 14;
        out = c;
        return true;
    }
    if (strcmp(name, "devkit_ssd1306_i2c") == 0) {
        c.variant = DISPLAY_SSD1306_I2C;
        snprintf(c.preset_name, sizeof(c.preset_name), "devkit_ssd1306_i2c");
        c.width = 128; c.height = 64; c.pin_sda = 8; c.pin_scl = 9; c.i2c_addr = 0x3C;
        out = c;
        return true;
    }
    return false;
}

bool DisplayHAL::begin(const DisplayConfig& cfg) {
    end();
    cfg_ = cfg;
    cur_y0_ = 0;
    cur_h_ = 0;

    if (cfg_.variant == DISPLAY_M5STICKS3) {
#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
        if (!cfg_.verified) {
            active_ = false;
            return false;
        }
        // Require native StickS3 board & display detection before touching LCD/sprite state.
        if (M5.getBoard() != m5::board_t::board_M5StickS3 ||
            M5.Display.getBoard() != m5gfx::board_t::board_M5StickS3) {
            active_ = false;
            return false;
        }
        M5.Display.setRotation(cfg_.rotation & 3);
        const int dw = M5.Display.width();
        const int dh = M5.Display.height();
        if (dw <= 0 || dh <= 0 || dw > STRIP_MAX_W || dh > 320) {
            active_ = false;
            return false;
        }
        cfg_.width = static_cast<uint16_t>(dw);
        cfg_.height = static_cast<uint16_t>(dh);
        g_sprite.deleteSprite();
        g_sprite.setColorDepth(16);
        g_sprite_ready = (g_sprite.createSprite(cfg_.width, cfg_.height) != nullptr);
        if (!g_sprite_ready) {
            g_sprite.deleteSprite();
            active_ = false;
            return false;
        }
        M5.Display.setBrightness(210);
        active_ = true;
        return true;
#else
        active_ = false;
        return false;
#endif
    }

    if (cfg_.variant == DISPLAY_NONE || !cfg_.verified) {
        active_ = false;
        return false;
    }
    if (cfg_.width == 0 || cfg_.height == 0 || cfg_.width > STRIP_MAX_W) {
        active_ = false;
        return false;
    }

    if (cfg_.variant == DISPLAY_SSD1306_I2C) {
        if (cfg_.width > 128 || cfg_.height > 64 || cfg_.pin_sda < 0 || cfg_.pin_scl < 0) {
            active_ = false;
            return false;
        }
        Wire.begin(cfg_.pin_sda, cfg_.pin_scl, 400000UL);
        init_ssd1306();
        active_ = true;
        return true;
    }

    if (cfg_.pin_mosi < 0 || cfg_.pin_sclk < 0 || cfg_.pin_cs < 0 || cfg_.pin_dc < 0) {
        active_ = false;
        return false;
    }
    pinMode(cfg_.pin_cs, OUTPUT);
    digitalWrite(cfg_.pin_cs, HIGH);
    pinMode(cfg_.pin_dc, OUTPUT);
    digitalWrite(cfg_.pin_dc, HIGH);

    if (cfg_.pin_rst >= 0) {
        pinMode(cfg_.pin_rst, OUTPUT);
        digitalWrite(cfg_.pin_rst, HIGH);
        delay(10);
        digitalWrite(cfg_.pin_rst, LOW);
        delay(20);
        digitalWrite(cfg_.pin_rst, HIGH);
        delay(120);
    }

    g_spi->begin(cfg_.pin_sclk, -1, cfg_.pin_mosi, cfg_.pin_cs);
    if (cfg_.variant == DISPLAY_ST7789_SPI) init_st7789();
    else if (cfg_.variant == DISPLAY_ILI9341_SPI) init_ili9341();
    else if (cfg_.variant == DISPLAY_ST7735_SPI) init_st7735();

    if (cfg_.pin_bl >= 0) {
        pinMode(cfg_.pin_bl, OUTPUT);
        digitalWrite(cfg_.pin_bl, HIGH);
    }

    active_ = true;
    return true;
}

void DisplayHAL::end() {
#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
    if (cfg_.variant == DISPLAY_M5STICKS3 || g_sprite_ready) {
        if (g_sprite_ready) {
            g_sprite.deleteSprite();
            g_sprite_ready = false;
        }
        if (cfg_.variant == DISPLAY_M5STICKS3) {
            active_ = false;
            cur_y0_ = 0;
            cur_h_ = 0;
            return;
        }
    }
#endif
    if (active_) {
        if (cfg_.variant == DISPLAY_SSD1306_I2C) {
            Wire.end();
        } else if (cfg_.variant != DISPLAY_NONE) {
            if (cfg_.pin_bl >= 0) digitalWrite(cfg_.pin_bl, LOW);
            g_spi->end();
        }
    }
    active_ = false;
    cur_y0_ = 0;
    cur_h_ = 0;
}

void DisplayHAL::write_cmd(uint8_t cmd) {
    g_spi->beginTransaction(SPISettings(cfg_.spi_hz, MSBFIRST, SPI_MODE0));
    digitalWrite(cfg_.pin_dc, LOW);
    digitalWrite(cfg_.pin_cs, LOW);
    g_spi->transfer(cmd);
    digitalWrite(cfg_.pin_cs, HIGH);
    g_spi->endTransaction();
}

void DisplayHAL::write_data_byte(uint8_t d) {
    g_spi->beginTransaction(SPISettings(cfg_.spi_hz, MSBFIRST, SPI_MODE0));
    digitalWrite(cfg_.pin_dc, HIGH);
    digitalWrite(cfg_.pin_cs, LOW);
    g_spi->transfer(d);
    digitalWrite(cfg_.pin_cs, HIGH);
    g_spi->endTransaction();
}

void DisplayHAL::init_st7789() {
    static const uint8_t mad[4] = {0x00, 0x60, 0xC0, 0xA0};
    write_cmd(0x01); delay(150);
    write_cmd(0x11); delay(120);
    write_cmd(0x3A); write_data_byte(0x55);
    write_cmd(0x36); write_data_byte(mad[cfg_.rotation & 3]);
    write_cmd(cfg_.invert_colors ? 0x21 : 0x20);
    write_cmd(0x13);
    write_cmd(0x29); delay(40);
}

void DisplayHAL::init_ili9341() {
    static const uint8_t mad[4] = {0x48, 0x28, 0x88, 0xE8};
    write_cmd(0x01); delay(150);
    write_cmd(0x11); delay(120);
    write_cmd(0x3A); write_data_byte(0x55);
    write_cmd(0x36); write_data_byte(mad[cfg_.rotation & 3]);
    write_cmd(cfg_.invert_colors ? 0x21 : 0x20);
    write_cmd(0x29); delay(40);
}

void DisplayHAL::init_st7735() {
    static const uint8_t mad[4] = {0xC0, 0xA0, 0x00, 0x60};
    write_cmd(0x01); delay(150);
    write_cmd(0x11); delay(120);
    write_cmd(0x3A); write_data_byte(0x05);
    write_cmd(0x36); write_data_byte(mad[cfg_.rotation & 3]);
    write_cmd(cfg_.invert_colors ? 0x21 : 0x20);
    write_cmd(0x29); delay(40);
}

void DisplayHAL::init_ssd1306() {
    const uint8_t cmds[] = {
        0xAE, 0xD5, 0x80, 0xA8, static_cast<uint8_t>(cfg_.height - 1),
        0xD3, 0x00, 0x40, 0x8D, 0x14, 0x20, 0x00, 0xA1, 0xC8,
        0xDA, static_cast<uint8_t>(cfg_.height == 64 ? 0x12 : 0x02),
        0x81, 0xCF, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0xAF
    };
    Wire.beginTransmission(cfg_.i2c_addr);
    Wire.write(0x00);
    for (size_t i = 0; i < sizeof(cmds); ++i) Wire.write(cmds[i]);
    Wire.endTransmission();
}

void DisplayHAL::set_addr_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
    uint16_t xa = static_cast<uint16_t>(x0 + cfg_.x_offset);
    uint16_t xb = static_cast<uint16_t>(x1 + cfg_.x_offset);
    uint16_t ya = static_cast<uint16_t>(y0 + cfg_.y_offset);
    uint16_t yb = static_cast<uint16_t>(y1 + cfg_.y_offset);

    g_spi->beginTransaction(SPISettings(cfg_.spi_hz, MSBFIRST, SPI_MODE0));
    digitalWrite(cfg_.pin_cs, LOW);

    digitalWrite(cfg_.pin_dc, LOW);
    g_spi->transfer(0x2A);
    digitalWrite(cfg_.pin_dc, HIGH);
    g_spi->transfer(xa >> 8); g_spi->transfer(xa & 0xFF);
    g_spi->transfer(xb >> 8); g_spi->transfer(xb & 0xFF);

    digitalWrite(cfg_.pin_dc, LOW);
    g_spi->transfer(0x2B);
    digitalWrite(cfg_.pin_dc, HIGH);
    g_spi->transfer(ya >> 8); g_spi->transfer(ya & 0xFF);
    g_spi->transfer(yb >> 8); g_spi->transfer(yb & 0xFF);

    digitalWrite(cfg_.pin_dc, LOW);
    g_spi->transfer(0x2C);
    digitalWrite(cfg_.pin_dc, HIGH);
    digitalWrite(cfg_.pin_cs, HIGH);
    g_spi->endTransaction();
}

void DisplayHAL::begin_frame() {
    if (!active_) return;
    if (cfg_.variant == DISPLAY_SSD1306_I2C) {
        memset(oled_buf_, 0, sizeof(oled_buf_));
    }
}

int DisplayHAL::strip_count() const {
    if (!active_) return 0;
    if (uses_full_sprite()) return 1;
    return (cfg_.height + STRIP_H - 1) / STRIP_H;
}

int DisplayHAL::strip_y0(int strip_idx) const {
    if (!active_ || strip_idx < 0) return 0;
    if (uses_full_sprite()) return 0;
    return strip_idx * STRIP_H;
}

int DisplayHAL::strip_h(int strip_idx) const {
    if (!active_ || strip_idx < 0) return 0;
    if (uses_full_sprite()) return static_cast<int>(cfg_.height);
    int y0 = strip_y0(strip_idx);
    int rem = static_cast<int>(cfg_.height) - y0;
    if (rem <= 0) return 0;
    return rem < STRIP_H ? rem : STRIP_H;
}

void DisplayHAL::begin_strip(int strip_idx, uint16_t clear_color565) {
    if (!active_ || strip_idx < 0 || strip_idx >= strip_count()) {
        cur_y0_ = 0;
        cur_h_ = 0;
        return;
    }
    cur_y0_ = strip_y0(strip_idx);
    cur_h_ = strip_h(strip_idx);
    if (cfg_.variant == DISPLAY_M5STICKS3) {
#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
        if (g_sprite_ready) {
            g_sprite.fillSprite(clear_color565);
            return;
        }
#endif
        cur_h_ = 0;
        return;
    }
    if (cfg_.variant == DISPLAY_SSD1306_I2C) {
        return;
    }
    if (cur_h_ <= 0 || cur_h_ > STRIP_H || cfg_.width > STRIP_MAX_W) {
        cur_h_ = 0;
        return;
    }
    clear_strip(clear_color565);
}

void DisplayHAL::clear_strip(uint16_t color565) {
    if (!active_ || uses_full_sprite()) return;
    if (cur_h_ <= 0 || cur_h_ > STRIP_H || cfg_.width == 0 || cfg_.width > STRIP_MAX_W) return;
    uint16_t be = bswap16(color565);
    size_t count = static_cast<size_t>(cfg_.width) * static_cast<size_t>(cur_h_);
    constexpr size_t max_pixels = static_cast<size_t>(STRIP_MAX_W) * STRIP_H;
    if (count > max_pixels) count = max_pixels;
    for (size_t i = 0; i < count; ++i) strip_buf_[i] = be;
}

void DisplayHAL::draw_pixel(int x, int y, uint16_t color565) {
    if (!active_) return;
    if (x < 0 || x >= cfg_.width) return;
    if (y < cur_y0_ || y >= cur_y0_ + cur_h_) return;

    if (cfg_.variant == DISPLAY_M5STICKS3) {
#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
        if (g_sprite_ready) {
            g_sprite.drawPixel(x, y, color565);
        }
#endif
        return;
    }

    if (cfg_.variant == DISPLAY_SSD1306_I2C) {
        if (x < 128 && y < 64) {
            if (color565 != 0) oled_buf_[x + (y >> 3) * 128] |= (1 << (y & 7));
            else oled_buf_[x + (y >> 3) * 128] &= ~(1 << (y & 7));
        }
        return;
    }

    int local_y = y - cur_y0_;
    if (local_y < 0 || local_y >= STRIP_H || cfg_.width > STRIP_MAX_W) return;
    size_t idx = static_cast<size_t>(local_y) * cfg_.width + static_cast<size_t>(x);
    if (idx < strip_buffer_pixels()) {
        strip_buf_[idx] = bswap16(color565);
    }
}

void DisplayHAL::fill_rect(int x, int y, int w, int h, uint16_t color565) {
    if (!active_ || w <= 0 || h <= 0) return;
    if (cfg_.variant == DISPLAY_M5STICKS3) {
#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
        if (g_sprite_ready) {
            g_sprite.fillRect(x, y, w, h, color565);
        }
#endif
        return;
    }
    int x0 = x < 0 ? 0 : x;
    int y0 = y < cur_y0_ ? cur_y0_ : y;
    int x1 = (x + w) > cfg_.width ? cfg_.width : (x + w);
    int y1 = (y + h) > (cur_y0_ + cur_h_) ? (cur_y0_ + cur_h_) : (y + h);
    if (x0 >= x1 || y0 >= y1) return;

    if (cfg_.variant == DISPLAY_SSD1306_I2C) {
        for (int py = y0; py < y1; ++py) {
            for (int px = x0; px < x1; ++px) draw_pixel(px, py, color565);
        }
        return;
    }

    if (cur_h_ <= 0 || cur_h_ > STRIP_H || cfg_.width > STRIP_MAX_W) return;
    if (x1 > STRIP_MAX_W) x1 = STRIP_MAX_W;
    if (y1 > cur_y0_ + STRIP_H) y1 = cur_y0_ + STRIP_H;

    uint16_t be = bswap16(color565);
    for (int py = y0; py < y1; ++py) {
        uint16_t* row = &strip_buf_[static_cast<size_t>(py - cur_y0_) * cfg_.width];
        for (int px = x0; px < x1; ++px) row[px] = be;
    }
}

void DisplayHAL::draw_hline(int x, int y, int w, uint16_t color565) {
    fill_rect(x, y, w, 1, color565);
}

void DisplayHAL::draw_vline(int x, int y, int h, uint16_t color565) {
    fill_rect(x, y, 1, h, color565);
}

void DisplayHAL::draw_rect(int x, int y, int w, int h, uint16_t color565) {
    if (!active_ || w <= 0 || h <= 0) return;
    if (cfg_.variant == DISPLAY_M5STICKS3) {
#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
        if (g_sprite_ready) {
            g_sprite.drawRect(x, y, w, h, color565);
        }
#endif
        return;
    }
    draw_hline(x, y, w, color565);
    draw_hline(x, y + h - 1, w, color565);
    draw_vline(x, y, h, color565);
    draw_vline(x + w - 1, y, h, color565);
}

void DisplayHAL::draw_line(int x0, int y0, int x1, int y1, uint16_t color565) {
    if (!active_) return;
    if (cfg_.variant == DISPLAY_M5STICKS3) {
#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
        if (g_sprite_ready) {
            g_sprite.drawLine(x0, y0, x1, y1, color565);
        }
#endif
        return;
    }
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        draw_pixel(x0, y0, color565);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void DisplayHAL::draw_circle(int cx, int cy, int r, uint16_t color565) {
    if (!active_ || r < 0) return;
    if (cfg_.variant == DISPLAY_M5STICKS3) {
#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
        if (g_sprite_ready) {
            g_sprite.drawCircle(cx, cy, r, color565);
        }
#endif
        return;
    }
    int x = r, y = 0, err = 1 - x;
    while (x >= y) {
        draw_pixel(cx + x, cy + y, color565);
        draw_pixel(cx + y, cy + x, color565);
        draw_pixel(cx - y, cy + x, color565);
        draw_pixel(cx - x, cy + y, color565);
        draw_pixel(cx - x, cy - y, color565);
        draw_pixel(cx - y, cy - x, color565);
        draw_pixel(cx + y, cy - x, color565);
        draw_pixel(cx + x, cy - y, color565);
        ++y;
        if (err < 0) err += 2 * y + 1;
        else { --x; err += 2 * (y - x) + 1; }
    }
}

void DisplayHAL::fill_circle(int cx, int cy, int r, uint16_t color565) {
    if (!active_ || r < 0) return;
    if (cfg_.variant == DISPLAY_M5STICKS3) {
#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
        if (g_sprite_ready) {
            g_sprite.fillCircle(cx, cy, r, color565);
        }
#endif
        return;
    }
    int x = r, y = 0, err = 1 - x;
    while (x >= y) {
        draw_hline(cx - x, cy + y, 2 * x + 1, color565);
        draw_hline(cx - x, cy - y, 2 * x + 1, color565);
        draw_hline(cx - y, cy + x, 2 * y + 1, color565);
        draw_hline(cx - y, cy - x, 2 * y + 1, color565);
        ++y;
        if (err < 0) err += 2 * y + 1;
        else { --x; err += 2 * (y - x) + 1; }
    }
}

void DisplayHAL::draw_char(int x, int y, char c, uint16_t fg565, uint8_t scale) {
    if (c < 0x20 || c > 0x7E) c = '?';
    if (y + 7 * scale < cur_y0_ || y >= cur_y0_ + cur_h_) return;
    const uint8_t* glyph = FONT5X7[c - 0x20];
    for (int col = 0; col < 5; ++col) {
        uint8_t bits = glyph[col];
        for (int row = 0; row < 7; ++row) {
            if (bits & (1 << row)) {
                if (scale == 1) draw_pixel(x + col, y + row, fg565);
                else fill_rect(x + col * scale, y + row * scale, scale, scale, fg565);
            }
        }
    }
}

void DisplayHAL::draw_text(int x, int y, const char* txt, uint16_t fg565, uint8_t scale) {
    if (!active_ || !txt) return;
#if defined(UNIT_TEST_HOST) && defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
    g_m5_mock.log.texts.push_back(txt);
    g_m5_mock.log.text_runs.push_back(HostTextRun{
        txt, x, y,
        static_cast<int>(5 * scale),
        static_cast<int>(7 * scale),
        static_cast<int>(7 * scale),
        static_cast<int>(6 * scale),
        fg565
    });
#endif
    int cx = x;
    while (*txt) {
        draw_char(cx, y, *txt, fg565, scale);
        cx += 6 * scale;
        ++txt;
    }
}

void DisplayHAL::draw_char_sized(int x, int y, char c, uint16_t fg565, uint8_t char_w, uint8_t char_h) {
    if (char_w == 0 || char_h == 0) return;
    if (c < 0x20 || c > 0x7E) c = '?';
    if (y + static_cast<int>(char_h) <= cur_y0_ || y >= cur_y0_ + cur_h_) return;
    const uint8_t* glyph = FONT5X7[c - 0x20];
    for (int col = 0; col < 5; ++col) {
        uint8_t bits = glyph[col];
        int x0 = x + (col * static_cast<int>(char_w)) / 5;
        int x1 = x + ((col + 1) * static_cast<int>(char_w)) / 5;
        int w = x1 - x0;
        if (w <= 0) continue;
        for (int row = 0; row < 7; ++row) {
            if (bits & (1 << row)) {
                int y0 = y + (row * static_cast<int>(char_h)) / 7;
                int y1 = y + ((row + 1) * static_cast<int>(char_h)) / 7;
                int h = y1 - y0;
                if (h > 0) {
                    fill_rect(x0, y0, w, h, fg565);
                }
            }
        }
    }
}

void DisplayHAL::draw_text_sized(
    int x,
    int y,
    const char* txt,
    uint16_t fg565,
    uint8_t char_w,
    uint8_t char_h,
    uint8_t pitch_x) {
    if (!active_ || !txt) return;
#if defined(UNIT_TEST_HOST) && defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
    g_m5_mock.log.texts.push_back(txt);
    g_m5_mock.log.text_runs.push_back(HostTextRun{
        txt, x, y,
        static_cast<int>(char_w),
        static_cast<int>(char_h),
        static_cast<int>(char_h),
        static_cast<int>(pitch_x),
        fg565
    });
#endif
    int cx = x;
    while (*txt) {
        draw_char_sized(cx, y, *txt, fg565, char_w, char_h);
        cx += static_cast<int>(pitch_x);
        ++txt;
    }
}

void DisplayHAL::draw_char_med(int x, int y, char c, uint16_t fg565) {
    if (c < 0x20 || c > 0x7E) c = '?';
    if (y + static_cast<int>(FONT_MED_H) <= cur_y0_ || y >= cur_y0_ + cur_h_) return;
    const uint8_t* rows = FONT_MED_8X16[c - 0x20];
    for (int row = 0; row < FONT_MED_H; ++row) {
        uint8_t bits = rows[row];
        if (bits == 0) continue;
        int col = 0;
        while (col < FONT_MED_W) {
            if (bits & (1U << (7 - col))) {
                int start = col;
                while (col < FONT_MED_W && (bits & (1U << (7 - col)))) ++col;
                fill_rect(x + start, y + row, col - start, 1, fg565);
            } else {
                ++col;
            }
        }
    }
}

void DisplayHAL::draw_text_med(int x, int y, const char* txt, uint16_t fg565) {
    if (!active_ || !txt) return;
#if defined(UNIT_TEST_HOST) && defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
    g_m5_mock.log.texts.push_back(txt);
    g_m5_mock.log.text_runs.push_back(HostTextRun{
        txt, x, y,
        static_cast<int>(FONT_MED_W),
        static_cast<int>(FONT_MED_H),
        14,
        static_cast<int>(FONT_MED_PITCH),
        fg565
    });
#endif
    int cx = x;
    while (*txt) {
        draw_char_med(cx, y, *txt, fg565);
        cx += FONT_MED_PITCH;
        ++txt;
    }
}

void DisplayHAL::draw_char_emph(int x, int y, char c, uint16_t fg565) {
    if (c < 0x20 || c > 0x7E) c = '?';
    if (y + static_cast<int>(FONT_EMPH_H) <= cur_y0_ || y >= cur_y0_ + cur_h_) return;
    const uint16_t* rows = FONT_EMPH_10X17[c - 0x20];
    for (int row = 0; row < FONT_EMPH_H; ++row) {
        uint16_t bits = rows[row];
        if (bits == 0) continue;
        int col = 0;
        while (col < FONT_EMPH_W) {
            if (bits & (1U << (9 - col))) {
                int start = col;
                while (col < FONT_EMPH_W && (bits & (1U << (9 - col)))) ++col;
                fill_rect(x + start, y + row, col - start, 1, fg565);
            } else {
                ++col;
            }
        }
    }
}

void DisplayHAL::draw_text_emph(int x, int y, const char* txt, uint16_t fg565) {
    if (!active_ || !txt) return;
#if defined(UNIT_TEST_HOST) && defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
    g_m5_mock.log.texts.push_back(txt);
    g_m5_mock.log.text_runs.push_back(HostTextRun{
        txt, x, y,
        static_cast<int>(FONT_EMPH_W),
        static_cast<int>(FONT_EMPH_H),
        17,
        static_cast<int>(FONT_EMPH_PITCH),
        fg565
    });
#endif
    int cx = x;
    while (*txt) {
        draw_char_emph(cx, y, *txt, fg565);
        cx += FONT_EMPH_PITCH;
        ++txt;
    }
}

void DisplayHAL::flush_strip(int strip_idx) {
    if (!active_ || strip_idx < 0 || strip_idx >= strip_count()) return;
    if (cfg_.variant == DISPLAY_M5STICKS3 || cfg_.variant == DISPLAY_SSD1306_I2C) {
        return;
    }
    cur_y0_ = strip_y0(strip_idx);
    cur_h_ = strip_h(strip_idx);
    if (cur_h_ <= 0 || cur_h_ > STRIP_H || cfg_.width > STRIP_MAX_W) return;

    set_addr_window(0, static_cast<uint16_t>(cur_y0_),
                    static_cast<uint16_t>(cfg_.width - 1),
                    static_cast<uint16_t>(cur_y0_ + cur_h_ - 1));
    size_t bytes = static_cast<size_t>(cfg_.width) * static_cast<size_t>(cur_h_) * 2;
    g_spi->beginTransaction(SPISettings(cfg_.spi_hz, MSBFIRST, SPI_MODE0));
    digitalWrite(cfg_.pin_cs, LOW);
    digitalWrite(cfg_.pin_dc, HIGH);
    g_spi->writeBytes(reinterpret_cast<const uint8_t*>(strip_buf_), bytes);
    digitalWrite(cfg_.pin_cs, HIGH);
    g_spi->endTransaction();
}

void DisplayHAL::end_frame() {
    if (!active_) return;
#if defined(HW_PROFILE_STICKS3) && (HW_PROFILE_STICKS3 == 1)
    if (cfg_.variant == DISPLAY_M5STICKS3 && g_sprite_ready) {
        g_sprite.pushSprite(0, 0);
        return;
    }
#endif
    if (cfg_.variant == DISPLAY_SSD1306_I2C) {
        flush_oled();
    }
}

void DisplayHAL::flush_oled() {
    for (uint8_t page = 0; page < (cfg_.height / 8); ++page) {
        Wire.beginTransmission(cfg_.i2c_addr);
        Wire.write(0x00);
        Wire.write(0xB0 + page);
        Wire.write(0x00);
        Wire.write(0x10);
        Wire.endTransmission();

        for (uint8_t col = 0; col < 128; col += 16) {
            Wire.beginTransmission(cfg_.i2c_addr);
            Wire.write(0x40);
            Wire.write(&oled_buf_[page * 128 + col], 16);
            Wire.endTransmission();
        }
    }
}

}  // namespace llm
