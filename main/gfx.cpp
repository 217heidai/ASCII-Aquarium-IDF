// Sprite implementation: TFT_eSPI-subset drawing into an RGB565 buffer.
// Font data is the TFT_eSPI Font16 (Font 2) and GLCD 5x7 (Font 1) tables,
// copied verbatim from the installed TFT_eSPI library so the fish art and
// ASCII art render pixel-identical to the Arduino build.
#include "gfx.h"
#include <stdlib.h>

#ifndef PROGMEM
#define PROGMEM
#endif
#include "font16_data.h"
#include "glcdfont_data.h"

void Sprite::fillSprite(uint16_t color) {
    for (int i = 0; i < w_ * h_; i++) buf_[i] = color;
}

void Sprite::drawPixel(int x, int y, uint16_t color) {
    if (x < 0 || x >= w_ || y < 0 || y >= h_) return;
    buf_[y * w_ + x] = color;
}

void Sprite::drawFastHLine(int x, int y, int w, uint16_t color) {
    if (y < 0 || y >= h_ || w <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (x + w > w_) w = w_ - x;
    if (w <= 0) return;
    uint16_t* p = buf_ + y * w_ + x;
    for (int i = 0; i < w; i++) p[i] = color;
}

void Sprite::drawFastVLine(int x, int y, int h, uint16_t color) {
    if (x < 0 || x >= w_ || h <= 0) return;
    if (y < 0) { h += y; y = 0; }
    if (y + h > h_) h = h_ - y;
    if (h <= 0) return;
    for (int i = 0; i < h; i++) buf_[(y + i) * w_ + x] = color;
}

void Sprite::fillRect(int x, int y, int w, int h, uint16_t color) {
    if (w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > w_) w = w_ - x;
    if (y + h > h_) h = h_ - y;
    if (w <= 0 || h <= 0) return;
    for (int row = 0; row < h; row++) {
        uint16_t* p = buf_ + (y + row) * w_ + x;
        for (int i = 0; i < w; i++) p[i] = color;
    }
}

void Sprite::drawRect(int x, int y, int w, int h, uint16_t color) {
    drawFastHLine(x, y, w, color);
    drawFastHLine(x, y + h - 1, w, color);
    drawFastVLine(x, y, h, color);
    drawFastVLine(x + w - 1, y, h, color);
}

// Bresenham line (same as Adafruit_GFX / TFT_eSPI).
void Sprite::drawLine(int x0, int y0, int x1, int y1, uint16_t color) {
    bool steep = abs(y1 - y0) > abs(x1 - x0);
    if (steep) {
        int t = x0; x0 = y0; y0 = t;
        t = x1; x1 = y1; y1 = t;
    }
    if (x0 > x1) {
        int t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
    }
    int dx = x1 - x0;
    int dy = abs(y1 - y0);
    int err = dx / 2;
    int ystep = (y0 < y1) ? 1 : -1;
    for (; x0 <= x1; x0++) {
        if (steep) drawPixel(y0, x0, color);
        else drawPixel(x0, y0, color);
        err -= dy;
        if (err < 0) { y0 += ystep; err += dx; }
    }
}

void Sprite::drawCircle(int x, int y, int r, uint16_t color) {
    int f = 1 - r;
    int ddF_x = 1;
    int ddF_y = -2 * r;
    int px = 0;
    int py = r;
    drawPixel(x, y + r, color);
    drawPixel(x, y - r, color);
    drawPixel(x + r, y, color);
    drawPixel(x - r, y, color);
    while (px < py) {
        if (f >= 0) { py--; ddF_y += 2; f += ddF_y; }
        px++; ddF_x += 2; f += ddF_x;
        drawPixel(x + px, y + py, color);
        drawPixel(x - px, y + py, color);
        drawPixel(x + px, y - py, color);
        drawPixel(x - px, y - py, color);
        drawPixel(x + py, y + px, color);
        drawPixel(x - py, y + px, color);
        drawPixel(x + py, y - px, color);
        drawPixel(x - py, y - px, color);
    }
}

void Sprite::fillCircle(int x, int y, int r, uint16_t color) {
    drawFastVLine(x, y - r, 2 * r + 1, color);
    int f = 1 - r;
    int ddF_x = 1;
    int ddF_y = -2 * r;
    int px = 0;
    int py = r;
    while (px < py) {
        if (f >= 0) { py--; ddF_y += 2; f += ddF_y; }
        px++; ddF_x += 2; f += ddF_x;
        drawFastVLine(x + px, y - py, 2 * py + 1, color);
        drawFastVLine(x - px, y - py, 2 * py + 1, color);
        drawFastVLine(x + py, y - px, 2 * px + 1, color);
        drawFastVLine(x - py, y - px, 2 * px + 1, color);
    }
}

void Sprite::pushImage(int x, int y, int w, int h, const uint16_t* src) {
    if (!src || w <= 0 || h <= 0) return;
    for (int row = 0; row < h; row++) {
        int dy = y + row;
        if (dy < 0 || dy >= h_) continue;
        for (int col = 0; col < w; col++) {
            int dx = x + col;
            if (dx < 0 || dx >= w_) continue;
            buf_[dy * w_ + dx] = src[row * w + col];
        }
    }
}

// ---- Text ----

int Sprite::fontHeight(int font) const {
    return (font == 1) ? 8 : 16;
}

int Sprite::charWidth(char c, int font) const {
    unsigned char uc = (unsigned char)c;
    if (font == 1) return 6;
    if (uc < 32 || uc > 127) return 0;
    return widtbl_f16[uc - 32];
}

int Sprite::textWidth(const char* s) { return textWidth(s, font_); }

int Sprite::textWidth(const char* s, int font) {
    int w = 0;
    for (const char* p = s; *p; p++) w += charWidth(*p, font);
    return w * textsize_;
}

void Sprite::applyDatum(int& x, int& y, int w, int h) const {
    int baseline = (font_ == 1) ? 7 : 13;
    switch (datum_) {
        case TC_DATUM: x -= w / 2; break;
        case TR_DATUM: x -= w; break;
        case ML_DATUM: y -= h / 2; break;
        case MC_DATUM: x -= w / 2; y -= h / 2; break;
        case MR_DATUM: x -= w; y -= h / 2; break;
        case BL_DATUM: y -= h; break;
        case BC_DATUM: x -= w / 2; y -= h; break;
        case BR_DATUM: x -= w; y -= h; break;
        case L_BASELINE: y -= baseline; break;
        case C_BASELINE: x -= w / 2; y -= baseline; break;
        case R_BASELINE: x -= w; y -= baseline; break;
        default: break;  // TL_DATUM
    }
}

int Sprite::drawChar(char c, int x, int y) {
    return drawChar(c, x, y, font_);
}

int Sprite::drawChar(char c, int x, int y, int font) {
    int w = charWidth(c, font);
    int h = fontHeight(font);
    int ox = x, oy = y;
    // Datum applies to this single character.
    int savedFont = font_;
    font_ = font;
    applyDatum(ox, oy, w * textsize_, h * textsize_);
    font_ = savedFont;
    drawCharRaw(c, ox, oy, font, fg_, bg_);
    return w * textsize_;
}

int Sprite::drawString(const char* s, int x, int y) {
    int w = textWidth(s);
    int h = fontHeight() * textsize_;
    int ox = x, oy = y;
    applyDatum(ox, oy, w, h);
    int cx = ox;
    for (const char* p = s; *p; p++) {
        drawCharRaw(*p, cx, oy, font_, fg_, bg_);
        cx += charWidth(*p, font_) * textsize_;
    }
    return w;
}

void Sprite::drawCharRaw(char c, int x, int y, int fontId, uint16_t fg, uint16_t bg) {
    unsigned char uc = (unsigned char)c;
    int ts = textsize_;
    if (fontId == 1) {
        // GLCD 5x7: 5 column bytes, LSB = top row. Advance 6 px.
        if (bg != fg) fillRect(x, y, 6 * ts, 8 * ts, bg);
        for (int i = 0; i < 5; i++) {
            uint8_t line = font[uc * 5 + i];
            for (int j = 0; j < 8; j++) {
                if (line & 0x01) {
                    if (ts == 1) drawPixel(x + i, y + j, fg);
                    else fillRect(x + i * ts, y + j * ts, ts, ts, fg);
                }
                line >>= 1;
            }
        }
        return;
    }
    // Font 2 (Font16): 16 rows, w=(width+6)/8 bytes per row, MSB first.
    if (uc < 32 || uc > 127) return;
    int width = widtbl_f16[uc - 32];
    const unsigned char* bitmap = chrtbl_f16[uc - 32];
    int wbytes = (width + 6) / 8;
    if (bg != fg) fillRect(x, y, width * ts, 16 * ts, bg);
    for (int i = 0; i < 16; i++) {
        for (int k = 0; k < wbytes; k++) {
            uint8_t line = bitmap[wbytes * i + k];
            if (!line) continue;
            uint8_t mask = 0x80;
            for (int bit = 0; bit < 8; bit++) {
                if (line & mask) {
                    int px = x + (k * 8 + bit) * ts;
                    int py = y + i * ts;
                    if (ts == 1) drawPixel(px, py, fg);
                    else fillRect(px, py, ts, ts, fg);
                }
                mask >>= 1;
            }
        }
    }
}
