//! Thread temps reel : interroge la source a ~1 kHz, horodate chaque changement d'etat, le pousse vers
//! l'UI (file sans verrou) et, si une sortie est branchee, l'injecte dans la manette virtuelle DANS LE
//! MEME cycle (pas de file intermediaire => latence ajoutee minimale). Le moteur s'applique entre
//! lecture et envoi ; l'UI recoit le brut.

use std::sync::atomic::{AtomicBool, AtomicI32, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;

use et_core::engine::{process_filtered, EngineConfig, EngineState};
use et_core::report_rate::{ReportRateMeter, ReportStats};
use et_core::sample_window::{SampleStats, SampleWindow};
use et_core::spsc_ring::SpscRing;
use et_core::RawState;
use et_core::device::{PID_XBOX_GIP_GENERIC, VID_MICROSOFT};
use windows::core::w;
use windows::Win32::Foundation::{CloseHandle, HANDLE};
use windows::Win32::Media::{timeBeginPeriod, timeEndPeriod};
use windows::Win32::System::Threading::{
    AvRevertMmThreadCharacteristics, AvSetMmThreadCharacteristicsW, AvSetMmThreadPriority, CreateWaitableTimerExW,
    GetCurrentThread, SetThreadPriority, SetWaitableTimer, WaitForSingleObject, AVRT_PRIORITY_HIGH,
    CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, THREAD_PRIORITY_HIGHEST, TIMER_ALL_ACCESS,
};

use super::log;
use crate::sys::util::{qpc, qpc_freq};
use crate::sys::vigem::X360Sink;
use crate::sys::xinput::{DeviceInfo, XInputSource};

#[derive(Clone, Debug, Default)]
pub struct PollStats {
    /// Frequence reelle de la boucle d'interrogation.
    pub loop_hz: f64,
    /// Pire ecart entre deux iterations (fenetre 250 ms).
    pub max_gap_ms: f64,
    /// Cout moyen d'un appel de lecture.
    pub avg_read_us: f64,
    /// Thread enregistre en MMCSS « Games ».
    pub mmcss: bool,
    pub high_res_timer: bool,
    /// Echantillons perdus (UI trop lente).
    pub dropped: u64,
}

#[derive(Clone, Debug, Default)]
pub struct OutputStats {
    pub attached: bool,
    pub submitted: u64,
    pub failures: u64,
    /// Lecture -> traitement -> injection terminee, par etat transmis.
    pub latency_us: SampleStats,
    /// Reglages reellement appliques par le thread temps reel.
    pub engine_enabled: bool,
    pub engine_version: u64,
}

#[derive(Clone, Debug, Default)]
pub struct PollerStatus {
    pub connected: bool,
    pub device: DeviceInfo,
    pub rate: ReportStats,
    pub poll: PollStats,
    pub output: OutputStats,
    /// Incremente a chaque (re)connexion.
    pub connect_generation: u64,
}

pub type SharedSink = Arc<Mutex<X360Sink>>;

/// Derniere sortie traitee des sticks (filtre RC compris).
#[derive(Clone, Copy, Debug, Default)]
pub struct StickOut {
    pub lx: i16,
    pub ly: i16,
    pub rx: i16,
    pub ry: i16,
}

struct Shared {
    ring: SpscRing<RawState, 8192>,
    status: Mutex<PollerStatus>,
    sink: Mutex<Option<SharedSink>>,
    sink_version: AtomicU64,
    epoch: AtomicU64,
    excluded: AtomicI32,
    phys_slot: AtomicI32,
    running: AtomicBool,
    stop: AtomicBool,
    pending_cfg: Mutex<EngineConfig>,
    cfg_version: AtomicU64,
    out_sticks: AtomicU64,
    filter_resets: AtomicU64,
}

pub struct Poller {
    sh: Arc<Shared>,
    thread: Mutex<Option<JoinHandle<()>>>,
}

fn pack_sticks(s: &RawState) -> u64 {
    let u = |v: i16| v as u16 as u64;
    u(s.lx) | (u(s.ly) << 16) | (u(s.rx) << 32) | (u(s.ry) << 48)
}

fn describe_device(d: &DeviceInfo) -> String {
    if d.vid_pid_known {
        format!(
            "slot {}, VID {:04X} PID {:04X} (v{:04X}) - {} {}",
            d.slot,
            d.vid,
            d.pid,
            d.product_version,
            d.desc.map_or("manette non repertoriee", |x| x.name),
            d.desc.map_or("", |x| x.transport.name())
        )
    } else {
        format!("slot {}, VID/PID inconnus", d.slot)
    }
}

impl Poller {
    pub fn new() -> Self {
        Self {
            sh: Arc::new(Shared {
                ring: SpscRing::default(),
                status: Mutex::new(PollerStatus::default()),
                sink: Mutex::new(None),
                sink_version: AtomicU64::new(0),
                epoch: AtomicU64::new(0),
                excluded: AtomicI32::new(-1),
                phys_slot: AtomicI32::new(-1),
                running: AtomicBool::new(false),
                stop: AtomicBool::new(false),
                pending_cfg: Mutex::new(EngineConfig::default()),
                cfg_version: AtomicU64::new(0),
                out_sticks: AtomicU64::new(0),
                filter_resets: AtomicU64::new(0),
            }),
            thread: Mutex::new(None),
        }
    }

    pub fn start(&self) {
        let mut t = self.thread.lock().unwrap();
        if t.is_some() {
            return;
        }
        self.sh.running.store(true, Ordering::SeqCst);
        let sh = self.sh.clone();
        *t = Some(std::thread::Builder::new().name("EliteTune RT".into()).spawn(move || run(sh)).expect("thread temps reel"));
    }

    pub fn stop(&self) {
        let Some(h) = self.thread.lock().unwrap().take() else { return };
        self.sh.stop.store(true, Ordering::SeqCst);
        let _ = h.join();
        self.sh.running.store(false, Ordering::SeqCst);
    }

    /// Consommateur unique : l'UI.
    pub fn pop_sample(&self) -> Option<RawState> {
        self.sh.ring.pop()
    }

    pub fn status(&self) -> PollerStatus {
        self.sh.status.lock().unwrap_or_else(|e| e.into_inner()).clone()
    }

    /// Branche / debranche la sortie. Au retour, le thread temps reel n'utilise plus l'ancienne
    /// sortie : elle peut etre detruite sans risque.
    pub fn set_sink(&self, sink: Option<SharedSink>) {
        *self.sh.sink.lock().unwrap() = sink;
        self.sh.sink_version.fetch_add(1, Ordering::Release);
        if !self.sh.running.load(Ordering::SeqCst) {
            return;
        }
        // Attendre deux iterations completes : l'ancienne sortie n'est plus utilisee.
        let e0 = self.sh.epoch.load(Ordering::Acquire);
        for _ in 0..500 {
            if self.sh.epoch.load(Ordering::Acquire) >= e0 + 2 {
                break;
            }
            std::thread::sleep(std::time::Duration::from_millis(1));
        }
    }

    pub fn set_excluded_slot(&self, slot: i32) {
        self.sh.excluded.store(slot, Ordering::Relaxed);
    }

    pub fn physical_slot(&self) -> i32 {
        self.sh.phys_slot.load(Ordering::Relaxed)
    }

    pub fn phys_slot_handle(&self) -> PhysSlot {
        PhysSlot(self.sh.clone())
    }

    /// Nouveaux reglages du moteur (copies, sanitize applique ici). Pris en compte au cycle suivant
    /// sans jamais bloquer le thread temps reel (try_lock). Renvoie la version publiee.
    pub fn set_engine_config(&self, cfg: &EngineConfig) -> u64 {
        let mut g = self.sh.pending_cfg.lock().unwrap();
        *g = *cfg;
        g.sanitize();
        self.sh.cfg_version.fetch_add(1, Ordering::Release) + 1
    }

    /// Arret d'urgence depuis un autre thread (raccourci Ctrl+Alt+B) : traitement coupe au cycle
    /// suivant, sans attendre l'interface.
    pub fn force_engine_off(&self) {
        let mut g = self.sh.pending_cfg.lock().unwrap();
        g.enabled = false;
        self.sh.cfg_version.fetch_add(1, Ordering::Release);
    }

    pub fn processed_sticks(&self) -> StickOut {
        let v = self.sh.out_sticks.load(Ordering::Relaxed);
        let s = |sh: u32| ((v >> sh) & 0xFFFF) as u16 as i16;
        StickOut { lx: s(0), ly: s(16), rx: s(32), ry: s(48) }
    }

    pub fn filter_resets(&self) -> u64 {
        self.sh.filter_resets.load(Ordering::Relaxed)
    }
}

impl Drop for Poller {
    fn drop(&mut self) {
        self.stop();
    }
}

/// Lecture du slot physique depuis un autre thread (vibrations).
#[derive(Clone)]
pub struct PhysSlot(Arc<Shared>);

impl PhysSlot {
    pub fn get(&self) -> i32 {
        self.0.phys_slot.load(Ordering::Relaxed)
    }
}

struct RtCtx {
    cfg: EngineConfig,
    est: EngineState,
    last_proc_t: f64,
    settling: bool,
    last_out: RawState,
}

impl RtCtx {
    /// Traite un etat et l'envoie a la sortie. only_if_changed : n'envoie que si les sticks ou
    /// gachettes ont change. Renvoie true si l'envoi a reussi.
    fn process_and_submit(&mut self, sh: &Shared, st: &mut PollerStatus, input: &RawState, sink: Option<&SharedSink>, now: f64, only_if_changed: bool) -> bool {
        let (o, settling) = process_filtered(input, &self.cfg, &mut self.est, now - self.last_proc_t);
        self.settling = settling;
        self.last_proc_t = now;
        let l = &self.last_out;
        let same = o.lx == l.lx && o.ly == l.ly && o.rx == l.rx && o.ry == l.ry && o.lt == l.lt && o.rt == l.rt && o.buttons == l.buttons;
        self.last_out = o;
        sh.out_sticks.store(pack_sticks(&o), Ordering::Relaxed);
        let Some(sk) = sink else { return false };
        if only_if_changed && same {
            return false;
        }
        let ok = sk.lock().map(|mut s| s.submit(&o)).unwrap_or(false);
        if ok {
            st.output.submitted += 1;
        } else {
            st.output.failures += 1;
        }
        ok
    }

    fn reset_filter(&mut self, sh: &Shared, now: f64) {
        self.est.reset();
        self.settling = false;
        self.last_proc_t = now;
        sh.filter_resets.fetch_add(1, Ordering::Relaxed);
    }
}

fn run(sh: Arc<Shared>) {
    unsafe {
        timeBeginPeriod(1);
    }
    let mut local = PollerStatus::default();
    let timer: Option<HANDLE> = unsafe {
        match CreateWaitableTimerExW(None, None, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS.0) {
            Ok(h) => {
                local.poll.high_res_timer = true;
                Some(h)
            }
            Err(_) => CreateWaitableTimerExW(None, None, 0, TIMER_ALL_ACCESS.0).ok(),
        }
    };
    let mut task_index = 0u32;
    let mmcss = unsafe { AvSetMmThreadCharacteristicsW(w!("Games"), &mut task_index) }.ok();
    local.poll.mmcss = mmcss.is_some();
    unsafe {
        match mmcss {
            Some(h) => {
                let _ = AvSetMmThreadPriority(h, AVRT_PRIORITY_HIGH);
            }
            None => {
                let _ = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
            }
        }
    }
    log::info(format!(
        "Boucle temps reel demarree : timer {}, MMCSS {}",
        if local.poll.high_res_timer { "haute resolution" } else { "standard" },
        if local.poll.mmcss { "actif (Games)" } else { "indisponible" }
    ));
    if !local.poll.high_res_timer {
        log::warn("Timer haute resolution indisponible (Windows < 10 1803 ?) : boucle moins reguliere.");
    }

    let inv_f = 1.0 / qpc_freq();
    let now_s = || qpc() as f64 * inv_f;

    let mut source = XInputSource::default();
    let mut rate = ReportRateMeter::default();
    let mut latency: SampleWindow<2048> = SampleWindow::default();
    let mut have_device = false;
    let mut last_packet = 0u32;
    let mut first_packet = true;
    let mut last_scan = -10.0;
    let mut last_publish = now_s();
    let mut last_loop = last_publish;
    let mut loops = 0u32;
    let mut max_gap = 0.0f64;
    let mut read_time_acc = 0.0f64;
    let mut reads = 0u32;
    let mut dropped = 0u64;
    let mut sink: Option<SharedSink> = None;
    let mut sink_seen = u64::MAX;
    let mut cfg_seen = 0u64;
    let mut last_raw = RawState::default();
    let mut ctx = RtCtx { cfg: EngineConfig::default(), est: EngineState::default(), last_proc_t: now_s(), settling: false, last_out: RawState::default() };

    const PERIOD_S: f64 = 0.001;
    let mut next_deadline = now_s();

    while !sh.stop.load(Ordering::Relaxed) {
        let t = now_s();
        max_gap = max_gap.max(t - last_loop);
        last_loop = t;
        loops += 1;

        // Sortie : changement publie par set_sink (verrou pris seulement a ce moment-la).
        let sv = sh.sink_version.load(Ordering::Acquire);
        if sv != sink_seen {
            if let Ok(g) = sh.sink.try_lock() {
                sink_seen = sv;
                sink = g.clone();
                drop(g);
                latency.reset();
                local.output.attached = sink.is_some();
                if let Some(sk) = &sink {
                    // Etat initial : neutre si aucune manette, sinon renvoi de l'etat courant.
                    first_packet = true;
                    if !have_device {
                        let _ = sk.lock().map(|mut s| s.submit(&RawState::default()));
                    }
                    log::info(format!("Sortie branchee : {}", X360Sink::NAME));
                } else {
                    log::info("Sortie debranchee");
                }
            }
        }
        source.set_excluded_slot(sh.excluded.load(Ordering::Relaxed));

        // Nouveaux reglages : copie si le verrou est libre, sinon au cycle suivant (jamais d'attente).
        let cv = sh.cfg_version.load(Ordering::Acquire);
        if cv != cfg_seen {
            if let Ok(g) = sh.pending_cfg.try_lock() {
                ctx.cfg = *g;
                cfg_seen = sh.cfg_version.load(Ordering::Relaxed);
                drop(g);
                local.output.engine_enabled = ctx.cfg.enabled;
                local.output.engine_version = cfg_seen;
                // Renvoyer tout de suite l'etat courant avec les nouveaux reglages (stick immobile inclus).
                if have_device {
                    ctx.process_and_submit(&sh, &mut local, &last_raw, sink.as_ref(), t, false);
                }
            }
        }

        if !have_device {
            if t - last_scan >= 1.0 {
                last_scan = t;
                if source.open() {
                    have_device = true;
                    first_packet = true;
                    rate.reset();
                    ctx.reset_filter(&sh, t);
                    local.connected = true;
                    local.device = source.info();
                    sh.phys_slot.store(local.device.slot, Ordering::Relaxed);
                    local.connect_generation += 1;
                    log::info(format!("Manette connectee : {} ; filtre RC reinitialise.", describe_device(&local.device)));
                    let d = &local.device;
                    if d.vid_pid_known && d.vid == VID_MICROSOFT && d.pid == PID_XBOX_GIP_GENERIC {
                        log::info("Identifiant XInput generique 045E:02FF (pilote Xbox de Windows) : modele deduit de la liste PnP.");
                    } else if !d.desc.is_some_and(|x| x.is_elite2) {
                        log::warn("La manette active n'est pas une Elite Series 2 : mode generique.");
                    }
                }
            }
        } else {
            let r0 = now_s();
            let read = source.read();
            read_time_acc += now_s() - r0;
            reads += 1;
            match read {
                None => {
                    have_device = false;
                    last_raw = RawState::default();
                    ctx.reset_filter(&sh, t);
                    ctx.last_out = RawState::default();
                    sh.out_sticks.store(0, Ordering::Relaxed);
                    local.connected = false;
                    sh.phys_slot.store(-1, Ordering::Relaxed);
                    log::warn(format!("Manette deconnectee ({}) ; filtre RC reinitialise.", describe_device(&local.device)));
                    // Securite : jamais de stick « colle » dans le jeu apres une deconnexion.
                    if let Some(sk) = &sink {
                        let _ = sk.lock().map(|mut s| s.submit(&RawState::default()));
                    }
                }
                Some(s) if first_packet || s.packet != last_packet => {
                    first_packet = false;
                    last_packet = s.packet;
                    last_raw = s;
                    // Moteur desactive => process_filtered renvoie l'etat brut tel quel.
                    if ctx.process_and_submit(&sh, &mut local, &s, sink.as_ref(), t, false) {
                        latency.add((now_s() - r0) * 1e6);
                    }
                    if !sh.ring.push(s) {
                        dropped += 1;
                    }
                    rate.on_packet(s.qpc as f64 * inv_f);
                }
                Some(_) if ctx.settling => {
                    // Stick immobile mais filtre RC pas encore arrive : on continue a converger a 1 kHz,
                    // sinon la sortie resterait figee en retrait de la position reelle.
                    ctx.process_and_submit(&sh, &mut local, &last_raw.clone(), sink.as_ref(), t, true);
                }
                Some(_) => {}
            }
        }

        let since = t - last_publish;
        if since >= 0.25 {
            local.rate = if have_device { rate.compute(t) } else { ReportStats::default() };
            local.poll.loop_hz = loops as f64 / since;
            local.poll.max_gap_ms = max_gap * 1000.0;
            local.poll.avg_read_us = if reads > 0 { read_time_acc / reads as f64 * 1e6 } else { 0.0 };
            local.poll.dropped = dropped;
            local.output.latency_us = latency.compute();
            *sh.status.lock().unwrap_or_else(|e| e.into_inner()) = local.clone();
            last_publish = t;
            loops = 0;
            max_gap = 0.0;
            read_time_acc = 0.0;
            reads = 0;
        }

        sh.epoch.fetch_add(1, Ordering::Release);

        // Echeances absolues (1 ms) : un reveil en retard raccourcit l'attente suivante, la frequence
        // moyenne reste ~1000 Hz au lieu de 1 ms + latence de reveil.
        next_deadline += PERIOD_S;
        let after = now_s();
        if after > next_deadline + 0.005 {
            next_deadline = after; // gros retard : on resynchronise
        }
        let remaining = next_deadline - after;
        if remaining > 0.0 {
            let due: i64 = -((remaining * 1e7) as i64); // relatif, unites de 100 ns
            let waited = timer.is_some_and(|h| unsafe {
                SetWaitableTimer(h, &due, 0, None, None, false).is_ok() && {
                    WaitForSingleObject(h, 10);
                    true
                }
            });
            if !waited {
                std::thread::sleep(std::time::Duration::from_millis(1));
            }
        }
    }

    // Laisser la manette virtuelle au neutre si elle survit a ce thread.
    if let Some(sk) = &sink {
        let _ = sk.lock().map(|mut s| s.submit(&RawState::default()));
    }
    drop(sink);
    sh.epoch.fetch_add(2, Ordering::Release);
    unsafe {
        if let Some(h) = mmcss {
            let _ = AvRevertMmThreadCharacteristics(h);
        }
        if let Some(h) = timer {
            let _ = CloseHandle(h);
        }
        timeEndPeriod(1);
    }
    log::info("Boucle temps reel arretee.");
}
