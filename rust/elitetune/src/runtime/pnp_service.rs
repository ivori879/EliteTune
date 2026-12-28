//! Balayage PnP en arriere-plan (toutes les 3 s, ou sur demande) : l'UI lit le dernier resultat.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::thread::JoinHandle;
use std::time::Duration;

use et_core::device::PnpDevice;

use super::log;
use crate::sys::pnp::scan_xbox_pnp_devices;

struct Shared {
    devices: Mutex<(Vec<PnpDevice>, u64)>,
    rescan: Mutex<bool>,
    cv: Condvar,
    stop: AtomicBool,
}

pub struct PnpService {
    sh: Arc<Shared>,
    thread: Option<JoinHandle<()>>,
}

impl PnpService {
    pub fn new() -> Self {
        let sh = Arc::new(Shared { devices: Mutex::new((Vec::new(), 0)), rescan: Mutex::new(false), cv: Condvar::new(), stop: AtomicBool::new(false) });
        let s2 = sh.clone();
        let thread = std::thread::Builder::new()
            .name("EliteTune PnP".into())
            .spawn(move || {
                let mut last_count = usize::MAX;
                while !s2.stop.load(Ordering::SeqCst) {
                    let found = scan_xbox_pnp_devices();
                    if found.len() != last_count {
                        last_count = found.len();
                        log::info(format!("PnP : {} noeud(s) Xbox detecte(s)", found.len()));
                    }
                    {
                        let mut d = s2.devices.lock().unwrap();
                        d.0 = found;
                        d.1 += 1;
                    }
                    let g = s2.rescan.lock().unwrap();
                    let (mut g, _) = s2.cv.wait_timeout_while(g, Duration::from_secs(3), |r| !*r && !s2.stop.load(Ordering::SeqCst)).unwrap();
                    *g = false;
                }
            })
            .expect("thread PnP");
        Self { sh, thread: Some(thread) }
    }

    pub fn request_rescan(&self) {
        *self.sh.rescan.lock().unwrap() = true;
        self.sh.cv.notify_all();
    }

    pub fn devices(&self) -> Vec<PnpDevice> {
        self.sh.devices.lock().unwrap().0.clone()
    }
}

impl Drop for PnpService {
    fn drop(&mut self) {
        self.sh.stop.store(true, Ordering::SeqCst);
        self.sh.cv.notify_all();
        if let Some(t) = self.thread.take() {
            let _ = t.join();
        }
    }
}
