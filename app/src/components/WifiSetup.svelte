<script lang="ts">
  import { onMount, tick } from "svelte";
  import type { DeckUsb } from "../lib/serial";
  import Icon from "./Icon.svelte";
  import Spinner from "./Spinner.svelte";

  interface Net {
    ssid: string;
    rssi: number;
    secure: boolean;
  }
  let { usb, onconnected }: { usb: DeckUsb; onconnected: (r: { ip: string; mac: string; ssid: string }) => void } =
    $props();

  let nets = $state<Net[]>([]);
  let scanning = $state(true);
  let scanError = $state(false);
  let selected = $state<string | null>(null);
  let manual = $state(false);
  let manualSsid = $state("");
  let pass = $state("");
  let connecting = $state(false);
  let error = $state("");
  let passEl: HTMLInputElement | undefined = $state();

  async function scan() {
    scanning = true;
    scanError = false;
    try {
      const r = await usb.request<{ networks: Net[] }>({ cmd: "scan" }, 12000);
      nets = (r.networks ?? []).sort((a, b) => b.rssi - a.rssi);
    } catch {
      scanError = true;
    }
    scanning = false;
  }

  onMount(scan);

  async function pick(n: Net | null) {
    error = "";
    pass = "";
    manual = n === null;
    selected = n ? n.ssid : "__manual";
    if (n && !n.secure) return connect();
    await tick();
    passEl?.focus();
  }

  async function connect() {
    const ssid = manual ? manualSsid.trim() : selected;
    if (!ssid) return;
    connecting = true;
    error = "";
    let err = "";
    try {
      const r = await usb.request<{ ok: boolean; ip?: string; mac?: string; err?: string }>(
        { cmd: "wifi", ssid, pass },
        20000,
      );
      if (r.ok) {
        connecting = false;
        onconnected({ ip: r.ip ?? "", mac: r.mac ?? "", ssid });
        return;
      }
      err = r.err ?? "";
    } catch {}
    if (err === "auth") {
      error = "Incorrect password. Please try again.";
      connecting = false;
      return;
    }
    // The answer can get lost (or arrive too early) while the radio switches over –
    // ask Deck directly whether it ended up on the network.
    for (let i = 0; i < 12; i++) {
      try {
        const info = await usb.request<{ connected: boolean; ip: string; mac: string; ssid: string }>({ cmd: "info" }, 1500);
        if (info.connected && info.ssid === ssid && info.ip) {
          connecting = false;
          onconnected({ ip: info.ip, mac: info.mac, ssid });
          return;
        }
      } catch {}
      await new Promise((r) => setTimeout(r, 1000));
    }
    error =
      err === "notfound"
        ? "Network not found. Is Deck within range?"
        : "Couldn't join the network. Check the password and try again.";
    connecting = false;
  }

  function bars(rssi: number) {
    return rssi > -55 ? 3 : rssi > -67 ? 2 : 1;
  }
</script>

<div class="wifi">
  {#if scanning}
    <div class="scan enter"><Spinner size={18} /> <span class="muted">Looking for networks…</span></div>
  {:else if scanError}
    <div class="scan enter">
      <span class="muted">Couldn't load networks.</span>
      <button class="btn" onclick={scan}>Try Again</button>
    </div>
  {:else}
    <div class="group list enter">
      {#each nets as n (n.ssid)}
        <div class="item" class:open={selected === n.ssid}>
          <button class="row net" onclick={() => pick(n)} disabled={connecting}>
            <span class="sig" data-b={bars(n.rssi)}><i></i><i></i><i></i></span>
            <span class="grow title">{n.ssid}</span>
            {#if n.secure}<Icon name="lock" size={14} color="var(--text-3)" />{/if}
          </button>
          {#if selected === n.ssid && n.secure}
            {@render passRow()}
          {/if}
        </div>
      {/each}
      <div class="item" class:open={manual}>
        <button class="row net" onclick={() => pick(null)} disabled={connecting}>
          <span class="sig other"><Icon name="wifi" size={16} color="var(--text-3)" /></span>
          <span class="grow muted">Enter network manually</span>
        </button>
        {#if manual}
          <div class="pw">
            <input class="field" placeholder="Network name" bind:value={manualSsid} />
          </div>
          {@render passRow()}
        {/if}
      </div>
    </div>
    <button class="btn ghost rescan" onclick={scan} disabled={connecting}><Icon name="refresh" size={14} /> Refresh</button>
  {/if}
</div>

{#snippet passRow()}
  <form
    class="pw"
    onsubmit={(e) => {
      e.preventDefault();
      connect();
    }}
  >
    <input
      class="field"
      type="password"
      placeholder="Password"
      bind:value={pass}
      bind:this={passEl}
      disabled={connecting}
      autocomplete="off"
    />
    <button class="btn primary" type="submit" disabled={connecting || (manual && !manualSsid.trim())}>
      {#if connecting}<Spinner size={14} /> Joining…{:else}Join{/if}
    </button>
  </form>
  {#if error}<div class="err"><Icon name="warning" size={14} /> {error}</div>{/if}
{/snippet}

<style>
  .wifi {
    width: 100%;
  }
  .scan {
    display: flex;
    gap: 12px;
    align-items: center;
    justify-content: center;
    height: 120px;
  }
  .list {
    max-height: 290px;
    overflow-y: auto;
  }
  .item + .item {
    border-top: 1px solid var(--line);
  }
  .net {
    width: 100%;
    text-align: left;
    min-height: 48px;
    transition: background 0.15s;
  }
  .net:hover {
    background: var(--card-hover);
  }
  .open .net {
    background: rgba(255, 255, 255, 0.04);
  }
  .pw {
    display: flex;
    gap: 8px;
    padding: 4px 16px 12px 16px;
    animation: fade-up 0.35s var(--ease) both;
  }
  .err {
    display: flex;
    align-items: center;
    gap: 6px;
    color: var(--red);
    font-size: 12.5px;
    padding: 0 16px 12px 16px;
  }
  .sig {
    width: 22px;
    height: 16px;
    display: flex;
    align-items: flex-end;
    gap: 2px;
  }
  .sig i {
    width: 4px;
    border-radius: 1px;
    background: rgba(255, 255, 255, 0.18);
  }
  .sig i:nth-child(1) {
    height: 6px;
  }
  .sig i:nth-child(2) {
    height: 10px;
  }
  .sig i:nth-child(3) {
    height: 14px;
  }
  .sig[data-b="1"] i:nth-child(1),
  .sig[data-b="2"] i:nth-child(-n + 2),
  .sig[data-b="3"] i {
    background: var(--text);
  }
  .sig.other {
    align-items: center;
  }
  .rescan {
    margin-top: 8px;
    height: 32px;
    font-size: 13px;
  }
</style>
