#include "runtime/updater.h"

#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>

#include <cstdio>
#include <fstream>
#include <functional>
#include <vector>

#include <nlohmann/json.hpp>

#include "output/process_util.h"
#include "runtime/log.h"

#ifndef ET_VERSION_STR
#define ET_VERSION_STR "dev"
#endif

namespace et {

namespace {

constexpr uint64_t kMaxJson = 2ull * 1024 * 1024;

struct HInternet {
    HINTERNET h = nullptr;
    HInternet() = default;
    explicit HInternet(HINTERNET x) : h(x) {}
    ~HInternet() {
        if (h) WinHttpCloseHandle(h);
    }
    HInternet(const HInternet&) = delete;
    HInternet& operator=(const HInternet&) = delete;
};

struct Sha256 {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = false;
    Sha256() {
        ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
             BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0;
    }
    ~Sha256() {
        if (hash) BCryptDestroyHash(hash);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    }
    void Add(const void* p, ULONG n) {
        if (ok && n) ok = BCryptHashData(hash, static_cast<PUCHAR>(const_cast<void*>(p)), n, 0) == 0;
    }
    std::string Hex() {
        UCHAR d[32];
        if (!ok || BCryptFinishHash(hash, d, sizeof(d), 0) != 0) return {};
        char out[65];
        for (int i = 0; i < 32; ++i) std::snprintf(out + i * 2, 3, "%02x", d[i]);
        return std::string(out, 64);
    }
};

// GET HTTPS. sink recoit les octets ; renvoie le code HTTP (0 si echec reseau, err rempli).
DWORD HttpGet(const std::string& url, bool githubApi, uint64_t maxBytes, const std::atomic<bool>& cancel,
              const std::function<bool(const char*, DWORD)>& sink, uint64_t* contentLength, std::string& err) {
    if (url.rfind("https://", 0) != 0) {
        err = "Adresse non HTTPS refusée.";
        return 0;
    }
    std::wstring wurl = FromUtf8(url);
    URL_COMPONENTS uc{sizeof(uc)};
    wchar_t host[256] = {}, path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    wchar_t extra[2048] = {};
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = 2048;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS) {
        err = "Adresse invalide.";
        return 0;
    }
    const std::wstring ua = L"EliteTune-Updater/" + FromUtf8(ET_VERSION_STR);
    HInternet session(WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                  WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.h)  // Windows < 8.1 : proxy par defaut
        session.h = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) {
        err = "WinHTTP indisponible.";
        return 0;
    }
    WinHttpSetTimeouts(session.h, 10000, 10000, 15000, 30000);
    DWORD proto = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
    proto |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
    if (!WinHttpSetOption(session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &proto, sizeof(proto))) {
        proto = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &proto, sizeof(proto));
    }
    HInternet conn(WinHttpConnect(session.h, host, uc.nPort, 0));
    if (!conn.h) {
        err = "Connexion impossible.";
        return 0;
    }
    const std::wstring object = std::wstring(path) + extra;
    HInternet req(WinHttpOpenRequest(conn.h, L"GET", object.c_str(), nullptr, WINHTTP_NO_REFERER,
                                     WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!req.h) {
        err = "Requête impossible.";
        return 0;
    }
    // Redirections suivies (GitHub renvoie les fichiers depuis son CDN), jamais vers HTTP.
    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(req.h, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));
    const wchar_t* headers = githubApi ? L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n"
                                       : L"Accept: application/octet-stream\r\n";
    if (!WinHttpSendRequest(req.h, headers, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req.h, nullptr)) {
        const DWORD e = GetLastError();
        err = e == ERROR_WINHTTP_SECURE_FAILURE ? "Certificat HTTPS refusé."
              : e == ERROR_WINHTTP_TIMEOUT     ? "Délai dépassé : pas de réponse de GitHub."
                                               : "Pas de connexion à GitHub (réseau indisponible ?).";
        return 0;
    }
    DWORD status = 0, len = sizeof(status);
    WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &len, WINHTTP_NO_HEADER_INDEX);
    if (contentLength) {
        wchar_t cl[32] = {};
        DWORD cll = sizeof(cl);
        *contentLength = WinHttpQueryHeaders(req.h, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, cl,
                                             &cll, WINHTTP_NO_HEADER_INDEX)
                             ? _wcstoui64(cl, nullptr, 10)
                             : 0;
    }
    if (status != 200) return status;
    std::vector<char> buf(64 * 1024);
    uint64_t total = 0;
    for (;;) {
        if (cancel) {
            err = "Annulé.";
            return 0;
        }
        DWORD got = 0;
        if (!WinHttpReadData(req.h, buf.data(), static_cast<DWORD>(buf.size()), &got)) {
            err = "Téléchargement interrompu.";
            return 0;
        }
        if (got == 0) break;
        total += got;
        if (total > maxBytes) {
            err = "Réponse plus grande que prévu : refusée.";
            return 0;
        }
        if (!sink(buf.data(), got)) {
            if (err.empty()) err = "Écriture impossible.";
            return 0;
        }
    }
    return 200;
}

std::string StatusMessage(DWORD code) {
    switch (code) {
        case 404: return "Aucune version publiée sur ce dépôt (ou dépôt introuvable / privé).";
        case 403:
        case 429: return "GitHub limite les requêtes : réessayez dans une heure.";
        default: {
            char b[64];
            std::snprintf(b, sizeof(b), "Réponse inattendue de GitHub (HTTP %lu).", static_cast<unsigned long>(code));
            return b;
        }
    }
}

}  // namespace

Updater::Updater(std::string repo, update::Version current) : repo_(std::move(repo)), current_(current) {
    if (!update::ValidRepo(repo_)) {
        st_.state = UpdateState::NotConfigured;
        st_.message = "Aucune source de mise à jour configurée dans cette version.";
    }
}

Updater::~Updater() {
    cancel_ = true;
    if (worker_.joinable()) worker_.join();
}

UpdateStatus Updater::Status() const {
    std::lock_guard<std::mutex> lk(mu_);
    return st_;
}

bool Updater::Busy() const { return busy_; }

void Updater::Set(UpdateState s, const std::string& msg) {
    std::lock_guard<std::mutex> lk(mu_);
    st_.state = s;
    st_.message = msg;
}

void Updater::Start(void (Updater::*job)()) {
    if (busy_.exchange(true)) return;
    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this, job] {
        (this->*job)();
        busy_ = false;
    });
}

void Updater::CheckAsync() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (st_.state == UpdateState::NotConfigured || st_.state == UpdateState::Downloading) return;
    }
    Start(&Updater::DoCheck);
}

void Updater::DownloadAsync() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (st_.state != UpdateState::Available) return;
    }
    Start(&Updater::DoDownload);
}

void Updater::DoCheck() {
    Set(UpdateState::Checking, "");
    std::string body, err;
    const DWORD code = HttpGet("https://api.github.com/repos/" + repo_ + "/releases/latest", true, kMaxJson, cancel_,
                               [&](const char* p, DWORD n) {
                                   body.append(p, n);
                                   return true;
                               },
                               nullptr, err);
    {
        std::lock_guard<std::mutex> lk(mu_);
        st_.checkedOnce = true;
    }
    if (code == 404) {
        // « latest » ignore les pre-versions : on regarde s'il en existe une pour expliquer le 404.
        std::string list, e2;
        const DWORD c2 = HttpGet("https://api.github.com/repos/" + repo_ + "/releases?per_page=5", true, kMaxJson,
                                 cancel_,
                                 [&](const char* p, DWORD n) {
                                     list.append(p, n);
                                     return true;
                                 },
                                 nullptr, e2);
        const nlohmann::json j = c2 == 200 ? nlohmann::json::parse(list, nullptr, false) : nlohmann::json();
        if (j.is_array() && !j.empty()) {
            const std::string m = "Une publication existe mais elle est marquée pré-version : GitHub ne la propose pas "
                                  "comme dernière version. Sur GitHub, modifiez-la et décochez « Set as a pre-release ».";
            Set(UpdateState::Error, m);
            Log::Get().Warn("Mise à jour : " + m);
            return;
        }
    }
    if (code != 200) {
        Set(UpdateState::Error, code == 0 ? err : StatusMessage(code));
        Log::Get().Warn("Mise à jour : vérification échouée (" + (code == 0 ? err : StatusMessage(code)) + ").");
        return;
    }
    const update::ParseResult pr = update::ParseLatestRelease(body, repo_);
    if (!pr.ok) {
        Set(UpdateState::Error, pr.error);
        Log::Get().Warn("Mise à jour : " + pr.error);
        return;
    }
    std::lock_guard<std::mutex> lk(mu_);
    st_.release = pr.info;
    if (update::Compare(pr.info.version, current_) > 0) {
        st_.state = UpdateState::Available;
        st_.message.clear();
        Log::Get().Info("Mise à jour disponible : " + update::ToString(pr.info.version) + ".");
    } else {
        st_.state = UpdateState::UpToDate;
        st_.message.clear();
    }
}

std::filesystem::path Updater::DownloadDir() {
    std::filesystem::path d = AppDataDir() / L"updates";
    std::error_code ec;
    std::filesystem::create_directories(d, ec);
    return d;
}

void Updater::CleanupOldDownloads() {
    std::error_code ec;
    const std::filesystem::path d = AppDataDir() / L"updates";
    if (!std::filesystem::exists(d, ec)) return;
    for (const auto& e : std::filesystem::directory_iterator(d, ec)) std::filesystem::remove(e.path(), ec);
}

void Updater::DoDownload() {
    update::ReleaseInfo rel;
    {
        std::lock_guard<std::mutex> lk(mu_);
        rel = st_.release;
        st_.state = UpdateState::Downloading;
        st_.message.clear();
        st_.received = 0;
        st_.total = rel.assetSize;
    }
    std::string err;
    // Empreinte attendue : fournie par GitHub, sinon fichier .sha256 de la publication.
    std::string expected = rel.sha256;
    if (expected.empty()) {
        std::string text;
        const DWORD code = HttpGet(rel.shaAssetUrl, false, 4096, cancel_,
                                   [&](const char* p, DWORD n) {
                                       text.append(p, n);
                                       return true;
                                   },
                                   nullptr, err);
        const auto h = code == 200 ? update::ParseShaFile(text) : std::nullopt;
        if (!h) {
            Set(UpdateState::Available, code != 200 ? (code ? StatusMessage(code) : err)
                                                    : "Fichier d'empreinte illisible : téléchargement refusé.");
            return;
        }
        expected = *h;
    }

    // Nom de fichier local : uniquement le nom (pas de chemin venu du reseau).
    std::wstring name = std::filesystem::path(FromUtf8(rel.assetName)).filename().wstring();
    if (name.empty()) name = L"EliteTune-Setup.exe";
    const std::filesystem::path dir = DownloadDir();
    const std::filesystem::path part = dir / (name + L".part"), final = dir / name;
    std::error_code ec;
    std::filesystem::remove(part, ec);
    std::ofstream out(part, std::ios::binary | std::ios::trunc);
    if (!out) {
        Set(UpdateState::Available, "Impossible d'écrire dans " + ToUtf8(dir.wstring()) + ".");
        return;
    }
    Sha256 sha;
    uint64_t got = 0;
    const DWORD code = HttpGet(rel.assetUrl, false, rel.assetSize, cancel_,
                               [&](const char* p, DWORD n) {
                                   out.write(p, n);
                                   sha.Add(p, n);
                                   got += n;
                                   std::lock_guard<std::mutex> lk(mu_);
                                   st_.received = got;
                                   return static_cast<bool>(out);
                               },
                               nullptr, err);
    out.close();
    auto fail = [&](const std::string& m) {
        std::filesystem::remove(part, ec);
        Set(UpdateState::Available, m);
        Log::Get().Warn("Mise à jour : " + m);
    };
    if (code != 200) return fail(code ? StatusMessage(code) : err);
    if (got != rel.assetSize) return fail("Taille du fichier reçu incorrecte : supprimé.");
    const std::string actual = sha.Hex();
    if (actual.empty()) return fail("Calcul SHA-256 impossible.");
    if (actual != expected) return fail("Empreinte SHA-256 différente de celle publiée : fichier supprimé.");
    std::filesystem::remove(final, ec);
    std::filesystem::rename(part, final, ec);
    if (ec) return fail("Impossible de finaliser le fichier téléchargé.");
    Log::Get().Info("Mise à jour " + update::ToString(rel.version) + " téléchargée, SHA-256 vérifié (" +
                    actual.substr(0, 12) + "…).");
    std::lock_guard<std::mutex> lk(mu_);
    st_.installer = final;
    st_.state = UpdateState::Ready;
    st_.message.clear();
}

bool Updater::RunInstaller(const std::filesystem::path& installer, std::string& err) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(installer, ec)) {
        err = "Installeur introuvable.";
        return false;
    }
    // /SILENT : fenetre de progression, pas d'assistant. Le mode (tous / moi seulement) et le dossier
    // de l'installation existante sont repris. Aucun pilote n'est installe en mode silencieux.
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.fMask = SEE_MASK_NOASYNC;
    sei.lpVerb = L"open";
    const std::wstring file = installer.wstring();
    sei.lpFile = file.c_str();
    sei.lpParameters = L"/SILENT /SP- /SUPPRESSMSGBOXES /NORESTART /RELAUNCH=1";
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) {
        err = GetLastError() == ERROR_CANCELLED ? "Élévation refusée." : "Lancement de l'installeur impossible.";
        return false;
    }
    return true;
}

}  // namespace et
