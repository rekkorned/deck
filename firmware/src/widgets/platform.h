#pragma once
// Services the widget runtime needs from the device. Implemented in platform_esp.cpp
// (LittleFS + WiFi) and in sim/platform_sim.cpp for desktop testing.
#include <stddef.h>
#include <stdint.h>
#include <string>
#include <utility>
#include <vector>

namespace plat {

bool fileWrite(const std::string& path, const std::string& data);
bool fileWrite(const std::string& path, const void* data, size_t len);
bool fileRead(const std::string& path, std::string& out);
void fileRemove(const std::string& path);
// Streaming write for big files, a chunk at a time so the device stays responsive.
// streamEnd(true) atomically replaces `path`; streamEnd(false) throws the partial file away.
// Breadcrumbs that survive a crash/reboot: what the device was last doing.
// Slot 0 = main loop, 1 = network task. crumbInit() (once, at boot) keeps the previous ones for lastCrumbs().
// One TLS (HTTPS/IMAPS) session at a time across the device: each needs ~40 KB of internal RAM.
void tlsBegin();
void tlsEnd();

void crumbInit();
void crumb(int slot, const char* what);
const char* lastCrumbs();
const char* lastCrumb(int slot);  // the previous boot's crumb in a slot
bool lastBootCrashed();           // the last reset was a crash or a watchdog
int crashStreak();                // crashes in a row without a calm minute in between
void bootStable();                // call once the device has run fine for a while

bool streamBegin(const std::string& path);
bool streamWrite(const void* data, size_t len);
bool streamEnd(bool commit);
void listDir(const std::string& dir, std::vector<std::string>& names);  // file names only

enum NetKind { NET_HTTP = 0, NET_IMAP = 1 };

struct NetReq {
  int id = 0;
  NetKind kind = NET_HTTP;
  std::string owner;  // widget id, for crash reports
  std::string method = "GET", url, body;
  std::vector<std::pair<std::string, std::string>> headers;
  // IMAP
  std::string host, user, pass, mailbox = "INBOX";
  int port = 993;
};

struct NetRes {
  int id = 0;
  int status = 0;    // HTTP status, or 1 = IMAP ok, negative = error
  std::string body;  // response body, IMAP result JSON, or error text
};

void netSubmit(NetReq&& r);
bool netPoll(NetRes& out);

void* memRealloc(void* p, size_t n);  // large allocations (PSRAM on device)
void memFree(void* p);

uint32_t millis();
void log(const char* msg);

}  // namespace plat
