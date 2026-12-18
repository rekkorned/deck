// IANA time zone -> POSIX TZ string for the ESP32 (newlib). Covers Europe and common zones;
// anything else falls back to the current fixed UTC offset.
const MAP: Record<string, string> = {
  "Europe/Bratislava": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Prague": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Vienna": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Berlin": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Warsaw": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Budapest": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Paris": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Rome": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Madrid": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Amsterdam": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Brussels": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Zurich": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Copenhagen": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Stockholm": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Oslo": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Ljubljana": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Zagreb": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/Belgrade": "CET-1CEST,M3.5.0,M10.5.0/3",
  "Europe/London": "GMT0BST,M3.5.0/1,M10.5.0",
  "Europe/Dublin": "IST-1GMT0,M10.5.0,M3.5.0/1",
  "Europe/Lisbon": "WET0WEST,M3.5.0/1,M10.5.0",
  "Europe/Helsinki": "EET-2EEST,M3.5.0/3,M10.5.0/4",
  "Europe/Kiev": "EET-2EEST,M3.5.0/3,M10.5.0/4",
  "Europe/Kyiv": "EET-2EEST,M3.5.0/3,M10.5.0/4",
  "Europe/Athens": "EET-2EEST,M3.5.0/3,M10.5.0/4",
  "Europe/Bucharest": "EET-2EEST,M3.5.0/3,M10.5.0/4",
  "Europe/Istanbul": "<+03>-3",
  "Europe/Moscow": "MSK-3",
  "America/New_York": "EST5EDT,M3.2.0,M11.1.0",
  "America/Chicago": "CST6CDT,M3.2.0,M11.1.0",
  "America/Denver": "MST7MDT,M3.2.0,M11.1.0",
  "America/Los_Angeles": "PST8PDT,M3.2.0,M11.1.0",
  "Asia/Tokyo": "JST-9",
  "Asia/Shanghai": "CST-8",
  "Australia/Sydney": "AEST-10AEDT,M10.1.0,M4.1.0/3",
};

export function localTimeZone(): { name: string; posix: string } {
  const name = Intl.DateTimeFormat().resolvedOptions().timeZone || "";
  if (MAP[name]) return { name, posix: MAP[name] };
  const off = -new Date().getTimezoneOffset(); // minutes east of UTC
  const h = Math.trunc(Math.abs(off) / 60);
  const m = Math.abs(off) % 60;
  const sign = off >= 0 ? "-" : "+"; // POSIX sign is inverted
  return { name, posix: `<UTC>${sign}${h}${m ? ":" + String(m).padStart(2, "0") : ""}` };
}
