// Tests du coeur (sans framework, sans dependance) : `ctest` ou lancer l'exe.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

#include "core/diagnostics.h"
#include "core/engine.h"
#include "core/profile.h"

#include <string>

#include "core/report_rate.h"
#include "core/sample_window.h"
#include "output/hidhide_cli.h"
#include "core/spsc_ring.h"
#include "core/types.h"
#include "device/hwid_parse.h"
#include "core/update_info.h"
#include "device/pnp_scan.h"

namespace {
int g_failed = 0, g_passed = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (cond) {                                                       \
            ++g_passed;                                                   \
        } else {                                                          \
            ++g_failed;                                                   \
            std::printf("ECHEC %s:%d : %s\n", __FILE__, __LINE__, #cond); \
        }                                                                 \
    } while (0)

bool Near(double a, double b, double eps) { return std::fabs(a - b) <= eps; }

void TestNormalize() {
    using namespace et;
    CHECK(NormalizeAxis(32767) == 1.0f);
    CHECK(NormalizeAxis(-32768) == -1.0f);
    CHECK(NormalizeAxis(0) == 0.0f);
    CHECK(Near(NormalizeAxis(16384), 0.5, 1e-4));
    CHECK(Near(Magnitude(NormalizeStick(32767, 0)), 1.0, 1e-6));
    CHECK(Near(AngleDeg({0.f, 1.f}), 90.0, 1e-3));
    CHECK(Near(AngleDeg({0.f, -1.f}), 270.0, 1e-3));
    CHECK(AngleDeg({0.f, 0.f}) == 0.f);
}

void TestRing() {
    et::SpscRing<int, 4> r;
    int v = 0;
    CHECK(!r.Pop(v));
    for (int i = 0; i < 4; ++i) CHECK(r.Push(i));
    CHECK(!r.Push(99));  // pleine : refus sans attente
    CHECK(r.Pop(v) && v == 0);
    CHECK(r.Push(4));    // rebouclage
    for (int expect = 1; expect <= 4; ++expect) CHECK(r.Pop(v) && v == expect);
    CHECK(!r.Pop(v));
}

void TestReportRate() {
    et::ReportRateMeter m;
    // 250 Hz pendant 2 s avec une gigue de +-0.2 ms.
    double t = 10.0;
    for (int i = 0; i < 500; ++i) {
        m.OnPacket(t);
        t += 0.004 + ((i % 3) - 1) * 0.0002;
    }
    const auto s = m.Compute(t);
    CHECK(s.reliable);
    CHECK(Near(s.estimatedHz, 250.0, 15.0));
    CHECK(s.updatesLastSecond >= 245 && s.updatesLastSecond <= 255);
    CHECK(s.minIntervalMs < s.medianIntervalMs + 1e-9);
    CHECK(s.p95IntervalMs >= s.medianIntervalMs - 1e-9);

    // Stick immobile : pas de paquets => non fiable, pas de fausse valeur.
    const auto idle = m.Compute(t + 5.0);
    CHECK(!idle.reliable);
    CHECK(idle.updatesLastSecond == 0);

    // Les grands trous (stick arrete) sont ignores.
    et::ReportRateMeter g;
    double u = 0.0;
    for (int burst = 0; burst < 4; ++burst) {
        for (int i = 0; i < 40; ++i) {
            g.OnPacket(u);
            u += 0.008;  // 125 Hz
        }
        u += 0.3;  // pause
    }
    const auto gs = g.Compute(u);
    CHECK(Near(gs.estimatedHz, 125.0, 5.0));

    // Lecture reelle : interrogation toutes les ~1 ms, un changement n'est vu qu'a la lecture suivante.
    // Bug 1.0.0 : une manette a 800 Hz affichait 1000 Hz (mediane des intervalles arrondis a 1 ms).
    auto polled = [](double periodMs) {
        et::ReportRateMeter pm;
        double next = 0.0;  // instant du prochain rapport de la manette (ms)
        bool pending = false;
        for (int k = 1; k <= 1800; ++k) {
            const double tp = k * 1.0 + ((k * 37) % 11 - 5) * 0.01;  // gigue de lecture +-0,05 ms
            while (next <= tp) {
                pending = true;
                next += periodMs;
            }
            if (pending) pm.OnPacket(tp / 1000.0);
            pending = false;
        }
        return pm.Compute(1.8);
    };
    const auto r800 = polled(1.25);
    CHECK(r800.reliable && Near(r800.estimatedHz, 800.0, 25.0) && !r800.atPollLimit);
    CHECK(Near(r800.medianIntervalMs, 1.0, 0.1));  // la mediane, elle, reste trompeuse
    const auto r500 = polled(2.0);
    CHECK(Near(r500.estimatedHz, 500.0, 15.0) && !r500.atPollLimit);
    const auto r667 = polled(1.5);
    CHECK(Near(r667.estimatedHz, 666.7, 25.0));
    const auto r250 = polled(4.0);
    CHECK(Near(r250.estimatedHz, 250.0, 8.0) && !r250.atPollLimit);
    const auto r2k = polled(0.5);  // plus rapide que la lecture : plancher signale
    CHECK(r2k.atPollLimit && Near(r2k.estimatedHz, 1000.0, 30.0));
}

void TestResolveModel() {
    using namespace et;
    auto node = [](uint16_t pid) {
        PnpDevice d;
        d.vid = kVidMicrosoft;
        d.pid = pid;
        d.desc = FindDescriptor(kVidMicrosoft, pid);
        return d;
    };
    bool viaPnp = false;
    // Bug 1.0.0 : Elite en USB, XInput renvoie 045E:02FF, le noeud USB parent porte 0B00.
    const std::vector<PnpDevice> eliteUsb = {node(0x02FF), node(0x0B00), node(kPidXbox360)};  // + virtuelle
    const DeviceDescriptor* d = ResolveModel(kVidMicrosoft, kPidXboxGipGeneric, eliteUsb, &viaPnp);
    CHECK(d && d->isElite2 && viaPnp && d->transport == Transport::Usb);
    // Identifiant deja precis : pas de deduction.
    d = ResolveModel(kVidMicrosoft, 0x0B05, eliteUsb, &viaPnp);
    CHECK(d && d->isElite2 && !viaPnp && d->transport == Transport::Bluetooth);
    // Deux modeles differents : ambigu, on ne devine pas.
    d = ResolveModel(kVidMicrosoft, kPidXboxGipGeneric, {node(0x0B00), node(0x0B12)}, &viaPnp);
    CHECK(d && !d->isElite2 && !viaPnp);  // reste « generique »
    // Plusieurs noeuds de la meme Elite (USB + Bluetooth appairee) : toujours l'Elite.
    d = ResolveModel(kVidMicrosoft, kPidXboxGipGeneric, {node(0x0B00), node(0x0B05)}, &viaPnp);
    CHECK(d && d->isElite2 && viaPnp);
    // Aucun noeud reel : generique.
    d = ResolveModel(kVidMicrosoft, kPidXboxGipGeneric, {node(kPidXbox360)}, &viaPnp);
    CHECK(d && !d->isElite2 && !viaPnp);
    // Manette 360 (virtuelle ou reelle) : jamais transformee en Elite.
    d = ResolveModel(kVidMicrosoft, kPidXbox360, eliteUsb, &viaPnp);
    CHECK(d && !d->isElite2 && !viaPnp);
}

void TestUpdate() {
    using namespace et::update;
    auto v = ParseVersion("v1.2.3");
    CHECK(v && v->major == 1 && v->minor == 2 && v->patch == 3);
    CHECK(ParseVersion("1.4") && ParseVersion("1.4")->patch == 0);
    CHECK(ParseVersion("1.0.1-beta") && ParseVersion("1.0.1-beta")->patch == 1);
    CHECK(!ParseVersion("") && !ParseVersion("v") && !ParseVersion("1") && !ParseVersion("1.x") &&
          !ParseVersion("1.2.3.4") && !ParseVersion("latest") && !ParseVersion("999999.0"));
    CHECK(Compare(*ParseVersion("1.0.10"), *ParseVersion("1.0.9")) > 0);  // numerique, pas alphabetique
    CHECK(Compare(*ParseVersion("1.0.0"), *ParseVersion("v1.0")) == 0);
    CHECK(Compare(*ParseVersion("1.9.9"), *ParseVersion("2.0.0")) < 0);
    CHECK(ToString(*ParseVersion("v2.10.3")) == "2.10.3");

    CHECK(ValidRepo("compte/EliteTune") && ValidRepo("a-b_c.d/e"));
    const std::string dotdot = std::string("a/.") + "./b";
    CHECK(!ValidRepo("") && !ValidRepo("compte") && !ValidRepo("/x") && !ValidRepo("a/b/c") &&
          !ValidRepo(dotdot) && !ValidRepo("a/b?x=1"));

    const std::string h(64, 'a');
    CHECK(ParseShaFile(h + "  EliteTune-1.0.1-Setup.exe\n") == h);
    CHECK(ParseShaFile("\xEF\xBB\xBF" + std::string(64, 'B') + "\r\n") == std::string(64, 'b'));
    CHECK(!ParseShaFile(std::string(63, 'a')) && !ParseShaFile(h + "z") && !ParseShaFile(""));

    const std::string repo = "compte/EliteTune";
    const std::string dl = "https://github.com/compte/EliteTune/releases/download/v1.0.1/";
    const std::string lb = "\x5B", rb = "\x5D";
    auto rel = [&](const std::string& tag, const std::string& assets, const char* extra = "") {
        return std::string("{\"tag_name\":\"") + tag + "\",\"name\":\"EliteTune 1.0.1\",\"body\":\"Notes\"," +
               "\"html_url\":\"https://github.com/compte/EliteTune/releases/tag/" + tag + "\"," + extra +
               "\"assets\":" + lb + assets + rb + "}";
    };
    const std::string setupDigest = "{\"name\":\"EliteTune-1.0.1-Setup.exe\",\"size\":2500000,\"digest\":\"sha256:" +
                                    std::string(64, 'C') + "\",\"browser_download_url\":\"" + dl +
                                    "EliteTune-1.0.1-Setup.exe\"}";
    auto ok = ParseLatestRelease(rel("v1.0.1", setupDigest), repo);
    CHECK(ok.ok && Compare(ok.info.version, Version{1, 0, 1}) == 0 && ok.info.sha256 == std::string(64, 'c') &&
          ok.info.assetSize == 2500000 && ok.info.notes == "Notes" && !ok.info.pageUrl.empty());

    // Sans digest : fichier .sha256 publie a cote.
    const std::string setupNoDigest = "{\"name\":\"EliteTune-1.0.1-Setup.exe\",\"size\":2500000,"
                                      "\"browser_download_url\":\"" + dl + "EliteTune-1.0.1-Setup.exe\"}";
    const std::string shaAsset = "{\"name\":\"EliteTune-1.0.1-Setup.exe.sha256\",\"size\":90,"
                                 "\"browser_download_url\":\"" + dl + "EliteTune-1.0.1-Setup.exe.sha256\"}";
    auto withFile = ParseLatestRelease(rel("v1.0.1", setupNoDigest + "," + shaAsset), repo);
    CHECK(withFile.ok && withFile.info.sha256.empty() && !withFile.info.shaAssetUrl.empty());
    CHECK(!ParseLatestRelease(rel("v1.0.1", setupNoDigest), repo).ok);  // aucune empreinte : refus

    // Refus : URL hors du depot, autre depot, pre-version, brouillon, tag illisible, pas d'installeur, JSON casse.
    const std::string evil = "{\"name\":\"EliteTune-1.0.1-Setup.exe\",\"size\":10,\"digest\":\"sha256:" +
                             std::string(64, 'c') + "\",\"browser_download_url\":\"https://evil.example/x.exe\"}";
    CHECK(!ParseLatestRelease(rel("v1.0.1", evil), repo).ok);
    CHECK(!ParseLatestRelease(rel("v1.0.1", setupDigest), "autre/EliteTune").ok);
    CHECK(!ParseLatestRelease(rel("v1.0.1", setupDigest, "\"prerelease\":true,"), repo).ok);
    CHECK(!ParseLatestRelease(rel("v1.0.1", setupDigest, "\"draft\":true,"), repo).ok);
    CHECK(!ParseLatestRelease(rel("nightly", setupDigest), repo).ok);
    CHECK(!ParseLatestRelease(rel("v1.0.1", shaAsset), repo).ok);
    CHECK(!ParseLatestRelease("{pas du json", repo).ok);
    CHECK(!ParseLatestRelease(lb + rb, repo).ok);
}

void TestHwid() {
    using et::ParseVidPid;
    auto a = ParseVidPid(L"USB\\VID_045E&PID_0B00&REV_0511");
    CHECK(a.ok && a.vid == 0x045E && a.pid == 0x0B00);
    auto b = ParseVidPid(L"HID\\VID_045E&PID_0b00&IG_00");
    CHECK(b.ok && b.vid == 0x045E && b.pid == 0x0B00);
    auto c = ParseVidPid(L"BTHLEDEVICE\\{00001812-0000-1000-8000-00805f9b34fb}_Dev_VID&02045e_PID&0b22_REV&0517");
    CHECK(c.ok && c.vid == 0x045E && c.pid == 0x0B22);
    auto d = ParseVidPid(L"ACPI\\PNP0303");
    CHECK(!d.ok);
    // Bluetooth classique : VID sur 8 chiffres (0002 = source Bluetooth SIG).
    auto e = ParseVidPid(L"HID\\{00001124-0000-1000-8000-00805f9b34fb}_VID&0002045e_PID&0b05&Col01\\8&2c0c3e6&0&0000");
    CHECK(e.ok && e.vid == 0x045E && e.pid == 0x0B05);
    auto f = ParseVidPid(L"BTHENUM\\{00001124-0000-1000-8000-00805f9b34fb}_VID&0002045e_PID&0b05");
    CHECK(f.ok && f.vid == 0x045E && f.pid == 0x0B05);
    const auto* fd = et::FindDescriptor(f.vid, f.pid);
    CHECK(fd && fd->isElite2 && fd->transport == et::Transport::Bluetooth);
    using et::Transport;
    using et::TransportFromHwid;
    CHECK(TransportFromHwid(L"USB\\VID_045E&PID_0B00\\6&1") == Transport::Usb);
    CHECK(TransportFromHwid(L"HID\\{00001124-0000-1000-8000-00805f9b34fb}_VID&0002045e_PID&0b05") == Transport::Bluetooth);
    CHECK(TransportFromHwid(L"BTHLEDEVICE\\{00001812-0000-1000-8000-00805f9b34fb}_Dev_VID&02045e") == Transport::Bluetooth);
    CHECK(TransportFromHwid(L"HID\\VID_045E&PID_0B00&IG_00") == Transport::Unknown);
}
void TestSampleWindow() {
    et::SampleWindow<8> w;
    CHECK(w.Compute().n == 0);
    for (int i = 1; i <= 10; ++i) w.Add(i);  // garde les 8 derniers : 3..10
    const auto s = w.Compute();
    CHECK(s.n == 8);
    CHECK(Near(s.max, 10.0, 1e-9));
    CHECK(Near(s.mean, 6.5, 1e-9));
}

void TestHidHideParsing() {
    const std::string list =
        "--dev-hide \"HID\\VID_045E&PID_0B00&IG_00\\8&2c3a&0&0000\"\r\n"
        "--dev-hide \"USB\\VID_045E&PID_0B00\\3039373130303034\"\r\n";
    const auto v = et::ParseCliList(list, "dev-hide");
    CHECK(v.size() == 2);
    CHECK(v.size() == 2 && v[0] == "HID\\VID_045E&PID_0B00&IG_00\\8&2c3a&0&0000");
    CHECK(et::ParseCliList("", "dev-hide").empty());
    CHECK(et::EqualsNoCase("USB\\VID_045E", "usb\\vid_045e"));

    const std::string json = R"(noise [ { "friendlyName": "Xbox Elite", "devices": [
        { "present": true, "gamingDevice": true,
          "deviceInstancePath": "HID\\VID_045E&PID_0B00&IG_00\\1",
          "baseContainerDeviceInstancePath": "USB\\VID_045E&PID_0B00\\2" },
        { "present": false, "deviceInstancePath": 42 } ] } ])";
    std::string err;
    const auto d = et::ParseGamingJson(json, &err);
    CHECK(err.empty());
    CHECK(d.size() == 1);
    CHECK(d.size() == 1 && d[0].baseContainerPath == "USB\\VID_045E&PID_0B00\\2" && d[0].present && d[0].gaming);
    CHECK(et::ParseGamingJson("pas de json", &err).empty() && !err.empty());
}

// --- Moteur (P2) -------------------------------------------------------------

et::StickParams Params(et::Gate g, float di, float de, float ad, et::Curve c = et::Curve::Linear()) {
    et::StickParams p;
    p.gate = g;
    p.inner = di;
    p.outer = de;
    p.antiDeadzone = ad;
    p.curve = c;
    p.Sanitize();
    return p;
}

// Grille d'entrees couvrant le carre XInput entier, bords et hors bornes compris.
template <class F>
void ForGrid(F&& f) {
    for (int i = -22; i <= 22; ++i)
        for (int j = -22; j <= 22; ++j) f(et::Vec2{i / 20.f, j / 20.f});
}

void TestDenormalize() {
    using namespace et;
    bool exact = true;
    for (int v = -32768; v <= 32767; ++v)
        if (DenormalizeAxis(NormalizeAxis(static_cast<int16_t>(v))) != v) exact = false;
    CHECK(exact);  // aller-retour exact pour les 65536 valeurs
    CHECK(DenormalizeAxis(2.f) == 32767 && DenormalizeAxis(-2.f) == -32768);
    CHECK(DenormalizeAxis(std::nanf("")) == 0);
}

void TestCurve() {
    using namespace et;
    const Curve lin = Curve::Linear();
    CHECK(lin.IsIdentity());
    bool idOk = true;
    for (int i = 0; i <= 100; ++i)
        if (!Near(lin.Eval(i / 100.f), i / 100.0, 1e-6)) idOk = false;
    CHECK(idOk);

    // Courbe en S agressive : doit rester monotone, bornee, et passer par ses points.
    Curve s;
    s.count = 5;
    s.pts = {{{0.f, 0.f}, {0.2f, 0.02f}, {0.5f, 0.5f}, {0.8f, 0.98f}, {1.f, 1.f}}};
    s.Prepare();
    bool mono = true, bounded = true;
    float prev = -1.f;
    for (int i = 0; i <= 1000; ++i) {
        const float y = s.Eval(i / 1000.f);
        if (y < prev - 1e-6f) mono = false;
        if (!(y >= 0.f && y <= 1.f)) bounded = false;
        prev = y;
    }
    CHECK(mono);
    CHECK(bounded);
    CHECK(Near(s.Eval(0.2f), 0.02, 1e-5) && Near(s.Eval(0.5f), 0.5, 1e-5) && Near(s.Eval(0.8f), 0.98, 1e-5));

    // Points en desordre, hors bornes, doublons, NaN : Prepare() les rend valides.
    Curve bad;
    bad.count = 5;
    bad.pts = {{{0.7f, 0.2f}, {-1.f, 3.f}, {0.3f, 0.6f}, {0.3f, 0.1f}, {std::nanf(""), 0.5f}}};
    bad.Prepare();
    bool valid = bad.pts[0].x == 0.f && bad.pts[0].y == 0.f;
    for (int i = 1; i < bad.count; ++i)
        if (!(bad.pts[i].x > bad.pts[i - 1].x && bad.pts[i].y >= bad.pts[i - 1].y)) valid = false;
    CHECK(valid);
    CHECK(bad.Eval(0.f) == 0.f);

    const Curve soft = Curve::ThreePoint(0.3f);
    CHECK(Near(soft.Eval(0.5f), 0.3, 1e-5) && soft.Eval(1.f) == 1.f && !soft.IsIdentity());
}

void TestEngineSafety() {
    using namespace et;
    // Sortie finie et dans [-1,1] pour toutes les gates et des reglages extremes.
    const Gate gates[] = {Gate::Radial, Gate::Square, Gate::RoundDiagonal};
    bool ok = true;
    for (Gate g : gates)
        for (float di : {0.f, 0.1f, 0.9f})
            for (float de : {0.f, 0.2f, 0.5f})
                for (float ad : {0.f, 0.3f, 0.9f}) {
                    const StickParams p = Params(g, di, de, ad, Curve::ThreePoint(0.2f));
                    ForGrid([&](Vec2 v) {
                        const Vec2 o = ProcessStick(v, p);
                        if (!std::isfinite(o.x) || !std::isfinite(o.y) || std::fabs(o.x) > 1.f || std::fabs(o.y) > 1.f)
                            ok = false;
                    });
                    const Vec2 n = ProcessStick({std::nanf(""), INFINITY}, p);
                    if (!std::isfinite(n.x) || !std::isfinite(n.y)) ok = false;
                }
    CHECK(ok);

    // Parametres invalides ramenes dans les plages.
    StickParams wild;
    wild.inner = 5.f;
    wild.outer = -1.f;
    wild.antiDeadzone = std::nanf("");
    wild.gate = static_cast<Gate>(42);
    wild.Sanitize();
    CHECK(wild.inner == 0.9f && wild.outer == 0.f && wild.antiDeadzone == 0.f && wild.gate == Gate::Radial);
    StickParams sum;
    sum.inner = 0.8f;
    sum.outer = 0.4f;
    sum.Sanitize();
    CHECK(sum.inner + sum.outer <= 0.95f + 1e-6f);
}

void TestEngineGates() {
    using namespace et;
    // Identite : Square sans reglage => sortie = entree partout.
    const StickParams sq0 = Params(Gate::Square, 0, 0, 0);
    CHECK(sq0.IsNeutral());
    bool idSq = true;
    ForGrid([&](Vec2 v) {
        if (std::fabs(v.x) > 1.f || std::fabs(v.y) > 1.f) return;
        const Vec2 o = ProcessStick(v, sq0);
        if (!Near(o.x, v.x, 1e-6) || !Near(o.y, v.y, 1e-6)) idSq = false;
    });
    CHECK(idSq);

    // Radial sans reglage : identite dans le disque unite, angle conserve partout.
    const StickParams ra0 = Params(Gate::Radial, 0, 0, 0);
    bool idRa = true, angle = true;
    ForGrid([&](Vec2 v) {
        const Vec2 o = ProcessStick(v, ra0);
        const float r = Magnitude(v);
        if (r <= 1.f && (!Near(o.x, v.x, 1e-5) || !Near(o.y, v.y, 1e-5))) idRa = false;
        if (r > 0.05f) {
            // Entree hors carre bornee d'abord ; on compare a l'angle de l'entree bornee.
            const Vec2 vc{std::clamp(v.x, -1.f, 1.f), std::clamp(v.y, -1.f, 1.f)};
            const float d = std::fabs(AngleDeg(o) - AngleDeg(vc));
            if (std::min(d, 360.f - d) > 1e-2f) angle = false;
        }
    });
    CHECK(idRa);
    CHECK(angle);

    // Deadzone interieure : zero dedans, continuite au bord (sans anti-deadzone).
    const StickParams ra = Params(Gate::Radial, 0.1f, 0.05f, 0);
    CHECK(Magnitude(ProcessStick({0.09f, 0.f}, ra)) == 0.f);
    CHECK(Magnitude(ProcessStick({0.1001f, 0.f}, ra)) < 1e-3f);
    // Deadzone exterieure : 100 % atteint des 1 - de.
    CHECK(Near(Magnitude(ProcessStick({0.95f, 0.f}, ra)), 1.0, 1e-5));
    CHECK(Near(Magnitude(ProcessStick({0.f, -0.97f}, ra)), 1.0, 1e-5));

    // Monotonie radiale, pour chaque gate, avec une courbe non lineaire.
    bool mono = true;
    for (Gate g : {Gate::Radial, Gate::RoundDiagonal}) {
        const StickParams p = Params(g, 0.08f, 0.04f, 0.15f, Curve::ThreePoint(0.3f));
        for (float a = 0.f; a < 6.283f; a += 0.1f) {
            float prev = -1.f;
            for (float r = 0.f; r <= 1.f; r += 0.01f) {
                const float m = Magnitude(ProcessStick({r * std::cos(a), r * std::sin(a)}, p));
                if (m < prev - 1e-5f) {
                    if (mono) std::printf("  monotonie : %s a=%.2f r=%.2f %.6f -> %.6f\n", GateName(g), a, r, prev, m);
                    mono = false;
                }
                prev = m;
            }
        }
    }
    CHECK(mono);

    // Anti-deadzone : juste hors deadzone, la sortie vaut au moins ad.
    const StickParams adp = Params(Gate::Radial, 0.1f, 0, 0.25f);
    CHECK(Near(Magnitude(ProcessStick({0.1001f, 0.f}, adp)), 0.25, 1e-3));
    CHECK(Magnitude(ProcessStick({0.05f, 0.f}, adp)) == 0.f);  // pas de sortie au repos

    // Square Gate : axes independants (croix morte), diagonale pleine.
    const StickParams sq = Params(Gate::Square, 0.1f, 0, 0);
    const Vec2 cross = ProcessStick({0.6f, 0.05f}, sq);
    CHECK(cross.y == 0.f && cross.x > 0.5f);
    const Vec2 diagSq = ProcessStick({1.f, 1.f}, sq);
    CHECK(diagSq.x == 1.f && diagSq.y == 1.f);

    // Round Diagonal : diagonale du cercle -> coin du carre ; axes conserves.
    const Vec2 c = DiscToSquare({0.70710678f, 0.70710678f});
    CHECK(Near(c.x, 1.0, 1e-3) && Near(c.y, 1.0, 1e-3));  // pente infinie au coin : tolerance 1e-3
    const Vec2 ax = DiscToSquare({0.f, -0.6f});
    CHECK(Near(ax.x, 0.0, 1e-6) && Near(ax.y, -0.6, 1e-5));
    const StickParams rd = Params(Gate::RoundDiagonal, 0, 0, 0);
    const Vec2 diagRd = ProcessStick({0.70710678f, 0.70710678f}, rd);
    CHECK(Near(diagRd.x, 1.0, 1e-3) && Near(diagRd.y, 1.0, 1e-3));
    CHECK(Magnitude(ProcessStick({0.70710678f, 0.70710678f}, ra0)) <= 1.f + 1e-6f);  // Radial : disque

    // Correction de centre : un drift calibre redevient le zero.
    StickParams cen = Params(Gate::Radial, 0.02f, 0, 0);
    cen.center = {0.04f, -0.03f};
    cen.Sanitize();
    CHECK(Magnitude(ProcessStick({0.04f, -0.03f}, cen)) == 0.f);
}

void TestEngineState() {
    using namespace et;
    RawState in;
    in.lx = 12345;
    in.ly = -32768;
    in.rx = 300;  // dans la deadzone ci-dessous
    in.ry = -200;
    in.lt = 77;
    in.rt = 255;
    in.buttons = btn::A | btn::LB;
    in.packet = 991;
    in.qpc = 123456789;

    EngineConfig off;  // desactive par defaut : brut bit pour bit, quels que soient les reglages
    off.left = Params(Gate::Square, 0.5f, 0.3f, 0.5f);
    const RawState o0 = Process(in, off);
    CHECK(o0.lx == in.lx && o0.ly == in.ly && o0.rx == in.rx && o0.ry == in.ry);

    EngineConfig on;
    on.enabled = true;
    on.left = Params(Gate::Square, 0, 0, 0);
    on.right = Params(Gate::Radial, 0.05f, 0, 0);
    const RawState o1 = Process(in, on);
    CHECK(o1.lx == in.lx && o1.ly == in.ly);       // Square neutre : exact
    CHECK(o1.rx == 0 && o1.ry == 0);                // deadzone droite
    CHECK(o1.lt == in.lt && o1.rt == in.rt && o1.buttons == in.buttons && o1.packet == in.packet && o1.qpc == in.qpc);
}

void TestTriggers() {
    using namespace et;
    TriggerParams neutral;
    neutral.Sanitize();
    CHECK(neutral.IsNeutral());
    bool exact = true;
    for (int v = 0; v <= 255; ++v)
        if (ProcessTrigger(static_cast<uint8_t>(v), neutral) != v) exact = false;
    CHECK(exact);  // reglages neutres : les 256 valeurs inchangees

    TriggerParams p;
    p.inner = 0.1f;
    p.outer = 0.1f;
    p.Sanitize();
    CHECK(ProcessTrigger(25, p) == 0);    // 9.8 % : dans la deadzone
    CHECK(ProcessTrigger(230, p) == 255); // 90.2 % : deja a fond
    CHECK(ProcessTrigger(128, p) > 120 && ProcessTrigger(128, p) < 136);  // milieu ~ milieu
    bool mono = true;
    int prev = -1;
    for (int v = 0; v <= 255; ++v) {
        const int o = ProcessTrigger(static_cast<uint8_t>(v), p);
        if (o < prev) mono = false;
        prev = o;
    }
    CHECK(mono);

    TriggerParams ad;
    ad.inner = 0.05f;
    ad.antiDeadzone = 0.3f;
    ad.Sanitize();
    CHECK(ProcessTrigger(0, ad) == 0);                                     // repos : pas de sortie
    CHECK(ProcessTrigger(14, ad) >= 76 && ProcessTrigger(14, ad) <= 78);  // juste apres : ~30 %

    TriggerParams wild;
    wild.inner = 3.f;
    wild.antiDeadzone = std::nanf("");
    wild.Sanitize();
    CHECK(wild.inner == 0.9f && wild.antiDeadzone == 0.f);
    CHECK(ProcessTriggerNorm(std::nanf(""), wild) == 0.f);

    // Dans Process() : gachettes traitees seulement si le moteur est actif.
    RawState in;
    in.lt = 20;
    in.rt = 240;
    EngineConfig cfg;
    cfg.lt = p;
    cfg.rt = p;
    cfg.Sanitize();
    CHECK(Process(in, cfg).lt == 20);  // desactive
    cfg.enabled = true;
    const RawState o = Process(in, cfg);
    CHECK(o.lt == 0 && o.rt == 255);
}

// --- Diagnostics (P5) ----------------------------------------------------------

void TestRestAnalyzer() {
    using namespace et;
    diag::RestAnalyzer a;
    CHECK(a.Compute().n == 0);
    // Drift (0.03, -0.02) + bruit deterministe d'amplitude 0.01.
    for (int i = 0; i < 1000; ++i) {
        const float ang = i * 0.7f;
        a.Add({0.03f + 0.01f * std::cos(ang), -0.02f + 0.01f * std::sin(ang)});
    }
    const auto s = a.Compute();
    CHECK(s.n == 1000);
    CHECK(Near(s.mean.x, 0.03, 1e-3) && Near(s.mean.y, -0.02, 1e-3));
    CHECK(Near(s.maxDev, 0.01, 1e-3));
    CHECK(Near(s.sigma, 0.01, 1e-3));  // bruit sur un cercle de rayon 0.01
    CHECK(Near(s.maxAbs, std::hypot(0.03, 0.02) + 0.01, 2e-3));
    CHECK(s.suggestedInnerCentered < s.suggestedInnerRaw);  // corriger le centre permet une deadzone plus petite
    CHECK(Near(s.suggestedInnerCentered, 0.01 * 1.25 + 0.005, 1e-3));
    a.Add({std::nanf(""), 0.f});
    CHECK(a.Count() == 1000);  // NaN ignore
    CHECK(diag::SuggestInner(0.f) == 0.01f && diag::SuggestInner(5.f) == 0.30f);
}

void TestReturnAnalyzer() {
    using namespace et;
    diag::ReturnAnalyzer a;
    double t = 0;
    auto feed = [&](Vec2 v, double dur) {
        for (double e = 0; e < dur; e += 0.005, t += 0.005) a.Add(t, v);
    };
    // 3 lachers : pousse au bord, lache, se pose a un point legerement decentre.
    const Vec2 rests[3] = {{0.02f, 0.01f}, {-0.01f, 0.015f}, {0.005f, -0.02f}};
    for (int k = 0; k < 3; ++k) {
        const float ang = k * 2.1f;
        feed({0.f, 0.f}, 0.2);
        feed({std::cos(ang), std::sin(ang)}, 0.3);
        feed({0.5f * std::cos(ang) * 0.2f, 0.1f * std::sin(ang)}, 0.02);  // passage rapide
        feed(rests[k], 0.4);
    }
    // Repris en main pendant la stabilisation : pas d'enregistrement.
    feed({1.f, 0.f}, 0.2);
    feed({0.1f, 0.f}, 0.05);
    feed({0.9f, 0.f}, 0.2);
    const auto s = a.Compute();
    CHECK(s.n == 3);
    CHECK(a.Points().size() == 3 && Near(a.Points()[0].rest.x, 0.02, 1e-6));
    CHECK(Near(s.maxAbs, std::hypot(0.02, 0.01), 1e-4));
    CHECK(s.spread > 0.f && s.suggestedInnerRaw >= s.suggestedInnerCentered);
    CHECK(Near(a.Points()[1].fromAngleDeg, 2.1 * 57.29578, 0.1));
}

void TestCircularity() {
    using namespace et;
    diag::CircularityAnalyzer c;
    // Cercle parfait : erreur nulle, couverture complete.
    for (int i = 0; i < 2000; ++i) {
        const float a = i * 6.2831853f / 2000;
        c.Add({std::cos(a), std::sin(a)});
    }
    auto s = c.Compute();
    CHECK(s.filled == diag::CircularityAnalyzer::kBins && s.coverage == 1.f);
    CHECK(s.meanError < 1e-3f);
    // Carre XInput (+-1) : la diagonale atteint sqrt(2) => erreur moyenne nettement positive.
    c.Reset();
    for (int i = 0; i < 4000; ++i) {
        const float a = i * 6.2831853f / 4000;
        const float k = 1.f / std::max(std::fabs(std::cos(a)), std::fabs(std::sin(a)));
        c.Add({std::cos(a) * k, std::sin(a) * k});
    }
    s = c.Compute();
    CHECK(Near(s.maxRadius, std::sqrt(2.0), 1e-2) && Near(s.minRadius, 1.0, 1e-2));
    CHECK(s.meanError > 0.1f && s.meanError < 0.2f);  // ~14,8 % pour un carre
    // Petits mouvements ignores, demi-tour : couverture ~50 %.
    c.Reset();
    c.Add({0.2f, 0.1f});
    CHECK(c.Compute().filled == 0);
    for (int i = 0; i <= 500; ++i) {
        const float a = i * 3.14159265f / 500;
        c.Add({std::cos(a), std::sin(a)});
    }
    CHECK(Near(c.Compute().coverage, 0.5, 0.03));
}

void TestResolution() {
    using namespace et;
    diag::ResolutionAnalyzer r;
    // Axe X quantifie par pas de 256 avec decalage, axe Y pleine resolution.
    for (int i = -100; i <= 100; ++i) r.Add(static_cast<int16_t>(i * 256 + 7), static_cast<int16_t>(i * 3 + 1));
    for (int i = -100; i <= 100; ++i) r.Add(7, static_cast<int16_t>(i * 3 + 2));
    r.Add(32767, -32768);  // butees : ignorees dans le calcul du pas
    const auto x = r.X(), y = r.Y();
    CHECK(x.step == 256 && Near(x.bits, 8.0, 1e-4));
    CHECK(y.step == 1 && Near(y.bits, 16.0, 1e-4));
    diag::ResolutionAnalyzer few;
    for (int i = 0; i < 10; ++i) few.Add(static_cast<int16_t>(i * 100), 0);
    CHECK(few.X().step == 0);  // trop peu de valeurs : pas d'estimation
}

// --- Profils (P6) ----------------------------------------------------------------

void TestProfileRoundTrip() {
    using namespace et;
    profile::Profile p;
    p.name = "Warzone · précis";
    p.game = "Warzone";
    p.notes = "ligne 1\nligne \"2\"";
    p.cfg.left.gate = Gate::RoundDiagonal;
    p.cfg.left.inner = 0.0537f;
    p.cfg.left.outer = 0.031f;
    p.cfg.left.antiDeadzone = 0.12f;
    p.cfg.left.center = {0.0299f, -0.0198f};
    p.cfg.left.curve = Curve::ThreePoint(0.36f);
    p.cfg.right.gate = Gate::Square;
    p.cfg.right.inner = 0.08f;
    p.cfg.rt.inner = 0.1f;
    p.cfg.rt.outer = 0.1f;
    p.cfg.rt.curve = Curve::ThreePoint(0.64f);
    p.cfg.Sanitize();
    const std::string js = profile::ToJson(p);
    CHECK(js.find("\"format\": \"EliteTune.profile\"") != std::string::npos);
    CHECK(js.find("\"enabled\"") == std::string::npos);  // etat de l'appli, pas du profil

    profile::Profile q;
    q.cfg.enabled = true;
    const auto r = profile::FromJson(js, q);
    CHECK(r.ok && r.warnings.empty());
    CHECK(q.name == p.name && q.game == p.game && q.notes == p.notes);
    CHECK(profile::SameSettings(p.cfg, q.cfg));
    CHECK(q.cfg.enabled);  // conserve
    // Aller-retour exact : les sorties du moteur sont identiques bit pour bit.
    bool same = true;
    for (int i = -20; i <= 20; ++i)
        for (int k = -20; k <= 20; ++k) {
            const Vec2 v{i / 20.f, k / 20.f};
            const Vec2 a = ProcessStick(v, p.cfg.left), b = ProcessStick(v, q.cfg.left);
            same = same && a.x == b.x && a.y == b.y;
        }
    for (int v = 0; v < 256; ++v)
        same = same && ProcessTrigger(static_cast<uint8_t>(v), p.cfg.rt) == ProcessTrigger(static_cast<uint8_t>(v), q.cfg.rt);
    CHECK(same);
    CHECK(profile::ToJson(q) == js);  // stable

    profile::Profile d;
    CHECK(!profile::SameSettings(p.cfg, d.cfg));
}

void TestProfileRobustness() {
    using namespace et;
    profile::Profile p;
    CHECK(!profile::FromJson("", p).ok);
    CHECK(!profile::FromJson("{pas du json", p).ok);
    CHECK(!profile::FromJson("[1,2]", p).ok);
    CHECK(!profile::FromJson(R"({"format":"autre","version":1})", p).ok);
    CHECK(!profile::FromJson(R"({"format":"EliteTune.profile"})", p).ok);
    const auto fut = profile::FromJson(R"({"format":"EliteTune.profile","version":99})", p);
    CHECK(!fut.ok && fut.error.find("plus récente") != std::string::npos);

    // Minimal : tout par defaut, neutre.
    auto r = profile::FromJson(R"({"format":"EliteTune.profile","version":1})", p);
    CHECK(r.ok && r.warnings.empty() && profile::SameSettings(p.cfg, EngineConfig{}) && p.cfg.rt.IsNeutral());

    // Valeurs hostiles : ramenees dans les plages, avertissements, jamais de NaN.
    const char* bad = R"({"format":"EliteTune.profile","version":1,"name":42,"extra":true,
      "sticks":{"left":{"gate":"Hexagon","inner":5,"outer":-1,"antiDeadzone":"x","center":[9,-9],
                        "curve":[[1,1],[0.5,2],[0,0],[0.5,0.1],"z"]},
                "right":[1,2]},
      "triggers":{"lt":{"inner":0.99,"outer":0.9,"curve":[[0,0]]}}})";
    r = profile::FromJson(bad, p);
    CHECK(r.ok);
    CHECK(r.warnings.size() >= 7);
    CHECK(p.name.empty() && p.cfg.left.gate == Gate::Radial);
    CHECK(p.cfg.left.inner <= 0.9f && p.cfg.left.outer >= 0.f && p.cfg.left.inner + p.cfg.left.outer <= 0.95f + 1e-6f);
    CHECK(std::fabs(p.cfg.left.center.x) <= 0.5f && std::fabs(p.cfg.left.center.y) <= 0.5f);
    bool finite = true, mono = true;
    float prev = -1.f;
    for (int i = 0; i <= 100; ++i) {
        const float y = p.cfg.left.curve.Eval(i / 100.f);
        finite = finite && std::isfinite(y) && y >= 0.f && y <= 1.f;
        mono = mono && y >= prev - 1e-6f;
        prev = y;
    }
    CHECK(finite && mono);
    { EngineConfig only; only.right = p.cfg.right; CHECK(profile::SameSettings(only, EngineConfig{})); }
    CHECK(p.cfg.lt.inner + p.cfg.lt.outer <= 0.95f + 1e-6f && p.cfg.lt.curve.IsIdentity());
    for (int v = 0; v < 256; v += 5) {
        const RawState o = Process(RawState{}, p.cfg);
        (void)o;
    }
}

void TestSafeFileName() {
    using et::profile::SafeFileName;
    CHECK(SafeFileName("Warzone") == "Warzone");
    CHECK(SafeFileName("R6: Siege / ranked?") == "R6_ Siege _ ranked_");
    CHECK(SafeFileName("  ..fin.  ") == "fin");
    CHECK(SafeFileName("") == "profil" && SafeFileName("...") == "profil");
    CHECK(SafeFileName("con") == "_con" && SafeFileName("COM1") == "_COM1" && SafeFileName("nul.txt") == "_nul.txt");
    CHECK(SafeFileName("COM0") == "COM0" && SafeFileName("console") == "console");
    const std::string longName(40, 'a');
    const std::string accents = longName + "éééééééééééééééé";  // 40 + 32 octets
    const std::string s = SafeFileName(accents);
    CHECK(s.size() <= 60 && (static_cast<unsigned char>(s.back()) & 0xC0) != 0xC0);  // pas de sequence coupee
    CHECK(s.size() == 60);  // 40 + 10 caracteres de 2 octets
}

// --- 1.0.2 : Pure Raw et filtre RC -----------------------------------------------

void TestPureRaw() {
    using namespace et;
    // Reglages volontairement extremes : Pure Raw doit tous les ignorer.
    StickParams p = Params(Gate::RoundDiagonal, 0.2f, 0.1f, 0.3f, Curve::ThreePoint(0.2f));
    p.center = {0.1f, -0.1f};
    p.rc.enabled = true;
    p.rc.cutoffHz = 10.f;
    p.pureRaw = true;
    p.Sanitize();
    EngineConfig cfg;
    cfg.enabled = true;
    cfg.left = cfg.right = p;
    EngineState st;
    bool exact = true;
    const int16_t vals[] = {-32768, -32767, -20000, -1, 0, 1, 123, 16384, 32766, 32767};
    for (int16_t a : vals)
        for (int16_t b : vals) {
            RawState in;
            in.lx = a; in.ly = b; in.rx = b; in.ry = a;
            in.lt = 10; in.buttons = 0x1234;
            const RawState o1 = ProcessFiltered(in, cfg, st, 0.001);
            const RawState o2 = Process(in, cfg);
            exact = exact && o1.lx == a && o1.ly == b && o1.rx == b && o1.ry == a && o1.buttons == in.buttons;
            exact = exact && o2.lx == a && o2.ly == b && o2.rx == b && o2.ry == a;
            const Vec2 v = NormalizeStick(a, b), w = ProcessStick(v, p);
            exact = exact && w.x == v.x && w.y == v.y;
        }
    CHECK(exact);
    CHECK(!st.left.primed && !st.right.primed);  // aucun etat de filtre en Pure Raw
    // Moteur coupe (BYPASS) : brut bit pour bit, etat remis a zero.
    cfg.left.pureRaw = cfg.right.pureRaw = false;
    RawState in;
    in.lx = 5000; in.ry = -7000;
    ProcessFiltered(in, cfg, st, 0.001);
    CHECK(st.left.primed);
    cfg.enabled = false;
    const RawState o = ProcessFiltered(in, cfg, st, 0.001);
    CHECK(o.lx == 5000 && o.ry == -7000 && !st.left.primed);
}

void TestRcStep() {
    using namespace et;
    // Reponse indicielle a fc = 50 Hz, dt = 1 ms : y(t) = 1 - exp(-t / tau).
    const double tau = 1.0 / (2.0 * 3.14159265358979323846 * 50.0);
    RcState s;
    RcStep(s, {0.f, 0.f}, 50.f, 0.001);  // amorcage au repos
    CHECK(s.primed && s.y.x == 0.f);
    bool mono = true, settled = false;
    float prev = 0.f;
    int n = 0;
    double errMax = 0.0;
    for (; n < 2000 && !settled; ++n) {
        const Vec2 y = RcStep(s, {1.f, -0.5f}, 50.f, 0.001, &settled);
        const double expect = 1.0 - std::exp(-(n + 1) * 0.001 / tau);
        errMax = std::max(errMax, std::fabs(y.x - expect));
        mono = mono && y.x >= prev && y.x <= 1.f;
        prev = y.x;
    }
    CHECK(errMax < 1e-4);
    CHECK(mono && settled && s.y.x == 1.f && s.y.y == -0.5f);  // cible atteinte exactement, pas de reste
    CHECK(n > 30 && n < 60);  // ~ ln(1e5) * tau = 36 ms
    const RcInfo inf = ComputeRcInfo(50.f);
    CHECK(Near(inf.tauMs, tau * 1000.0, 1e-9) && Near(inf.delayAtFcMs, 2.5, 1e-9) && Near(inf.settle95Ms, 3 * tau * 1000.0, 1e-9));

    // dt variable : deux demi-pas == un pas (exponentielle exacte), a l'arrondi float pres.
    RcState a, b;
    RcStep(a, {0.f, 0.f}, 80.f, 0.001);
    RcStep(b, {0.f, 0.f}, 80.f, 0.001);
    for (int i = 0; i < 20; ++i) {
        RcStep(a, {0.7f, 0.2f}, 80.f, 0.002);
        RcStep(b, {0.7f, 0.2f}, 80.f, 0.001);
        RcStep(b, {0.7f, 0.2f}, 80.f, 0.001);
    }
    CHECK(Near(a.y.x, b.y.x, 1e-5) && Near(a.y.y, b.y.y, 1e-5));

    // dt hostile : NaN, negatif, nul, gel de 10 s (borne a 50 ms). Toujours fini, borne, convergent.
    RcState h;
    RcStep(h, {0.f, 0.f}, 30.f, 0.001);
    const double dts[] = {std::nan(""), -1.0, 0.0, 10.0, 1e-7, 0.0004, 0.003, 0.2, 0.0011};
    bool ok = true;
    Vec2 y{};
    for (int i = 0; i < 400; ++i) {
        y = RcStep(h, {-0.9f, 0.9f}, 30.f, dts[i % 9]);
        ok = ok && std::isfinite(y.x) && std::isfinite(y.y) && y.x >= -0.9f - 1e-6f && y.x <= 0.f;
    }
    CHECK(ok && y.x == -0.9f && y.y == 0.9f);
    RcState g;
    RcStep(g, {0.f, 0.f}, 30.f, 0.001);
    const Vec2 frozen = RcStep(g, {1.f, 0.f}, 30.f, 10.0);  // gel : avance de 50 ms seulement
    const double a50 = 1.0 - std::exp(-0.05 * 2.0 * 3.14159265358979323846 * 30.0);
    CHECK(Near(frozen.x, a50, 1e-5));
    CHECK(RcStep(g, {1.f, 0.f}, 30.f, 0.0).x == frozen.x);  // dt nul : pas d'avance

    // Reset (deconnexion / saut) : pas de rampe depuis l'ancienne valeur, reprise a la position.
    g.Reset();
    const Vec2 r0 = RcStep(g, {-0.3f, 0.4f}, 30.f, 0.001);
    CHECK(r0.x == -0.3f && r0.y == 0.4f);
}

void TestRcStages() {
    using namespace et;
    // Etapes separees == pipeline d'origine, pour les trois gates.
    bool same = true;
    for (Gate gt : {Gate::Radial, Gate::Square, Gate::RoundDiagonal}) {
        StickParams p = Params(gt, 0.08f, 0.04f, 0.15f, Curve::ThreePoint(0.3f));
        p.center = {0.02f, -0.01f};
        p.Sanitize();
        for (int i = -25; i <= 25; ++i)
            for (int k = -25; k <= 25; ++k) {
                const Vec2 v{i / 25.f, k / 25.f};
                const Vec2 a = ProcessStick(v, p), b = StickShaped(StickDeadzoned(v, p), p);
                // Round Diagonal : au coin exact, disque -> carre a une pente infinie et amplifie l'arrondi
                // float (1e-7 -> ~1e-4) ; ailleurs l'ecart reste sous 2e-5.
                const float tol = gt == Gate::RoundDiagonal ? 3e-4f : 2e-5f;
                same = same && std::fabs(a.x - b.x) < tol && std::fabs(a.y - b.y) < tol;
            }
    }
    CHECK(same);

    // Avant / apres courbe sur une courbe non lineaire : trajectoires differentes, meme arrivee.
    StickParams pre = Params(Gate::Radial, 0.f, 0.f, 0.f, Curve::ThreePoint(0.2f));
    pre.rc.enabled = true;
    pre.rc.cutoffHz = 20.f;
    pre.rc.stage = RcStage::PreCurve;
    pre.Sanitize();
    StickParams post = pre;
    post.rc.stage = RcStage::PostCurve;
    RcState sa, sb;
    ProcessStickFiltered({0.f, 0.f}, pre, sa, 0.001);
    ProcessStickFiltered({0.f, 0.f}, post, sb, 0.001);
    double maxDiff = 0.0;
    Vec2 ya{}, yb{};
    for (int i = 0; i < 400; ++i) {
        ya = ProcessStickFiltered({0.8f, 0.f}, pre, sa, 0.001);
        yb = ProcessStickFiltered({0.8f, 0.f}, post, sb, 0.001);
        maxDiff = std::max(maxDiff, std::fabs(static_cast<double>(ya.x - yb.x)));
    }
    const float target = ProcessStick({0.8f, 0.f}, pre).x;
    CHECK(maxDiff > 0.02);  // courbe convexe : « avant courbe » demarre plus lentement
    CHECK(Near(ya.x, target, 1e-4) && Near(yb.x, target, 1e-4));
    // Apres 5 ms : post = filtre de la cible, pre = courbe du filtre (plus bas, courbe sous la diagonale).
    RcState sc, sd;
    ProcessStickFiltered({0.f, 0.f}, pre, sc, 0.001);
    ProcessStickFiltered({0.f, 0.f}, post, sd, 0.001);
    Vec2 yc{}, yd{};
    for (int i = 0; i < 5; ++i) {
        yc = ProcessStickFiltered({0.8f, 0.f}, pre, sc, 0.001);
        yd = ProcessStickFiltered({0.8f, 0.f}, post, sd, 0.001);
    }
    const double a5 = 1.0 - std::exp(-0.005 * 2.0 * 3.14159265358979323846 * 20.0);
    CHECK(Near(yd.x, a5 * target, 1e-4));
    CHECK(Near(yc.x, pre.curve.Eval(static_cast<float>(a5 * 0.8)), 1e-4) && yc.x < yd.x);

    // Avant courbe + anti-deadzone : retour au centre => sortie exactement 0 (pas de reste a 15 %).
    StickParams adz = Params(Gate::Radial, 0.05f, 0.f, 0.15f);
    adz.rc.enabled = true;
    adz.rc.cutoffHz = 30.f;
    adz.rc.stage = RcStage::PreCurve;
    adz.Sanitize();
    RcState se;
    ProcessStickFiltered({0.6f, 0.3f}, adz, se, 0.001);
    bool settling = true;
    Vec2 ye{};
    int steps = 0;
    for (; steps < 1000 && settling; ++steps) {
        settling = false;
        ye = ProcessStickFiltered({0.01f, 0.f}, adz, se, 0.001, &settling);  // dans la deadzone
    }
    CHECK(!settling && ye.x == 0.f && ye.y == 0.f && se.y.x == 0.f);

    // Changement d'etape : l'etat (autre espace) est repris a la position du moment, sans saut absurde.
    RcState sf;
    ProcessStickFiltered({0.5f, 0.f}, pre, sf, 0.001);
    const Vec2 sw = ProcessStickFiltered({0.5f, 0.f}, post, sf, 0.001);
    CHECK(Near(sw.x, ProcessStick({0.5f, 0.f}, post).x, 1e-6) && sf.stage == RcStage::PostCurve);

    // Filtre desactive : ProcessFiltered == Process, bit pour bit.
    EngineConfig cfg;
    cfg.enabled = true;
    cfg.left = Params(Gate::RoundDiagonal, 0.06f, 0.03f, 0.1f, Curve::ThreePoint(0.36f));
    cfg.right = Params(Gate::Square, 0.1f, 0.f, 0.f);
    cfg.Sanitize();
    EngineState st;
    bool eq = true;
    for (int i = -30; i <= 30; ++i) {
        RawState in;
        in.lx = static_cast<int16_t>(i * 1000);
        in.ly = static_cast<int16_t>(-i * 700);
        in.rx = static_cast<int16_t>(i * 900);
        const RawState a = ProcessFiltered(in, cfg, st, 0.001), b = Process(in, cfg);
        eq = eq && a.lx == b.lx && a.ly == b.ly && a.rx == b.rx && a.ry == b.ry;
    }
    CHECK(eq);
}

void TestPureRawRc() {
    using namespace et;
    // Reglages extremes : en Pure Raw + RC, seul le filtre compte (ni centre, ni deadzone, ni courbe).
    StickParams p = Params(Gate::RoundDiagonal, 0.25f, 0.1f, 0.3f, Curve::ThreePoint(0.2f));
    p.center = {0.1f, -0.1f};
    p.pureRaw = true;
    p.rawRc = true;
    p.rc.enabled = true;
    p.rc.cutoffHz = 40.f;
    p.rc.stage = RcStage::PreCurve;  // sans objet dans ce mode
    p.Sanitize();
    CHECK(p.PureRawRcActive() && !p.Bypassed() && !p.IsNeutral());

    // Reponse indicielle sur le brut : y = v * (1 - exp(-t / tau)), sans deadzone ni courbe.
    RcState s;
    ProcessStickFiltered({0.f, 0.f}, p, s, 0.001);
    const double tau = 1.0 / (2.0 * 3.14159265358979323846 * 40.0);
    double err = 0.0;
    Vec2 y{};
    for (int i = 1; i <= 10; ++i) {
        y = ProcessStickFiltered({-0.6f, 0.03f}, p, s, 0.001);  // 0.03 : sous la deadzone de 25 %, garde
        const double k = 1.0 - std::exp(-i * 0.001 / tau);
        err = std::max(err, std::max(std::fabs(y.x + 0.6 * k), std::fabs(y.y - 0.03 * k)));
    }
    CHECK(err < 1e-4 && s.rawSpace);
    // Converge exactement : au repos, le brut ressort bit pour bit (meme apres int16 aller-retour).
    EngineConfig cfg;
    cfg.enabled = true;
    cfg.left = cfg.right = p;
    EngineState st;
    RawState in;
    in.lx = -12345;
    in.ly = 678;
    in.rx = 32767;
    in.ry = -32768;
    ProcessFiltered(RawState{}, cfg, st, 0.001);  // amorcage au centre
    bool settling = true;
    RawState o;
    int n = 0;
    for (; n < 3000 && settling; ++n) {
        settling = false;
        o = ProcessFiltered(in, cfg, st, 0.001, &settling);
    }
    CHECK(!settling && o.lx == in.lx && o.ly == in.ly && o.rx == in.rx && o.ry == in.ry);
    // Valeurs negatives et positives filtrees de la meme facon (symetrie).
    RcState a, b;
    ProcessStickFiltered({0.f, 0.f}, p, a, 0.001);
    ProcessStickFiltered({0.f, 0.f}, p, b, 0.001);
    bool sym = true;
    for (int i = 0; i < 30; ++i) {
        const Vec2 ya = ProcessStickFiltered({0.7f, -0.4f}, p, a, 0.001);
        const Vec2 yb = ProcessStickFiltered({-0.7f, 0.4f}, p, b, 0.001);
        sym = sym && ya.x == -yb.x && ya.y == -yb.y;
    }
    CHECK(sym);

    // Filtre decoche en Pure Raw + RC : bypass complet, bit pour bit.
    StickParams q = p;
    q.rc.enabled = false;
    CHECK(q.Bypassed() && !q.PureRawRcActive());
    cfg.left = cfg.right = q;
    o = ProcessFiltered(in, cfg, st, 0.001);
    CHECK(o.lx == in.lx && o.ly == in.ly && o.rx == in.rx && o.ry == in.ry && !st.left.primed);

    // Pure Raw simple : le filtre coche est ignore (bypass inchange).
    StickParams r = p;
    r.rawRc = false;
    CHECK(r.Bypassed());
    RcState sr;
    const Vec2 w = ProcessStickFiltered({0.33f, -0.77f}, r, sr, 0.001);
    CHECK(w.x == 0.33f && w.y == -0.77f && !sr.primed);

    // Passage Traitement -> Pure Raw + RC : l'etat change d'espace, reprise sans saut a la position.
    StickParams t = Params(Gate::Radial, 0.05f, 0.f, 0.f, Curve::ThreePoint(0.3f));
    t.rc.enabled = true;
    t.Sanitize();
    RcState sw;
    ProcessStickFiltered({0.5f, 0.f}, t, sw, 0.001);
    const Vec2 j = ProcessStickFiltered({0.5f, 0.f}, p, sw, 0.001);
    CHECK(j.x == 0.5f && j.y == 0.f && sw.rawSpace);

    // Profil : aller-retour de pure_raw_rc ; absent (profil 1.0.2) = Pure Raw simple.
    profile::Profile pr;
    pr.cfg.left = p;
    profile::Profile back;
    auto res = profile::FromJson(profile::ToJson(pr), back);
    CHECK(res.ok && res.warnings.empty() && back.cfg.left.rawRc && back.cfg.left.PureRawRcActive());
    res = profile::FromJson(R"({"format":"EliteTune.profile","version":2,"sticks":{"left":{"pure_raw":true,
        "rc_filter":{"active":true,"cutoff_hz":60}}}})", back);
    CHECK(res.ok && back.cfg.left.pureRaw && !back.cfg.left.rawRc && back.cfg.left.Bypassed());
}

void TestExpoCurve() {
    using namespace et;
    // Formule : c < 0 -> p = 1 / (1 + 2|c|) ; c > 0 -> p = 1 + 2c ; c = 0 -> lineaire exact.
    CHECK(Near(ExpoPower(-1.f), 1.0 / 3.0, 1e-12) && Near(ExpoPower(-0.5f), 0.5, 1e-12) && ExpoPower(0.f) == 1.0 &&
          Near(ExpoPower(0.5f), 2.0, 1e-12) && Near(ExpoPower(1.f), 3.0, 1e-12));
    bool lin = true;
    for (int i = 0; i <= 1000; ++i) lin = lin && ApplyExpo(i / 1000.f, 0.f) == i / 1000.f;
    CHECK(lin);
    // Verification demandee : concave, x = 0,10 -> y > 0,10 et y(1) = 1 ; convexe, y(0,10) < 0,10.
    bool concave = true, convex = true, mono = true;
    for (int k = 1; k <= 100; ++k) {
        const float c = -k / 100.f;
        concave = concave && ApplyExpo(0.10f, c) > 0.10f && ApplyExpo(1.f, c) == 1.f && ApplyExpo(0.f, c) == 0.f;
        convex = convex && ApplyExpo(0.10f, -c) < 0.10f && ApplyExpo(1.f, -c) == 1.f && ApplyExpo(0.f, -c) == 0.f;
        float prev = 0.f;
        for (int i = 0; i <= 200; ++i) {
            const float y = ApplyExpo(i / 200.f, c);
            mono = mono && y >= prev && y >= 0.f && y <= 1.f;
            prev = y;
        }
    }
    CHECK(concave && convex && mono);
    CHECK(Near(ApplyExpo(0.10f, -0.5f), std::sqrt(0.10), 1e-6));   // p = 0,5 : 0,316
    CHECK(Near(ApplyExpo(0.10f, -1.f), std::cbrt(0.10), 1e-6));    // p = 1/3 : 0,464
    CHECK(Near(ApplyExpo(0.10f, 0.5f), 0.01, 1e-7));               // p = 2
    CHECK(ApplyExpo(0.5f, std::nanf("")) == 0.5f && ApplyExpo(std::nanf(""), -0.5f) == 0.f);

    // Mode Traitement : exposant applique apres la courbe a points, signe et angle conserves.
    StickParams t = Params(Gate::Radial, 0.f, 0.f, 0.f);
    t.expo = -0.5f;
    t.Sanitize();
    CHECK(!t.IsNeutral());
    const Vec2 o = ProcessStick({-0.06f, 0.08f}, t);  // norme 0,10, vers le haut-gauche
    CHECK(Near(Magnitude(o), std::sqrt(0.10), 1e-5) && o.x < 0.f && o.y > 0.f &&
          Near(AngleDeg(o), AngleDeg({-0.06f, 0.08f}), 1e-3));
    StickParams z = Params(Gate::RoundDiagonal, 0.05f, 0.02f, 0.1f, Curve::ThreePoint(0.36f));
    StickParams z0 = z;
    z.expo = 0.f;
    bool same = true;  // exposant 0 : sortie identique a la 1.0.3, bit pour bit
    for (int i = -10; i <= 10; ++i) {
        const Vec2 a = ProcessStick({i / 10.f, 0.3f}, z), b = ProcessStick({i / 10.f, 0.3f}, z0);
        same = same && a.x == b.x && a.y == b.y;
    }
    CHECK(same);

    // Raw + Traitement : deadzones ignorees, courbe concave sur le brut, filtre RC desactive.
    StickParams r = Params(Gate::Square, 0.2f, 0.1f, 0.3f, Curve::ThreePoint(0.8f));
    r.pureRaw = r.rawRc = true;
    r.expo = -0.5f;
    r.Sanitize();
    CHECK(r.RawModeActive() && !r.Bypassed() && !r.rc.enabled);
    const Vec2 small = ProcessStick({0.10f, 0.f}, r);  // 10 % : sous la deadzone de 20 %, mais ignoree
    CHECK(Near(small.x, std::sqrt(0.10), 1e-5) && small.y == 0.f && small.x > 0.10f);
    const Vec2 neg = ProcessStick({0.f, -0.10f}, r);
    CHECK(Near(neg.y, -std::sqrt(0.10), 1e-5));  // negatif : meme amplification
    const Vec2 corner = ProcessStick({1.f, -1.f}, r);
    CHECK(corner.x == 1.f && corner.y == -1.f);  // coins du brut inchanges
    RcState s;
    const Vec2 f = ProcessStickFiltered({0.10f, 0.f}, r, s, 0.001);  // sans filtre : pas d'etat
    CHECK(Near(f.x, small.x, 1e-7) && !s.primed);
    // Moteur complet (int16) : traite > brut pres du centre.
    EngineConfig cfg;
    cfg.enabled = true;
    cfg.left = r;
    EngineState st;
    RawState in;
    in.lx = 3277;  // 10 %
    in.ly = -1638; // -5 %
    const RawState out = ProcessFiltered(in, cfg, st, 0.001);
    CHECK(out.lx > in.lx && out.ly < in.ly && Process(in, cfg).lx == out.lx);
    // Exposant 0 et filtre decoche : bypass complet.
    r.expo = 0.f;
    CHECK(r.Bypassed());
    // Avec filtre : la courbe est appliquee, puis lissee ; converge vers la sortie courbe.
    r.expo = -0.5f;
    r.rc.enabled = true;
    RcState s2;
    ProcessStickFiltered({0.f, 0.f}, r, s2, 0.001);
    Vec2 y{};
    for (int i = 0; i < 2000; ++i) y = ProcessStickFiltered({0.10f, 0.f}, r, s2, 0.001);
    CHECK(y.x == ProcessStick({0.10f, 0.f}, r).x);

    // Profil : curve_expo aller-retour, borne, absent = 0.
    profile::Profile pr;
    pr.cfg.left = r;
    profile::Profile back;
    auto res = profile::FromJson(profile::ToJson(pr), back);
    CHECK(res.ok && res.warnings.empty() && back.cfg.left.expo == -0.5f);
    res = profile::FromJson(R"({"format":"EliteTune.profile","version":2,"sticks":{"left":{"curve_expo":-7}}})", back);
    CHECK(res.ok && back.cfg.left.expo == -1.f && !res.warnings.empty());
    res = profile::FromJson(R"({"format":"EliteTune.profile","version":1})", back);
    CHECK(res.ok && back.cfg.left.expo == 0.f && back.cfg.right.expo == 0.f);
}

void TestRawStage() {
    using namespace et;
    // Raw + Courbe + RC : filtre avant la courbe par defaut.
    StickParams p;
    CHECK(p.rawStage == RcStage::PreCurve && p.rc.stage == RcStage::PostCurve);  // defauts distincts
    p = Params(Gate::Square, 0.2f, 0.1f, 0.3f, Curve::ThreePoint(0.8f));  // ignores dans ce mode
    p.pureRaw = p.rawRc = true;
    p.expo = -0.5f;  // p = 0,5 : y = sqrt(x)
    p.rc.enabled = true;
    p.rc.cutoffHz = 30.f;
    p.Sanitize();
    const double a5 = 1.0 - std::exp(-0.005 * 2.0 * 3.14159265358979323846 * 30.0);
    // Avant courbe : y = courbe(filtre(brut)).
    RcState s;
    ProcessStickFiltered({0.f, 0.f}, p, s, 0.001);
    Vec2 y{};
    for (int i = 0; i < 5; ++i) y = ProcessStickFiltered({0.2f, -0.2f}, p, s, 0.001);
    const double r = a5 * 0.2 * std::sqrt(2.0);  // norme filtree
    CHECK(Near(Magnitude(y), std::sqrt(r), 1e-4) && y.x > 0.f && y.y < 0.f && s.stage == RcStage::PreCurve);
    // Apres courbe : y = filtre(courbe(brut)), trajectoire differente.
    StickParams q = p;
    q.rawStage = RcStage::PostCurve;
    RcState t;
    ProcessStickFiltered({0.f, 0.f}, q, t, 0.001);
    Vec2 z{};
    for (int i = 0; i < 5; ++i) z = ProcessStickFiltered({0.2f, -0.2f}, q, t, 0.001);
    const double target = std::sqrt(0.2 * std::sqrt(2.0));
    CHECK(Near(Magnitude(z), a5 * target, 1e-4) && Magnitude(z) < Magnitude(y));
    // Meme arrivee : sortie sans filtre.
    for (int i = 0; i < 3000; ++i) {
        y = ProcessStickFiltered({0.2f, -0.2f}, p, s, 0.001);
        z = ProcessStickFiltered({0.2f, -0.2f}, q, t, 0.001);
    }
    const Vec2 ref = ProcessStick({0.2f, -0.2f}, p);
    CHECK(y.x == ref.x && y.y == ref.y && Near(z.x, ref.x, 1e-5) && Near(z.y, ref.y, 1e-5));
    // Micro-bruit +-0,2 % (regime etabli). Au CENTRE, avec une courbe concave, le filtre APRES la courbe
    // laisse moins de bruit : la pente infinie de x^p en 0 amplifie le petit reste filtre (sqrt(a.x) > a.sqrt(x)).
    // Autour d'une position decentree (20 %), les deux places se valent (pente finie).
    auto noise = [&](const StickParams& sp, float base) {
        RcState ns;
        double m = 0.0;
        for (int i = 0; i < 600; ++i) {
            const float v = base + (i % 2 ? 0.002f : -0.002f);
            const double o = ProcessStickFiltered({v, 0.f}, sp, ns, 0.001).x;
            if (i >= 300) m = std::max(m, std::fabs(o - ProcessStick({base, 0.f}, sp).x));
        }
        return m;
    };
    const double preC = noise(p, 0.f), postC = noise(q, 0.f), preO = noise(p, 0.2f), postO = noise(q, 0.2f);
    std::printf("Bruit +-0,2 %% (courbe -5, RC 30 Hz) : centre avant %.4f / apres %.4f ; a 20 %% avant %.5f / apres %.5f\n",
                preC, postC, preO, postO);
    CHECK(preC > 2.0 * postC);                  // centre : avant courbe nettement plus bruite
    CHECK(Near(preO, postO, 0.25 * postO));     // decentre : equivalent
    // Changer de place : reprise sans saut a la position du moment.
    const Vec2 sw = ProcessStickFiltered({0.2f, -0.2f}, q, s, 0.001);
    CHECK(Near(sw.x, ref.x, 1e-6) && s.stage == RcStage::PostCurve);
    // Profil : raw_rc_stage aller-retour ; absent = avant courbe.
    profile::Profile pr;
    pr.cfg.left = q;
    profile::Profile back;
    auto res = profile::FromJson(profile::ToJson(pr), back);
    CHECK(res.ok && res.warnings.empty() && back.cfg.left.rawStage == RcStage::PostCurve);
    res = profile::FromJson(R"({"format":"EliteTune.profile","version":2,"sticks":{"left":{"pure_raw":true}}})", back);
    CHECK(res.ok && back.cfg.left.rawStage == RcStage::PreCurve);
}

void TestProfileMigration() {
    using namespace et;
    // Profil 1.0.0 / 1.0.1 (format 1) : migre avec les valeurs par defaut, sortie identique.
    const char* v1 = R"({"format":"EliteTune.profile","version":1,"name":"Ancien",
      "sticks":{"left":{"gate":"RoundDiagonal","inner":0.06,"outer":0.03,"antiDeadzone":0.1,
                        "center":[0.01,0],"curve":[[0,0],[0.5,0.36],[1,1]]}}})";
    profile::Profile p;
    auto r = profile::FromJson(v1, p);
    CHECK(r.ok && r.warnings.empty() && r.sourceVersion == 1);
    CHECK(!p.cfg.left.pureRaw && !p.cfg.left.rc.enabled && p.cfg.left.rc.cutoffHz == RcFilterParams::kDefaultHz &&
          p.cfg.left.rc.stage == RcStage::PostCurve && !p.cfg.right.pureRaw && !p.cfg.right.rc.enabled);
    // Reecrit au format courant, puis relu : memes reglages.
    const std::string js = profile::ToJson(p);
    CHECK(js.find("\"version\": 2") != std::string::npos && js.find("\"schema\": \"1.0.5\"") != std::string::npos);
    CHECK(js.find("\"pure_raw\": false") != std::string::npos && js.find("\"rc_stage\": \"post\"") != std::string::npos);
    profile::Profile q;
    r = profile::FromJson(js, q);
    CHECK(r.ok && r.warnings.empty() && r.sourceVersion == 2 && profile::SameSettings(p.cfg, q.cfg));

    // Aller-retour 1.0.2 des nouveaux champs.
    p.cfg.left.pureRaw = true;
    p.cfg.right.rc.enabled = true;
    p.cfg.right.rc.cutoffHz = 120.f;
    p.cfg.right.rc.stage = RcStage::PreCurve;
    profile::Profile w;
    r = profile::FromJson(profile::ToJson(p), w);
    CHECK(r.ok && r.warnings.empty() && w.cfg.left.pureRaw && w.cfg.right.rc.enabled &&
          w.cfg.right.rc.cutoffHz == 120.f && w.cfg.right.rc.stage == RcStage::PreCurve);
    CHECK(!profile::SameSettings(p.cfg, q.cfg));  // les nouveaux champs comptent dans la comparaison

    // Valeurs hostiles : bornees, avertissements, jamais appliquees telles quelles.
    const char* bad = R"({"format":"EliteTune.profile","version":2,"schema":"1.0.2",
      "sticks":{"left":{"pure_raw":"oui","rc_filter":{"active":true,"cutoff_hz":9999},"rc_stage":"milieu"},
                "right":{"rc_filter":[1]}}})";
    profile::Profile b;
    r = profile::FromJson(bad, b);
    CHECK(r.ok && r.warnings.size() >= 4);
    CHECK(!b.cfg.left.pureRaw && b.cfg.left.rc.enabled && b.cfg.left.rc.cutoffHz == RcFilterParams::kMaxHz &&
          b.cfg.left.rc.stage == RcStage::PostCurve && !b.cfg.right.rc.enabled);
    // Format 3 (version future) : refuse.
    CHECK(!profile::FromJson(R"({"format":"EliteTune.profile","version":3})", b).ok);
}

void TestEngineCost() {
    using namespace et;
    EngineConfig cfg;
    cfg.enabled = true;
    Curve c;
    c.count = 12;
    for (int i = 0; i < 12; ++i) c.pts[i] = {i / 11.f, std::pow(i / 11.f, 1.6f)};
    cfg.left = Params(Gate::RoundDiagonal, 0.06f, 0.03f, 0.1f, c);
    cfg.right = cfg.left;
    RawState s;
    volatile int sink = 0;
    const int n = 200000;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < n; ++i) {
        s.lx = static_cast<int16_t>(i * 37);
        s.ly = static_cast<int16_t>(i * 91);
        s.rx = static_cast<int16_t>(i * 13);
        s.ry = static_cast<int16_t>(-i * 7);
        const RawState o = Process(s, cfg);
        sink = sink + o.lx + o.ry;
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / n;
    std::printf("Moteur : %.0f ns par etat (2 sticks, Round Diagonal, courbe 12 points)\n", ns);
    CHECK(ns < 20000.0);  // garde-fou large ; l'objectif reel est < 1 us
}
}  // namespace

int main() {
    TestSampleWindow();
    TestHidHideParsing();
    TestNormalize();
    TestRing();
    TestReportRate();
    TestHwid();
    TestUpdate();
    TestResolveModel();
    TestDenormalize();
    TestCurve();
    TestEngineSafety();
    TestEngineGates();
    TestEngineState();
    TestTriggers();
    TestRestAnalyzer();
    TestReturnAnalyzer();
    TestCircularity();
    TestResolution();
    TestProfileRoundTrip();
    TestProfileRobustness();
    TestSafeFileName();
    TestPureRaw();
    TestRcStep();
    TestRcStages();
    TestProfileMigration();
    TestPureRawRc();
    TestExpoCurve();
    TestRawStage();
    TestEngineCost();
    std::printf("%d test(s) OK, %d echec(s)\n", g_passed, g_failed);
    return g_failed ? 1 : 0;
}
