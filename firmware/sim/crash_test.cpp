#include <stdio.h>
#include <string>
#include "state.h"
#include "widgets/platform.h"
#include "widgets/widgets.h"
State S;
namespace plat { extern std::string simCrumb[2]; extern bool simCrashed; extern int simStreak; }
int main() {
  std::string err, s;
  const char* pkg = "{\"id\":\"bad\",\"name\":\"Bad\",\"script\":\"function draw(g) end\"}";
  widgets::install(pkg, "", "h1", err);
  // pretend Deck crashed while drawing it
  plat::simCrashed = true;
  plat::simCrumb[0] = "draw bad";
  widgets::begin();
  printf("crash file: %s\n", plat::fileRead("/w/bad.crash", s) ? s.c_str() : "(none)");
  for (int k = 0; const widgets::Info* i = widgets::at(k); k++) printf("  %s err=%s\n", i->id.c_str(), i->error.c_str());
  // a new version clears it
  widgets::install(pkg, "", "h2", err);
  printf("after reinstall: %s\n", plat::fileRead("/w/bad.crash", s) ? "still there" : "cleared");
  // net blame
  plat::simCrumb[0] = "render";
  plat::simCrumb[1] = "http bad api.example.com/x";
  widgets::begin();
  printf("net crash file: %s\n", plat::fileRead("/w/bad.crash", s) ? s.c_str() : "(none)");
}
