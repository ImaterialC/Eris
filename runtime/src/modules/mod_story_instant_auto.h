#pragma once

#include "modules/story_config.h"
#include <cstdint>
#include <string_view>

namespace eris::modules {

struct Capabilities {
    bool reveal = false;
    bool timer = false;
};

enum class Health { Uninstalled, Disabled, Invalid, Unavailable, Degraded, Ready };

struct Tick {
    uint64_t page;
    int frame;
    int64_t now_ms;
    bool automatic;
    bool blocked;
    bool expect_voice;
    bool playing;
};

enum class PrintReentry { Rotate, PassThrough, Fallback };

constexpr PrintReentry ClassifyPrintReentry(bool same_target, bool printing, bool finishing,
                                            unsigned completions, unsigned depth,
                                            unsigned max_depth = 16) {
    if (depth >= max_depth) return PrintReentry::Fallback;
    if (same_target && (printing || finishing) && completions == 0)
        return PrintReentry::PassThrough;
    return PrintReentry::Rotate;
}

size_t VisibleGraphemes(std::string_view dialogue);

class StoryInstantAuto {
public:
    static constexpr std::string_view id = StoryId;
    void ApplyConfig(StoryConfig config, bool valid, Capabilities available);
    Health Status() const { return health_; }
    Capabilities Active() const { return active_; }
    bool OnPrintReady(uint64_t page, bool writing);
    void OnPageRevealed(const Tick& tick, std::string_view text);
    void OnVoiceEnd(uint64_t page, int64_t now_ms);
    bool OnTick(const Tick& tick);
    void Reset();

private:
    void Arm(const Tick& tick);
    Health health_ = Health::Uninstalled;
    Capabilities active_;
    StoryConfig next_, config_;
    uint64_t page_ = 0;
    int read_ms_ = 0;
    int start_frame_ = 0;
    int64_t last_ms_ = 0, elapsed_ = 0, ended_at_ = -1;
    bool armed_ = false, blocked_ = false, heard_ = false, expected_ = false;
};
}  // namespace eris::modules
