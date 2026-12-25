#include "core/logger.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <mutex>

#if defined(__ANDROID__)
#include <android/log.h>
#endif

namespace eris::log {

namespace {

constexpr const char* kLogTag = "Eris";

std::mutex g_mutex;
FILE* g_file = nullptr;
std::string g_logPath;
std::atomic<int> g_level{static_cast<int>(Level::Info)};

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

#if defined(__ANDROID__)
int ToAndroidPriority(Level level) {
    switch (level) {
        case Level::Debug: return ANDROID_LOG_DEBUG;
        case Level::Info:  return ANDROID_LOG_INFO;
        case Level::Warn:  return ANDROID_LOG_WARN;
        case Level::Error: return ANDROID_LOG_ERROR;
    }
    return ANDROID_LOG_INFO;
}
#endif

FILE* OpenWithRotation(const std::string& path) {
    std::error_code ec;
    std::filesystem::path p(path);
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
    }

    std::string prevPath = path;
    size_t dot = prevPath.rfind('.');
    if (dot != std::string::npos) {
        prevPath.insert(dot, ".prev");
    } else {
        prevPath += ".prev";
    }

    if (std::filesystem::exists(p, ec) && !ec) {
        std::filesystem::rename(p, prevPath, ec);
    }

    return std::fopen(path.c_str(), "w");
}

void FormatTimestamp(char* out, size_t outSize) {
    time_t now = std::time(nullptr);
    struct tm ti{};
#if defined(_WIN32)
    localtime_s(&ti, &now);
#else
    localtime_r(&now, &ti);
#endif
    std::snprintf(out, outSize, "%04d-%02d-%02d %02d:%02d:%02d",
                  ti.tm_year + 1900, ti.tm_mon + 1, ti.tm_mday,
                  ti.tm_hour, ti.tm_min, ti.tm_sec);
}

}  // namespace

Level ParseLevel(const std::string& name) {
    std::string lower = ToLowerAscii(name);
    if (lower == "debug" || lower == "trace") return Level::Debug;
    if (lower == "warn" || lower == "warning") return Level::Warn;
    if (lower == "error" || lower == "err") return Level::Error;
    return Level::Info;
}

const char* LevelToString(Level level) {
    switch (level) {
        case Level::Debug: return "DEBUG";
        case Level::Info:  return "INFO";
        case Level::Warn:  return "WARN";
        case Level::Error: return "ERROR";
    }
    return "INFO";
}

void SetLevel(Level level) {
    g_level.store(static_cast<int>(level), std::memory_order_relaxed);
}

Level GetLevel() {
    return static_cast<Level>(g_level.load(std::memory_order_relaxed));
}

void InitFile(const std::string& modDir, const std::string& fallbackFile) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) {
        std::fclose(g_file);
        g_file = nullptr;
    }
    g_logPath.clear();

    if (!modDir.empty()) {
        std::string primary = modDir + "/eris.log";
        g_file = OpenWithRotation(primary);
        if (g_file) {
            g_logPath = std::move(primary);
        } else {
#if defined(__ANDROID__)
            __android_log_print(ANDROID_LOG_WARN, kLogTag,
                                "Failed to open '%s' (errno=%d: %s)",
                                primary.c_str(), errno, std::strerror(errno));
#endif
        }
    }

    if (!g_file && !fallbackFile.empty()) {
        g_file = OpenWithRotation(fallbackFile);
        if (g_file) {
            g_logPath = fallbackFile;
        }
    }

    if (g_file) {
        char ts[32];
        FormatTimestamp(ts, sizeof(ts));
        std::fprintf(g_file, "[%s] [INFO] === Project Eris Runtime Started (v%s) ===\n",
                     ts, ERIS_RUNTIME_VERSION);
        std::fflush(g_file);
    }
}

void CloseFile() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) {
        std::fflush(g_file);
        std::fclose(g_file);
        g_file = nullptr;
    }
}

std::string GetLogPath() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_logPath;
}

void Write(Level level, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    WriteV(level, fmt, args);
    va_end(args);
}

void WriteV(Level level, const char* fmt, va_list args) {
    if (static_cast<int>(level) < g_level.load(std::memory_order_relaxed)) {
        return;
    }

    char buffer[2048];
    std::vsnprintf(buffer, sizeof(buffer), fmt, args);

    size_t len = std::strlen(buffer);
    while (len > 0 && (buffer[len - 1] == '\n' || buffer[len - 1] == '\r')) {
        buffer[--len] = '\0';
    }

#if defined(__ANDROID__)
    __android_log_print(ToAndroidPriority(level), kLogTag, "%s", buffer);
#endif

    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) {
        char ts[32];
        FormatTimestamp(ts, sizeof(ts));
        std::fprintf(g_file, "[%s] [%s] %s\n", ts, LevelToString(level), buffer);
        std::fflush(g_file);
    }
}

}  // namespace eris::log
