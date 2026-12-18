<script lang="ts" generics="T">
  let {
    value = $bindable(),
    options,
    onchange,
  }: { value: T; options: { value: T; label: string }[]; onchange?: (v: T) => void } = $props();
  let idx = $derived(Math.max(0, options.findIndex((o) => o.value === value)));
</script>

<div class="seg" style="--n:{options.length};--i:{idx}">
  <span class="thumb"></span>
  {#each options as o}
    <button
      class:active={o.value === value}
      onclick={() => {
        value = o.value;
        onchange?.(o.value);
      }}>{o.label}</button
    >
  {/each}
</div>

<style>
  .seg {
    position: relative;
    display: grid;
    grid-template-columns: repeat(var(--n), 1fr);
    background: rgba(120, 120, 128, 0.2);
    border-radius: 9px;
    padding: 2px;
    min-width: 220px;
  }
  .thumb {
    position: absolute;
    top: 2px;
    bottom: 2px;
    left: 2px;
    width: calc((100% - 4px) / var(--n));
    border-radius: 7px;
    background: rgba(255, 255, 255, 0.16);
    box-shadow: 0 2px 8px rgba(0, 0, 0, 0.25);
    transform: translateX(calc(100% * var(--i)));
    transition: transform 0.35s var(--ease);
  }
  button {
    position: relative;
    height: 30px;
    font-size: 13px;
    font-weight: 550;
    color: var(--text-2);
    transition: color 0.2s;
  }
  button.active {
    color: var(--text);
  }
</style>
