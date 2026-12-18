<script lang="ts">
  import { onDestroy, onMount } from "svelte";
  import { listen } from "@tauri-apps/api/event";
  import { api } from "../lib/api";
  import { store } from "../lib/store.svelte";
  import {
    W,
    H,
    FONTS,
    SIZES,
    DIGIT_ONLY,
    buildFitting,
    defaultProject,
    deviceSize,
    drawPreviewBackground,
    fittedRect,
    frameAt,
    layerText,
    loadMedia,
    renderFrames,
    type LayerType,
    type Media,
    type WpLayer,
    type WpProject,
  } from "../lib/wallpaper";
  import Icon from "../components/Icon.svelte";
  import Segmented from "../components/Segmented.svelte";
  import Spinner from "../components/Spinner.svelte";
  import Toggle from "../components/Toggle.svelte";

  let { onclose }: { onclose: () => void } = $props();

  // $state.snapshot: the saved project is a reactive proxy, which structuredClone can't copy
  let project = $state<WpProject>({ ...defaultProject(), ...($state.snapshot(store.config?.wallpaper) ?? {}) } as WpProject);
  let media = $state.raw<Media | null>(null);
  let mediaName = $state(project && (store.config?.wallpaper?.mediaName ?? ""));
  let loading = $state<number | null>(null);
  let selected = $state<string | null>(project.layers[0]?.id ?? null);
  let saving = $state<number | null>(null);
  let status = $state<{ text: string; error?: boolean } | null>(null);
  let fileInput: HTMLInputElement | undefined = $state();
  let canvas: HTMLCanvasElement | undefined = $state();
  let raf = 0;

  let layer = $derived(project.layers.find((l) => l.id === selected) ?? null);
  const SCALE = 2;

  let unlisten: (() => void) | null = null;
  onDestroy(() => unlisten?.());
  onMount(async () => {
    const loop = (t: number) => {
      paint(t);
      raf = requestAnimationFrame(loop);
    };
    raf = requestAnimationFrame(loop);
    unlisten = await listen<number>("wallpaper-progress", (e) => (saving = e.payload));
    // restore the media used last time
    if (store.config?.wallpaper) {
      try {
        const buf = await api.wallpaperMediaLoad();
        const type = store.config.wallpaper.mediaType || "image/png";
        media = await loadMedia(new File([buf], mediaName || "media", { type }));
      } catch {}
    }
  });
  onDestroy(() => cancelAnimationFrame(raf));

  // crop mode: the screen shrinks to the middle and the whole picture shows around it, dimmed
  let cropping = $state(false);
  const K = 0.62;
  const OX = (W - W * K) / 2,
    OY = (H - H * K) / 2;

  function paintCrop(ctx: CanvasRenderingContext2D, t: number) {
    ctx.setTransform(SCALE, 0, 0, SCALE, 0, 0);
    ctx.fillStyle = "#0b0b0c";
    ctx.fillRect(0, 0, W, H);
    ctx.setTransform(SCALE * K, 0, 0, SCALE * K, SCALE * OX, SCALE * OY);
    ctx.fillStyle = project.bg;
    ctx.fillRect(0, 0, W, H);
    if (media?.sources.length) {
      const f = frameAt(media, t);
      const r = fittedRect(f.w, f.h, project);
      ctx.imageSmoothingQuality = "high";
      ctx.globalAlpha = 0.3;
      ctx.drawImage(f.src, r.x, r.y, r.w, r.h);
      ctx.globalAlpha = 1;
      ctx.save();
      ctx.beginPath();
      ctx.rect(0, 0, W, H);
      ctx.clip();
      ctx.drawImage(f.src, r.x, r.y, r.w, r.h);
      ctx.restore();
    }
    ctx.strokeStyle = "#ff9f0a";
    ctx.lineWidth = 1.5 / (SCALE * K);
    ctx.strokeRect(0, 0, W, H);
    // rule of thirds
    ctx.strokeStyle = "rgba(255,255,255,0.18)";
    ctx.lineWidth = 1 / (SCALE * K);
    ctx.beginPath();
    for (const i of [1, 2]) {
      ctx.moveTo((W * i) / 3, 0);
      ctx.lineTo((W * i) / 3, H);
      ctx.moveTo(0, (H * i) / 3);
      ctx.lineTo(W, (H * i) / 3);
    }
    ctx.stroke();
  }

  function paint(t: number) {
    if (!canvas) return;
    const ctx = canvas.getContext("2d")!;
    if (cropping) return paintCrop(ctx, t);
    ctx.setTransform(SCALE, 0, 0, SCALE, 0, 0);
    drawPreviewBackground(ctx, media, project, t);
    const now = new Date();
    for (const l of project.layers) {
      const f = FONTS[l.font];
      const size = deviceSize(l.font, l.size);
      ctx.font = `${f.weight} ${size}px ${f.css}`;
      ctx.textAlign = l.align === 1 ? "center" : l.align === 2 ? "right" : "left";
      ctx.textBaseline = "alphabetic";
      const txt = layerText(l, now, store.config?.clock24 ?? true);
      if (l.shadow) {
        ctx.fillStyle = "rgba(0,0,0,0.43)";
        ctx.fillText(txt, l.x + 1, l.y + 2);
      }
      ctx.fillStyle = l.color;
      ctx.fillText(txt, l.x, l.y);
      if (l.id === selected) {
        const m = ctx.measureText(txt);
        const w = m.width;
        const x0 = l.align === 1 ? l.x - w / 2 : l.align === 2 ? l.x - w : l.x;
        ctx.strokeStyle = "rgba(255,159,10,0.9)";
        ctx.lineWidth = 1 / SCALE;
        ctx.setLineDash([3 / SCALE, 2 / SCALE]);
        ctx.strokeRect(x0 - 3, l.y - m.actualBoundingBoxAscent - 3, w + 6, m.actualBoundingBoxAscent + m.actualBoundingBoxDescent + 6);
        ctx.setLineDash([]);
      }
    }
  }

  // ---------------------------------------------------------------- dragging layers
  let drag: { id: string; dx: number; dy: number } | null = null;
  let pan: { x: number; y: number } | null = null;
  function pos(e: PointerEvent) {
    const r = canvas!.getBoundingClientRect();
    return { x: ((e.clientX - r.left) / r.width) * W, y: ((e.clientY - r.top) / r.height) * H };
  }
  function hit(x: number, y: number): WpLayer | null {
    const ctx = canvas!.getContext("2d")!;
    for (const l of [...project.layers].reverse()) {
      const f = FONTS[l.font];
      ctx.font = `${f.weight} ${deviceSize(l.font, l.size)}px ${f.css}`;
      const m = ctx.measureText(layerText(l, new Date(), true));
      const x0 = l.align === 1 ? l.x - m.width / 2 : l.align === 2 ? l.x - m.width : l.x;
      if (x >= x0 - 6 && x <= x0 + m.width + 6 && y >= l.y - m.actualBoundingBoxAscent - 6 && y <= l.y + m.actualBoundingBoxDescent + 6) return l;
    }
    return null;
  }
  function down(e: PointerEvent) {
    const p = pos(e);
    const l = cropping ? null : hit(p.x, p.y);
    if (l) {
      selected = l.id;
      drag = { id: l.id, dx: p.x - l.x, dy: p.y - l.y };
    } else if (media) {
      pan = p; // drag the picture
    } else return;
    canvas!.setPointerCapture(e.pointerId);
  }
  function panBy(dx: number, dy: number) {
    const f = media!.sources[0];
    const r = fittedRect(f.w, f.h, project);
    const k = cropping ? K : 1;
    const clamp = (v: number) => Math.max(-1, Math.min(1, v));
    if (Math.abs(W - r.w) > 1) project.offsetX = clamp(project.offsetX + (2 * dx) / k / Math.abs(W - r.w));
    if (Math.abs(H - r.h) > 1) project.offsetY = clamp(project.offsetY + (2 * dy) / k / Math.abs(H - r.h));
  }
  function wheel(e: WheelEvent) {
    if (!media) return;
    e.preventDefault();
    project.zoom = Math.max(0.5, Math.min(4, +(project.zoom * Math.exp(-e.deltaY * 0.0015)).toFixed(3)));
  }
  function move(e: PointerEvent) {
    if (pan) {
      const p = pos(e);
      panBy(p.x - pan.x, p.y - pan.y); // a larger offset always moves the picture right/down
      pan = p;
      return;
    }
    if (!drag) return;
    const p = pos(e);
    const l = project.layers.find((x) => x.id === drag!.id);
    if (!l) return;
    l.x = Math.round(Math.max(0, Math.min(W, p.x - drag.dx)));
    l.y = Math.round(Math.max(8, Math.min(H + 10, p.y - drag.dy)));
  }
  function up() {
    drag = null;
    pan = null;
  }

  // ---------------------------------------------------------------- media
  let mediaFile: File | null = null;
  async function pick(e: Event) {
    const f = (e.target as HTMLInputElement).files?.[0];
    if (fileInput) fileInput.value = "";
    if (!f) return;
    loading = 0;
    status = null;
    try {
      media = await loadMedia(f, (p) => (loading = Math.round(p * 100)));
      mediaFile = f;
      mediaName = f.name;
    } catch (err) {
      status = { text: String((err as Error)?.message ?? err), error: true };
    }
    loading = null;
  }
  function clearMedia() {
    media = null;
    mediaFile = null;
    mediaName = "";
  }

  // ---------------------------------------------------------------- layers
  function addLayer(type: LayerType) {
    const id = Math.random().toString(36).slice(2, 8);
    const l: WpLayer = {
      id,
      type,
      text: type === "text" ? "Hello" : "",
      font: 0,
      size: type === "time" ? 56 : 22,
      align: 1,
      x: 160,
      y: 95,
      color: "#ffffff",
      shadow: true,
      format: type === "date" ? 2 : 0,
    };
    project.layers.push(l);
    selected = id;
  }
  function removeLayer(id: string) {
    project.layers = project.layers.filter((l) => l.id !== id);
    selected = project.layers[0]?.id ?? null;
  }
  const SWATCHES = ["#ffffff", "#000000", "#ff9f0a", "#ffd60a", "#30d158", "#64d2ff", "#0a84ff", "#bf5af2", "#ff375f"];

  // ---------------------------------------------------------------- save
  async function save() {
    status = null;
    saving = 0;
    try {
      const frames = renderFrames(media, $state.snapshot(project) as WpProject);
      const { file, frames: used, dropped } = buildFitting(frames, $state.snapshot(project) as WpProject);
      const note = dropped ? ` Detailed animation, so it uses ${used} of ${frames.length} frames to fit.` : "";
      await api.wallpaperUpload(file);
      if (mediaFile) await api.wallpaperMediaSave(new Uint8Array(await mediaFile.arrayBuffer()));
      store.update((c) => {
        c.wallpaper = {
          ...$state.snapshot(project),
          mediaName,
          mediaType: mediaFile?.type ?? c.wallpaper?.mediaType ?? "",
        };
        if (!c.apps.includes("wallpaper")) c.apps = ["wallpaper", ...c.apps];
      }, true);
      status = { text: "It's on your Deck now." + note };
    } catch (e) {
      status = { text: String((e as Error)?.message ?? e), error: true };
    }
    saving = null;
  }

  let sizes = $derived(layer && layer.font !== 0 ? [17, 34, 56, 92] : SIZES);
  let bigLetters = $derived(layer && layer.type !== "time" && DIGIT_ONLY(deviceSize(layer.font, layer.size)));
</script>

<div class="ed enter">
  <header>
    <button class="back" onclick={onclose}><Icon name="back" size={16} /> Apps</button>
    <h2>Wallpaper</h2>
  </header>

  <div class="layout">
    <div class="left">
      <div class="frame">
        <canvas
          bind:this={canvas}
          width={W * SCALE}
          height={H * SCALE}
          onpointerdown={down}
          onpointermove={move}
          onpointerup={up}
          onwheel={wheel}
          class:grab={cropping}
        ></canvas>
        {#if cropping}
          <button class="btn primary done" onclick={() => (cropping = false)}>Done</button>
        {/if}
      </div>
      <p class="hint faint">
        {#if cropping}Drag the picture to frame it, scroll to zoom.{:else}Drag text to move it, drag the picture to move it, scroll to zoom.{/if}
      </p>

      <div class="label sp">Background</div>
      <div class="group">
        <div class="row">
          <Icon name="image" size={18} color="var(--text-2)" />
          <div class="grow">
            <div class="title">{mediaName || "No picture"}</div>
            <div class="sub">
              {#if loading !== null}Preparing… {loading}%{:else if media}{media.kind === "image"
                  ? "Picture"
                  : `${media.sources.length} frames · loops`}{:else}Image, GIF or a short video (first 8 s){/if}
            </div>
          </div>
          {#if media}<button class="btn ghost" onclick={clearMedia}>Remove</button>{/if}
          <button class="btn" onclick={() => fileInput?.click()} disabled={loading !== null}>
            {#if loading !== null}<Spinner size={14} />{/if} Choose…
          </button>
          <input bind:this={fileInput} type="file" accept="image/*,video/*" hidden onchange={pick} />
        </div>
        {#if media}
          <div class="row">
            <div class="grow title">Fit</div>
            <Segmented
              bind:value={project.fit}
              options={[
                { value: "cover", label: "Fill" },
                { value: "contain", label: "Fit" },
              ]}
            />
          </div>
          <div class="row">
            <div class="grow title">Zoom</div>
            <input class="slider" type="range" min="0.5" max="4" step="0.05" bind:value={project.zoom} style="--p:{((project.zoom - 0.5) / 3.5) * 100}%" />
          </div>
          <div class="row">
            <div class="grow title">Crop</div>
            <button class="btn ghost" onclick={() => ((project.zoom = 1), (project.offsetX = 0), (project.offsetY = 0))}>Reset</button>
            <button class="btn" onclick={() => (cropping = !cropping)}>{cropping ? "Done" : "Adjust…"}</button>
          </div>
        {/if}
        <div class="row">
          <div class="grow title">Background color</div>
          <input type="color" bind:value={project.bg} />
        </div>
      </div>
    </div>

    <div class="right">
      <div class="label">Layers</div>
      <div class="group layers">
        {#each project.layers as l (l.id)}
          <button class="lrow" class:sel={selected === l.id} onclick={() => (selected = l.id)}>
            <Icon name={l.type === "time" ? "clockr" : l.type === "date" ? "calendarf" : "text"} size={16} />
            <span>{l.type === "text" ? l.text || "Text" : l.type === "time" ? "Time" : "Date"}</span>
          </button>
        {/each}
        <div class="adds">
          <button class="btn small" onclick={() => addLayer("text")}><Icon name="plus" size={12} /> Text</button>
          <button class="btn small" onclick={() => addLayer("time")}><Icon name="plus" size={12} /> Time</button>
          <button class="btn small" onclick={() => addLayer("date")}><Icon name="plus" size={12} /> Date</button>
        </div>
      </div>

      {#if layer}
        <div class="card props">
          {#if layer.type === "text"}
            <input class="field" bind:value={layer.text} maxlength="60" placeholder="Your text" />
          {:else if layer.type === "time"}
            <select class="field" bind:value={layer.format}>
              <option value={0}>Hours:minutes</option>
              <option value={1}>With seconds</option>
              <option value={2}>12-hour</option>
            </select>
          {:else}
            <select class="field" bind:value={layer.format}>
              <option value={2}>Friday, December 18</option>
              <option value={0}>Friday</option>
              <option value={1}>December 18</option>
              <option value={3}>18.12.2026</option>
            </select>
          {/if}

          <div class="fonts">
            {#each FONTS as f}
              <button
                class:on={layer.font === f.id}
                style="font-family:{f.css};font-weight:{f.weight}"
                onclick={() => {
                  layer!.font = f.id;
                  layer!.size = deviceSize(f.id, layer!.size);
                }}>{f.name}</button
              >
            {/each}
          </div>

          <div class="sizes">
            {#each sizes as s}
              <button class:on={deviceSize(layer.font, layer.size) === s} onclick={() => (layer!.size = s)}>{s}</button>
            {/each}
          </div>
          {#if bigLetters}<p class="warn">Big sizes show only numbers and : . , - + / % ° $ €</p>{/if}

          <div class="colors">
            {#each SWATCHES as c}
              <button class="sw" class:on={layer.color.toLowerCase() === c} style="background:{c}" aria-label={c} onclick={() => (layer!.color = c)}></button>
            {/each}
            <input type="color" bind:value={layer.color} />
          </div>

          <div class="line">
            <div class="aligns">
              {#each ["align-left", "align-center", "align-right"] as a, i}
                <button class:on={layer.align === i} aria-label={a} onclick={() => (layer!.align = i)}><Icon name={a} size={15} /></button>
              {/each}
            </div>
            <label class="sh">Shadow <Toggle bind:checked={layer.shadow} /></label>
            <button class="iconbtn" title="Delete layer" onclick={() => removeLayer(layer!.id)}><Icon name="trash" size={16} /></button>
          </div>
        </div>
      {/if}

      <div class="save">
        {#if status}
          <div class="msg" class:error={status.error}>{status.text}</div>
        {/if}
        {#if saving !== null}
          <div class="pbar"><i style="width:{saving}%"></i></div>
        {/if}
        <button class="btn primary large" onclick={save} disabled={saving !== null || loading !== null || !store.status.connected}>
          {#if saving !== null}<Spinner size={14} /> Sending… {saving}%{:else}Save to Deck{/if}
        </button>
        {#if !store.status.connected}<p class="faint hint">Deck isn't connected.</p>{/if}
      </div>
    </div>
  </div>
</div>

<style>
  canvas.grab {
    cursor: grab;
  }
  canvas.grab:active {
    cursor: grabbing;
  }
  .done {
    position: absolute;
    right: 10px;
    bottom: 10px;
  }
  .ed header {
    display: flex;
    flex-direction: column;
    gap: 6px;
    margin-bottom: 16px;
  }
  .back {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    color: var(--accent);
    font-weight: 600;
    width: fit-content;
  }
  .layout {
    display: grid;
    grid-template-columns: 1fr 260px;
    gap: 20px;
  }
  .frame {
    position: relative;
    border-radius: 14px;
    padding: 10px;
    background: linear-gradient(160deg, #2a2a2e, #0c0c0e);
    box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.1);
  }
  canvas {
    width: 100%;
    display: block;
    border-radius: 4px;
    cursor: grab;
    touch-action: none;
  }
  .hint {
    font-size: 12px;
    margin: 8px 4px 0;
  }
  .label.sp {
    margin-top: 18px;
  }
  .slider {
    -webkit-appearance: none;
    appearance: none;
    width: 180px;
    height: 6px;
    border-radius: 3px;
    background: linear-gradient(90deg, var(--accent) var(--p), rgba(255, 255, 255, 0.12) var(--p));
  }
  .slider::-webkit-slider-thumb {
    -webkit-appearance: none;
    width: 18px;
    height: 18px;
    border-radius: 50%;
    background: #fff;
  }
  input[type="color"] {
    width: 34px;
    height: 28px;
    border: 0;
    background: none;
    padding: 0;
    cursor: pointer;
  }
  .layers {
    padding: 6px;
  }
  .lrow {
    display: flex;
    align-items: center;
    gap: 10px;
    width: 100%;
    height: 36px;
    padding: 0 10px;
    border-radius: 8px;
    color: var(--text-2);
    text-align: left;
  }
  .lrow span {
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .lrow.sel {
    background: var(--card-strong);
    color: var(--text);
  }
  .adds {
    display: flex;
    gap: 6px;
    padding: 6px 4px 2px;
  }
  .small {
    height: 28px;
    padding: 0 10px;
    font-size: 12px;
    gap: 4px;
  }
  .props {
    margin-top: 12px;
    padding: 12px;
    display: flex;
    flex-direction: column;
    gap: 10px;
  }
  select.field {
    appearance: auto;
  }
  .fonts,
  .sizes {
    display: grid;
    grid-template-columns: repeat(4, 1fr);
    gap: 4px;
  }
  .sizes {
    grid-template-columns: repeat(7, 1fr);
  }
  .fonts button,
  .sizes button,
  .aligns button {
    height: 30px;
    border-radius: 7px;
    background: rgba(255, 255, 255, 0.05);
    color: var(--text-2);
    font-size: 12.5px;
  }
  .fonts button.on,
  .sizes button.on,
  .aligns button.on {
    background: rgba(255, 159, 10, 0.18);
    color: var(--accent);
  }
  .colors {
    display: flex;
    gap: 6px;
    align-items: center;
    flex-wrap: wrap;
  }
  .sw {
    width: 20px;
    height: 20px;
    border-radius: 50%;
    box-shadow: inset 0 0 0 1px rgba(255, 255, 255, 0.25);
  }
  .sw.on {
    outline: 2px solid var(--accent);
    outline-offset: 2px;
  }
  .line {
    display: flex;
    align-items: center;
    gap: 10px;
  }
  .aligns {
    display: flex;
    gap: 3px;
  }
  .aligns button {
    width: 30px;
    display: grid;
    place-items: center;
  }
  .sh {
    display: flex;
    align-items: center;
    gap: 8px;
    font-size: 12.5px;
    color: var(--text-2);
    margin-left: auto;
  }
  .iconbtn {
    width: 30px;
    height: 30px;
    border-radius: 8px;
    display: grid;
    place-items: center;
    color: var(--text-2);
  }
  .iconbtn:hover {
    background: var(--card-hover);
    color: var(--red);
  }
  .warn {
    font-size: 11.5px;
    color: var(--accent);
    margin: -4px 0 0;
  }
  .save {
    margin-top: 16px;
    display: flex;
    flex-direction: column;
    gap: 8px;
  }
  .save .btn {
    width: 100%;
  }
  .msg {
    font-size: 12.5px;
    color: var(--green);
  }
  .msg.error {
    color: var(--red);
  }
  .pbar {
    height: 5px;
    border-radius: 3px;
    background: rgba(255, 255, 255, 0.08);
    overflow: hidden;
  }
  .pbar i {
    display: block;
    height: 100%;
    background: var(--accent);
    transition: width 0.2s;
  }
</style>
