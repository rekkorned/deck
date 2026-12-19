// Desktop stand-ins for the widget platform: in-memory files and canned network replies.
#include <stdio.h>
#include <stdlib.h>
#include <deque>
#include <map>
#include "widgets/platform.h"

namespace plat {
static std::map<std::string, std::string> files;
std::map<std::string, std::string> fakeHttp;  // url prefix -> body
std::string fakeImap = "{\"unseen\":3,\"from\":\"Jana Nováková\",\"subject\":\"Zajtrajšia porada o 10:00\"}";
static std::deque<NetRes> out;
uint32_t simMillis = 0;

bool fileWrite(const std::string& p, const std::string& d) { files[p] = d; return true; }
bool fileWrite(const std::string& p, const void* d, size_t n) { files[p] = std::string((const char*)d, n); return true; }
bool fileRead(const std::string& p, std::string& o) {
  auto it = files.find(p);
  if (it == files.end()) return false;
  o = it->second;
  return true;
}
void fileRemove(const std::string& p) { files.erase(p); }
void tlsBegin() {}
void tlsEnd() {}
void crumbInit() {}
void crumb(int, const char*) {}
const char* lastCrumbs() { return ""; }
std::string simCrumb[2];
bool simCrashed = false;
int simStreak = 0;
const char* lastCrumb(int s) { return simCrumb[s].c_str(); }
bool lastBootCrashed() { return simCrashed; }
int crashStreak() { return simStreak; }
void bootStable() { simStreak = 0; }
static std::string streamPath, streamBuf;
static bool streaming = false;
bool streamBegin(const std::string& p) { streamPath = p; streamBuf.clear(); streaming = true; return true; }
bool streamWrite(const void* d, size_t n) { if (!streaming) return false; streamBuf.append((const char*)d, n); return true; }
bool streamEnd(bool commit) { if (!streaming) return false; streaming = false; if (commit) files[streamPath] = streamBuf; return commit; }
void listDir(const std::string& dir, std::vector<std::string>& names) {
  for (auto& f : files)
    if (f.first.rfind(dir + "/", 0) == 0) names.push_back(f.first.substr(dir.size() + 1));
}
void netSubmit(NetReq&& r) {
  if (r.kind == NET_IMAP) {
    out.push_back({r.id, 1, fakeImap});
    return;
  }
  for (auto& f : fakeHttp)
    if (r.url.rfind(f.first, 0) == 0) {
      out.push_back({r.id, 200, f.second});
      return;
    }
  out.push_back({r.id, 404, "not found: " + r.url});
}
bool netPoll(NetRes& o) {
  if (out.empty()) return false;
  o = out.front();
  out.pop_front();
  return true;
}
void* memRealloc(void* p, size_t n) { return realloc(p, n); }
void memFree(void* p) { free(p); }
uint32_t millis() { return simMillis; }
void log(const char* m) { fprintf(stderr, "LOG %s\n", m); }
}  // namespace plat
