#include "runtime/log.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>

namespace et {

namespace {
double NowS() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}
}  // namespace

Log& Log::Get() {
    static Log instance;
    return instance;
}

Log::Log() : t0_(NowS()) {}

void Log::Add(LogLevel lvl, std::string msg) {
    std::lock_guard lk(m_);
    if (entries_.size() >= kMax) entries_.erase(entries_.begin(), entries_.begin() + kMax / 4);
    entries_.push_back({NowS() - t0_, lvl, std::move(msg)});
    ++generation_;
}

std::vector<LogEntry> Log::Snapshot() const {
    std::lock_guard lk(m_);
    return entries_;
}

size_t Log::Generation() const {
    std::lock_guard lk(m_);
    return generation_;
}

std::filesystem::path Log::ExportToDir(const std::filesystem::path& dir) const {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    const std::time_t now = std::time(nullptr);
    std::tm tm{};
    localtime_s(&tm, &now);
    char name[64];
    std::strftime(name, sizeof(name), "EliteTune_%Y%m%d_%H%M%S.log", &tm);
    const auto path = dir / name;

    std::ofstream f(path, std::ios::binary);
    if (!f) return {};
    for (const auto& e : Snapshot()) {
        char head[48];
        std::snprintf(head, sizeof(head), "[%10.3f] %-5s ", e.t, LogLevelName(e.level));
        f << head << e.msg << "\n";
    }
    return f ? path : std::filesystem::path{};
}

const char* LogLevelName(LogLevel l) {
    switch (l) {
        case LogLevel::Warn: return "WARN";
        case LogLevel::Error: return "ERROR";
        default: return "INFO";
    }
}

}  // namespace et
