//! Outil de developpement : manette Xbox 360 virtuelle (ViGEmBus) qui joue des mouvements de sticks
//! reproductibles, pour tester EliteTune sans manette physique. EliteTune la detecte comme une manette
//! generique (VID 045E / PID 028E), pas comme une Elite.
//!
//!   EliteTuneFakePad.exe [secondes] [motif]
//!   motifs : circle (defaut) - cercle complet au bord, puis spirale lente
//!            sweep           - balayage lent de la deadzone vers le bord, sur 8 angles
//!            still           - repos avec un leger drift simule (bruit +-1 %)
//!            hold            - positions fixes : gauche (0.5, 0.5), droit (0.3, -0.8)
//!            flick           - pousse au bord puis lache, repos legerement different a chaque fois

use std::f64::consts::PI;
use std::time::{Duration, Instant};

use vigem_client::{Client, TargetId, XButtons, XGamepad, Xbox360Wired};

fn axis(v: f64) -> i16 {
    let v = v.clamp(-1.0, 1.0);
    if v >= 0.0 {
        (v * 32767.0).round() as i16
    } else {
        (v * 32768.0).round() as i16
    }
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let duration: f64 = args.get(1).and_then(|s| s.parse().ok()).unwrap_or(60.0);
    let pattern = args.get(2).map(String::as_str).unwrap_or("circle");
    let Ok(client) = Client::connect() else {
        println!("ViGEmBus indisponible.");
        std::process::exit(1);
    };
    let mut pad = Xbox360Wired::new(client, TargetId::XBOX360_WIRED);
    if pad.plugin().is_err() {
        println!("Impossible de creer la manette virtuelle.");
        std::process::exit(1);
    }
    let _ = pad.wait_ready();
    println!("Fausse manette active ({pattern}, {duration:.0} s).");
    let t0 = Instant::now();
    loop {
        let t = t0.elapsed().as_secs_f64();
        if t >= duration {
            break;
        }
        let (lx, ly, rx, ry) = match pattern {
            "sweep" => {
                let a = (t / 2.0).floor() * PI / 4.0; // 8 angles, 2 s chacun
                let m = (t % 2.0) / 2.0; // 0 -> 100 %
                (m * a.cos(), m * a.sin(), m * (-a).cos(), m * (-a).sin())
            }
            // Positions fixes, pour comparer la sortie traitee au calcul attendu.
            "hold" => (0.5, 0.5, 0.3, -0.8),
            "still" => (0.03 + 0.01 * (t * 37.0).sin(), -0.02 + 0.01 * (t * 23.0).cos(), 0.01 * (t * 11.0).sin(), 0.015),
            "flick" => {
                // Lachers : 0,5 s au bord dans une direction qui change, puis 1 s au repos sur une
                // position legerement differente a chaque fois (frottement simule).
                let k = (t / 1.5) as i64;
                let a = k as f64 * 2.4;
                let (x, y) = if t % 1.5 < 0.5 {
                    (a.cos(), a.sin())
                } else {
                    (0.01 + 0.02 * (k as f64 * 1.7).cos() + 0.002 * (t * 41.0).sin(), -0.01 + 0.02 * (k as f64 * 2.9).sin())
                };
                (x, y, x, y)
            }
            _ => {
                let a = t * 1.6;
                let m = if t % 12.0 < 6.0 { 1.0 } else { (t % 6.0) / 6.0 }; // bord, puis spirale
                (m * a.cos(), m * a.sin(), 0.8 * (a * 0.7).sin(), 0.8 * (a * 1.4).sin()) // huit
            }
        };
        let g = XGamepad {
            buttons: XButtons(0),
            left_trigger: 0,
            right_trigger: (127.0 + 127.0 * t.sin()) as u8,
            thumb_lx: axis(lx),
            thumb_ly: axis(ly),
            thumb_rx: axis(rx),
            thumb_ry: axis(ry),
        };
        let _ = pad.update(&g);
        std::thread::sleep(Duration::from_millis(4)); // ~250 Hz
    }
    let _ = pad.unplug();
    println!("Fausse manette retiree.");
}
