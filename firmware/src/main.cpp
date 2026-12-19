// Deck firmware for LilyGO T-Display S3
#include <Arduino.h>
#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <Update.h>
#include <WebSocketsServer.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WiFiUdp.h>
#include "soc/rtc_cntl_reg.h"
#include "display.h"
#include "gfx/canvas.h"
#include "state.h"
#include "ui/ui.h"
#include "widgets/widgets.h"
#include "wallpaper/wallpaper.h"
#include "widgets/platform.h"

State S;

static LGFX lcd;
static Canvas cv;
static uint16_t* fb = nullptr;
static Preferences prefs;
static WebSocketsServer ws(81);
static WiFiUDP udp;
static const uint16_t DISCOVERY_PORT = 47811;

static const int PIN_BTN_A = 0;
static const int PIN_BTN_B = 14;
static const int PIN_POWER = 15;

static char wifiSsid[33] = "", wifiPass[65] = "";
static uint32_t wifiStartMs = 0;
static bool netStarted = false;
static bool serialWifiPending = false;
static volatile bool weatherDirty = true;
static volatile int weatherErr = 0;
static volatile uint32_t pcWeatherAt = 0;
static uint32_t lastPcMsg = 0;
static int shotClient = -1;
static uint32_t lastFrame = 0;
static bool needFrame = true;

// ---------------------------------------------------------------- persistence
static const uint32_t SETTINGS_MAGIC = 0xDEC0002;  // bump when Settings layout changes

static void saveSettings() {
  prefs.begin("deck", false);
  prefs.putUInt("magic", SETTINGS_MAGIC);
  prefs.putBytes("set", &S.set, sizeof(Settings));
  prefs.end();
}

static void loadSettings() {
  prefs.begin("deck", true);
  if (prefs.getUInt("magic", 0) == SETTINGS_MAGIC && prefs.getBytesLength("set") == sizeof(Settings))
    prefs.getBytes("set", &S.set, sizeof(Settings));
  prefs.getString("ssid", wifiSsid, sizeof wifiSsid);
  prefs.getString("pass", wifiPass, sizeof wifiPass);
  prefs.end();
  if (S.set.appCount > APP_COUNT) S.set.appCount = APP_COUNT;
}

static void saveWifi() {
  prefs.begin("deck", false);
  prefs.putString("ssid", wifiSsid);
  prefs.putString("pass", wifiPass);
  prefs.end();
}

// ---------------------------------------------------------------- helpers
static bool validAppId(const char* s) {
  if (!strcmp(s, "clock") || !strcmp(s, "weather") || !strcmp(s, "stats") || !strcmp(s, "media") ||
      !strcmp(s, "wallpaper"))
    return true;
  return !strncmp(s, "w:", 2) && strlen(s) > 2 && strlen(s) < APP_ID_LEN;
}

static void notice(const char* msg) {
  S.notice = msg;
  S.noticeAt = millis();
  needFrame = true;
}

static void applyTz() {
  setenv("TZ", S.set.tz, 1);
  tzset();
}

static void deviceInfo(JsonObject o) {
  o["fw"] = FW_VERSION;
  o["mac"] = WiFi.macAddress();
  o["ssid"] = wifiSsid;
  o["ip"] = WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : "";
  o["connected"] = WiFi.status() == WL_CONNECTED;
  o["app"] = ui::current();
  o["heap"] = ESP.getFreeHeap();
  o["psram"] = ESP.getFreePsram();
  o["uptime"] = millis() / 1000;
  o["weatherErr"] = weatherErr;
  o["wp"] = wallpaper::storedHash();
  int rr = (int)esp_reset_reason();
  o["reset"] = rr;
  // crashed (panic / watchdogs)? say what it was doing
  if (rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT || rr == ESP_RST_WDT) o["crash"] = plat::lastCrumbs();
}

// Applies a settings object coming from the desktop app (via WebSocket or USB).
static void applyConfig(JsonObjectConst o) {
  Settings before = S.set;
  Settings& s = S.set;
  bool locChanged = false;
  if (o["apps"].is<JsonArrayConst>()) {
    uint8_t n = 0;
    for (JsonVariantConst v : o["apps"].as<JsonArrayConst>()) {
      const char* id = v | "";
      if (validAppId(id) && n < MAX_APPS) strlcpy(s.apps[n++], id, APP_ID_LEN);
    }
    s.appCount = n;
  }
  if (o["rotation"].is<int>()) s.rotation = o["rotation"].as<int>() == 3 ? 3 : 1;
  if (o["brightness"].is<int>()) s.brightness = constrain(o["brightness"].as<int>(), 8, 255);
  if (o["clock24"].is<bool>()) s.clock24 = o["clock24"];
  if (o["seconds"].is<bool>()) s.showSeconds = o["seconds"];
  if (o["lat"].is<float>() && o["lon"].is<float>()) {
    float la = o["lat"], lo = o["lon"];
    locChanged = fabsf(la - s.lat) > 0.0001f || fabsf(lo - s.lon) > 0.0001f;
    s.lat = la;
    s.lon = lo;
  }
  if (o["city"].is<const char*>()) strlcpy(s.city, o["city"], sizeof s.city);
  if (o["tz"].is<const char*>()) {
    strlcpy(s.tz, o["tz"], sizeof s.tz);
    applyTz();
  }
  if (memcmp(&before, &s, sizeof(Settings)) == 0) return;  // reconnects resend config: nothing to do
  if (before.appCount != s.appCount || memcmp(before.apps, s.apps, sizeof s.apps)) ui::appsChanged();
  if (before.rotation != s.rotation) lcd.setRotation(s.rotation == 3 ? 3 : 1);
  if (before.brightness != s.brightness) lcd.setBrightness(s.brightness);
  saveSettings();
  if (locChanged) {
    S.weather.valid = false;
    weatherDirty = true;
  }
  needFrame = true;
}

// ---------------------------------------------------------------- weather (runs on core 0)
static bool fetchWeather() {
  char url[400];
  snprintf(url, sizeof url,
           "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
           "&current=temperature_2m,apparent_temperature,weather_code,is_day"
           "&hourly=temperature_2m,weather_code,is_day&daily=temperature_2m_max,temperature_2m_min"
           "&timezone=auto&forecast_days=2",
           S.set.lat, S.set.lon);
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setTimeout(8000);
  if (!http.begin(client, url)) return false;
  int code = http.GET();
  weatherErr = code;
  if (code != 200) {
    http.end();
    return false;
  }
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, http.getStream());
  http.end();
  if (err) return false;

  WeatherData w;
  JsonObject cur = doc["current"];
  w.temp = cur["temperature_2m"] | 0.f;
  w.feels = cur["apparent_temperature"] | 0.f;
  w.code = cur["weather_code"] | 0;
  w.isDay = (cur["is_day"] | 1) == 1;
  w.tmax = doc["daily"]["temperature_2m_max"][0] | 0.f;
  w.tmin = doc["daily"]["temperature_2m_min"][0] | 0.f;
  const char* now = cur["time"] | "";  // "2026-12-18T14:30"
  JsonArray times = doc["hourly"]["time"];
  int start = 0;
  for (size_t i = 0; i < times.size(); i++) {
    const char* t = times[i];
    if (strncmp(t, now, 13) == 0) {  // same hour
      start = i;
      break;
    }
  }
  w.hours = 0;
  for (int k = 0; k < 6 && start + k < (int)times.size(); k++) {
    int i = start + k;
    const char* t = times[i];
    w.hHour[k] = atoi(t + 11);
    w.hTemp[k] = (int)lroundf(k == 0 ? w.temp : doc["hourly"]["temperature_2m"][i].as<float>());
    w.hCode[k] = k == 0 ? w.code : doc["hourly"]["weather_code"][i].as<int>();
    w.hDay[k] = k == 0 ? w.isDay : doc["hourly"]["is_day"][i].as<int>() == 1;
    w.hours++;
  }
  w.valid = true;
  w.updatedMs = millis();
  S.weather = w;
  return true;
}

static void weatherTask(void*) {
  uint32_t last = 0;
  for (;;) {
    bool pcFresh = pcWeatherAt && millis() - pcWeatherAt < 20UL * 60 * 1000;
    bool due = !pcFresh && (weatherDirty || (millis() - last > 15UL * 60 * 1000) || last == 0);
    // At boot the computer usually sends the weather within seconds, so wait a bit; and only start
    // HTTPS with enough internal RAM (two TLS sessions at once — with an app's — can take WiFi down).
    bool roomy = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) > 40 * 1024;
    if (WiFi.status() == WL_CONNECTED && due && millis() > 25000 && roomy) {
      weatherDirty = false;
      plat::tlsBegin();
      bool ok = fetchWeather();
      plat::tlsEnd();
      if (ok) {
        last = millis();
        needFrame = true;
      } else {
        last = millis() - 14UL * 60 * 1000;  // retry in a minute
      }
    }
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

// ---------------------------------------------------------------- WebSocket
static void wsSendJson(int num, JsonDocument& doc) {
  String s;
  serializeJson(doc, s);
  if (num < 0) ws.broadcastTXT(s);
  else ws.sendTXT(num, s);
}

static void sendWidgetList(int num);
static void sendHello(int num) {
  JsonDocument d;
  d["t"] = "hello";
  deviceInfo(d.to<JsonObject>());
  d["t"] = "hello";
  wsSendJson(num, d);
  sendWidgetList(num);
}

static void sendWidgetList(int num) {
  JsonDocument d;
  d["t"] = "widgets";
  JsonArray a = d["list"].to<JsonArray>();
  for (int i = 0; i < widgets::count(); i++) {
    const widgets::Info* w = widgets::at(i);
    JsonObject o = a.add<JsonObject>();
    o["id"] = w->id;
    o["name"] = w->name;
    o["version"] = w->version;
    o["hash"] = w->hash;
    o["error"] = w->error;
  }
  wsSendJson(num, d);
}

static std::string widgetBuf;
static uint8_t* wpBuf = nullptr;
static size_t wpSize = 0, wpGot = 0;

static void sendEvent(const char* action) {
  JsonDocument d;
  d["t"] = "btn";
  d["action"] = action;
  wsSendJson(-1, d);
}

static size_t otaSize = 0, otaDone = 0;

static void onWsText(uint8_t num, const char* txt, size_t len) {
  JsonDocument doc;
  if (deserializeJson(doc, txt, len)) return;
  const char* t = doc["t"] | "";
  lastPcMsg = millis();
  if (!strcmp(t, "stats")) {
    StatsData& s = S.stats;
    s.cpu = doc["cpu"] | 0.f;
    s.gpu = doc["gpu"] | 0.f;
    s.ram = doc["ram"] | 0.f;
    s.cpuGhz = doc["ghz"] | 0.f;
    s.gpuTemp = doc["gpuTemp"] | -1.f;
    s.ramUsed = doc["ramUsed"] | 0.f;
    s.ramTotal = doc["ramTotal"] | 0.f;
    s.at = millis();
    s.valid = true;
    if (!strcmp(ui::current(), "stats")) needFrame = true;
  } else if (!strcmp(t, "media")) {
    MediaData& m = S.media;
    bool valid = doc["valid"] | false;
    const char* title = doc["title"] | "";
    const char* artist = doc["artist"] | "";
    bool changed = strcmp(title, m.title) || strcmp(artist, m.artist);
    m.valid = valid;
    m.playing = doc["playing"] | false;
    strlcpy(m.title, title, sizeof m.title);
    strlcpy(m.artist, artist, sizeof m.artist);
    strlcpy(m.source, doc["source"] | "", sizeof m.source);
    m.posMs = doc["pos"] | 0;
    m.durMs = doc["dur"] | 0;
    m.posAt = millis();
    m.tint = doc["tint"] | 0;
    if (changed) {
      m.version++;
      if (!(doc["art"] | false)) m.hasArt = false;
    }
    m.at = millis();
    needFrame = true;
  } else if (!strcmp(t, "config")) {
    applyConfig(doc.as<JsonObjectConst>());
  } else if (!strcmp(t, "shot")) {
    shotClient = num;
  } else if (!strcmp(t, "nav")) {
    if ((doc["dir"] | 1) < 0) ui::prev(millis());
    else ui::next(millis());
    needFrame = true;
  } else if (!strcmp(t, "audio")) {
    widgets::Audio a;
    a.l = doc["l"] | 0.f;
    a.r = doc["r"] | 0.f;
    a.peakL = doc["pl"] | 0.f;
    a.peakR = doc["pr"] | 0.f;
    a.hasCorr = !doc["corr"].isNull();
    a.corr = doc["corr"] | 0.f;
    auto list = [&](const char* key, float* out) {
      int i = 0;
      for (JsonVariant b : doc[key].as<JsonArray>()) {
        if (i >= 16) break;
        out[i++] = b | 0.f;
      }
    };
    list("bands", a.bands);
    list("bpan", a.bandPan);
    if (doc["bcorr"].is<JsonArray>()) list("bcorr", a.bandCorr);
    widgets::setAudio(a);
  } else if (!strcmp(t, "weather")) {
    WeatherData w;
    w.temp = doc["temp"] | 0.f;
    w.code = doc["code"] | 0;
    w.isDay = doc["isDay"] | true;
    w.tmax = doc["tmax"] | 0.f;
    w.tmin = doc["tmin"] | 0.f;
    w.hours = 0;
    for (JsonVariant hv : doc["hours"].as<JsonArray>()) {
      if (w.hours >= 6) break;
      JsonArray h = hv.as<JsonArray>();
      w.hHour[w.hours] = h[0] | 0;
      w.hTemp[w.hours] = h[1] | 0;
      w.hCode[w.hours] = h[2] | 0;
      w.hDay[w.hours] = (h[3] | 1) == 1;
      w.hours++;
    }
    w.valid = true;
    w.updatedMs = millis();
    S.weather = w;
    pcWeatherAt = millis();
    needFrame = true;
  } else if (!strcmp(t, "wp_begin")) {
    size_t size = doc["size"] | 0;
    if (wpBuf) free(wpBuf);
    wpBuf = size && size <= 3 * 1024 * 1024 ? (uint8_t*)ps_malloc(size) : nullptr;
    wpSize = wpBuf ? size : 0;
    wpGot = 0;
    JsonDocument r;
    r["t"] = "wp_ack";
    r["ok"] = wpBuf != nullptr;
    r["n"] = 0;
    wsSendJson(num, r);
  } else if (!strcmp(t, "wp_end")) {
    std::string err;
    bool ok = false;
    if (!wpBuf || wpGot != wpSize) {
      err = "transfer incomplete";
      if (wpBuf) free(wpBuf);
    } else {
      ok = wallpaper::install(wpBuf, wpSize, err);  // takes the buffer (saved to flash in the background)
    }
    wpBuf = nullptr;
    JsonDocument r;
    r["t"] = "wp_done";
    r["ok"] = ok;
    r["err"] = err;
    wsSendJson(num, r);
    if (ok) ui::goTo("wallpaper", millis());
    needFrame = true;
  } else if (!strcmp(t, "widget_begin")) {
    widgetBuf.clear();
    widgetBuf.reserve(doc["size"] | 0);
  } else if (!strcmp(t, "widget_chunk")) {
    const char* d = doc["data"] | "";
    widgetBuf += d;
  } else if (!strcmp(t, "widget_end")) {
    std::string err;
    bool ok = widgets::install(widgetBuf, doc["config"] | "", doc["hash"] | "", err);
    widgetBuf.clear();
    widgetBuf.shrink_to_fit();
    JsonDocument r;
    r["t"] = "widget_result";
    r["ok"] = ok;
    r["err"] = err;
    wsSendJson(num, r);
    sendWidgetList(num);
    needFrame = true;
  } else if (!strcmp(t, "widget_remove")) {
    widgets::remove(doc["id"] | "");
    sendWidgetList(num);
    needFrame = true;
  } else if (!strcmp(t, "widget_retry")) {
    widgets::retry(doc["id"] | "");
    sendWidgetList(num);
    needFrame = true;
  } else if (!strcmp(t, "widget_list")) {
    sendWidgetList(num);
  } else if (!strcmp(t, "ping")) {
    JsonDocument r;
    r["t"] = "pong";
    wsSendJson(num, r);
  } else if (!strcmp(t, "hello")) {
    sendHello(num);
  } else if (!strcmp(t, "notice")) {
    static char msg[64];
    strlcpy(msg, doc["text"] | "", sizeof msg);
    notice(msg);
  } else if (!strcmp(t, "ota_begin")) {
    otaSize = doc["size"] | 0;
    otaDone = 0;
    JsonDocument r;
    r["t"] = "ota";
    if (otaSize && Update.begin(otaSize, U_FLASH)) {
      S.mode = MODE_OTA;
      S.otaPct = 0;
      r["ok"] = true;
      r["n"] = 0;
    } else {
      r["ok"] = false;
      r["err"] = Update.errorString();
    }
    needFrame = true;
    wsSendJson(num, r);
  } else if (!strcmp(t, "ota_end")) {
    JsonDocument r;
    r["t"] = "ota_done";
    bool ok = Update.end(true);
    r["ok"] = ok;
    if (!ok) r["err"] = Update.errorString();
    wsSendJson(num, r);
    if (ok) {
      S.otaPct = 100;
      needFrame = true;
      delay(400);
      ESP.restart();
    } else {
      S.mode = MODE_RUN;
    }
  }
}

static void onWsBin(uint8_t num, const uint8_t* p, size_t len) {
  if (len < 1) return;
  lastPcMsg = millis();
  if (p[0] == 1 && len >= 3) {
    // album art rows: [1][rowLo][rowHi][rgb565 LE rows...]
    int row = p[1] | (p[2] << 8);
    size_t bytes = len - 3;
    size_t maxBytes = (size_t)(ART_SIZE - row) * ART_SIZE * 2;
    if (row >= ART_SIZE || !S.art) return;
    if (bytes > maxBytes) bytes = maxBytes;
    memcpy((uint8_t*)S.art + (size_t)row * ART_SIZE * 2, p + 3, bytes);
    if (row + bytes / (ART_SIZE * 2) >= ART_SIZE) {
      S.media.hasArt = true;
      needFrame = true;
    }
  } else if (p[0] == 4 && wpBuf) {
    size_t n = min(len - 1, wpSize - wpGot);
    memcpy(wpBuf + wpGot, p + 1, n);
    wpGot += n;
    JsonDocument r;
    r["t"] = "wp_ack";
    r["ok"] = true;
    r["n"] = wpGot;
    wsSendJson(num, r);
  } else if (p[0] == 2 && S.mode == MODE_OTA) {
    size_t n = Update.write((uint8_t*)p + 1, len - 1);
    otaDone += n;
    S.otaPct = otaSize ? (int)(otaDone * 100 / otaSize) : 0;
    needFrame = true;
    JsonDocument r;
    r["t"] = "ota";
    r["ok"] = n == len - 1;
    r["n"] = otaDone;
    wsSendJson(num, r);
  }
}

static void onWs(uint8_t num, WStype_t type, uint8_t* payload, size_t length) {
  switch (type) {
    case WStype_CONNECTED:
      lastPcMsg = millis();
      sendHello(num);
      break;
    case WStype_DISCONNECTED:
      if (shotClient == num) shotClient = -1;
      if (S.mode == MODE_OTA) {
        Update.abort();
        S.mode = MODE_RUN;
      }
      break;
    case WStype_TEXT: onWsText(num, (const char*)payload, length); break;
    case WStype_BIN: onWsBin(num, payload, length); break;
    default: break;
  }
}

static uint16_t* shotBuf = nullptr;
static int shotRow = -1;

static void beginScreenshot() {
  if (!shotBuf) shotBuf = (uint16_t*)ps_malloc(SCREEN_W * SCREEN_H * 2);
  if (!shotBuf) {
    shotClient = -1;
    return;
  }
  memcpy(shotBuf, fb, SCREEN_W * SCREEN_H * 2);
  shotRow = 0;
}

// [3][rowLo][rowHi][rows...] – one chunk of 17 rows per call
static void pumpScreenshot() {
  if (shotRow < 0) return;
  if (shotClient < 0) {
    shotRow = -1;
    return;
  }
  static uint8_t chunk[3 + 17 * SCREEN_W * 2];
  int rows = min(17, SCREEN_H - shotRow);
  chunk[0] = 3;
  chunk[1] = shotRow & 0xFF;
  chunk[2] = shotRow >> 8;
  memcpy(chunk + 3, shotBuf + shotRow * SCREEN_W, rows * SCREEN_W * 2);
  ws.sendBIN(shotClient, chunk, 3 + rows * SCREEN_W * 2);
  shotRow += rows;
  if (shotRow >= SCREEN_H) {
    shotRow = -1;
    shotClient = -1;
  }
}

// ---------------------------------------------------------------- network
static void startWifi() {
  if (!wifiSsid[0]) {
    S.mode = MODE_SETUP;
    return;
  }
  strlcpy(S.ssid, wifiSsid, sizeof S.ssid);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname("deck");
  WiFi.setAutoReconnect(true);
  WiFi.begin(wifiSsid, wifiPass);
  wifiStartMs = millis();
  S.mode = MODE_CONNECTING;
}

static void startNetServices() {
  if (netStarted) return;
  netStarted = true;
  configTzTime(S.set.tz, "pool.ntp.org", "time.google.com");
  MDNS.begin("deck");
  MDNS.addService("deck", "tcp", 81);
  ws.begin();
  ws.onEvent(onWs);
  udp.begin(DISCOVERY_PORT);
}

static void handleDiscovery() {
  int len = udp.parsePacket();
  if (len <= 0) return;
  char buf[32];
  int n = udp.read(buf, sizeof buf - 1);
  buf[n < 0 ? 0 : n] = 0;
  if (strncmp(buf, "DECK?", 5) != 0) return;
  JsonDocument d;
  d["deck"] = 1;
  deviceInfo(d.to<JsonObject>());
  d["deck"] = 1;
  String s;
  serializeJson(d, s);
  udp.beginPacket(udp.remoteIP(), udp.remotePort());
  udp.print(s);
  udp.endPacket();
}

// ---------------------------------------------------------------- USB serial setup protocol
static void serialReply(JsonDocument& d) {
  Serial.print("@deck ");
  serializeJson(d, Serial);
  Serial.print('\n');
}

static void handleSerialLine(const char* line) {
  JsonDocument doc;
  if (deserializeJson(doc, line)) return;
  const char* cmd = doc["cmd"] | "";
  JsonDocument r;
  r["re"] = cmd;
  if (!strcmp(cmd, "info")) {
    deviceInfo(r.to<JsonObject>());
    r["re"] = cmd;
    r["ok"] = true;
  } else if (!strcmp(cmd, "scan")) {
    if (WiFi.getMode() == WIFI_OFF) WiFi.mode(WIFI_STA);
    int n = WiFi.scanNetworks(false, false);
    JsonArray arr = r["networks"].to<JsonArray>();
    for (int i = 0; i < n && i < 30; i++) {
      String ss = WiFi.SSID(i);
      if (!ss.length()) continue;
      bool dup = false;
      for (JsonObject o : arr)
        if (ss == (const char*)o["ssid"]) dup = true;
      if (dup) continue;
      JsonObject o = arr.add<JsonObject>();
      o["ssid"] = ss;
      o["rssi"] = WiFi.RSSI(i);
      o["secure"] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    }
    WiFi.scanDelete();
    r["ok"] = true;
  } else if (!strcmp(cmd, "wifi")) {
    strlcpy(wifiSsid, doc["ssid"] | "", sizeof wifiSsid);
    strlcpy(wifiPass, doc["pass"] | "", sizeof wifiPass);
    saveWifi();
    startWifi();
    serialWifiPending = true;
    return;  // reply when connected or failed
  } else if (!strcmp(cmd, "config")) {
    applyConfig(doc.as<JsonObjectConst>());
    r["ok"] = true;
  } else if (!strcmp(cmd, "forget")) {
    wifiSsid[0] = wifiPass[0] = 0;
    saveWifi();
    WiFi.disconnect(true);
    S.mode = MODE_SETUP;
    r["ok"] = true;
  } else if (!strcmp(cmd, "bootloader")) {
    // reboot straight into the ROM download mode so the app can flash without touching BOOT/RST
    r["ok"] = true;
    serialReply(r);
    Serial.flush();
    delay(100);
    REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    esp_restart();
  } else if (!strcmp(cmd, "reboot")) {
    r["ok"] = true;
    serialReply(r);
    delay(100);
    ESP.restart();
  } else {
    r["ok"] = false;
    r["err"] = "unknown";
  }
  serialReply(r);
}

static void pollSerial() {
  static char line[512];
  static int len = 0;
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\n' || ch == '\r') {
      if (len) {
        line[len] = 0;
        handleSerialLine(line);
        len = 0;
      }
    } else if (len < (int)sizeof line - 1) {
      line[len++] = ch;
    }
  }
}

// ---------------------------------------------------------------- buttons
struct Button {
  int pin;
  bool down = false;
  uint32_t at = 0;
  bool longFired = false;
};
static Button btnA{PIN_BTN_A}, btnB{PIN_BTN_B};

static void onShort(bool isA) {
  bool flip = S.set.rotation == 3;
  bool prev = isA ^ flip;
  if (S.mode != MODE_RUN) return;
  if (prev) ui::prev(millis());
  else ui::next(millis());
  needFrame = true;
}

static void onLong(bool isA) {
  if (S.mode != MODE_RUN) return;
  bool flip = S.set.rotation == 3;
  bool first = isA ^ flip;
  if (!first) {
    if (!strncmp(ui::current(), "w:", 2)) {
      widgets::button(ui::current() + 2, "long");
    } else if (!strcmp(ui::current(), "media") && S.pcConnected) {
      sendEvent("playpause");
      S.media.playing = !S.media.playing;
      S.media.posAt = millis();
      notice(S.media.playing ? "Playing" : "Paused");
    } else {
      ui::poke(millis());
      needFrame = true;
    }
  } else {
    // brightness cycle
    static const uint8_t levels[] = {40, 120, 255};
    int idx = 0;
    for (int i = 0; i < 3; i++)
      if (S.set.brightness >= levels[i]) idx = i;
    S.set.brightness = levels[(idx + 1) % 3];
    lcd.setBrightness(S.set.brightness);
    saveSettings();
    notice(idx == 2 ? "Brightness: low" : idx == 0 ? "Brightness: medium" : "Brightness: high");
  }
}

static void pollButton(Button& b, bool isA) {
  bool d = digitalRead(b.pin) == LOW;
  uint32_t ms = millis();
  if (d && !b.down) {
    b.down = true;
    b.at = ms;
    b.longFired = false;
  } else if (d && b.down && !b.longFired && ms - b.at > 650) {
    b.longFired = true;
    onLong(isA);
  } else if (!d && b.down) {
    b.down = false;
    if (!b.longFired && ms - b.at > 25) onShort(isA);
  }
}

// ---------------------------------------------------------------- main
void setup() {
  pinMode(PIN_POWER, OUTPUT);
  digitalWrite(PIN_POWER, HIGH);
  pinMode(PIN_BTN_A, INPUT_PULLUP);
  pinMode(PIN_BTN_B, INPUT_PULLUP);
  Serial.begin(115200);
  plat::crumbInit();

  loadSettings();
  applyTz();

  lcd.init();
  lcd.setBrightness(0);
  lcd.setRotation(S.set.rotation == 3 ? 3 : 1);
  lcd.fillScreen(TFT_BLACK);

  size_t fbBytes = SCREEN_W * SCREEN_H * 2;
  fb = (uint16_t*)heap_caps_malloc(fbBytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!fb) fb = (uint16_t*)ps_malloc(fbBytes);
  S.art = (uint16_t*)ps_malloc(ART_SIZE * ART_SIZE * 2);
  cv.begin(fb, SCREEN_W, SCREEN_H);

  S.mode = MODE_BOOT;
  xTaskCreatePinnedToCore(weatherTask, "weather", 12288, nullptr, 1, nullptr, 0);
  widgets::begin();
  wallpaper::begin();
}

static void present() {
  lcd.pushImage(0, 0, SCREEN_W, SCREEN_H, (const lgfx::rgb565_t*)fb);
}

void loop() {
  plat::crumb(0, "main loop");
  uint32_t ms = millis();
  pollSerial();
  pollButton(btnA, true);
  pollButton(btnB, false);

  // boot splash, then bring up WiFi
  static bool booted = false;
  if (!booted) {
    static uint32_t bootStart = ms;
    uint8_t b = (uint8_t)min<uint32_t>(S.set.brightness, (ms - bootStart) * S.set.brightness / 300);
    lcd.setBrightness(b);
    if (ms - bootStart > 1400) {
      booted = true;
      lcd.setBrightness(S.set.brightness);
      startWifi();
    }
  }

  if (S.mode == MODE_CONNECTING || S.mode == MODE_RUN || S.mode == MODE_OTA) {
    bool up = WiFi.status() == WL_CONNECTED;
    if (up) {
      startNetServices();
      strlcpy(S.ip, WiFi.localIP().toString().c_str(), sizeof S.ip);
      if (S.mode == MODE_CONNECTING) {
        S.mode = MODE_RUN;
        weatherDirty = true;
        needFrame = true;
      }
      if (serialWifiPending) {
        serialWifiPending = false;
        JsonDocument r;
        r["re"] = "wifi";
        r["ok"] = true;
        r["ip"] = S.ip;
        r["mac"] = WiFi.macAddress();
        serialReply(r);
      }
    } else if (serialWifiPending && ms - wifiStartMs > 15000) {
      serialWifiPending = false;
      JsonDocument r;
      r["re"] = "wifi";
      r["ok"] = false;
      wl_status_t st = WiFi.status();
      r["err"] = st == WL_NO_SSID_AVAIL ? "notfound" : st == WL_CONNECT_FAILED ? "auth" : "timeout";
      serialReply(r);
    }
  }

  if (netStarted) {
    ws.loop();
    handleDiscovery();
  }

  // PC presence. Re-read the clock: messages handled in ws.loop() above are newer than `ms`,
  // and `ms - newer` would wrap around to a huge number.
  ms = millis();
  bool pc = netStarted && ws.connectedClients() > 0 && ms - lastPcMsg < 6000;
  if (pc != S.pcConnected) {
    S.pcConnected = pc;
    needFrame = true;
  }
  if (S.media.valid && ms - S.media.at > 15000) S.media.valid = false;

  // widgets: timers, network callbacks, attention requests
  if (booted && S.mode == MODE_RUN) {
    widgets::loop(ms);
    wallpaper::loop();
    // an app is reading audio(): keep asking the computer to stream it (it stops after ~5 s of silence)
    static uint32_t lastAudioSub = 0;
    if (widgets::audioWanted(ms) && ms - lastAudioSub > 2000) {
      lastAudioSub = ms;
      JsonDocument d;
      d["t"] = "audio_sub";
      wsSendJson(-1, d);
    }
    if (!widgets::notifyId.empty()) {
      static std::string text;
      text = widgets::notifyText;
      ui::goTo(("w:" + widgets::notifyId).c_str(), ms);
      notice(text.c_str());
      widgets::notifyId.clear();
    }
    if (widgets::dirty) {
      widgets::dirty = false;
      if (!strncmp(ui::current(), "w:", 2)) needFrame = true;
    }
  }

  // clock
  time_t now = time(nullptr);
  struct tm t;
  localtime_r(&now, &t);
  bool tv = t.tm_year > 120;
  if (tv && (t.tm_sec != S.now.tm_sec || !S.timeValid)) needFrame = true;
  S.now = t;
  S.timeValid = tv;
  if (booted && S.mode == MODE_BOOT) S.mode = wifiSsid[0] ? MODE_CONNECTING : MODE_SETUP;

  // render: ~60 fps while animating, otherwise only on change
  static bool animating = true;
  if ((animating || needFrame) && ms - lastFrame >= 16) {
    lastFrame = ms;
    needFrame = false;
    plat::crumb(0, "render");
    animating = ui::render(cv, ms);
    present();
  }
  if (shotClient >= 0 && shotRow < 0) beginScreenshot();
  pumpScreenshot();
  delay(1);
}
