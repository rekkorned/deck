<script lang="ts">
  import Icon from "./Icon.svelte";
  import { store } from "../lib/store.svelte";
  let { id, size = 40 }: { id: string; size?: number } = $props();
  const look: Record<string, { bg: string; icon: string }> = {
    clock: { bg: "linear-gradient(160deg,#ffb340,#ff7a00)", icon: "clockf" },
    weather: { bg: "linear-gradient(160deg,#4fb2ff,#0a5cff)", icon: "weather" },
    stats: { bg: "linear-gradient(160deg,#5ee27a,#16a34a)", icon: "statsf" },
    media: { bg: "linear-gradient(160deg,#ff6b8a,#e11d48)", icon: "mediaf" },
    wallpaper: { bg: "linear-gradient(160deg,#d68cff,#8e3fd8)", icon: "image" },
  };
  let l = $derived.by(() => {
    if (look[id]) return look[id];
    const w = store.widgets.find((x) => "w:" + x.id === id || x.id === id);
    const c = w?.color ?? "#8E8E93";
    return { bg: `linear-gradient(160deg, color-mix(in srgb, ${c} 80%, white), ${c})`, icon: "w-" + (w?.icon ?? "star") };
  });
</script>

<div class="ai" style="width:{size}px;height:{size}px;background:{l.bg};border-radius:{size * 0.26}px">
  <Icon name={l.icon} size={size * 0.56} color="#fff" />
</div>

<style>
  .ai {
    display: grid;
    place-items: center;
    flex: none;
    box-shadow:
      inset 0 1px 0 rgba(255, 255, 255, 0.35),
      0 4px 12px -4px rgba(0, 0, 0, 0.5);
  }
</style>
