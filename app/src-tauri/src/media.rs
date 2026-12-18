//! "Now playing" via Windows Global System Media Transport Controls (works with Spotify,
//! browsers, Apple Music, etc. – no logins needed).
use serde::Serialize;

pub const ART: u32 = 112;

#[derive(Serialize, Clone, Debug, Default, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct NowPlaying {
    pub valid: bool,
    pub playing: bool,
    pub title: String,
    pub artist: String,
    pub source: String,
    pub pos_ms: u64,
    pub dur_ms: u64,
}

impl NowPlaying {
    pub fn track_key(&self) -> String {
        format!("{}\u{1}{}", self.title, self.artist)
    }
}

/// Album art scaled to ART x ART, as RGB565 little endian, plus a tint colour.
#[derive(Clone)]
pub struct Art {
    pub rgb565: Vec<u8>,
    pub tint565: u16,
    pub png_b64: String,
}

pub fn friendly_source(app_id: &str) -> String {
    let l = app_id.to_lowercase();
    let known = [
        ("spotify", "Spotify"),
        ("chrome", "Chrome"),
        ("msedge", "Edge"),
        ("firefox", "Firefox"),
        ("applemusic", "Apple Music"),
        ("zunemusic", "Media Player"),
        ("vlc", "VLC"),
        ("tidal", "TIDAL"),
        ("deezer", "Deezer"),
        ("youtube", "YouTube Music"),
        ("opera", "Opera"),
        ("brave", "Brave"),
    ];
    for (k, v) in known {
        if l.contains(k) {
            return v.into();
        }
    }
    let base = app_id.rsplit(['\\', '!', '/']).next().unwrap_or(app_id);
    base.trim_end_matches(".exe").trim_end_matches(".EXE").to_string()
}

pub fn process_art(bytes: &[u8]) -> Option<Art> {
    use base64::Engine;
    let img = image::load_from_memory(bytes).ok()?.to_rgb8();
    let (w, h) = img.dimensions();
    let side = w.min(h);
    let crop = image::imageops::crop_imm(&img, (w - side) / 2, (h - side) / 2, side, side).to_image();
    let small = image::imageops::resize(&crop, ART, ART, image::imageops::FilterType::Lanczos3);
    let mut out = Vec::with_capacity((ART * ART * 2) as usize);
    let (mut sr, mut sg, mut sb, mut n) = (0u64, 0u64, 0u64, 0u64);
    for p in small.pixels() {
        let [r, g, b] = p.0;
        let v: u16 = ((r as u16 & 0xF8) << 8) | ((g as u16 & 0xFC) << 3) | (b as u16 >> 3);
        out.extend_from_slice(&v.to_le_bytes());
        // saturated-ish pixels weigh more so the wash picks the album's colour, not grey
        let mx = r.max(g).max(b) as u64;
        let mn = r.min(g).min(b) as u64;
        let wgt = 1 + (mx - mn);
        sr += r as u64 * wgt;
        sg += g as u64 * wgt;
        sb += b as u64 * wgt;
        n += wgt;
    }
    let (r, g, b) = ((sr / n) as u16, (sg / n) as u16, (sb / n) as u16);
    let tint565 = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
    let mut png = Vec::new();
    let _ = small.write_to(&mut std::io::Cursor::new(&mut png), image::ImageFormat::Png);
    Some(Art { rgb565: out, tint565, png_b64: base64::engine::general_purpose::STANDARD.encode(png) })
}

#[cfg(windows)]
mod imp {
    use super::*;
    use windows::Media::Control::{
        GlobalSystemMediaTransportControlsSessionManager as Manager,
        GlobalSystemMediaTransportControlsSessionPlaybackStatus as Status,
    };
    use windows::Storage::Streams::DataReader;

    pub struct Source {
        mgr: Option<Manager>,
    }

    impl Source {
        pub fn new() -> Self {
            Self { mgr: Manager::RequestAsync().and_then(|op| op.get()).ok() }
        }

        fn session(&mut self) -> Option<windows::Media::Control::GlobalSystemMediaTransportControlsSession> {
            if self.mgr.is_none() {
                self.mgr = Manager::RequestAsync().and_then(|op| op.get()).ok();
            }
            self.mgr.as_ref()?.GetCurrentSession().ok()
        }

        pub fn poll(&mut self) -> (NowPlaying, Option<Vec<u8>>) {
            let mut np = NowPlaying::default();
            let Some(s) = self.session() else { return (np, None) };
            let Ok(props) = s.TryGetMediaPropertiesAsync().and_then(|op| op.get()) else { return (np, None) };
            np.title = props.Title().map(|h| h.to_string()).unwrap_or_default();
            np.artist = props.Artist().map(|h| h.to_string()).unwrap_or_default();
            if np.artist.is_empty() {
                np.artist = props.AlbumArtist().map(|h| h.to_string()).unwrap_or_default();
            }
            np.source = super::friendly_source(&s.SourceAppUserModelId().map(|h| h.to_string()).unwrap_or_default());
            if let Ok(info) = s.GetPlaybackInfo() {
                np.playing = info.PlaybackStatus().map(|st| st == Status::Playing).unwrap_or(false);
            }
            if let Ok(tl) = s.GetTimelineProperties() {
                let start = tl.StartTime().map(|t| t.Duration).unwrap_or(0);
                let end = tl.EndTime().map(|t| t.Duration).unwrap_or(0);
                let mut pos = tl.Position().map(|t| t.Duration).unwrap_or(0) - start;
                if np.playing {
                    // Position is only refreshed on events; extrapolate from LastUpdatedTime.
                    if let Ok(last) = tl.LastUpdatedTime() {
                        let now = std::time::SystemTime::now()
                            .duration_since(std::time::UNIX_EPOCH)
                            .map(|d| d.as_nanos() as i64 / 100 + 116_444_736_000_000_000)
                            .unwrap_or(0);
                        let delta = now - last.UniversalTime;
                        if delta > 0 && delta < 36_000_000_000 {
                            pos += delta;
                        }
                    }
                }
                let dur = end - start;
                np.dur_ms = (dur.max(0) / 10_000) as u64;
                np.pos_ms = ((pos.max(0) / 10_000) as u64).min(np.dur_ms.max(0));
            }
            np.valid = !np.title.is_empty();
            (np, None)
        }

        pub fn thumbnail(&mut self) -> Option<Vec<u8>> {
            let s = self.session()?;
            let props = s.TryGetMediaPropertiesAsync().ok()?.get().ok()?;
            let thumb = props.Thumbnail().ok()?;
            let stream = thumb.OpenReadAsync().ok()?.get().ok()?;
            let size = stream.Size().ok()? as u32;
            if size == 0 {
                return None;
            }
            let reader = DataReader::CreateDataReader(&stream).ok()?;
            reader.LoadAsync(size).ok()?.get().ok()?;
            let mut buf = vec![0u8; size as usize];
            reader.ReadBytes(&mut buf).ok()?;
            Some(buf)
        }

        pub fn control(&mut self, action: &str) {
            if let Some(s) = self.session() {
                let _ = match action {
                    "playpause" => s.TryTogglePlayPauseAsync().and_then(|o| o.get()),
                    "next" => s.TrySkipNextAsync().and_then(|o| o.get()),
                    "prev" => s.TrySkipPreviousAsync().and_then(|o| o.get()),
                    _ => Ok(false),
                };
            }
        }
    }
}

#[cfg(not(windows))]
mod imp {
    use super::*;
    pub struct Source;
    impl Source {
        pub fn new() -> Self {
            Self
        }
        pub fn poll(&mut self) -> (NowPlaying, Option<Vec<u8>>) {
            (NowPlaying::default(), None)
        }
        pub fn thumbnail(&mut self) -> Option<Vec<u8>> {
            None
        }
        pub fn control(&mut self, _a: &str) {}
    }
}

pub use imp::Source;
