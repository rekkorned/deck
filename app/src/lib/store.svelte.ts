import { listen } from "@tauri-apps/api/event";
import { api, type Config, type DeviceStatus, type NowPlaying, type Stats, type UpdateInfo, type WidgetInfo } from "./api";

class Store {
  config = $state<Config | null>(null);
  status = $state<DeviceStatus>({ connected: false, ip: "", fw: "", mac: "", app: "" });
  stats = $state<Stats | null>(null);
  media = $state<{ np: NowPlaying; art: string | null } | null>(null);
  bundledFw = $state("");
  shot = $state<string | null>(null); // base64 RGB565
  otaPct = $state<number | null>(null);
  appVersion = $state("");
  widgets = $state<WidgetInfo[]>([]);
  widgetError = $state("");
  upd = $state<UpdateInfo | null>(null);
  checking = $state(false);
  updateErr = $state("");
  updateStage = $state("");
  updatePct = $state(0);
  updateReady = $state(false);

  private saveTimer: ReturnType<typeof setTimeout> | null = null;

  async init() {
    this.config = await api.getConfig();
    this.status = await api.deviceStatus();
    this.bundledFw = await api.firmwareVersion();
    this.appVersion = await api.appVersion();
    await listen<{ pct: number; stage: string }>("update-progress", (e) => {
      this.updatePct = e.payload.pct;
      this.updateStage = e.payload.pct >= 100 ? "" : e.payload.stage;
    });
    this.checkUpdate(true);
    await listen("widgets-changed", () => this.refreshWidgets());
    await listen<string>("widget-error", (e) => (this.widgetError = e.payload));
    await this.refreshWidgets();
    await listen<DeviceStatus>("device-status", (e) => (this.status = e.payload));
    await listen<Stats>("pc-stats", (e) => (this.stats = e.payload));
    await listen<{ np: NowPlaying; art: string | null }>("pc-media", (e) => (this.media = e.payload));
    await listen<string>("device-shot", (e) => (this.shot = e.payload));
    await listen<number>("ota-progress", (e) => (this.otaPct = e.payload));
  }

  async refreshWidgets() {
    this.widgets = await api.widgets();
    this.config = await api.getConfig();
  }

  async checkUpdate(silent = false) {
    this.checking = true;
    this.updateErr = "";
    try {
      this.upd = await api.updateCheck();
    } catch (e) {
      if (!silent) this.updateErr = String(e);
    }
    this.checking = false;
  }

  async applyUpdate() {
    this.updateErr = "";
    this.updateStage = "Downloading";
    this.updatePct = 0;
    try {
      await api.updateApply();
      this.updateReady = true;
    } catch (e) {
      this.updateErr = "Download failed: " + String(e);
    }
    this.updateStage = "";
  }

  /** Mutate config, push to device right away, persist (debounced). */
  update(fn: (c: Config) => void, immediate = false) {
    if (!this.config) return;
    fn(this.config);
    const snap = $state.snapshot(this.config) as Config;
    if (this.saveTimer) clearTimeout(this.saveTimer);
    if (immediate) {
      api.saveConfig(snap);
    } else {
      this.saveTimer = setTimeout(() => api.saveConfig(snap), 120);
    }
  }
}

export const store = new Store();
