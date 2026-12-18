// A Web-Serial-compatible port backed by Tauri commands, so esptool-js can run inside the app
// (WebView2 has no Web Serial). Also hosts the Deck USB setup protocol.
import { invoke } from "@tauri-apps/api/core";
import { sleep } from "./api";

export class TauriSerialPort {
  readable: ReadableStream<Uint8Array> | null = null;
  writable: WritableStream<Uint8Array> | null = null;
  private open_ = false;

  constructor(
    public path: string,
    private vid: number,
    private pid: number,
  ) {}

  getInfo() {
    return { usbVendorId: this.vid, usbProductId: this.pid };
  }

  async open(opts: { baudRate: number }) {
    await invoke("serial_open", { path: this.path, baud: opts.baudRate ?? 115200 });
    this.open_ = true;
    let cancelled = false;
    this.readable = new ReadableStream<Uint8Array>({
      pull: async (controller) => {
        while (!cancelled) {
          let buf: ArrayBuffer;
          try {
            buf = await invoke<ArrayBuffer>("serial_read", { timeoutMs: 60 });
          } catch (e) {
            // port gone (device reset); end the stream quietly
            controller.close();
            cancelled = true;
            return;
          }
          if (buf && buf.byteLength) {
            controller.enqueue(new Uint8Array(buf));
            return;
          }
        }
      },
      cancel: () => {
        cancelled = true;
      },
    });
    this.writable = new WritableStream<Uint8Array>({
      write: async (chunk) => {
        await invoke("serial_write", { data: Array.from(chunk) });
      },
    });
  }

  async setSignals(s: { dataTerminalReady?: boolean; requestToSend?: boolean }) {
    await invoke("serial_signals", { dtr: s.dataTerminalReady ?? null, rts: s.requestToSend ?? null });
  }

  async close() {
    if (!this.open_) return;
    this.open_ = false;
    try {
      await this.readable?.cancel();
    } catch {}
    this.readable = null;
    this.writable = null;
    await invoke("serial_close");
  }
}

/** Line-based JSON protocol spoken by the Deck firmware over USB. */
export class DeckUsb {
  private buf = "";
  private opened = false;

  constructor(public path: string) {}

  async open() {
    await invoke("serial_open", { path: this.path, baud: 115200 });
    // DTR high / RTS low = "terminal attached", never triggers a reset
    await invoke("serial_signals", { dtr: true, rts: false });
    this.opened = true;
    this.buf = "";
  }

  async close() {
    if (!this.opened) return;
    this.opened = false;
    await invoke("serial_close");
  }

  /** Sends a command and waits for the matching `@deck {...}` reply. */
  async request<T = any>(cmd: Record<string, unknown>, timeoutMs = 2500): Promise<T> {
    const dec = new TextDecoder();
    await invoke("serial_write", { data: Array.from(new TextEncoder().encode("\n" + JSON.stringify(cmd) + "\n")) });
    const end = Date.now() + timeoutMs;
    while (Date.now() < end) {
      const chunk = await invoke<ArrayBuffer>("serial_read", { timeoutMs: 100 });
      if (chunk.byteLength) this.buf += dec.decode(chunk, { stream: true });
      let idx: number;
      while ((idx = this.buf.indexOf("\n")) >= 0) {
        const line = this.buf.slice(0, idx).trim();
        this.buf = this.buf.slice(idx + 1);
        const at = line.indexOf("@deck ");
        if (at < 0) continue;
        try {
          const msg = JSON.parse(line.slice(at + 6));
          if (msg.re === cmd.cmd) return msg as T;
        } catch {}
      }
    }
    throw new Error("timeout");
  }

  /** Restarts the board through the USB-JTAG reset line (no buttons needed). */
  async reset() {
    await invoke("serial_signals", { dtr: false, rts: true });
    await sleep(150);
    await invoke("serial_signals", { dtr: false, rts: false });
    this.buf = "";
  }

  /** Probes for Deck firmware a few times (the board may still be booting). */
  async probe(tries = 3): Promise<any | null> {
    for (let i = 0; i < tries; i++) {
      try {
        return await this.request({ cmd: "info" }, 1200);
      } catch {
        await sleep(300);
      }
    }
    return null;
  }
}
