#ifdef ARDUINO
// Device implementation of the widget platform: LittleFS storage + a network worker on core 0.
#include <Arduino.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <deque>
#include <mutex>
#include "platform.h"

namespace plat {

static bool fsOk = false;
static void fsInit() {
  static bool tried = false;
  if (tried) return;
  tried = true;
  fsOk = LittleFS.begin(true);  // formats on first use
  if (fsOk && !LittleFS.exists("/w")) LittleFS.mkdir("/w");
}

bool fileWrite(const std::string& path, const std::string& data) { return fileWrite(path, data.data(), data.size()); }

bool fileWrite(const std::string& path, const void* data, size_t len) {
  fsInit();
  if (!fsOk) return false;
  std::string tmp = path + ".tmp";
  File f = LittleFS.open(tmp.c_str(), "w");
  if (!f) return false;
  size_t n = f.write((const uint8_t*)data, len);
  f.close();
  if (n != len) {
    LittleFS.remove(tmp.c_str());
    return false;
  }
  LittleFS.remove(path.c_str());
  return LittleFS.rename(tmp.c_str(), path.c_str());
}

bool fileRead(const std::string& path, std::string& out) {
  fsInit();
  if (!fsOk) return false;
  File f = LittleFS.open(path.c_str(), "r");
  if (!f) return false;
  out.resize(f.size());
  size_t n = f.read((uint8_t*)&out[0], out.size());
  f.close();
  out.resize(n);
  return true;
}

RTC_NOINIT_ATTR static char crumbs[2][40];
RTC_NOINIT_ATTR static uint32_t crumbMagic;
RTC_NOINIT_ATTR static uint32_t crashBoots;
static char prevCrumbs[96] = "";
static char prev[2][40] = {"", ""};
static bool crashed = false;

void crumbInit() {
  esp_reset_reason_t rr = esp_reset_reason();
  crashed = rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT || rr == ESP_RST_WDT;
  if (crumbMagic == 0xDEC0C0DE) {
    crumbs[0][39] = crumbs[1][39] = 0;
    memcpy(prev, crumbs, sizeof prev);
    snprintf(prevCrumbs, sizeof prevCrumbs, "%s | net: %s", crumbs[0], crumbs[1]);
    crashBoots = crashed ? crashBoots + 1 : 0;
  } else {
    crashBoots = 0;
  }
  crumbMagic = 0xDEC0C0DE;
  crumb(0, "boot");
  crumb(1, "idle");
}
void crumb(int slot, const char* what) {
  if (slot < 0 || slot > 1) return;
  strncpy(crumbs[slot], what, 39);
  crumbs[slot][39] = 0;
}
const char* lastCrumbs() { return prevCrumbs; }
const char* lastCrumb(int slot) { return slot == 0 || slot == 1 ? prev[slot] : ""; }
bool lastBootCrashed() { return crashed; }
int crashStreak() { return (int)crashBoots; }
void bootStable() { crashBoots = 0; }

static File streamFile;
static std::string streamPath;

bool streamBegin(const std::string& path) {
  fsInit();
  if (!fsOk) return false;
  if (streamFile) streamEnd(false);
  streamPath = path;
  streamFile = LittleFS.open((path + ".tmp").c_str(), "w");
  return (bool)streamFile;
}

bool streamWrite(const void* data, size_t len) {
  return streamFile && streamFile.write((const uint8_t*)data, len) == len;
}

bool streamEnd(bool commit) {
  if (!streamFile) return false;
  streamFile.close();
  std::string tmp = streamPath + ".tmp";
  if (!commit) {
    LittleFS.remove(tmp.c_str());
    return false;
  }
  LittleFS.remove(streamPath.c_str());
  return LittleFS.rename(tmp.c_str(), streamPath.c_str());
}

void fileRemove(const std::string& path) {
  fsInit();
  if (fsOk) LittleFS.remove(path.c_str());
}

void listDir(const std::string& dir, std::vector<std::string>& names) {
  fsInit();
  if (!fsOk) return;
  File d = LittleFS.open(dir.c_str());
  if (!d || !d.isDirectory()) return;
  for (File f = d.openNextFile(); f; f = d.openNextFile()) {
    std::string n = f.name();
    size_t slash = n.rfind('/');
    if (slash != std::string::npos) n = n.substr(slash + 1);
    names.push_back(n);
  }
}

void* memRealloc(void* p, size_t n) {
  void* r = heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return r ? r : realloc(p, n);
}
void memFree(void* p) { heap_caps_free(p); }

uint32_t millis() { return ::millis(); }
void log(const char* msg) { Serial.println(msg); }

// ---------------------------------------------------------------- network worker
static std::deque<NetReq> inQ;
static std::deque<NetRes> outQ;
static std::mutex mtx;
static TaskHandle_t worker = nullptr;

static void finish(int id, int status, std::string&& body) {
  std::lock_guard<std::mutex> g(mtx);
  outQ.push_back(NetRes{id, status, std::move(body)});
}

static SemaphoreHandle_t tlsSem = nullptr;
void tlsBegin() {
  static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
  portENTER_CRITICAL(&mux);
  if (!tlsSem) tlsSem = xSemaphoreCreateMutex();
  portEXIT_CRITICAL(&mux);
  xSemaphoreTake(tlsSem, portMAX_DELAY);
}
void tlsEnd() {
  if (tlsSem) xSemaphoreGive(tlsSem);
}

// Collects a response body (big strings land in PSRAM) and refuses to grow past `cap`.
struct BodySink : public Stream {
  std::string body;
  size_t cap;
  bool over = false;
  explicit BodySink(size_t c) : cap(c) {}
  size_t write(uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t* d, size_t n) override {
    if (body.size() + n > cap) {
      over = true;
      return 0;
    }
    body.append((const char*)d, n);
    return n;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
};

// HTTPS needs ~40 KB of internal RAM for the TLS session; starting one without it can take WiFi down.
static bool enoughForTls() { return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) > 36 * 1024; }

static void doHttp(NetReq& r) {
  if (WiFi.status() != WL_CONNECTED) return finish(r.id, -1, "offline");
  bool tls = r.url.rfind("https://", 0) == 0;
  if (tls && !enoughForTls()) return finish(r.id, -1, "device busy (low memory), try later");
  WiFiClientSecure sec;
  WiFiClient plain;
  if (tls) sec.setInsecure();
  HTTPClient http;
  http.setTimeout(12000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setUserAgent("Deck/1 (ESP32)");
  bool ok = tls ? http.begin(sec, r.url.c_str()) : http.begin(plain, r.url.c_str());
  if (!ok) return finish(r.id, -1, "bad url");
  for (auto& h : r.headers) http.addHeader(h.first.c_str(), h.second.c_str());
  int code = r.method == "POST" ? http.POST((uint8_t*)r.body.data(), r.body.size()) : http.GET();
  if (code <= 0) {
    std::string e = HTTPClient::errorToString(code).c_str();
    http.end();
    return finish(r.id, -1, std::move(e));
  }
  // read with a hard cap (the server may not say how big the answer is); writeToStream also undoes chunking
  const size_t CAP = 256 * 1024;
  int len = http.getSize();
  if (len > (int)CAP) {
    http.end();
    return finish(r.id, -1, "response too large (max 256 KB)");
  }
  BodySink sink(CAP);
  if (len > 0) sink.body.reserve(len);
  int got = http.writeToStream(&sink);
  http.end();
  if (sink.over) return finish(r.id, -1, "response too large (max 256 KB)");
  if (got < 0 && sink.body.empty()) return finish(r.id, -1, HTTPClient::errorToString(got).c_str());
  std::string body = std::move(sink.body);
  finish(r.id, code, std::move(body));
}

// ---- IMAP: unseen count + newest unseen sender/subject
static bool readLine(WiFiClientSecure& c, std::string& line, uint32_t timeoutMs = 8000) {
  line.clear();
  uint32_t t0 = ::millis();
  while (::millis() - t0 < timeoutMs) {
    while (c.available()) {
      char ch = c.read();
      if (ch == '\n') return true;
      if (ch != '\r') line += ch;
      if (line.size() > 4096) return true;
    }
    if (!c.connected()) return !line.empty();
    delay(5);
  }
  return false;
}

// reads until the tagged response; collects untagged lines. Returns true on "OK".
static bool cmd(WiFiClientSecure& c, const char* tag, const std::string& command, std::vector<std::string>* lines,
                std::string& err) {
  c.print(tag);
  c.print(' ');
  c.print(command.c_str());
  c.print("\r\n");
  std::string line;
  std::string tagSp = std::string(tag) + " ";
  while (readLine(c, line)) {
    if (line.rfind(tagSp, 0) == 0) {
      bool ok = line.compare(tagSp.size(), 2, "OK") == 0;
      if (!ok) err = line.substr(tagSp.size());
      return ok;
    }
    if (lines) lines->push_back(line);
  }
  err = "timeout";
  return false;
}

static std::string quote(const std::string& s) {
  std::string o = "\"";
  for (char ch : s) {
    if (ch == '"' || ch == '\\') o += '\\';
    o += ch;
  }
  return o + "\"";
}

static int b64v(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

// decodes RFC 2047 encoded words (UTF-8 assumed for the bytes)
static std::string mimeDecode(const std::string& s) {
  std::string out;
  size_t i = 0;
  while (i < s.size()) {
    size_t a = s.find("=?", i);
    if (a == std::string::npos) {
      out += s.substr(i);
      break;
    }
    size_t q1 = s.find('?', a + 2), q2 = q1 == std::string::npos ? q1 : s.find('?', q1 + 1),
           e = q2 == std::string::npos ? q2 : s.find("?=", q2 + 1);
    if (e == std::string::npos) {
      out += s.substr(i);
      break;
    }
    std::string between = s.substr(i, a - i);
    bool onlySpace = between.find_first_not_of(" \t") == std::string::npos;
    if (!(onlySpace && !out.empty())) out += between;
    char enc = toupper(s[q1 + 1]);
    std::string text = s.substr(q2 + 1, e - q2 - 1);
    if (enc == 'B') {
      int val = 0, bits = -8;
      for (char ch : text) {
        int v = b64v(ch);
        if (v < 0) continue;
        val = (val << 6) | v;
        bits += 6;
        if (bits >= 0) {
          out += (char)((val >> bits) & 0xFF);
          bits -= 8;
        }
      }
    } else {
      for (size_t k = 0; k < text.size(); k++) {
        if (text[k] == '_') out += ' ';
        else if (text[k] == '=' && k + 2 < text.size()) {
          out += (char)strtol(text.substr(k + 1, 2).c_str(), nullptr, 16);
          k += 2;
        } else out += text[k];
      }
    }
    i = e + 2;
  }
  return out;
}

static std::string jsonStr(const std::string& s) {
  std::string o = "\"";
  for (unsigned char ch : s) {
    if (ch == '"' || ch == '\\') {
      o += '\\';
      o += (char)ch;
    } else if (ch < 0x20) o += ' ';
    else o += (char)ch;
  }
  return o + "\"";
}

static void doImap(NetReq& r) {
  if (WiFi.status() != WL_CONNECTED) return finish(r.id, -1, "offline");
  WiFiClientSecure c;
  c.setInsecure();
  c.setTimeout(10);
  if (!c.connect(r.host.c_str(), r.port)) return finish(r.id, -1, "can't connect to " + r.host);
  std::string line, err;
  readLine(c, line);  // greeting
  if (!cmd(c, "a1", "LOGIN " + quote(r.user) + " " + quote(r.pass), nullptr, err)) {
    c.stop();
    return finish(r.id, -1, "login failed: " + err);
  }
  std::vector<std::string> lines;
  if (!cmd(c, "a2", "EXAMINE " + quote(r.mailbox), nullptr, err) || !cmd(c, "a3", "SEARCH UNSEEN", &lines, err)) {
    c.stop();
    return finish(r.id, -1, std::string(err));
  }
  std::vector<std::string> ids;
  for (auto& l : lines)
    if (l.rfind("* SEARCH", 0) == 0) {
      size_t p = 8;
      while (p < l.size()) {
        while (p < l.size() && l[p] == ' ') p++;
        size_t q = l.find(' ', p);
        if (q == std::string::npos) q = l.size();
        if (q > p) ids.push_back(l.substr(p, q - p));
        p = q;
      }
    }
  std::string from, subject;
  if (!ids.empty()) {
    lines.clear();
    cmd(c, "a4", "FETCH " + ids.back() + " (BODY.PEEK[HEADER.FIELDS (FROM SUBJECT)])", &lines, err);
    std::string* last = nullptr;
    for (auto& l : lines) {
      if (!l.empty() && (l[0] == ' ' || l[0] == '\t') && last) {
        *last += l.substr(1);
        continue;
      }
      if (strncasecmp(l.c_str(), "From:", 5) == 0) {
        from = l.substr(5);
        last = &from;
      } else if (strncasecmp(l.c_str(), "Subject:", 8) == 0) {
        subject = l.substr(8);
        last = &subject;
      } else last = nullptr;
    }
    from = mimeDecode(from);
    subject = mimeDecode(subject);
    // "Name <mail@x>" -> Name
    size_t lt = from.find('<');
    if (lt != std::string::npos && lt > 0) from = from.substr(0, lt);
    auto trim = [](std::string s) {
      size_t a = s.find_first_not_of(" \t\""), b = s.find_last_not_of(" \t\"");
      return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    };
    from = trim(from);
    subject = trim(subject);
  }
  cmd(c, "a5", "LOGOUT", nullptr, err);
  c.stop();
  std::string json = "{\"unseen\":" + std::to_string(ids.size()) + ",\"from\":" + jsonStr(from) +
                     ",\"subject\":" + jsonStr(subject) + "}";
  finish(r.id, 1, std::move(json));
}

static void workerTask(void*) {
  for (;;) {
    NetReq r;
    bool have = false;
    {
      std::lock_guard<std::mutex> g(mtx);
      if (!inQ.empty()) {
        r = std::move(inQ.front());
        inQ.pop_front();
        have = true;
      }
    }
    if (!have) {
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    {
      char c[40];
      const char* u = r.url.c_str();
      const char* h = strstr(u, "://");
      snprintf(c, sizeof c, "%s %s %s", r.kind == NET_IMAP ? "imap" : "http", r.owner.c_str(), h ? h + 3 : u);
      crumb(1, c);
    }
    tlsBegin();
    if (r.kind == NET_IMAP) {
      if (!enoughForTls()) finish(r.id, -1, "device busy (low memory), try later");
      else doImap(r);
    } else {
      doHttp(r);
    }
    tlsEnd();
    crumb(1, "idle");
    vTaskDelay(pdMS_TO_TICKS(10));  // breathe between requests
  }
}

void netSubmit(NetReq&& r) {
  if (!worker) xTaskCreatePinnedToCore(workerTask, "widgetnet", 16384, nullptr, 1, &worker, 0);
  std::lock_guard<std::mutex> g(mtx);
  // a widget firing faster than the network answers would otherwise pile up requests without end
  if (inQ.size() >= 12) {
    outQ.push_back(NetRes{r.id, -1, "too many requests at once"});
    return;
  }
  inQ.push_back(std::move(r));
}

bool netPoll(NetRes& out) {
  std::lock_guard<std::mutex> g(mtx);
  if (outQ.empty()) return false;
  out = std::move(outQ.front());
  outQ.pop_front();
  return true;
}

}  // namespace plat
#endif
