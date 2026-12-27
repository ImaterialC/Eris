#include "config.h"
#include "json_utils.h"
#include "logger.h"
#include <fstream>
#include <sstream>
#include <iostream>
#include <algorithm>
#include <filesystem>
#include <mutex>
#include <cstdio>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif

namespace Config {
    ModConfig Current;
    static std::recursive_mutex g_configMutex;
    static std::string g_modDir;
    static std::string g_dumpsDir;
    static std::vector<std::string> g_pendingLogs;

    static void RecordConfigWarning(const std::string& msg) {
        g_pendingLogs.push_back(msg);
        Log("%s", msg.c_str());
    }

    void FlushPendingLogs() {
        std::vector<std::string> pending;
        {
            std::lock_guard<std::recursive_mutex> lock(g_configMutex);
            pending.swap(g_pendingLogs);
        }
        for (const auto& msg : pending) {
            Log("%s", msg.c_str());
        }
    }

    void SetModDirectory(const std::string& path) {
        std::lock_guard<std::recursive_mutex> lock(g_configMutex);
        g_modDir = path;
        g_dumpsDir.clear();
    }

    std::string GetModDirectory() {
        std::lock_guard<std::recursive_mutex> lock(g_configMutex);
        if (!g_modDir.empty()) return g_modDir;

#ifdef _WIN32
        char path[MAX_PATH];
        GetModuleFileNameA(nullptr, path, MAX_PATH);
        std::string s(path);
        size_t lastSlash = s.find_last_of("\\/");
        std::string rootDir = (lastSlash != std::string::npos) ? s.substr(0, lastSlash) : ".";
        g_modDir = rootDir + "\\DaringTact";
#else
        const char* mediaPaths[] = {
            "/sdcard/Android/media/jp.co.cygames.princessconnectredive/DaringTact",
            "/storage/emulated/0/Android/media/jp.co.cygames.princessconnectredive/DaringTact"
        };
        // 1. If media dir already exists, use it
        for (const char* p : mediaPaths) {
            struct stat st;
            if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
                g_modDir = p;
                return g_modDir;
            }
        }
        // 2. Try to create media dir (accessible without root/adb on Android)
        for (const char* p : mediaPaths) {
            std::error_code ec;
            std::filesystem::create_directories(p, ec);
            struct stat st;
            if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
                g_modDir = p;
                return g_modDir;
            }
        }
        // 3. Fallback: check existing mod directories
        const char* fallbackPaths[] = {
            "/sdcard/Android/data/jp.co.cygames.princessconnectredive/files/DaringTact",
            "/storage/emulated/0/Android/data/jp.co.cygames.princessconnectredive/files/DaringTact",
            "/data/data/jp.co.cygames.princessconnectredive/files/DaringTact",
            "/data/user/0/jp.co.cygames.princessconnectredive/files/DaringTact"
        };
        for (const char* p : fallbackPaths) {
            struct stat st;
            if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
                g_modDir = p;
                return g_modDir;
            }
        }
        // 4. Final fallback: create in /data/data/.../files/DaringTact
        struct stat stFiles;
        if (stat("/data/data/jp.co.cygames.princessconnectredive/files", &stFiles) == 0 && S_ISDIR(stFiles.st_mode)) {
            g_modDir = "/data/data/jp.co.cygames.princessconnectredive/files/DaringTact";
        } else {
            g_modDir = fallbackPaths[2];
        }
        std::error_code ec;
        std::filesystem::create_directories(g_modDir, ec);
#endif
        return g_modDir;
    }

    std::string GetDumpsDirectory() {
        std::lock_guard<std::recursive_mutex> lock(g_configMutex);
        if (!g_dumpsDir.empty()) return g_dumpsDir;

        std::string modDir = GetModDirectory();

#ifdef _WIN32
        const char* candidates[] = { "\\Dumps", "\\dumps", "\\Dump", "\\dump" };
        for (const char* c : candidates) {
            std::string candidatePath = modDir + c;
            DWORD attr = GetFileAttributesA(candidatePath.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
                g_dumpsDir = candidatePath;
                return g_dumpsDir;
            }
        }
        g_dumpsDir = modDir + "\\Dumps";
#else
        const char* candidates[] = { "/Dumps", "/dumps", "/Dump", "/dump" };
        for (const char* c : candidates) {
            std::string candidatePath = modDir + c;
            struct stat st;
            if (stat(candidatePath.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                g_dumpsDir = candidatePath;
                return g_dumpsDir;
            }
        }
        g_dumpsDir = modDir + "/Dumps";
        std::error_code ec;
        std::filesystem::create_directories(g_dumpsDir, ec);
#endif
        return g_dumpsDir;
    }

    bool Load() {
        std::lock_guard<std::recursive_mutex> lock(g_configMutex);
#ifdef _WIN32
        std::string configPath = GetModDirectory() + "\\config.json";
#else
        std::string configPath = GetModDirectory() + "/config.json";
#endif
        std::string content;
        std::string err;
        JsonUtils::LoadStatus st = JsonUtils::LoadValidatedJsonFile(configPath, content, &err, '{');
        if (st == JsonUtils::LoadStatus::Invalid) {
            RecordConfigWarning("[JsonLinter] Rejected malformed JSON '" + configPath + "': " + err + " -> regenerating defaults.");
            Save();
            return false;
        }
        if (st == JsonUtils::LoadStatus::NotFound) {
#ifdef _WIN32
            char path[MAX_PATH];
            GetModuleFileNameA(nullptr, path, MAX_PATH);
            std::string s(path);
            size_t lastSlash = s.find_last_of("\\/");
            std::string rootDir = (lastSlash != std::string::npos) ? s.substr(0, lastSlash) : ".";
            std::string legacyPath = rootDir + "\\config.json";

            st = JsonUtils::LoadValidatedJsonFile(legacyPath, content, &err, '{');
            if (st == JsonUtils::LoadStatus::Invalid) {
                RecordConfigWarning("[JsonLinter] Rejected malformed JSON '" + legacyPath + "': " + err + " -> regenerating defaults.");
                Save();
                return false;
            }
            if (st != JsonUtils::LoadStatus::Ok) {
                Save();
                return false;
            }
#else
            Save();
            return false;
#endif
        }

        std::string v;
        v = JsonUtils::ExtractRawField(content, "fps_unlock");
        if (!v.empty()) Current.fps_unlock = (v == "true" || v == "1");

        v = JsonUtils::ExtractRawField(content, "target_fps");
        if (!v.empty()) {
            try {
                Current.target_fps = std::clamp(std::stoi(v), 30, 120);
            } catch (...) {
                Current.target_fps = 60;
            }
        } else {
            Current.target_fps = 60;
        }

        v = JsonUtils::ExtractRawField(content, "vsync");
        if (!v.empty()) Current.vsync = (v == "true" || v == "1");

        v = JsonUtils::ExtractRawField(content, "enable_ui_translation");
        if (!v.empty()) Current.enable_ui_translation = (v == "true" || v == "1");

        v = JsonUtils::ExtractRawField(content, "enable_master_translation");
        if (!v.empty()) Current.enable_master_translation = (v == "true" || v == "1");

        v = JsonUtils::ExtractRawField(content, "enable_story_translation");
        if (!v.empty()) Current.enable_story_translation = (v == "true" || v == "1");

        v = JsonUtils::ExtractRawField(content, "enable_texture_replacement");
        if (!v.empty()) Current.enable_texture_replacement = (v == "true" || v == "1");

        v = JsonUtils::ExtractRawField(content, "enable_custom_font");
        if (!v.empty()) Current.enable_custom_font = (v == "true" || v == "1");

        v = JsonUtils::ExtractRawField(content, "enable_text_settings");
        if (!v.empty()) Current.enable_text_settings = (v == "true" || v == "1");

        v = JsonUtils::ExtractRawField(content, "auto_shrink_single_line");
        if (!v.empty()) Current.auto_shrink_single_line = (v == "true" || v == "1");

        v = JsonUtils::ExtractRawField(content, "global_font_scale_pct");
        if (!v.empty()) {
            try {
                Current.global_font_scale_pct = std::clamp(std::stoi(v), 60, 150);
            } catch (...) {
                Current.global_font_scale_pct = 100;
            }
        }

        v = JsonUtils::ExtractRawField(content, "enable_bundle_redirection");
        if (!v.empty()) Current.enable_bundle_redirection = (v == "true" || v == "1");

        v = JsonUtils::ExtractRawField(content, "dump_missing_strings");
        if (!v.empty()) Current.dump_missing_strings = (v == "true" || v == "1");

        v = JsonUtils::ExtractRawField(content, "dump_textures");
        if (!v.empty()) Current.dump_textures = (v == "true" || v == "1");

        v = JsonUtils::ExtractRawField(content, "enable_translation_debug");
        if (!v.empty()) Current.enable_translation_debug = (v == "true" || v == "1");

        v = JsonUtils::ExtractRawField(content, "allow_window_resize");
        if (!v.empty()) Current.allow_window_resize = (v == "true" || v == "1");

        v = JsonUtils::ExtractRawField(content, "lock_aspect_ratio");
        if (!v.empty()) Current.lock_aspect_ratio = (v == "true" || v == "1");

        v = JsonUtils::ExtractRawField(content, "enable_corner_gesture");
        if (!v.empty()) Current.enable_corner_gesture = (v == "true" || v == "1");
        else Current.enable_corner_gesture = false;

        v = JsonUtils::ExtractRawField(content, "show_floating_badge");
        if (!v.empty()) Current.show_floating_badge = (v == "true" || v == "1");
        else Current.show_floating_badge = true;

        v = JsonUtils::ExtractRawField(content, "menu_hotkey");
        if (!v.empty()) {
            try {
                int hk = std::stoi(v);
                Current.menu_hotkey = (hk > 0 && hk < 256) ? hk : 0x70;
            } catch (...) {
                Current.menu_hotkey = 0x70;
            }
        }

        return true;
    }

    bool Save() {
        std::lock_guard<std::recursive_mutex> lock(g_configMutex);
        Current.target_fps = std::clamp(Current.target_fps.load(), 30, 120);
        Current.global_font_scale_pct = std::clamp(Current.global_font_scale_pct.load(), 60, 150);
#ifdef _WIN32
        std::string configPath = GetModDirectory() + "\\config.json";
        std::string tempPath = configPath + ".tmp";
#else
        std::string configPath = GetModDirectory() + "/config.json";
        std::string tempPath = configPath + ".tmp";
#endif

        std::error_code ec;
        std::filesystem::create_directories(GetModDirectory(), ec);

        {
            std::ofstream file(tempPath);
            if (!file.is_open()) return false;

            file << "{\n";
            file << "  \"fps_unlock\": " << (Current.fps_unlock.load() ? "true" : "false") << ",\n";
            file << "  \"target_fps\": " << Current.target_fps.load() << ",\n";
            file << "  \"vsync\": " << (Current.vsync.load() ? "true" : "false") << ",\n";
            file << "  \"enable_ui_translation\": " << (Current.enable_ui_translation.load() ? "true" : "false") << ",\n";
            file << "  \"enable_master_translation\": " << (Current.enable_master_translation.load() ? "true" : "false") << ",\n";
            file << "  \"enable_story_translation\": " << (Current.enable_story_translation.load() ? "true" : "false") << ",\n";
            file << "  \"enable_texture_replacement\": " << (Current.enable_texture_replacement.load() ? "true" : "false") << ",\n";
            file << "  \"enable_custom_font\": " << (Current.enable_custom_font.load() ? "true" : "false") << ",\n";
            file << "  \"enable_text_settings\": " << (Current.enable_text_settings.load() ? "true" : "false") << ",\n";
            file << "  \"auto_shrink_single_line\": " << (Current.auto_shrink_single_line.load() ? "true" : "false") << ",\n";
            file << "  \"global_font_scale_pct\": " << Current.global_font_scale_pct.load() << ",\n";
            file << "  \"enable_bundle_redirection\": " << (Current.enable_bundle_redirection.load() ? "true" : "false") << ",\n";
            file << "  \"dump_missing_strings\": " << (Current.dump_missing_strings.load() ? "true" : "false") << ",\n";
            file << "  \"dump_textures\": " << (Current.dump_textures.load() ? "true" : "false") << ",\n";
            file << "  \"enable_translation_debug\": " << (Current.enable_translation_debug.load() ? "true" : "false") << ",\n";
            file << "  \"allow_window_resize\": " << (Current.allow_window_resize.load() ? "true" : "false") << ",\n";
            file << "  \"lock_aspect_ratio\": " << (Current.lock_aspect_ratio.load() ? "true" : "false") << ",\n";
            file << "  \"enable_corner_gesture\": " << (Current.enable_corner_gesture.load() ? "true" : "false") << ",\n";
            file << "  \"show_floating_badge\": " << (Current.show_floating_badge.load() ? "true" : "false") << ",\n";
            file << "  \"menu_hotkey\": " << Current.menu_hotkey.load() << "\n";
            file << "}\n";
            file.flush();
            if (!file.good()) {
                std::filesystem::remove(tempPath, ec);
                return false;
            }
        }

        std::filesystem::rename(tempPath, configPath, ec);
        if (ec) {
            if (rename(tempPath.c_str(), configPath.c_str()) != 0) {
                std::filesystem::remove(tempPath, ec);
                return false;
            }
        }

        return true;
    }
}
