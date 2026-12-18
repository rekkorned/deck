use serde::{Deserialize, Serialize};
use std::path::PathBuf;
use std::sync::Mutex;
use tauri::Manager;

#[derive(Serialize, Deserialize, Clone, Debug, Default)]
#[serde(default, rename_all = "camelCase")]
pub struct DeviceRef {
    pub ip: String,
    pub mac: String,
    pub fw: String,
    pub ssid: String,
}

#[derive(Serialize, Deserialize, Clone, Debug, Default)]
#[serde(default, rename_all = "camelCase")]
pub struct Location {
    pub name: String,
    pub lat: f64,
    pub lon: f64,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(default, rename_all = "camelCase")]
pub struct Config {
    pub onboarded: bool,
    pub device: Option<DeviceRef>,
    pub apps: Vec<String>,
    pub rotation: u8,
    pub brightness: u8,
    pub clock24: bool,
    pub seconds: bool,
    pub location: Option<Location>,
    pub tz_name: String,
    pub tz_posix: String,
    pub widget_config: std::collections::HashMap<String, serde_json::Value>,
    pub wallpaper: Option<serde_json::Value>,
}

impl Default for Config {
    fn default() -> Self {
        Self {
            onboarded: false,
            device: None,
            apps: vec!["clock".into(), "weather".into(), "stats".into(), "media".into()],
            rotation: 1,
            brightness: 200,
            clock24: true,
            seconds: false,
            location: None,
            tz_name: String::new(),
            tz_posix: "CET-1CEST,M3.5.0,M10.5.0/3".into(),
            widget_config: Default::default(),
            wallpaper: None,
        }
    }
}

impl Config {
    /// The settings message understood by the firmware.
    pub fn device_message(&self) -> serde_json::Value {
        let mut v = serde_json::json!({
            "t": "config",
            "apps": self.apps,
            "rotation": self.rotation,
            "brightness": self.brightness,
            "clock24": self.clock24,
            "seconds": self.seconds,
            "tz": self.tz_posix,
        });
        if let Some(l) = &self.location {
            v["lat"] = l.lat.into();
            v["lon"] = l.lon.into();
            v["city"] = l.name.clone().into();
        }
        v
    }
}

pub struct ConfigState {
    pub cfg: Mutex<Config>,
    path: PathBuf,
}

impl ConfigState {
    pub fn load(app: &tauri::AppHandle) -> Self {
        let dir = app.path().app_config_dir().unwrap_or_else(|_| PathBuf::from("."));
        let _ = std::fs::create_dir_all(&dir);
        let path = dir.join("config.json");
        let cfg = std::fs::read_to_string(&path)
            .ok()
            .and_then(|s| serde_json::from_str(&s).ok())
            .unwrap_or_default();
        Self { cfg: Mutex::new(cfg), path }
    }

    pub fn get(&self) -> Config {
        self.cfg.lock().unwrap().clone()
    }

    pub fn set(&self, c: Config) {
        let s = serde_json::to_string_pretty(&c).unwrap_or_default();
        *self.cfg.lock().unwrap() = c;
        let tmp = self.path.with_extension("json.tmp");
        if std::fs::write(&tmp, s).is_ok() {
            let _ = std::fs::rename(&tmp, &self.path);
        }
    }

    pub fn update(&self, f: impl FnOnce(&mut Config)) -> Config {
        let mut c = self.get();
        f(&mut c);
        self.set(c.clone());
        c
    }
}
