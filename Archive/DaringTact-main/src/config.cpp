#include "config.h"
#include <fstream>
#include <sstream>
#include <iostream>
#include <algorithm>
#include <filesystem>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif

namespace Config {
    ModConfig Current;
    static std::string g_modDir;
    static std::string g_dumpsDir;

    void SetModDirectory(const std::string& path) {
        g_modDir = path;
    }

    std::string GetModDirectory() {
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

    static std::string ExtractValue(const std::string& content, const std::string& key) {
        size_t pos = content.find("\"" + key + "\"");
        if (pos == std::string::npos) return "";

        size_t colon = content.find(':', pos);
        if (colon == std::string::npos) return "";

        size_t start = content.find_first_not_of(" \t\r\n", colon + 1);
        if (start == std::string::npos) return "";

        size_t end;
        if (content[start] == '"') {
            start++;
            end = content.find('"', start);
        } else {
            end = content.find_first_of(",}\r\n", start);
        }

        if (end == std::string::npos) return "";
        return content.substr(start, end - start);
    }

    bool Load() {
#ifdef _WIN32
        std::string configPath = GetModDirectory() + "\\config.json";
#else
        std::string configPath = GetModDirectory() + "/config.json";
#endif
        std::ifstream file(configPath);
        if (!file.is_open()) {
#ifdef _WIN32
            char path[MAX_PATH];
            GetModuleFileNameA(nullptr, path, MAX_PATH);
            std::string s(path);
            size_t lastSlash = s.find_last_of("\\/");
            std::string rootDir = (lastSlash != std::string::npos) ? s.substr(0, lastSlash) : ".";
            std::string legacyPath = rootDir + "\\config.json";

            file.open(legacyPath);
            if (!file.is_open()) {
                Save();
                return false;
            }
#else
            Save();
            return false;
#endif
        }

        std::stringstream ss;
        ss << file.rdbuf();
        std::string content = ss.str();

        std::string v;
        v = ExtractValue(content, "fps_unlock");
        if (!v.empty()) Current.fps_unlock = (v == "true" || v == "1");

        v = ExtractValue(content, "target_fps");
        if (!v.empty()) {
            try {
                Current.target_fps = std::clamp(std::stoi(v), 30, 60);
            } catch (...) {
                Current.target_fps = 60;
            }
        } else {
            Current.target_fps = 60;
        }

        v = ExtractValue(content, "vsync");
        if (!v.empty()) Current.vsync = (v == "true" || v == "1");

        v = ExtractValue(content, "enable_ui_translation");
        if (!v.empty()) Current.enable_ui_translation = (v == "true" || v == "1");

        v = ExtractValue(content, "enable_master_translation");
        if (!v.empty()) Current.enable_master_translation = (v == "true" || v == "1");

        v = ExtractValue(content, "enable_story_translation");
        if (!v.empty()) Current.enable_story_translation = (v == "true" || v == "1");

        v = ExtractValue(content, "enable_texture_replacement");
        if (!v.empty()) Current.enable_texture_replacement = (v == "true" || v == "1");

        v = ExtractValue(content, "enable_custom_font");
        if (!v.empty()) Current.enable_custom_font = (v == "true" || v == "1");

        v = ExtractValue(content, "enable_text_settings");
        if (!v.empty()) Current.enable_text_settings = (v == "true" || v == "1");

        v = ExtractValue(content, "enable_bundle_redirection");
        if (!v.empty()) Current.enable_bundle_redirection = (v == "true" || v == "1");

        v = ExtractValue(content, "dump_missing_strings");
        if (!v.empty()) Current.dump_missing_strings = (v == "true" || v == "1");

        v = ExtractValue(content, "dump_textures");
        if (!v.empty()) Current.dump_textures = (v == "true" || v == "1");

        v = ExtractValue(content, "allow_window_resize");
        if (!v.empty()) Current.allow_window_resize = (v == "true" || v == "1");

        v = ExtractValue(content, "lock_aspect_ratio");
        if (!v.empty()) Current.lock_aspect_ratio = (v == "true" || v == "1");

        v = ExtractValue(content, "menu_hotkey");
        if (!v.empty()) Current.menu_hotkey = std::stoi(v);

        return true;
    }

    bool Save() {
        Current.target_fps = std::clamp(Current.target_fps, 30, 60);
#ifdef _WIN32
        std::string configPath = GetModDirectory() + "\\config.json";
#else
        std::string configPath = GetModDirectory() + "/config.json";
#endif
        
        std::error_code ec;
        std::filesystem::create_directories(GetModDirectory(), ec);

        std::ofstream file(configPath);
        if (!file.is_open()) return false;

        file << "{\n";
        file << "  \"fps_unlock\": " << (Current.fps_unlock ? "true" : "false") << ",\n";
        file << "  \"target_fps\": " << Current.target_fps << ",\n";
        file << "  \"vsync\": " << (Current.vsync ? "true" : "false") << ",\n";
        file << "  \"enable_ui_translation\": " << (Current.enable_ui_translation ? "true" : "false") << ",\n";
        file << "  \"enable_master_translation\": " << (Current.enable_master_translation ? "true" : "false") << ",\n";
        file << "  \"enable_story_translation\": " << (Current.enable_story_translation ? "true" : "false") << ",\n";
        file << "  \"enable_texture_replacement\": " << (Current.enable_texture_replacement ? "true" : "false") << ",\n";
        file << "  \"enable_custom_font\": " << (Current.enable_custom_font ? "true" : "false") << ",\n";
        file << "  \"enable_text_settings\": " << (Current.enable_text_settings ? "true" : "false") << ",\n";
        file << "  \"enable_bundle_redirection\": " << (Current.enable_bundle_redirection ? "true" : "false") << ",\n";
        file << "  \"dump_missing_strings\": " << (Current.dump_missing_strings ? "true" : "false") << ",\n";
        file << "  \"dump_textures\": " << (Current.dump_textures ? "true" : "false") << ",\n";
        file << "  \"allow_window_resize\": " << (Current.allow_window_resize ? "true" : "false") << ",\n";
        file << "  \"lock_aspect_ratio\": " << (Current.lock_aspect_ratio ? "true" : "false") << ",\n";
        file << "  \"menu_hotkey\": " << Current.menu_hotkey << "\n";
        file << "}\n";

        return true;
    }
}
