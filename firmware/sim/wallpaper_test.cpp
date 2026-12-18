#include <stdio.h>
#include <string.h>
#include <fstream>
#include <sstream>
#include "gfx/canvas.h"
#include "state.h"
#include "ui/ui.h"
#include "wallpaper/wallpaper.h"
State S;
static uint8_t* dup(const std::string& d) { uint8_t* b = (uint8_t*)malloc(d.size()); memcpy(b, d.data(), d.size()); return b; }
static uint16_t fb[SCREEN_W * SCREEN_H];
int main(int, char** argv) {
  std::ifstream f(argv[1], std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  std::string d = ss.str(), err;
  if (!wallpaper::install(dup(d), d.size(), err)) { printf("ERR %s\n", err.c_str()); return 1; }
  S.mode = MODE_RUN; S.timeValid = true; S.now.tm_hour = 9; S.now.tm_min = 41; S.now.tm_wday = 5; S.now.tm_mon = 11; S.now.tm_mday = 18;
  S.set.appCount = 1; strcpy(S.set.apps[0], "wallpaper"); ui::appsChanged();
  Canvas c; c.begin(fb, SCREEN_W, SCREEN_H);
  ui::render(c, 5000);
  FILE* o = fopen(argv[2], "wb"); fprintf(o, "P6 320 170 255\n");
  for (int i = 0; i < SCREEN_W * SCREEN_H; i++) { uint16_t v = fb[i]; fputc(((v >> 11) & 31) * 255 / 31, o); fputc(((v >> 5) & 63) * 255 / 63, o); fputc((v & 31) * 255 / 31, o); }
  fclose(o); printf("rendered\n");
}
