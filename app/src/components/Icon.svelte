<script lang="ts">
  import { ICONS } from "../lib/icons";
  let { name, size = 18, color = "currentColor" }: { name: string; size?: number; color?: string } = $props();
</script>

<svg width={size} height={size} viewBox="0 0 256 256" fill={color} aria-hidden="true">{@html ICONS[name] ?? ""}</svg>

<style>
  svg {
    flex: none;
    display: block;
  }
</style>
