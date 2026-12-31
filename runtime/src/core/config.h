#pragma once

#include "modules/story_config.h"
#include "modules/mod_monster_detail.h"
#include "modules/mod_skill_detail.h"
#include <memory>
#include <vector>
#include <cstdint>
#include <string>

namespace eris::config {

struct TextureOverrides {
    std::vector<std::string> add, remove;
};

struct RuntimeConfig {
    bool fps_unlock = true;
    int32_t target_fps = 60;

    bool enable_master_translation = true;
    bool enable_ui_translation = true;
    bool enable_story_translation = true;
    bool enable_story_bundle_swap = true;
    bool enable_texture_replacement = true;
    bool enable_remote_textures = true;
    bool ui_regex = true, ui_regex_valid = true;
    bool unit_search_alias = true, unit_search_alias_valid = true;
    bool enable_custom_font = true;
    bool enable_text_settings = true;
    bool enable_bundle_redirection = true;

    bool dump_missing_strings = false;
    bool allow_legacy_font_bundles = false;
    std::string log_level = "info";

    modules::SkillConfig skill;
    bool skill_valid = true;
    modules::MonsterConfig monster;
    bool monster_valid = true;
    modules::StoryConfig story;
    bool story_valid = true;
    // Shared across frequent snapshots. Reopen only on save to merge owned keys.
    std::shared_ptr<const std::string> original_json;
    std::shared_ptr<const TextureOverrides> textureOverrides;
};

// Returns mutable active config (thread-safe snapshot helpers provided below).
RuntimeConfig& Current();
RuntimeConfig Snapshot();
void SetCurrent(const RuntimeConfig& cfg);

// Configures explicit paths (e.g., from ErisBootstrap / eris_configure_paths).
// Must be called before ResolveModDirectory() locks the active directory.
void SetPreferredPaths(const std::string& primaryDir, const std::string& fallbackDir);

// Cache the first usable injected directory or the platform default.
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
