#include "core/profile.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <nlohmann/json.hpp>

namespace et::profile {

using nlohmann::json;

namespace {

const char* GateKey(Gate g) {
    switch (g) {
        case Gate::Square: return "Square";
        case Gate::RoundDiagonal: return "RoundDiagonal";
        default: return "Radial";
    }
}

json CurveJson(const Curve& c) {
    json a = json::array();
    for (int i = 0; i < c.count; ++i) a.push_back({c.pts[i].x, c.pts[i].y});
    return a;
}

json StickJson(const StickParams& p) {
    return {{"pure_raw", p.pureRaw},
            {"pure_raw_rc", p.rawRc},
            {"curve_expo", p.expo},
            {"raw_rc_stage", p.rawStage == RcStage::PreCurve ? "pre" : "post"},
            {"rc_filter", {{"active", p.rc.enabled}, {"cutoff_hz", p.rc.cutoffHz}}},
            {"rc_stage", p.rc.stage == RcStage::PreCurve ? "pre" : "post"},
            {"gate", GateKey(p.gate)},
            {"inner", p.inner},
            {"outer", p.outer},
            {"antiDeadzone", p.antiDeadzone},
            {"center", {p.center.x, p.center.y}},
            {"curve", CurveJson(p.curve)}};
}

json TriggerJson(const TriggerParams& p) {
    return {{"inner", p.inner}, {"outer", p.outer}, {"antiDeadzone", p.antiDeadzone}, {"curve", CurveJson(p.curve)}};
}

struct Reader {
    std::vector<std::string>& warn;

    float Num(const json& o, const char* k, float def, const std::string& where) {
        if (!o.contains(k)) return def;
        const json& v = o[k];
        if (!v.is_number()) {
            warn.push_back(where + "." + k + " : nombre attendu, valeur par défaut utilisée");
            return def;
        }
        const double d = v.get<double>();
        if (!std::isfinite(d)) return def;
        return static_cast<float>(d);
    }

    std::string Str(const json& o, const char* k) {
        if (!o.contains(k)) return {};
        if (!o[k].is_string()) {
            warn.push_back(std::string(k) + " : texte attendu, ignoré");
            return {};
        }
        return o[k].get<std::string>();
    }

    void ReadCurve(const json& o, Curve& c, const std::string& where) {
        if (!o.contains("curve")) return;
        const json& a = o["curve"];
        if (!a.is_array() || a.size() < 2) {
            warn.push_back(where + ".curve : au moins 2 points attendus, courbe linéaire utilisée");
            return;
        }
        Curve n;
        n.count = 0;
        for (const json& pt : a) {
            if (n.count >= Curve::kMaxPoints) {
                warn.push_back(where + ".curve : plus de 12 points, les suivants sont ignorés");
                break;
            }
            if (!pt.is_array() || pt.size() != 2 || !pt[0].is_number() || !pt[1].is_number()) {
                warn.push_back(where + ".curve : point invalide ignoré");
                continue;
            }
            n.pts[n.count++] = {pt[0].get<float>(), pt[1].get<float>()};
        }
        if (n.count < 2) {
            warn.push_back(where + ".curve : pas assez de points valides, courbe linéaire utilisée");
            return;
        }
        const Curve before = n;
        n.Prepare();
        bool changed = before.count != n.count;
        for (int i = 0; !changed && i < n.count; ++i)
            changed = std::fabs(before.pts[i].x - n.pts[i].x) > 1e-6f || std::fabs(before.pts[i].y - n.pts[i].y) > 1e-6f;
        if (changed) warn.push_back(where + ".curve : points triés ou corrigés (courbe monotone, départ en 0)");
        c = n;
    }

    StickParams Stick(const json& parent, const char* key, const std::string& where) {
        StickParams p;
        if (!parent.contains(key)) return p;
        const json& o = parent[key];
        if (!o.is_object()) {
            warn.push_back(where + " : objet attendu, valeurs par défaut utilisées");
            return p;
        }
        if (o.contains("pure_raw")) {
            if (o["pure_raw"].is_boolean())
                p.pureRaw = o["pure_raw"].get<bool>();
            else
                warn.push_back(where + ".pure_raw : booléen attendu, désactivé");
        }
        if (o.contains("pure_raw_rc")) {
            if (o["pure_raw_rc"].is_boolean())
                p.rawRc = o["pure_raw_rc"].get<bool>();
            else
                warn.push_back(where + ".pure_raw_rc : booléen attendu, désactivé");
        }
        p.expo = Num(o, "curve_expo", 0.f, where);
        const std::string rs = Str(o, "raw_rc_stage");
        if (rs == "post")
            p.rawStage = RcStage::PostCurve;
        else if (!rs.empty() && rs != "pre")
            warn.push_back(where + ".raw_rc_stage : « " + rs + " » inconnu, avant courbe utilisé");
        if (o.contains("rc_filter")) {
            const json& f = o["rc_filter"];
            if (f.is_object()) {
                if (f.contains("active") && f["active"].is_boolean()) p.rc.enabled = f["active"].get<bool>();
                p.rc.cutoffHz = Num(f, "cutoff_hz", RcFilterParams::kDefaultHz, where + ".rc_filter");
            } else {
                warn.push_back(where + ".rc_filter : objet attendu, filtre désactivé");
            }
        }
        const std::string st = Str(o, "rc_stage");
        if (st == "pre")
            p.rc.stage = RcStage::PreCurve;
        else if (!st.empty() && st != "post")
            warn.push_back(where + ".rc_stage : « " + st + " » inconnu, après courbe utilisé");
        const std::string g = Str(o, "gate");
        if (g == "Square")
            p.gate = Gate::Square;
        else if (g == "RoundDiagonal")
            p.gate = Gate::RoundDiagonal;
        else if (!g.empty() && g != "Radial")
            warn.push_back(where + ".gate : « " + g + " » inconnue, Radial utilisée");
        p.inner = Num(o, "inner", 0.f, where);
        p.outer = Num(o, "outer", 0.f, where);
        p.antiDeadzone = Num(o, "antiDeadzone", 0.f, where);
        if (o.contains("center")) {
            const json& c = o["center"];
            if (c.is_array() && c.size() == 2 && c[0].is_number() && c[1].is_number())
                p.center = {c[0].get<float>(), c[1].get<float>()};
            else
                warn.push_back(where + ".center : [x, y] attendu, ignoré");
        }
        ReadCurve(o, p.curve, where);
        const StickParams raw = p;
        p.Sanitize();
        if (raw.inner != p.inner || raw.outer != p.outer || raw.antiDeadzone != p.antiDeadzone ||
            raw.center.x != p.center.x || raw.center.y != p.center.y || raw.rc.cutoffHz != p.rc.cutoffHz ||
            raw.expo != p.expo)
            warn.push_back(where + " : valeurs ramenées dans les plages autorisées");
        return p;
    }

    TriggerParams Trigger(const json& parent, const char* key, const std::string& where) {
        TriggerParams p;
        if (!parent.contains(key)) return p;
        const json& o = parent[key];
        if (!o.is_object()) {
            warn.push_back(where + " : objet attendu, valeurs par défaut utilisées");
            return p;
        }
        p.inner = Num(o, "inner", 0.f, where);
        p.outer = Num(o, "outer", 0.f, where);
        p.antiDeadzone = Num(o, "antiDeadzone", 0.f, where);
        ReadCurve(o, p.curve, where);
        const TriggerParams raw = p;
        p.Sanitize();
        if (raw.inner != p.inner || raw.outer != p.outer || raw.antiDeadzone != p.antiDeadzone)
            warn.push_back(where + " : valeurs ramenées dans les plages autorisées");
        return p;
    }
};

bool Near(float a, float b) { return std::fabs(a - b) <= 1e-5f; }

bool SameCurve(const Curve& a, const Curve& b) {
    if (a.count != b.count) return false;
    for (int i = 0; i < a.count; ++i)
        if (!Near(a.pts[i].x, b.pts[i].x) || !Near(a.pts[i].y, b.pts[i].y)) return false;
    return true;
}

bool SameStick(const StickParams& a, const StickParams& b) {
    return a.pureRaw == b.pureRaw && a.rawRc == b.rawRc && Near(a.expo, b.expo) && a.rawStage == b.rawStage && a.rc.enabled == b.rc.enabled && Near(a.rc.cutoffHz, b.rc.cutoffHz) &&
           a.rc.stage == b.rc.stage && a.gate == b.gate && Near(a.inner, b.inner) && Near(a.outer, b.outer) &&
           Near(a.antiDeadzone, b.antiDeadzone) && Near(a.center.x, b.center.x) && Near(a.center.y, b.center.y) &&
           SameCurve(a.curve, b.curve);
}

bool SameTrigger(const TriggerParams& a, const TriggerParams& b) {
    return Near(a.inner, b.inner) && Near(a.outer, b.outer) && Near(a.antiDeadzone, b.antiDeadzone) &&
           SameCurve(a.curve, b.curve);
}

}  // namespace

std::string ToJson(const Profile& p) {
    json j;
    j["format"] = kFormatName;
    j["version"] = kFormatVersion;
    j["schema"] = kSchemaName;
    j["name"] = p.name;
    j["game"] = p.game;
    j["notes"] = p.notes;
    j["_scope"] = "Réglages logiciels EliteTune (Windows). Rien de ceci n'est écrit dans la manette.";
    j["sticks"] = {{"left", StickJson(p.cfg.left)}, {"right", StickJson(p.cfg.right)}};
    j["triggers"] = {{"lt", TriggerJson(p.cfg.lt)}, {"rt", TriggerJson(p.cfg.rt)}};
    // Texte invalide en UTF-8 (nom colle depuis ailleurs) : remplace plutot que lever une exception.
    return j.dump(2, ' ', false, json::error_handler_t::replace);
}

ParseResult FromJson(const std::string& text, Profile& out) {
    ParseResult r;
    const json j = json::parse(text, nullptr, false);
    if (j.is_discarded()) {
        r.error = "JSON invalide";
        return r;
    }
    if (!j.is_object()) {
        r.error = "un objet JSON est attendu";
        return r;
    }
    if (!j.contains("format") || !j["format"].is_string() || j["format"].get<std::string>() != kFormatName) {
        r.error = "ce fichier n'est pas un profil EliteTune";
        return r;
    }
    if (!j.contains("version") || !j["version"].is_number_integer()) {
        r.error = "version du format absente";
        return r;
    }
    const int v = j["version"].get<int>();
    if (v > kFormatVersion) {
        r.error = "profil créé par une version plus récente d'EliteTune (format " + std::to_string(v) + ")";
        return r;
    }
    if (v < 1) {
        r.error = "version du format invalide";
        return r;
    }

    r.sourceVersion = v;
    Reader rd{r.warnings};
    Profile p;
    p.name = rd.Str(j, "name");
    p.game = rd.Str(j, "game");
    p.notes = rd.Str(j, "notes");
    static const json kEmpty = json::object();
    const json& sticks = j.contains("sticks") && j["sticks"].is_object() ? j["sticks"] : kEmpty;
    const json& trig = j.contains("triggers") && j["triggers"].is_object() ? j["triggers"] : kEmpty;
    p.cfg.left = rd.Stick(sticks, "left", "sticks.left");
    p.cfg.right = rd.Stick(sticks, "right", "sticks.right");
    p.cfg.lt = rd.Trigger(trig, "lt", "triggers.lt");
    p.cfg.rt = rd.Trigger(trig, "rt", "triggers.rt");
    for (const auto& [k, val] : j.items()) {
        static const char* known[] = {"format", "version", "schema", "name", "game", "notes", "_scope", "sticks", "triggers"};
        if (std::none_of(std::begin(known), std::end(known), [&](const char* s) { return k == s; }))
            r.warnings.push_back("champ « " + k + " » inconnu, ignoré");
    }
    p.cfg.enabled = out.cfg.enabled;  // etat de l'application, conserve
    out = p;
    r.ok = true;
    return r;
}

bool SameSettings(const EngineConfig& a, const EngineConfig& b) {
    return SameStick(a.left, b.left) && SameStick(a.right, b.right) && SameTrigger(a.lt, b.lt) &&
           SameTrigger(a.rt, b.rt);
}

std::string SafeFileName(const std::string& name) {
    std::string s;
    for (unsigned char ch : name) {
        if (ch < 0x20 || std::string_view("<>:\"/\\|?*").find(static_cast<char>(ch)) != std::string_view::npos)
            s.push_back('_');
        else
            s.push_back(static_cast<char>(ch));
    }
    // Pas d'espace ni de point au debut ou a la fin (refuses ou ambigus sous Windows).
    const auto bad = [](char c) { return c == ' ' || c == '.'; };
    while (!s.empty() && bad(s.back())) s.pop_back();
    size_t b = 0;
    while (b < s.size() && bad(s[b])) ++b;
    s.erase(0, b);
    // 60 octets max, sans couper une sequence UTF-8.
    if (s.size() > 60) {
        size_t cut = 60;
        while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
        s.resize(cut);
        while (!s.empty() && bad(s.back())) s.pop_back();
    }
    if (s.empty()) return "profil";
    std::string up;
    for (char c : s.substr(0, s.find('.'))) up.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    static const char* reserved[] = {"CON", "PRN", "AUX", "NUL"};
    bool res = std::any_of(std::begin(reserved), std::end(reserved), [&](const char* r) { return up == r; });
    if (up.size() == 4 && (up.rfind("COM", 0) == 0 || up.rfind("LPT", 0) == 0) && up[3] >= '1' && up[3] <= '9')
        res = true;
    return res ? "_" + s : s;
}

}  // namespace et::profile
