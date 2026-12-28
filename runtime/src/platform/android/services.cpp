#include "platform/services.h"
#include <android/log.h>
#include <filesystem>

namespace eris::platform {
namespace {
constexpr const char* kMediaPaths[] = {
    "/sdcard/Android/media/jp.co.cygames.princessconnectredive/Eris",
    "/storage/emulated/0/Android/media/jp.co.cygames.princessconnectredive/Eris",
};

constexpr const char* kFallbackPaths[] = {
    "/sdcard/Android/data/jp.co.cygames.princessconnectredive/files/Eris",
    "/storage/emulated/0/Android/data/jp.co.cygames.princessconnectredive/files/Eris",
    "/data/data/jp.co.cygames.princessconnectredive/files/Eris",
    "/data/user/0/jp.co.cygames.princessconnectredive/files/Eris",
};

int ToAndroidPriority(log::Level level) {
    switch (level) {
        case log::Level::Debug: return ANDROID_LOG_DEBUG;
        case log::Level::Info:  return ANDROID_LOG_INFO;
        case log::Level::Warn:  return ANDROID_LOG_WARN;
        case log::Level::Error: return ANDROID_LOG_ERROR;
    }
    return ANDROID_LOG_INFO;
}
}  // namespace

std::string DefaultDirectory() {
    // Prefer existing directories within each tier before trying to create one.
    auto select = [](const auto& paths) -> const char* {
        std::error_code ec;
        for (auto path : paths)
            if (std::filesystem::is_directory(path, ec)) return path;
        for (auto path : paths) {
            std::filesystem::create_directories(path, ec);
            if (std::filesystem::is_directory(path, ec)) return path;
        }
        return nullptr;
    };
    if (auto dir = select(kMediaPaths)) return dir;
    if (auto dir = select(kFallbackPaths)) return dir;
    return kFallbackPaths[2];
}

std::string NormalizeStorageAlias(std::string path) {
    for (auto alias : {"/sdcard/", "/storage/self/primary/", "/mnt/sdcard/"})
        if (path.find(alias) == 0) path.replace(0, std::string(alias).size(), "/storage/emulated/0/");
    return path;
}

void SystemLog(log::Level level, const char* message) {
    __android_log_write(ToAndroidPriority(level), "Eris", message);
}
}  // namespace eris::platform
