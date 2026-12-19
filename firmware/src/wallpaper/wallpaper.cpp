#include "wallpaper.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vector>
#include "../gfx/assets.h"
#include "../state.h"
#include "../widgets/platform.h"

namespace wallpaper {
namespace {

const char* PATH = "/wp.bin";
const int MAX_FRAMES = 96;
const size_t FRAME_PX = SCREEN_W * SCREEN_H;

struct Layer {
  uint8_t type = 0;  // 0 text, 1 time, 2 date
  uint8_t font = 0, size = 34, align = 0, shadow = 1, format = 0;
  int16_t x = 0, y = 0;
  uint16_t color = 0xFFFF;
  std::string text;
};

// Only the compressed file is kept in memory; frames are decoded one at a time while playing.
uint8_t* file = nullptr;
size_t fileLen = 0;
std::vector<uint32_t> offs, sizes;
std::vector<uint16_t> delays;
uint16_t* fb = nullptr;  // the frame on screen
int shown = -1;
size_t savePos = 0;
bool saving = false;
uint32_t savedHash = 0;  // FNV-1a of the file in flash (0 = none); the app re-sends when it differs

uint32_t fnv(const uint8_t* d, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; i++) h = (h ^ d[i]) * 16777619u;
  return h;
}
std::vector<Layer> layers;
uint16_t bg = 0;
uint32_t frameStart = 0;
size_t cur = 0;

uint16_t rd16(const uint8_t* p) { return p[0] | (p[1] << 8); }
uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

// Frame codecs: "qoif" = QOI (https://qoiformat.org) of the picture, "qoid" = QOI of the 5/6/5-bit
// difference to the previous frame (still parts become long runs), "r565" = raw little-endian RGB565.
bool qoiDecode(const uint8_t* d, size_t n, uint16_t* out, const uint16_t* prev) {
  if (n >= 4 + FRAME_PX * 2 && memcmp(d, "r565", 4) == 0) {
    for (size_t i = 0; i < FRAME_PX; i++) out[i] = d[4 + i * 2] | (d[5 + i * 2] << 8);
    return true;
  }
  if (n < 22) return false;
  bool delta = memcmp(d, "qoid", 4) == 0;
  if (!delta && memcmp(d, "qoif", 4) != 0) return false;
  if (delta && !prev) return false;
  uint32_t w = (d[4] << 24) | (d[5] << 16) | (d[6] << 8) | d[7];
  uint32_t h = (d[8] << 24) | (d[9] << 16) | (d[10] << 8) | d[11];
  if (w != SCREEN_W || h != SCREEN_H) return false;
  uint8_t idx[64][4] = {};
  uint8_t px[4] = {0, 0, 0, 255};
  size_t p = 14, end = n - 8;
  int run = 0;
  for (size_t i = 0; i < FRAME_PX; i++) {
    if (run > 0) {
      run--;
    } else if (p < end) {
      uint8_t b1 = d[p++];
      if (b1 == 0xFE) {
        px[0] = d[p++];
        px[1] = d[p++];
        px[2] = d[p++];
      } else if (b1 == 0xFF) {
        px[0] = d[p++];
        px[1] = d[p++];
        px[2] = d[p++];
        px[3] = d[p++];
      } else if ((b1 & 0xC0) == 0x00) {
        memcpy(px, idx[b1], 4);
      } else if ((b1 & 0xC0) == 0x40) {
        px[0] += ((b1 >> 4) & 3) - 2;
        px[1] += ((b1 >> 2) & 3) - 2;
        px[2] += (b1 & 3) - 2;
      } else if ((b1 & 0xC0) == 0x80) {
        uint8_t b2 = d[p++];
        int vg = (b1 & 0x3F) - 32;
        px[0] += vg - 8 + ((b2 >> 4) & 0x0F);
        px[1] += vg;
        px[2] += vg - 8 + (b2 & 0x0F);
      } else {
        run = b1 & 0x3F;
      }
      memcpy(idx[(px[0] * 3 + px[1] * 5 + px[2] * 7 + px[3] * 11) % 64], px, 4);
    }
    if (delta) {
      uint16_t q = prev[i];
      out[i] = (uint16_t)(((((q >> 11) + px[0]) & 31) << 11) | ((((q >> 5) + px[1]) & 63) << 5) | (((q & 31) + px[2]) & 31));
    } else {
      out[i] = rgb(px[0], px[1], px[2]);
    }
  }
  return true;
}

void clear() {
  if (saving) plat::streamEnd(false);
  saving = false;
  if (file) free(file);
  file = nullptr;
  fileLen = 0;
  offs.clear();
  sizes.clear();
  delays.clear();
  layers.clear();
  cur = 0;
  shown = -1;
}

// Puts frame i into fb (frames after the first may be stored as a difference to the one before).
bool showFrame(size_t i) {
  if ((int)i == shown) return true;
  if (!fb) fb = (uint16_t*)plat::memRealloc(nullptr, FRAME_PX * 2);
  if (!fb) return false;
  plat::crumb(0, "wallpaper frame");
  size_t from = (shown >= 0 && (size_t)shown + 1 == i) ? i : 0;
  for (size_t k = from; k <= i; k++) {
    if (!qoiDecode(file + offs[k], sizes[k], fb, k ? fb : nullptr)) {
      shown = -1;
      return false;
    }
    shown = (int)k;
  }
  return true;
}

bool parse(const uint8_t* d, size_t n, bool decode, std::string& err) {  // decode: check frames + adopt
  if (n < 10 || memcmp(d, "DWP1", 4) != 0) {
    err = "not a wallpaper file";
    return false;
  }
  int count = rd16(d + 4), nl = d[6];
  if (count < 1 || count > MAX_FRAMES) {
    err = "1–96 frames supported";
    return false;
  }
  size_t p = 10;
  std::vector<uint16_t> dl;
  std::vector<uint32_t> sz;
  for (int i = 0; i < count; i++) {
    if (p + 6 > n) {
      err = "truncated file";
      return false;
    }
    dl.push_back(rd16(d + p));
    sz.push_back(rd32(d + p + 2));
    p += 6;
  }
  std::vector<Layer> ls;
  for (int i = 0; i < nl; i++) {
    if (p + 16 > n) {
      err = "truncated layers";
      return false;
    }
    Layer l;
    l.type = d[p];
    l.font = d[p + 1];
    l.size = d[p + 2];
    l.align = d[p + 3];
    l.x = (int16_t)rd16(d + p + 4);
    l.y = (int16_t)rd16(d + p + 6);
    uint32_t c = rd32(d + p + 8);
    l.color = hex(c & 0xFFFFFF);
    l.shadow = d[p + 12];
    l.format = d[p + 13];
    int tl = d[p + 14];
    p += 15;
    if (p + tl > n) {
      err = "truncated text";
      return false;
    }
    l.text.assign((const char*)d + p, tl);
    p += tl;
    ls.push_back(l);
  }
  size_t total = 0;
  for (auto s : sz) total += s;
  if (p + total > n) {
    err = "truncated frames";
    return false;
  }
  if (!decode) return true;
  // check every frame decodes before switching over (into a scratch frame)
  uint16_t* tmp = (uint16_t*)plat::memRealloc(nullptr, FRAME_PX * 2);
  if (!tmp) {
    err = "out of memory";
    return false;
  }
  size_t q = p;
  for (int i = 0; i < count; i++) {
    if (!qoiDecode(d + q, sz[i], tmp, i ? tmp : nullptr)) {
      plat::memFree(tmp);
      err = "bad image data";
      return false;
    }
    q += sz[i];
  }
  plat::memFree(tmp);
  clear();
  bg = rd16(d + 8);
  for (int i = 0; i < count; i++) {
    offs.push_back(p);
    p += sz[i];
  }
  sizes = sz;
  delays = dl;
  layers = ls;
  return true;
}

const char* DAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
const char* MONTHS[] = {"January", "February", "March",     "April",   "May",      "June",
                        "July",    "August",   "September", "October", "November", "December"};

void layerText(const Layer& l, char* b, size_t n) {
  if (l.type == 0) {
    snprintf(b, n, "%s", l.text.c_str());
    return;
  }
  if (!S.timeValid) {
    snprintf(b, n, l.type == 1 ? "--:--" : "");
    return;
  }
  const tm& t = S.now;
  if (l.type == 1) {
    int h = t.tm_hour;
    bool h12 = l.format == 2 || (l.format == 0 && !S.set.clock24);
    if (h12) {
      h %= 12;
      if (!h) h = 12;
    }
    if (l.format == 1) snprintf(b, n, "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);
    else snprintf(b, n, h12 ? "%d:%02d" : "%02d:%02d", h, t.tm_min);
  } else {
    switch (l.format) {
      case 0: snprintf(b, n, "%s", DAYS[t.tm_wday]); break;
      case 1: snprintf(b, n, "%s %d", MONTHS[t.tm_mon], t.tm_mday); break;
      case 3: snprintf(b, n, "%d.%d.%d", t.tm_mday, t.tm_mon + 1, t.tm_year + 1900); break;
      default: snprintf(b, n, "%s, %s %d", DAYS[t.tm_wday], MONTHS[t.tm_mon], t.tm_mday); break;
    }
  }
}

}  // namespace

const Font& font(int family, int size) {
  static const Font* inter[] = {&F12, &F14, &F17, &F22, &F34, &F56, &F92};
  static const Font* pop[] = {&P17, &P17, &P17, &P34, &P34, &P56, &P92};
  static const Font* lora[] = {&L17, &L17, &L17, &L34, &L34, &L56, &L92};
  static const Font* mono[] = {&M17, &M17, &M17, &M34, &M34, &M56, &M92};
  const Font** t = family == 1 ? pop : family == 2 ? lora : family == 3 ? mono : inter;
  int i = size <= 12 ? 0 : size <= 15 ? 1 : size <= 19 ? 2 : size <= 28 ? 3 : size <= 45 ? 4 : size <= 74 ? 5 : 6;
  return *t[i];
}

void begin() {
  std::string data, err;
  plat::fileRemove(std::string(PATH) + ".tmp");  // an unfinished save
  if (!plat::fileRead(PATH, data) || data.empty()) return;
  uint8_t* b = (uint8_t*)plat::memRealloc(nullptr, data.size());
  if (!b) return;
  memcpy(b, data.data(), data.size());
  if (parse(b, data.size(), true, err)) {
    file = b;
    fileLen = data.size();
    savedHash = fnv(file, fileLen);
  } else {
    plat::memFree(b);
    char m[120];
    snprintf(m, sizeof m, "wallpaper: %s", err.c_str());
    plat::log(m);
  }
}

bool present() { return file != nullptr || !layers.empty(); }

uint32_t storedHash() { return savedHash; }

size_t frameCount() { return offs.size(); }
const uint16_t* frameData(size_t i) { return i < offs.size() && showFrame(i) ? fb : nullptr; }

bool install(uint8_t* data, size_t len, std::string& err) {
  if (!parse(data, len, true, err)) {
    free(data);
    return false;
  }
  file = data;
  fileLen = len;
  // saved to flash a little at a time from loop(), so the screen and WiFi keep running.
  // The old one goes first: two big files may not fit side by side.
  savedHash = 0;
  plat::fileRemove(PATH);
  saving = plat::streamBegin(PATH);
  savePos = 0;
  return true;
}

void loop() {
  if (!saving) return;
  size_t n = fileLen - savePos < 4096 ? fileLen - savePos : 4096;
  if (!plat::streamWrite(file + savePos, n)) {
    plat::streamEnd(false);
    saving = false;
    plat::log("wallpaper: couldn't save (storage full?)");
    return;
  }
  savePos += n;
  if (savePos >= fileLen) {
    saving = false;
    bool ok = plat::streamEnd(true);
    if (ok) savedHash = fnv(file, fileLen);
    plat::log(ok ? "wallpaper: saved" : "wallpaper: couldn't save");
  }
}

bool draw(Canvas& c, uint32_t ms) {
  if (offs.empty()) {
    c.text(160, 84, "Wallpaper", F22, 0xFFFF, CENTER);
    c.text(160, 108, "Design it in the Deck app → Apps → Wallpaper", F12, hex(0x8E8E93), CENTER);
    return false;
  }
  bool anim = offs.size() > 1;
  if (anim) {
    uint16_t d = delays[cur] ? delays[cur] : 100;
    if (ms - frameStart >= d) {
      cur = (cur + 1) % offs.size();
      frameStart = ms;
    }
  }
  if (showFrame(cur)) c.image(0, 0, SCREEN_W, SCREEN_H, fb);
  else c.fillRect(0, 0, SCREEN_W, SCREEN_H, bg);
  char b[160];
  for (auto& l : layers) {
    layerText(l, b, sizeof b);
    if (!b[0]) continue;
    const Font& f = font(l.font, l.size);
    Align a = l.align == 1 ? CENTER : l.align == 2 ? RIGHT : LEFT;
    bool tab = l.type == 1;
    if (l.shadow) {
      c.text(l.x + 1, l.y + 2, b, f, 0, a, 110, tab);
      c.text(l.x, l.y + 1, b, f, 0, a, 90, tab);
    }
    c.text(l.x, l.y, b, f, l.color, a, 255, tab);
  }
  return anim;
}

}  // namespace wallpaper
