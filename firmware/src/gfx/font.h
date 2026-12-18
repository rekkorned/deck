#pragma once
#include <stdint.h>

struct Glyph {
  uint16_t cp;
  uint8_t w, h;
  int8_t xo, yo;   // offset of bitmap from pen position (yo relative to baseline, negative = up)
  uint16_t adv4;   // advance in 1/4 px
  uint32_t off;    // offset into data
};

struct Font {
  const Glyph* glyphs;
  uint16_t count;
  const uint8_t* data;
  uint8_t ascent, descent, capHeight;
  uint16_t digitAdv4;  // used for tabular digits
};

struct Icon {
  uint8_t w, h;
  const uint8_t* data;  // 8-bit alpha
};
