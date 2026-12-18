#pragma once
#include "../gfx/canvas.h"
#include "../state.h"

namespace ui {
// Draw one frame. Returns true while something is animating (caller renders at full rate).
bool render(Canvas& c, uint32_t ms);
void next(uint32_t ms);
void prev(uint32_t ms);
const char* current();  // id of the visible app ("clock", "w:btc", ...)
bool goTo(const char* id, uint32_t ms);  // jump to an app by id
void weatherIcon(Canvas& c, int code, bool day, int cx, int cy, int k);
void appsChanged();
void poke(uint32_t ms);  // shows page dots
}  // namespace ui
