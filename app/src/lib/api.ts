import { invoke } from "@tauri-apps/api/core";

export type AppId = "clock" | "weather" | "stats" | "media" | "wallpaper" | `w:${string}`;

export interface DeviceRef {
  ip: string;
  mac: string;
  fw: string;
  ssid: string;
}
export interface Location {
  name: string;
  lat: number;
  lon: number;
}
export interface Config {
  onboarded: boolean;
  device: DeviceRef | null;
  apps: AppId[];
  rotation: number;
  brightness: number;
  clock24: boolean;
  seconds: boolean;
  location: Location | null;
  tzName: string;
  tzPosix: string;
  wallpaper: any | null;
}
export interface DeviceStatus {
  connected: boolean;
  ip: string;
  fw: string;
  mac: string;
  app: string;
}
export interface PortInfo {
  path: string;
  vid: number;
  pid: number;
  product: string;
  likelyDeck: boolean;
}
export interface Stats {
  cpu: number;
  gpu: number;
  ram: number;
  ghz: number;
  gpuTemp: number | null;
  ramUsed: number;
  ramTotal: number;
  gpuName: string;
}
export interface NowPlaying {
  valid: boolean;
  playing: boolean;
  title: string;
  artist: string;
  source: string;
  posMs: number;
  durMs: number;
}
export interface UpdateInfo {
  current: string;
  latest: string;
  firmware: string;
  notes: string;
  available: boolean;
  needsInstaller: boolean;
}
export interface WidgetSetting {
  key: string;
  label: string;
  type: "text" | "secret" | "select" | "number";
  options?: string[];
  default?: string | number;
}
export interface WidgetInfo {
  id: string;
  name: string;
  version: string;
  description: string;
  author: string;
  icon: string;
  color: string;
  settings: WidgetSetting[];
  config: Record<string, string>;
  onDevice: boolean;
  error: string;
}
export interface Found {
  ip: string;
  mac: string;
  fw: string;
  ssid: string;
}

export const api = {
  getConfig: () => invoke<Config>("get_config"),
  saveConfig: (config: Config) => invoke<void>("save_config", { config }),
  deviceStatus: () => invoke<DeviceStatus>("device_status"),
  mirror: (on: boolean) => invoke<void>("device_mirror", { on }),
  send: (msg: Record<string, unknown>) => invoke<void>("device_send", { msg }),
  discover: () => invoke<Found[]>("device_discover"),
  ota: () => invoke<void>("device_ota"),
  mediaControl: (action: string) => invoke<void>("media_control", { action }),
  firmwareImage: (kind: "full" | "app") => invoke<ArrayBuffer>("firmware_image", { kind }),
  firmwareVersion: () => invoke<string>("firmware_version"),
  windowEffects: () => invoke<boolean>("window_effects"),
  quit: () => invoke<void>("quit_app"),
  listPorts: () => invoke<PortInfo[]>("list_ports"),
  appVersion: () => invoke<string>("app_version"),
  updateCheck: () => invoke<UpdateInfo>("update_check"),
  updateApply: () => invoke<void>("update_apply"),
  updateReload: () => invoke<void>("update_reload"),
  widgets: () => invoke<WidgetInfo[]>("widgets_list"),
  widgetImport: (content: string) => invoke<string>("widget_import", { content }),
  widgetSource: (id: string) => invoke<string>("widget_source", { id }),
  widgetRemove: (id: string) => invoke<void>("widget_remove", { id }),
  widgetRetry: (id: string) => invoke<void>("widget_retry", { id }),
  widgetSetConfig: (id: string, values: Record<string, string>) => invoke<void>("widget_set_config", { id, values }),
  widgetExport: (id: string) => invoke<string>("widget_export", { id }),
  wallpaperUpload: (data: Uint8Array) => invoke<void>("wallpaper_upload", data),
  wallpaperMediaSave: (data: Uint8Array) => invoke<void>("wallpaper_media_save", data),
  wallpaperMediaLoad: () => invoke<ArrayBuffer>("wallpaper_media_load"),
  log: (line: string) => invoke<void>("append_log", { line }).catch(() => {}),
};

export const APPS: { id: "clock" | "weather" | "stats" | "media" | "wallpaper"; name: string; desc: string; color: string; glyph: string }[] = [
  { id: "clock", name: "Clock", desc: "A big clock with the date and weather at a glance.", color: "#FF9F0A", glyph: "clock" },
  { id: "weather", name: "Weather", desc: "Current conditions and the forecast for the next hours.", color: "#0A84FF", glyph: "weather" },
  { id: "stats", name: "PC Performance", desc: "Live CPU, GPU and memory usage.", color: "#30D158", glyph: "stats" },
  { id: "wallpaper", name: "Wallpaper", desc: "Your own picture, GIF or video loop with the time on top.", color: "#BF5AF2", glyph: "wallpaper" },
  { id: "media", name: "Now Playing", desc: "Track, album art and progress from Spotify and other players.", color: "#FF375F", glyph: "media" },
];

export function compareVersions(a: string, b: string): number {
  const pa = a.split(".").map((n) => parseInt(n) || 0);
  const pb = b.split(".").map((n) => parseInt(n) || 0);
  for (let i = 0; i < 3; i++) {
    if ((pa[i] ?? 0) !== (pb[i] ?? 0)) return (pa[i] ?? 0) - (pb[i] ?? 0);
  }
  return 0;
}

export const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));
