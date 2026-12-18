<script lang="ts">
  let {
    value = 0,
    size = 120,
    stroke = 10,
    color = "var(--accent)",
    indeterminate = false,
    children,
  }: { value?: number; size?: number; stroke?: number; color?: string; indeterminate?: boolean; children?: any } = $props();
  let r = $derived((size - stroke) / 2);
  let c = $derived(2 * Math.PI * r);
</script>

<div class="ring" class:spin={indeterminate} style="width:{size}px;height:{size}px">
  <svg width={size} height={size}>
    <circle cx={size / 2} cy={size / 2} {r} stroke="rgba(255,255,255,0.08)" stroke-width={stroke} fill="none" />
    <circle
      class="val"
      cx={size / 2}
      cy={size / 2}
      {r}
      stroke={color}
      stroke-width={stroke}
      fill="none"
      stroke-linecap="round"
      stroke-dasharray={c}
      stroke-dashoffset={indeterminate ? c * 0.72 : c * (1 - Math.min(100, Math.max(0, value)) / 100)}
    />
  </svg>
  <div class="inner">{@render children?.()}</div>
</div>

<style>
  .ring {
    position: relative;
    flex: none;
  }
  svg {
    transform: rotate(-90deg);
  }
  .val {
    transition: stroke-dashoffset 0.5s var(--ease);
  }
  .spin svg {
    animation: spin 0.9s linear infinite;
  }
  @keyframes spin {
    to {
      transform: rotate(270deg);
    }
  }
  .inner {
    position: absolute;
    inset: 0;
    display: grid;
    place-items: center;
  }
</style>
