#pragma once
// Minimal JSON <-> Lua conversion (no external dependencies).
#include <string>
extern "C" {
#include "lua.h"
}

namespace ljson {
// Pushes the decoded value (or nil + error message, returns false).
bool decode(lua_State* L, const char* s, size_t len);
// Encodes the value at index idx. Returns false on unsupported values / cycles.
bool encode(lua_State* L, int idx, std::string& out);
}  // namespace ljson
