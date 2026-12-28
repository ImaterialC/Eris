#pragma once

namespace eris::modules {
inline constexpr char StoryId[] = "mod_story_instant_auto";

struct StoryConfig {
    bool enabled = false;
    bool instant_text_reveal = true;
    int auto_base_wait_ms = 450;
    int auto_ms_per_char = 40;
    int auto_min_wait_ms = 1000;
    int auto_max_wait_ms = 12000;
    int auto_post_voice_pad_ms = 300;
    int auto_voice_timeout_ms = 60000;
};

struct Timing {
    const char* key;
    int StoryConfig::*field;
    int min, max;
};

// RuntimeConfigStore.kt uses the same inclusive limits.
inline constexpr Timing Timings[] = {
    {"auto_base_wait_ms", &StoryConfig::auto_base_wait_ms, 0, 5000},
    {"auto_ms_per_char", &StoryConfig::auto_ms_per_char, 10, 200},
    {"auto_min_wait_ms", &StoryConfig::auto_min_wait_ms, 200, 10000},
    {"auto_max_wait_ms", &StoryConfig::auto_max_wait_ms, 1000, 60000},
    {"auto_post_voice_pad_ms", &StoryConfig::auto_post_voice_pad_ms, 0, 5000},
    {"auto_voice_timeout_ms", &StoryConfig::auto_voice_timeout_ms, 5000, 180000},
};

inline bool Valid(const StoryConfig& cfg) {
    for (auto t : Timings)
        if (cfg.*t.field < t.min || cfg.*t.field > t.max) return false;
    return cfg.auto_min_wait_ms <= cfg.auto_max_wait_ms;
}
}  // namespace eris::modules
