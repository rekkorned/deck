#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <fstream>
#include <sstream>
#include <vector>
#include "state.h"
#include "wallpaper/wallpaper.h"
State S;
static uint8_t* dup(const std::string& d) { uint8_t* b = (uint8_t*)malloc(d.size()); memcpy(b, d.data(), d.size()); return b; }
static std::string slurp(const char* p) { std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); }
int main(int, char** argv) {
  std::string d = slurp(argv[1]), e = slurp(argv[2]), err;
  if (!wallpaper::install(dup(d), d.size(), err)) { printf("ERR %s\n", err.c_str()); return 1; }
  const uint16_t* exp = (const uint16_t*)e.data();
  size_t n = wallpaper::frameCount(), bad = 0;
  for (size_t k = 0; k < n; k++) for (size_t i = 0; i < SCREEN_W * SCREEN_H; i++) if (wallpaper::frameData(k)[i] != exp[k * SCREEN_W * SCREEN_H + i]) bad++;
  printf("frames %zu mismatched pixels %zu\n", n, bad);
  // out of order access, then save chunk by chunk and load again as after a reboot
  for (size_t k : {n - 1, (size_t)0, n / 2, n / 2 + 1}) for (size_t i = 0; i < SCREEN_W * SCREEN_H; i++) if (wallpaper::frameData(k)[i] != exp[k * SCREEN_W * SCREEN_H + i]) bad++;
  int calls = 0;
  for (; calls < 100000; calls++) wallpaper::loop();
  wallpaper::begin();
  for (size_t k = 0; k < wallpaper::frameCount(); k++) for (size_t i = 0; i < SCREEN_W * SCREEN_H; i++) if (wallpaper::frameData(k)[i] != exp[k * SCREEN_W * SCREEN_H + i]) bad++;
  printf("after reload: frames %zu mismatched %zu\n", wallpaper::frameCount(), bad);
  return bad != 0;
}
