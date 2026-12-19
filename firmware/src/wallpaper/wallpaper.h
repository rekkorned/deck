#pragma once
// Built-in "Wallpaper" app: an image / GIF / video loop with text, time and date layers,
// designed in the desktop app and stored on the device as one binary file (/wp.bin).
#include <stddef.h>
#include <stdint.h>
#include <string>
#include "../gfx/canvas.h"

namespace wallpaper {

void begin();  // load /wp.bin from flash (decodes frames into PSRAM)
bool draw(Canvas& c, uint32_t ms);  // returns true while animating
size_t frameCount();
const uint16_t* frameData(size_t i);
bool install(uint8_t* data, size_t len, std::string& err);  // validate + show now; takes ownership of data (malloc'd)
void loop();
uint32_t storedHash();  // FNV-1a of the wallpaper saved in flash, 0 if none (yet)  // saves a newly installed wallpaper to flash, a chunk per call
bool present();  // something is configured
const Font& font(int family, int size);  // 0 Inter, 1 Poppins, 2 Lora, 3 Mono

}  // namespace wallpaper
