#pragma once

#include <stddef.h>
#include <stdint.h>

namespace llm {

enum DisplayVariant : uint8_t {
    DISPLAY_NONE = 0,          // Safe default for unknown generic S3: zero GPIO pins driven
    DISPLAY_ST7789_SPI = 1,    // Configurable SPI ST7789
    DISPLAY_ILI9341_SPI = 2,   // Configurable SPI ILI9341
    DISPLAY_ST7735_SPI = 3,    // Configurable SPI ST7735
    DISPLAY_SSD1306_I2C = 4,   // Configurable I2C SSD1306
    DISPLAY_M5STICKS3 = 5      // Verified M5Stack StickS3 K150 (135x240 ST7789P3 + M5PM1 via M5Unified)
};

struct DisplayConfig {
    DisplayVariant variant = DISPLAY_NONE;
    bool verified = false;
    char preset_name[28] = "none";

    uint16_t width = 240;
    uint16_t height = 135;
    uint8_t rotation = 1;
    int16_t x_offset = 0;
    int16_t y_offset = 0;
    bool invert_colors = true;

    // SPI pins (-1 = unused)
    int8_t pin_mosi = -1;
    int8_t pin_sclk = -1;
    int8_t pin_cs = -1;
    int8_t pin_dc = -1;
    int8_t pin_rst = -1;
    int8_t pin_bl = -1;
    uint32_t spi_hz = 40000000UL;

    // I2C pins (-1 = unused)
    int8_t pin_sda = -1;
    int8_t pin_scl = -1;
    uint8_t i2c_addr = 0x3C;
};

constexpr uint16_t STRIP_MAX_W = 320;
constexpr uint16_t STRIP_H = 16;

class DisplayHAL {
public:
    bool begin(const DisplayConfig& cfg);
    void end();

    bool is_active() const { return active_; }
    bool is_sprite_ready() const;
    const DisplayConfig& config() const { return cfg_; }
    uint16_t width() const { return cfg_.width; }
    uint16_t height() const { return cfg_.height; }
    bool uses_full_sprite() const;
    static constexpr size_t strip_buffer_pixels() { return static_cast<size_t>(STRIP_MAX_W) * STRIP_H; }

    // Banded or full-sprite rendering API
    void begin_frame();
    int strip_count() const;
    int strip_y0(int strip_idx) const;
    int strip_h(int strip_idx) const;
    void begin_strip(int strip_idx, uint16_t clear_color565);
    void clear_strip(uint16_t color565);

    void draw_pixel(int x, int y, uint16_t color565);
    void fill_rect(int x, int y, int w, int h, uint16_t color565);
    void draw_rect(int x, int y, int w, int h, uint16_t color565);
    void draw_hline(int x, int y, int w, uint16_t color565);
    void draw_vline(int x, int y, int h, uint16_t color565);
    void draw_line(int x0, int y0, int x1, int y1, uint16_t color565);
    void draw_circle(int cx, int cy, int r, uint16_t color565);
    void fill_circle(int cx, int cy, int r, uint16_t color565);
    void draw_char(int x, int y, char c, uint16_t fg565, uint8_t scale = 1);
    void draw_text(int x, int y, const char* txt, uint16_t fg565, uint8_t scale = 1);
    void draw_char_sized(int x, int y, char c, uint16_t fg565, uint8_t char_w, uint8_t char_h);
    void draw_text_sized(int x, int y, const char* txt, uint16_t fg565, uint8_t char_w, uint8_t char_h, uint8_t pitch_x);
    void draw_char_med(int x, int y, char c, uint16_t fg565);
    void draw_text_med(int x, int y, const char* txt, uint16_t fg565);
    void draw_char_emph(int x, int y, char c, uint16_t fg565);
    void draw_text_emph(int x, int y, const char* txt, uint16_t fg565);

    void flush_strip(int strip_idx);
    void end_frame();

    static bool load_preset_template(const char* name, DisplayConfig& out);
    static const char* variant_name(DisplayVariant v);

private:
    DisplayConfig cfg_;
    bool active_ = false;
    int cur_y0_ = 0;
    int cur_h_ = 0;

    uint16_t strip_buf_[STRIP_MAX_W * STRIP_H];
    uint8_t oled_buf_[128 * 8];

    void write_cmd(uint8_t cmd);
    void write_data_byte(uint8_t d);
    void set_addr_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1);
    void init_st7789();
    void init_ili9341();
    void init_st7735();
    void init_ssd1306();
    void flush_oled();
};

constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

}  // namespace llm
