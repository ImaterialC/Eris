#pragma once

#include <cstdint>
#include <string>

namespace eris::config {

struct RuntimeConfig {
    bool fps_unlock = true;
    int32_t target_fps = 60;

    bool enable_master_translation = true;
    bool enable_ui_translation = true;
    bool enable_story_translation = true;
    bool enable_story_bundle_swap = false;
    bool enable_texture_replacement = true;
    bool enable_custom_font = true;
    bool enable_text_settings = true;
    bool enable_bundle_redirection = true;

    bool dump_missing_strings = false;
    bool allow_legacy_font_bundles = false;
    std::string log_level = "info";
};

// Returns mutable active config (thread-safe snapshot helpers provided below).
RuntimeConfig& Current();
RuntimeConfig Snapshot();
void SetCurrent(const RuntimeConfig& cfg);

// Configures explicit paths (e.g., from ErisBootstrap / eris_configure_paths).
// Must be called before ResolveModDirectory() locks the active directory.
void SetPreferredPaths(const std::string& primaryDir, const std::string& fallbackDir);

// Resolves and caches the Eris runtime data directory:
// 1. Explicitly injected primary/fallback paths (Path 1/2 ErisBootstrap)
// 2. /sdcard/Android/media/jp.co.cygames.princessconnectredive/Eris
// 3. /sdcard/Android/data/jp.co.cygames.princessconnectredive/files/Eris
// 4. /data/data/jp.co.cygames.princessconnectredive/files/Eris
std::string ResolveModDirectory();
std::string GetModDirectory();
std::string GetTranslationsDirectory();
std::string GetDumpsDirectory();

// Helper for host unit tests or explicit overrides.
void ResetForTesting(const std::string& modDir = "");

// Loads/saves <modDir>/config.json using yyjson.
// If config.json does not exist, writes defaults and returns false.
bool Load();
bool Save();

// Pure helpers exposed for unit testing.
bool ParseJson(const std::string& jsonText, RuntimeConfig& outCfg, std::string* outError = nullptr);
std::string SerializeJson(const RuntimeConfig& cfg);

}  // namespace eris::config
