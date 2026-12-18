// Desktop simulator: renders UI states into PPM files for quick visual checks.
// Build: g++ -O2 -std=c++17 -I../src sim.cpp ../src/gfx/*.cpp ../src/ui/ui.cpp -o sim && ./sim out
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include "gfx/canvas.h"
#include "state.h"
#include "ui/ui.h"

State S;
static uint16_t fb[SCREEN_W * SCREEN_H];
static uint16_t art[ART_SIZE * ART_SIZE];

static void save(const std::string& path) {
  FILE* f = fopen(path.c_str(), "wb");
  fprintf(f, "P6 %d %d 255\n", SCREEN_W, SCREEN_H);
  for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
    uint16_t c = fb[i];
    uint8_t r = ((c >> 11) & 31) * 255 / 31, g = ((c >> 5) & 63) * 255 / 63, b = (c & 31) * 255 / 31;
    fputc(r, f);
    fputc(g, f);
    fputc(b, f);
  }
  fclose(f);
}

int main(int argc, char** argv) {
  std::string out = argc > 1 ? argv[1] : ".";
  Canvas c;
  c.begin(fb, SCREEN_W, SCREEN_H);
  // fake album art: diagonal gradient with a circle
  for (int y = 0; y < ART_SIZE; y++)
    for (int x = 0; x < ART_SIZE; x++) {
      float dx = x - 56, dy = y - 56;
      bool disc = dx * dx + dy * dy < 30 * 30;
      art[y * ART_SIZE + x] = disc ? rgb(250, 220, 120) : rgb(180 - x, 40 + y / 2, 90 + x / 2);
    }
  S.art = art;

  S.timeValid = true;
  S.now.tm_hour = 14;
  S.now.tm_min = 37;
  S.now.tm_sec = 12;
  S.now.tm_wday = 5;
  S.now.tm_mday = 18;
  S.now.tm_mon = 11;
  strcpy(S.set.city, "Bohumín");
  strcpy(S.ip, "192.168.1.50");
  strcpy(S.ssid, "Richter-Home");
  auto& w = S.weather;
  w.valid = true;
  w.temp = -3.4f;
  w.code = 2;
  w.isDay = true;
  w.tmax = 2;
  w.tmin = -5;
  w.hours = 6;
  int codes[] = {2, 3, 61, 80, 71, 0};
  for (int i = 0; i < 6; i++) {
    w.hHour[i] = 14 + i;
    w.hTemp[i] = -3 + i;
    w.hCode[i] = codes[i];
    w.hDay[i] = i < 3;
  }
  S.pcConnected = true;
  S.stats = {true, 23, 67, 48, 4.2f, 61, 15.4f, 31.9f, 0};
  auto& m = S.media;
  m.valid = true;
  m.playing = true;
  strcpy(m.title, "Midnight City (Extended Edition Remaster)");
  strcpy(m.artist, "M83");
  strcpy(m.source, "Spotify");
  m.durMs = 243000;
  m.posMs = 81000;
  m.posAt = 0;
  m.hasArt = true;
  m.tint = rgb(150, 60, 120);
  m.version = 1;

  uint32_t ms = 100000;
  S.mode = MODE_RUN;
  for (int i = 0; i < 4; i++) {
    ui::render(c, ms);
    save(out + "/app" + std::to_string(i) + ".ppm");
    ui::next(ms);
    ms += 1000;
    for (int k = 0; k < 30; k++) ui::render(c, ms += 16);
    ms += 2000;
  }
  // transition mid-frame
  ui::next(ms);
  ui::render(c, ms + 140);
  save(out + "/transition.ppm");
  ms += 3000;
  S.mode = MODE_SETUP;
  ui::render(c, ms);
  save(out + "/setup.ppm");
  S.mode = MODE_CONNECTING;
  ui::render(c, ms);
  save(out + "/connecting.ppm");
  S.mode = MODE_OTA;
  S.otaPct = 42;
  ui::render(c, ms);
  save(out + "/ota.ppm");
  S.mode = MODE_BOOT;
  ui::render(c, ms + 900);
  save(out + "/boot.ppm");
  S.mode = MODE_RUN;
  S.pcConnected = false;
  ui::render(c, ms);  // whichever app; force stats
  return 0;
}
