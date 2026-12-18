//! CPU / GPU / RAM sampling.
use serde::Serialize;
use sysinfo::System;

#[derive(Serialize, Clone, Debug, Default)]
#[serde(rename_all = "camelCase")]
pub struct Stats {
    pub cpu: f32,
    pub gpu: f32,
    pub ram: f32,
    pub ghz: f32,
    pub gpu_temp: Option<f32>,
    pub ram_used: f32,
    pub ram_total: f32,
    pub gpu_name: String,
}

pub struct Sampler {
    sys: System,
    #[cfg(windows)]
    nvml: Option<nvml_wrapper::Nvml>,
}

impl Sampler {
    pub fn new() -> Self {
        let mut sys = System::new();
        sys.refresh_cpu_usage();
        Self {
            sys,
            #[cfg(windows)]
            nvml: nvml_wrapper::Nvml::init().ok(),
        }
    }

    pub fn sample(&mut self) -> Stats {
        self.sys.refresh_cpu_usage();
        self.sys.refresh_cpu_frequency();
        self.sys.refresh_memory();
        let gb = 1024.0 * 1024.0 * 1024.0;
        let total = self.sys.total_memory() as f32 / gb;
        let used = self.sys.used_memory() as f32 / gb;
        let cpus = self.sys.cpus();
        let mhz = if cpus.is_empty() { 0 } else { cpus.iter().map(|c| c.frequency()).max().unwrap_or(0) };
        let mut s = Stats {
            cpu: self.sys.global_cpu_usage(),
            ram: if total > 0.0 { used / total * 100.0 } else { 0.0 },
            ram_used: used,
            ram_total: total,
            ghz: mhz as f32 / 1000.0,
            ..Default::default()
        };
        #[cfg(windows)]
        if let Some(n) = &self.nvml {
            if let Ok(d) = n.device_by_index(0) {
                if let Ok(u) = d.utilization_rates() {
                    s.gpu = u.gpu as f32;
                }
                if let Ok(t) = d.temperature(nvml_wrapper::enum_wrappers::device::TemperatureSensor::Gpu) {
                    s.gpu_temp = Some(t as f32);
                }
                if let Ok(name) = d.name() {
                    s.gpu_name = name;
                }
            }
        }
        s
    }
}

pub fn device_message(s: &Stats) -> serde_json::Value {
    serde_json::json!({
        "t": "stats",
        "cpu": (s.cpu * 10.0).round() / 10.0,
        "gpu": s.gpu,
        "ram": (s.ram * 10.0).round() / 10.0,
        "ghz": (s.ghz * 10.0).round() / 10.0,
        "gpuTemp": s.gpu_temp.unwrap_or(-1.0),
        "ramUsed": (s.ram_used * 10.0).round() / 10.0,
        "ramTotal": s.ram_total.round(),
    })
}
