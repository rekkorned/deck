#include "canvas.h"
#include <math.h>
#include <string.h>

static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

uint16_t blend565(uint16_t bg, uint16_t fg, uint8_t a) {
  // 5-6-5 blend using the 32-bit spread trick
  uint32_t A = (a + 4) >> 3;  // 0..32
  uint32_t b = (bg | ((uint32_t)bg << 16)) & 0x07E0F81F;
  uint32_t f = (fg | ((uint32_t)fg << 16)) & 0x07E0F81F;
  uint32_t r = (b + (((f - b) * A) >> 5)) & 0x07E0F81F;
  return (uint16_t)(r | (r >> 16));
}

uint16_t mix565(uint16_t a, uint16_t b, float t) { return blend565(a, b, (uint8_t)clampf(t * 255.f, 0, 255)); }

uint16_t scale565(uint16_t c, float k) {
  k = clampf(k, 0, 1);
  int r = (int)(((c >> 11) & 31) * k), g = (int)(((c >> 5) & 63) * k), b = (int)((c & 31) * k);
  return (uint16_t)((r << 11) | (g << 5) | b);
}

void Canvas::begin(uint16_t* b, int w, int h) {
  buf = b;
  W = w;
  H = h;
  noClip();
}

void Canvas::clip(int x0, int y0, int x1, int y1) {
  cx0 = x0 < 0 ? 0 : x0;
  cy0 = y0 < 0 ? 0 : y0;
  cx1 = x1 > W ? W : x1;
  cy1 = y1 > H ? H : y1;
}
void Canvas::noClip() { clip(0, 0, W, H); }

void Canvas::clear(uint16_t c) {
  for (int i = 0; i < W * H; i++) buf[i] = c;
}

void Canvas::fillRect(int x, int y, int w, int h, uint16_t c, uint8_t a) {
  x += ox;
  y += oy;
  int x0 = x < cx0 ? cx0 : x, y0 = y < cy0 ? cy0 : y;
  int x1 = x + w > cx1 ? cx1 : x + w, y1 = y + h > cy1 ? cy1 : y + h;
  int aa = (a * ga) / 255;
  if (aa <= 0) return;
  for (int yy = y0; yy < y1; yy++) {
    uint16_t* row = buf + yy * W;
    if (aa >= 255)
      for (int xx = x0; xx < x1; xx++) row[xx] = c;
    else
      for (int xx = x0; xx < x1; xx++) row[xx] = blend565(row[xx], c, aa);
  }
}

void Canvas::gradientV(int x, int y, int w, int h, uint16_t top, uint16_t bottom) {
  for (int i = 0; i < h; i++) {
    uint16_t c = mix565(top, bottom, h > 1 ? (float)i / (h - 1) : 0);
    fillRect(x, y + i, w, 1, c);
  }
}

static inline float sdRoundBox(float px, float py, float hw, float hh, float r) {
  float qx = fabsf(px) - (hw - r), qy = fabsf(py) - (hh - r);
  float mx = qx > 0 ? qx : 0, my = qy > 0 ? qy : 0;
  float in = qx > qy ? qx : qy;
  return sqrtf(mx * mx + my * my) + (in < 0 ? in : 0) - r;
}

void Canvas::roundRect(float x, float y, float w, float h, float r, uint16_t c, uint8_t a) {
  if (w <= 0 || h <= 0) return;
  x += ox;
  y += oy;
  if (r > w / 2) r = w / 2;
  if (r > h / 2) r = h / 2;
  float hw = w / 2, hh = h / 2, cxp = x + hw, cyp = y + hh;
  int X0 = (int)floorf(x), Y0 = (int)floorf(y), X1 = (int)ceilf(x + w), Y1 = (int)ceilf(y + h);
  if (X0 < cx0) X0 = cx0;
  if (Y0 < cy0) Y0 = cy0;
  if (X1 > cx1) X1 = cx1;
  if (Y1 > cy1) Y1 = cy1;
  for (int yy = Y0; yy < Y1; yy++) {
    float py = yy + 0.5f - cyp;
    float qy = fabsf(py) - (hh - r);
    if (qy <= -0.5f && fabsf(py) <= hh - 0.5f) {
      // straight section: solid middle, AA only at horizontal edges
      int xa = (int)ceilf(x + 0.5f), xb = (int)floorf(x + w - 0.5f);
      for (int xx = X0; xx < X1; xx++) {
        if (xx >= xa && xx < xb) {
          px(xx, yy, c, a);
          continue;
        }
        float d = sdRoundBox(xx + 0.5f - cxp, py, hw, hh, r);
        px(xx, yy, c, (int)(clampf(0.5f - d, 0, 1) * a));
      }
    } else {
      for (int xx = X0; xx < X1; xx++) {
        float d = sdRoundBox(xx + 0.5f - cxp, py, hw, hh, r);
        if (d < 0.5f) px(xx, yy, c, (int)(clampf(0.5f - d, 0, 1) * a));
      }
    }
  }
}

void Canvas::circle(float cx, float cy, float r, uint16_t c, uint8_t a) { roundRect(cx - r, cy - r, r * 2, r * 2, r, c, a); }

void Canvas::ring(float cx, float cy, float r, float t, uint16_t c, uint8_t a) { arc(cx, cy, r, t, 0, 360, c, a); }

void Canvas::arc(float cx, float cy, float r, float t, float a0, float sweep, uint16_t c, uint8_t a) {
  if (sweep < 0.3f) return;
  cx += ox;
  cy += oy;
  bool full = sweep >= 359.9f;
  float ro = r + t / 2, ri = r - t / 2, ht = t / 2;
  const float D2R = 0.0174532925f;
  float e0 = a0 * D2R, e1 = (a0 + sweep) * D2R;
  float c0x = cx + sinf(e0) * r, c0y = cy - cosf(e0) * r;
  float c1x = cx + sinf(e1) * r, c1y = cy - cosf(e1) * r;
  int X0 = (int)floorf(cx - ro - 1), X1 = (int)ceilf(cx + ro + 1);
  int Y0 = (int)floorf(cy - ro - 1), Y1 = (int)ceilf(cy + ro + 1);
  if (X0 < cx0) X0 = cx0;
  if (Y0 < cy0) Y0 = cy0;
  if (X1 > cx1) X1 = cx1;
  if (Y1 > cy1) Y1 = cy1;
  for (int yy = Y0; yy < Y1; yy++) {
    float dy = yy + 0.5f - cy;
    for (int xx = X0; xx < X1; xx++) {
      float dx = xx + 0.5f - cx;
      float d = sqrtf(dx * dx + dy * dy);
      float radial = clampf(fminf(ro - d, d - ri) + 0.5f, 0, 1);
      if (radial <= 0) continue;
      float cov;
      if (full) {
        cov = radial;
      } else {
        float ang = atan2f(dx, -dy);
        if (ang < 0) ang += 6.2831853f;
        float rel = ang - e0;
        while (rel < 0) rel += 6.2831853f;
        while (rel >= 6.2831853f) rel -= 6.2831853f;
        float sw = sweep * D2R;
        if (rel <= sw) {
          float edge = fminf(rel, sw - rel) * d;
          cov = radial * clampf(edge + 0.5f, 0, 1);
        } else {
          cov = 0;
        }
        // round caps
        float d0 = sqrtf((xx + 0.5f - c0x) * (xx + 0.5f - c0x) + (yy + 0.5f - c0y) * (yy + 0.5f - c0y));
        float d1 = sqrtf((xx + 0.5f - c1x) * (xx + 0.5f - c1x) + (yy + 0.5f - c1y) * (yy + 0.5f - c1y));
        float capc = clampf(ht - fminf(d0, d1) + 0.5f, 0, 1);
        if (capc > cov) cov = capc;
      }
      if (cov > 0) px(xx, yy, c, (int)(cov * a));
    }
  }
}

void Canvas::wedge(float cx, float cy, float r, float a0, float sweep, uint16_t c, uint8_t a) {
  if (sweep < 0.3f || r <= 0) return;
  if (sweep > 360) sweep = 360;
  cx += ox;
  cy += oy;
  const float D2R = 0.0174532925f, TAU = 6.2831853f;
  float e0 = fmodf(a0, 360.f) * D2R, sw = sweep * D2R;
  if (e0 < 0) e0 += TAU;
  bool full = sweep >= 359.9f;
  int X0 = (int)floorf(cx - r - 1), X1 = (int)ceilf(cx + r + 1);
  int Y0 = (int)floorf(cy - r - 1), Y1 = (int)ceilf(cy + r + 1);
  if (X0 < cx0) X0 = cx0;
  if (Y0 < cy0) Y0 = cy0;
  if (X1 > cx1) X1 = cx1;
  if (Y1 > cy1) Y1 = cy1;
  for (int yy = Y0; yy < Y1; yy++) {
    float dy = yy + 0.5f - cy;
    for (int xx = X0; xx < X1; xx++) {
      float dx = xx + 0.5f - cx;
      float d = sqrtf(dx * dx + dy * dy);
      float cov = clampf(r - d + 0.5f, 0, 1);
      if (cov <= 0) continue;
      if (!full) {
        float ang = atan2f(dx, -dy);
        if (ang < 0) ang += TAU;
        float rel = ang - e0;
        while (rel < 0) rel += TAU;
        while (rel >= TAU) rel -= TAU;
        if (rel > sw) {
          // distance (in px) to the nearer straight edge, for anti-aliasing just outside it
          float out = fminf(rel - sw, TAU - rel) * d;
          cov *= clampf(0.5f - out, 0, 1);
        } else {
          cov *= clampf(fminf(rel, sw - rel) * d + 0.5f, 0, 1);
          if (d < 1) cov = clampf(r - d + 0.5f, 0, 1);  // the tip
        }
      }
      if (cov > 0) px(xx, yy, c, (int)(cov * a));
    }
  }
}

void Canvas::line(float x1, float y1, float x2, float y2, float w, uint16_t c, uint8_t a) {
  x1 += ox;
  x2 += ox;
  y1 += oy;
  y2 += oy;
  float r = w / 2;
  int X0 = (int)floorf(fminf(x1, x2) - r - 1), X1 = (int)ceilf(fmaxf(x1, x2) + r + 1);
  int Y0 = (int)floorf(fminf(y1, y2) - r - 1), Y1 = (int)ceilf(fmaxf(y1, y2) + r + 1);
  if (X0 < cx0) X0 = cx0;
  if (Y0 < cy0) Y0 = cy0;
  if (X1 > cx1) X1 = cx1;
  if (Y1 > cy1) Y1 = cy1;
  float dx = x2 - x1, dy = y2 - y1, L2 = dx * dx + dy * dy;
  for (int yy = Y0; yy < Y1; yy++)
    for (int xx = X0; xx < X1; xx++) {
      float px0 = xx + 0.5f - x1, py0 = yy + 0.5f - y1;
      float t = L2 > 0 ? clampf((px0 * dx + py0 * dy) / L2, 0, 1) : 0;
      float ex = px0 - dx * t, ey = py0 - dy * t;
      float d = sqrtf(ex * ex + ey * ey) - r;
      if (d < 0.5f) px(xx, yy, c, (int)(clampf(0.5f - d, 0, 1) * a));
    }
}

void Canvas::mask(int x, int y, int w, int h, const uint8_t* m, uint16_t c, uint8_t a) {
  x += ox;
  y += oy;
  for (int j = 0; j < h; j++) {
    int yy = y + j;
    if (yy < cy0 || yy >= cy1) continue;
    const uint8_t* row = m + j * w;
    for (int i = 0; i < w; i++) {
      uint8_t v = row[i];
      if (v) px(x + i, yy, c, (v * a) / 255);
    }
  }
}

void Canvas::image(int x, int y, int w, int h, const uint16_t* img, float radius, uint8_t a) {
  x += ox;
  y += oy;
  float hw = w / 2.f, hh = h / 2.f;
  for (int j = 0; j < h; j++) {
    int yy = y + j;
    if (yy < cy0 || yy >= cy1) continue;
    float py = j + 0.5f - hh;
    bool corner = radius > 0 && (fabsf(py) > hh - radius);
    for (int i = 0; i < w; i++) {
      int xx = x + i;
      if (xx < cx0 || xx >= cx1) continue;
      int cov = a;
      if (radius > 0 && (corner || i < 1 || i >= w - 1)) {
        float d = sdRoundBox(i + 0.5f - hw, py, hw, hh, radius);
        cov = (int)(clampf(0.5f - d, 0, 1) * a);
      }
      px(xx, yy, img[j * w + i], cov);
    }
  }
}

uint32_t utf8Next(const char*& s) {
  uint8_t c = (uint8_t)*s;
  if (!c) return 0;
  s++;
  if (c < 0x80) return c;
  int n = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : (c >= 0xC0) ? 1 : 0;
  uint32_t cp = c & (0x3F >> n);
  for (int i = 0; i < n && *s; i++) cp = (cp << 6) | ((uint8_t)*s++ & 0x3F);
  return cp;
}

const Glyph* findGlyph(const Font& f, uint32_t cp) {
  int lo = 0, hi = f.count - 1;
  while (lo <= hi) {
    int mid = (lo + hi) >> 1;
    uint16_t v = f.glyphs[mid].cp;
    if (v == cp) return &f.glyphs[mid];
    if (v < cp) lo = mid + 1;
    else hi = mid - 1;
  }
  return nullptr;
}

static const Glyph* glyphFor(const Font& f, uint32_t cp) {
  if (cp == 0x2212) {  // minus: fall back to hyphen
    const Glyph* g = findGlyph(f, cp);
    return g ? g : findGlyph(f, '-');
  }
  const Glyph* g = findGlyph(f, cp);
  if (!g) g = findGlyph(f, '?');
  return g;
}

static inline bool isDigit(uint32_t cp) { return cp >= '0' && cp <= '9'; }

float Canvas::measure(const char* s, const Font& f, bool tab) {
  float w = 0;
  while (*s) {
    uint32_t cp = utf8Next(s);
    const Glyph* g = glyphFor(f, cp);
    if (!g) continue;
    w += (tab && isDigit(cp) ? f.digitAdv4 : g->adv4) / 4.f;
  }
  return w;
}

float Canvas::textRun(float x, int y, const char* s, const Font& f, uint16_t c, uint8_t a, bool tab, float fadeAt,
                      float fadeW) {
  float pen = x;
  while (*s) {
    uint32_t cp = utf8Next(s);
    const Glyph* g = glyphFor(f, cp);
    if (!g) continue;
    float adv = (tab && isDigit(cp) ? f.digitAdv4 : g->adv4) / 4.f;
    float shift = (tab && isDigit(cp)) ? (f.digitAdv4 - g->adv4) / 8.f : 0;
    if (g->w) {
      int gx = (int)floorf(pen + shift + 0.5f) + g->xo, gy = y + g->yo;
      if (fadeW <= 0) {
        mask(gx, gy, g->w, g->h, f.data + g->off, c, a);
      } else {
        if (gx > fadeAt + fadeW) break;
        const uint8_t* m = f.data + g->off;
        for (int j = 0; j < g->h; j++)
          for (int i = 0; i < g->w; i++) {
            uint8_t v = m[j * g->w + i];
            if (!v) continue;
            float k = 1.f - clampf((gx + i - fadeAt) / fadeW, 0, 1);
            if (k <= 0) continue;
            px(gx + i + ox, gy + j + oy, c, (int)(v * a / 255 * k));
          }
      }
    }
    pen += adv;
  }
  return pen - x;
}

float Canvas::text(float x, int y, const char* s, const Font& f, uint16_t c, Align al, uint8_t a, bool tab) {
  float w = measure(s, f, tab);
  if (al == CENTER) x -= w / 2;
  else if (al == RIGHT) x -= w;
  textRun(x, y, s, f, c, a, tab, 0, 0);
  return w;
}

void Canvas::textFade(float x, int y, const char* s, const Font& f, uint16_t c, float maxW, uint8_t a) {
  float w = measure(s, f);
  if (w <= maxW) {
    textRun(x, y, s, f, c, a, false, 0, 0);
    return;
  }
  textRun(x, y, s, f, c, a, false, x + maxW - 24, 24);
}

void Canvas::ellipsize(const char* s, const Font& f, float maxW, char* out, int n) {
  if (measure(s, f) <= maxW) {
    strncpy(out, s, n - 1);
    out[n - 1] = 0;
    return;
  }
  const char* ell = "\xE2\x80\xA6";
  float ew = measure(ell, f);
  float w = 0;
  const char* p = s;
  const char* lastOk = s;
  while (*p) {
    const char* q = p;
    uint32_t cp = utf8Next(q);
    const Glyph* g = glyphFor(f, cp);
    float adv = g ? g->adv4 / 4.f : 0;
    if (w + adv + ew > maxW) break;
    w += adv;
    p = q;
    lastOk = p;
  }
  int len = (int)(lastOk - s);
  while (len > 0 && s[len - 1] == ' ') len--;
  if (len > n - 4) len = n - 4;
  memcpy(out, s, len);
  memcpy(out + len, ell, 3);
  out[len + 3] = 0;
}
