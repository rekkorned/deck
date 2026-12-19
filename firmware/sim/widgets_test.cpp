// Loads the example widgets with canned network data and renders them to PPM.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <fstream>
#include <map>
#include <sstream>
#include "gfx/canvas.h"
#include "state.h"
#include "ui/ui.h"
#include "widgets/platform.h"
#include "widgets/widgets.h"

State S;
namespace plat {
extern std::map<std::string, std::string> fakeHttp;
extern uint32_t simMillis;
}
static uint16_t fb[SCREEN_W * SCREEN_H];

static void save(const std::string& path) {
  FILE* f = fopen(path.c_str(), "wb");
  fprintf(f, "P6 %d %d 255\n", SCREEN_W, SCREEN_H);
  for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
    uint16_t c = fb[i];
    fputc(((c >> 11) & 31) * 255 / 31, f);
    fputc(((c >> 5) & 63) * 255 / 63, f);
    fputc((c & 31) * 255 / 31, f);
  }
  fclose(f);
}
static std::string slurp(const char* p) {
  std::ifstream f(p);
  std::stringstream s;
  s << f.rdbuf();
  return s.str();
}

int main(int argc, char** argv) {
  std::string dir = argv[1], out = argv[2];
  plat::fakeHttp["https://api.coingecko.com/api/v3/simple/price"] =
      "{\"bitcoin\":{\"usd\":97234.12,\"usd_24h_change\":2.4512}}";
  std::string chart = "{\"prices\":[";
  for (int i = 0; i < 288; i++) {
    char b[64];
    snprintf(b, sizeof b, "%s[%d,%f]", i ? "," : "", i, 95000 + 1500 * sin(i / 30.0) + i * 6.0);
    chart += b;
  }
  chart += "]}";
  plat::fakeHttp["https://api.coingecko.com/api/v3/coins/bitcoin/market_chart"] = chart;

  std::string err;
  for (const char* id : {"bitcoin", "mail", "countdown"}) {
    std::string pkg = slurp((dir + "/" + id + ".deckwidget").c_str());
    std::string cfg = !strcmp(id, "mail") ? "{\"user\":\"marek@example.com\",\"password\":\"x\"}" : "{}";
    if (!widgets::install(pkg, cfg, "h", err)) printf("install %s failed: %s\n", id, err.c_str());
  }
  // a broken widget to check the error screen
  widgets::install("{\"id\":\"nan\",\"name\":\"NaN\",\"script\":\"function draw(g) g.spark(0,0,1e30,1e30,{1,0/0,3}) g.circle(1e300,5,9) g.circle(0/0,10,5) end\"}", "", "h", err);
  widgets::install("{\"id\":\"broken\",\"name\":\"Broken\",\"script\":\"function draw(g) g.text(1,2,nil .. 3) end\"}", "", "h", err);

  S.mode = MODE_RUN;
  S.timeValid = true;
  const char* ids[] = {"w:bitcoin", "w:mail", "w:countdown", "w:broken", "w:nan"};
  S.set.appCount = 5;
  for (int i = 0; i < 5; i++) strcpy(S.set.apps[i], ids[i]);
  ui::appsChanged();

  Canvas c;
  c.begin(fb, SCREEN_W, SCREEN_H);
  uint32_t ms = 1000;
  for (int k = 0; k < 5; k++) {
    plat::simMillis = ms;
    widgets::loop(ms);
    ms += 100;
  }
  for (int i = 0; i < 5; i++) {
    ui::render(c, ms);
    save(out + "/w" + std::to_string(i) + ".ppm");
    ui::next(ms);
    ms += 2000;
    for (int k = 0; k < 3; k++) ui::render(c, ms += 16);
  }
  printf("notify: %s %s\n", widgets::notifyId.c_str(), widgets::notifyText.c_str());
  for (int i = 0; i < widgets::count(); i++) printf("%s err=%s\n", widgets::at(i)->id.c_str(), widgets::at(i)->error.c_str());
  return 0;
}
