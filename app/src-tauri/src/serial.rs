//! Raw serial port access for the UI. Used both by the flasher (esptool-js runs in the
//! webview on top of these commands) and by the USB setup protocol.
use serde::Serialize;
use std::io::{Read, Write};
use std::sync::{Arc, Mutex};
use std::time::Duration;

pub const ESPRESSIF_VID: u16 = 0x303A;

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub struct PortInfo {
    pub path: String,
    pub vid: u16,
    pub pid: u16,
    pub product: String,
    pub likely_deck: bool,
}

struct Open {
    port: Box<dyn serialport::SerialPort>,
    dtr: bool,
    rts: bool,
}

/// One port at a time. Reads and writes are done on demand under the same lock: on Windows a
/// background reader on a synchronous handle would block every write until its read times out.
#[derive(Default)]
pub struct SerialState {
    inner: Arc<Mutex<Option<Open>>>,
}

#[tauri::command]
pub fn list_ports() -> Vec<PortInfo> {
    let mut out = vec![];
    if let Ok(ports) = serialport::available_ports() {
        for p in ports {
            if let serialport::SerialPortType::UsbPort(u) = p.port_type {
                out.push(PortInfo {
                    likely_deck: u.vid == ESPRESSIF_VID,
                    path: p.port_name,
                    vid: u.vid,
                    pid: u.pid,
                    product: u.product.unwrap_or_default(),
                });
            }
        }
    }
    out.sort_by_key(|p| !p.likely_deck);
    out
}

fn close_inner(st: &SerialState) {
    st.inner.lock().unwrap().take();
}

#[tauri::command]
pub fn serial_open(state: tauri::State<'_, SerialState>, path: String, baud: u32) -> Result<(), String> {
    close_inner(&state);
    // Windows sometimes needs a moment to release the handle after a close.
    let mut last_err = String::new();
    for _ in 0..25 {
        match serialport::new(&path, baud).timeout(Duration::from_millis(50)).open() {
            Ok(mut port) => {
                // Windows may assert RTS on open, which holds an ESP32-S3 (USB-JTAG) in reset.
                let _ = port.write_request_to_send(false);
                let _ = port.write_data_terminal_ready(false);
                *state.inner.lock().unwrap() = Some(Open { port, dtr: false, rts: false });
                return Ok(());
            }
            Err(e) => {
                last_err = e.to_string();
                std::thread::sleep(Duration::from_millis(150));
            }
        }
    }
    Err(last_err)
}

#[tauri::command]
pub fn serial_close(state: tauri::State<'_, SerialState>) {
    close_inner(&state);
}

#[tauri::command]
pub fn serial_write(state: tauri::State<'_, SerialState>, data: Vec<u8>) -> Result<(), String> {
    let mut g = state.inner.lock().unwrap();
    let o = g.as_mut().ok_or("port not open")?;
    let _ = o.port.set_timeout(Duration::from_millis(3000));
    o.port.write_all(&data).map_err(|e| e.to_string())?;
    let _ = o.port.flush();
    Ok(())
}

/// Returns whatever bytes are available, waiting up to `timeout_ms` for at least one.
#[tauri::command]
pub async fn serial_read(state: tauri::State<'_, SerialState>, timeout_ms: u64) -> Result<tauri::ipc::Response, String> {
    let inner = state.inner.clone();
    let res = tauri::async_runtime::spawn_blocking(move || -> Result<Vec<u8>, String> {
        let mut g = inner.lock().unwrap();
        let o = g.as_mut().ok_or("port not open")?;
        let _ = o.port.set_timeout(Duration::from_millis(timeout_ms.max(1)));
        let mut buf = vec![0u8; 16384];
        match o.port.read(&mut buf) {
            Ok(n) => {
                buf.truncate(n);
                Ok(buf)
            }
            Err(e) if e.kind() == std::io::ErrorKind::TimedOut => Ok(vec![]),
            Err(_) => {
                // device went away (reset / re-enumeration)
                g.take();
                Err("disconnected".into())
            }
        }
    })
    .await
    .map_err(|e| e.to_string())??;
    Ok(tauri::ipc::Response::new(res))
}

#[tauri::command]
pub fn serial_signals(state: tauri::State<'_, SerialState>, dtr: Option<bool>, rts: Option<bool>) -> Result<(), String> {
    let mut g = state.inner.lock().unwrap();
    let o = g.as_mut().ok_or("port not open")?;
    if let Some(d) = dtr {
        o.dtr = d;
    }
    if let Some(r) = rts {
        o.rts = r;
    }
    // Windows usbser applies line state changes together; always send both.
    o.port.write_request_to_send(o.rts).map_err(|e| e.to_string())?;
    o.port.write_data_terminal_ready(o.dtr).map_err(|e| e.to_string())?;
    Ok(())
}

#[tauri::command]
pub fn serial_set_baud(state: tauri::State<'_, SerialState>, baud: u32) -> Result<(), String> {
    let mut g = state.inner.lock().unwrap();
    let o = g.as_mut().ok_or("port not open")?;
    o.port.set_baud_rate(baud).map_err(|e| e.to_string())
}
