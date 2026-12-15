// Sprite: a TFT_eSPI-compatible 16-bit RGB565 frame buffer.
// The aquarium logic draws into this buffer exactly like the Arduino
// TFT_eSprite; the display layer presents it through an LVGL canvas.
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>

// TFT_eSPI colour constants (same values as TFT_eSPI.h)
#define TFT_BLACK       0x0000
#define TFT_NAVY        0x000F
#define TFT_DARKGREEN   0x03E0
#define TFT_DARKCYAN    0x03EF
#define TFT_MAROON      0x7800
#define TFT_PURPLE      0x780F
#define TFT_OLIVE       0x7BE0
#define TFT_LIGHTGREY   0xD69A
#define TFT_DARKGREY    0x7BEF
#define TFT_BLUE        0x001F
#define TFT_GREEN       0x07E0
#define TFT_CYAN        0x07FF
#define TFT_RED         0xF800
#define TFT_MAGENTA     0xF81F
#define TFT_YELLOW      0xFFE0
#define TFT_WHITE       0xFFFF
#define TFT_ORANGE      0xFDA0
#define TFT_GREENYELLOW 0xB7E0
#define TFT_PINK        0xFE19
#define TFT_BROWN       0x9A60
#define TFT_GOLD        0xFEA0
#define TFT_SILVER      0xC618
#define TFT_SKYBLUE     0x867D
#define TFT_VIOLET      0x915C

// Text datum constants (TFT_eSPI)
#define TL_DATUM 0
#define TC_DATUM 1
#define TR_DATUM 2
#define ML_DATUM 3
#define MC_DATUM 4
#define MR_DATUM 5
#define BL_DATUM 6
#define BC_DATUM 7
#define BR_DATUM 8
#define L_BASELINE 9
#define C_BASELINE 10
#define R_BASELINE 11

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
static inline uint8_t rgb565R8(uint16_t c) { return (uint8_t)((c >> 11) & 0x1F) << 3; }
static inline uint8_t rgb565G8(uint16_t c) { return (uint8_t)((c >> 5) & 0x3F) << 2; }
static inline uint8_t rgb565B8(uint16_t c) { return (uint8_t)(c & 0x1F) << 3; }
static inline uint16_t rgb565From888(uint8_t r, uint8_t g, uint8_t b) {
    return rgb565(r, g, b);
}
// Scale an RGB565 colour by brightness 0..1 (same as the sketch's scaleRgb565).
static inline uint16_t scaleRgb565(uint16_t color, float brightness) {
    if (brightness < 0.0f) brightness = 0.0f;
    if (brightness > 1.0f) brightness = 1.0f;
    uint16_t r = (uint16_t)(((color >> 11) & 0x1F) * brightness);
    uint16_t g = (uint16_t)(((color >> 5) & 0x3F) * brightness);
    uint16_t b = (uint16_t)((color & 0x1F) * brightness);
    return (uint16_t)((r << 11) | (g << 5) | b);
}
// Uniform random colour (AIO's randomColor).
static inline uint16_t randRgb565() { return (uint16_t)rand(); }

class Sprite {
public:
    Sprite(uint16_t* buf, int w, int h) : buf_(buf), w_(w), h_(h) {}
    uint16_t* data() { return buf_; }
    const uint16_t* data() const { return buf_; }
    int width() const { return w_; }
    int height() const { return h_; }

    void fillSprite(uint16_t color);
    void drawPixel(int x, int y, uint16_t color);
    void drawFastHLine(int x, int y, int w, uint16_t color);
    void drawFastVLine(int x, int y, int h, uint16_t color);
    void fillRect(int x, int y, int w, int h, uint16_t color);
    void drawRect(int x, int y, int w, int h, uint16_t color);
    void drawLine(int x0, int y0, int x1, int y1, uint16_t color);
    void drawCircle(int x, int y, int r, uint16_t color);
    void fillCircle(int x, int y, int r, uint16_t color);
    void pushImage(int x, int y, int w, int h, const uint16_t* src);

    // Text. Font 1 = GLCD 5x7 (8 px tall, 6 px advance).
    // Font 2 = TFT_eSPI Font16 (16 px tall, per-char width table).
    // Text size is always 1 in this project.
    void setTextFont(int font) { font_ = font; }
    void setTextSize(int size) { textsize_ = size; }
    void setTextDatum(int datum) { datum_ = datum; }
    void setTextColor(uint16_t fg) { fg_ = fg; bg_ = fg; }
    void setTextColor(uint16_t fg, uint16_t bg) { fg_ = fg; bg_ = bg; }
    void setTextWrap(bool wrap) { wrap_ = wrap; }
    int drawChar(char c, int x, int y);
    int drawChar(char c, int x, int y, int font);
    int drawString(const char* s, int x, int y);
    int textWidth(const char* s);
    int textWidth(const char* s, int font);
    int fontHeight() const { return fontHeight(font_); }
    int fontHeight(int font) const;
    int charWidth(char c, int font) const;

private:
    void drawCharRaw(char c, int x, int y, int font, uint16_t fg, uint16_t bg);
    void applyDatum(int& x, int& y, int w, int h) const;
    uint16_t* buf_;
    int w_, h_;
    int font_ = 2;
    int textsize_ = 1;
    int datum_ = TL_DATUM;
    uint16_t fg_ = TFT_WHITE;
    uint16_t bg_ = TFT_BLACK;
    bool wrap_ = false;
};
