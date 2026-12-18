<script lang="ts">
  let {
    shot = null,
    width = 480,
    onnav,
    children,
  }: { shot?: string | null; width?: number; onnav?: (dir: number) => void; children?: any } = $props();

  let canvas: HTMLCanvasElement | undefined = $state();
  const W = 320,
    H = 170;

  $effect(() => {
    if (!canvas || !shot) return;
    const ctx = canvas.getContext("2d")!;
    const bin = atob(shot);
    const img = ctx.createImageData(W, H);
    const d = img.data;
    for (let i = 0, p = 0; i < W * H; i++, p += 4) {
      const v = bin.charCodeAt(i * 2) | (bin.charCodeAt(i * 2 + 1) << 8);
      const r = (v >> 11) & 31,
        g = (v >> 5) & 63,
        b = v & 31;
      d[p] = (r * 527 + 23) >> 6;
      d[p + 1] = (g * 259 + 33) >> 6;
      d[p + 2] = (b * 527 + 23) >> 6;
      d[p + 3] = 255;
    }
    ctx.putImageData(img, 0, 0);
  });

  let screenW = $derived(width * 0.86);
</script>

<div class="device" style="width:{width}px;height:{width * 0.62}px">
  <div class="glass" style="width:{screenW}px;height:{(screenW * H) / W}px">
    {#if shot}
      <canvas bind:this={canvas} width={W} height={H}></canvas>
    {:else}
      <div class="slot">{@render children?.()}</div>
    {/if}
    <div class="reflect"></div>
  </div>
  {#if onnav}
    <button class="hw b1" title="Previous app" onclick={() => onnav?.(-1)} aria-label="Previous"></button>
    <button class="hw b2" title="Next app" onclick={() => onnav?.(1)} aria-label="Next"></button>
  {/if}
</div>

<style>
  .device {
    position: relative;
    border-radius: 22px;
    background: linear-gradient(160deg, #2a2a2e, #0c0c0e 55%);
    box-shadow:
      inset 0 1px 0 rgba(255, 255, 255, 0.12),
      inset 0 0 0 1px rgba(255, 255, 255, 0.05),
      0 30px 60px -20px rgba(0, 0, 0, 0.7),
      0 10px 24px -10px rgba(0, 0, 0, 0.6);
    display: grid;
    place-items: center;
  }
  .glass {
    position: relative;
    border-radius: 6px;
    overflow: hidden;
    background: #000;
    box-shadow: 0 0 0 3px #050506;
  }
  canvas {
    width: 100%;
    height: 100%;
    display: block;
    image-rendering: auto;
  }
  .slot {
    position: absolute;
    inset: 0;
    display: grid;
    place-items: center;
  }
  .reflect {
    position: absolute;
    inset: 0;
    background: linear-gradient(115deg, rgba(255, 255, 255, 0.07) 0%, transparent 38%);
    pointer-events: none;
  }
  .hw {
    position: absolute;
    right: -4px;
    width: 6px;
    height: 34px;
    border-radius: 3px;
    background: linear-gradient(90deg, #1b1b1e, #3a3a3f);
    transition:
      transform 0.15s,
      background 0.2s;
  }
  .hw:hover {
    background: linear-gradient(90deg, #26262a, #ff9f0a);
  }
  .hw:active {
    transform: translateX(-2px);
  }
  .b1 {
    top: 26%;
  }
  .b2 {
    top: 56%;
  }
</style>
