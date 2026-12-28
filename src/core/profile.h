#pragma once
// Profils JSON versionnes (P6). Pur : texte <-> structures, sans fichier ni Windows.
// Un profil ne contient que des reglages logiciels EliteTune : rien n'est ecrit dans la manette.
//
// Lecture tolerante : champ absent = valeur par defaut, valeur hors plage = ramenee dans la plage
// (avec un avertissement). Refus : JSON invalide, autre format, version plus recente.

#include <string>
#include <vector>

#include "core/engine.h"

namespace et::profile {

// Format 1 : EliteTune 1.0.0 / 1.0.1. Format 2 : 1.0.2 (pure_raw, rc_filter, rc_stage par stick).
// Migration 1 -> 2 : champs absents = valeurs par defaut (Pure Raw non, filtre RC desactive,
// 60 Hz, apres courbe), donc sortie identique a celle de 1.0.0 / 1.0.1.
inline constexpr int kFormatVersion = 2;
// 1.0.3 : champ facultatif pure_raw_rc (Pure Raw + RC), meme format 2. Une 1.0.2 qui lit un profil
// 1.0.3 l'ignore : le stick reste en Pure Raw simple (bypass), jamais un reglage inattendu.
// 1.0.4 : champ facultatif curve_expo (courbe exposant, 0 = lineaire), meme format 2. Une version
// anterieure l'ignore : courbe lineaire, profil utilisable sans surprise autre que la courbe.
// 1.0.5 : champ facultatif raw_rc_stage (place du filtre RC en mode Raw + Courbe + RC, « pre » par defaut).
inline constexpr const char* kSchemaName = "1.0.5";  // version d'EliteTune qui a ecrit le profil
inline constexpr const char* kFormatName = "EliteTune.profile";

struct Profile {
    std::string name;
    std::string game;   // jeu vise (libre)
    std::string notes;
    EngineConfig cfg;   // cfg.enabled n'est pas enregistre : c'est un etat de l'application
};

std::string ToJson(const Profile& p);

struct ParseResult {
    bool ok = false;
    std::string error;                  // si !ok
    std::vector<std::string> warnings;  // valeurs corrigees, champs inconnus ignores
    int sourceVersion = 0;              // format lu ; < kFormatVersion : profil migre
};
ParseResult FromJson(const std::string& text, Profile& out);

// Memes reglages (ignore enabled et le nom) ? Tolerance 1e-5 sur les nombres.
bool SameSettings(const EngineConfig& a, const EngineConfig& b);

// Nom de fichier Windows sur a partir d'un nom de profil (sans extension) :
// caracteres interdits remplaces, noms reserves (CON, COM1...) evites, 60 caracteres max.
std::string SafeFileName(const std::string& name);

}  // namespace et::profile
