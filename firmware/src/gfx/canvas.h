#pragma once
#include <stdint.h>
#include "font.h"

// RGB565 helpers
static inline constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
static inline constexpr uint16_t hex(uint32_t c) { return rgb((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF); }
uint16_t blend565(uint16_t bg, uint16_t fg, uint8_t a);
uint16_t mix565(uint16_t a, uint16_t b, float t);
uint16_t scale565(uint16_t c, float k);

enum Align : uint8_t { LEFT, CENTER, RIGHT };

// Portable software renderer drawing into an RGB565 framebuffer.
// Everything is anti-aliased; coordinates are floats where it matters.
class Canvas {
 public:
  uint16_t* buf = nullptr;
  int W = 0, H = 0;

  void begin(uint16_t* b, int w, int h);

  // Translation, clipping and global opacity (used for page transitions)
  void origin(int x, int y) { ox = x; oy = y; }
  int originX() const { return ox; }
  void clip(int x0, int y0, int x1, int y1);
  void noClip();
  void opacity(uint8_t a) { ga = a; }
  uint8_t opacity() const { return ga; }

  void clear(uint16_t c);
  void fillRect(int x, int y, int w, int h, uint16_t c, uint8_t a = 255);
  void gradientV(int x, int y, int w, int h, uint16_t top, uint16_t bottom);
  void roundRect(float x, float y, float w, float h, float r, uint16_t c, uint8_t a = 255);
  void circle(float cx, float cy, float r, uint16_t c, uint8_t a = 255);
  // Arc from angle a0 sweeping `sweep` degrees clockwise, 0 deg = 12 o'clock, round caps.
  void arc(float cx, float cy, float r, float thick, float a0, float sweep, uint16_t c, uint8_t a = 255);
  void ring(float cx, float cy, float r, float thick, uint16_t c, uint8_t a = 255);
  // filled pie slice: angles in degrees, clockwise from 12 o'clock
  void wedge(float cx, float cy, float r, float a0, float sweep, uint16_t c, uint8_t a = 255);
  // Anti-aliased line with round caps.
  void line(float x1, float y1, float x2, float y2, float width, uint16_t c, uint8_t a = 255);

  void mask(int x, int y, int w, int h, const uint8_t* m, uint16_t c, uint8_t a = 255);
  void icon(const Icon& ic, int x, int y, uint16_t c, uint8_t a = 255) { mask(x, y, ic.w, ic.h, ic.data, c, a); }
  void iconC(const Icon& ic, int cx, int cy, uint16_t c, uint8_t a = 255) { mask(cx - ic.w / 2, cy - ic.h / 2, ic.w, ic.h, ic.data, c, a); }
  void image(int x, int y, int w, int h, const uint16_t* px, float radius = 0, uint8_t a = 255);

  // Text: y is the baseline. Returns advance width.
  float text(float x, int y, const char* s, const Font& f, uint16_t c, Align al = LEFT, uint8_t a = 255,
             bool tabular = false);
  // Text that is cut with a soft fade on the right if wider than maxW.
  void textFade(float x, int y, const char* s, const Font& f, uint16_t c, float maxW, uint8_t a = 255);
  static float measure(const char* s, const Font& f, bool tabular = false);
  // Ellipsize to fit into maxW. Writes into out (size n).
  static void ellipsize(const char* s, const Font& f, float maxW, char* out, int n);

 private:
  int ox = 0, oy = 0;
  int cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;  // clip, exclusive max
  uint8_t ga = 255;
  inline void px(int x, int y, uint16_t c, int a) {
    if (x < cx0 || y < cy0 || x >= cx1 || y >= cy1 || a <= 0) return;
    a = (a * ga) / 255;
    uint16_t& d = buf[y * W + x];
    d = a >= 255 ? c : blend565(d, c, (uint8_t)a);
  }
  float textRun(float x, int y, const char* s, const Font& f, uint16_t c, uint8_t a, bool tab, float fadeAt,
                float fadeW);
};

const Glyph* findGlyph(const Font& f, uint32_t cp);
uint32_t utf8Next(const char*& s);
