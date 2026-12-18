#include "ljson.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern "C" {
#include "lauxlib.h"
}

namespace ljson {
namespace {

struct P {
  const char* s;
  const char* e;
  const char* err = nullptr;
  int depth = 0;
};

void ws(P& p) {
  while (p.s < p.e && (*p.s == ' ' || *p.s == '\t' || *p.s == '\n' || *p.s == '\r')) p.s++;
}

void putUtf8(std::string& o, unsigned cp) {
  if (cp < 0x80) o += (char)cp;
  else if (cp < 0x800) {
    o += (char)(0xC0 | (cp >> 6));
    o += (char)(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    o += (char)(0xE0 | (cp >> 12));
    o += (char)(0x80 | ((cp >> 6) & 0x3F));
    o += (char)(0x80 | (cp & 0x3F));
  } else {
    o += (char)(0xF0 | (cp >> 18));
    o += (char)(0x80 | ((cp >> 12) & 0x3F));
    o += (char)(0x80 | ((cp >> 6) & 0x3F));
    o += (char)(0x80 | (cp & 0x3F));
  }
}

unsigned hex4(const char* h) {
  unsigned v = 0;
  for (int i = 0; i < 4; i++) {
    char c = h[i];
    v <<= 4;
    if (c >= '0' && c <= '9') v |= c - '0';
    else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
  }
  return v;
}

bool str(P& p, std::string& o) {
  p.s++;  // opening quote
  while (p.s < p.e) {
    char c = *p.s++;
    if (c == '"') return true;
    if (c != '\\') {
      o += c;
      continue;
    }
    if (p.s >= p.e) break;
    char x = *p.s++;
    switch (x) {
      case 'n': o += '\n'; break;
      case 't': o += '\t'; break;
      case 'r': o += '\r'; break;
      case 'b': o += '\b'; break;
      case 'f': o += '\f'; break;
      case 'u': {
        if (p.e - p.s < 4) {
          p.err = "bad \\u escape";
          return false;
        }
        unsigned cp = hex4(p.s);
        p.s += 4;
        if (cp >= 0xD800 && cp < 0xDC00 && p.e - p.s >= 6 && p.s[0] == '\\' && p.s[1] == 'u') {
          unsigned lo = hex4(p.s + 2);
          p.s += 6;
          cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
        }
        putUtf8(o, cp);
        break;
      }
      default: o += x;
    }
  }
  p.err = "unterminated string";
  return false;
}

bool value(lua_State* L, P& p) {
  ws(p);
  if (p.s >= p.e) {
    p.err = "unexpected end";
    return false;
  }
  if (++p.depth > 64) {
    p.err = "too deep";
    return false;
  }
  luaL_checkstack(L, 4, "json");
  char c = *p.s;
  bool ok = true;
  if (c == '{') {
    p.s++;
    lua_newtable(L);
    ws(p);
    if (p.s < p.e && *p.s == '}') {
      p.s++;
    } else {
      for (;;) {
        ws(p);
        if (p.s >= p.e || *p.s != '"') {
          p.err = "expected key";
          return false;
        }
        std::string k;
        if (!str(p, k)) return false;
        ws(p);
        if (p.s >= p.e || *p.s != ':') {
          p.err = "expected ':'";
          return false;
        }
        p.s++;
        lua_pushlstring(L, k.data(), k.size());
        if (!value(L, p)) return false;
        lua_rawset(L, -3);
        ws(p);
        if (p.s < p.e && *p.s == ',') {
          p.s++;
          continue;
        }
        if (p.s < p.e && *p.s == '}') {
          p.s++;
          break;
        }
        p.err = "expected ',' or '}'";
        return false;
      }
    }
  } else if (c == '[') {
    p.s++;
    lua_newtable(L);
    ws(p);
    int i = 1;
    if (p.s < p.e && *p.s == ']') {
      p.s++;
    } else {
      for (;;) {
        if (!value(L, p)) return false;
        lua_rawseti(L, -2, i++);
        ws(p);
        if (p.s < p.e && *p.s == ',') {
          p.s++;
          continue;
        }
        if (p.s < p.e && *p.s == ']') {
          p.s++;
          break;
        }
        p.err = "expected ',' or ']'";
        return false;
      }
    }
  } else if (c == '"') {
    std::string v;
    if (!str(p, v)) return false;
    lua_pushlstring(L, v.data(), v.size());
  } else if (!strncmp(p.s, "true", 4)) {
    p.s += 4;
    lua_pushboolean(L, 1);
  } else if (!strncmp(p.s, "false", 5)) {
    p.s += 5;
    lua_pushboolean(L, 0);
  } else if (!strncmp(p.s, "null", 4)) {
    p.s += 4;
    lua_pushnil(L);
  } else if (c == '-' || (c >= '0' && c <= '9')) {
    char buf[64];
    int n = 0;
    bool isFloat = false;
    while (p.s < p.e && n < 63 && strchr("+-0123456789.eE", *p.s)) {
      if (*p.s == '.' || *p.s == 'e' || *p.s == 'E') isFloat = true;
      buf[n++] = *p.s++;
    }
    buf[n] = 0;
    if (isFloat) lua_pushnumber(L, strtod(buf, nullptr));
    else lua_pushinteger(L, (lua_Integer)strtoll(buf, nullptr, 10));
  } else {
    p.err = "unexpected character";
    ok = false;
  }
  p.depth--;
  return ok;
}

void escape(std::string& o, const char* s, size_t n) {
  o += '"';
  for (size_t i = 0; i < n; i++) {
    unsigned char c = s[i];
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (c < 0x20) {
          char b[8];
          snprintf(b, sizeof b, "\\u%04x", c);
          o += b;
        } else {
          o += (char)c;
        }
    }
  }
  o += '"';
}

bool enc(lua_State* L, int idx, std::string& o, int depth) {
  if (depth > 32) return false;
  idx = lua_absindex(L, idx);
  switch (lua_type(L, idx)) {
    case LUA_TNIL: o += "null"; return true;
    case LUA_TBOOLEAN: o += lua_toboolean(L, idx) ? "true" : "false"; return true;
    case LUA_TNUMBER: {
      char b[48];
      if (lua_isinteger(L, idx)) snprintf(b, sizeof b, "%lld", (long long)lua_tointeger(L, idx));
      else {
        double d = lua_tonumber(L, idx);
        if (!isfinite(d)) d = 0;
        snprintf(b, sizeof b, "%.14g", d);
      }
      o += b;
      return true;
    }
    case LUA_TSTRING: {
      size_t n;
      const char* s = lua_tolstring(L, idx, &n);
      escape(o, s, n);
      return true;
    }
    case LUA_TTABLE: {
      luaL_checkstack(L, 4, "json");
      lua_Integer n = (lua_Integer)lua_rawlen(L, idx);
      bool isArray = n > 0;
      if (isArray) {
        o += '[';
        for (lua_Integer i = 1; i <= n; i++) {
          if (i > 1) o += ',';
          lua_rawgeti(L, idx, i);
          bool ok = enc(L, -1, o, depth + 1);
          lua_pop(L, 1);
          if (!ok) return false;
        }
        o += ']';
        return true;
      }
      o += '{';
      bool first = true;
      lua_pushnil(L);
      while (lua_next(L, idx)) {
        if (lua_type(L, -2) == LUA_TSTRING || lua_type(L, -2) == LUA_TNUMBER) {
          if (!first) o += ',';
          first = false;
          lua_pushvalue(L, -2);
          size_t kn;
          const char* k = lua_tolstring(L, -1, &kn);
          escape(o, k, kn);
          lua_pop(L, 1);
          o += ':';
          if (!enc(L, -1, o, depth + 1)) {
            lua_pop(L, 2);
            return false;
          }
        }
        lua_pop(L, 1);
      }
      o += '}';
      return true;
    }
    default: o += "null"; return true;
  }
}

}  // namespace

bool decode(lua_State* L, const char* s, size_t len) {
  P p{s, s + len};
  int top = lua_gettop(L);
  if (value(L, p)) return true;
  lua_settop(L, top);
  lua_pushnil(L);
  lua_pushstring(L, p.err ? p.err : "invalid json");
  return false;
}

bool encode(lua_State* L, int idx, std::string& out) { return enc(L, idx, out, 0); }

}  // namespace ljson
