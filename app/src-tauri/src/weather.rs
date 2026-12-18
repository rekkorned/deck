//! The PC fetches the weather (fast, reliable HTTPS) and pushes it to Deck.
//! Deck still fetches on its own when the computer is off.
use crate::config::ConfigState;
use crate::device::Hub;
use serde_json::{json, Value};
use std::sync::Arc;
use std::time::{Duration, Instant};
use tauri::{AppHandle, Manager};

async fn fetch(lat: f64, lon: f64) -> Result<Value, String> {
    let url = format!(
        "https://api.open-meteo.com/v1/forecast?latitude={lat:.4}&longitude={lon:.4}\
         &current=temperature_2m,weather_code,is_day&hourly=temperature_2m,weather_code,is_day\
         &daily=temperature_2m_max,temperature_2m_min&timezone=auto&forecast_days=2"
    );
    let v: Value = reqwest::Client::new()
        .get(url)
        .timeout(Duration::from_secs(15))
        .send()
        .await
        .map_err(|e| e.to_string())?
        .json()
        .await
        .map_err(|e| e.to_string())?;
    let cur = &v["current"];
    let now = cur["time"].as_str().unwrap_or("");
    let times = v["hourly"]["time"].as_array().cloned().unwrap_or_default();
    let start = times.iter().position(|t| t.as_str().map(|s| s.get(..13) == now.get(..13)).unwrap_or(false)).unwrap_or(0);
    let mut hours = vec![];
    for k in 0..6 {
        let i = start + k;
        let Some(t) = times.get(i).and_then(|t| t.as_str()) else { break };
        let hour: i64 = t.get(11..13).and_then(|h| h.parse().ok()).unwrap_or(0);
        let (temp, code, day) = if k == 0 {
            (cur["temperature_2m"].as_f64().unwrap_or(0.0), cur["weather_code"].as_i64().unwrap_or(0), cur["is_day"].as_i64().unwrap_or(1))
        } else {
            (
                v["hourly"]["temperature_2m"][i].as_f64().unwrap_or(0.0),
                v["hourly"]["weather_code"][i].as_i64().unwrap_or(0),
                v["hourly"]["is_day"][i].as_i64().unwrap_or(1),
            )
        };
        hours.push(json!([hour, temp.round() as i64, code, day]));
    }
    Ok(json!({
        "t": "weather",
        "temp": cur["temperature_2m"].as_f64().unwrap_or(0.0),
        "code": cur["weather_code"].as_i64().unwrap_or(0),
        "isDay": cur["is_day"].as_i64().unwrap_or(1) == 1,
        "tmax": v["daily"]["temperature_2m_max"][0].as_f64().unwrap_or(0.0),
        "tmin": v["daily"]["temperature_2m_min"][0].as_f64().unwrap_or(0.0),
        "hours": hours,
    }))
}

pub fn spawn(app: AppHandle, hub: Arc<Hub>) {
    tauri::async_runtime::spawn(async move {
        let mut last: Option<(Instant, f64, f64)> = None;
        loop {
            let cfg = app.state::<ConfigState>().get();
            let (lat, lon) = cfg.location.as_ref().map(|l| (l.lat, l.lon)).unwrap_or((49.8975, 18.3573));
            let due = match last {
                None => true,
                Some((t, la, lo)) => t.elapsed() > Duration::from_secs(600) || la != lat || lo != lon,
            };
            if due {
                match fetch(lat, lon).await {
                    Ok(msg) => {
                        hub.cache.lock().unwrap().weather = Some(msg.clone());
                        hub.send_json(&msg);
                        last = Some((Instant::now(), lat, lon));
                    }
                    Err(e) => {
                        crate::diag::log(&app, format!("weather fetch failed: {e}"));
                        last = Some((Instant::now() - Duration::from_secs(540), lat, lon)); // retry in 1 min
                    }
                }
            }
            tokio::time::sleep(Duration::from_secs(5)).await;
        }
    });
}
