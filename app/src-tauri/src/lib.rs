mod audio;
mod config;
mod device;
mod diag;
mod media;
mod serial;
mod stats;
mod updater;
mod weather;
mod widgetstore;

use config::{Config, ConfigState};
use device::Hub;
use serde_json::json;
use std::sync::atomic::Ordering;
use std::sync::Arc;
use std::time::{Duration, Instant};
use tauri::menu::{Menu, MenuItem};
use tauri::path::BaseDirectory;
use tauri::tray::{MouseButton, MouseButtonState, TrayIconBuilder, TrayIconEvent};
use tauri::{AppHandle, Emitter, Manager, State, WindowEvent};

type HubState = Arc<Hub>;

// ------------------------------------------------------------------ commands
#[tauri::command]
fn get_config(cfg: State<'_, ConfigState>) -> Config {
    cfg.get()
}

#[tauri::command]
fn save_config(cfg: State<'_, ConfigState>, hub: State<'_, HubState>, config: Config) {
    let msg = config.device_message();
    cfg.set(config);
    hub.send_json(&msg);
}

#[tauri::command]
fn device_status(hub: State<'_, HubState>) -> device::Status {
    hub.status.lock().unwrap().clone()
}

#[tauri::command]
fn device_mirror(hub: State<'_, HubState>, on: bool) {
    hub.shot.store(on, Ordering::Relaxed);
}

#[tauri::command]
fn device_send(hub: State<'_, HubState>, msg: serde_json::Value) {
    hub.send_json(&msg);
}

#[tauri::command]
async fn device_discover() -> Vec<device::Found> {
    device::discover(Duration::from_millis(2500)).await
}

#[tauri::command]
async fn device_ota(app: AppHandle, hub: State<'_, HubState>) -> Result<(), String> {
    let img = read_firmware(&app, "deck-app.bin")?;
    device::ota(&app, hub.inner(), img).await
}

#[tauri::command]
fn media_control(hub: State<'_, HubState>, action: String) {
    let _ = hub.media_ctl.lock().unwrap().send(action);
}

fn read_firmware(app: &AppHandle, name: &str) -> Result<Vec<u8>, String> {
    if let Some(p) = updater::firmware_file(app, name) {
        if let Ok(b) = std::fs::read(&p) {
            return Ok(b);
        }
    }
    let p = app
        .path()
        .resolve(format!("resources/firmware/{name}"), BaseDirectory::Resource)
        .map_err(|e| e.to_string())?;
    std::fs::read(&p).map_err(|_| format!("Firmware file missing ({name})."))
}

#[tauri::command]
fn firmware_image(app: AppHandle, kind: String) -> Result<tauri::ipc::Response, String> {
    let name = if kind == "app" { "deck-app.bin" } else { "deck-full.bin" };
    Ok(tauri::ipc::Response::new(read_firmware(&app, name)?))
}

#[tauri::command]
fn firmware_version(app: AppHandle) -> String {
    read_firmware(&app, "version.txt")
        .map(|b| String::from_utf8_lossy(&b).trim().to_string())
        .unwrap_or_default()
}

/// Body: the DWP1 file. Uploads it to Deck and turns the Wallpaper app on.
#[tauri::command]
async fn wallpaper_upload(app: AppHandle, hub: State<'_, HubState>, request: tauri::ipc::Request<'_>) -> Result<(), String> {
    let tauri::ipc::InvokeBody::Raw(data) = request.body() else { return Err("expected binary body".into()) };
    let data = data.clone();
    device::upload_wallpaper(&app, hub.inner(), data.clone()).await?;
    if let Some(p) = device::wallpaper_file(&app) {
        let _ = std::fs::write(p, &data); // to send again if Deck ever loses it
    }
    let cfg = app.state::<ConfigState>().update(|c| {
        if !c.apps.iter().any(|a| a == "wallpaper") {
            c.apps.insert(0, "wallpaper".into());
        }
    });
    hub.send_json(&cfg.device_message());
    Ok(())
}

/// Keeps the original media file so the wallpaper can be edited later.
#[tauri::command]
fn wallpaper_media_save(app: AppHandle, request: tauri::ipc::Request<'_>) -> Result<(), String> {
    let tauri::ipc::InvokeBody::Raw(data) = request.body() else { return Err("expected binary body".into()) };
    let dir = app.path().app_config_dir().map_err(|e| e.to_string())?;
    std::fs::write(dir.join("wallpaper-media"), data).map_err(|e| e.to_string())
}

#[tauri::command]
fn wallpaper_media_load(app: AppHandle) -> Result<tauri::ipc::Response, String> {
    let dir = app.path().app_config_dir().map_err(|e| e.to_string())?;
    std::fs::read(dir.join("wallpaper-media")).map(tauri::ipc::Response::new).map_err(|e| e.to_string())
}

#[tauri::command]
fn app_version(app: AppHandle) -> String {
    updater::current_version(&app)
}

#[tauri::command]
fn window_effects(app: AppHandle) -> bool {
    #[cfg(windows)]
    {
        if let Some(w) = app.get_webview_window("main") {
            return window_vibrancy::apply_mica(&w, Some(true)).is_ok();
        }
    }
    let _ = app;
    false
}

#[tauri::command]
fn append_log(app: AppHandle, line: String) {
    use std::io::Write;
    if let Ok(dir) = app.path().app_config_dir() {
        let _ = std::fs::create_dir_all(&dir);
        if let Ok(mut f) = std::fs::OpenOptions::new().create(true).append(true).open(dir.join("deck.log")) {
            let t = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_millis()).unwrap_or(0);
            let _ = writeln!(f, "{t} {line}");
        }
    }
}

#[tauri::command]
fn quit_app(app: AppHandle) {
    app.exit(0);
}

// ------------------------------------------------------------------ background producers
fn spawn_stats(app: AppHandle, hub: HubState) {
    std::thread::spawn(move || {
        let mut s = stats::Sampler::new();
        std::thread::sleep(Duration::from_millis(500));
        loop {
            let st = s.sample();
            if hub.connected() {
                hub.send_json(&stats::device_message(&st));
            }
            let _ = app.emit("pc-stats", &st);
            std::thread::sleep(Duration::from_millis(1000));
        }
    });
}

fn spawn_media(app: AppHandle, hub: HubState, ctl: std::sync::mpsc::Receiver<String>) {
    std::thread::spawn(move || {
        let mut src = media::Source::new();
        let mut last = media::NowPlaying::default();
        let mut art_key = String::new();
        let mut art_tries = 0;
        let mut last_sent = Instant::now() - Duration::from_secs(60);
        let mut was_connected = false;
        loop {
            // handle button presses from the device quickly
            if let Ok(a) = ctl.recv_timeout(Duration::from_millis(600)) {
                src.control(&a);
                std::thread::sleep(Duration::from_millis(250));
            }
            let (np, _) = src.poll();
            let key = np.track_key();
            let track_changed = np.valid && key != art_key;
            if track_changed {
                art_key = key.clone();
                art_tries = 0;
                hub.cache.lock().unwrap().art = None;
            }
            // thumbnails often arrive a moment after the title: retry a few times
            let mut new_art = None;
            if np.valid && hub.cache.lock().unwrap().art.is_none() && art_tries < 6 {
                art_tries += 1;
                if let Some(bytes) = src.thumbnail() {
                    if let Some(a) = media::process_art(&bytes) {
                        hub.cache.lock().unwrap().art = Some(a.clone());
                        new_art = Some(a);
                    }
                }
            }
            let art = hub.cache.lock().unwrap().art.clone();
            let drift = (np.pos_ms as i64 - last.pos_ms as i64 - last_sent.elapsed().as_millis() as i64 * last.playing as i64).abs();
            let changed = np.valid != last.valid
                || np.playing != last.playing
                || np.title != last.title
                || np.artist != last.artist
                || drift > 2500
                || new_art.is_some();
            let connected = hub.connected();
            let reconnect = connected && !was_connected;
            was_connected = connected;
            if np.valid != last.valid || np.title != last.title {
                diag::log(&app, format!("media: valid={} playing={} src={} title={:?}", np.valid, np.playing, np.source, np.title));
            }
            if changed || last_sent.elapsed() > Duration::from_secs(4) || reconnect {
                let msg = json!({
                    "t": "media",
                    "valid": np.valid,
                    "playing": np.playing,
                    "title": np.title,
                    "artist": np.artist,
                    "source": np.source,
                    "pos": np.pos_ms,
                    "dur": np.dur_ms,
                    "tint": art.as_ref().map(|a| a.tint565).unwrap_or(0),
                    "art": art.is_some(),
                });
                hub.cache.lock().unwrap().media = Some(msg.clone());
                if connected {
                    hub.send_json(&msg);
                    if let Some(a) = &new_art {
                        hub.send_art(a);
                    }
                }
                let _ = app.emit(
                    "pc-media",
                    json!({ "np": np, "art": art.as_ref().map(|a| a.png_b64.clone()) }),
                );
                last_sent = Instant::now();
                last = np;
            }
        }
    });
}

// ------------------------------------------------------------------ window + tray
fn show_main(app: &AppHandle) {
    if let Some(w) = app.get_webview_window("main") {
        let _ = w.show();
        let _ = w.unminimize();
        let _ = w.set_focus();
    }
}

fn build_tray(app: &tauri::App) -> tauri::Result<()> {
    let open = MenuItem::with_id(app, "open", "Open Deck", true, None::<&str>)?;
    let quit = MenuItem::with_id(app, "quit", "Quit", true, None::<&str>)?;
    let menu = Menu::with_items(app, &[&open, &quit])?;
    TrayIconBuilder::with_id("deck")
        .icon(app.default_window_icon().unwrap().clone())
        .tooltip("Deck")
        .menu(&menu)
        .show_menu_on_left_click(false)
        .on_menu_event(|app, e| match e.id.as_ref() {
            "open" => show_main(app),
            "quit" => app.exit(0),
            _ => {}
        })
        .on_tray_icon_event(|tray, e| {
            if let TrayIconEvent::Click { button: MouseButton::Left, button_state: MouseButtonState::Up, .. } = e {
                show_main(tray.app_handle());
            }
        })
        .build(app)?;
    Ok(())
}

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    tauri::Builder::default()
        .plugin(tauri_plugin_single_instance::init(|app, _args, _cwd| show_main(app)))
        .plugin(tauri_plugin_autostart::init(
            tauri_plugin_autostart::MacosLauncher::LaunchAgent,
            Some(vec!["--minimized"]),
        ))
        .register_uri_scheme_protocol("deckui", |ctx, req| updater::serve(ctx.app_handle(), req.uri().path()))
        .manage(serial::SerialState::default())
        .manage(widgetstore::SyncState::default())
        .setup(|app| {
            let handle = app.handle().clone();
            app.manage(ConfigState::load(&handle));
            let (ctl_tx, ctl_rx) = std::sync::mpsc::channel::<String>();
            let (hub, rx) = Hub::new(ctl_tx);
            app.manage(hub.clone());
            tauri::async_runtime::spawn(device::run(handle.clone(), hub.clone(), rx));
            spawn_stats(handle.clone(), hub.clone());
            audio::spawn(handle.clone(), hub.clone());
            spawn_media(handle.clone(), hub.clone(), ctl_rx);
            weather::spawn(handle.clone(), hub.clone());
            diag::log(&handle, format!("Deck {} started", updater::current_version(&handle)));
            build_tray(app)?;

            let minimized = std::env::args().any(|a| a == "--minimized");
            if let Some(w) = app.get_webview_window("main") {
                // serve the newest downloaded UI bundle, if any
                if !cfg!(debug_assertions) && updater::ui_dir(&handle).is_some() {
                    if let Ok(u) = "http://deckui.localhost/index.html".parse() {
                        let _ = w.navigate(u);
                    }
                }
                if !minimized {
                    let _ = w.show();
                }
            }
            Ok(())
        })
        .on_window_event(|window, event| {
            // Closing the window keeps Deck running in the tray so the display stays fed.
            if let WindowEvent::CloseRequested { api, .. } = event {
                api.prevent_close();
                let _ = window.hide();
            }
        })
        .invoke_handler(tauri::generate_handler![
            get_config,
            save_config,
            device_status,
            device_mirror,
            device_send,
            device_discover,
            device_ota,
            media_control,
            firmware_image,
            firmware_version,
            window_effects,
            quit_app,
            append_log,
            app_version,
            wallpaper_upload,
            wallpaper_media_save,
            wallpaper_media_load,
            updater::update_check,
            updater::update_apply,
            updater::update_reload,
            widgetstore::widgets_list,
            widgetstore::widget_import,
            widgetstore::widget_remove,
            widgetstore::widget_retry,
            widgetstore::widget_set_config,
            widgetstore::widget_export,
            widgetstore::widget_source,
            serial::list_ports,
            serial::serial_open,
            serial::serial_close,
            serial::serial_write,
            serial::serial_read,
            serial::serial_signals,
            serial::serial_set_baud,
        ])
        .run(tauri::generate_context!())
        .expect("error while running Deck");
}
