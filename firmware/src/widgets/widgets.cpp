#include "widgets.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <map>
#include <cmath>
#include <memory>
#include <vector>
#include "../gfx/assets.h"
#include "../state.h"
#include "../ui/ui.h"
#include "ljson.h"
#include "platform.h"
extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

namespace widgets {

bool dirty = false;
std::string notifyId, notifyText;

namespace {

const size_t MEM_LIMIT = 512 * 1024;      // per widget
const long BUDGET_DRAW = 400000;          // VM instructions per draw()
const long BUDGET_CALL = 4000000;         // per tick / callback
const char* DIR = "/w";

struct W {
  Info info;
  lua_State* L = nullptr;
  size_t mem = 0;
  uint32_t intervalMs = 60000, nextTick = 0;
  long budget = 0, used = 0;
  bool animate = false;
  std::map<int, int> pending;  // request id -> callback ref
  std::string kvPath;
};

std::vector<std::unique_ptr<W>> all;
W* cur = nullptr;          // widget whose Lua code is running
Canvas* canvas = nullptr;  // valid during draw()
int nextReq = 1;
std::map<int, W*> reqOwner;
std::map<int, int> reqKind;

// ---------------------------------------------------------------- VM plumbing
void* lalloc(void* ud, void* ptr, size_t osize, size_t nsize) {
  W* w = (W*)ud;
  if (ptr) w->mem -= osize;
  if (nsize == 0) {
    plat::memFree(ptr);
    return nullptr;
  }
  if (w->mem + nsize > MEM_LIMIT) {
    if (ptr) w->mem += osize;
    return nullptr;  // Lua raises "not enough memory"
  }
  void* p = plat::memRealloc(ptr, nsize);
  if (p) w->mem += nsize;
  else if (ptr) w->mem += osize;
  return p;
}

void hook(lua_State* L, lua_Debug*) {
  if (!cur) return;
  cur->used += 1000;
  if (cur->used > cur->budget) luaL_error(L, "script took too long");
}

bool call(W* w, int nargs, long budget) {
  // function + args are on the stack
  char cb[40];
  snprintf(cb, sizeof cb, "lua %s", w->info.id.c_str());
  plat::crumb(0, cb);
  W* prev = cur;
  cur = w;
  w->budget = budget;
  w->used = 0;
  int base = lua_gettop(w->L) - nargs;
  lua_pushcfunction(w->L, [](lua_State* L) -> int {
    luaL_traceback(L, L, lua_tostring(L, 1), 1);
    return 1;
  });
  lua_insert(w->L, base);
  int rc = lua_pcall(w->L, nargs, 0, base);
  lua_remove(w->L, base);
  cur = prev;
  if (rc != LUA_OK) {
    const char* msg = lua_tostring(w->L, -1);
    std::string m = msg ? msg : "error";
    // keep the first line, it is the useful one
    size_t nl = m.find('\n');
    if (nl != std::string::npos) m = m.substr(0, nl);
    w->info.error = m;
    lua_pop(w->L, 1);
    char b[200];
    snprintf(b, sizeof b, "widget %s: %s", w->info.id.c_str(), m.c_str());
    plat::log(b);
    dirty = true;
    return false;
  }
  return true;
}

bool callGlobal(W* w, const char* fn, long budget) {
  if (lua_getglobal(w->L, fn) != LUA_TFUNCTION) {
    lua_pop(w->L, 1);
    return false;
  }
  return call(w, 0, budget);
}

// ---------------------------------------------------------------- helpers
uint16_t colorArg(lua_State* L, int idx, uint16_t def) {
  if (lua_type(L, idx) == LUA_TNUMBER) {
    uint32_t v = (uint32_t)lua_tointeger(L, idx);
    return hex(v);
  }
  if (lua_type(L, idx) == LUA_TSTRING) {
    const char* s = lua_tostring(L, idx);
    if (*s == '#') s++;
    return hex((uint32_t)strtoul(s, nullptr, 16));
  }
  return def;
}

// reads opts.field from the table at idx
bool optField(lua_State* L, int idx, const char* k) {
  if (!lua_istable(L, idx)) return false;
  lua_getfield(L, idx, k);
  if (lua_isnil(L, -1)) {
    lua_pop(L, 1);
    return false;
  }
  return true;  // value left on the stack
}
// Drawing numbers: NaN/inf would be undefined behaviour once the renderer turns them into ints (garbage
// writes or endless loops on the ESP32), so they're an error; anything finite is kept to a sane range.
const double COORD_MAX = 4096;
double clampNum(double v) { return v < -COORD_MAX ? -COORD_MAX : v > COORD_MAX ? COORD_MAX : v; }
float N(lua_State* L, int i) {
  double v = luaL_checknumber(L, i);
  if (!std::isfinite(v)) luaL_argerror(L, i, "number is NaN or infinite");
  return (float)clampNum(v);
}
double optNum(lua_State* L, int idx, const char* k, double def) {
  if (!optField(L, idx, k)) return def;
  double v = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : def;
  lua_pop(L, 1);
  return std::isfinite(v) ? clampNum(v) : def;
}
uint16_t optColor(lua_State* L, int idx, const char* k, uint16_t def) {
  if (!optField(L, idx, k)) return def;
  uint16_t c = colorArg(L, -1, def);
  lua_pop(L, 1);
  return c;
}
std::string optStr(lua_State* L, int idx, const char* k, const char* def) {
  if (!optField(L, idx, k)) return def;
  std::string v = lua_isstring(L, -1) ? lua_tostring(L, -1) : def;
  lua_pop(L, 1);
  return v;
}

const Font& fontFor(int size) {
  if (size <= 12) return F12;
  if (size <= 15) return F14;
  if (size <= 19) return F17;
  if (size <= 28) return F22;
  if (size <= 45) return F34;
  if (size <= 74) return F56;
  return F92;
}

const NamedIcon* iconByName(const char* n) {
  for (int i = 0; i < WIDGET_ICON_COUNT; i++)
    if (!strcmp(WIDGET_ICONS[i].name, n)) return &WIDGET_ICONS[i];
  return nullptr;
}

W* self(lua_State* L) {
  W* w;
  memcpy(&w, lua_getextraspace(L), sizeof(W*));
  return w;
}

Canvas& cv(lua_State* L) {
  if (!canvas) luaL_error(L, "drawing is only allowed inside draw(g)");
  return *canvas;
}

// ---------------------------------------------------------------- g.* (drawing)
int g_fill(lua_State* L) {
  cv(L).fillRect(0, 0, SCREEN_W, SCREEN_H, colorArg(L, 1, 0));
  return 0;
}
int g_gradient(lua_State* L) {
  cv(L).gradientV(0, 0, SCREEN_W, SCREEN_H, colorArg(L, 1, 0), colorArg(L, 2, 0));
  return 0;
}
int g_text(lua_State* L) {
  float x = N(L, 1);
  int y = (int)N(L, 2);
  const char* s = luaL_tolstring(L, 3, nullptr);
  int o = 4;
  int size = (int)optNum(L, o, "size", 14);
  uint16_t col = optColor(L, o, "color", 0xFFFF);
  std::string al = optStr(L, o, "align", "left");
  int alpha = (int)optNum(L, o, "alpha", 255);
  double maxw = optNum(L, o, "maxw", 0);
  const Font& f = fontFor(size);
  Align a = al == "center" ? CENTER : al == "right" ? RIGHT : LEFT;
  float w;
  if (maxw > 0 && Canvas::measure(s, f) > maxw) {
    char buf[256];
    Canvas::ellipsize(s, f, (float)maxw, buf, sizeof buf);
    w = cv(L).text(x, y, buf, f, col, a, (uint8_t)alpha, size >= 46);
  } else {
    w = cv(L).text(x, y, s, f, col, a, (uint8_t)alpha, size >= 46);
  }
  lua_pushnumber(L, w);
  return 1;
}
int g_measure(lua_State* L) {
  const char* s = luaL_tolstring(L, 1, nullptr);
  int size = lua_isnoneornil(L, 2) ? 14 : (int)N(L, 2);
  lua_pushnumber(L, Canvas::measure(s, fontFor(size), size >= 46));
  return 1;
}
int g_rect(lua_State* L) {
  float x = N(L, 1), y = N(L, 2), w = N(L, 3), h = N(L, 4);
  cv(L).roundRect(x, y, w, h, optNum(L, 5, "radius", 0), optColor(L, 5, "color", 0xFFFF),
                  (uint8_t)optNum(L, 5, "alpha", 255));
  return 0;
}
int g_circle(lua_State* L) {
  cv(L).circle(N(L, 1), N(L, 2), N(L, 3), optColor(L, 4, "color", 0xFFFF),
               (uint8_t)optNum(L, 4, "alpha", 255));
  return 0;
}
int g_ring(lua_State* L) {
  float x = N(L, 1), y = N(L, 2), r = N(L, 3),
        t = N(L, 4), pct = N(L, 5);
  uint16_t col = optColor(L, 6, "color", hex(0xFF9F0A));
  uint16_t track = optColor(L, 6, "track", scale565(col, 0.22f));
  cv(L).ring(x, y, r, t, track);
  if (pct > 0) cv(L).arc(x, y, r, t, 0, 360.f * fminf(pct, 100) / 100.f, col);
  return 0;
}
int g_wedge(lua_State* L) {
  float x = N(L, 1), y = N(L, 2), r = N(L, 3), from = N(L, 4), sweep = N(L, 5);
  uint16_t col = optColor(L, 6, "color", hex(0xFF9F0A));
  int a = (int)optNum(L, 6, "alpha", 255);
  cv(L).wedge(x, y, fmaxf(r, 0), from, sweep, col, (uint8_t)(a < 0 ? 0 : a > 255 ? 255 : a));
  return 0;
}
int g_bar(lua_State* L) {
  float x = N(L, 1), y = N(L, 2), w = N(L, 3), h = N(L, 4),
        pct = N(L, 5);
  uint16_t col = optColor(L, 6, "color", hex(0xFF9F0A));
  uint16_t track = optColor(L, 6, "track", hex(0x2C2C2E));
  float r = optNum(L, 6, "radius", h / 2);
  cv(L).roundRect(x, y, w, h, r, track);
  if (pct > 0) cv(L).roundRect(x, y, w * fminf(pct, 100) / 100.f, h, r, col);
  return 0;
}
int g_line(lua_State* L) {
  cv(L).line(N(L, 1), N(L, 2), N(L, 3), N(L, 4),
             optNum(L, 5, "width", 2), optColor(L, 5, "color", 0xFFFF), (uint8_t)optNum(L, 5, "alpha", 255));
  return 0;
}
int g_spark(lua_State* L) {
  float x = N(L, 1), y = N(L, 2), w = N(L, 3), h = N(L, 4);
  luaL_checktype(L, 5, LUA_TTABLE);
  w = fmaxf(0, fminf(w, 2 * SCREEN_W));  // the fill below walks every pixel
  h = fmaxf(0, fminf(h, 2 * SCREEN_H));
  int n = (int)lua_rawlen(L, 5);
  if (n > 512) n = 512;
  if (n < 2) return 0;
  std::vector<float> v(n);
  float lo = 1e30f, hi = -1e30f;
  for (int i = 0; i < n; i++) {
    lua_rawgeti(L, 5, i + 1);
    double d = lua_tonumber(L, -1);
    v[i] = std::isfinite(d) ? (float)d : 0.f;
    lua_pop(L, 1);
    lo = fminf(lo, v[i]);
    hi = fmaxf(hi, v[i]);
  }
  if (hi - lo < 1e-9f) hi = lo + 1;
  uint16_t col = optColor(L, 6, "color", hex(0x30D158));
  float lw = optNum(L, 6, "width", 2);
  bool fill = true;
  if (optField(L, 6, "fill")) {
    fill = lua_toboolean(L, -1);
    lua_pop(L, 1);
  }
  auto px = [&](int i) { return x + w * i / (n - 1); };
  auto py = [&](int i) { return y + h - (v[i] - lo) / (hi - lo) * h; };
  Canvas& c = cv(L);
  if (fill) {
    for (int i = 0; i < n - 1; i++) {
      // vertical strips under the line, fading down
      for (float xx = px(i); xx < px(i + 1); xx += 1) {
        float t = (xx - px(i)) / (px(i + 1) - px(i));
        float yy = py(i) + (py(i + 1) - py(i)) * t;
        int hh = (int)(y + h - yy);
        for (int k = 0; k < hh; k++) c.fillRect((int)xx, (int)yy + k, 1, 1, col, (uint8_t)(70 * (1 - (float)k / (h + 1))));
      }
    }
  }
  for (int i = 0; i < n - 1; i++) c.line(px(i), py(i), px(i + 1), py(i + 1), lw, col);
  return 0;
}
int g_icon(lua_State* L) {
  const char* name = luaL_checkstring(L, 1);
  int x = (int)N(L, 2), y = (int)N(L, 3);
  int size = (int)optNum(L, 4, "size", 24);
  uint16_t col = optColor(L, 4, "color", 0xFFFF);
  const NamedIcon* ic = iconByName(name);
  if (!ic) return luaL_error(L, "unknown icon '%s'", name);
  cv(L).iconC(size >= 32 ? *ic->large : *ic->small, x, y, col, (uint8_t)optNum(L, 4, "alpha", 255));
  return 0;
}
int g_weather(lua_State* L) {
  int code = (int)luaL_checkinteger(L, 1);
  bool day = lua_toboolean(L, 2);
  int x = (int)N(L, 3), y = (int)N(L, 4);
  int k = (int)luaL_optinteger(L, 5, 1);
  ui::weatherIcon(cv(L), code, day, x, y, k < 0 ? 0 : k > 2 ? 2 : k);
  return 0;
}
int g_image(lua_State* L) {
  // g.image(x, y, w, h, pixels) – pixels: string of RGB565 little-endian bytes
  int x = (int)N(L, 1), y = (int)N(L, 2);
  lua_Integer w = luaL_checkinteger(L, 3), h = luaL_checkinteger(L, 4);
  if (w < 1 || h < 1 || w > 1024 || h > 1024) return luaL_error(L, "image size must be 1-1024");
  size_t n;
  const char* px = luaL_checklstring(L, 5, &n);
  if (n < (size_t)(w * h * 2)) return luaL_error(L, "image data too short");
  cv(L).image(x, y, (int)w, (int)h, (const uint16_t*)px, optNum(L, 6, "radius", 0));
  return 0;
}
int g_animate(lua_State* L) {
  self(L)->animate = true;
  return 0;
}

// ---------------------------------------------------------------- services
Audio audioNow;
uint32_t audioAt = 0, audioAsked = 0;

// audio() -> {l, r, peakL, peakR, corr, bands = {16}} or nil while the computer isn't sending audio
int f_audio(lua_State* L) {
  uint32_t now = plat::millis();
  audioAsked = now ? now : 1;
  if (!audioAt || now - audioAt > 1000) {
    lua_pushnil(L);
    return 1;
  }
  const Audio& a = audioNow;
  lua_createtable(L, 0, 6);
  lua_pushnumber(L, a.l), lua_setfield(L, -2, "l");
  lua_pushnumber(L, a.r), lua_setfield(L, -2, "r");
  lua_pushnumber(L, a.peakL), lua_setfield(L, -2, "peakL");
  lua_pushnumber(L, a.peakR), lua_setfield(L, -2, "peakR");
  if (a.hasCorr) lua_pushnumber(L, a.corr), lua_setfield(L, -2, "corr");
  auto list = [&](const float* v, const char* name) {
    lua_createtable(L, 16, 0);
    for (int i = 0; i < 16; i++) lua_pushnumber(L, v[i]), lua_rawseti(L, -2, i + 1);
    lua_setfield(L, -2, name);
  };
  list(a.bands, "bands");
  list(a.bandPan, "bandPan");
  list(a.bandCorr, "bandCorr");
  return 1;
}

int f_millis(lua_State* L) {
  lua_pushinteger(L, plat::millis());
  return 1;
}
int f_time(lua_State* L) {
  time_t now = ::time(nullptr);
  struct tm t;
  localtime_r(&now, &t);
  lua_createtable(L, 0, 8);
  lua_pushinteger(L, t.tm_year + 1900);
  lua_setfield(L, -2, "year");
  lua_pushinteger(L, t.tm_mon + 1);
  lua_setfield(L, -2, "month");
  lua_pushinteger(L, t.tm_mday);
  lua_setfield(L, -2, "day");
  lua_pushinteger(L, t.tm_hour);
  lua_setfield(L, -2, "hour");
  lua_pushinteger(L, t.tm_min);
  lua_setfield(L, -2, "min");
  lua_pushinteger(L, t.tm_sec);
  lua_setfield(L, -2, "sec");
  lua_pushinteger(L, t.tm_wday);
  lua_setfield(L, -2, "wday");
  lua_pushinteger(L, (lua_Integer)now);
  lua_setfield(L, -2, "epoch");
  lua_pushboolean(L, S.timeValid);
  lua_setfield(L, -2, "valid");
  return 1;
}
int f_notify(lua_State* L) {
  W* w = self(L);
  notifyId = w->info.id;
  notifyText = luaL_tolstring(L, 1, nullptr);
  dirty = true;
  return 0;
}
int f_log(lua_State* L) {
  std::string m = "[" + self(L)->info.id + "] " + luaL_tolstring(L, 1, nullptr);
  plat::log(m.c_str());
  return 0;
}
int f_redraw(lua_State*) {
  dirty = true;
  return 0;
}

int submit(lua_State* L, plat::NetReq&& r, int cbIdx) {
  luaL_checktype(L, cbIdx, LUA_TFUNCTION);
  W* w = self(L);
  if (w->pending.size() >= 6) return luaL_error(L, "too many requests in flight");
  lua_pushvalue(L, cbIdx);
  int ref = luaL_ref(L, LUA_REGISTRYINDEX);
  r.id = nextReq++;
  r.owner = w->info.id;
  w->pending[r.id] = ref;
  reqOwner[r.id] = w;
  reqKind[r.id] = r.kind;
  plat::netSubmit(std::move(r));
  return 0;
}
void readHeaders(lua_State* L, int opts, plat::NetReq& r) {
  if (!optField(L, opts, "headers")) return;
  if (lua_istable(L, -1)) {
    lua_pushnil(L);
    while (lua_next(L, -2)) {
      if (lua_type(L, -2) == LUA_TSTRING) r.headers.push_back({lua_tostring(L, -2), luaL_tolstring(L, -1, nullptr)});
      lua_pop(L, 2);  // tolstring copy + value
    }
  }
  lua_pop(L, 1);
}
int http_get(lua_State* L) {
  plat::NetReq r;
  r.url = luaL_checkstring(L, 1);
  int cb = lua_isfunction(L, 2) ? 2 : 3;
  if (cb == 3) readHeaders(L, 2, r);
  return submit(L, std::move(r), cb);
}
int http_post(lua_State* L) {
  plat::NetReq r;
  r.method = "POST";
  r.url = luaL_checkstring(L, 1);
  r.body = luaL_checkstring(L, 2);
  int cb = lua_isfunction(L, 3) ? 3 : 4;
  if (cb == 4) readHeaders(L, 3, r);
  return submit(L, std::move(r), cb);
}
int imap_check(lua_State* L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  plat::NetReq r;
  r.kind = plat::NET_IMAP;
  r.host = optStr(L, 1, "host", "");
  r.user = optStr(L, 1, "user", "");
  r.pass = optStr(L, 1, "pass", "");
  r.mailbox = optStr(L, 1, "mailbox", "INBOX");
  r.port = (int)optNum(L, 1, "port", 993);
  if (r.host.empty() || r.user.empty()) return luaL_error(L, "imap.check needs host, user and pass");
  return submit(L, std::move(r), 2);
}
int json_decode(lua_State* L) {
  size_t n;
  const char* s = luaL_checklstring(L, 1, &n);
  return ljson::decode(L, s, n) ? 1 : 2;
}
int json_encode(lua_State* L) {
  std::string o;
  if (!ljson::encode(L, 1, o)) return luaL_error(L, "cannot encode value");
  lua_pushlstring(L, o.data(), o.size());
  return 1;
}

// store: small persistent key/value table saved as JSON
void kvLoad(W* w) {
  lua_State* L = w->L;
  std::string data;
  if (plat::fileRead(w->kvPath, data) && ljson::decode(L, data.data(), data.size()) && lua_istable(L, -1)) {
    lua_setfield(L, LUA_REGISTRYINDEX, "deck.kv");
    return;
  }
  lua_settop(L, 0);
  lua_newtable(L);
  lua_setfield(L, LUA_REGISTRYINDEX, "deck.kv");
}
int store_get(lua_State* L) {
  const char* k = luaL_checkstring(L, 1);
  bool hasDefault = !lua_isnoneornil(L, 2);
  lua_getfield(L, LUA_REGISTRYINDEX, "deck.kv");
  lua_getfield(L, -1, k);
  if (lua_isnil(L, -1) && hasDefault) {
    lua_pop(L, 1);
    lua_pushvalue(L, 2);
  }
  return 1;
}
int store_set(lua_State* L) {
  const char* k = luaL_checkstring(L, 1);
  luaL_checkany(L, 2);
  lua_getfield(L, LUA_REGISTRYINDEX, "deck.kv");
  int t = lua_gettop(L);
  lua_pushvalue(L, 2);
  lua_setfield(L, t, k);
  std::string out;
  if (ljson::encode(L, t, out) && out.size() < 16384) plat::fileWrite(self(L)->kvPath, out);
  return 0;
}

void reg(lua_State* L, const char* table, const luaL_Reg* fns) {
  luaL_newlib(L, fns);  // NOLINT
  lua_setglobal(L, table);
}

// ---------------------------------------------------------------- lifecycle
void openSandbox(lua_State* L) {
  static const luaL_Reg libs[] = {{LUA_GNAME, luaopen_base},       {LUA_TABLIBNAME, luaopen_table},
                                  {LUA_STRLIBNAME, luaopen_string}, {LUA_MATHLIBNAME, luaopen_math},
                                  {LUA_UTF8LIBNAME, luaopen_utf8}, {LUA_COLIBNAME, luaopen_coroutine},
                                  {nullptr, nullptr}};
  for (const luaL_Reg* l = libs; l->func; l++) {
    luaL_requiref(L, l->name, l->func, 1);
    lua_pop(L, 1);
  }
  for (const char* bad : {"dofile", "loadfile", "load", "collectgarbage", "require"}) {
    lua_pushnil(L);
    lua_setglobal(L, bad);
  }
  static const luaL_Reg g[] = {{"fill", g_fill},     {"gradient", g_gradient}, {"text", g_text},   {"measure", g_measure},
                               {"rect", g_rect},     {"circle", g_circle},     {"ring", g_ring},   {"wedge", g_wedge}, {"bar", g_bar},
                               {"line", g_line},     {"spark", g_spark},       {"icon", g_icon},   {"weather", g_weather},
                               {"image", g_image},   {"animate", g_animate},   {nullptr, nullptr}};
  reg(L, "g", g);
  static const luaL_Reg http[] = {{"get", http_get}, {"post", http_post}, {nullptr, nullptr}};
  reg(L, "http", http);
  static const luaL_Reg imap[] = {{"check", imap_check}, {nullptr, nullptr}};
  reg(L, "imap", imap);
  static const luaL_Reg json[] = {{"decode", json_decode}, {"encode", json_encode}, {nullptr, nullptr}};
  reg(L, "json", json);
  static const luaL_Reg store[] = {{"get", store_get}, {"set", store_set}, {nullptr, nullptr}};
  reg(L, "store", store);
  lua_register(L, "millis", f_millis);
  lua_register(L, "audio", f_audio);
  lua_register(L, "time", f_time);
  lua_register(L, "notify", f_notify);
  lua_register(L, "log", f_log);
  lua_register(L, "redraw", f_redraw);
  lua_pushinteger(L, SCREEN_W);
  lua_setglobal(L, "W");
  lua_pushinteger(L, SCREEN_H);
  lua_setglobal(L, "H");
  // palette, matching the built-in apps
  lua_createtable(L, 0, 12);
  const struct {
    const char* n;
    uint32_t v;
  } pal[] = {{"white", 0xFFFFFF}, {"gray", 0x8E8E93},   {"gray2", 0x48484A}, {"gray3", 0x2C2C2E},
             {"card", 0x1C1C1E},  {"black", 0x000000},  {"orange", 0xFF9F0A}, {"yellow", 0xFFD60A},
             {"green", 0x30D158}, {"blue", 0x0A84FF},   {"cyan", 0x64D2FF},  {"pink", 0xFF375F},
             {"red", 0xFF453A},   {"purple", 0xBF5AF2}, {"teal", 0x40C8E0}};
  for (auto& p : pal) {
    lua_pushinteger(L, p.v);
    lua_setfield(L, -2, p.n);
  }
  lua_setglobal(L, "C");
}

void destroy(W* w) {
  for (auto& kv : w->pending) reqOwner.erase(kv.first);
  if (w->L) lua_close(w->L);
  w->L = nullptr;
}

// Builds a VM from package JSON + config JSON. On failure returns false with err set.
bool load(W* w, const std::string& pkg, const std::string& cfg, std::string& err) {
  lua_State* L = lua_newstate(lalloc, w);
  if (!L) {
    err = "out of memory";
    return false;
  }
  w->L = L;
  memcpy(lua_getextraspace(L), &w, sizeof(W*));
  lua_sethook(L, hook, LUA_MASKCOUNT, 1000);
  openSandbox(L);

  // package
  if (!ljson::decode(L, pkg.data(), pkg.size()) || !lua_istable(L, -1)) {
    err = "invalid widget file";
    return false;
  }
  int P = lua_gettop(L);
  w->info.id = optStr(L, P, "id", "");
  w->info.name = optStr(L, P, "name", w->info.id.c_str());
  w->info.version = optStr(L, P, "version", "1.0.0");
  w->info.color = optStr(L, P, "color", "#FF9F0A");
  w->info.icon = optStr(L, P, "icon", "star");
  double iv = optNum(L, P, "interval", 60);
  w->intervalMs = (uint32_t)(iv < 10 ? 10000 : iv * 1000);
  std::string script = optStr(L, P, "script", "");
  if (w->info.id.empty() || script.empty()) {
    err = "widget file has no id or script";
    return false;
  }

  // config: defaults from "settings", overridden by user values
  lua_newtable(L);
  int C = lua_gettop(L);
  if (optField(L, P, "settings")) {
    int S0 = lua_gettop(L);
    int n = lua_istable(L, S0) ? (int)lua_rawlen(L, S0) : 0;
    for (int i = 1; i <= n; i++) {
      lua_rawgeti(L, S0, i);
      if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "key");
        lua_getfield(L, -2, "default");
        if (lua_isstring(L, -2) && !lua_isnil(L, -1)) lua_setfield(L, C, lua_tostring(L, -2));
        else lua_pop(L, 1);
        lua_pop(L, 1);
      }
      lua_pop(L, 1);
    }
    lua_pop(L, 1);
  }
  if (!cfg.empty() && ljson::decode(L, cfg.data(), cfg.size()) && lua_istable(L, -1)) {
    lua_pushnil(L);
    while (lua_next(L, -2)) {
      lua_pushvalue(L, -2);
      lua_insert(L, -2);
      lua_settable(L, C);
    }
    lua_pop(L, 1);
  } else {
    lua_settop(L, C);
  }
  lua_pushvalue(L, C);
  lua_setglobal(L, "config");
  lua_settop(L, 0);

  w->kvPath = std::string(DIR) + "/" + w->info.id + ".kv";
  kvLoad(w);

  std::string chunk = "=" + w->info.id;
  if (luaL_loadbuffer(L, script.data(), script.size(), chunk.c_str()) != LUA_OK) {
    err = lua_tostring(L, -1);
    return false;
  }
  if (!call(w, 0, BUDGET_CALL)) {
    err = w->info.error;
    return false;
  }
  w->info.error.clear();
  callGlobal(w, "setup", BUDGET_CALL);
  w->nextTick = 0;  // tick right away
  return true;
}

W* byId(const char* id) {
  for (auto& w : all)
    if (w->info.id == id) return w.get();
  return nullptr;
}

std::string path(const std::string& id, const char* ext) { return std::string(DIR) + "/" + id + ext; }

bool validId(const std::string& id) {
  if (id.empty() || id.size() > 28) return false;
  for (char c : id)
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
  return true;
}

bool safeMode = false;  // Deck kept crashing: no apps run until the next normal start

void loadFromFlash(const std::string& id) {
  std::string pkg, cfg, hash, crash;
  if (!plat::fileRead(path(id, ".pkg"), pkg)) return;
  plat::fileRead(path(id, ".cfg"), cfg);
  plat::fileRead(path(id, ".hash"), hash);
  auto w = std::make_unique<W>();
  std::string err;
  // an app that took Deck down stays off until a new version of it is installed
  if (plat::fileRead(path(id, ".crash"), crash) || safeMode) {
    w->info.id = id;
    w->info.name = id;
    w->info.hash = hash;
    w->info.error = safeMode ? "Paused — Deck restarted several times in a row. Restart Deck to run apps again."
                             : "This app crashed Deck (" + crash + "), so it's turned off. Fix it and save it again in the Deck app.";
    all.push_back(std::move(w));
    return;
  }
  if (!load(w.get(), pkg, cfg, err)) {
    w->info.id = id;
    w->info.error = err;
    destroy(w.get());
  }
  w->info.hash = hash;
  all.push_back(std::move(w));
}

void wrapText(Canvas& c, const std::string& s, int x, int y, int maxW, int lines, const Font& f, uint16_t col) {
  std::string line;
  size_t i = 0;
  for (int ln = 0; ln < lines && i < s.size(); ln++) {
    line.clear();
    size_t lastSpace = std::string::npos;
    size_t j = i;
    while (j < s.size()) {
      std::string t = line + s[j];
      if (Canvas::measure(t.c_str(), f) > maxW) break;
      line = t;
      if (s[j] == ' ') lastSpace = line.size();
      j++;
    }
    if (j < s.size() && lastSpace != std::string::npos && lastSpace > 0) {
      j = i + lastSpace;
      line = line.substr(0, lastSpace);
    }
    c.text(x, y + ln * (f.ascent + f.descent + 2), line.c_str(), f, col, CENTER);
    i = j;
  }
}

}  // namespace

// ---------------------------------------------------------------- public API
// After a crash, find the app that was running from the breadcrumbs ("lua <id>", "draw <id>",
// "http <id> <host>") and remember it so it isn't started again.
static std::string blameFromCrumbs(std::string& what) {
  for (int slot = 0; slot < 2; slot++) {
    std::string c = plat::lastCrumb(slot);
    for (const char* pre : {"lua ", "draw ", "http ", "imap "}) {
      size_t n = strlen(pre);
      if (c.compare(0, n, pre) != 0) continue;
      std::string rest = c.substr(n);
      std::string id = rest.substr(0, rest.find(' '));
      if (!validId(id)) continue;
      what = std::string(pre).substr(0, n - 1) == "draw" ? "while drawing"
             : (pre[0] == 'l')                          ? "while running its code"
                                                        : "during a network request";
      return id;
    }
  }
  return "";
}

void begin() {
  if (plat::lastBootCrashed()) {
    std::string what, id = blameFromCrumbs(what);
    std::string pkg;
    if (!id.empty() && plat::fileRead(path(id, ".pkg"), pkg)) {
      plat::fileWrite(path(id, ".crash"), what);
      std::string m = "widget " + id + " crashed Deck " + what + " — turned off";
      plat::log(m.c_str());
    }
  }
  safeMode = plat::crashStreak() >= 3;
  std::vector<std::string> names;
  plat::listDir(DIR, names);
  for (auto& n : names) {
    if (n.size() > 4 && n.compare(n.size() - 4, 4, ".pkg") == 0) loadFromFlash(n.substr(0, n.size() - 4));
  }
}

void loop(uint32_t ms) {
  static bool stable = false;
  if (!stable && ms > 90000) {  // a calm minute and a half: no longer a crash loop
    plat::bootStable();
    stable = true;
  }
  plat::NetRes res;
  int handled = 0;
  while (handled++ < 4 && plat::netPoll(res)) {
    auto it = reqOwner.find(res.id);
    if (it == reqOwner.end()) continue;
    W* w = it->second;
    reqOwner.erase(it);
    auto p = w->pending.find(res.id);
    if (p == w->pending.end() || !w->L) continue;
    int ref = p->second;
    w->pending.erase(p);
    lua_rawgeti(w->L, LUA_REGISTRYINDEX, ref);
    luaL_unref(w->L, LUA_REGISTRYINDEX, ref);
    int kind = reqKind[res.id];
    reqKind.erase(res.id);
    int nargs = 2;
    if (kind == plat::NET_IMAP) {
      // cb(true, {unseen=, from=, subject=}) or cb(false, "error")
      plat::crumb(0, "imap result");
      if (res.status > 0) {
        lua_pushboolean(w->L, 1);
        if (!ljson::decode(w->L, res.body.data(), res.body.size())) {
          lua_pop(w->L, 2);
          lua_newtable(w->L);
        }
      } else {
        lua_pushboolean(w->L, 0);
        lua_pushlstring(w->L, res.body.data(), res.body.size());
      }
    } else {
      lua_pushinteger(w->L, res.status);
      lua_pushlstring(w->L, res.body.data(), res.body.size());
    }
    if (call(w, nargs, BUDGET_CALL)) w->info.error.clear();
    dirty = true;
  }
  for (auto& wp : all) {
    W* w = wp.get();
    if (!w->L) continue;
    if ((int32_t)(ms - w->nextTick) >= 0) {
      w->nextTick = ms + w->intervalMs;
      if (callGlobal(w, "tick", BUDGET_CALL)) dirty = true;
    }
  }
}

bool draw(Canvas& c, const char* id, uint32_t ms) {
  (void)ms;
  W* w = byId(id);
  if (!w || !w->L || !w->info.error.empty()) {
    if (const NamedIcon* wi = iconByName("warning")) c.iconC(*wi->large, 160, 42, hex(0xFF9F0A));
    c.text(160, 88, w ? w->info.name.c_str() : "Widget not installed", F17, 0xFFFF, CENTER);
    std::string e = w ? (w->info.error.empty() ? "Not loaded" : w->info.error) : "Install it from the Deck app";
    wrapText(c, e, 160, 110, 290, 3, F12, hex(0x8E8E93));
    return false;
  }
  canvas = &c;
  w->animate = false;
  char cb[40];
  snprintf(cb, sizeof cb, "draw %s", w->info.id.c_str());
  plat::crumb(0, cb);
  if (lua_getglobal(w->L, "draw") == LUA_TFUNCTION) {
    lua_getglobal(w->L, "g");
    call(w, 1, BUDGET_DRAW);
  } else {
    lua_pop(w->L, 1);
  }
  canvas = nullptr;
  return w->animate;
}

void button(const char* id, const char* kind) {
  W* w = byId(id);
  if (!w || !w->L) return;
  if (lua_getglobal(w->L, "button") != LUA_TFUNCTION) {
    lua_pop(w->L, 1);
    return;
  }
  lua_pushstring(w->L, kind);
  call(w, 1, BUDGET_CALL);
  dirty = true;
}

bool install(const std::string& pkg, const std::string& config, const std::string& hash, std::string& err) {
  auto w = std::make_unique<W>();
  if (!load(w.get(), pkg, config, err)) {
    destroy(w.get());
    return false;
  }
  if (!validId(w->info.id)) {
    err = "widget id may only contain a-z, 0-9, '-' and '_'";
    destroy(w.get());
    return false;
  }
  std::string id = w->info.id;
  plat::fileRemove(path(id, ".crash"));  // a new version gets a new chance
  if (!plat::fileWrite(path(id, ".pkg"), pkg) || !plat::fileWrite(path(id, ".cfg"), config) ||
      !plat::fileWrite(path(id, ".hash"), hash)) {
    err = "couldn't save the widget (storage full?)";
    destroy(w.get());
    return false;
  }
  w->info.hash = hash;
  for (auto& old : all)
    if (old->info.id == id) {
      destroy(old.get());
      old = std::move(w);
      dirty = true;
      return true;
    }
  all.push_back(std::move(w));
  dirty = true;
  return true;
}

void remove(const char* id) {
  for (size_t i = 0; i < all.size(); i++)
    if (all[i]->info.id == id) {
      destroy(all[i].get());
      all.erase(all.begin() + i);
      break;
    }
  for (const char* ext : {".pkg", ".cfg", ".hash", ".kv", ".crash"}) plat::fileRemove(path(id, ext));
  dirty = true;
}

void setAudio(const Audio& a) {
  audioNow = a;
  audioAt = plat::millis();
  if (!audioAt) audioAt = 1;
}
bool audioWanted(uint32_t ms) { return audioAsked && ms - audioAsked < 2500; }

void retry(const char* id) {
  std::string sid = id;
  if (!validId(sid)) return;
  plat::fileRemove(path(sid, ".crash"));
  for (size_t i = 0; i < all.size(); i++)
    if (all[i]->info.id == sid) {
      destroy(all[i].get());
      all.erase(all.begin() + i);
      break;
    }
  safeMode = false;
  loadFromFlash(sid);
  dirty = true;
}

int count() { return (int)all.size(); }
const Info* at(int i) { return i >= 0 && i < (int)all.size() ? &all[i]->info : nullptr; }
const Info* find(const char* id) {
  W* w = byId(id);
  return w ? &w->info : nullptr;
}

}  // namespace widgets
