#include "output/process_util.h"

#include <windows.h>
#include <shlobj.h>

namespace et {

std::string ToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring FromUtf8(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

namespace {
// La sortie console peut etre en UTF-16 (wcout en mode _O_U16TEXT) ou en page OEM.
std::string DecodeConsole(const std::string& raw) {
    size_t zeros = 0;
    for (size_t i = 1; i < raw.size(); i += 2)
        if (raw[i] == '\0') ++zeros;
    if (raw.size() >= 4 && zeros * 4 >= raw.size()) {
        size_t off = (raw.size() >= 2 && static_cast<unsigned char>(raw[0]) == 0xFF &&
                      static_cast<unsigned char>(raw[1]) == 0xFE)
                         ? 2
                         : 0;
        std::wstring w(reinterpret_cast<const wchar_t*>(raw.data() + off), (raw.size() - off) / 2);
        return ToUtf8(w);
    }
    // Page OEM -> UTF-16 -> UTF-8 (les chemins de peripheriques sont en ASCII de toute facon).
    const int n = MultiByteToWideChar(CP_OEMCP, 0, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_OEMCP, 0, raw.data(), static_cast<int>(raw.size()), w.data(), n);
    return ToUtf8(w);
}
}  // namespace

ProcResult RunCapture(const std::filesystem::path& exe, const std::wstring& args, uint32_t timeoutMs) {
    ProcResult r;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return r;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = nullptr;
    std::wstring cmd = L"\"" + exe.wstring() + L"\" " + args;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                                   &si, &pi);
    const DWORD createErr = ok ? 0 : GetLastError();
    CloseHandle(wr);
    if (!ok) {
        CloseHandle(rd);
        r.elevationRequired = createErr == ERROR_ELEVATION_REQUIRED;
        return r;
    }
    r.started = true;

    std::string raw;
    char buf[4096];
    const ULONGLONG t0 = GetTickCount64();
    for (;;) {
        DWORD avail = 0;
        while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD got = 0;
            if (!ReadFile(rd, buf, sizeof(buf), &got, nullptr) || got == 0) break;
            raw.append(buf, got);
        }
        if (WaitForSingleObject(pi.hProcess, 10) == WAIT_OBJECT_0) {
            DWORD got = 0;
            while (ReadFile(rd, buf, sizeof(buf), &got, nullptr) && got > 0) raw.append(buf, got);
            break;
        }
        if (GetTickCount64() - t0 > timeoutMs) {
            TerminateProcess(pi.hProcess, 1);
            r.timedOut = true;
            break;
        }
    }
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    r.exitCode = code;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(rd);
    r.out = DecodeConsole(raw);
    return r;
}

std::filesystem::path ExePath() {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::filesystem::path(buf);
}

std::filesystem::path ExeDir() { return ExePath().parent_path(); }

std::filesystem::path AppDataDir() {
    PWSTR p = nullptr;
    std::filesystem::path dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) dir = std::filesystem::path(p);
    CoTaskMemFree(p);
    if (dir.empty()) dir = ExeDir();
    dir /= L"EliteTune";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

bool IsProcessElevated() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION e{};
    DWORD len = 0;
    const bool ok = GetTokenInformation(tok, TokenElevation, &e, sizeof(e), &len) && e.TokenIsElevated;
    CloseHandle(tok);
    return ok;
}

bool IsServiceInstalled(const wchar_t* name) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceW(scm, name, SERVICE_QUERY_STATUS);
    const bool found = svc != nullptr;
    if (svc) CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return found;
}

}  // namespace et
