//! The user's widget library: .deckwidget files kept on the PC and mirrored onto Deck.
use crate::config::ConfigState;
use crate::device::{Hub, Msg};
use serde::Serialize;
use serde_json::{json, Value};
use std::collections::HashMap;
use std::path::PathBuf;
use std::sync::Mutex;
use tauri::{AppHandle, Emitter, Manager};

#[derive(Serialize, Clone, Debug)]
#[serde(rename_all = "camelCase")]
pub struct WidgetInfo {
    pub id: String,
    pub name: String,
    pub version: String,
    pub description: String,
    pub author: String,
    pub icon: String,
    pub color: String,
    pub settings: Value,
    pub config: Value,
    pub on_device: bool,
    pub error: String,
}

/// What the device reported last, plus what we already sent this session.
#[derive(Default)]
pub struct SyncState {
    pub device: Mutex<Vec<Value>>,
    pub sent: Mutex<HashMap<String, String>>,
}

fn dir(app: &AppHandle) -> PathBuf {
    let d = app.path().app_config_dir().unwrap_or_else(|_| PathBuf::from(".")).join("widgets");
    let _ = std::fs::create_dir_all(&d);
    d
}

fn read_pkg(app: &AppHandle, id: &str) -> Option<Value> {
    let s = std::fs::read_to_string(dir(app).join(format!("{id}.deckwidget"))).ok()?;
    serde_json::from_str(&s).ok()
}

fn ids(app: &AppHandle) -> Vec<String> {
    let mut v: Vec<String> = std::fs::read_dir(dir(app))
        .map(|rd| {
            rd.filter_map(|e| e.ok())
                .filter_map(|e| e.file_name().to_str().and_then(|n| n.strip_suffix(".deckwidget")).map(String::from))
                .collect()
        })
        .unwrap_or_default();
    v.sort();
    v
}

fn fnv(s: &str) -> String {
    let mut h: u64 = 0xcbf29ce484222325;
    for b in s.bytes() {
        h ^= b as u64;
        h = h.wrapping_mul(0x100000001b3);
    }
    format!("{h:016x}")
}

fn valid_id(id: &str) -> bool {
    !id.is_empty() && id.len() <= 28 && id.chars().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '-' || c == '_')
}

/// Parses and validates a .deckwidget file.
pub fn parse(content: &str) -> Result<Value, String> {
    let v: Value = serde_json::from_str(content).map_err(|e| format!("Not a valid Deck app file: {e}"))?;
    let id = v["id"].as_str().unwrap_or("");
    if !valid_id(id) {
        return Err("App id must be 1–28 characters: a-z, 0-9, '-' or '_'".into());
    }
    if v["script"].as_str().map(|s| s.trim().is_empty()).unwrap_or(true) {
        return Err("The app has no script".into());
    }
    if v["name"].as_str().unwrap_or("").is_empty() {
        return Err("The app has no name".into());
    }
    Ok(v)
}

pub fn list(app: &AppHandle) -> Vec<WidgetInfo> {
    let cfg = app.state::<ConfigState>().get();
    let dev = app.state::<SyncState>().device.lock().unwrap().clone();
    ids(app)
        .into_iter()
        .filter_map(|id| {
            let v = read_pkg(app, &id)?;
            let d = dev.iter().find(|d| d["id"] == id.as_str());
            Some(WidgetInfo {
                name: v["name"].as_str().unwrap_or(&id).into(),
                version: v["version"].as_str().unwrap_or("1.0.0").into(),
                description: v["description"].as_str().unwrap_or("").into(),
                author: v["author"].as_str().unwrap_or("").into(),
                icon: v["icon"].as_str().unwrap_or("star").into(),
                color: v["color"].as_str().unwrap_or("#FF9F0A").into(),
                settings: v.get("settings").cloned().unwrap_or(json!([])),
                config: cfg.widget_config.get(&id).cloned().unwrap_or(json!({})),
                on_device: d.is_some(),
                error: d.and_then(|d| d["error"].as_str()).unwrap_or("").into(),
                id,
            })
        })
        .collect()
}

/// Sends every widget the device is missing or has an outdated copy of; removes extras.
pub fn sync(app: &AppHandle, hub: &Hub) {
    if !hub.connected() {
        return;
    }
    let cfg = app.state::<ConfigState>().get();
    let st = app.state::<SyncState>();
    let dev = st.device.lock().unwrap().clone();
    let mut sent = st.sent.lock().unwrap();
    let wanted = ids(app);
    for id in &wanted {
        let Ok(pkg) = std::fs::read_to_string(dir(app).join(format!("{id}.deckwidget"))) else { continue };
        let conf = cfg.widget_config.get(id).cloned().unwrap_or(json!({})).to_string();
        let hash = fnv(&(pkg.clone() + "\u{1}" + &conf));
        let on_dev = dev.iter().find(|d| d["id"] == id.as_str()).and_then(|d| d["hash"].as_str()).unwrap_or("");
        if on_dev == hash || sent.get(id).map(|h| h == &hash).unwrap_or(false) {
            continue;
        }
        sent.insert(id.clone(), hash.clone());
        // compact the package to keep the transfer small
        let compact = serde_json::from_str::<Value>(&pkg).map(|v| v.to_string()).unwrap_or(pkg);
        let _ = hub.out.send(Msg::Text(json!({"t":"widget_begin","size": compact.len()}).to_string()));
        let mut start = 0;
        while start < compact.len() {
            let mut end = (start + 4000).min(compact.len());
            while !compact.is_char_boundary(end) {
                end -= 1;
            }
            let _ = hub.out.send(Msg::Text(json!({"t":"widget_chunk","data": &compact[start..end]}).to_string()));
            start = end;
        }
        let _ = hub.out.send(Msg::Text(json!({"t":"widget_end","config": conf,"hash": hash}).to_string()));
    }
    for d in &dev {
        let id = d["id"].as_str().unwrap_or("");
        if !id.is_empty() && !wanted.iter().any(|w| w == id) && !sent.contains_key(&format!("-{id}")) {
            sent.insert(format!("-{id}"), String::new());
            hub.send_json(&json!({"t":"widget_remove","id": id}));
        }
    }
}

pub fn on_device_list(app: &AppHandle, hub: &Hub, list: Vec<Value>) {
    *app.state::<SyncState>().device.lock().unwrap() = list;
    let _ = app.emit("widgets-changed", ());
    sync(app, hub);
}

pub fn reset_session(app: &AppHandle) {
    app.state::<SyncState>().sent.lock().unwrap().clear();
}

// ------------------------------------------------------------------ commands
#[tauri::command]
pub fn widgets_list(app: AppHandle) -> Vec<WidgetInfo> {
    list(&app)
}

#[tauri::command]
pub fn widget_import(app: AppHandle, hub: tauri::State<'_, std::sync::Arc<Hub>>, content: String) -> Result<String, String> {
    let v = parse(&content)?;
    let id = v["id"].as_str().unwrap().to_string();
    let pretty = serde_json::to_string_pretty(&v).map_err(|e| e.to_string())?;
    std::fs::write(dir(&app).join(format!("{id}.deckwidget")), pretty).map_err(|e| e.to_string())?;
    // show it on the display right away
    app.state::<ConfigState>().update(|c| {
        let key = format!("w:{id}");
        if !c.apps.contains(&key) && c.apps.len() < 12 {
            c.apps.push(key);
        }
    });
    let cfg = app.state::<ConfigState>().get();
    sync(&app, &hub);
    hub.send_json(&cfg.device_message());
    let _ = app.emit("widgets-changed", ());
    Ok(id)
}

/// Runs an app again that Deck turned off after it crashed.
#[tauri::command]
pub fn widget_retry(hub: tauri::State<'_, std::sync::Arc<Hub>>, id: String) {
    hub.send_json(&json!({"t":"widget_retry","id": id}));
}

#[tauri::command]
pub fn widget_remove(app: AppHandle, hub: tauri::State<'_, std::sync::Arc<Hub>>, id: String) -> Result<(), String> {
    let _ = std::fs::remove_file(dir(&app).join(format!("{id}.deckwidget")));
    let cfg = app.state::<ConfigState>().update(|c| {
        c.apps.retain(|a| a != &format!("w:{id}"));
        c.widget_config.remove(&id);
    });
    hub.send_json(&cfg.device_message());
    hub.send_json(&json!({"t":"widget_remove","id": id}));
    let _ = app.emit("widgets-changed", ());
    Ok(())
}

#[tauri::command]
pub fn widget_set_config(app: AppHandle, hub: tauri::State<'_, std::sync::Arc<Hub>>, id: String, values: Value) {
    app.state::<ConfigState>().update(|c| {
        c.widget_config.insert(id.clone(), values);
    });
    sync(&app, &hub);
    let _ = app.emit("widgets-changed", ());
}

/// Saves a shareable copy (without your settings/secrets) into Downloads. Returns the path.
#[tauri::command]
pub fn widget_export(app: AppHandle, id: String) -> Result<String, String> {
    let v = read_pkg(&app, &id).ok_or("Widget not found")?;
    let target = app.path().download_dir().map_err(|e| e.to_string())?;
    let path = target.join(format!("{id}.deckapp"));
    std::fs::write(&path, serde_json::to_string_pretty(&v).unwrap_or_default()).map_err(|e| e.to_string())?;
    Ok(path.to_string_lossy().to_string())
}

#[tauri::command]
pub fn widget_source(app: AppHandle, id: String) -> Result<String, String> {
    read_pkg(&app, &id).map(|v| serde_json::to_string_pretty(&v).unwrap_or_default()).ok_or("Widget not found".into())
}
