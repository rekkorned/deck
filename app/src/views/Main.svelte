<script lang="ts">
  import { onDestroy } from "svelte";
  import { isEnabled, enable, disable } from "@tauri-apps/plugin-autostart";
  import { api, APPS, compareVersions, type AppId } from "../lib/api";
  import { store } from "../lib/store.svelte";
  import { DeckUsb } from "../lib/serial";
  import { localTimeZone } from "../lib/tz";
    import Icon from "../components/Icon.svelte";
  import Toggle from "../components/Toggle.svelte";
  import Segmented from "../components/Segmented.svelte";
  import Spinner from "../components/Spinner.svelte";
  import AppIcon from "../components/AppIcon.svelte";
  import LocationPicker from "../components/LocationPicker.svelte";
  import Apps from "./Apps.svelte";
  import WifiSetup from "../components/WifiSetup.svelte";

  let { onreset }: { onreset: (reinstall?: boolean) => void } = $props();

  type Page = "home" | "apps" | "display" | "location" | "device";
  let page = $state<Page>("home");
  const NAV: { id: Page; label: string; icon: string }[] = [
    { id: "home", label: "Overview", icon: "home" },
    { id: "apps", label: "Apps", icon: "apps" },
    { id: "display", label: "Display", icon: "sun" },
    { id: "location", label: "Location & Time", icon: "pin" },
    { id: "device", label: "Device", icon: "chip" },
  ];

  let cfg = $derived(store.config!);
  let st = $derived(store.status);

  // keep the device's time zone in sync with Windows
  $effect(() => {
    const tz = localTimeZone();
    if (cfg && (cfg.tzPosix !== tz.posix || cfg.tzName !== tz.name)) {
      store.update((c) => {
        c.tzName = tz.name;
        c.tzPosix = tz.posix;
      });
    }
  });

  // ---------------------------------------------------------------- apps page
  let allIds = $derived<AppId[]>([...APPS.map((a) => a.id), ...store.widgets.map((w) => ("w:" + w.id) as AppId)]);
  let order = $derived<AppId[]>([
    ...cfg.apps.filter((id) => allIds.includes(id)),
    ...allIds.filter((id) => !cfg.apps.includes(id)),
  ]);
  function appMeta(id: string) {
    const b = APPS.find((x) => x.id === id);
    if (b) return { name: b.name, desc: b.desc };
    const w = store.widgets.find((x) => "w:" + x.id === id);
    return { name: w?.name ?? id, desc: w?.description || "Widget" };
  }
  let dragId = $state<AppId | null>(null);
  let overId = $state<AppId | null>(null);

  function setEnabled(id: AppId, on: boolean) {
    store.update((c) => {
      if (on && !c.apps.includes(id)) {
        // insert respecting current visual order
        const vis = order.filter((x) => x === id || c.apps.includes(x));
        c.apps = vis;
      } else if (!on) {
        c.apps = c.apps.filter((x) => x !== id);
      }
    });
  }

  function drop(target: AppId) {
    if (!dragId || dragId === target) return;
    const list = order.filter((x) => x !== dragId);
    list.splice(list.indexOf(target), 0, dragId);
    const enabled = new Set(cfg.apps);
    store.update((c) => (c.apps = list.filter((x) => enabled.has(x))));
    dragId = overId = null;
  }

  // ---------------------------------------------------------------- device page
  let updateAvailable = $derived(!!st.fw && !!store.bundledFw && compareVersions(st.fw, store.bundledFw) < 0);
  let otaBusy = $state(false);
  let otaErr = $state("");
  let otaDone = $state(false);
  async function runOta() {
    otaBusy = true;
    otaErr = "";
    otaDone = false;
    store.otaPct = 0;
    try {
      await api.ota();
      otaDone = true;
    } catch (e: any) {
      otaErr = String(e);
    }
    otaBusy = false;
    store.otaPct = null;
  }

  let wifiUsb = $state<DeckUsb | null>(null);
  let wifiState = $state<"idle" | "waiting" | "ready" | "done">("idle");
  let wifiTimer: ReturnType<typeof setInterval> | undefined;
  async function changeWifi() {
    wifiState = "waiting";
    clearInterval(wifiTimer);
    wifiTimer = setInterval(async () => {
      const p = (await api.listPorts()).find((x) => x.likelyDeck);
      if (!p) return;
      clearInterval(wifiTimer);
      const u = new DeckUsb(p.path);
      try {
        await u.open();
        if (await u.probe(3)) {
          wifiUsb = u;
          wifiState = "ready";
          return;
        }
        await u.close();
      } catch {}
      changeWifi();
    }, 900);
  }
  async function wifiChanged(r: { ip: string; mac: string; ssid: string }) {
    store.update((c) => {
      c.device = { ...(c.device ?? { fw: "", mac: "", ip: "", ssid: "" }), ip: r.ip, ssid: r.ssid, mac: r.mac || c.device?.mac || "" };
    }, true);
    await wifiUsb?.close();
    wifiUsb = null;
    wifiState = "done";
  }
  function cancelWifi() {
    clearInterval(wifiTimer);
    wifiUsb?.close();
    wifiUsb = null;
    wifiState = "idle";
  }
  onDestroy(cancelWifi);

  let autostart = $state(false);
  isEnabled()
    .then((v) => (autostart = v))
    .catch(() => {});
  function setAutostart(v: boolean) {
    (v ? enable() : disable()).catch(() => {});
  }

  let confirmRemove = $state(false);
  function removeDevice() {
    store.update((c) => {
      c.device = null;
      c.onboarded = false;
    }, true);
    onreset();
  }

  function fmt(ms: number) {
    const s = Math.floor(ms / 1000);
    return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")}`;
  }
  let np = $derived(store.media?.np);
</script>

<div class="main">
  <aside data-tauri-drag-region>
    <div class="brand" data-tauri-drag-region>deck<span></span></div>
    <div class="devcard">
      <span class="dot" class:on={st.connected}></span>
      <div>
        <div class="dn">Deck</div>
        <div class="ds">{st.connected ? "Connected" : "Searching…"}</div>
      </div>
    </div>
    <nav>
      {#each NAV as n}
        <button class:active={page === n.id} onclick={() => (page = n.id)}>
          <Icon name={n.icon} size={17} />
          {n.label}
          {#if n.id === "device" && (updateAvailable || store.upd?.available)}<span class="badge">1</span>{/if}
        </button>
      {/each}
    </nav>
    <div class="ver faint">Deck {store.appVersion}</div>
  </aside>

  <main>
    {#key page}
      <div class="page">
        {#if page === "home"}
          <header class="enter">
            <h2>Overview</h2>
            <p class="muted">
              {#if st.connected}Deck is connected at {st.ip}.{:else}Looking for Deck on your network… Make sure it's on and on the same WiFi as this computer.{/if}
            </p>
          </header>
          <div class="cards enter-2" style="margin-top:0">
            <div class="card np">
              <div class="art" style={store.media?.art ? `background-image:url(data:image/png;base64,${store.media.art})` : ""}>
                {#if !store.media?.art}<Icon name="music" size={22} color="var(--text-3)" />{/if}
              </div>
              <div class="npinfo">
                <div class="label0">Now Playing{np?.source ? " · " + np.source : ""}</div>
                {#if np?.valid}
                  <div class="t">{np.title}</div>
                  <div class="a muted">{np.artist}</div>
                  <div class="ctl">
                    <button onclick={() => api.mediaControl("prev")}><Icon name="prev" size={16} /></button>
                    <button class="pp" onclick={() => api.mediaControl("playpause")}><Icon name={np.playing ? "pause" : "play"} size={18} /></button>
                    <button onclick={() => api.mediaControl("next")}><Icon name="next" size={16} /></button>
                    <span class="faint time">{fmt(np.posMs)} / {fmt(np.durMs)}</span>
                  </div>
                {:else}
                  <div class="t muted">Nothing playing</div>
                  <div class="a faint">Play something in Spotify or your browser.</div>
                {/if}
              </div>
            </div>
            <div class="card pc">
              <div class="label0">Computer</div>
              {#each [{ k: "CPU", v: store.stats?.cpu ?? 0, c: "var(--blue)" }, { k: "GPU", v: store.stats?.gpu ?? 0, c: "var(--green)" }, { k: "RAM", v: store.stats?.ram ?? 0, c: "var(--accent)" }] as m}
                <div class="meter">
                  <span class="mk">{m.k}</span>
                  <span class="bar"><i style="width:{m.v}%;background:{m.c}"></i></span>
                  <span class="mv">{Math.round(m.v)}%</span>
                </div>
              {/each}
            </div>
          </div>
        {:else if page === "apps"}
          <Apps />
        {:else if page === "display"}
          <header class="enter"><h2>Display</h2><p class="muted">Changes apply to Deck instantly.</p></header>
          <div class="group enter-2">
            <div class="row">
              <Icon name="sun" size={18} color="var(--text-2)" />
              <div class="grow"><div class="title">Brightness</div></div>
              <input
                class="slider"
                type="range"
                min="10"
                max="255"
                value={cfg.brightness}
                style="--p:{((cfg.brightness - 10) / 245) * 100}%"
                oninput={(e) => store.update((c) => (c.brightness = +(e.target as HTMLInputElement).value))}
              />
            </div>
            <div class="row">
              <Icon name="rotate" size={18} color="var(--text-2)" />
              <div class="grow"><div class="title">Orientation</div><div class="sub">If your Deck is mounted with the buttons on the other side.</div></div>
              <Segmented
                value={cfg.rotation}
                options={[
                  { value: 1, label: "Standard" },
                  { value: 3, label: "Flipped" },
                ]}
                onchange={(v) => store.update((c) => (c.rotation = v), true)}
              />
            </div>
          </div>
          <div class="label sp enter-3">Clock</div>
          <div class="group enter-3">
            <div class="row">
              <div class="grow"><div class="title">24‑hour time</div></div>
              <Toggle checked={cfg.clock24} onchange={(v) => store.update((c) => (c.clock24 = v), true)} />
            </div>
            <div class="row">
              <div class="grow"><div class="title">Show seconds</div><div class="sub">A subtle progress line under the time.</div></div>
              <Toggle checked={cfg.seconds} onchange={(v) => store.update((c) => (c.seconds = v), true)} />
            </div>
          </div>
        {:else if page === "location"}
          <header class="enter"><h2>Location &amp; Time</h2><p class="muted">Deck shows the weather for this place.</p></header>
          <div class="card pad enter-2">
            <LocationPicker value={cfg.location} onchange={(l) => store.update((c) => (c.location = l), true)} />
          </div>
          <div class="label sp enter-3">Time</div>
          <div class="group enter-3">
            <div class="row">
              <Icon name="clock" size={18} color="var(--text-2)" />
              <div class="grow"><div class="title">Time zone</div><div class="sub">Follows Windows automatically.</div></div>
              <span class="muted">{cfg.tzName || "—"}</span>
            </div>
          </div>
        {:else if page === "device"}
          <header class="enter"><h2>Device</h2></header>

          <div class="card upd enter-2 swu">
            {#if store.updateStage}
              <div class="uicon"><Spinner size={20} /></div>
              <div class="grow">
                <div class="title">{store.updateStage}</div>
                <div class="pbar"><i style="width:{store.updatePct}%"></i></div>
              </div>
            {:else if store.updateReady}
              <div class="uicon ok"><Icon name="check" size={20} /></div>
              <div class="grow"><div class="title">Update downloaded</div><div class="sub">Restart the app to use version {store.upd?.latest}.</div></div>
              <button class="btn primary" onclick={() => api.updateReload()}>Restart Now</button>
            {:else if store.upd?.available}
              <div class="uicon acc"><Icon name="refresh" size={20} /></div>
              <div class="grow">
                <div class="title">Deck {store.upd.latest} is available</div>
                <div class="sub">
                  {store.updateErr ||
                    (store.upd.needsInstaller
                      ? "A bigger update — Deck installs it and reopens by itself."
                      : "New app and firmware features. Downloads in a few seconds.")}
                </div>
              </div>
              <button class="btn primary" onclick={() => store.applyUpdate()}>{store.upd.needsInstaller ? "Update" : "Download"}</button>
            {:else}
              <div class="uicon ok"><Icon name="check-circle" size={20} /></div>
              <div class="grow">
                <div class="title">Deck app {store.appVersion}</div>
                <div class="sub">{store.updateErr || (store.checking ? "Checking for updates…" : "You're up to date.")}</div>
              </div>
              <button class="btn" onclick={() => store.checkUpdate()} disabled={store.checking}>Check</button>
            {/if}
          </div>

          <div class="card upd enter-2">
            {#if otaBusy}
              <div class="uicon"><Spinner size={20} /></div>
              <div class="grow">
                <div class="title">Updating over WiFi… {store.otaPct ?? 0}%</div>
                <div class="pbar"><i style="width:{store.otaPct ?? 0}%"></i></div>
              </div>
            {:else if otaDone}
              <div class="uicon ok"><Icon name="check" size={20} /></div>
              <div class="grow"><div class="title">Done</div><div class="sub">Deck is restarting with the new version.</div></div>
            {:else if updateAvailable}
              <div class="uicon acc"><Icon name="bolt" size={20} /></div>
              <div class="grow">
                <div class="title">Deck firmware {store.bundledFw} is available</div>
                <div class="sub">{otaErr ? otaErr : `Your Deck runs ${st.fw}. The update installs over WiFi.`}</div>
              </div>
              <button class="btn primary" onclick={runOta} disabled={!st.connected}>Update</button>
            {:else}
              <div class="uicon ok"><Icon name="check-circle" size={20} /></div>
              <div class="grow"><div class="title">Firmware is up to date</div><div class="sub">Version {st.fw || cfg.device?.fw || "—"}</div></div>
            {/if}
          </div>

          <div class="label sp enter-3">Network</div>
          <div class="group enter-3">
            <div class="row"><div class="grow title">WiFi</div><span class="muted">{cfg.device?.ssid || "—"}</span></div>
            <div class="row"><div class="grow title">IP address</div><span class="muted">{st.ip || cfg.device?.ip || "—"}</span></div>
            <div class="row"><div class="grow title">MAC address</div><span class="muted mono">{st.mac || cfg.device?.mac || "—"}</span></div>
            <div class="row col">
              {#if wifiState === "idle" || wifiState === "done"}
                <div class="grow">
                  <div class="title">Change WiFi network</div>
                  <div class="sub">{wifiState === "done" ? "Done — Deck is on the new network." : "Requires connecting Deck over USB."}</div>
                </div>
                <button class="btn" onclick={changeWifi}>Change</button>
              {:else if wifiState === "waiting"}
                <div class="grow"><div class="title">Connect Deck over USB‑C</div><div class="sub">Waiting for your device…</div></div>
                <Spinner size={16} />
                <button class="btn ghost" onclick={cancelWifi}>Cancel</button>
              {:else if wifiUsb}
                <div class="full">
                  <WifiSetup usb={wifiUsb} onconnected={wifiChanged} />
                  <button class="btn ghost" onclick={cancelWifi}>Cancel</button>
                </div>
              {/if}
            </div>
          </div>

          <div class="label sp enter-4">General</div>
          <div class="group enter-4">
            <div class="row">
              <div class="grow"><div class="title">Open at Windows startup</div><div class="sub">Deck runs quietly in the system tray.</div></div>
              <Toggle bind:checked={autostart} onchange={setAutostart} />
            </div>
            <div class="row">
              <div class="grow"><div class="title">Quit Deck</div><div class="sub">The display stops showing performance and music.</div></div>
              <button class="btn" onclick={() => api.quit()}>Quit</button>
            </div>
            <div class="row">
              <div class="grow"><div class="title">Reinstall over USB</div><div class="sub">Runs the full first-time setup again, including installing the firmware.</div></div>
              <button class="btn" onclick={() => onreset(true)}>Reinstall</button>
            </div>
            <div class="row">
              <div class="grow"><div class="title">Remove device</div><div class="sub">Forgets this Deck and starts setup again.</div></div>
              {#if confirmRemove}
                <button class="btn ghost" onclick={() => (confirmRemove = false)}>Keep</button>
                <button class="btn danger" onclick={removeDevice}>Remove Deck</button>
              {:else}
                <button class="btn danger" onclick={() => (confirmRemove = true)}>Remove</button>
              {/if}
            </div>
          </div>
        {/if}
      </div>
    {/key}
  </main>
</div>

<style>
  .main {
    display: grid;
    grid-template-columns: 232px 1fr;
    height: 100%;
  }
  aside {
    background: var(--side);
    border-right: 1px solid var(--line);
    padding: 22px 14px 16px;
    display: flex;
    flex-direction: column;
    gap: 18px;
  }
  .brand {
    font-size: 24px;
    font-weight: 750;
    letter-spacing: -0.04em;
    padding: 6px 10px 0;
    position: relative;
    width: fit-content;
  }
  .brand span {
    display: inline-block;
    width: 6px;
    height: 6px;
    border-radius: 50%;
    background: var(--accent);
    margin-left: 2px;
  }
  .devcard {
    display: flex;
    gap: 12px;
    align-items: center;
    padding: 12px;
    border-radius: 12px;
    background: var(--card);
  }
  .dot {
    width: 9px;
    height: 9px;
    border-radius: 50%;
    background: var(--text-3);
    margin-left: 4px;
  }
  .dot.on {
    background: var(--green);
    box-shadow: 0 0 0 4px rgba(48, 209, 88, 0.18);
  }
  .dn {
    font-weight: 600;
  }
  .ds {
    font-size: 12px;
    color: var(--text-2);
  }
  nav {
    display: flex;
    flex-direction: column;
    gap: 2px;
  }
  nav button {
    display: flex;
    align-items: center;
    gap: 11px;
    height: 36px;
    padding: 0 12px;
    border-radius: 9px;
    color: var(--text-2);
    font-weight: 500;
    text-align: left;
    transition:
      background 0.15s,
      color 0.15s;
  }
  nav button:hover {
    background: var(--card);
    color: var(--text);
  }
  nav button.active {
    background: var(--card-strong);
    color: var(--text);
  }
  .badge {
    margin-left: auto;
    background: var(--accent);
    color: #1a1000;
    font-size: 11px;
    font-weight: 700;
    border-radius: 9px;
    padding: 0 6px;
    line-height: 17px;
  }
  .ver {
    margin-top: auto;
    font-size: 12px;
    padding: 0 12px;
  }
  main {
    overflow-y: auto;
    padding: 52px 44px 40px;
  }
  .page {
    max-width: 680px;
    margin: 0 auto;
  }
  header {
    margin-bottom: 20px;
  }
  header p {
    margin-top: 4px;
  }
  .cards {
    display: grid;
    grid-template-columns: 1.4fr 1fr;
    gap: 14px;
    margin-top: 18px;
  }
  .label0 {
    font-size: 11.5px;
    font-weight: 600;
    text-transform: uppercase;
    letter-spacing: 0.05em;
    color: var(--text-3);
    margin-bottom: 6px;
  }
  .np {
    display: flex;
    gap: 14px;
    padding: 14px;
    align-items: center;
  }
  .art {
    width: 86px;
    height: 86px;
    border-radius: 10px;
    flex: none;
    background: rgba(255, 255, 255, 0.06) center/cover;
    display: grid;
    place-items: center;
  }
  .npinfo {
    min-width: 0;
    flex: 1;
  }
  .t {
    font-weight: 600;
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .a {
    font-size: 13px;
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .ctl {
    display: flex;
    align-items: center;
    gap: 4px;
    margin-top: 6px;
  }
  .ctl button {
    width: 30px;
    height: 30px;
    border-radius: 50%;
    display: grid;
    place-items: center;
    color: var(--text-2);
  }
  .ctl button:hover {
    background: var(--card-hover);
    color: var(--text);
  }
  .ctl .pp {
    color: var(--text);
  }
  .time {
    font-size: 12px;
    margin-left: auto;
    font-variant-numeric: tabular-nums;
  }
  .pc {
    padding: 14px 16px;
  }
  .meter {
    display: grid;
    grid-template-columns: 36px 1fr 38px;
    align-items: center;
    gap: 8px;
    height: 24px;
  }
  .mk {
    font-size: 12px;
    font-weight: 600;
    color: var(--text-2);
  }
  .bar {
    height: 6px;
    border-radius: 3px;
    background: rgba(255, 255, 255, 0.08);
    overflow: hidden;
  }
  .bar i {
    display: block;
    height: 100%;
    border-radius: 3px;
    transition: width 0.8s var(--ease);
  }
  .mv {
    font-size: 12px;
    text-align: right;
    font-variant-numeric: tabular-nums;
  }
  .label.sp {
    margin-top: 24px;
  }
  .pad {
    padding: 14px 16px;
  }
  .slider {
    -webkit-appearance: none;
    appearance: none;
    width: 240px;
    height: 6px;
    border-radius: 3px;
    background: linear-gradient(90deg, var(--accent) var(--p), rgba(255, 255, 255, 0.12) var(--p));
    outline: none;
  }
  .slider::-webkit-slider-thumb {
    -webkit-appearance: none;
    width: 22px;
    height: 22px;
    border-radius: 50%;
    background: #fff;
    box-shadow: 0 2px 8px rgba(0, 0, 0, 0.4);
    cursor: pointer;
  }
  .upd {
    display: flex;
    align-items: center;
    gap: 14px;
    padding: 16px;
  }
  .upd .grow {
    flex: 1;
  }
  .upd .title {
    font-weight: 600;
  }
  .upd .sub {
    font-size: 12.5px;
    color: var(--text-2);
  }
  .uicon {
    width: 40px;
    height: 40px;
    border-radius: 11px;
    display: grid;
    place-items: center;
    background: var(--card-strong);
    flex: none;
  }
  .uicon.ok {
    color: var(--green);
    background: rgba(48, 209, 88, 0.14);
  }
  .uicon.acc {
    color: var(--accent);
    background: rgba(255, 159, 10, 0.14);
  }
  .pbar {
    height: 6px;
    border-radius: 3px;
    background: rgba(255, 255, 255, 0.08);
    margin-top: 8px;
    overflow: hidden;
  }
  .pbar i {
    display: block;
    height: 100%;
    background: var(--accent);
    transition: width 0.3s var(--ease);
  }
  .row.col {
    flex-wrap: wrap;
  }
  .full {
    width: 100%;
    display: flex;
    flex-direction: column;
    gap: 8px;
    padding: 6px 0;
  }
  .swu {
    margin-bottom: 12px;
  }
  .mono {
    font-variant-numeric: tabular-nums;
    font-size: 13px;
  }
</style>
