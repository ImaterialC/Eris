#include "core/config.h"

#include "core/logger.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include "yyjson.h"

namespace eris::config {

namespace {

constexpr int32_t kMinFps = 30;
constexpr int32_t kMaxFps = 60;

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

std::mutex g_mutex;
RuntimeConfig g_current;
std::string g_preferredPrimary;
std::string g_preferredFallback;
std::string g_resolvedModDir;

bool IsDirectory(const std::string& path) {
    if (path.empty()) return false;
    std::error_code ec;
    return std::filesystem::is_directory(path, ec) && !ec;
}

bool EnsureDirectory(const std::string& path) {
    if (path.empty()) return false;
    if (IsDirectory(path)) return true;
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    return IsDirectory(path);
}

void ReadBool(yyjson_val* root, const char* key, bool& target) {
    yyjson_val* v = yyjson_obj_get(root, key);
    if (v && yyjson_is_bool(v)) {
        target = yyjson_get_bool(v);
    } else if (v && yyjson_is_int(v)) {
        target = yyjson_get_sint(v) != 0;
    }
}

void ReadInt(yyjson_val* root, const char* key, int32_t& target) {
    yyjson_val* v = yyjson_obj_get(root, key);
    if (v && yyjson_is_int(v)) {
        target = static_cast<int32_t>(yyjson_get_sint(v));
    }
}

void ReadString(yyjson_val* root, const char* key, std::string& target) {
    yyjson_val* v = yyjson_obj_get(root, key);
    if (v && yyjson_is_str(v)) {
        const char* s = yyjson_get_str(v);
        if (s) target.assign(s, yyjson_get_len(v));
    }
}

std::string NormalizeLogLevel(std::string level) {
    return log::LevelToString(log::ParseLevel(level)) == std::string("DEBUG") ? "debug"
         : log::LevelToString(log::ParseLevel(level)) == std::string("WARN")  ? "warn"
         : log::LevelToString(log::ParseLevel(level)) == std::string("ERROR") ? "error"
                                                                              : "info";
}

}  // namespace

RuntimeConfig& Current() {
    return g_current;
}

RuntimeConfig Snapshot() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_current;
}

void SetCurrent(const RuntimeConfig& cfg) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_current = cfg;
    g_current.target_fps = std::clamp(g_current.target_fps, kMinFps, kMaxFps);
    g_current.log_level = NormalizeLogLevel(g_current.log_level);
    log::SetLevel(log::ParseLevel(g_current.log_level));
}

void SetPreferredPaths(const std::string& primaryDir, const std::string& fallbackDir) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_resolvedModDir.empty()) {
        log::Warn("[Config] SetPreferredPaths ignored after storage already resolved ('%s').",
                  g_resolvedModDir.c_str());
        return;
    }
    g_preferredPrimary = primaryDir;
    g_preferredFallback = fallbackDir;
}

std::string ResolveModDirectory() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_resolvedModDir.empty()) {
        return g_resolvedModDir;
    }

    // 1. Explicitly injected paths (ErisBootstrap / eris_configure_paths).
    if (!g_preferredPrimary.empty() && EnsureDirectory(g_preferredPrimary)) {
        g_resolvedModDir = g_preferredPrimary;
        return g_resolvedModDir;
    }
    if (!g_preferredFallback.empty() && EnsureDirectory(g_preferredFallback)) {
        g_resolvedModDir = g_preferredFallback;
        return g_resolvedModDir;
    }

    // 2. Existing Android/media directory (non-root user-accessible).
    for (const char* p : kMediaPaths) {
        if (IsDirectory(p)) {
            g_resolvedModDir = p;
            return g_resolvedModDir;
        }
    }

    // 3. Try creating Android/media directory.
    for (const char* p : kMediaPaths) {
        if (EnsureDirectory(p)) {
            g_resolvedModDir = p;
            return g_resolvedModDir;
        }
    }

    // 4. Existing Android/data or internal /data/data fallback directories.
    for (const char* p : kFallbackPaths) {
        if (IsDirectory(p)) {
            g_resolvedModDir = p;
            return g_resolvedModDir;
        }
    }

    // 5. Final fallback: create internal app files/Eris directory.
    for (const char* p : kFallbackPaths) {
        if (EnsureDirectory(p)) {
            g_resolvedModDir = p;
            return g_resolvedModDir;
        }
    }

    g_resolvedModDir = kFallbackPaths[2];
    return g_resolvedModDir;
}

std::string GetModDirectory() {
    return ResolveModDirectory();
}

std::string GetTranslationsDirectory() {
    return GetModDirectory() + "/translations";
}

std::string GetDumpsDirectory() {
    return GetModDirectory() + "/Dumps";
}

void ResetForTesting(const std::string& modDir) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_current = RuntimeConfig{};
    g_preferredPrimary.clear();
    g_preferredFallback.clear();
    g_resolvedModDir = modDir;
}

bool ParseJson(const std::string& jsonText, RuntimeConfig& outCfg, std::string* outError) {
    yyjson_read_err err{};
    yyjson_doc* doc = yyjson_read_opts(
        const_cast<char*>(jsonText.data()),
        jsonText.size(),
        YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS,
        nullptr,
        &err);
    if (!doc) {
        if (outError) {
            *outError = err.msg ? err.msg : "Invalid JSON";
        }
        return false;
    }

    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!root || !yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        if (outError) {
            *outError = "Root JSON value must be an object";
        }
        return false;
    }

    RuntimeConfig cfg = outCfg;
    ReadBool(root, "fps_unlock", cfg.fps_unlock);
    ReadInt(root, "target_fps", cfg.target_fps);
    cfg.target_fps = std::clamp(cfg.target_fps, kMinFps, kMaxFps);

    ReadBool(root, "enable_master_translation", cfg.enable_master_translation);
    ReadBool(root, "enable_ui_translation", cfg.enable_ui_translation);
    ReadBool(root, "enable_story_translation", cfg.enable_story_translation);
    ReadBool(root, "enable_story_bundle_swap", cfg.enable_story_bundle_swap);
    ReadBool(root, "enable_texture_replacement", cfg.enable_texture_replacement);
    ReadBool(root, "enable_custom_font", cfg.enable_custom_font);
    ReadBool(root, "enable_text_settings", cfg.enable_text_settings);
    ReadBool(root, "enable_bundle_redirection", cfg.enable_bundle_redirection);

    ReadBool(root, "dump_missing_strings", cfg.dump_missing_strings);
    ReadBool(root, "allow_legacy_font_bundles", cfg.allow_legacy_font_bundles);
    ReadString(root, "log_level", cfg.log_level);
    cfg.log_level = NormalizeLogLevel(cfg.log_level);

    yyjson_doc_free(doc);
    outCfg = std::move(cfg);
    return true;
}

std::string SerializeJson(const RuntimeConfig& cfg) {
    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    if (!doc) return "{}";

    yyjson_mut_val* root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);

    const int32_t clampedFps = std::clamp(cfg.target_fps, kMinFps, kMaxFps);
    const std::string normLevel = NormalizeLogLevel(cfg.log_level);

    yyjson_mut_obj_add_bool(doc, root, "fps_unlock", cfg.fps_unlock);
    yyjson_mut_obj_add_int(doc, root, "target_fps", clampedFps);
    yyjson_mut_obj_add_bool(doc, root, "enable_master_translation", cfg.enable_master_translation);
    yyjson_mut_obj_add_bool(doc, root, "enable_ui_translation", cfg.enable_ui_translation);
    yyjson_mut_obj_add_bool(doc, root, "enable_story_translation", cfg.enable_story_translation);
    yyjson_mut_obj_add_bool(doc, root, "enable_story_bundle_swap", cfg.enable_story_bundle_swap);
    yyjson_mut_obj_add_bool(doc, root, "enable_texture_replacement", cfg.enable_texture_replacement);
    yyjson_mut_obj_add_bool(doc, root, "enable_custom_font", cfg.enable_custom_font);
    yyjson_mut_obj_add_bool(doc, root, "enable_text_settings", cfg.enable_text_settings);
    yyjson_mut_obj_add_bool(doc, root, "enable_bundle_redirection", cfg.enable_bundle_redirection);
    yyjson_mut_obj_add_bool(doc, root, "dump_missing_strings", cfg.dump_missing_strings);
    yyjson_mut_obj_add_bool(doc, root, "allow_legacy_font_bundles", cfg.allow_legacy_font_bundles);
    yyjson_mut_obj_add_strn(doc, root, "log_level", normLevel.data(), normLevel.size());

    size_t len = 0;
    char* json = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY_TWO_SPACES | YYJSON_WRITE_NEWLINE_AT_END, &len);
    std::string out = json ? std::string(json, len) : "{}";
    if (json) std::free(json);
    yyjson_mut_doc_free(doc);
    return out;
}

bool Load() {
    std::string path = GetModDirectory() + "/config.json";
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        Save();
        return false;
    }

    std::ostringstream ss;
    ss << file.rdbuf();
    RuntimeConfig parsed;
    std::string err;
    if (!ParseJson(ss.str(), parsed, &err)) {
        log::Warn("[Config] Failed to parse '%s': %s. Using defaults.", path.c_str(), err.c_str());
        SetCurrent(RuntimeConfig{});
        return false;
    }

    SetCurrent(parsed);
    log::Info("[Config] Loaded '%s' (fps_unlock=%d, target_fps=%d, log_level=%s, dump_missing=%d, allow_legacy_fonts=%d)",
              path.c_str(), parsed.fps_unlock ? 1 : 0, parsed.target_fps,
              parsed.log_level.c_str(), parsed.dump_missing_strings ? 1 : 0,
              parsed.allow_legacy_font_bundles ? 1 : 0);
    return true;
}

bool Save() {
    std::string dir = GetModDirectory();
    EnsureDirectory(dir);
    std::string path = dir + "/config.json";

    std::string text;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_current.target_fps = std::clamp(g_current.target_fps, kMinFps, kMaxFps);
        g_current.log_level = NormalizeLogLevel(g_current.log_level);
        text = SerializeJson(g_current);
    }

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        log::Warn("[Config] Failed to write '%s'.", path.c_str());
        return false;
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    return file.good();
}

}  // namespace eris::config
