#pragma once
#include <stdint.h>
#include <time.h>

#define FW_VERSION "1.4.1"
#define MAX_APPS 12
#define APP_ID_LEN 32
#define SCREEN_W 320
#define SCREEN_H 170
#define ART_SIZE 112

enum AppId : uint8_t { APP_CLOCK = 0, APP_WEATHER, APP_STATS, APP_MEDIA, APP_COUNT };

enum SysMode : uint8_t {
  MODE_BOOT,        // splash
  MODE_SETUP,       // no WiFi configured -> connect to PC
  MODE_CONNECTING,  // joining WiFi
  MODE_RUN,         // normal apps
  MODE_OTA,         // firmware update in progress
};

struct WeatherData {
  bool valid = false;
  float temp = 0, feels = 0, tmax = 0, tmin = 0;
  int code = 0;
  bool isDay = true;
  int hours = 0;
  int hHour[6] = {0};
  int hTemp[6] = {0};
  int hCode[6] = {0};
  bool hDay[6] = {true};
  uint32_t updatedMs = 0;
};

struct StatsData {
  bool valid = false;
  float cpu = 0, gpu = 0, ram = 0;  // 0..100
  float cpuGhz = 0, gpuTemp = -1, ramUsed = 0, ramTotal = 0;
  uint32_t at = 0;  // millis of last update
};

struct MediaData {
  bool valid = false;  // something is playing / paused
  bool playing = false;
  char title[128] = "";
  char artist[128] = "";
  char source[32] = "";
  uint32_t posMs = 0, durMs = 0, posAt = 0;
  bool hasArt = false;
  uint16_t tint = 0;
  uint32_t version = 0;  // increments on track change
  uint32_t at = 0;
};

struct Settings {
  // "clock", "weather", "stats", "media" or "w:<widget id>"
  char apps[MAX_APPS][APP_ID_LEN] = {"clock", "weather", "stats", "media"};
  uint8_t appCount = 4;
  uint8_t rotation = 1;  // 1 or 3
  uint8_t brightness = 200;
  bool clock24 = true;
  bool showSeconds = false;
  float lat = 49.8975f, lon = 18.3573f;  // Bohumín as a sane default
  char city[48] = "";
  char tz[64] = "CET-1CEST,M3.5.0,M10.5.0/3";
};

struct State {
  SysMode mode = MODE_BOOT;
  Settings set;
  WeatherData weather;
  StatsData stats;
  MediaData media;
  uint16_t* art = nullptr;  // ART_SIZE*ART_SIZE RGB565
  bool timeValid = false;
  struct tm now {};
  bool pcConnected = false;
  char ssid[33] = "";
  char ip[16] = "";
  int otaPct = 0;
  const char* notice = nullptr;  // transient message
  uint32_t noticeAt = 0;
};

extern State S;
