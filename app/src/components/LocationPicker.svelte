<script lang="ts">
  import type { Location } from "../lib/api";
  import Icon from "./Icon.svelte";
  import Spinner from "./Spinner.svelte";

  let { value, onchange }: { value: Location | null; onchange: (l: Location) => void } = $props();

  interface Hit {
    name: string;
    admin1?: string;
    country?: string;
    latitude: number;
    longitude: number;
  }
  let q = $state("");
  let hits = $state<Hit[]>([]);
  let busy = $state(false);
  let locating = $state(false);
  let timer: ReturnType<typeof setTimeout> | undefined;

  function search() {
    clearTimeout(timer);
    const term = q.trim();
    if (term.length < 2) {
      hits = [];
      return;
    }
    timer = setTimeout(async () => {
      busy = true;
      try {
        const r = await fetch(
          `https://geocoding-api.open-meteo.com/v1/search?name=${encodeURIComponent(term)}&count=6&language=en&format=json`,
        );
        const j = await r.json();
        hits = j.results ?? [];
      } catch {
        hits = [];
      }
      busy = false;
    }, 250);
  }

  function choose(h: Hit) {
    onchange({ name: h.name, lat: h.latitude, lon: h.longitude });
    q = "";
    hits = [];
  }

  export async function autodetect() {
    locating = true;
    try {
      const r = await fetch("https://ipapi.co/json/");
      const j = await r.json();
      if (j.latitude && j.longitude) onchange({ name: j.city ?? "", lat: j.latitude, lon: j.longitude });
    } catch {}
    locating = false;
  }
</script>

<div class="loc">
  <div class="current">
    <div class="pin"><Icon name="pin" size={18} /></div>
    <div class="grow">
      <div class="title">{value?.name || "No location set"}</div>
      {#if value}<div class="sub">{value.lat.toFixed(3)}, {value.lon.toFixed(3)}</div>{/if}
    </div>
    <button class="btn ghost" onclick={autodetect} disabled={locating}>
      {#if locating}<Spinner size={14} />{:else}<Icon name="globe" size={15} />{/if} Detect automatically
    </button>
  </div>
  <div class="search">
    <span class="mag"><Icon name="search" size={15} color="var(--text-3)" /></span>
    <input class="field" placeholder="Search for a city…" bind:value={q} oninput={search} />
    {#if busy}<span class="busy"><Spinner size={14} /></span>{/if}
  </div>
  {#if hits.length}
    <div class="group hits">
      {#each hits as h}
        <button class="row hit" onclick={() => choose(h)}>
          <span class="grow"
            ><span class="title">{h.name}</span>
            <span class="sub">{[h.admin1, h.country].filter(Boolean).join(", ")}</span></span
          >
        </button>
      {/each}
    </div>
  {/if}
</div>

<style>
  .loc {
    display: flex;
    flex-direction: column;
    gap: 10px;
  }
  .current {
    display: flex;
    align-items: center;
    gap: 12px;
  }
  .pin {
    width: 36px;
    height: 36px;
    border-radius: 10px;
    background: rgba(10, 132, 255, 0.18);
    color: var(--blue);
    display: grid;
    place-items: center;
  }
  .grow {
    flex: 1;
  }
  .title {
    font-weight: 600;
  }
  .sub {
    color: var(--text-2);
    font-size: 12.5px;
    margin-left: 6px;
  }
  .current .sub {
    margin: 0;
  }
  .search {
    position: relative;
  }
  .search .field {
    padding-left: 34px;
  }
  .mag {
    position: absolute;
    left: 12px;
    top: 12px;
  }
  .busy {
    position: absolute;
    right: 12px;
    top: 12px;
  }
  .hits {
    animation: fade-up 0.3s var(--ease) both;
  }
  .hit {
    width: 100%;
    text-align: left;
    min-height: 44px;
  }
  .hit:hover {
    background: var(--card-hover);
  }
</style>
