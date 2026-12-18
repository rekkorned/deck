#include "ui.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../gfx/assets.h"
#include "../widgets/widgets.h"
#include "../wallpaper/wallpaper.h"

// ---------------------------------------------------------------- palette
static const uint16_t BG = 0x0000;
static const uint16_t WHITE = hex(0xFFFFFF);
static const uint16_t GRAY = hex(0x8E8E93);
static const uint16_t GRAY2 = hex(0x48484A);
static const uint16_t GRAY3 = hex(0x2C2C2E);
static const uint16_t ORANGE = hex(0xFF9F0A);
static const uint16_t YELLOW = hex(0xFFD60A);
static const uint16_t BLUE = hex(0x0A84FF);
static const uint16_t CYAN = hex(0x64D2FF);
static const uint16_t GREEN = hex(0x30D158);
static const uint16_t PINK = hex(0xFF375F);
static const uint16_t MOONC = hex(0xE8E6F0);
static const uint16_t CLOUDC = hex(0xF2F2F7);

static inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
static inline float easeOut(float t) {
  t = clampf(t, 0, 1);
  float u = 1 - t;
  return 1 - u * u * u * u;  // quart
}
static inline float easeInOut(float t) {
  t = clampf(t, 0, 1);
  return t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2;
}

// Exponential smoothing toward a target, frame-rate independent.
struct Smooth {
  float v = 0;
  bool init = false;
  float step(float target, float dtMs, float tauMs = 220) {
    if (!init) {
      v = target;
      init = true;
    }
    v += (target - v) * (1 - expf(-dtMs / tauMs));
    return v;
  }
  bool settled(float target) const { return fabsf(v - target) < 0.15f; }
};

static uint32_t gNow = 0, gDt = 16;
static bool gAnim = false;  // set by drawing code when it needs more frames

// ---------------------------------------------------------------- shared bits
static const char* DAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char* MONTHS[] = {"January", "February", "March",     "April",   "May",      "June",
                               "July",    "August",   "September", "October", "November", "December"};

static void fmtTemp(char* b, int n, float t) {
  int v = (int)lroundf(t);
  if (v < 0) snprintf(b, n, "\xE2\x88\x92%d°", -v);  // real minus sign
  else snprintf(b, n, "%d°", v);
}

static void emptyState(Canvas& c, const Icon& ic, const char* title, const char* sub) {
  c.iconC(ic, 160, 58, GRAY2);
  c.text(160, 112, title, F17, WHITE, CENTER);
  c.text(160, 133, sub, F12, GRAY, CENTER);
}

// Weather glyph composed from layers. k: 0 small, 1 medium, 2 large
static void weatherIcon(Canvas& c, int code, bool day, int cx, int cy, int k, uint16_t bg) {
  const Icon* SUN[] = {&I_sun_18, &I_sun_22, &I_sun_52};
  const Icon* MOON[] = {&I_moon_18, &I_moon_22, &I_moon_52};
  const Icon* CLOUD[] = {&I_cloud_18, &I_cloud_22, &I_cloud_52};
  const Icon* FOG[] = {&I_fog_18, &I_fog_22, &I_fog_52};
  const Icon* DROP[] = {&I_drop_8, &I_drop_10, &I_drop_18};
  const Icon* SNOW[] = {&I_snow_8, &I_snow_10, &I_snow_18};
  const Icon* BOLT[] = {&I_bolt_10, &I_bolt_12, &I_bolt_24};
  int S = CLOUD[k]->w;
  const Icon& orb = day ? *SUN[k] : *MOON[k];
  uint16_t orbC = day ? YELLOW : MOONC;

  auto cloud = [&](int x, int y, uint16_t col) {
    const Icon& cl = *CLOUD[k];
    int h = k == 2 ? 3 : 1;  // halo so the cloud separates from what is behind it
    for (int dx = -h; dx <= h; dx += h)
      for (int dy = -h; dy <= h; dy += h) c.iconC(cl, x + dx, y + dy, bg);
    c.iconC(cl, x, y, col);
  };

  if (code == 0) {
    c.iconC(orb, cx, cy, orbC);
    return;
  }
  if (code == 1 || code == 2) {
    c.iconC(orb, cx - S / 5, cy - S / 5, orbC);
    cloud(cx + S / 8, cy + S / 8, CLOUDC);
    return;
  }
  if (code == 3) {
    c.iconC(*CLOUD[k], cx, cy, hex(0xD1D1D6));
    return;
  }
  if (code == 45 || code == 48) {
    c.iconC(*FOG[k], cx, cy, hex(0xC7C7CC));
    return;
  }
  bool rain = (code >= 51 && code <= 67) || (code >= 80 && code <= 82);
  bool snow = (code >= 71 && code <= 77) || code == 85 || code == 86;
  bool thunder = code >= 95;
  bool shower = (code >= 80 && code <= 86);
  int cyc = cy - S / 6;
  if (shower) c.iconC(orb, cx - S / 4, cyc - S / 5, orbC);
  cloud(cx, cyc, CLOUDC);
  int py = cyc + S / 2 + (k == 2 ? 2 : 0);
  int sp = S / 3;
  if (thunder) {
    c.iconC(*BOLT[k], cx, py + BOLT[k]->h / 4, YELLOW);
  } else if (rain || snow) {
    const Icon& p = rain ? *DROP[k] : *SNOW[k];
    uint16_t pc = rain ? CYAN : WHITE;
    int n = (code == 51 || code == 61 || code == 80 || code == 71) ? 2 : 3;
    for (int i = 0; i < n; i++) {
      int x = cx + (i - (n - 1) / 2.f) * sp;
      c.iconC(p, x, py + (i % 2) * (S / 10), pc);
    }
  }
}

namespace ui {
void weatherIcon(Canvas& c, int code, bool day, int cx, int cy, int k) { ::weatherIcon(c, code, day, cx, cy, k, BG); }
}  // namespace ui

static const char* weatherText(int code) {
  if (code == 0) return "Clear";
  if (code == 1) return "Mostly clear";
  if (code == 2) return "Partly cloudy";
  if (code == 3) return "Overcast";
  if (code == 45 || code == 48) return "Fog";
  if (code >= 51 && code <= 57) return "Drizzle";
  if (code >= 61 && code <= 67) return "Rain";
  if (code >= 71 && code <= 77) return "Snow";
  if (code >= 80 && code <= 82) return "Showers";
  if (code == 85 || code == 86) return "Snow showers";
  if (code >= 95) return "Thunderstorm";
  return "";
}

// ---------------------------------------------------------------- clock
static char clkPrev[8] = "", clkCur[8] = "";
static uint32_t clkChangeAt = 0;

static void drawClock(Canvas& c) {
  const tm& t = S.now;
  if (!S.timeValid) {
    c.text(160, 100, "--:--", F92, GRAY2, CENTER, 255, true);
    c.text(160, 140, "Syncing time…", F12, GRAY, CENTER);
    return;
  }
  int hh = t.tm_hour;
  if (!S.set.clock24) {
    hh %= 12;
    if (!hh) hh = 12;
  }
  char now[8];
  snprintf(now, sizeof now, S.set.clock24 ? "%02d:%02d" : "%d:%02d", hh, t.tm_min);
  if (strcmp(now, clkCur) != 0) {
    if (clkCur[0]) {
      strcpy(clkPrev, clkCur);
      clkChangeAt = gNow;
    }
    strcpy(clkCur, now);
  }

  // Top row: date + weather glance
  char date[48];
  snprintf(date, sizeof date, "%s, %s %d", DAYS[t.tm_wday], MONTHS[t.tm_mon], t.tm_mday);
  c.text(18, 30, date, F17, ORANGE);
  if (S.weather.valid) {
    char tb[12];
    fmtTemp(tb, sizeof tb, S.weather.temp);
    float tw = Canvas::measure(tb, F17);
    c.text(302, 30, tb, F17, WHITE, RIGHT);
    weatherIcon(c, S.weather.code, S.weather.isDay, (int)(302 - tw - 15), 24, 0, BG);
  }

  // Big time with per-digit roll animation
  const Font& F = F92;
  int base = 140;
  float tw = Canvas::measure(clkCur, F, true);
  float x0 = 160 - tw / 2;
  float t01 = clkPrev[0] ? clampf((gNow - clkChangeAt) / 520.f, 0, 1) : 1;
  bool sameLen = strlen(clkPrev) == strlen(clkCur);
  if (t01 < 1) gAnim = true;
  float e = easeInOut(t01);
  int rowTop = base - F.capHeight - 6, rowBot = base + 8;
  int ox = c.originX();
  c.clip(ox, rowTop, ox + 320, rowBot);
  float pen = x0;
  for (int i = 0; clkCur[i]; i++) {
    char ch[2] = {clkCur[i], 0};
    bool changed = t01 < 1 && sameLen && clkPrev[i] != clkCur[i];
    float adv = Canvas::measure(ch, F, true);
    if (ch[0] == ':') {
      // colon blinks softly with seconds
      float ph = S.set.showSeconds ? 1.f : 0.55f + 0.45f * (t.tm_sec % 2 == 0 ? 1.f : 0.f);
      c.text(pen, base - 6, ":", F, WHITE, LEFT, (uint8_t)(255 * ph), true);
    } else if (changed) {
      char old[2] = {clkPrev[i], 0};
      int d = (int)(F.capHeight + 14);
      c.text(pen, base - (int)(e * d), old, F, WHITE, LEFT, (uint8_t)(255 * (1 - e)), true);
      c.text(pen, base + (int)((1 - e) * d), ch, F, WHITE, LEFT, (uint8_t)(255 * e), true);
    } else {
      c.text(pen, base, ch, F, WHITE, LEFT, 255, true);
    }
    pen += adv;
  }
  c.noClip();

  if (S.set.showSeconds) {
    // thin seconds progress under the time
    float w = 160 * (t.tm_sec / 59.f);
    c.roundRect(80, 156, 160, 3, 1.5f, GRAY3);
    c.roundRect(80, 156, w, 3, 1.5f, ORANGE);
  }
}

// ---------------------------------------------------------------- weather
static void drawWeather(Canvas& c) {
  const WeatherData& w = S.weather;
  if (!w.valid) {
    emptyState(c, I_wifi_40, "Loading weather", S.ip[0] ? "One moment…" : "Waiting for WiFi");
    return;
  }
  char b[24];
  // Left: location, big temperature, condition
  const char* city = S.set.city[0] ? S.set.city : "My location";
  c.icon(I_pin_12, 17, 9, GRAY);
  c.text(33, 20, city, F14, GRAY);
  fmtTemp(b, sizeof b, w.temp);
  c.text(13, 72, b, F56, WHITE);
  c.text(17, 94, weatherText(w.code), F14, WHITE);
  char hl[40];
  char tx[12], tn[12];
  fmtTemp(tx, sizeof tx, w.tmax);
  fmtTemp(tn, sizeof tn, w.tmin);
  snprintf(hl, sizeof hl, "H %s   L %s", tx, tn);
  // Right: big icon
  weatherIcon(c, w.code, w.isDay, 254, 46, 2, BG);
  c.text(303, 94, hl, F12, GRAY, RIGHT);

  // Hourly strip
  c.fillRect(17, 105, 286, 1, GRAY3);
  int n = w.hours > 6 ? 6 : w.hours;
  if (n <= 0) return;
  float colW = 286.f / n;
  for (int i = 0; i < n; i++) {
    float cx = 17 + colW * (i + 0.5f);
    char hb[8];
    if (i == 0) snprintf(hb, sizeof hb, "Now");
    else snprintf(hb, sizeof hb, "%d", w.hHour[i]);
    c.text(cx, 123, hb, F12, i == 0 ? WHITE : GRAY, CENTER);
    weatherIcon(c, w.hCode[i], w.hDay[i], (int)cx, 141, 0, BG);
    fmtTemp(b, sizeof b, (float)w.hTemp[i]);
    c.text(cx + 2, 165, b, F14, WHITE, CENTER);
  }
}

// ---------------------------------------------------------------- stats
static Smooth smCpu, smGpu, smRam;

static void statRing(Canvas& c, int cx, float v, uint16_t col, const char* label, const char* detail, bool live) {
  int cy = 70;
  float r = 37, th = 11;
  c.ring(cx, cy, r, th, scale565(col, 0.22f));
  if (live) c.arc(cx, cy, r, th, 0, 360.f * clampf(v, 0, 100) / 100.f, col);
  char b[8];
  if (live) snprintf(b, sizeof b, "%d", (int)lroundf(v));
  else snprintf(b, sizeof b, "–");
  float w = Canvas::measure(b, F22, true);
  float pw = live ? Canvas::measure("%", F12) : 0;
  float x = cx - (w + pw + 1) / 2;
  c.text(x, cy + 8, b, F22, WHITE, LEFT, 255, true);
  if (live) c.text(x + w + 1, cy + 8, "%", F12, GRAY);
  c.text(cx, 138, label, F14, WHITE, CENTER);
  c.text(cx, 156, detail, F12, GRAY, CENTER);
}

static void drawStats(Canvas& c) {
  const StatsData& s = S.stats;
  bool live = S.pcConnected && s.valid;
  if (!S.pcConnected) {
    emptyState(c, I_desktop_40, "Computer not connected", "Open the Deck app on your PC");
    return;
  }
  float cpu = smCpu.step(live ? s.cpu : 0, gDt, 260);
  float gpu = smGpu.step(live ? s.gpu : 0, gDt, 260);
  float ram = smRam.step(live ? s.ram : 0, gDt, 260);
  if (!smCpu.settled(s.cpu) || !smGpu.settled(s.gpu) || !smRam.settled(s.ram)) gAnim = true;
  char d1[24], d2[24], d3[24];
  if (s.cpuGhz > 0) snprintf(d1, sizeof d1, "%.1f GHz", s.cpuGhz);
  else snprintf(d1, sizeof d1, "Processor");
  if (s.gpuTemp >= 0) snprintf(d2, sizeof d2, "%d °C", (int)lroundf(s.gpuTemp));
  else snprintf(d2, sizeof d2, "Graphics");
  snprintf(d3, sizeof d3, "%.1f / %.0f GB", s.ramUsed, s.ramTotal);
  statRing(c, 56, cpu, BLUE, "CPU", d1, live);
  statRing(c, 160, gpu, GREEN, "GPU", d2, live);
  statRing(c, 264, ram, ORANGE, "RAM", d3, live);
}

// ---------------------------------------------------------------- media
static uint32_t mqVersion = 0, mqStart = 0;
static Smooth smProg;

static void fmtTime(char* b, int n, uint32_t ms) {
  uint32_t s = ms / 1000;
  snprintf(b, n, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

static void marquee(Canvas& c, int x, int y, int w, const char* s, const Font& f, uint16_t col) {
  float tw = Canvas::measure(s, f);
  if (tw <= w) {
    c.text(x, y, s, f, col);
    return;
  }
  const float gap = 36, speed = 0.028f;  // px per ms
  float cycle = (tw + gap) / speed;
  float pause = 2200;
  float t = fmodf((float)(gNow - mqStart), cycle + pause);
  float off = t < pause ? 0 : (t - pause) * speed;
  gAnim = true;
  int ox = c.originX();
  c.clip(ox + x, y - f.ascent - 2, ox + x + w, y + f.descent + 2);
  c.text(x - off, y, s, f, col);
  c.text(x - off + tw + gap, y, s, f, col);
  c.noClip();
}

static void drawMedia(Canvas& c) {
  const MediaData& m = S.media;
  if (!S.pcConnected) {
    emptyState(c, I_desktop_40, "Computer not connected", "Open the Deck app on your PC");
    return;
  }
  if (!m.valid) {
    emptyState(c, I_music_40, "Nothing playing", "Play some music on your PC");
    return;
  }
  if (m.version != mqVersion) {
    mqVersion = m.version;
    mqStart = gNow;
  }
  // Background wash from album colour
  if (m.hasArt) c.gradientV(0, 0, 320, 170, scale565(m.tint, 0.55f), scale565(m.tint, 0.08f));

  const int A = ART_SIZE, ax = 14, ay = (170 - A) / 2;
  if (m.hasArt && S.art) {
    c.image(ax, ay, A, A, S.art, 12);
  } else {
    c.roundRect(ax, ay, A, A, 12, GRAY3);
    c.iconC(I_music_40, ax + A / 2, ay + A / 2, GRAY);
  }

  int x = ax + A + 16, w = 306 - x;
  // Source + state
  c.icon(m.playing ? I_play_14 : I_pause_14, x, ay + 2, m.playing ? WHITE : GRAY);
  c.text(x + 19, ay + 13, m.source[0] ? m.source : "Now Playing", F12, hex(0xC7C7CC));
  marquee(c, x, ay + 44, w, m.title, F17, WHITE);
  char art[128];
  Canvas::ellipsize(m.artist, F14, w, art, sizeof art);
  c.text(x, ay + 65, art, F14, hex(0xC7C7CC));

  // Progress
  if (m.durMs > 0) {
    uint32_t pos = m.posMs + (m.playing ? gNow - m.posAt : 0);
    if (pos > m.durMs) pos = m.durMs;
    float p = smProg.step((float)pos / m.durMs, gDt, 90);
    if (m.playing) gAnim = true;  // keep the bar gliding
    int by = ay + 88;
    c.roundRect(x, by, w, 4, 2, hex(0xFFFFFF), 70);
    c.roundRect(x, by, w * clampf(p, 0, 1), 4, 2, WHITE);
    char a[12], b[20];
    fmtTime(a, sizeof a, pos);
    uint32_t rem = m.durMs - pos;
    char r[12];
    fmtTime(r, sizeof r, rem);
    snprintf(b, sizeof b, "\xE2\x88\x92%s", r);
    c.text(x, by + 20, a, F12, hex(0xC7C7CC), LEFT, 255, true);
    c.text(x + w, by + 20, b, F12, hex(0xC7C7CC), RIGHT, 255, true);
  }
}

// ---------------------------------------------------------------- system screens
static void drawSplash(Canvas& c, float t) {
  float a = clampf(t / 0.35f, 0, 1);
  float e = easeOut(a);
  int y = 100 + (int)((1 - e) * 10);
  c.text(160, y, "deck", F34, WHITE, CENTER, (uint8_t)(255 * e));
  c.roundRect(160 - 3, y + 14, 6, 6, 3, ORANGE, (uint8_t)(255 * clampf((t - 0.3f) / 0.3f, 0, 1)));
}

static void spinner(Canvas& c, int cx, int cy, float r, uint16_t col) {
  float a = fmodf(gNow * 0.36f, 360.f);
  c.ring(cx, cy, r, 4, GRAY3);
  c.arc(cx, cy, r, 4, a, 90, col);
  gAnim = true;
}

static void drawSetup(Canvas& c) {
  // gentle breathing glow behind the icon
  float p = 0.5f + 0.5f * sinf(gNow / 700.f);
  c.circle(160, 56, 34 + p * 3, scale565(ORANGE, 0.10f + 0.06f * p));
  c.iconC(I_usb_44, 160, 56, ORANGE);
  c.text(160, 120, "Hi! Connect me to your computer", F17, WHITE, CENTER);
  c.text(160, 142, "Open the Deck app and follow the steps.", F12, GRAY, CENTER);
  gAnim = true;
}

static void drawConnecting(Canvas& c) {
  spinner(c, 160, 62, 22, ORANGE);
  c.text(160, 120, "Joining WiFi…", F17, WHITE, CENTER);
  c.text(160, 142, S.ssid, F12, GRAY, CENTER);
}

static void drawOta(Canvas& c) {
  float p = clampf(S.otaPct / 100.f, 0, 1);
  c.ring(160, 66, 34, 8, GRAY3);
  c.arc(160, 66, 34, 8, 0, 360 * p, ORANGE);
  char b[8];
  snprintf(b, sizeof b, "%d", S.otaPct);
  float w = Canvas::measure(b, F22, true);
  c.text(160 - (w + 9) / 2, 74, b, F22, WHITE, LEFT, 255, true);
  c.text(160 - (w + 9) / 2 + w + 1, 74, "%", F12, GRAY);
  c.text(160, 132, "Updating software", F17, WHITE, CENTER);
  c.text(160, 152, "Keep Deck powered on", F12, GRAY, CENTER);
}

// ---------------------------------------------------------------- pager
static int cur = 0;          // index into S.set.apps
static int from = -1;        // index we are animating away from
static int dir = 1;          // +1 next, -1 prev
static uint32_t swAt = 0;    // switch start
static uint32_t dotsAt = 0;  // last time dots should show
static uint32_t bootAt = 0;
static const float SWITCH_MS = 430;

static void drawApp(Canvas& c, int idx) {
  if (S.set.appCount == 0) return;
  const char* id = S.set.apps[idx % S.set.appCount];
  if (!strcmp(id, "clock")) drawClock(c);
  else if (!strcmp(id, "weather")) drawWeather(c);
  else if (!strcmp(id, "stats")) drawStats(c);
  else if (!strcmp(id, "media")) drawMedia(c);
  else if (!strcmp(id, "wallpaper")) {
    if (wallpaper::draw(c, gNow)) gAnim = true;
  }
  else if (!strncmp(id, "w:", 2)) {
    if (widgets::draw(c, id + 2, gNow)) gAnim = true;
  }
}

static void go(int d, uint32_t ms) {
  int n = S.set.appCount;
  if (n < 2) return;
  from = cur;
  dir = d;
  cur = (cur + d + n) % n;
  swAt = ms;
  dotsAt = ms;
}

namespace ui {
void next(uint32_t ms) { go(1, ms); }
void prev(uint32_t ms) { go(-1, ms); }
const char* current() { return S.set.appCount ? S.set.apps[cur % S.set.appCount] : ""; }
bool goTo(const char* id, uint32_t ms) {
  for (int i = 0; i < S.set.appCount; i++)
    if (!strcmp(S.set.apps[i], id)) {
      if (i != cur) {
        from = cur;
        dir = i > cur ? 1 : -1;
        cur = i;
        swAt = ms;
        dotsAt = ms;
      }
      return true;
    }
  return false;
}
void appsChanged() {
  if (cur >= S.set.appCount) cur = 0;
  from = -1;
}
void poke(uint32_t ms) { dotsAt = ms; }

bool render(Canvas& c, uint32_t ms) {
  static uint32_t last = 0;
  gDt = last ? (ms - last) : 16;
  if (gDt > 100) gDt = 100;
  last = ms;
  gNow = ms;
  gAnim = false;
  if (!bootAt) bootAt = ms;

  c.origin(0, 0);
  c.opacity(255);
  c.noClip();
  c.clear(BG);

  if (S.mode == MODE_BOOT) {
    drawSplash(c, (ms - bootAt) / 1000.f);
    return true;
  }
  if (S.mode == MODE_SETUP) {
    drawSetup(c);
    return gAnim;
  }
  if (S.mode == MODE_CONNECTING) {
    drawConnecting(c);
    return true;
  }
  if (S.mode == MODE_OTA) {
    drawOta(c);
    return false;
  }

  float t = from >= 0 ? (ms - swAt) / SWITCH_MS : 1;
  if (t >= 1) from = -1;
  if (from >= 0) {
    float e = easeOut(t);
    int off = (int)lroundf(e * 320) * dir;
    // outgoing page slides away and dims, incoming slides in
    c.origin(-off, 0);
    c.opacity((uint8_t)(255 * (1 - e * 0.6f)));
    drawApp(c, from);
    c.origin(dir * 320 - off, 0);
    c.opacity(255);
    drawApp(c, cur);
    c.origin(0, 0);
    gAnim = true;
  } else {
    drawApp(c, cur);
  }

  // page dots
  float dt = (ms - dotsAt) / 1000.f;
  if (dotsAt && dt < 1.8f && S.set.appCount > 1) {
    float a = dt < 1.3f ? 1 : 1 - (dt - 1.3f) / 0.5f;
    int n = S.set.appCount;
    float sp = 11, x0 = 160 - sp * (n - 1) / 2;
    c.roundRect(x0 - 10, 158, sp * (n - 1) + 20, 12, 6, hex(0x1C1C1E), (uint8_t)(220 * a));
    for (int i = 0; i < n; i++)
      c.circle(x0 + i * sp, 164, 2.6f, i == cur ? WHITE : GRAY2, (uint8_t)(255 * a));
    gAnim = true;
  }

  if (S.notice && ms - S.noticeAt < 2500) {
    float k = clampf((ms - S.noticeAt) / 200.f, 0, 1) * clampf((2500 - (ms - S.noticeAt)) / 300.f, 0, 1);
    float w = Canvas::measure(S.notice, F14) + 28;
    float y = 8 - (1 - easeOut(k)) * 30;
    c.roundRect(160 - w / 2, y, w, 30, 15, hex(0x2C2C2E), (uint8_t)(245 * k));
    c.text(160, (int)y + 20, S.notice, F14, WHITE, CENTER, (uint8_t)(255 * k));
    gAnim = true;
  }
  return gAnim;
}
}  // namespace ui
