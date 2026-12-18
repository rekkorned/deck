<script lang="ts">
  import { onDestroy, untrack } from "svelte";
  import { enable as enableAutostart } from "@tauri-apps/plugin-autostart";
  import { api, APPS, compareVersions, sleep, type AppId, type Location, type PortInfo } from "../lib/api";
  import { DeckUsb } from "../lib/serial";
  import { flashDeck, rebootToApp, type FlashStage } from "../lib/flash";
  import { localTimeZone } from "../lib/tz";
  import { store } from "../lib/store.svelte";
  import DeviceScreen from "../components/DeviceScreen.svelte";
  import Icon from "../components/Icon.svelte";
  import Ring from "../components/Ring.svelte";
  import Spinner from "../components/Spinner.svelte";
  import Toggle from "../components/Toggle.svelte";
  import AppIcon from "../components/AppIcon.svelte";
  import WifiSetup from "../components/WifiSetup.svelte";
  import LocationPicker from "../components/LocationPicker.svelte";

  let { ondone, forceInstall = false }: { ondone: () => void; forceInstall?: boolean } = $props();

  type Step = "welcome" | "connect" | "install" | "wifi" | "setup" | "done";
  const ORDER: Step[] = ["welcome", "connect", "install", "wifi", "setup", "done"];
  // read once on purpose: the flag only decides where setup starts
  const startForced = untrack(() => forceInstall);
  let step = $state<Step>(startForced ? "connect" : "welcome");
  if (startForced) setTimeout(() => startPolling(), 0);

  let port = $state<PortInfo | null>(null);
  let usb = $state.raw<DeckUsb | null>(null);
  let usbReady = $state(false);
  let connectMsg = $state("");
  let connectErr = $state("");
  let existing = $state<{ fw: string; ssid: string; connected: boolean } | null>(null);

  let flashStage = $state<FlashStage | null>(null);
  let flashPct = $state(0);
  let flashErr = $state("");
  let isUpdate = $state(false);
  let flashLog = $state<string[]>([]);
  let showLog = $state(false);
  function logLine(l: string) {
    if (!l) return;
    flashLog.push(l);
    if (flashLog.length > 400) flashLog.splice(0, flashLog.length - 400);
    api.log(l);
  }

  let location = $state<Location | null>(null);
  let apps = $state<Record<string, boolean>>({ clock: true, weather: true, stats: true, media: true });
  let autostart = $state(true);
  let picker: LocationPicker | undefined = $state();
  let device = { ip: "", mac: "", ssid: "", fw: "" };

  let pollTimer: ReturnType<typeof setInterval> | undefined;
  onDestroy(() => {
    clearInterval(pollTimer);
    usb?.close();
  });

  function go(s: Step) {
    step = s;
    if (s === "connect") startPolling();
    if (s === "setup") setTimeout(() => !location && picker?.autodetect(), 200);
  }

  // ---------------------------------------------------------------- connect
  function startPolling() {
    connectErr = "";
    connectMsg = "";
    port = null;
    clearInterval(pollTimer);
    let busy = false;
    pollTimer = setInterval(async () => {
      if (busy || step !== "connect") return;
      const ports = await api.listPorts();
      const p = ports.find((x) => x.likelyDeck);
      if (!p) {
        port = null;
        return;
      }
      busy = true;
      clearInterval(pollTimer);
      port = p;
      await examine(p);
      busy = false;
    }, 800);
  }

  async function examine(p: PortInfo) {
    connectMsg = "Checking what's running on the board…";
    usb = new DeckUsb(p.path);
    try {
      await usb.open();
    } catch (e) {
      connectErr = "Port " + p.path + " is in use by another program (like ESPHome or Arduino). Close it and try again.";
      usb = null;
      return;
    }
    const info = await usb.probe(3);
    if (info?.fw) {
      device.mac = info.mac;
      device.fw = info.fw;
      existing = { fw: info.fw, ssid: info.ssid, connected: info.connected };
      if (forceInstall || (store.bundledFw && compareVersions(info.fw, store.bundledFw) < 0)) {
        await usb.close();
        isUpdate = true;
        connectMsg = "";
        go("install");
        return;
      }
      usbReady = true;
      connectMsg = "";
      if (info.connected) {
        device.ip = info.ip;
        device.ssid = info.ssid;
      }
      go("wifi");
    } else {
      await usb.close();
      usb = null;
      connectMsg = "";
      go("install");
    }
  }

  // ---------------------------------------------------------------- install
  async function install() {
    if (!port) return;
    flashErr = "";
    flashStage = "connect";
    flashPct = 0;
    flashLog = [];
    try {
      // If Deck firmware is running, ask it to reboot into download mode itself –
      // no BOOT/RST buttons and no reliance on the USB reset lines.
      let inBoot = false;
      if (existing) {
        const u = new DeckUsb(port.path);
        try {
          await u.open();
          await u.request({ cmd: "bootloader" }, 1500).catch(() => {});
          inBoot = true;
          logLine("Deck firmware rebooted into download mode.");
        } catch {}
        await u.close().catch(() => {});
        await sleep(1800);
        const p = (await api.listPorts()).find((x) => x.likelyDeck);
        if (p) port = p;
      }
      await flashDeck(
        $state.snapshot(port) as PortInfo,
        (s, p) => {
          flashStage = s;
          flashPct = p;
        },
        logLine,
        inBoot,
      );
      // wait for the board to come back with Deck firmware
      flashStage = "restart";
      const until = Date.now() + 20000;
      while (Date.now() < until) {
        await sleep(900);
        const p = (await api.listPorts()).find((x) => x.likelyDeck);
        if (!p) continue;
        const u = new DeckUsb(p.path);
        try {
          await u.open();
        } catch {
          continue;
        }
        let info = await u.probe(3);
        if (!info?.fw) {
          // Board may be stuck (still in download mode or held in reset): restart it ourselves.
          logLine("No answer yet, restarting the board…");
          await u.close().catch(() => {});
          await rebootToApp(p, logLine).catch((e) => logLine("Restart: " + e));
          await sleep(2500);
          try {
            await u.open();
            info = await u.probe(4);
          } catch {}
        }
        if (info?.fw) {
          usb = u;
          usbReady = true;
          port = p;
          device.mac = info.mac;
          device.fw = info.fw;
          existing = { fw: info.fw, ssid: info.ssid, connected: info.connected };
          if (info.connected) {
            device.ip = info.ip;
            device.ssid = info.ssid;
          }
          flashStage = null;
          go("wifi");
          return;
        }
        await u.close();
      }
      // Automatic restart didn't work: a quick power cycle always does. Ask for it and carry on.
      logLine("Asking to reconnect the board.");
      flashStage = null;
      await waitForReplug();
      return;
    } catch (e: any) {
      flashStage = null;
      flashErr = String(e?.message ?? e);
      logLine("ERROR: " + flashErr);
    }
  }

  let replug = $state<"" | "plug">("");
  async function waitForReplug() {
    replug = "plug";
    for (;;) {
      await sleep(800);
      const p = (await api.listPorts()).find((x) => x.likelyDeck);
      if (!p) continue;
      const u = new DeckUsb(p.path);
      try {
        await u.open();
      } catch {
        continue;
      }
      const info = await u.probe(2);
      if (info?.fw) {
        usb = u;
        usbReady = true;
        port = p;
        device.mac = info.mac;
        device.fw = info.fw;
        existing = { fw: info.fw, ssid: info.ssid, connected: info.connected };
        if (info.connected) {
          device.ip = info.ip;
          device.ssid = info.ssid;
        }
        replug = "";
        go("wifi");
        return;
      }
      await u.close();
    }
  }

  const stageText: Record<FlashStage, string> = {
    connect: "Connecting to the board…",
    erase: "Preparing memory…",
    write: "Installing software",
    verify: "Verifying…",
    restart: "Restarting Deck…",
  };

  // ---------------------------------------------------------------- wifi + setup
  function wifiDone(r: { ip: string; mac: string; ssid: string }) {
    device.ip = r.ip;
    device.mac = r.mac || device.mac;
    device.ssid = r.ssid;
    go("setup");
  }

  async function finishSetup() {
    const tz = localTimeZone();
    const chosen = APPS.filter((a) => a.id !== "wallpaper" && apps[a.id as keyof typeof apps]).map((a) => a.id);
    const cfg = store.config!;
    cfg.device = { ...device };
    cfg.apps = chosen.length ? chosen : ["clock"];
    cfg.location = location;
    cfg.tzName = tz.name;
    cfg.tzPosix = tz.posix;
    const msg: Record<string, unknown> = {
      cmd: "config",
      apps: cfg.apps,
      rotation: cfg.rotation,
      brightness: cfg.brightness,
      clock24: cfg.clock24,
      seconds: cfg.seconds,
      tz: tz.posix,
    };
    if (location) Object.assign(msg, { lat: location.lat, lon: location.lon, city: location.name });
    try {
      await usb?.request(msg, 2000);
    } catch {}
    await api.saveConfig($state.snapshot(cfg) as any);
    go("done");
  }

  async function finish() {
    await usb?.close();
    usb = null;
    if (autostart) {
      try {
        await enableAutostart();
      } catch {}
    }
    store.update((c) => (c.onboarded = true), true);
    ondone();
  }

  let stepIdx = $derived(ORDER.indexOf(step));
</script>

<div class="ob">
  {#key step}
    <section class="step">
      {#if step === "welcome"}
        <div class="hero enter">
          <DeviceScreen width={420}>
            <div class="wordmark">deck<span></span></div>
          </DeviceScreen>
        </div>
        <h1 class="enter-2">Welcome to Deck</h1>
        <p class="lead muted enter-3">
          Turn your LilyGO display into a little desk companion. Time, weather, PC performance and music — all at a glance.
        </p>
        <div class="actions enter-4">
          <button class="btn primary large" onclick={() => go("connect")}>Get Started <Icon name="arrow-right" size={15} /></button>
        </div>
      {:else if step === "connect"}
        <div class="illu enter">
          <div class="usb" class:found={!!port}>
            <Icon name="usb" size={44} />
          </div>
        </div>
        <h1 class="enter-2">{port ? "Deck is connected" : "Connect Deck to your computer"}</h1>
        <p class="lead muted enter-3">
          {#if connectErr}
            <span class="err-inline">{connectErr}</span>
          {:else if port}
            {connectMsg || "Found a board on " + port.path + "."}
          {:else}
            Use a USB‑C cable that carries data. Deck is detected automatically.
          {/if}
        </p>
        <div class="actions enter-4">
          {#if connectErr}
            <button class="btn" onclick={startPolling}>Try Again</button>
          {:else}
            <span class="waiting muted"><Spinner size={14} /> {port ? "One moment…" : "Waiting for your device…"}</span>
          {/if}
        </div>
      {:else if step === "install"}
        <div class="illu enter">
          <Ring value={flashStage === "write" || flashStage === "verify" ? flashPct : 0} size={132} stroke={10} indeterminate={flashStage === "connect" || flashStage === "restart"}>
            {#if flashStage === "write"}
              <span class="pct">{flashPct}<small>%</small></span>
            {:else if replug}
              <Icon name="usb" size={36} color="var(--accent)" />
            {:else if flashStage}
              <Icon name="chip" size={34} color="var(--text-2)" />
            {:else}
              <Icon name="bolt" size={38} color="var(--accent)" />
            {/if}
          </Ring>
        </div>
        {#if replug}
          <h1 class="enter-2">Restart Deck</h1>
          <p class="lead muted">The software is installed. Press the reset button on Deck once — setup continues automatically.</p>
          <div class="actions"><span class="waiting muted"><Spinner size={14} /> Waiting…</span></div>
        {:else if flashStage}
          <h1 class="enter-2">{isUpdate ? "Updating Deck" : "Installing Deck"}</h1>
          <p class="lead muted">{stageText[flashStage]}{flashStage === "write" ? "…" : ""}</p>
          <p class="hint faint">Keep the cable connected. This takes about a minute.</p>
        {:else}
          <h1 class="enter-2">{startForced ? "Reinstall Deck" : isUpdate ? "A newer Deck is available" : "Let's install Deck"}</h1>
          <p class="lead muted enter-3">
            {#if startForced}
              Deck software {store.bundledFw} will be installed again. Your WiFi settings stay.
            {:else if isUpdate}
              The board runs version {existing?.fw}. Version {store.bundledFw} will be installed; your WiFi settings stay.
            {:else}
              Deck software will be installed on the board. Whatever is on it now (like ESPHome) will be replaced.
            {/if}
          </p>
          {#if flashErr}
            <div class="errbox enter">
              <Icon name="warning" size={16} />
              <div>
                <b>Installation failed.</b>
                <span>{flashErr}</span>
                <span class="faint">Unplug Deck, plug it back in and try again.</span>
              </div>
            </div>
          {/if}
          <div class="actions enter-4">
            <button class="btn primary large" onclick={install}>{flashErr ? "Try Again" : startForced ? "Reinstall" : isUpdate ? "Update" : "Install"}</button>
          </div>
        {/if}
        {#if flashLog.length}
          <button class="btn ghost details" onclick={() => (showLog = !showLog)}>{showLog ? "Hide Details" : "Show Details"}</button>
          {#if showLog}
            <pre class="log">{flashLog.slice(-60).join("\n")}</pre>
          {/if}
        {/if}
      {:else if step === "wifi"}
        <h1 class="enter">Connect Deck to WiFi</h1>
        <p class="lead muted enter-2">Deck uses WiFi to get the time and weather, and to talk to this computer.</p>
        {#if existing?.connected && device.ip}
          <div class="group keep enter-3">
            <div class="row">
              <Icon name="wifi" size={18} color="var(--green)" />
              <div class="grow"><div class="title">{device.ssid}</div><div class="sub">Connected · {device.ip}</div></div>
              <button class="btn primary" onclick={() => go("setup")}>Keep</button>
            </div>
          </div>
          <p class="or faint enter-3">or choose another network</p>
        {/if}
        <div class="enter-3 wide">
          {#if usb && usbReady}<WifiSetup {usb} onconnected={wifiDone} />{/if}
        </div>
      {:else if step === "setup"}
        <h1 class="enter">Make Deck yours</h1>
        <p class="lead muted enter-2">You can change all of this later in Settings.</p>
        <div class="wide enter-3">
          <div class="label">Weather location</div>
          <div class="card pad">
            <LocationPicker bind:this={picker} value={location} onchange={(l) => (location = l)} />
          </div>
          <div class="label sp">Apps on the display</div>
          <div class="group">
            {#each APPS.filter((x) => x.id !== "wallpaper") as a}
              <div class="row">
                <AppIcon id={a.id} size={34} />
                <div class="grow"><div class="title">{a.name}</div><div class="sub">{a.desc}</div></div>
                <Toggle bind:checked={apps[a.id as keyof typeof apps]} />
              </div>
            {/each}
          </div>
        </div>
        <div class="actions enter-4">
          <button class="btn primary large" onclick={finishSetup}>Continue</button>
        </div>
      {:else if step === "done"}
        <div class="illu enter">
          <div class="check"><Icon name="check" size={46} color="#0b1f10" /></div>
        </div>
        <h1 class="enter-2">You're all set</h1>
        <p class="lead muted enter-3">
          You can unplug the cable and put Deck anywhere within WiFi range. Press the side buttons to switch apps; hold the top one to change brightness.
        </p>
        <div class="group keep enter-3">
          <div class="row">
            <Icon name="power" size={18} color="var(--text-2)" />
            <div class="grow"><div class="title">Open at Windows startup</div><div class="sub">So Deck shows performance and music right after you sign in.</div></div>
            <Toggle bind:checked={autostart} />
          </div>
        </div>
        <div class="actions enter-4">
          <button class="btn primary large" onclick={finish}>Open Deck</button>
        </div>
      {/if}
    </section>
  {/key}

  <div class="dots">
    {#each ORDER as s, i}
      <span class:on={i === stepIdx} class:past={i < stepIdx}></span>
    {/each}
  </div>
</div>

<style>
  .ob {
    height: 100%;
    display: grid;
    place-items: center;
    padding: 56px 40px 60px;
    overflow-y: auto;
  }
  .step {
    width: 100%;
    max-width: 580px;
    display: flex;
    flex-direction: column;
    align-items: center;
    text-align: center;
    gap: 14px;
  }
  .hero {
    margin-bottom: 18px;
  }
  .lead {
    font-size: 15px;
    max-width: 460px;
  }
  .hint {
    font-size: 12.5px;
  }
  .actions {
    margin-top: 14px;
    display: flex;
    gap: 10px;
    align-items: center;
    min-height: 46px;
  }
  .waiting {
    display: inline-flex;
    align-items: center;
    gap: 8px;
  }
  .wide {
    width: 100%;
    text-align: left;
    margin-top: 8px;
  }
  .pad {
    padding: 14px 16px;
  }
  .label.sp {
    margin-top: 18px;
  }
  .keep {
    width: 100%;
    text-align: left;
    margin-top: 6px;
  }
  .or {
    font-size: 12.5px;
    margin: 4px 0 -4px;
  }
  .illu {
    height: 150px;
    display: grid;
    place-items: center;
    margin-bottom: 4px;
  }
  .usb {
    width: 104px;
    height: 104px;
    border-radius: 30px;
    display: grid;
    place-items: center;
    color: var(--accent);
    background: rgba(255, 159, 10, 0.12);
    animation: breathe 2.2s ease-in-out infinite;
  }
  .usb.found {
    color: var(--green);
    background: rgba(48, 209, 88, 0.14);
    animation: pop 0.5s var(--spring);
  }
  @keyframes breathe {
    50% {
      box-shadow: 0 0 0 18px rgba(255, 159, 10, 0.05);
    }
  }
  @keyframes pop {
    from {
      transform: scale(0.85);
    }
  }
  .check {
    width: 96px;
    height: 96px;
    border-radius: 50%;
    background: var(--green);
    display: grid;
    place-items: center;
    box-shadow: 0 10px 40px -8px rgba(48, 209, 88, 0.6);
    animation: pop 0.6s var(--spring);
  }
  .pct {
    font-size: 30px;
    font-weight: 650;
    font-variant-numeric: tabular-nums;
    letter-spacing: -0.02em;
  }
  .pct small {
    font-size: 15px;
    color: var(--text-2);
    margin-left: 1px;
  }
  .errbox {
    display: flex;
    gap: 10px;
    text-align: left;
    padding: 12px 14px;
    border-radius: 12px;
    background: rgba(255, 69, 58, 0.12);
    color: var(--red);
    max-width: 480px;
  }
  .errbox div {
    display: flex;
    flex-direction: column;
    gap: 2px;
    color: var(--text);
    font-size: 13px;
  }
  .err-inline {
    color: var(--red);
  }
  .wordmark {
    font-size: 44px;
    font-weight: 750;
    letter-spacing: -0.04em;
    color: #fff;
    position: relative;
    animation: fade-up 1s var(--ease) both;
  }
  .wordmark span {
    position: absolute;
    left: 50%;
    bottom: -12px;
    width: 7px;
    height: 7px;
    margin-left: -3.5px;
    border-radius: 50%;
    background: var(--accent);
    animation: fade-up 0.6s 0.5s var(--ease) both;
  }
  .details {
    height: 30px;
    font-size: 12.5px;
  }
  .log {
    width: 100%;
    max-height: 180px;
    overflow: auto;
    text-align: left;
    font: 11px/1.45 ui-monospace, "Cascadia Mono", Consolas, monospace;
    color: var(--text-2);
    background: rgba(0, 0, 0, 0.3);
    border-radius: 10px;
    padding: 10px 12px;
    margin: 0;
    white-space: pre-wrap;
    user-select: text;
  }
  .dots {
    position: fixed;
    bottom: 22px;
    left: 50%;
    transform: translateX(-50%);
    display: flex;
    gap: 7px;
  }
  .dots span {
    width: 6px;
    height: 6px;
    border-radius: 3px;
    background: rgba(255, 255, 255, 0.15);
    transition: all 0.4s var(--ease);
  }
  .dots span.past {
    background: rgba(255, 255, 255, 0.35);
  }
  .dots span.on {
    width: 20px;
    background: var(--accent);
  }
</style>
