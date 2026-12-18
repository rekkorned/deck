//! Over-the-air updates for the app UI and the board firmware, pulled from GitHub Releases.
//! The .exe is only a shell: the UI is served from the newest downloaded bundle
//! (custom protocol `deckui`), falling back to the one baked into the installer.
use serde::{Deserialize, Serialize};
use std::path::PathBuf;
use tauri::{AppHandle, Emitter, Manager};

/// GitHub "owner/repo" that publishes releases (see .github/workflows/release.yml).
pub const REPO: &str = include_str!("../update-repo.txt");
pub const BUNDLED_UI: &str = env!("CARGO_PKG_VERSION");
/// Fingerprint of the native (Rust) part, written by `npm run release`. A downloaded UI only runs on
/// the same core; when the core changed, the update installs the whole app instead.
pub const CORE: &str = include_str!("../core.txt");

#[derive(Serialize, Deserialize, Clone, Default, Debug)]
#[serde(default, rename_all = "camelCase")]
pub struct Active {
    pub ui: String,       // release tag of the active UI bundle ("" = bundled)
    pub fw_tag: String,   // release tag of downloaded firmware ("" = bundled)
    pub fw_version: String,
}

#[derive(Serialize, Clone, Debug)]
#[serde(rename_all = "camelCase")]
pub struct UpdateInfo {
    pub current: String,
    pub latest: String,
    pub firmware: String,
    pub notes: String,
    pub available: bool,
    pub needs_installer: bool,
}

fn root(app: &AppHandle) -> PathBuf {
    app.path().app_data_dir().unwrap_or_else(|_| PathBuf::from("."))
}

pub fn active(app: &AppHandle) -> Active {
    std::fs::read_to_string(root(app).join("active.json"))
        .ok()
        .and_then(|s| serde_json::from_str(&s).ok())
        .unwrap_or_default()
}

fn save_active(app: &AppHandle, a: &Active) {
    let _ = std::fs::create_dir_all(root(app));
    let _ = std::fs::write(root(app).join("active.json"), serde_json::to_string_pretty(a).unwrap_or_default());
}

pub fn ui_dir(app: &AppHandle) -> Option<PathBuf> {
    let a = active(app);
    // after installing a newer app, its own UI wins over an older download
    if a.ui.is_empty() || !newer(&a.ui, BUNDLED_UI) {
        return None;
    }
    let d = root(app).join("ui").join(&a.ui);
    d.join("index.html").exists().then_some(d)
}

pub fn firmware_file(app: &AppHandle, name: &str) -> Option<PathBuf> {
    let a = active(app);
    if a.fw_tag.is_empty() {
        return None;
    }
    let p = root(app).join("fw").join(&a.fw_tag).join(name);
    p.exists().then_some(p)
}

pub fn current_version(app: &AppHandle) -> String {
    let a = active(app);
    if a.ui.is_empty() || !newer(&a.ui, BUNDLED_UI) {
        BUNDLED_UI.to_string()
    } else {
        a.ui.trim_start_matches('v').to_string()
    }
}

fn newer(a: &str, b: &str) -> bool {
    let p = |s: &str| -> Vec<u64> { s.trim_start_matches('v').split('.').map(|x| x.parse().unwrap_or(0)).collect() };
    let (x, y) = (p(a), p(b));
    for i in 0..3 {
        let (u, v) = (*x.get(i).unwrap_or(&0), *y.get(i).unwrap_or(&0));
        if u != v {
            return u > v;
        }
    }
    false
}

fn client() -> reqwest::Client {
    reqwest::Client::builder()
        .user_agent("deck-updater")
        .build()
        .unwrap_or_default()
}

#[derive(Deserialize)]
struct Release {
    tag_name: String,
    #[serde(default)]
    body: String,
    assets: Vec<Asset>,
}
#[derive(Deserialize)]
struct Asset {
    name: String,
    browser_download_url: String,
}

async fn latest() -> Result<Release, String> {
    let repo = REPO.trim();
    if repo.is_empty() || repo.contains("CHANGE_ME") {
        return Err("Update source is not configured".into());
    }
    let url = format!("https://api.github.com/repos/{repo}/releases/latest");
    let r = client().get(url).send().await.map_err(|e| e.to_string())?;
    if !r.status().is_success() {
        return Err(format!("GitHub responded {}", r.status()));
    }
    r.json::<Release>().await.map_err(|e| e.to_string())
}

async fn download(url: &str) -> Result<Vec<u8>, String> {
    let r = client().get(url).send().await.map_err(|e| e.to_string())?;
    if !r.status().is_success() {
        return Err(format!("Download failed ({})", r.status()));
    }
    Ok(r.bytes().await.map_err(|e| e.to_string())?.to_vec())
}

#[tauri::command]
pub async fn update_check(app: AppHandle) -> Result<UpdateInfo, String> {
    let rel = latest().await?;
    let cur = current_version(&app);
    let fw = rel
        .assets
        .iter()
        .find(|a| a.name == "manifest.json")
        .map(|a| a.browser_download_url.clone());
    let mut firmware = String::new();
    let mut core = String::new();
    if let Some(u) = fw {
        if let Ok(b) = download(&u).await {
            if let Ok(v) = serde_json::from_slice::<serde_json::Value>(&b) {
                firmware = v["firmware"].as_str().unwrap_or("").to_string();
                core = v["core"].as_str().unwrap_or("").to_string();
            }
        }
    }
    Ok(UpdateInfo {
        needs_installer: needs_installer(&core),
        available: newer(&rel.tag_name, &cur),
        current: cur,
        latest: rel.tag_name.trim_start_matches('v').to_string(),
        firmware,
        notes: rel.body,
    })
}

fn needs_installer(release_core: &str) -> bool {
    let mine = CORE.trim();
    !release_core.is_empty() && mine != "dev" && release_core != mine
}

async fn manifest_core(rel: &Release) -> String {
    let Some(a) = rel.assets.iter().find(|a| a.name == "manifest.json") else { return String::new() };
    match download(&a.browser_download_url).await {
        Ok(b) => serde_json::from_slice::<serde_json::Value>(&b)
            .ok()
            .and_then(|v| v["core"].as_str().map(String::from))
            .unwrap_or_default(),
        Err(_) => String::new(),
    }
}

/// Downloads the installer, runs it in passive mode (progress only, no questions) and reopens Deck.
async fn install_full(app: &AppHandle, rel: &Release) -> Result<(), String> {
    let asset = rel
        .assets
        .iter()
        .find(|a| a.name.to_lowercase().ends_with("-setup.exe"))
        .ok_or("This update needs the installer, but the release doesn't have one")?;
    let _ = app.emit("update-progress", serde_json::json!({ "pct": 10, "stage": "Downloading Deck" }));
    let bytes = download(&asset.browser_download_url).await?;
    let path = std::env::temp_dir().join(&asset.name);
    std::fs::write(&path, bytes).map_err(|e| e.to_string())?;
    let _ = app.emit("update-progress", serde_json::json!({ "pct": 95, "stage": "Installing — Deck will reopen" }));
    let exe = std::env::current_exe().map_err(|e| e.to_string())?;
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;
        let script = format!("start \"\" /wait \"{}\" /P & start \"\" \"{}\"", path.display(), exe.display());
        // raw_arg: cmd has its own quoting rules
        std::process::Command::new("cmd")
            .raw_arg(format!("/C \"{script}\""))
            .creation_flags(CREATE_NO_WINDOW)
            .spawn()
            .map_err(|e| e.to_string())?;
    }
    #[cfg(not(windows))]
    {
        let _ = exe;
        return Err("Installer updates are Windows-only".into());
    }
    tokio::time::sleep(std::time::Duration::from_millis(400)).await;
    app.exit(0);
    Ok(())
}

#[tauri::command]
pub async fn update_apply(app: AppHandle) -> Result<(), String> {
    let rel = latest().await?;
    if needs_installer(&manifest_core(&rel).await) {
        return install_full(&app, &rel).await;
    }
    let tag = rel.tag_name.clone();
    let find = |n: &str| rel.assets.iter().find(|a| a.name == n).map(|a| a.browser_download_url.clone());
    let emit = |p: u32, s: &str| {
        let _ = app.emit("update-progress", serde_json::json!({ "pct": p, "stage": s }));
    };
    let mut act = active(&app);

    // UI bundle
    if let Some(u) = find("ui.zip") {
        emit(5, "Downloading app");
        let bytes = download(&u).await?;
        emit(40, "Installing app");
        let dir = root(&app).join("ui").join(&tag);
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
        let mut zip = zip::ZipArchive::new(std::io::Cursor::new(bytes)).map_err(|e| e.to_string())?;
        for i in 0..zip.len() {
            let mut f = zip.by_index(i).map_err(|e| e.to_string())?;
            let Some(rel_path) = f.enclosed_name() else { continue };
            let out = dir.join(rel_path);
            if f.is_dir() {
                let _ = std::fs::create_dir_all(&out);
                continue;
            }
            if let Some(p) = out.parent() {
                let _ = std::fs::create_dir_all(p);
            }
            let mut w = std::fs::File::create(&out).map_err(|e| e.to_string())?;
            std::io::copy(&mut f, &mut w).map_err(|e| e.to_string())?;
        }
        if !dir.join("index.html").exists() {
            return Err("Downloaded app bundle is incomplete".into());
        }
        act.ui = tag.clone();
    }

    // Firmware images
    let full = find("deck-full.bin");
    let appbin = find("deck-app.bin");
    if let (Some(f), Some(a)) = (full, appbin) {
        emit(55, "Downloading firmware");
        let dir = root(&app).join("fw").join(&tag);
        std::fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
        std::fs::write(dir.join("deck-full.bin"), download(&f).await?).map_err(|e| e.to_string())?;
        emit(80, "Downloading firmware");
        std::fs::write(dir.join("deck-app.bin"), download(&a).await?).map_err(|e| e.to_string())?;
        if let Some(m) = find("manifest.json") {
            if let Ok(b) = download(&m).await {
                if let Ok(v) = serde_json::from_slice::<serde_json::Value>(&b) {
                    let fwv = v["firmware"].as_str().unwrap_or("").to_string();
                    let _ = std::fs::write(dir.join("version.txt"), &fwv);
                    act.fw_version = fwv;
                }
            }
        }
        act.fw_tag = tag.clone();
    }
    save_active(&app, &act);
    emit(100, "Done");
    Ok(())
}

/// Reloads the window from the newest UI bundle.
#[tauri::command]
pub fn update_reload(app: AppHandle) {
    if let Some(w) = app.get_webview_window("main") {
        if ui_dir(&app).is_some() && !cfg!(debug_assertions) {
            if let Ok(u) = "http://deckui.localhost/index.html".parse() {
                let _ = w.navigate(u);
                return;
            }
        }
        let _ = w.eval("location.reload()");
    }
}

/// Serves the active UI bundle, falling back to the assets baked into the binary.
pub fn serve(app: &AppHandle, path: &str) -> tauri::http::Response<Vec<u8>> {
    let path = path.trim_start_matches('/');
    let path = if path.is_empty() { "index.html" } else { path };
    let mime = match path.rsplit('.').next().unwrap_or("") {
        "html" => "text/html",
        "js" | "mjs" => "text/javascript",
        "css" => "text/css",
        "svg" => "image/svg+xml",
        "png" => "image/png",
        "json" => "application/json",
        "woff2" => "font/woff2",
        "woff" => "font/woff",
        "wasm" => "application/wasm",
        _ => "application/octet-stream",
    };
    let bytes = ui_dir(app)
        .and_then(|d| {
            let p = d.join(path);
            // never serve outside the bundle directory
            if p.components().any(|c| matches!(c, std::path::Component::ParentDir)) {
                return None;
            }
            std::fs::read(p).ok()
        })
        .or_else(|| app.asset_resolver().get(path.to_string()).map(|a| a.bytes));
    match bytes {
        Some(b) => tauri::http::Response::builder()
            .header("Content-Type", mime)
            .header("Access-Control-Allow-Origin", "*")
            .body(b)
            .unwrap(),
        None => tauri::http::Response::builder().status(404).body(Vec::new()).unwrap(),
    }
}
