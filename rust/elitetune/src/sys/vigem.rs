//! Sortie ViGEmBus : manette Xbox 360 virtuelle (VID 045E / PID 028E). ViGEmBus est un pilote signe
//! mais archive (plus de mises a jour).

use std::sync::Arc;
use std::thread::JoinHandle;

use et_core::RawState;
use vigem_client::{Client, Error, TargetId, XButtons, XGamepad, Xbox360Wired};

pub type RumbleFn = Arc<dyn Fn(u8, u8) + Send + Sync>;

pub struct X360Sink {
    target: Option<Xbox360Wired<Client>>,
    user_index: i32,
    notify: Option<JoinHandle<()>>,
}

impl X360Sink {
    pub const NAME: &'static str = "ViGEmBus · Xbox 360 virtuelle";

    /// Err(message) si le bus est absent ou en erreur.
    pub fn create(on_rumble: Option<RumbleFn>) -> Result<X360Sink, String> {
        // Juste apres l'installation de ViGEmBus, Windows installe le pilote Xbox 360 au premier
        // branchement virtuel : la manette n'est pas « prete » a temps et doit etre retiree. On
        // reessaie avec une cible neuve, jusqu'a 4 fois sur ~6 s.
        let mut last = Error::NotPluggedIn;
        for attempt in 0..4 {
            if attempt > 0 {
                std::thread::sleep(std::time::Duration::from_millis(1500));
            }
            let client = match Client::connect() {
                Ok(c) => c,
                Err(Error::BusNotFound) => return Err("ViGEmBus n'est pas installé".into()),
                Err(e) => return Err(format!("Connexion à ViGEmBus impossible ({e})")),
            };
            let mut t = Xbox360Wired::new(client, TargetId::XBOX360_WIRED);
            match t.plugin() {
                Ok(()) => {}
                Err(Error::NoFreeSlot) => {
                    last = Error::NoFreeSlot;
                    continue;
                }
                Err(e) => return Err(format!("Création de la manette virtuelle impossible ({e})")),
            }
            if let Err(e) = t.wait_ready() {
                // Pilote < 1.17 : la requete d'attente n'existe pas (ERROR_INVALID_PARAMETER = 87),
                // la manette est consideree comme branchee. Sinon : pas prete, on la retire.
                if e != Error::WinError(87) {
                    let _ = t.unplug();
                    last = Error::NotPluggedIn;
                    continue;
                }
            }
            // L'index XInput est attribue de facon asynchrone par Windows.
            let mut user_index = -1;
            for _ in 0..100 {
                if let Ok(i) = t.get_user_index() {
                    user_index = i as i32;
                    break;
                }
                std::thread::sleep(std::time::Duration::from_millis(10));
            }
            let notify = on_rumble.and_then(|f| {
                let req = t.request_notification().ok()?;
                Some(req.spawn_thread(move |_, n| f(n.large_motor, n.small_motor)))
            });
            return Ok(X360Sink { target: Some(t), user_index, notify });
        }
        Err(match last {
            Error::NoFreeSlot => {
                "Plus de place pour une manette virtuelle : fermez les autres logiciels qui en créent (DS4Windows, Steam Input…)".into()
            }
            _ => "Windows n'a pas pu démarrer la manette virtuelle. Réessayez dans quelques secondes ; si l'erreur persiste, \
                  redémarrez le PC (pilote Xbox 360 à finir d'installer)"
                .into(),
        })
    }

    pub fn user_index(&self) -> i32 {
        self.user_index
    }

    pub fn submit(&mut self, s: &RawState) -> bool {
        let Some(t) = self.target.as_mut() else { return false };
        let g = XGamepad {
            buttons: XButtons(s.buttons),
            left_trigger: s.lt,
            right_trigger: s.rt,
            thumb_lx: s.lx,
            thumb_ly: s.ly,
            thumb_rx: s.rx,
            thumb_ry: s.ry,
        };
        t.update(&g).is_ok()
    }
}

impl Drop for X360Sink {
    fn drop(&mut self) {
        // Retirer la manette annule la requete de notification en cours.
        if let Some(mut t) = self.target.take() {
            let _ = t.unplug();
        }
        // Le thread de notification se termine seul quand sa requete est annulee par le retrait :
        // on ne l'attend pas (jamais de blocage a la fermeture).
        drop(self.notify.take());
    }
}
