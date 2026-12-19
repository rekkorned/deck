//! PC audio for Deck apps. Captures what Windows is playing (WASAPI loopback), measures level,
//! peak, stereo correlation and a 16-band spectrum, and streams it to Deck ~25×/s — but only
//! while an app on Deck reads `audio()` (Deck sends "audio_sub" keep-alives every 2 s).

use serde_json::{json, Value};
use std::sync::Mutex;
use std::time::{Duration, Instant};

pub const BANDS: usize = 16;
const FFT_N: usize = 2048;
const RMS_SECS: f32 = 0.05;
const DB_FLOOR: f32 = -72.0;

static LAST_SUB: Mutex<Option<Instant>> = Mutex::new(None);

/// Deck asked for audio (keep-alive).
pub fn subscribe() {
    *LAST_SUB.lock().unwrap() = Some(Instant::now());
}

fn wanted() -> bool {
    LAST_SUB.lock().unwrap().is_some_and(|t| t.elapsed() < Duration::from_secs(5))
}

// ------------------------------------------------------------------ analysis (platform independent)

/// The last FFT_N samples per channel, plus peaks since the last frame was sent.
pub struct Ring {
    l: Vec<f32>,
    r: Vec<f32>,
    pos: usize,
    filled: usize,
    peak_l: f32,
    peak_r: f32,
    pub rate: u32,
    pub last_push: Option<Instant>,
}

impl Ring {
    pub fn new(rate: u32) -> Self {
        Self { l: vec![0.0; FFT_N], r: vec![0.0; FFT_N], pos: 0, filled: 0, peak_l: 0.0, peak_r: 0.0, rate, last_push: None }
    }

    pub fn push(&mut self, l: f32, r: f32) {
        let (l, r) = (if l.is_finite() { l } else { 0.0 }, if r.is_finite() { r } else { 0.0 });
        self.l[self.pos] = l;
        self.r[self.pos] = r;
        self.pos = (self.pos + 1) % FFT_N;
        self.filled = (self.filled + 1).min(FFT_N);
        self.peak_l = self.peak_l.max(l.abs());
        self.peak_r = self.peak_r.max(r.abs());
    }

    /// Pushes interleaved samples with `ch` channels (mono is used for both sides).
    pub fn push_interleaved(&mut self, data: &[f32], ch: usize) {
        if ch == 0 {
            return;
        }
        for f in data.chunks_exact(ch) {
            let l = f[0];
            let r = if ch > 1 { f[1] } else { f[0] };
            self.push(l, r);
        }
        self.last_push = Some(Instant::now());
    }

    /// Samples in time order (oldest first).
    fn ordered(&self, v: &[f32]) -> Vec<f32> {
        let mut o = Vec::with_capacity(FFT_N);
        o.extend_from_slice(&v[self.pos..]);
        o.extend_from_slice(&v[..self.pos]);
        o
    }

    /// Measures the current window and resets the peaks.
    pub fn frame(&mut self) -> Value {
        let silent = self.filled == 0 || self.last_push.map_or(true, |t| t.elapsed() > Duration::from_millis(250));
        if silent {
            // loopback delivers nothing while nothing plays
            self.peak_l = 0.0;
            self.peak_r = 0.0;
            return json!({"t":"audio","l":0,"r":0,"pl":0,"pr":0,"corr":null,"bands":vec![0; BANDS],"bpan":vec![0; BANDS],"bcorr":vec![1; BANDS]});
        }
        let l = self.ordered(&self.l);
        let r = self.ordered(&self.r);
        let a = analyze(&l, &r, self.rate, self.peak_l, self.peak_r);
        self.peak_l = 0.0;
        self.peak_r = 0.0;
        a
    }
}

fn r3(v: f32) -> f64 {
    ((v as f64) * 1000.0).round() / 1000.0
}

/// l / r: the last FFT_N samples, oldest first.
pub fn analyze(l: &[f32], r: &[f32], rate: u32, peak_l: f32, peak_r: f32) -> Value {
    let n = l.len().min(r.len());
    // RMS over the last 50 ms
    let k = ((rate as f32 * RMS_SECS) as usize).clamp(1, n);
    let rms = |v: &[f32]| (v[n - k..n].iter().map(|x| x * x).sum::<f32>() / k as f32).sqrt();
    // correlation over the whole window: +1 mono, 0 wide/unrelated, −1 out of phase
    let (mut lr, mut ll, mut rr) = (0f64, 0f64, 0f64);
    for i in 0..n {
        let (a, b) = (l[i] as f64, r[i] as f64);
        lr += a * b;
        ll += a * a;
        rr += b * b;
    }
    let energy = (ll * rr).sqrt();
    let corr = if energy > 1e-7 * n as f64 { Some(((lr / energy) as f32).clamp(-1.0, 1.0)) } else { None };

    let sp = spectrum(l, r, rate);
    let list = |v: &[f32; BANDS]| v.iter().map(|b| r3(*b)).collect::<Vec<_>>();
    json!({
        "t": "audio",
        "l": r3(rms(l)), "r": r3(rms(r)),
        "pl": r3(peak_l.min(4.0)), "pr": r3(peak_r.min(4.0)),
        "corr": corr.map(r3),
        "bands": list(&sp.level),
        "bpan": list(&sp.pan),
        "bcorr": list(&sp.corr),
    })
}

pub struct Spectrum {
    /// 0..1 for −72..0 dBFS of the mid signal (a full-scale sine reads 1)
    pub level: [f32; BANDS],
    /// where the band sits: −1 left … 0 centre … +1 right
    pub pan: [f32; BANDS],
    /// phase correlation of the band: +1 in phase … 0 wide … −1 out of phase
    pub corr: [f32; BANDS],
}

/// 16 log-spaced bands, 30 Hz – 16 kHz.
pub fn spectrum(l: &[f32], r: &[f32], rate: u32) -> Spectrum {
    let n = FFT_N.min(l.len()).min(r.len());
    let n = if n.is_power_of_two() { n } else { n.next_power_of_two() / 2 };
    let (mut lre, mut lim, mut rre, mut rim) = (vec![0f32; n], vec![0f32; n], vec![0f32; n], vec![0f32; n]);
    let off_l = l.len() - n;
    let off_r = r.len() - n;
    for i in 0..n {
        let w = 0.5 - 0.5 * (2.0 * std::f32::consts::PI * i as f32 / n as f32).cos(); // Hann
        lre[i] = l[off_l + i] * w;
        rre[i] = r[off_r + i] * w;
    }
    fft(&mut lre, &mut lim);
    fft(&mut rre, &mut rim);
    let mut out = Spectrum { level: [0.0; BANDS], pan: [0.0; BANDS], corr: [1.0; BANDS] };
    let (lo_hz, hi_hz) = (30f32, 16000f32.min(rate as f32 / 2.0));
    let bin_hz = rate as f32 / n as f32;
    for b in 0..BANDS {
        let f0 = lo_hz * (hi_hz / lo_hz).powf(b as f32 / BANDS as f32);
        let f1 = lo_hz * (hi_hz / lo_hz).powf((b + 1) as f32 / BANDS as f32);
        let i0 = ((f0 / bin_hz).floor() as usize).max(1);
        let i1 = ((f1 / bin_hz).ceil() as usize).max(i0 + 1).min(n / 2);
        let (mut m, mut el, mut er, mut x) = (0f32, 0f64, 0f64, 0f64);
        for i in i0..i1 {
            let (mr, mi) = ((lre[i] + rre[i]) * 0.5, (lim[i] + rim[i]) * 0.5);
            m = m.max((mr * mr + mi * mi).sqrt());
            el += (lre[i] * lre[i] + lim[i] * lim[i]) as f64;
            er += (rre[i] * rre[i] + rim[i] * rim[i]) as f64;
            x += (lre[i] * rre[i] + lim[i] * rim[i]) as f64;
        }
        // a Hann-windowed sine of amplitude A peaks at A·N/4
        let db = 20.0 * (m * 4.0 / n as f32).max(1e-9).log10();
        out.level[b] = ((db - DB_FLOOR) / -DB_FLOOR).clamp(0.0, 1.0);
        let (al, ar) = (el.sqrt(), er.sqrt());
        if al + ar > 1e-6 * n as f64 {
            out.pan[b] = ((ar - al) / (ar + al)) as f32;
        }
        if el * er > 1e-12 * (n * n) as f64 {
            out.corr[b] = ((x / (el * er).sqrt()) as f32).clamp(-1.0, 1.0);
        }
    }
    out
}

/// In-place radix-2 FFT (len must be a power of two).
fn fft(re: &mut [f32], im: &mut [f32]) {
    let n = re.len();
    let mut j = 0;
    for i in 1..n {
        let mut bit = n >> 1;
        while j & bit != 0 {
            j ^= bit;
            bit >>= 1;
        }
        j |= bit;
        if i < j {
            re.swap(i, j);
            im.swap(i, j);
        }
    }
    let mut len = 2;
    while len <= n {
        let ang = -2.0 * std::f32::consts::PI / len as f32;
        let (wr, wi) = (ang.cos(), ang.sin());
        for start in (0..n).step_by(len) {
            let (mut cr, mut ci) = (1f32, 0f32);
            for k in 0..len / 2 {
                let (a, b) = (start + k, start + k + len / 2);
                let tr = re[b] * cr - im[b] * ci;
                let ti = re[b] * ci + im[b] * cr;
                re[b] = re[a] - tr;
                im[b] = im[a] - ti;
                re[a] += tr;
                im[a] += ti;
                let ncr = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = ncr;
            }
        }
        len <<= 1;
    }
}

// ------------------------------------------------------------------ capture (Windows)

#[cfg(windows)]
pub fn spawn(app: tauri::AppHandle, hub: std::sync::Arc<crate::device::Hub>) {
    use cpal::traits::{DeviceTrait, HostTrait, StreamTrait};
    use std::sync::atomic::{AtomicBool, Ordering};
    use std::sync::Arc;

    fn open(ring: &Arc<Mutex<Ring>>, broken: &Arc<AtomicBool>) -> Result<(cpal::Stream, String), String> {
        let host = cpal::default_host();
        let dev = host.default_output_device().ok_or("no audio output device")?;
        let name = dev.name().unwrap_or_default();
        let cfg = dev.default_output_config().map_err(|e| e.to_string())?;
        let ch = cfg.channels() as usize;
        *ring.lock().unwrap() = Ring::new(cfg.sample_rate().0);
        let (r1, r2) = (ring.clone(), ring.clone());
        let b1 = broken.clone();
        let on_err = move |_e: cpal::StreamError| b1.store(true, Ordering::Relaxed);
        // building an input stream on an output device = WASAPI loopback
        let stream = match cfg.sample_format() {
            cpal::SampleFormat::F32 => dev.build_input_stream(
                &cfg.config(),
                move |d: &[f32], _: &cpal::InputCallbackInfo| r1.lock().unwrap().push_interleaved(d, ch),
                on_err,
                None,
            ),
            cpal::SampleFormat::I16 => dev.build_input_stream(
                &cfg.config(),
                move |d: &[i16], _: &cpal::InputCallbackInfo| {
                    let f: Vec<f32> = d.iter().map(|s| *s as f32 / 32768.0).collect();
                    r2.lock().unwrap().push_interleaved(&f, ch)
                },
                on_err,
                None,
            ),
            f => return Err(format!("unsupported sample format {f:?}")),
        }
        .map_err(|e| e.to_string())?;
        stream.play().map_err(|e| e.to_string())?;
        Ok((stream, name))
    }

    std::thread::spawn(move || {
        let ring = Arc::new(Mutex::new(Ring::new(48000)));
        let broken = Arc::new(AtomicBool::new(false));
        let mut stream: Option<(cpal::Stream, String)> = None;
        let mut checked = Instant::now();
        let mut failed_logged = false;
        loop {
            let want = wanted() && hub.connected();
            if !want {
                stream = None;
                std::thread::sleep(Duration::from_millis(200));
                continue;
            }
            // reopen when the stream broke or the default output changed (headphones ↔ speakers)
            if stream.is_some() && checked.elapsed() > Duration::from_secs(3) {
                checked = Instant::now();
                let now = cpal::default_host().default_output_device().and_then(|d| d.name().ok()).unwrap_or_default();
                if broken.swap(false, Ordering::Relaxed) || stream.as_ref().is_some_and(|s| s.1 != now) {
                    stream = None;
                }
            }
            if stream.is_none() {
                match open(&ring, &broken) {
                    Ok(s) => {
                        crate::diag::log(&app, format!("audio: listening to {}", s.1));
                        stream = Some(s);
                        failed_logged = false;
                    }
                    Err(e) => {
                        if !failed_logged {
                            crate::diag::log(&app, format!("audio: {e}"));
                            failed_logged = true;
                        }
                        std::thread::sleep(Duration::from_secs(2));
                        continue;
                    }
                }
            }
            let frame = ring.lock().unwrap().frame();
            hub.send_json(&frame);
            std::thread::sleep(Duration::from_millis(40));
        }
    });
}

#[cfg(not(windows))]
pub fn spawn(_app: tauri::AppHandle, _hub: std::sync::Arc<crate::device::Hub>) {}

#[cfg(test)]
mod tests {
    use super::*;

    fn sine(f: f32, amp: f32, rate: u32, phase: f32) -> Vec<f32> {
        (0..FFT_N).map(|i| amp * (2.0 * std::f32::consts::PI * f * i as f32 / rate as f32 + phase).sin()).collect()
    }

    #[test]
    fn levels_and_correlation() {
        let s = sine(1000.0, 0.5, 48000, 0.0);
        let a = analyze(&s, &s, 48000, 0.5, 0.5);
        let rms = a["l"].as_f64().unwrap();
        assert!((rms - 0.5 / 2f64.sqrt()).abs() < 0.01, "rms {rms}");
        assert!((a["corr"].as_f64().unwrap() - 1.0).abs() < 0.01);
        let inv: Vec<f32> = s.iter().map(|x| -x).collect();
        assert!((analyze(&s, &inv, 48000, 0.5, 0.5)["corr"].as_f64().unwrap() + 1.0).abs() < 0.01);
        let q = sine(1000.0, 0.5, 48000, std::f32::consts::FRAC_PI_2);
        assert!(analyze(&s, &q, 48000, 0.5, 0.5)["corr"].as_f64().unwrap().abs() < 0.05);
        let z = vec![0f32; FFT_N];
        assert!(analyze(&z, &z, 48000, 0.0, 0.0)["corr"].is_null());
    }

    #[test]
    fn spectrum_finds_the_tone() {
        for (f, want) in [(100.0, 4), (1000.0, 8), (8000.0, 14)] {
            let s = sine(f, 1.0, 48000, 0.0);
            let b = spectrum(&s, &s, 48000).level;
            let top = (0..BANDS).max_by(|x, y| b[*x].total_cmp(&b[*y])).unwrap();
            assert!((top as i32 - want as i32).abs() <= 1, "{f} Hz → band {top}, {b:?}");
            assert!(b[top] > 0.95, "full scale should read ~1, got {}", b[top]);
        }
    }

    #[test]
    fn band_direction_and_phase() {
        let z = vec![0f32; FFT_N];
        let bass = sine(100.0, 0.5, 48000, 0.0);
        let hat = sine(8000.0, 0.5, 48000, 0.0);
        // bass only on the left, hats only on the right
        let sp = spectrum(&bass, &hat, 48000);
        assert!(sp.pan[3] < -0.9 && sp.pan[14] > 0.9, "{:?}", sp.pan);
        // same in both = centre, in phase; inverted = out of phase
        let sp = spectrum(&bass, &bass, 48000);
        assert!(sp.pan[3].abs() < 0.05 && sp.corr[3] > 0.95);
        let inv: Vec<f32> = bass.iter().map(|x| -x).collect();
        assert!(spectrum(&bass, &inv, 48000).corr[3] < -0.95);
        // silent bands stay centred and in phase
        let sp = spectrum(&z, &z, 48000);
        assert!(sp.pan[0] == 0.0 && sp.corr[0] == 1.0);
    }
}
