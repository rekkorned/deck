#pragma once
// Widget runtime: user/AI-made widgets written in Lua, stored on the device and run natively.
#include <stdint.h>
#include <string>
#include "../gfx/canvas.h"

namespace widgets {

struct Info {
  std::string id, name, version, hash, error, color, icon;
};

void begin();                // load every installed widget from flash
void loop(uint32_t ms);      // timers + network callbacks
bool draw(Canvas& c, const char* id, uint32_t ms);  // returns true while animating
void button(const char* id, const char* kind);

// Install/replace a widget from its package JSON (.deckwidget) plus settings JSON.
bool install(const std::string& pkg, const std::string& config, const std::string& hash, std::string& err);
void remove(const char* id);
void retry(const char* id);  // run an app again that was turned off after a crash

int count();
const Info* at(int i);
const Info* find(const char* id);

// PC audio, streamed by the desktop app while an app reads it with audio() (levels are linear 0..1).
struct Audio {
  float l = 0, r = 0, peakL = 0, peakR = 0, corr = 0;
  bool hasCorr = false;  // no correlation while silent
  float bands[16] = {};  // spectrum, 30 Hz – 16 kHz, 0..1 (−72..0 dB)
  float bandPan[16] = {};  // where each band sits: −1 left … +1 right
  float bandCorr[16] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};  // +1 in phase … −1 out of phase
};
void setAudio(const Audio& a);
bool audioWanted(uint32_t ms);  // an app read audio() in the last couple of seconds

extern bool dirty;            // something visible changed → redraw
extern std::string notifyId;  // widget that asked for attention (consumed by the UI)
extern std::string notifyText;

}  // namespace widgets
