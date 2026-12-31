#pragma once

#include "modules/story_config.h"
#include <cstdint>
#include <string_view>

namespace eris::modules {

struct Capabilities {
    bool reveal = false;
    bool timer = false;
    bool monster = false;
    bool skill = false;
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

enum BlockerBits : uint32_t {
    kBlockNone = 0,
    kBlockBacklog = 1u << 0,
    kBlockNotWaiting = 1u << 1,
    kBlockFeedBusy = 1u << 2,
};

// JP 330 libil2cpp.so polarity:
// - StoryManager.IsWaitTouchFeedPage() (0x048bb4a4) returns true iff !IsEnableFeedPage()
//   and current command is CommandNumber.TOUCH (10).
// - StoryManagerBase<T>.IsEnableFeedPage() (0x081c2948) returns true while busy/skippable
//   and false when ready to advance (StoryScene.updateAutoPlayStory @ 0x049b7a0c exits on true).
// - StoryMenu.get_IsOpen() (0x049b4c1c) is the non-blocking top-right menu drawer and is
//   not checked by StoryScene.updateAutoPlayStory().
constexpr uint32_t StoryBlockerMask(bool backlog, bool wait_touch_feed, bool enable_feed_busy) {
    uint32_t mask = kBlockNone;
    if (backlog) mask |= kBlockBacklog;
    if (!wait_touch_feed) mask |= kBlockNotWaiting;
    if (enable_feed_busy) mask |= kBlockFeedBusy;
    return mask;
}

struct RevealSummary {
    size_t chars = 0;
    int read_ms = 0;
};

struct TickTrace {
    bool advance = false;
    bool voice_changed = false;
    bool voice_playing = false;
    bool voice_timeout = false;
    int64_t elapsed_ms = 0;
    int read_ms = 0;
};

size_t VisibleGraphemes(std::string_view dialogue);

class StoryInstantAuto {
public:
    static constexpr std::string_view id = StoryId;
    void ApplyConfig(StoryConfig config, bool valid, Capabilities available);
    Health Status() const { return health_; }
    Capabilities Active() const { return active_; }
    bool OnPrintReady(uint64_t page, bool writing);
    RevealSummary OnPageRevealed(const Tick& tick, std::string_view text);
    void OnVoiceEnd(uint64_t page, int64_t now_ms);
    TickTrace Step(const Tick& tick);
    bool OnTick(const Tick& tick) { return Step(tick).advance; }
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
    bool last_playing_ = false, voice_timed_out_ = false;
};
}  // namespace eris::modules
