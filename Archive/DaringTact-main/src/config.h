#pragma once
#include "platform.h"
#include <string>

struct ModConfig {
    bool fps_unlock = true;
    int target_fps = 60; // Max 60 FPS (menus/stories only)
    bool vsync = false;
    bool enable_ui_translation = true;
    bool enable_master_translation = true;
    bool enable_story_translation = true;
    bool enable_texture_replacement = true;
    bool enable_custom_font = true;
    bool enable_text_settings = true;
    bool enable_bundle_redirection = true;
    bool dump_missing_strings = true;
    bool dump_textures = false;
    bool allow_window_resize = true;
    bool lock_aspect_ratio = true;
    int menu_hotkey = 0x70; // VK_F1
};

namespace Config {
    extern ModConfig Current;
    std::string GetModDirectory();
    std::string GetDumpsDirectory();
    void SetModDirectory(const std::string& path);
    bool Load();
    bool Save();
}
