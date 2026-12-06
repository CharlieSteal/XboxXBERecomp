#include "core/log.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace logx {

static std::mutex g_mutex;
static FILE* g_file = nullptr;
static std::string g_path;
static auto g_start = std::chrono::steady_clock::now();

constexpr int kKeep = 30;
constexpr int kSessionKeep = 10;

// the run number of prefix_NNN.log, 0 for another name
static int RunNumber(const fs::path& file, const std::string& prefix) {
    std::string name = file.filename().string();
    if (file.extension() != ".log" || name.size() <= prefix.size() + 1 || name.compare(0, prefix.size() + 1, prefix + "_"))
        return 0;
    return std::atoi(name.c_str() + prefix.size() + 1);
}

// prefix.<stamp>.log left by an earlier session, not the live prefix.log
static bool SessionArchive(const fs::path& file, const std::string& prefix) {
    const std::string name = file.filename().string();
    const std::string head = prefix + ".";
    return name.size() > head.size() + 4 && name.compare(0, head.size(), head) == 0 &&
           name.compare(name.size() - 4, 4, ".log") == 0;
}

static std::string WriteStamp(const fs::path& file) {
    std::error_code ec;
    std::time_t t = std::time(nullptr);
    if (auto written = fs::last_write_time(file, ec); !ec) {
        auto sys = std::chrono::clock_cast<std::chrono::system_clock>(written);
        t = std::chrono::system_clock::to_time_t(sys);
    }
    std::tm tm{};
    if (localtime_s(&tm, &t) != 0) return "0000.00.00_00.00.00";
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d.%02d.%02d_%02d.%02d.%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
                  tm.tm_min, tm.tm_sec);
    return buf;
}

// false when the live log is still in place (missing, or a rename the other process blocked)
static bool RotateSession(const fs::path& dir, const std::string& prefix, const fs::path& active) {
    std::error_code ec;
    if (!fs::is_regular_file(active, ec) || ec) return false;
    const std::string stamp = WriteStamp(active);
    fs::path dest;
    for (int n = 1; n <= 100; n++) {
        std::string name = prefix + "." + stamp;
        if (n > 1) name += "_" + std::to_string(n);
        dest = dir / (name + ".log");
        if (!fs::exists(dest, ec)) break;
    }
    fs::rename(active, dest, ec);
    return !ec;
}

static void PruneSessions(const fs::path& dir, const std::string& prefix) {
    std::error_code ec;
    std::vector<std::pair<fs::file_time_type, fs::path>> old;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        if (!SessionArchive(e.path(), prefix)) continue;
        auto when = e.last_write_time(ec);
        if (ec) continue;
        old.emplace_back(when, e.path());
    }
    if (old.size() <= size_t(kSessionKeep)) return;
    std::sort(old.begin(), old.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (size_t i = kSessionKeep; i < old.size(); i++) fs::remove(old[i].second, ec);
}

void Init(const std::string& dir, const std::string& prefix, bool append) {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (!kVerbose) {
        fs::path folder(dir);
        fs::path active = folder / (prefix + ".log");
        g_path = active.string();
        // a relaunch continues this session. a new one keeps the previous file, unless that file is locked
        const char* mode = "w";
        if (append) mode = "a";
        else {
            try {
                if (!RotateSession(folder, prefix, active)) {
                    std::error_code still;
                    if (fs::is_regular_file(active, still)) mode = "a";
                }
                PruneSessions(folder, prefix);
            } catch (...) {
                std::error_code still;
                if (fs::is_regular_file(active, still)) mode = "a";
            }
        }
        g_file = std::fopen(g_path.c_str(), mode);
        return;
    }
    std::vector<std::pair<int, fs::path>> runs;
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (int n = RunNumber(e.path(), prefix)) runs.emplace_back(n, e.path());
    std::sort(runs.begin(), runs.end());
    for (size_t i = 0; i + kKeep <= runs.size(); i++) fs::remove(runs[i].second, ec);
    char name[256];
    std::snprintf(name, sizeof(name), "%s_%03d.log", prefix.c_str(), runs.empty() ? 1 : runs.back().first + 1);
    g_path = (fs::path(dir) / name).string();
    g_file = std::fopen(g_path.c_str(), "w");
}

const std::string& Path() { return g_path; }

void Write(Level lv, const char* fmt, ...) {
    if (!kVerbose && lv < Level::Error) return;
    char msg[4096];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();
    static const char* names[] = {"debug", "info", "warn", "error", "info"};
    auto tid = std::hash<std::thread::id>()(std::this_thread::get_id()) & 0xFFFF;
    std::lock_guard<std::mutex> lock(g_mutex);
    char line[4300];
    int n = kVerbose ? std::snprintf(line, sizeof(line), "[%9.3f] [%s] [t%04zx] %s\n", t, names[int(lv)], size_t(tid), msg)
                     : std::snprintf(line, sizeof(line), "[%9.3f] %s%s\n", t, lv == Level::Error ? "error: " : "", msg);
    n = std::min(n, int(sizeof(line)) - 1);
    if (g_file) {
        std::fwrite(line, 1, size_t(n), g_file);
        if (lv >= Level::Warn) std::fflush(g_file);
    }
    std::fwrite(line, 1, size_t(n), stderr);
}

void Flush() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) std::fflush(g_file);
}

}  // namespace logx
