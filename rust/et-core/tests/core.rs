//! Tests du coeur, portes un a un depuis tests/core_tests.cpp (memes valeurs, memes tolerances).

use et_core::diagnostics::*;
use et_core::engine::*;
use et_core::profile::{self, Profile};
use et_core::report_rate::ReportRateMeter;
use et_core::sample_window::SampleWindow;
use et_core::spsc_ring::SpscRing;
use et_core::update_info::*;
use et_core::*;

const PI: f64 = std::f64::consts::PI;

fn near(a: f64, b: f64, eps: f64) -> bool {
    (a - b).abs() <= eps
}

fn params(g: Gate, di: f32, de: f32, ad: f32, c: Curve) -> StickParams {
    let mut p = StickParams { gate: g, inner: di, outer: de, anti_deadzone: ad, curve: c, ..Default::default() };
    p.sanitize();
    p
}

fn lin() -> Curve {
    Curve::linear()
}

/// Grille d'entrees couvrant le carre XInput entier, bords et hors bornes compris.
fn for_grid(mut f: impl FnMut(Vec2)) {
    for i in -22..=22 {
        for j in -22..=22 {
            f(Vec2::new(i as f32 / 20.0, j as f32 / 20.0));
        }
    }
}

fn psf(v: Vec2, p: &StickParams, s: &mut RcState) -> Vec2 {
    process_stick_filtered(v, p, s, 0.001).0
}

#[test]
fn normalize() {
    assert_eq!(normalize_axis(32767), 1.0);
    assert_eq!(normalize_axis(-32768), -1.0);
    assert_eq!(normalize_axis(0), 0.0);
    assert!(near(normalize_axis(16384) as f64, 0.5, 1e-4));
    assert!(near(magnitude(normalize_stick(32767, 0)) as f64, 1.0, 1e-6));
    assert!(near(angle_deg(Vec2::new(0.0, 1.0)) as f64, 90.0, 1e-3));
    assert!(near(angle_deg(Vec2::new(0.0, -1.0)) as f64, 270.0, 1e-3));
    assert_eq!(angle_deg(Vec2::new(0.0, 0.0)), 0.0);
}

#[test]
fn ring() {
    let r: SpscRing<i32, 4> = SpscRing::default();
    assert!(r.pop().is_none());
    for i in 0..4 {
        assert!(r.push(i));
    }
    assert!(!r.push(99)); // pleine : refus sans attente
    assert_eq!(r.pop(), Some(0));
    assert!(r.push(4)); // rebouclage
    for expect in 1..=4 {
        assert_eq!(r.pop(), Some(expect));
    }
    assert!(r.pop().is_none());
}

#[test]
fn report_rate() {
    let mut m = ReportRateMeter::default();
    // 250 Hz pendant 2 s avec une gigue de +-0.2 ms.
    let mut t = 10.0;
    for i in 0..500 {
        m.on_packet(t);
        t += 0.004 + ((i % 3) - 1) as f64 * 0.0002;
    }
    let s = m.compute(t);
    assert!(s.reliable);
    assert!(near(s.estimated_hz, 250.0, 15.0));
    assert!(s.updates_last_second >= 245 && s.updates_last_second <= 255);
    assert!(s.min_interval_ms < s.median_interval_ms + 1e-9);
    assert!(s.p95_interval_ms >= s.median_interval_ms - 1e-9);

    // Stick immobile : pas de paquets => non fiable, pas de fausse valeur.
    let idle = m.compute(t + 5.0);
    assert!(!idle.reliable);
    assert_eq!(idle.updates_last_second, 0);

    // Les grands trous (stick arrete) sont ignores.
    let mut g = ReportRateMeter::default();
    let mut u = 0.0;
    for _ in 0..4 {
        for _ in 0..40 {
            g.on_packet(u);
            u += 0.008; // 125 Hz
        }
        u += 0.3; // pause
    }
    assert!(near(g.compute(u).estimated_hz, 125.0, 5.0));

    // Lecture reelle : interrogation toutes les ~1 ms, un changement n'est vu qu'a la lecture suivante.
    // Bug 1.0.0 : une manette a 800 Hz affichait 1000 Hz (mediane des intervalles arrondis a 1 ms).
    let polled = |period_ms: f64| {
        let mut pm = ReportRateMeter::default();
        let mut next = 0.0;
        for k in 1..=1800i64 {
            let tp = k as f64 + (((k * 37) % 11) - 5) as f64 * 0.01; // gigue de lecture +-0,05 ms
            let mut pending = false;
            while next <= tp {
                pending = true;
                next += period_ms;
            }
            if pending {
                pm.on_packet(tp / 1000.0);
            }
        }
        pm.compute(1.8)
    };
    let r800 = polled(1.25);
    assert!(r800.reliable && near(r800.estimated_hz, 800.0, 25.0) && !r800.at_poll_limit);
    assert!(near(r800.median_interval_ms, 1.0, 0.1)); // la mediane, elle, reste trompeuse
    let r500 = polled(2.0);
    assert!(near(r500.estimated_hz, 500.0, 15.0) && !r500.at_poll_limit);
    assert!(near(polled(1.5).estimated_hz, 666.7, 25.0));
    let r250 = polled(4.0);
    assert!(near(r250.estimated_hz, 250.0, 8.0) && !r250.at_poll_limit);
    let r2k = polled(0.5); // plus rapide que la lecture : plancher signale
    assert!(r2k.at_poll_limit && near(r2k.estimated_hz, 1000.0, 30.0));
}

#[test]
fn update() {
    let v = parse_version("v1.2.3").unwrap();
    assert!(v.major == 1 && v.minor == 2 && v.patch == 3);
    assert_eq!(parse_version("1.4").unwrap().patch, 0);
    assert_eq!(parse_version("1.0.1-beta").unwrap().patch, 1);
    for bad in ["", "v", "1", "1.x", "1.2.3.4", "latest", "999999.0"] {
        assert!(parse_version(bad).is_none(), "{bad}");
    }
    let pv = |s: &str| parse_version(s).unwrap();
    assert!(compare(&pv("1.0.10"), &pv("1.0.9")) > 0); // numerique, pas alphabetique
    assert_eq!(compare(&pv("1.0.0"), &pv("v1.0")), 0);
    assert!(compare(&pv("1.9.9"), &pv("2.0.0")) < 0);
    assert_eq!(pv("v2.10.3").to_string(), "2.10.3");

    assert!(valid_repo("compte/EliteTune") && valid_repo("a-b_c.d/e"));
    for bad in ["", "compte", "/x", "a/b/c", "a/../b", "a/b?x=1"] {
        assert!(!valid_repo(bad), "{bad}");
    }

    let h = "a".repeat(64);
    assert_eq!(parse_sha_file(&format!("{h}  EliteTune-1.0.1-Setup.exe\n")), Some(h.clone()));
    assert_eq!(parse_sha_file(&format!("\u{feff}{}\r\n", "B".repeat(64))), Some("b".repeat(64)));
    assert!(parse_sha_file(&"a".repeat(63)).is_none() && parse_sha_file(&format!("{h}z")).is_none() && parse_sha_file("").is_none());

    let repo = "compte/EliteTune";
    let dl = "https://github.com/compte/EliteTune/releases/download/v1.0.1/";
    let rel = |tag: &str, assets: &str, extra: &str| {
        format!(
            "{{\"tag_name\":\"{tag}\",\"name\":\"EliteTune 1.0.1\",\"body\":\"Notes\",\"html_url\":\"https://github.com/compte/EliteTune/releases/tag/{tag}\",{extra}\"assets\":[{assets}]}}"
        )
    };
    let setup_digest = format!(
        "{{\"name\":\"EliteTune-1.0.1-Setup.exe\",\"size\":2500000,\"digest\":\"sha256:{}\",\"browser_download_url\":\"{dl}EliteTune-1.0.1-Setup.exe\"}}",
        "C".repeat(64)
    );
    let ok = parse_latest_release(&rel("v1.0.1", &setup_digest, ""), repo);
    assert!(ok.ok, "{}", ok.error);
    assert!(compare(&ok.info.version, &Version { major: 1, minor: 0, patch: 1 }) == 0);
    assert_eq!(ok.info.sha256, "c".repeat(64));
    assert!(ok.info.asset_size == 2_500_000 && ok.info.notes == "Notes" && !ok.info.page_url.is_empty());

    // Sans digest : fichier .sha256 publie a cote.
    let setup_no_digest =
        format!("{{\"name\":\"EliteTune-1.0.1-Setup.exe\",\"size\":2500000,\"browser_download_url\":\"{dl}EliteTune-1.0.1-Setup.exe\"}}");
    let sha_asset = format!(
        "{{\"name\":\"EliteTune-1.0.1-Setup.exe.sha256\",\"size\":90,\"browser_download_url\":\"{dl}EliteTune-1.0.1-Setup.exe.sha256\"}}"
    );
    let with_file = parse_latest_release(&rel("v1.0.1", &format!("{setup_no_digest},{sha_asset}"), ""), repo);
    assert!(with_file.ok && with_file.info.sha256.is_empty() && !with_file.info.sha_asset_url.is_empty());
    assert!(!parse_latest_release(&rel("v1.0.1", &setup_no_digest, ""), repo).ok); // aucune empreinte : refus

    // Refus : URL hors du depot, autre depot, pre-version, brouillon, tag illisible, pas d'installeur, JSON casse.
    let evil = format!(
        "{{\"name\":\"EliteTune-1.0.1-Setup.exe\",\"size\":10,\"digest\":\"sha256:{}\",\"browser_download_url\":\"https://evil.example/x.exe\"}}",
        "c".repeat(64)
    );
    assert!(!parse_latest_release(&rel("v1.0.1", &evil, ""), repo).ok);
    assert!(!parse_latest_release(&rel("v1.0.1", &setup_digest, ""), "autre/EliteTune").ok);
    assert!(!parse_latest_release(&rel("v1.0.1", &setup_digest, "\"prerelease\":true,"), repo).ok);
    assert!(!parse_latest_release(&rel("v1.0.1", &setup_digest, "\"draft\":true,"), repo).ok);
    assert!(!parse_latest_release(&rel("nightly", &setup_digest, ""), repo).ok);
    assert!(!parse_latest_release(&rel("v1.0.1", &sha_asset, ""), repo).ok);
    assert!(!parse_latest_release("{pas du json", repo).ok);
    assert!(!parse_latest_release("[]", repo).ok);
}

#[test]
fn sample_window() {
    let mut w: SampleWindow<8> = SampleWindow::default();
    assert_eq!(w.compute().n, 0);
    for i in 1..=10 {
        w.add(i as f64); // garde les 8 derniers : 3..10
    }
    let s = w.compute();
    assert_eq!(s.n, 8);
    assert!(near(s.max, 10.0, 1e-9));
    assert!(near(s.mean, 6.5, 1e-9));
}

// --- Moteur -------------------------------------------------------------------

#[test]
fn denormalize() {
    for v in -32768..=32767i32 {
        assert_eq!(denormalize_axis(normalize_axis(v as i16)) as i32, v); // aller-retour exact
    }
    assert!(denormalize_axis(2.0) == 32767 && denormalize_axis(-2.0) == -32768);
    assert_eq!(denormalize_axis(f32::NAN), 0);
}

#[test]
fn curve() {
    let l = lin();
    assert!(l.is_identity());
    for i in 0..=100 {
        assert!(near(l.eval(i as f32 / 100.0) as f64, i as f64 / 100.0, 1e-6));
    }

    // Courbe en S agressive : doit rester monotone, bornee, et passer par ses points.
    let mut s = Curve { count: 5, ..Curve::default() };
    let sp = [(0.0, 0.0), (0.2, 0.02), (0.5, 0.5), (0.8, 0.98), (1.0, 1.0)];
    for (i, (x, y)) in sp.iter().enumerate() {
        s.pts[i] = Vec2::new(*x, *y);
    }
    s.prepare();
    let (mut mono, mut bounded, mut prev) = (true, true, -1.0f32);
    for i in 0..=1000 {
        let y = s.eval(i as f32 / 1000.0);
        mono &= y >= prev - 1e-6;
        bounded &= (0.0..=1.0).contains(&y);
        prev = y;
    }
    assert!(mono && bounded);
    assert!(near(s.eval(0.2) as f64, 0.02, 1e-5) && near(s.eval(0.5) as f64, 0.5, 1e-5) && near(s.eval(0.8) as f64, 0.98, 1e-5));

    // Points en desordre, hors bornes, doublons, NaN : prepare() les rend valides.
    let mut bad = Curve { count: 5, ..Curve::default() };
    let bp = [(0.7, 0.2), (-1.0, 3.0), (0.3, 0.6), (0.3, 0.1), (f32::NAN, 0.5)];
    for (i, (x, y)) in bp.iter().enumerate() {
        bad.pts[i] = Vec2::new(*x, *y);
    }
    bad.prepare();
    let mut valid = bad.pts[0].x == 0.0 && bad.pts[0].y == 0.0;
    for i in 1..bad.count {
        valid &= bad.pts[i].x > bad.pts[i - 1].x && bad.pts[i].y >= bad.pts[i - 1].y;
    }
    assert!(valid);
    assert_eq!(bad.eval(0.0), 0.0);

    let soft = Curve::three_point(0.3);
    assert!(near(soft.eval(0.5) as f64, 0.3, 1e-5) && soft.eval(1.0) == 1.0 && !soft.is_identity());
}

#[test]
fn engine_safety() {
    // Sortie finie et dans [-1,1] pour toutes les gates et des reglages extremes.
    for g in [Gate::Radial, Gate::Square, Gate::RoundDiagonal] {
        for di in [0.0, 0.1, 0.9] {
            for de in [0.0, 0.2, 0.5] {
                for ad in [0.0, 0.3, 0.9] {
                    let p = params(g, di, de, ad, Curve::three_point(0.2));
                    for_grid(|v| {
                        let o = process_stick(v, &p);
                        assert!(o.x.is_finite() && o.y.is_finite() && o.x.abs() <= 1.0 && o.y.abs() <= 1.0);
                    });
                    let n = process_stick(Vec2::new(f32::NAN, f32::INFINITY), &p);
                    assert!(n.x.is_finite() && n.y.is_finite());
                }
            }
        }
    }
    // Parametres invalides ramenes dans les plages.
    let mut wild = StickParams { inner: 5.0, outer: -1.0, anti_deadzone: f32::NAN, ..Default::default() };
    wild.sanitize();
    assert!(wild.inner == 0.9 && wild.outer == 0.0 && wild.anti_deadzone == 0.0 && wild.gate == Gate::Radial);
    let mut sum = StickParams { inner: 0.8, outer: 0.4, ..Default::default() };
    sum.sanitize();
    assert!(sum.inner + sum.outer <= 0.95 + 1e-6);
}

#[test]
fn engine_gates() {
    // Identite : Square sans reglage => sortie = entree partout.
    let sq0 = params(Gate::Square, 0.0, 0.0, 0.0, lin());
    assert!(sq0.is_neutral());
    for_grid(|v| {
        if v.x.abs() > 1.0 || v.y.abs() > 1.0 {
            return;
        }
        let o = process_stick(v, &sq0);
        assert!(near(o.x as f64, v.x as f64, 1e-6) && near(o.y as f64, v.y as f64, 1e-6));
    });

    // Radial sans reglage : identite dans le disque unite, angle conserve partout.
    let ra0 = params(Gate::Radial, 0.0, 0.0, 0.0, lin());
    for_grid(|v| {
        let o = process_stick(v, &ra0);
        let r = magnitude(v);
        if r <= 1.0 {
            assert!(near(o.x as f64, v.x as f64, 1e-5) && near(o.y as f64, v.y as f64, 1e-5));
        }
        if r > 0.05 {
            let vc = Vec2::new(v.x.clamp(-1.0, 1.0), v.y.clamp(-1.0, 1.0));
            let d = (angle_deg(o) - angle_deg(vc)).abs();
            assert!(d.min(360.0 - d) <= 1e-2);
        }
    });

    // Deadzone interieure : zero dedans, continuite au bord (sans anti-deadzone).
    let ra = params(Gate::Radial, 0.1, 0.05, 0.0, lin());
    assert_eq!(magnitude(process_stick(Vec2::new(0.09, 0.0), &ra)), 0.0);
    assert!(magnitude(process_stick(Vec2::new(0.1001, 0.0), &ra)) < 1e-3);
    // Deadzone exterieure : 100 % atteint des 1 - de.
    assert!(near(magnitude(process_stick(Vec2::new(0.95, 0.0), &ra)) as f64, 1.0, 1e-5));
    assert!(near(magnitude(process_stick(Vec2::new(0.0, -0.97), &ra)) as f64, 1.0, 1e-5));

    // Monotonie radiale, pour chaque gate, avec une courbe non lineaire.
    for g in [Gate::Radial, Gate::RoundDiagonal] {
        let p = params(g, 0.08, 0.04, 0.15, Curve::three_point(0.3));
        let mut a = 0.0f32;
        while a < 6.283 {
            let mut prev = -1.0f32;
            let mut r = 0.0f32;
            while r <= 1.0 {
                let m = magnitude(process_stick(Vec2::new(r * a.cos(), r * a.sin()), &p));
                assert!(m >= prev - 1e-5, "monotonie : {} a={a:.2} r={r:.2} {prev:.6} -> {m:.6}", g.name());
                prev = m;
                r += 0.01;
            }
            a += 0.1;
        }
    }

    // Anti-deadzone : juste hors deadzone, la sortie vaut au moins ad.
    let adp = params(Gate::Radial, 0.1, 0.0, 0.25, lin());
    assert!(near(magnitude(process_stick(Vec2::new(0.1001, 0.0), &adp)) as f64, 0.25, 1e-3));
    assert_eq!(magnitude(process_stick(Vec2::new(0.05, 0.0), &adp)), 0.0); // pas de sortie au repos

    // Square Gate : axes independants (croix morte), diagonale pleine.
    let sq = params(Gate::Square, 0.1, 0.0, 0.0, lin());
    let cross = process_stick(Vec2::new(0.6, 0.05), &sq);
    assert!(cross.y == 0.0 && cross.x > 0.5);
    let diag_sq = process_stick(Vec2::new(1.0, 1.0), &sq);
    assert!(diag_sq.x == 1.0 && diag_sq.y == 1.0);

    // Round Diagonal : diagonale du cercle -> coin du carre ; axes conserves.
    let c = disc_to_square(Vec2::new(0.707_106_78, 0.707_106_78));
    assert!(near(c.x as f64, 1.0, 1e-3) && near(c.y as f64, 1.0, 1e-3)); // pente infinie au coin
    let ax = disc_to_square(Vec2::new(0.0, -0.6));
    assert!(near(ax.x as f64, 0.0, 1e-6) && near(ax.y as f64, -0.6, 1e-5));
    let rd = params(Gate::RoundDiagonal, 0.0, 0.0, 0.0, lin());
    let diag_rd = process_stick(Vec2::new(0.707_106_78, 0.707_106_78), &rd);
    assert!(near(diag_rd.x as f64, 1.0, 1e-3) && near(diag_rd.y as f64, 1.0, 1e-3));
    assert!(magnitude(process_stick(Vec2::new(0.707_106_78, 0.707_106_78), &ra0)) <= 1.0 + 1e-6); // Radial : disque

    // Correction de centre : un drift calibre redevient le zero.
    let mut cen = params(Gate::Radial, 0.02, 0.0, 0.0, lin());
    cen.center = Vec2::new(0.04, -0.03);
    cen.sanitize();
    assert_eq!(magnitude(process_stick(Vec2::new(0.04, -0.03), &cen)), 0.0);
}

#[test]
fn engine_state() {
    let input = RawState {
        lx: 12345,
        ly: -32768,
        rx: 300, // dans la deadzone ci-dessous
        ry: -200,
        lt: 77,
        rt: 255,
        buttons: btn::A | btn::LB,
        packet: 991,
        qpc: 123_456_789,
    };
    let off = EngineConfig { left: params(Gate::Square, 0.5, 0.3, 0.5, lin()), ..Default::default() };
    let o0 = process(&input, &off); // desactive : brut bit pour bit, quels que soient les reglages
    assert!(o0.lx == input.lx && o0.ly == input.ly && o0.rx == input.rx && o0.ry == input.ry);

    let on = EngineConfig {
        enabled: true,
        left: params(Gate::Square, 0.0, 0.0, 0.0, lin()),
        right: params(Gate::Radial, 0.05, 0.0, 0.0, lin()),
        ..Default::default()
    };
    let o1 = process(&input, &on);
    assert!(o1.lx == input.lx && o1.ly == input.ly); // Square neutre : exact
    assert!(o1.rx == 0 && o1.ry == 0); // deadzone droite
    assert!(o1.lt == input.lt && o1.rt == input.rt && o1.buttons == input.buttons && o1.packet == input.packet && o1.qpc == input.qpc);
}

#[test]
fn triggers() {
    let mut neutral = TriggerParams::default();
    neutral.sanitize();
    assert!(neutral.is_neutral());
    for v in 0..=255u8 {
        assert_eq!(process_trigger(v, &neutral), v); // reglages neutres : les 256 valeurs inchangees
    }

    let mut p = TriggerParams { inner: 0.1, outer: 0.1, ..Default::default() };
    p.sanitize();
    assert_eq!(process_trigger(25, &p), 0); // 9.8 % : dans la deadzone
    assert_eq!(process_trigger(230, &p), 255); // 90.2 % : deja a fond
    let mid = process_trigger(128, &p);
    assert!(mid > 120 && mid < 136); // milieu ~ milieu
    let mut prev = 0u8;
    for v in 0..=255u8 {
        let o = process_trigger(v, &p);
        assert!(o >= prev);
        prev = o;
    }

    let mut ad = TriggerParams { inner: 0.05, anti_deadzone: 0.3, ..Default::default() };
    ad.sanitize();
    assert_eq!(process_trigger(0, &ad), 0); // repos : pas de sortie
    let o14 = process_trigger(14, &ad);
    assert!((76..=78).contains(&o14)); // juste apres : ~30 %

    let mut wild = TriggerParams { inner: 3.0, anti_deadzone: f32::NAN, ..Default::default() };
    wild.sanitize();
    assert!(wild.inner == 0.9 && wild.anti_deadzone == 0.0);
    assert_eq!(process_trigger_norm(f32::NAN, &wild), 0.0);

    // Dans process() : gachettes traitees seulement si le moteur est actif.
    let input = RawState { lt: 20, rt: 240, ..Default::default() };
    let mut cfg = EngineConfig { lt: p, rt: p, ..Default::default() };
    cfg.sanitize();
    assert_eq!(process(&input, &cfg).lt, 20); // desactive
    cfg.enabled = true;
    let o = process(&input, &cfg);
    assert!(o.lt == 0 && o.rt == 255);
}

// --- Diagnostics ------------------------------------------------------------------

#[test]
fn rest_analyzer() {
    let mut a = RestAnalyzer::default();
    assert_eq!(a.compute().n, 0);
    // Drift (0.03, -0.02) + bruit deterministe d'amplitude 0.01.
    for i in 0..1000 {
        let ang = i as f32 * 0.7;
        a.add(Vec2::new(0.03 + 0.01 * ang.cos(), -0.02 + 0.01 * ang.sin()));
    }
    let s = a.compute();
    assert_eq!(s.n, 1000);
    assert!(near(s.mean.x as f64, 0.03, 1e-3) && near(s.mean.y as f64, -0.02, 1e-3));
    assert!(near(s.max_dev as f64, 0.01, 1e-3));
    assert!(near(s.sigma as f64, 0.01, 1e-3)); // bruit sur un cercle de rayon 0.01
    assert!(near(s.max_abs as f64, 0.03f64.hypot(0.02) + 0.01, 2e-3));
    assert!(s.suggested_inner_centered < s.suggested_inner_raw); // corriger le centre : deadzone plus petite
    assert!(near(s.suggested_inner_centered as f64, 0.01 * 1.25 + 0.005, 1e-3));
    a.add(Vec2::new(f32::NAN, 0.0));
    assert_eq!(a.count(), 1000); // NaN ignore
    assert!(suggest_inner(0.0) == 0.01 && suggest_inner(5.0) == 0.30);
}

#[test]
fn return_analyzer() {
    let mut a = ReturnAnalyzer::default();
    let mut t = 0.0f64;
    let mut feed = |a: &mut ReturnAnalyzer, v: Vec2, dur: f64| {
        let mut e = 0.0;
        while e < dur {
            a.add(t, v);
            e += 0.005;
            t += 0.005;
        }
    };
    // 3 lachers : pousse au bord, lache, se pose a un point legerement decentre.
    let rests = [Vec2::new(0.02, 0.01), Vec2::new(-0.01, 0.015), Vec2::new(0.005, -0.02)];
    for (k, rest) in rests.iter().enumerate() {
        let ang = k as f32 * 2.1;
        feed(&mut a, Vec2::new(0.0, 0.0), 0.2);
        feed(&mut a, Vec2::new(ang.cos(), ang.sin()), 0.3);
        feed(&mut a, Vec2::new(0.5 * ang.cos() * 0.2, 0.1 * ang.sin()), 0.02); // passage rapide
        feed(&mut a, *rest, 0.4);
    }
    // Repris en main pendant la stabilisation : pas d'enregistrement.
    feed(&mut a, Vec2::new(1.0, 0.0), 0.2);
    feed(&mut a, Vec2::new(0.1, 0.0), 0.05);
    feed(&mut a, Vec2::new(0.9, 0.0), 0.2);
    let s = a.compute();
    assert_eq!(s.n, 3);
    assert!(a.points().len() == 3 && near(a.points()[0].rest.x as f64, 0.02, 1e-6));
    assert!(near(s.max_abs as f64, 0.02f64.hypot(0.01), 1e-4));
    assert!(s.spread > 0.0 && s.suggested_inner_raw >= s.suggested_inner_centered);
    assert!(near(a.points()[1].from_angle_deg as f64, 2.1 * 57.29578, 0.1));
}

#[test]
fn circularity() {
    let mut c = CircularityAnalyzer::default();
    // Cercle parfait : erreur nulle, couverture complete.
    for i in 0..2000 {
        let a = i as f32 * 6.283_185_3 / 2000.0;
        c.add(Vec2::new(a.cos(), a.sin()));
    }
    let s = c.compute();
    assert!(s.filled as usize == CircularityAnalyzer::BINS && s.coverage == 1.0);
    assert!(s.mean_error < 1e-3);
    // Carre XInput (+-1) : la diagonale atteint sqrt(2) => erreur moyenne nettement positive.
    c.reset();
    for i in 0..4000 {
        let a = i as f32 * 6.283_185_3 / 4000.0;
        let k = 1.0 / a.cos().abs().max(a.sin().abs());
        c.add(Vec2::new(a.cos() * k, a.sin() * k));
    }
    let s = c.compute();
    assert!(near(s.max_radius as f64, 2f64.sqrt(), 1e-2) && near(s.min_radius as f64, 1.0, 1e-2));
    assert!(s.mean_error > 0.1 && s.mean_error < 0.2); // ~14,8 % pour un carre
    // Petits mouvements ignores, demi-tour : couverture ~50 %.
    c.reset();
    c.add(Vec2::new(0.2, 0.1));
    assert_eq!(c.compute().filled, 0);
    for i in 0..=500 {
        let a = i as f32 * 3.141_592_6 / 500.0;
        c.add(Vec2::new(a.cos(), a.sin()));
    }
    assert!(near(c.compute().coverage as f64, 0.5, 0.03));
}

#[test]
fn resolution() {
    let mut r = ResolutionAnalyzer::default();
    // Axe X quantifie par pas de 256 avec decalage, axe Y pleine resolution.
    for i in -100..=100i32 {
        r.add((i * 256 + 7) as i16, (i * 3 + 1) as i16);
    }
    for i in -100..=100i32 {
        r.add(7, (i * 3 + 2) as i16);
    }
    r.add(32767, -32768); // butees : ignorees dans le calcul du pas
    let (x, y) = (r.x(), r.y());
    assert!(x.step == 256 && near(x.bits as f64, 8.0, 1e-4));
    assert!(y.step == 1 && near(y.bits as f64, 16.0, 1e-4));
    let mut few = ResolutionAnalyzer::default();
    for i in 0..10 {
        few.add((i * 100) as i16, 0);
    }
    assert_eq!(few.x().step, 0); // trop peu de valeurs : pas d'estimation
}

// --- Profils ------------------------------------------------------------------------

#[test]
fn profile_round_trip() {
    let mut p = Profile { name: "Warzone · précis".into(), game: "Warzone".into(), notes: "ligne 1\nligne \"2\"".into(), ..Default::default() };
    p.cfg.left.gate = Gate::RoundDiagonal;
    p.cfg.left.inner = 0.0537;
    p.cfg.left.outer = 0.031;
    p.cfg.left.anti_deadzone = 0.12;
    p.cfg.left.center = Vec2::new(0.0299, -0.0198);
    p.cfg.left.curve = Curve::three_point(0.36);
    p.cfg.right.gate = Gate::Square;
    p.cfg.right.inner = 0.08;
    p.cfg.rt.inner = 0.1;
    p.cfg.rt.outer = 0.1;
    p.cfg.rt.curve = Curve::three_point(0.64);
    p.cfg.sanitize();
    let js = profile::to_json(&p);
    assert!(js.contains("\"format\": \"EliteTune.profile\""));
    assert!(!js.contains("\"enabled\"")); // etat de l'appli, pas du profil

    let mut q = Profile::default();
    q.cfg.enabled = true;
    let r = profile::from_json(&js, &mut q);
    assert!(r.ok && r.warnings.is_empty(), "{:?}", r);
    assert!(q.name == p.name && q.game == p.game && q.notes == p.notes);
    assert!(profile::same_settings(&p.cfg, &q.cfg));
    assert!(q.cfg.enabled); // conserve
    // Aller-retour exact : les sorties du moteur sont identiques bit pour bit.
    for i in -20..=20 {
        for k in -20..=20 {
            let v = Vec2::new(i as f32 / 20.0, k as f32 / 20.0);
            assert_eq!(process_stick(v, &p.cfg.left), process_stick(v, &q.cfg.left));
        }
    }
    for v in 0..=255u8 {
        assert_eq!(process_trigger(v, &p.cfg.rt), process_trigger(v, &q.cfg.rt));
    }
    assert_eq!(profile::to_json(&q), js); // stable
    assert!(!profile::same_settings(&p.cfg, &EngineConfig::default()));
}

#[test]
fn profile_robustness() {
    let mut p = Profile::default();
    assert!(!profile::from_json("", &mut p).ok);
    assert!(!profile::from_json("{pas du json", &mut p).ok);
    assert!(!profile::from_json("[1,2]", &mut p).ok);
    assert!(!profile::from_json(r#"{"format":"autre","version":1}"#, &mut p).ok);
    assert!(!profile::from_json(r#"{"format":"EliteTune.profile"}"#, &mut p).ok);
    let fut = profile::from_json(r#"{"format":"EliteTune.profile","version":99}"#, &mut p);
    assert!(!fut.ok && fut.error.contains("plus récente"));

    // Minimal : tout par defaut, neutre.
    let r = profile::from_json(r#"{"format":"EliteTune.profile","version":1}"#, &mut p);
    assert!(r.ok && r.warnings.is_empty() && profile::same_settings(&p.cfg, &EngineConfig::default()) && p.cfg.rt.is_neutral());

    // Valeurs hostiles : ramenees dans les plages, avertissements, jamais de NaN.
    let bad = r#"{"format":"EliteTune.profile","version":1,"name":42,"extra":true,
      "sticks":{"left":{"gate":"Hexagon","inner":5,"outer":-1,"antiDeadzone":"x","center":[9,-9],
                        "curve":[[1,1],[0.5,2],[0,0],[0.5,0.1],"z"]},
                "right":[1,2]},
      "triggers":{"lt":{"inner":0.99,"outer":0.9,"curve":[[0,0]]}}}"#;
    let r = profile::from_json(bad, &mut p);
    assert!(r.ok);
    assert!(r.warnings.len() >= 7, "{:?}", r.warnings);
    assert!(p.name.is_empty() && p.cfg.left.gate == Gate::Radial);
    let l = &p.cfg.left;
    assert!(l.inner <= 0.9 && l.outer >= 0.0 && l.inner + l.outer <= 0.95 + 1e-6);
    assert!(l.center.x.abs() <= 0.5 && l.center.y.abs() <= 0.5);
    let mut prev = -1.0f32;
    for i in 0..=100 {
        let y = l.curve.eval(i as f32 / 100.0);
        assert!(y.is_finite() && (0.0..=1.0).contains(&y) && y >= prev - 1e-6);
        prev = y;
    }
    let only = EngineConfig { right: p.cfg.right, ..Default::default() };
    assert!(profile::same_settings(&only, &EngineConfig::default()));
    assert!(p.cfg.lt.inner + p.cfg.lt.outer <= 0.95 + 1e-6 && p.cfg.lt.curve.is_identity());
}

#[test]
fn safe_file_name() {
    use profile::safe_file_name as sfn;
    assert_eq!(sfn("Warzone"), "Warzone");
    assert_eq!(sfn("R6: Siege / ranked?"), "R6_ Siege _ ranked_");
    assert_eq!(sfn("  ..fin.  "), "fin");
    assert!(sfn("") == "profil" && sfn("...") == "profil");
    assert!(sfn("con") == "_con" && sfn("COM1") == "_COM1" && sfn("nul.txt") == "_nul.txt");
    assert!(sfn("COM0") == "COM0" && sfn("console") == "console");
    let accents = format!("{}{}", "a".repeat(40), "é".repeat(16)); // 40 + 32 octets
    let s = sfn(&accents);
    assert!(s.len() <= 60 && (s.as_bytes()[s.len() - 1] & 0xC0) != 0xC0); // pas de sequence coupee
    assert_eq!(s.len(), 60); // 40 + 10 caracteres de 2 octets
}

// --- Pure Raw et filtre RC ------------------------------------------------------

#[test]
fn pure_raw() {
    // Reglages volontairement extremes : Pure Raw doit tous les ignorer.
    let mut p = params(Gate::RoundDiagonal, 0.2, 0.1, 0.3, Curve::three_point(0.2));
    p.center = Vec2::new(0.1, -0.1);
    p.rc.enabled = true;
    p.rc.cutoff_hz = 10.0;
    p.pure_raw = true;
    p.sanitize();
    let mut cfg = EngineConfig { enabled: true, left: p, right: p, ..Default::default() };
    let mut st = EngineState::default();
    let vals: [i16; 10] = [-32768, -32767, -20000, -1, 0, 1, 123, 16384, 32766, 32767];
    for &a in &vals {
        for &b in &vals {
            let input = RawState { lx: a, ly: b, rx: b, ry: a, lt: 10, buttons: 0x1234, ..Default::default() };
            let (o1, _) = process_filtered(&input, &cfg, &mut st, 0.001);
            let o2 = process(&input, &cfg);
            assert!(o1.lx == a && o1.ly == b && o1.rx == b && o1.ry == a && o1.buttons == input.buttons);
            assert!(o2.lx == a && o2.ly == b && o2.rx == b && o2.ry == a);
            let v = normalize_stick(a, b);
            assert_eq!(process_stick(v, &p), v);
        }
    }
    assert!(!st.left.primed && !st.right.primed); // aucun etat de filtre en Pure Raw
    // Moteur coupe (BYPASS) : brut bit pour bit, etat remis a zero.
    cfg.left.pure_raw = false;
    cfg.right.pure_raw = false;
    let input = RawState { lx: 5000, ry: -7000, ..Default::default() };
    process_filtered(&input, &cfg, &mut st, 0.001);
    assert!(st.left.primed);
    cfg.enabled = false;
    let (o, _) = process_filtered(&input, &cfg, &mut st, 0.001);
    assert!(o.lx == 5000 && o.ry == -7000 && !st.left.primed);
}

#[test]
fn rc_step_response() {
    // Reponse indicielle a fc = 50 Hz, dt = 1 ms : y(t) = 1 - exp(-t / tau).
    let tau = 1.0 / (2.0 * PI * 50.0);
    let mut s = RcState::default();
    rc_step(&mut s, Vec2::new(0.0, 0.0), 50.0, 0.001); // amorcage au repos
    assert!(s.primed && s.y.x == 0.0);
    let (mut mono, mut settled, mut prev, mut n, mut err_max) = (true, false, 0.0f32, 0, 0.0f64);
    while n < 2000 && !settled {
        let (y, done) = rc_step(&mut s, Vec2::new(1.0, -0.5), 50.0, 0.001);
        settled = done;
        let expect = 1.0 - (-((n + 1) as f64) * 0.001 / tau).exp();
        err_max = err_max.max((y.x as f64 - expect).abs());
        mono &= y.x >= prev && y.x <= 1.0;
        prev = y.x;
        n += 1;
    }
    assert!(err_max < 1e-4);
    assert!(mono && settled && s.y.x == 1.0 && s.y.y == -0.5); // cible atteinte exactement, pas de reste
    assert!(n > 30 && n < 60); // ~ ln(1e5) * tau = 36 ms
    let inf = compute_rc_info(50.0);
    assert!(near(inf.tau_ms, tau * 1000.0, 1e-9) && near(inf.delay_at_fc_ms, 2.5, 1e-9) && near(inf.settle95_ms, 3.0 * tau * 1000.0, 1e-9));

    // dt variable : deux demi-pas == un pas (exponentielle exacte), a l'arrondi float pres.
    let (mut a, mut b) = (RcState::default(), RcState::default());
    rc_step(&mut a, Vec2::default(), 80.0, 0.001);
    rc_step(&mut b, Vec2::default(), 80.0, 0.001);
    for _ in 0..20 {
        rc_step(&mut a, Vec2::new(0.7, 0.2), 80.0, 0.002);
        rc_step(&mut b, Vec2::new(0.7, 0.2), 80.0, 0.001);
        rc_step(&mut b, Vec2::new(0.7, 0.2), 80.0, 0.001);
    }
    assert!(near(a.y.x as f64, b.y.x as f64, 1e-5) && near(a.y.y as f64, b.y.y as f64, 1e-5));

    // dt hostile : NaN, negatif, nul, gel de 10 s (borne a 50 ms). Toujours fini, borne, convergent.
    let mut h = RcState::default();
    rc_step(&mut h, Vec2::default(), 30.0, 0.001);
    let dts = [f64::NAN, -1.0, 0.0, 10.0, 1e-7, 0.0004, 0.003, 0.2, 0.0011];
    let mut y = Vec2::default();
    for i in 0..400 {
        y = rc_step(&mut h, Vec2::new(-0.9, 0.9), 30.0, dts[i % 9]).0;
        assert!(y.x.is_finite() && y.y.is_finite() && y.x >= -0.9 - 1e-6 && y.x <= 0.0);
    }
    assert!(y.x == -0.9 && y.y == 0.9);
    let mut g = RcState::default();
    rc_step(&mut g, Vec2::default(), 30.0, 0.001);
    let frozen = rc_step(&mut g, Vec2::new(1.0, 0.0), 30.0, 10.0).0; // gel : avance de 50 ms seulement
    let a50 = 1.0 - (-0.05 * 2.0 * PI * 30.0).exp();
    assert!(near(frozen.x as f64, a50, 1e-5));
    assert_eq!(rc_step(&mut g, Vec2::new(1.0, 0.0), 30.0, 0.0).0.x, frozen.x); // dt nul : pas d'avance

    // Reset (deconnexion / saut) : pas de rampe depuis l'ancienne valeur, reprise a la position.
    g.reset();
    let r0 = rc_step(&mut g, Vec2::new(-0.3, 0.4), 30.0, 0.001).0;
    assert!(r0.x == -0.3 && r0.y == 0.4);
}

#[test]
fn rc_stages() {
    // Etapes separees == pipeline d'origine, pour les trois gates.
    for gt in [Gate::Radial, Gate::Square, Gate::RoundDiagonal] {
        let mut p = params(gt, 0.08, 0.04, 0.15, Curve::three_point(0.3));
        p.center = Vec2::new(0.02, -0.01);
        p.sanitize();
        // Round Diagonal : au coin exact, disque -> carre a une pente infinie (1e-7 -> ~1e-4).
        let tol = if gt == Gate::RoundDiagonal { 3e-4 } else { 2e-5 };
        for i in -25..=25 {
            for k in -25..=25 {
                let v = Vec2::new(i as f32 / 25.0, k as f32 / 25.0);
                let (a, b) = (process_stick(v, &p), stick_shaped(stick_deadzoned(v, &p), &p));
                assert!((a.x - b.x).abs() < tol && (a.y - b.y).abs() < tol);
            }
        }
    }

    // Avant / apres courbe sur une courbe non lineaire : trajectoires differentes, meme arrivee.
    let mut pre = params(Gate::Radial, 0.0, 0.0, 0.0, Curve::three_point(0.2));
    pre.rc.enabled = true;
    pre.rc.cutoff_hz = 20.0;
    pre.rc.stage = RcStage::PreCurve;
    pre.sanitize();
    let mut post = pre;
    post.rc.stage = RcStage::PostCurve;
    let (mut sa, mut sb) = (RcState::default(), RcState::default());
    psf(Vec2::default(), &pre, &mut sa);
    psf(Vec2::default(), &post, &mut sb);
    let (mut max_diff, mut ya, mut yb) = (0.0f64, Vec2::default(), Vec2::default());
    for _ in 0..400 {
        ya = psf(Vec2::new(0.8, 0.0), &pre, &mut sa);
        yb = psf(Vec2::new(0.8, 0.0), &post, &mut sb);
        max_diff = max_diff.max((ya.x - yb.x).abs() as f64);
    }
    let target = process_stick(Vec2::new(0.8, 0.0), &pre).x;
    assert!(max_diff > 0.02); // courbe convexe : « avant courbe » demarre plus lentement
    assert!(near(ya.x as f64, target as f64, 1e-4) && near(yb.x as f64, target as f64, 1e-4));
    // Apres 5 ms : post = filtre de la cible, pre = courbe du filtre.
    let (mut sc, mut sd) = (RcState::default(), RcState::default());
    psf(Vec2::default(), &pre, &mut sc);
    psf(Vec2::default(), &post, &mut sd);
    let (mut yc, mut yd) = (Vec2::default(), Vec2::default());
    for _ in 0..5 {
        yc = psf(Vec2::new(0.8, 0.0), &pre, &mut sc);
        yd = psf(Vec2::new(0.8, 0.0), &post, &mut sd);
    }
    let a5 = 1.0 - (-0.005 * 2.0 * PI * 20.0).exp();
    assert!(near(yd.x as f64, a5 * target as f64, 1e-4));
    assert!(near(yc.x as f64, pre.curve.eval((a5 * 0.8) as f32) as f64, 1e-4) && yc.x < yd.x);

    // Avant courbe + anti-deadzone : retour au centre => sortie exactement 0 (pas de reste a 15 %).
    let mut adz = params(Gate::Radial, 0.05, 0.0, 0.15, lin());
    adz.rc.enabled = true;
    adz.rc.cutoff_hz = 30.0;
    adz.rc.stage = RcStage::PreCurve;
    adz.sanitize();
    let mut se = RcState::default();
    psf(Vec2::new(0.6, 0.3), &adz, &mut se);
    let (mut settling, mut ye, mut steps) = (true, Vec2::default(), 0);
    while steps < 1000 && settling {
        let (y, s) = process_stick_filtered(Vec2::new(0.01, 0.0), &adz, &mut se, 0.001); // dans la deadzone
        ye = y;
        settling = s;
        steps += 1;
    }
    assert!(!settling && ye.x == 0.0 && ye.y == 0.0 && se.y.x == 0.0);

    // Changement d'etape : l'etat (autre espace) est repris a la position du moment.
    let mut sf = RcState::default();
    psf(Vec2::new(0.5, 0.0), &pre, &mut sf);
    let sw = psf(Vec2::new(0.5, 0.0), &post, &mut sf);
    assert!(near(sw.x as f64, process_stick(Vec2::new(0.5, 0.0), &post).x as f64, 1e-6) && sf.stage == RcStage::PostCurve);

    // Filtre desactive : process_filtered == process, bit pour bit.
    let mut cfg = EngineConfig {
        enabled: true,
        left: params(Gate::RoundDiagonal, 0.06, 0.03, 0.1, Curve::three_point(0.36)),
        right: params(Gate::Square, 0.1, 0.0, 0.0, lin()),
        ..Default::default()
    };
    cfg.sanitize();
    let mut st = EngineState::default();
    for i in -30..=30i32 {
        let input = RawState { lx: (i * 1000) as i16, ly: (-i * 700) as i16, rx: (i * 900) as i16, ..Default::default() };
        let (a, b) = (process_filtered(&input, &cfg, &mut st, 0.001).0, process(&input, &cfg));
        assert!(a.lx == b.lx && a.ly == b.ly && a.rx == b.rx && a.ry == b.ry);
    }
}

#[test]
fn profile_migration() {
    // Profil 1.0.0 / 1.0.1 (format 1) : migre avec les valeurs par defaut, sortie identique.
    let v1 = r#"{"format":"EliteTune.profile","version":1,"name":"Ancien",
      "sticks":{"left":{"gate":"RoundDiagonal","inner":0.06,"outer":0.03,"antiDeadzone":0.1,
                        "center":[0.01,0],"curve":[[0,0],[0.5,0.36],[1,1]]}}}"#;
    let mut p = Profile::default();
    let r = profile::from_json(v1, &mut p);
    assert!(r.ok && r.warnings.is_empty() && r.source_version == 1);
    assert!(!p.cfg.left.pure_raw && !p.cfg.left.rc.enabled && p.cfg.left.rc.cutoff_hz == RcFilterParams::DEFAULT_HZ);
    assert!(p.cfg.left.rc.stage == RcStage::PostCurve && !p.cfg.right.pure_raw && !p.cfg.right.rc.enabled);
    // Reecrit au format courant, puis relu : memes reglages.
    let js = profile::to_json(&p);
    assert!(js.contains("\"version\": 2") && js.contains(&format!("\"schema\": \"{}\"", profile::SCHEMA_NAME)));
    assert!(js.contains("\"pure_raw\": false") && js.contains("\"rc_stage\": \"post\""));
    let mut q = Profile::default();
    let r = profile::from_json(&js, &mut q);
    assert!(r.ok && r.warnings.is_empty() && r.source_version == 2 && profile::same_settings(&p.cfg, &q.cfg));

    // Aller-retour des nouveaux champs.
    p.cfg.left.pure_raw = true;
    p.cfg.right.rc.enabled = true;
    p.cfg.right.rc.cutoff_hz = 120.0;
    p.cfg.right.rc.stage = RcStage::PreCurve;
    let mut w = Profile::default();
    let r = profile::from_json(&profile::to_json(&p), &mut w);
    assert!(r.ok && r.warnings.is_empty() && w.cfg.left.pure_raw && w.cfg.right.rc.enabled);
    assert!(w.cfg.right.rc.cutoff_hz == 120.0 && w.cfg.right.rc.stage == RcStage::PreCurve);
    assert!(!profile::same_settings(&p.cfg, &q.cfg)); // les nouveaux champs comptent dans la comparaison

    // Valeurs hostiles : bornees, avertissements, jamais appliquees telles quelles.
    let bad = r#"{"format":"EliteTune.profile","version":2,"schema":"1.0.2",
      "sticks":{"left":{"pure_raw":"oui","rc_filter":{"active":true,"cutoff_hz":9999},"rc_stage":"milieu"},
                "right":{"rc_filter":[1]}}}"#;
    let mut b = Profile::default();
    let r = profile::from_json(bad, &mut b);
    assert!(r.ok && r.warnings.len() >= 4);
    assert!(!b.cfg.left.pure_raw && b.cfg.left.rc.enabled && b.cfg.left.rc.cutoff_hz == RcFilterParams::MAX_HZ);
    assert!(b.cfg.left.rc.stage == RcStage::PostCurve && !b.cfg.right.rc.enabled);
    // Format 3 (version future) : refuse.
    assert!(!profile::from_json(r#"{"format":"EliteTune.profile","version":3}"#, &mut b).ok);
}

#[test]
fn pure_raw_rc() {
    // Reglages extremes : en Raw + RC, seul le filtre compte (ni centre, ni deadzone, ni courbe).
    let mut p = params(Gate::RoundDiagonal, 0.25, 0.1, 0.3, Curve::three_point(0.2));
    p.center = Vec2::new(0.1, -0.1);
    p.pure_raw = true;
    p.raw_rc = true;
    p.rc.enabled = true;
    p.rc.cutoff_hz = 40.0;
    p.rc.stage = RcStage::PreCurve; // sans objet dans ce mode
    p.sanitize();
    assert!(p.raw_mode_active() && !p.bypassed() && !p.is_neutral());

    // Reponse indicielle sur le brut : y = v * (1 - exp(-t / tau)), sans deadzone ni courbe.
    let mut s = RcState::default();
    psf(Vec2::default(), &p, &mut s);
    let tau = 1.0 / (2.0 * PI * 40.0);
    let mut err = 0.0f64;
    for i in 1..=10 {
        let y = psf(Vec2::new(-0.6, 0.03), &p, &mut s); // 0.03 : sous la deadzone de 25 %, garde
        let k = 1.0 - (-(i as f64) * 0.001 / tau).exp();
        err = err.max((y.x as f64 + 0.6 * k).abs().max((y.y as f64 - 0.03 * k).abs()));
    }
    assert!(err < 1e-4 && s.raw_space);
    // Converge exactement : au repos, le brut ressort bit pour bit (meme apres int16 aller-retour).
    let mut cfg = EngineConfig { enabled: true, left: p, right: p, ..Default::default() };
    let mut st = EngineState::default();
    let input = RawState { lx: -12345, ly: 678, rx: 32767, ry: -32768, ..Default::default() };
    process_filtered(&RawState::default(), &cfg, &mut st, 0.001); // amorcage au centre
    let (mut settling, mut o, mut n) = (true, RawState::default(), 0);
    while n < 3000 && settling {
        let (out, s) = process_filtered(&input, &cfg, &mut st, 0.001);
        o = out;
        settling = s;
        n += 1;
    }
    assert!(!settling && o.lx == input.lx && o.ly == input.ly && o.rx == input.rx && o.ry == input.ry);
    // Valeurs negatives et positives filtrees de la meme facon (symetrie).
    let (mut a, mut b) = (RcState::default(), RcState::default());
    psf(Vec2::default(), &p, &mut a);
    psf(Vec2::default(), &p, &mut b);
    for _ in 0..30 {
        let ya = psf(Vec2::new(0.7, -0.4), &p, &mut a);
        let yb = psf(Vec2::new(-0.7, 0.4), &p, &mut b);
        assert!(ya.x == -yb.x && ya.y == -yb.y);
    }

    // Filtre decoche en Raw + RC : bypass complet, bit pour bit.
    let mut q = p;
    q.rc.enabled = false;
    assert!(q.bypassed() && !q.raw_mode_active());
    cfg.left = q;
    cfg.right = q;
    let (o, _) = process_filtered(&input, &cfg, &mut st, 0.001);
    assert!(o.lx == input.lx && o.ly == input.ly && o.rx == input.rx && o.ry == input.ry && !st.left.primed);

    // Pure Raw simple : le filtre coche est ignore (bypass inchange).
    let mut r = p;
    r.raw_rc = false;
    assert!(r.bypassed());
    let mut sr = RcState::default();
    let w = psf(Vec2::new(0.33, -0.77), &r, &mut sr);
    assert!(w.x == 0.33 && w.y == -0.77 && !sr.primed);

    // Passage Traitement -> Raw + RC : l'etat change d'espace, reprise sans saut a la position.
    let mut t = params(Gate::Radial, 0.05, 0.0, 0.0, Curve::three_point(0.3));
    t.rc.enabled = true;
    t.sanitize();
    let mut sw = RcState::default();
    psf(Vec2::new(0.5, 0.0), &t, &mut sw);
    let j = psf(Vec2::new(0.5, 0.0), &p, &mut sw);
    assert!(j.x == 0.5 && j.y == 0.0 && sw.raw_space);

    // Profil : aller-retour de pure_raw_rc ; absent (profil 1.0.2) = Pure Raw simple.
    let mut pr = Profile::default();
    pr.cfg.left = p;
    let mut back = Profile::default();
    let res = profile::from_json(&profile::to_json(&pr), &mut back);
    assert!(res.ok && res.warnings.is_empty() && back.cfg.left.raw_rc && back.cfg.left.raw_mode_active());
    let res = profile::from_json(
        r#"{"format":"EliteTune.profile","version":2,"sticks":{"left":{"pure_raw":true,"rc_filter":{"active":true,"cutoff_hz":60}}}}"#,
        &mut back,
    );
    assert!(res.ok && back.cfg.left.pure_raw && !back.cfg.left.raw_rc && back.cfg.left.bypassed());
}

#[test]
fn expo_curve() {
    // Formule : c < 0 -> p = 1 / (1 + 2|c|) ; c > 0 -> p = 1 + 2c ; c = 0 -> lineaire exact.
    assert!(near(expo_power(-1.0), 1.0 / 3.0, 1e-12) && near(expo_power(-0.5), 0.5, 1e-12) && expo_power(0.0) == 1.0);
    assert!(near(expo_power(0.5), 2.0, 1e-12) && near(expo_power(1.0), 3.0, 1e-12));
    for i in 0..=1000 {
        assert_eq!(apply_expo(i as f32 / 1000.0, 0.0), i as f32 / 1000.0);
    }
    // Verification demandee : concave, x = 0,10 -> y > 0,10 et y(1) = 1 ; convexe, y(0,10) < 0,10.
    for k in 1..=100 {
        let c = -(k as f32) / 100.0;
        assert!(apply_expo(0.10, c) > 0.10 && apply_expo(1.0, c) == 1.0 && apply_expo(0.0, c) == 0.0);
        assert!(apply_expo(0.10, -c) < 0.10 && apply_expo(1.0, -c) == 1.0 && apply_expo(0.0, -c) == 0.0);
        let mut prev = 0.0f32;
        for i in 0..=200 {
            let y = apply_expo(i as f32 / 200.0, c);
            assert!(y >= prev && (0.0..=1.0).contains(&y));
            prev = y;
        }
    }
    assert!(near(apply_expo(0.10, -0.5) as f64, 0.10f64.sqrt(), 1e-6)); // p = 0,5 : 0,316
    assert!(near(apply_expo(0.10, -1.0) as f64, 0.10f64.cbrt(), 1e-6)); // p = 1/3 : 0,464
    assert!(near(apply_expo(0.10, 0.5) as f64, 0.01, 1e-7)); // p = 2
    assert!(apply_expo(0.5, f32::NAN) == 0.5 && apply_expo(f32::NAN, -0.5) == 0.0);

    // Mode Traitement : exposant applique apres la courbe a points, signe et angle conserves.
    let mut t = params(Gate::Radial, 0.0, 0.0, 0.0, lin());
    t.expo = -0.5;
    t.sanitize();
    assert!(!t.is_neutral());
    let o = process_stick(Vec2::new(-0.06, 0.08), &t); // norme 0,10, vers le haut-gauche
    assert!(near(magnitude(o) as f64, 0.10f64.sqrt(), 1e-5) && o.x < 0.0 && o.y > 0.0);
    assert!(near(angle_deg(o) as f64, angle_deg(Vec2::new(-0.06, 0.08)) as f64, 1e-3));
    let z0 = params(Gate::RoundDiagonal, 0.05, 0.02, 0.1, Curve::three_point(0.36));
    let mut z = z0;
    z.expo = 0.0;
    for i in -10..=10 {
        let v = Vec2::new(i as f32 / 10.0, 0.3);
        assert_eq!(process_stick(v, &z), process_stick(v, &z0)); // exposant 0 : sortie inchangee
    }

    // Raw + Courbe : deadzones ignorees, courbe concave sur le brut, filtre RC desactive.
    let mut r = params(Gate::Square, 0.2, 0.1, 0.3, Curve::three_point(0.8));
    r.pure_raw = true;
    r.raw_rc = true;
    r.expo = -0.5;
    r.sanitize();
    assert!(r.raw_mode_active() && !r.bypassed() && !r.rc.enabled);
    let small = process_stick(Vec2::new(0.10, 0.0), &r); // 10 % : sous la deadzone de 20 %, mais ignoree
    assert!(near(small.x as f64, 0.10f64.sqrt(), 1e-5) && small.y == 0.0 && small.x > 0.10);
    let neg = process_stick(Vec2::new(0.0, -0.10), &r);
    assert!(near(neg.y as f64, -(0.10f64.sqrt()), 1e-5)); // negatif : meme amplification
    let corner = process_stick(Vec2::new(1.0, -1.0), &r);
    assert!(corner.x == 1.0 && corner.y == -1.0); // coins du brut inchanges
    let mut s = RcState::default();
    let f = psf(Vec2::new(0.10, 0.0), &r, &mut s); // sans filtre : pas d'etat
    assert!(near(f.x as f64, small.x as f64, 1e-7) && !s.primed);
    // Moteur complet (int16) : traite > brut pres du centre.
    let cfg = EngineConfig { enabled: true, left: r, ..Default::default() };
    let mut st = EngineState::default();
    let input = RawState { lx: 3277, ly: -1638, ..Default::default() }; // 10 %, -5 %
    let (out, _) = process_filtered(&input, &cfg, &mut st, 0.001);
    assert!(out.lx > input.lx && out.ly < input.ly && process(&input, &cfg).lx == out.lx);
    // Exposant 0 et filtre decoche : bypass complet.
    r.expo = 0.0;
    assert!(r.bypassed());
    // Avec filtre : la courbe est appliquee, puis lissee ; converge vers la sortie courbe.
    r.expo = -0.5;
    r.rc.enabled = true;
    let mut s2 = RcState::default();
    psf(Vec2::default(), &r, &mut s2);
    let mut y = Vec2::default();
    for _ in 0..2000 {
        y = psf(Vec2::new(0.10, 0.0), &r, &mut s2);
    }
    assert_eq!(y.x, process_stick(Vec2::new(0.10, 0.0), &r).x);

    // Profil : curve_expo aller-retour, borne, absent = 0.
    let mut pr = Profile::default();
    pr.cfg.left = r;
    let mut back = Profile::default();
    let res = profile::from_json(&profile::to_json(&pr), &mut back);
    assert!(res.ok && res.warnings.is_empty() && back.cfg.left.expo == -0.5);
    let res = profile::from_json(r#"{"format":"EliteTune.profile","version":2,"sticks":{"left":{"curve_expo":-7}}}"#, &mut back);
    assert!(res.ok && back.cfg.left.expo == -1.0 && !res.warnings.is_empty());
    let res = profile::from_json(r#"{"format":"EliteTune.profile","version":1}"#, &mut back);
    assert!(res.ok && back.cfg.left.expo == 0.0 && back.cfg.right.expo == 0.0);
}

#[test]
fn raw_stage() {
    // Raw + Courbe + RC : filtre avant la courbe par defaut.
    let d = StickParams::default();
    assert!(d.raw_stage == RcStage::PreCurve && d.rc.stage == RcStage::PostCurve); // defauts distincts
    let mut p = params(Gate::Square, 0.2, 0.1, 0.3, Curve::three_point(0.8)); // ignores dans ce mode
    p.pure_raw = true;
    p.raw_rc = true;
    p.expo = -0.5; // p = 0,5 : y = sqrt(x)
    p.rc.enabled = true;
    p.rc.cutoff_hz = 30.0;
    p.sanitize();
    let a5 = 1.0 - (-0.005 * 2.0 * PI * 30.0).exp();
    // Avant courbe : y = courbe(filtre(brut)).
    let mut s = RcState::default();
    psf(Vec2::default(), &p, &mut s);
    let mut y = Vec2::default();
    for _ in 0..5 {
        y = psf(Vec2::new(0.2, -0.2), &p, &mut s);
    }
    let r = a5 * 0.2 * 2f64.sqrt(); // norme filtree
    assert!(near(magnitude(y) as f64, r.sqrt(), 1e-4) && y.x > 0.0 && y.y < 0.0 && s.stage == RcStage::PreCurve);
    // Apres courbe : y = filtre(courbe(brut)), trajectoire differente.
    let mut q = p;
    q.raw_stage = RcStage::PostCurve;
    let mut t = RcState::default();
    psf(Vec2::default(), &q, &mut t);
    let mut z = Vec2::default();
    for _ in 0..5 {
        z = psf(Vec2::new(0.2, -0.2), &q, &mut t);
    }
    let target = (0.2 * 2f64.sqrt()).sqrt();
    assert!(near(magnitude(z) as f64, a5 * target, 1e-4) && magnitude(z) < magnitude(y));
    // Meme arrivee : sortie sans filtre.
    for _ in 0..3000 {
        y = psf(Vec2::new(0.2, -0.2), &p, &mut s);
        z = psf(Vec2::new(0.2, -0.2), &q, &mut t);
    }
    let rf = process_stick(Vec2::new(0.2, -0.2), &p);
    assert!(y == rf && near(z.x as f64, rf.x as f64, 1e-5) && near(z.y as f64, rf.y as f64, 1e-5));
    // Micro-bruit +-0,2 % (regime etabli). Au CENTRE, avec une courbe concave, le filtre APRES la
    // courbe laisse moins de bruit ; autour d'une position decentree, les deux places se valent.
    let noise = |sp: &StickParams, base: f32| {
        let mut ns = RcState::default();
        let mut m = 0.0f64;
        for i in 0..600 {
            let v = base + if i % 2 == 1 { 0.002 } else { -0.002 };
            let o = psf(Vec2::new(v, 0.0), sp, &mut ns).x as f64;
            if i >= 300 {
                m = m.max((o - process_stick(Vec2::new(base, 0.0), sp).x as f64).abs());
            }
        }
        m
    };
    let (pre_c, post_c, pre_o, post_o) = (noise(&p, 0.0), noise(&q, 0.0), noise(&p, 0.2), noise(&q, 0.2));
    assert!(pre_c > 2.0 * post_c, "centre : avant {pre_c} / apres {post_c}");
    assert!(near(pre_o, post_o, 0.25 * post_o), "decentre : avant {pre_o} / apres {post_o}");
    // Changer de place : reprise sans saut a la position du moment.
    let sw = psf(Vec2::new(0.2, -0.2), &q, &mut s);
    assert!(near(sw.x as f64, rf.x as f64, 1e-6) && s.stage == RcStage::PostCurve);
    // Profil : raw_rc_stage aller-retour ; absent = avant courbe.
    let mut pr = Profile::default();
    pr.cfg.left = q;
    let mut back = Profile::default();
    let res = profile::from_json(&profile::to_json(&pr), &mut back);
    assert!(res.ok && res.warnings.is_empty() && back.cfg.left.raw_stage == RcStage::PostCurve);
    let res = profile::from_json(r#"{"format":"EliteTune.profile","version":2,"sticks":{"left":{"pure_raw":true}}}"#, &mut back);
    assert!(res.ok && back.cfg.left.raw_stage == RcStage::PreCurve);
}

#[test]
fn engine_cost() {
    let mut c = Curve { count: 12, ..Curve::default() };
    for i in 0..12 {
        let x = i as f32 / 11.0;
        c.pts[i] = Vec2::new(x, x.powf(1.6));
    }
    let left = params(Gate::RoundDiagonal, 0.06, 0.03, 0.1, c);
    let cfg = EngineConfig { enabled: true, left, right: left, ..Default::default() };
    let n = 200_000i32;
    let mut sink = 0i64;
    let t0 = std::time::Instant::now();
    for i in 0..n {
        let s = RawState {
            lx: i.wrapping_mul(37) as i16,
            ly: i.wrapping_mul(91) as i16,
            rx: i.wrapping_mul(13) as i16,
            ry: i.wrapping_mul(-7) as i16,
            ..Default::default()
        };
        let o = process(std::hint::black_box(&s), &cfg);
        sink += o.lx as i64 + o.ry as i64;
    }
    std::hint::black_box(sink);
    let ns = t0.elapsed().as_nanos() as f64 / n as f64;
    println!("Moteur : {ns:.0} ns par etat (2 sticks, Round Diagonal, courbe 12 points)");
    assert!(ns < 20_000.0); // garde-fou large ; l'objectif reel est < 1 us
}
