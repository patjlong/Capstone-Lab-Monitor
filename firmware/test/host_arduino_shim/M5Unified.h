#pragma once

#include <stdint.h>
#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

namespace m5gfx {
enum class board_t : int {
    board_unknown = 0,
    board_M5StickS3 = 26
};
}  // namespace m5gfx

namespace m5 {
using board_t = m5gfx::board_t;
}  // namespace m5

struct HostTextRun {
    std::string text;
    int x = 0;
    int y = 0;
    int char_w = 0;
    int char_h = 0;
    int cap_ink_h = 0;
    int pitch_x = 0;
    uint16_t fg565 = 0;
};

struct HostDrawLog {
    std::vector<std::string> texts;
    std::vector<HostTextRun> text_runs;
    int fill_sprites = 0;
    int push_sprites = 0;
    int draw_pixels = 0;
    int fill_rects = 0;
    int fb_w = 0;
    int fb_h = 0;
    std::vector<uint16_t> presented_fb;
};

struct HostM5MockState {
    m5::board_t board = m5::board_t::board_M5StickS3;
    m5gfx::board_t disp_board = m5gfx::board_t::board_M5StickS3;
    int disp_w = 240;
    int disp_h = 135;
    bool sprite_alloc_fail = false;
    HostDrawLog log;
};

extern HostM5MockState g_m5_mock;

class M5GFXMock {
public:
    m5gfx::board_t getBoard() const { return g_m5_mock.disp_board; }
    void setRotation(uint8_t) {}
    void setBrightness(uint8_t) {}
    int width() const { return g_m5_mock.disp_w; }
    int height() const { return g_m5_mock.disp_h; }
};

class M5Canvas {
public:
    explicit M5Canvas(M5GFXMock*) {}
    void setColorDepth(int) {}
    void* createSprite(int w, int h) {
        if (g_m5_mock.sprite_alloc_fail || w <= 0 || h <= 0) {
            ready_ = false;
            w_ = 0;
            h_ = 0;
            fb_.clear();
            return nullptr;
        }
        w_ = w;
        h_ = h;
        fb_.assign(static_cast<size_t>(w_) * static_cast<size_t>(h_), 0);
        ready_ = true;
        return this;
    }
    void deleteSprite() {
        ready_ = false;
        w_ = 0;
        h_ = 0;
        fb_.clear();
    }
    void fillSprite(uint16_t c) {
        ++g_m5_mock.log.fill_sprites;
        if (ready_) std::fill(fb_.begin(), fb_.end(), c);
    }
    void drawPixel(int x, int y, uint16_t c) {
        ++g_m5_mock.log.draw_pixels;
        put_px(x, y, c);
    }
    void fillRect(int x, int y, int w, int h, uint16_t c) {
        ++g_m5_mock.log.fill_rects;
        if (!ready_ || w <= 0 || h <= 0) return;
        int x0 = std::max(0, x);
        int y0 = std::max(0, y);
        int x1 = std::min(w_, x + w);
        int y1 = std::min(h_, y + h);
        for (int py = y0; py < y1; ++py) {
            uint16_t* row = &fb_[static_cast<size_t>(py) * static_cast<size_t>(w_)];
            for (int px = x0; px < x1; ++px) row[px] = c;
        }
    }
    void drawRect(int x, int y, int w, int h, uint16_t c) {
        if (!ready_ || w <= 0 || h <= 0) return;
        fillRect(x, y, w, 1, c);
        fillRect(x, y + h - 1, w, 1, c);
        fillRect(x, y, 1, h, c);
        fillRect(x + w - 1, y, 1, h, c);
    }
    void drawLine(int x0, int y0, int x1, int y1, uint16_t c) {
        if (!ready_) return;
        int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
        int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
        int err = dx + dy;
        for (;;) {
            put_px(x0, y0, c);
            if (x0 == x1 && y0 == y1) break;
            int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }
    void drawCircle(int cx, int cy, int r, uint16_t c) {
        if (!ready_ || r < 0) return;
        int x = r, y = 0, err = 1 - x;
        while (x >= y) {
            put_px(cx + x, cy + y, c);
            put_px(cx + y, cy + x, c);
            put_px(cx - y, cy + x, c);
            put_px(cx - x, cy + y, c);
            put_px(cx - x, cy - y, c);
            put_px(cx - y, cy - x, c);
            put_px(cx + y, cy - x, c);
            put_px(cx + x, cy - y, c);
            ++y;
            if (err < 0) err += 2 * y + 1;
            else { --x; err += 2 * (y - x) + 1; }
        }
    }
    void fillCircle(int cx, int cy, int r, uint16_t c) {
        if (!ready_ || r < 0) return;
        int x = r, y = 0, err = 1 - x;
        while (x >= y) {
            fillRect(cx - x, cy + y, 2 * x + 1, 1, c);
            fillRect(cx - x, cy - y, 2 * x + 1, 1, c);
            fillRect(cx - y, cy + x, 2 * y + 1, 1, c);
            fillRect(cx - y, cy - x, 2 * y + 1, 1, c);
            ++y;
            if (err < 0) err += 2 * y + 1;
            else { --x; err += 2 * (y - x) + 1; }
        }
    }
    void pushSprite(int, int) {
        ++g_m5_mock.log.push_sprites;
        if (ready_) {
            g_m5_mock.log.fb_w = w_;
            g_m5_mock.log.fb_h = h_;
            g_m5_mock.log.presented_fb = fb_;
        }
    }

private:
    bool ready_ = false;
    int w_ = 0;
    int h_ = 0;
    std::vector<uint16_t> fb_;

    void put_px(int x, int y, uint16_t c) {
        if (!ready_ || x < 0 || x >= w_ || y < 0 || y >= h_) return;
        fb_[static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x)] = c;
    }
};

class M5UnifiedMock {
public:
    M5GFXMock Display;
    m5::board_t getBoard() const { return g_m5_mock.board; }
};

extern M5UnifiedMock M5;
