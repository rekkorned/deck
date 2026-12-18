// Wallpaper app: media decoding, QOI encoding and the binary file the firmware reads (DWP1).
export const W = 320;
export const H = 170;
export const MAX_FRAMES = 96;
const MIN_DELAY = 66; // ~15 fps: smoother is invisible on this screen, just bigger

export type LayerType = "text" | "time" | "date";
export interface WpLayer {
  id: string;
  type: LayerType;
  text: string;
  font: number; // 0 Inter, 1 Poppins, 2 Lora, 3 Mono
  size: number; // 12 14 17 22 34 56 92
  align: number; // 0 left, 1 center, 2 right
  x: number;
  y: number; // baseline
  color: string;
  shadow: boolean;
  format: number; // time: 0 auto, 1 with seconds, 2 12h · date: 0 weekday, 1 month day, 2 full, 3 numeric
}
export interface WpProject {
  fit: "cover" | "contain";
  bg: string;
  zoom: number;
  offsetX: number; // -1..1
  offsetY: number;
  layers: WpLayer[];
}
export interface Frame {
  rgba: Uint8ClampedArray;
  delay: number; // ms
}

export const FONTS = [
  { id: 0, name: "Inter", css: "'Inter Variable', sans-serif", weight: 600 },
  { id: 1, name: "Poppins", css: "'Poppins', sans-serif", weight: 700 },
  { id: 2, name: "Lora", css: "'Lora', serif", weight: 600 },
  { id: 3, name: "Mono", css: "'DejaVu Sans Mono', ui-monospace, monospace", weight: 700 },
];
export const SIZES = [12, 14, 17, 22, 34, 56, 92];
// Poppins/Lora/Mono exist in 17, 34, 56, 92 on the device; Inter in all sizes.
export function deviceSize(font: number, size: number) {
  if (font === 0) return size;
  return size <= 19 ? 17 : size <= 45 ? 34 : size <= 74 ? 56 : 92;
}
export const DIGIT_ONLY = (size: number) => size >= 46; // big sizes only have digits and : . , - + / % ° $ €

export function defaultProject(): WpProject {
  return {
    fit: "cover",
    bg: "#000000",
    zoom: 1,
    offsetX: 0,
    offsetY: 0,
    layers: [
      { id: "t", type: "time", text: "", font: 0, size: 92, align: 1, x: 160, y: 118, color: "#ffffff", shadow: true, format: 0 },
      { id: "d", type: "date", text: "", font: 0, size: 17, align: 1, x: 160, y: 148, color: "#ffffff", shadow: true, format: 2 },
    ],
  };
}

// ------------------------------------------------------------------ media → frames
/** Where the media lands on the 320x170 screen. offsetX/Y (-1..1) slide it across the overflow. */
export function fittedRect(sw: number, sh: number, p: WpProject) {
  const cover = Math.max(W / sw, H / sh),
    contain = Math.min(W / sw, H / sh);
  const s = (p.fit === "cover" ? cover : contain) * p.zoom;
  const w = sw * s,
    h = sh * s;
  return { x: (W - w) / 2 + (p.offsetX * Math.abs(W - w)) / 2, y: (H - h) / 2 + (p.offsetY * Math.abs(H - h)) / 2, w, h };
}

function drawFitted(ctx: CanvasRenderingContext2D, src: CanvasImageSource, sw: number, sh: number, p: WpProject) {
  ctx.fillStyle = p.bg;
  ctx.fillRect(0, 0, W, H);
  const r = fittedRect(sw, sh, p);
  ctx.imageSmoothingQuality = "high";
  ctx.drawImage(src, r.x, r.y, r.w, r.h);
}

/** The frame showing at time t (ms). */
export function frameAt(media: Media, t: number) {
  const total = media.sources.reduce((a, s) => a + (s.delay || 100), 0);
  let k = media.sources.length > 1 ? t % total : 0;
  for (const f of media.sources) {
    if (k < (f.delay || 100)) return f;
    k -= f.delay || 100;
  }
  return media.sources[0];
}

export interface Media {
  kind: "image" | "animation" | "video";
  sources: { src: CanvasImageSource; w: number; h: number; delay: number }[];
}

/** Decodes an image, animated GIF/WebP or a video into source frames (≤15 fps, max 96). */
export async function loadMedia(file: File, onProgress?: (p: number) => void): Promise<Media> {
  if (file.type.startsWith("video/")) return loadVideo(file, onProgress);
  const ID = (globalThis as any).ImageDecoder;
  if (ID && (file.type === "image/gif" || file.type === "image/webp" || file.type === "image/png")) {
    const dec = new ID({ data: await file.arrayBuffer(), type: file.type });
    await dec.tracks.ready;
    const count: number = dec.tracks.selectedTrack?.frameCount ?? 1;
    if (count > 1) {
      // keep the original timing, but drop frames that come faster than ~15 fps (their time goes to the kept one)
      const out: Media["sources"] = [];
      let since = Infinity;
      const total = Math.min(count, 600);
      for (let i = 0; i < total && out.length <= MAX_FRAMES; i++) {
        const { image } = await dec.decode({ frameIndex: i });
        const delay = Math.max(20, (image.duration ?? 100000) / 1000);
        if (since >= MIN_DELAY || !out.length) {
          const bmp = await createImageBitmap(image);
          out.push({ src: bmp, w: bmp.width, h: bmp.height, delay });
          since = delay;
        } else {
          out[out.length - 1].delay += delay;
          since += delay;
        }
        image.close();
        onProgress?.((i + 1) / total);
      }
      if (out.length > MAX_FRAMES) out.length = MAX_FRAMES;
      return { kind: "animation", sources: out };
    }
  }
  const bmp = await createImageBitmap(file);
  return { kind: "image", sources: [{ src: bmp, w: bmp.width, h: bmp.height, delay: 0 }] };
}

async function loadVideo(file: File, onProgress?: (p: number) => void): Promise<Media> {
  const v = document.createElement("video");
  v.muted = true;
  v.src = URL.createObjectURL(file);
  await new Promise((r, j) => {
    v.onloadeddata = r;
    v.onerror = () => j(new Error("This video format isn't supported"));
  });
  const dur = Math.min(v.duration || 1, 8); // first 8 seconds at most
  const fps = Math.min(12, MAX_FRAMES / dur);
  const n = Math.max(1, Math.min(MAX_FRAMES, Math.floor(dur * fps)));
  const out: Media["sources"] = [];
  for (let i = 0; i < n; i++) {
    v.currentTime = i / fps;
    await new Promise((r) => (v.onseeked = r));
    const bmp = await createImageBitmap(v);
    out.push({ src: bmp, w: bmp.width, h: bmp.height, delay: 1000 / fps });
    onProgress?.((i + 1) / n);
  }
  URL.revokeObjectURL(v.src);
  return { kind: "video", sources: out };
}

/** Renders the background frames (without layers – the device draws text live). */
export function renderFrames(media: Media | null, p: WpProject): Frame[] {
  const c = document.createElement("canvas");
  c.width = W;
  c.height = H;
  const ctx = c.getContext("2d", { willReadFrequently: true })!;
  const list = media?.sources.length ? media.sources : [null];
  return list.map((s) => {
    if (s) drawFitted(ctx, s.src, s.w, s.h, p);
    else {
      ctx.fillStyle = p.bg;
      ctx.fillRect(0, 0, W, H);
    }
    return { rgba: ctx.getImageData(0, 0, W, H).data, delay: Math.round(s?.delay ?? 0) };
  });
}

export function drawPreviewBackground(ctx: CanvasRenderingContext2D, media: Media | null, p: WpProject, t: number) {
  if (!media?.sources.length) {
    ctx.fillStyle = p.bg;
    ctx.fillRect(0, 0, W, H);
    return;
  }
  const s = frameAt(media, t);
  drawFitted(ctx, s.src, s.w, s.h, p);
}

// ------------------------------------------------------------------ layer text (mirrors firmware)
const DAYS = ["Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"];
const MONTHS = ["January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"];
export function layerText(l: WpLayer, now: Date, clock24: boolean): string {
  if (l.type === "text") return l.text;
  const p2 = (n: number) => String(n).padStart(2, "0");
  if (l.type === "time") {
    if (l.format === 1) return `${p2(now.getHours())}:${p2(now.getMinutes())}:${p2(now.getSeconds())}`;
    const h12 = l.format === 2 || (l.format === 0 && !clock24);
    if (h12) return `${now.getHours() % 12 || 12}:${p2(now.getMinutes())}`;
    return `${p2(now.getHours())}:${p2(now.getMinutes())}`;
  }
  switch (l.format) {
    case 0:
      return DAYS[now.getDay()];
    case 1:
      return `${MONTHS[now.getMonth()]} ${now.getDate()}`;
    case 3:
      return `${now.getDate()}.${now.getMonth() + 1}.${now.getFullYear()}`;
    default:
      return `${DAYS[now.getDay()]}, ${MONTHS[now.getMonth()]} ${now.getDate()}`;
  }
}

// ------------------------------------------------------------------ encoding
/** QOI encoder over 3 byte-channels per pixel. `magic` is "qoif" (plain) or "qoid" (delta vs the previous frame). */
function qoiEncode(px: Uint8Array, w: number, h: number, magic: string): Uint8Array {
  const out = new Uint8Array(14 + w * h * 4 + 8);
  let p = 0;
  const put32 = (v: number) => {
    out[p++] = (v >>> 24) & 255;
    out[p++] = (v >>> 16) & 255;
    out[p++] = (v >>> 8) & 255;
    out[p++] = v & 255;
  };
  for (let i = 0; i < 4; i++) out[i] = magic.charCodeAt(i);
  p = 4;
  put32(w);
  put32(h);
  out[p++] = 3;
  out[p++] = 0;
  const index = new Uint8Array(64 * 3);
  // QOI's index starts as transparent black, which our RGB-only pixels must never match
  const used = new Uint8Array(64);
  let pr = 0,
    pg = 0,
    pb = 0,
    run = 0;
  const n = w * h;
  for (let i = 0; i < n; i++) {
    const r = px[i * 3],
      g = px[i * 3 + 1],
      b = px[i * 3 + 2];
    if (r === pr && g === pg && b === pb) {
      run++;
      if (run === 62 || i === n - 1) {
        out[p++] = 0xc0 | (run - 1);
        run = 0;
      }
      continue;
    }
    if (run > 0) {
      out[p++] = 0xc0 | (run - 1);
      run = 0;
    }
    const hi = (r * 3 + g * 5 + b * 7 + 255 * 11) % 64;
    if (used[hi] && index[hi * 3] === r && index[hi * 3 + 1] === g && index[hi * 3 + 2] === b) {
      out[p++] = hi;
    } else {
      used[hi] = 1;
      index[hi * 3] = r;
      index[hi * 3 + 1] = g;
      index[hi * 3 + 2] = b;
      const vr = ((r - pr + 384) & 255) - 128,
        vg = ((g - pg + 384) & 255) - 128,
        vb = ((b - pb + 384) & 255) - 128;
      const vgr = vr - vg,
        vgb = vb - vg;
      if (vr > -3 && vr < 2 && vg > -3 && vg < 2 && vb > -3 && vb < 2) {
        out[p++] = 0x40 | ((vr + 2) << 4) | ((vg + 2) << 2) | (vb + 2);
      } else if (vgr > -9 && vgr < 8 && vg > -33 && vg < 32 && vgb > -9 && vgb < 8) {
        out[p++] = 0x80 | (vg + 32);
        out[p++] = ((vgr + 8) << 4) | (vgb + 8);
      } else {
        out[p++] = 0xfe;
        out[p++] = r;
        out[p++] = g;
        out[p++] = b;
      }
    }
    pr = r;
    pg = g;
    pb = b;
  }
  out.set([0, 0, 0, 0, 0, 0, 0, 1], p);
  p += 8;
  return out.slice(0, p);
}

/** RGBA → 5/6/5-bit channel values (what the screen can show). */
function to565(rgba: Uint8ClampedArray) {
  const n = rgba.length / 4;
  const c = new Uint8Array(n * 3);
  for (let i = 0; i < n; i++) {
    c[i * 3] = rgba[i * 4] >> 3;
    c[i * 3 + 1] = rgba[i * 4 + 1] >> 2;
    c[i * 3 + 2] = rgba[i * 4 + 2] >> 3;
  }
  return c;
}

/** Encodes one frame the smallest way: plain QOI, QOI of the difference to the previous frame, or raw RGB565. */
function encodeFrame(cur: Uint8Array, prev: Uint8Array | null): Uint8Array {
  const n = cur.length / 3;
  const key = new Uint8Array(cur.length);
  for (let i = 0; i < n; i++) {
    key[i * 3] = cur[i * 3] << 3;
    key[i * 3 + 1] = cur[i * 3 + 1] << 2;
    key[i * 3 + 2] = cur[i * 3 + 2] << 3;
  }
  let best = qoiEncode(key, W, H, "qoif");
  if (prev) {
    const d = new Uint8Array(cur.length);
    for (let i = 0; i < cur.length; i++) d[i] = (cur[i] - prev[i]) & 255; // unchanged pixels → 0 → long runs
    const q = qoiEncode(d, W, H, "qoid");
    if (q.length < best.length) best = q;
  }
  if (best.length > 4 + n * 2) {
    const raw = new Uint8Array(4 + n * 2);
    raw.set([0x72, 0x35, 0x36, 0x35], 0); // "r565"
    for (let i = 0; i < n; i++) {
      const v = (cur[i * 3] << 11) | (cur[i * 3 + 1] << 5) | cur[i * 3 + 2];
      raw[4 + i * 2] = v & 255;
      raw[5 + i * 2] = v >> 8;
    }
    best = raw;
  }
  return best;
}

function hex565(c: string) {
  const v = parseInt(c.replace("#", ""), 16) || 0;
  const r = (v >> 16) & 255,
    g = (v >> 8) & 255,
    b = v & 255;
  return ((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3);
}

/** The DWP1 file the firmware stores and plays. */
/** Largest file Deck accepts (it also has to fit in its flash storage). */
export const MAX_FILE = 1_500_000;

/** Builds the file, dropping every other frame (keeping the speed) until it fits. */
export function buildFitting(frames: Frame[], p: WpProject): { file: Uint8Array; frames: number; dropped: boolean } {
  // frames that look the same on the screen become one, longer frame
  const uniq: Frame[] = [];
  let last: Uint8Array | null = null;
  for (const f of frames) {
    const c = to565(f.rgba);
    if (last && uniq.length && c.length === last.length && c.every((v, i) => v === last![i])) {
      uniq[uniq.length - 1] = { ...uniq[uniq.length - 1], delay: uniq[uniq.length - 1].delay + f.delay };
    } else uniq.push(f);
    last = c;
  }
  frames = uniq;
  let fs = frames;
  for (;;) {
    const file = buildFile(fs, p);
    if (file.length <= MAX_FILE || fs.length <= 1) return { file, frames: fs.length, dropped: fs !== frames };
    const next: Frame[] = [];
    for (let i = 0; i < fs.length; i += 2) next.push({ rgba: fs[i].rgba, delay: fs[i].delay + (fs[i + 1]?.delay ?? 0) });
    fs = next;
  }
}

export function buildFile(frames: Frame[], p: WpProject): Uint8Array {
  let prev: Uint8Array | null = null;
  const blobs = frames.map((f) => {
    const c = to565(f.rgba);
    const b = encodeFrame(c, prev);
    prev = c;
    return b;
  });
  const enc = new TextEncoder();
  const layerBytes = p.layers.map((l) => {
    const t = enc.encode(l.text).slice(0, 120);
    const b = new Uint8Array(15 + t.length);
    const dv = new DataView(b.buffer);
    b[0] = l.type === "time" ? 1 : l.type === "date" ? 2 : 0;
    b[1] = l.font;
    b[2] = deviceSize(l.font, l.size);
    b[3] = l.align;
    dv.setInt16(4, Math.round(l.x), true);
    dv.setInt16(6, Math.round(l.y), true);
    dv.setUint32(8, parseInt(l.color.replace("#", ""), 16) || 0xffffff, true);
    b[12] = l.shadow ? 1 : 0;
    b[13] = l.format;
    b[14] = t.length;
    b.set(t, 15);
    return b;
  });
  const headLen = 10 + frames.length * 6;
  const total = headLen + layerBytes.reduce((a, b) => a + b.length, 0) + blobs.reduce((a, b) => a + b.length, 0);
  const out = new Uint8Array(total);
  const dv = new DataView(out.buffer);
  out.set([0x44, 0x57, 0x50, 0x31], 0); // DWP1
  dv.setUint16(4, frames.length, true);
  out[6] = p.layers.length;
  out[7] = 0;
  dv.setUint16(8, hex565(p.bg), true);
  let o = 10;
  frames.forEach((f, i) => {
    dv.setUint16(o, Math.min(65535, f.delay), true);
    dv.setUint32(o + 2, blobs[i].length, true);
    o += 6;
  });
  for (const b of layerBytes) {
    out.set(b, o);
    o += b.length;
  }
  for (const b of blobs) {
    out.set(b, o);
    o += b.length;
  }
  return out;
}
