//! Tiny diagnostic log in %APPDATA%\cz.boldpixel.deck\deck.log (rotated at 1 MB).
use std::io::Write;
use tauri::{AppHandle, Manager};

pub fn log(app: &AppHandle, msg: impl AsRef<str>) {
    let Ok(dir) = app.path().app_config_dir() else { return };
    let _ = std::fs::create_dir_all(&dir);
    let path = dir.join("deck.log");
    if std::fs::metadata(&path).map(|m| m.len() > 1_000_000).unwrap_or(false) {
        let _ = std::fs::rename(&path, dir.join("deck.old.log"));
    }
    if let Ok(mut f) = std::fs::OpenOptions::new().create(true).append(true).open(&path) {
        let secs = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_secs())
            .unwrap_or(0);
        let _ = writeln!(f, "{secs} {}", msg.as_ref());
    }
}
