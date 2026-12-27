#pragma once
#include "platform.h"
#include <atomic>
#include <string>

struct ModConfig {
    std::atomic<bool> fps_unlock{true};
    std::atomic<int> target_fps{60}; // Max 60 FPS (menus/stories only)
    std::atomic<bool> vsync{false};
    std::atomic<bool> enable_ui_translation{true};
    std::atomic<bool> enable_master_translation{true};
    std::atomic<bool> enable_story_translation{true};
    std::atomic<bool> enable_texture_replacement{true};
    std::atomic<bool> enable_custom_font{true};
    std::atomic<bool> enable_text_settings{true};
    std::atomic<bool> auto_shrink_single_line{true};
    std::atomic<int> global_font_scale_pct{100};
    std::atomic<bool> enable_bundle_redirection{true};
    std::atomic<bool> dump_missing_strings{false};
    std::atomic<bool> dump_textures{false};
    std::atomic<bool> enable_translation_debug{false};
    std::atomic<bool> allow_window_resize{true};
    std::atomic<bool> lock_aspect_ratio{true};
    std::atomic<bool> enable_corner_gesture{false};
    std::atomic<bool> show_floating_badge{true};
    std::atomic<int> menu_hotkey{0x70}; // VK_F1
};

namespace Config {
    extern ModConfig Current;
    inline ModConfig& Get() { return Current; }
    std::string GetModDirectory();
    std::string GetDumpsDirectory();
    void SetModDirectory(const std::string& path);
    bool Load();
    bool Save();
    void FlushPendingLogs();
}
