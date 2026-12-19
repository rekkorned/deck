//! Link to the Deck over WiFi (WebSocket), discovery, OTA and live screen mirroring.
use crate::config::ConfigState;
use crate::media::{Art, ART};
use base64::Engine;
use futures_util::{SinkExt, StreamExt};
use serde::Serialize;
use serde_json::{json, Value};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};
use tauri::{AppHandle, Emitter, Manager};
use tokio::sync::mpsc::{unbounded_channel, UnboundedReceiver, UnboundedSender};
use tokio_tungstenite::tungstenite::Message;

pub const DISCOVERY_PORT: u16 = 47811;
const SCREEN_W: usize = 320;
const SCREEN_H: usize = 170;

pub enum Msg {
    Text(String),
    Bin(Vec<u8>),
}

#[derive(Serialize, Clone, Default, Debug)]
#[serde(rename_all = "camelCase")]
pub struct Status {
    pub connected: bool,
    pub ip: String,
    pub fw: String,
    pub mac: String,
    pub app: String,
}

#[derive(Default)]
pub struct Cache {
    pub media: Option<Value>,
    pub weather: Option<Value>,
    pub art: Option<Art>,
}

pub struct Hub {
    pub out: UnboundedSender<Msg>,
    pub status: Mutex<Status>,
    pub cache: Mutex<Cache>,
    pub ota: Mutex<Option<UnboundedSender<Value>>>,
    pub shot: AtomicBool,
    pub media_ctl: Mutex<std::sync::mpsc::Sender<String>>,
}

impl Hub {
    pub fn new(media_ctl: std::sync::mpsc::Sender<String>) -> (Arc<Self>, UnboundedReceiver<Msg>) {
        let (tx, rx) = unbounded_channel();
        let hub = Arc::new(Self {
            out: tx,
            status: Mutex::new(Status::default()),
            cache: Mutex::new(Cache::default()),
            ota: Mutex::new(None),
            shot: AtomicBool::new(false),
            media_ctl: Mutex::new(media_ctl),
        });
        (hub, rx)
    }

    pub fn connected(&self) -> bool {
        self.status.lock().unwrap().connected
    }

    pub fn send_json(&self, v: &Value) {
        let _ = self.out.send(Msg::Text(v.to_string()));
    }

    pub fn send_art(&self, art: &Art) {
        let row_bytes = (ART * 2) as usize;
        let rows_per = 28usize;
        for row in (0..ART as usize).step_by(rows_per) {
            let end = ((row + rows_per) * row_bytes).min(art.rgb565.len());
            let mut b = Vec::with_capacity(3 + end - row * row_bytes);
            b.push(1u8);
            b.push((row & 0xFF) as u8);
            b.push((row >> 8) as u8);
            b.extend_from_slice(&art.rgb565[row * row_bytes..end]);
            let _ = self.out.send(Msg::Bin(b));
        }
    }
}

fn set_status(app: &AppHandle, hub: &Hub, f: impl FnOnce(&mut Status)) {
    let s = {
        let mut st = hub.status.lock().unwrap();
        f(&mut st);
        st.clone()
    };
    let _ = app.emit("device-status", s);
}

// ------------------------------------------------------------------ discovery
#[derive(Serialize, Clone, Debug)]
#[serde(rename_all = "camelCase")]
pub struct Found {
    pub ip: String,
    pub mac: String,
    pub fw: String,
    pub ssid: String,
}

pub async fn discover(wait: Duration) -> Vec<Found> {
    let mut out: Vec<Found> = vec![];
    let Ok(sock) = tokio::net::UdpSocket::bind("0.0.0.0:0").await else { return out };
    let _ = sock.set_broadcast(true);
    let deadline = Instant::now() + wait;
    let mut buf = [0u8; 512];
    let mut next_ping = Instant::now();
    while Instant::now() < deadline {
        if Instant::now() >= next_ping {
            let _ = sock.send_to(b"DECK?", ("255.255.255.255", DISCOVERY_PORT)).await;
            next_ping = Instant::now() + Duration::from_millis(400);
        }
        let left = deadline.saturating_duration_since(Instant::now()).min(Duration::from_millis(200));
        if let Ok(Ok((n, from))) = tokio::time::timeout(left, sock.recv_from(&mut buf)).await {
            if let Ok(v) = serde_json::from_slice::<Value>(&buf[..n]) {
                if v.get("deck").is_some() {
                    let f = Found {
                        ip: v["ip"].as_str().filter(|s| !s.is_empty()).map(String::from).unwrap_or(from.ip().to_string()),
                        mac: v["mac"].as_str().unwrap_or("").into(),
                        fw: v["fw"].as_str().unwrap_or("").into(),
                        ssid: v["ssid"].as_str().unwrap_or("").into(),
                    };
                    if !out.iter().any(|o| o.mac == f.mac) {
                        out.push(f);
                    }
                }
            }
        }
    }
    out
}

// ------------------------------------------------------------------ link task
pub async fn run(app: AppHandle, hub: Arc<Hub>, mut rx: UnboundedReceiver<Msg>) {
    let mut fails = 0u32;
    loop {
        let cfg = app.state::<ConfigState>().get();
        let Some(dev) = cfg.device.clone().filter(|d| !d.ip.is_empty() || !d.mac.is_empty()) else {
            while rx.try_recv().is_ok() {}
            tokio::time::sleep(Duration::from_millis(700)).await;
            continue;
        };
        let url = format!("ws://{}:81/", dev.ip);
        let res = tokio::time::timeout(Duration::from_secs(4), tokio_tungstenite::connect_async(url.as_str())).await;
        match res {
            Ok(Ok((ws, _))) => {
                fails = 0;
                let started = Instant::now();
                crate::diag::log(&app, format!("ws connected {}", dev.ip));
                let why = session(&app, &hub, ws, &mut rx, &dev.ip).await;
                crate::diag::log(&app, format!("ws closed after {:.1}s: {why}", started.elapsed().as_secs_f32()));
                set_status(&app, &hub, |s| s.connected = false);
            }
            other => {
                fails += 1;
                if fails <= 3 || fails % 20 == 0 {
                    let e = match other { Ok(Err(e)) => e.to_string(), _ => "timeout".into() };
                    crate::diag::log(&app, format!("ws connect {} failed: {e}", dev.ip));
                }
                // The IP may have changed (DHCP). Look for our device by MAC.
                if fails % 2 == 0 {
                    let found = discover(Duration::from_millis(1500)).await;
                    if let Some(f) = found.iter().find(|f| dev.mac.is_empty() || f.mac.eq_ignore_ascii_case(&dev.mac)) {
                        if f.ip != dev.ip {
                            let ip = f.ip.clone();
                            app.state::<ConfigState>().update(|c| {
                                if let Some(d) = c.device.as_mut() {
                                    d.ip = ip;
                                }
                            });
                            continue;
                        }
                    }
                }
                while rx.try_recv().is_ok() {}
                tokio::time::sleep(Duration::from_millis(if fails < 5 { 1500 } else { 4000 })).await;
            }
        }
    }
}

type Ws = tokio_tungstenite::WebSocketStream<tokio_tungstenite::MaybeTlsStream<tokio::net::TcpStream>>;

async fn session(app: &AppHandle, hub: &Arc<Hub>, ws: Ws, rx: &mut UnboundedReceiver<Msg>, ip: &str) -> String {
    let (mut write, mut read) = ws.split();
    while rx.try_recv().is_ok() {}
    crate::widgetstore::reset_session(app);
    set_status(app, hub, |s| {
        s.connected = true;
        s.ip = ip.to_string();
    });

    // Initial sync: settings + whatever is playing right now.
    let cfg = app.state::<ConfigState>().get();
    let mut first = vec![Message::Text(cfg.device_message().to_string().into())];
    {
        let c = hub.cache.lock().unwrap();
        if let Some(m) = &c.media {
            first.push(Message::Text(m.to_string().into()));
        }
        if let Some(w) = &c.weather {
            first.push(Message::Text(w.to_string().into()));
        }
    }
    for m in first {
        if let Err(e) = write.send(m).await {
            return format!("initial send: {e}");
        }
    }
    if let Some(art) = hub.cache.lock().unwrap().art.clone() {
        hub.send_art(&art);
    }

    let mut shot_buf = vec![0u8; SCREEN_W * SCREEN_H * 2];
    let mut shot_pending: Option<Instant> = None;
    let mut last_shot = Instant::now();
    let mut tick = tokio::time::interval(Duration::from_millis(500));
    let mut last_rx = Instant::now();
    let mut pongs = false;
    let mut last_ping = Instant::now();

    loop {
        tokio::select! {
            m = rx.recv() => {
                let Some(m) = m else { return "channel closed".into() };
                let msg = match m { Msg::Text(s) => Message::Text(s.into()), Msg::Bin(b) => Message::Binary(b.into()) };
                if let Err(e) = write.send(msg).await { return format!("send: {e}"); }
            }
            r = read.next() => {
                last_rx = Instant::now();
                match r {
                    Some(Ok(Message::Text(t))) => {
                        let Ok(v) = serde_json::from_str::<Value>(t.as_str()) else { continue };
                        match v["t"].as_str().unwrap_or("") {
                            "hello" => {
                                crate::diag::log(app, format!("hello {}", v));
                                let fw = v["fw"].as_str().unwrap_or("").to_string();
                                let mac = v["mac"].as_str().unwrap_or("").to_string();
                                let appid = v["app"].as_str().unwrap_or("").to_string();
                                if let Some(h) = v["wp"].as_u64() { check_wallpaper(app, hub, h); }
                                if let Some(c) = v["crash"].as_str() { crate::diag::log(app, format!("Deck crashed last time: {c}")); }
                                let (fw2, mac2) = (fw.clone(), mac.clone());
                                set_status(app, hub, |s| { s.fw = fw; s.mac = mac; s.app = appid; });
                                app.state::<ConfigState>().update(|c| if let Some(d) = c.device.as_mut() {
                                    d.fw = fw2;
                                    if !mac2.is_empty() { d.mac = mac2; }
                                });
                            }
                            "pong" => { pongs = true; }
                            "audio_sub" => crate::audio::subscribe(),
                            "widgets" => {
                                let list = v["list"].as_array().cloned().unwrap_or_default();
                                crate::widgetstore::on_device_list(app, hub, list);
                            }
                            "widget_result" => {
                                if v["ok"] != true {
                                    let e = v["err"].as_str().unwrap_or("").to_string();
                                    crate::diag::log(app, format!("widget install failed: {e}"));
                                    let _ = app.emit("widget-error", e);
                                }
                            }
                            "btn" => {
                                let a = v["action"].as_str().unwrap_or("").to_string();
                                let _ = hub.media_ctl.lock().unwrap().send(a);
                            }
                            "ota" | "ota_done" | "wp_ack" | "wp_done" => {
                                if let Some(tx) = hub.ota.lock().unwrap().as_ref() { let _ = tx.send(v); }
                            }
                            _ => {}
                        }
                    }
                    Some(Ok(Message::Binary(b))) => {
                        if b.len() > 3 && b[0] == 3 {
                            let row = b[1] as usize | ((b[2] as usize) << 8);
                            let off = row * SCREEN_W * 2;
                            let n = (b.len() - 3).min(shot_buf.len().saturating_sub(off));
                            shot_buf[off..off + n].copy_from_slice(&b[3..3 + n]);
                            if off + n >= shot_buf.len() {
                                shot_pending = None;
                                last_shot = Instant::now();
                                let s = base64::engine::general_purpose::STANDARD.encode(&shot_buf);
                                let _ = app.emit("device-shot", s);
                            }
                        }
                    }
                    Some(Ok(Message::Close(f))) => return format!("closed by device: {f:?}"),
                    Some(Ok(_)) => {}
                    Some(Err(e)) => return format!("read: {e}"),
                    None => return "stream ended".into(),
                }
            }
            _ = tick.tick() => {
                if hub.shot.load(Ordering::Relaxed) {
                    let stale = shot_pending.map(|t| t.elapsed() > Duration::from_secs(3)).unwrap_or(true)
                        && last_shot.elapsed() > Duration::from_millis(700);
                    if stale {
                        shot_pending = Some(Instant::now());
                        if let Err(e) = write.send(Message::Text(json!({"t":"shot"}).to_string().into())).await { return format!("send shot: {e}"); }
                    }
                }
                if last_ping.elapsed() > Duration::from_secs(2) {
                    last_ping = Instant::now();
                    if let Err(e) = write.send(Message::Text(json!({"t":"ping"}).to_string().into())).await { return format!("send ping: {e}"); }
                }
                // older firmware doesn't answer pings; only treat long silence as a drop when it does
                if pongs && last_rx.elapsed() > Duration::from_secs(10) {
                    // device stopped answering (power loss, WiFi drop)
                    return "no answer for 10 s".into();
                }
            }
        }
    }
}

// ------------------------------------------------------------------ OTA
async fn wait(rx: &mut UnboundedReceiver<Value>, secs: u64) -> Option<Value> {
    tokio::time::timeout(Duration::from_secs(secs), rx.recv()).await.ok().flatten()
}

pub async fn ota(app: &AppHandle, hub: &Arc<Hub>, image: Vec<u8>) -> Result<(), String> {
    if !hub.connected() {
        return Err("Deck is not connected over WiFi".into());
    }
    let (tx, mut rx) = unbounded_channel::<Value>();
    *hub.ota.lock().unwrap() = Some(tx);
    let result = async {
        hub.send_json(&json!({"t":"ota_begin","size": image.len()}));
        let r = wait(&mut rx, 10).await.ok_or("The device is not responding")?;
        if r["ok"] != true {
            return Err(format!("Couldn't start the update: {}", r["err"].as_str().unwrap_or("")));
        }
        let total = image.len();
        let mut sent = 0usize;
        for chunk in image.chunks(8192) {
            let mut b = Vec::with_capacity(chunk.len() + 1);
            b.push(2u8);
            b.extend_from_slice(chunk);
            let _ = hub.out.send(Msg::Bin(b));
            let r = wait(&mut rx, 15).await.ok_or("The connection was interrupted")?;
            if r["ok"] != true {
                return Err("Writing to flash failed".into());
            }
            sent += chunk.len();
            let _ = app.emit("ota-progress", (sent as f64 / total as f64 * 100.0).round());
        }
        hub.send_json(&json!({"t":"ota_end"}));
        match wait(&mut rx, 20).await {
            Some(r) if r["ok"] != true => Err(format!("Verification failed: {}", r["err"].as_str().unwrap_or(""))),
            _ => Ok(()),
        }
    }
    .await;
    *hub.ota.lock().unwrap() = None;
    result
}

/// Sends a wallpaper file (DWP1) with per-chunk acknowledgements, reporting progress.
/// FNV-1a, the same check the firmware reports for the wallpaper it has in flash.
pub fn fnv(d: &[u8]) -> u32 {
    let mut h: u32 = 2166136261;
    for b in d {
        h = (h ^ *b as u32).wrapping_mul(16777619);
    }
    h
}

/// The last wallpaper sent to Deck, kept so it can be sent again if Deck lost it.
pub fn wallpaper_file(app: &AppHandle) -> Option<std::path::PathBuf> {
    app.path().app_config_dir().ok().map(|d| d.join("wallpaper.dwp"))
}

static LAST_WP_UPLOAD: Mutex<Option<Instant>> = Mutex::new(None);

/// Deck says which wallpaper it has saved; if it isn't ours (lost in a restart, or a save that
/// didn't finish), send it again in the background.
fn check_wallpaper(app: &AppHandle, hub: &Arc<Hub>, device_hash: u64) {
    let wants = app.state::<ConfigState>().get().apps.iter().any(|a| a == "wallpaper");
    let Some(path) = wallpaper_file(app) else { return };
    let Ok(data) = std::fs::read(&path) else { return };
    if !wants || fnv(&data) as u64 == device_hash || hub.ota.lock().unwrap().is_some() {
        return;
    }
    if LAST_WP_UPLOAD.lock().unwrap().is_some_and(|t| t.elapsed() < Duration::from_secs(90)) {
        return; // it may still be saving the last one
    }
    crate::diag::log(app, "wallpaper missing on Deck, sending it again");
    let (app, hub) = (app.clone(), hub.clone());
    tauri::async_runtime::spawn(async move {
        tokio::time::sleep(Duration::from_secs(3)).await;
        if let Err(e) = upload_wallpaper(&app, &hub, data).await {
            crate::diag::log(&app, format!("wallpaper resend failed: {e}"));
        }
    });
}

pub async fn upload_wallpaper(app: &AppHandle, hub: &Arc<Hub>, data: Vec<u8>) -> Result<(), String> {
    *LAST_WP_UPLOAD.lock().unwrap() = Some(Instant::now());
    if !hub.connected() {
        return Err("Deck isn't connected over WiFi".into());
    }
    let (tx, mut rx) = unbounded_channel::<Value>();
    *hub.ota.lock().unwrap() = Some(tx);
    let result = async {
        hub.send_json(&json!({"t":"wp_begin","size": data.len()}));
        let r = wait(&mut rx, 10).await.ok_or("Deck isn't responding")?;
        if r["ok"] != true {
            return Err("Deck doesn't have enough memory for this wallpaper".to_string());
        }
        let total = data.len();
        let mut sent = 0usize;
        for chunk in data.chunks(8192) {
            let mut b = Vec::with_capacity(chunk.len() + 1);
            b.push(4u8);
            b.extend_from_slice(chunk);
            let _ = hub.out.send(Msg::Bin(b));
            wait(&mut rx, 15).await.ok_or("The connection was interrupted")?;
            sent += chunk.len();
            let _ = app.emit("wallpaper-progress", (sent as f64 / total as f64 * 100.0).round());
        }
        hub.send_json(&json!({"t":"wp_end"}));
        // decoding and saving on the device can take a few seconds
        let mut done = None;
        for _ in 0..4 {
            match wait(&mut rx, 15).await {
                Some(v) if v["t"] == "wp_done" => {
                    done = Some(v);
                    break;
                }
                Some(_) => continue,
                None => break,
            }
        }
        let r = done.ok_or("Deck didn't confirm the wallpaper")?;
        if r["ok"] != true {
            return Err(format!("Deck couldn't use it: {}", r["err"].as_str().unwrap_or("")));
        }
        Ok(())
    }
    .await;
    *hub.ota.lock().unwrap() = None;
    result
}
