import { invoke } from "@tauri-apps/api/core";
import { ESPLoader, Transport } from "esptool-js";
import { api, sleep, type PortInfo } from "./api";

export type FlashStage = "connect" | "erase" | "write" | "verify" | "restart";

function toBinaryString(buf: Uint8Array): string {
  let s = "";
  const CH = 0x8000;
  for (let i = 0; i < buf.length; i += CH) s += String.fromCharCode(...buf.subarray(i, i + CH));
  return s;
}

/**
 * esptool-js Transport that talks to the Rust serial commands directly.
 * The stock Web Serial transport races reader.read() against timeouts, which leaves
 * orphaned reads that swallow bytes; here every read is a bounded call, so nothing is lost.
 */
class TauriTransport extends Transport {
  private path: string;
  private log: (s: string) => void;
  constructor(path: string, vid: number, pid: number, log: (s: string) => void) {
    const dev = {
      getInfo: () => ({ usbVendorId: vid, usbProductId: pid }),
      setSignals: (s: { dataTerminalReady?: boolean; requestToSend?: boolean }) =>
        invoke("serial_signals", { dtr: s.dataTerminalReady ?? null, rts: s.requestToSend ?? null }),
      readable: null,
      writable: null,
      open: async () => {},
      close: async () => {},
    };
    super(dev as any, false);
    this.path = path;
    this.log = log;
    (this as any).buffer = new Uint8Array(0);
  }

  async connect(baud = 115200) {
    await invoke("serial_open", { path: this.path, baud });
    this.baudrate = baud;
    (this as any).buffer = new Uint8Array(0);
  }

  async disconnect() {
    await invoke("serial_close");
  }

  async write(data: Uint8Array) {
    const out = this.slipWriter(data);
    await invoke("serial_write", { data: Array.from(out) });
  }

  async newRead(numBytes: number, timeout: number): Promise<Uint8Array> {
    const end = Date.now() + timeout;
    let buf: Uint8Array = (this as any).buffer;
    while (buf.length < numBytes) {
      const left = end - Date.now();
      if (left <= 0) break;
      let chunk: ArrayBuffer;
      try {
        chunk = await invoke<ArrayBuffer>("serial_read", { timeoutMs: Math.min(left, 200) });
      } catch {
        break;
      }
      if (chunk.byteLength) {
        const n = new Uint8Array(buf.length + chunk.byteLength);
        n.set(buf);
        n.set(new Uint8Array(chunk), buf.length);
        buf = n;
      }
    }
    const out = buf.slice(0, numBytes);
    (this as any).buffer = buf.slice(numBytes);
    return out;
  }

  async flushInput() {
    (this as any).buffer = new Uint8Array(0);
    try {
      await invoke<ArrayBuffer>("serial_read", { timeoutMs: 0 });
    } catch {}
  }

  async flushOutput() {
    (this as any).buffer = new Uint8Array(0);
  }

  trace(message: string) {
    this.log(message);
  }
}

// ESP32-S3: RTC_CNTL_OPTION1_REG.FORCE_DOWNLOAD_BOOT. Our firmware sets it to enter the ROM
// loader without buttons; it survives resets, so it must be cleared or the board would boot
// straight back into download mode.
const RTC_CNTL_OPTION1_REG = 0x6000812c;
async function clearForceDownload(loader: ESPLoader, log: (s: string) => void) {
  try {
    await loader.writeReg(RTC_CNTL_OPTION1_REG, 0);
  } catch (e) {
    log("Couldn't clear download flag: " + e);
  }
}

// RTC watchdog reset (same as esptool does for the ESP32-S3): a full system reset that boots the
// firmware regardless of USB line states. Used instead of the RTS pulse, which isn't reliable here.
const RTC_CNTL_WDTCONFIG0_REG = 0x60008098;
const RTC_CNTL_WDTCONFIG1_REG = 0x6000809c;
const RTC_CNTL_WDTWPROTECT_REG = 0x600080b0;
const RTC_CNTL_WDT_WKEY = 0x50d83aa1;
async function restartChip(loader: ESPLoader, log: (s: string) => void) {
  await clearForceDownload(loader, log);
  try {
    await loader.writeReg(RTC_CNTL_WDTWPROTECT_REG, RTC_CNTL_WDT_WKEY);
    await loader.writeReg(RTC_CNTL_WDTCONFIG1_REG, 5000);
    await Promise.race([
      loader.writeReg(RTC_CNTL_WDTCONFIG0_REG, ((1 << 31) | (5 << 28) | (1 << 8) | 2) >>> 0),
      sleep(500),
    ]);
    log("Restarted via watchdog.");
  } catch (e) {
    log("Watchdog restart failed (" + e + "), using RTS.");
    await loader.after("hard_reset");
  }
}

/** Gets a board that is sitting in the ROM loader back into its normal firmware. */
export async function rebootToApp(port: PortInfo, log: (s: string) => void = () => {}) {
  const transport = new TauriTransport(port.path, port.vid, port.pid, log);
  const loader = new ESPLoader({ transport, baudrate: 115200, romBaudrate: 115200, terminal: { clean() {}, writeLine() {}, write() {} } });
  try {
    await Promise.race([loader.main("no_reset"), sleep(8000).then(() => Promise.reject(new Error("timeout")))]);
    await restartChip(loader, log);
  } finally {
    try {
      await transport.disconnect();
    } catch {}
  }
}

/** Installs the bundled Deck firmware image at 0x0. */
export async function flashDeck(
  port: PortInfo,
  onStage: (s: FlashStage, pct: number) => void,
  log: (s: string) => void = () => {},
  inBootloader = false,
): Promise<void> {
  onStage("connect", 0);
  const image = new Uint8Array(await api.firmwareImage("full"));
  log(`Firmware ${(image.length / 1024).toFixed(0)} kB → ${port.path} (${port.vid.toString(16)}:${port.pid.toString(16)})`);
  const transport = new TauriTransport(port.path, port.vid, port.pid, log);
  let line = "";
  const loader = new ESPLoader({
    transport,
    baudrate: 921600,
    romBaudrate: 115200,
    debugLogging: true,
    terminal: {
      clean() {},
      writeLine(d: string) {
        log(line + d);
        line = "";
      },
      write(d: string) {
        line += d;
        if (d.includes("\n")) {
          log(line.trim());
          line = "";
        }
      },
    },
  });
  try {
    const connect = async () => {
      if (inBootloader) {
        try {
          return await loader.main("no_reset");
        } catch (e) {
          log("No-reset connect failed, trying a reset: " + e);
        }
      }
      return await loader.main("default_reset");
    };
    const chip = await Promise.race([
      connect(),
      sleep(120000).then(() => {
        throw new Error("The board isn't responding to the install request.");
      }),
    ]);
    log("Chip: " + chip);
    onStage("write", 0);
    await loader.writeFlash({
      fileArray: [{ data: toBinaryString(image), address: 0x0 }],
      flashSize: "keep",
      flashMode: "keep",
      flashFreq: "keep",
      eraseAll: false,
      compress: true,
      reportProgress: (_i: number, written: number, total: number) => {
        const p = Math.round((written / total) * 100);
        onStage(p >= 100 ? "verify" : "write", p);
      },
    });
    log("Write complete, restarting.");
    onStage("restart", 100);
    await restartChip(loader, log);
  } finally {
    try {
      await transport.disconnect();
    } catch {}
  }
  await sleep(500);
}
