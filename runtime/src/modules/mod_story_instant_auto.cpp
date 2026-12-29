#include "modules/mod_story_instant_auto.h"
#include "core/text_utils.h"
#include "core/utf.h"

#include <algorithm>

namespace eris::modules {

size_t VisibleGraphemes(std::string_view dialogue) {
    // Latin dialogue (EN/ID), including decomposed accents and common emoji clusters.
    auto s = utf::Utf8ToUtf16(text::StripRubyAndTags(dialogue));
    size_t count = 0;
    bool join = false, regional = false;
    for (size_t i = 0; i < s.size(); ++i) {
        uint32_t c = s[i];
        if (c >= 0xd800 && c <= 0xdbff && i + 1 < s.size())
            c = 0x10000 + ((c - 0xd800) << 10) + (s[++i] - 0xdc00);
        if (c == 0x200d) { join = true; continue; }
        if (c < 0x20 || c == 0x200b || c == 0xfeff || (c >= 0x300 && c <= 0x36f) ||
            (c >= 0x1ab0 && c <= 0x1aff) || (c >= 0x1dc0 && c <= 0x1dff) ||
            (c >= 0x20d0 && c <= 0x20ff) || (c >= 0xfe00 && c <= 0xfe2f) ||
            (c >= 0x1f3fb && c <= 0x1f3ff) || (c >= 0xe0100 && c <= 0xe01ef)) continue;
        bool flag = c >= 0x1f1e6 && c <= 0x1f1ff;
        if (!join && !(regional && flag)) ++count;
        regional = flag && !regional;
        join = false;
    }
    return count;
}

void StoryInstantAuto::ApplyConfig(StoryConfig config, bool valid, Capabilities available) {
    next_ = config;
    active_ = {};
    if (!valid || !Valid(config)) health_ = Health::Invalid;
    else if (!config.enabled) health_ = Health::Disabled;
    else {
        active_ = {available.timer && available.reveal && config.instant_text_reveal, available.timer};
        health_ = !active_.reveal && !active_.timer ? Health::Unavailable
                : !active_.timer || active_.reveal != config.instant_text_reveal ? Health::Degraded
                : Health::Ready;
    }
    if (!active_.timer) Reset();
}

void StoryInstantAuto::Reset() {
    page_ = 0;
    read_ms_ = 0;
    start_frame_ = 0;
    last_ms_ = 0;
    elapsed_ = 0;
    ended_at_ = -1;
    armed_ = false;
    blocked_ = false;
    heard_ = false;
    expected_ = false;
    last_playing_ = false;
    voice_timed_out_ = false;
}

bool StoryInstantAuto::OnPrintReady(uint64_t page, bool writing) {
    if (!active_.timer || !page || page == page_) return false;
    Reset();
    config_ = next_;
    page_ = page;
    return active_.reveal && writing;
}

void StoryInstantAuto::Arm(const Tick& tick) {
    armed_ = tick.automatic;
    blocked_ = tick.blocked;
    last_ms_ = tick.now_ms;
    start_frame_ = tick.frame;
    elapsed_ = 0;
    ended_at_ = -1;
    expected_ = tick.expect_voice;
    heard_ = tick.playing;
    last_playing_ = tick.playing;
    voice_timed_out_ = false;
}

RevealSummary StoryInstantAuto::OnPageRevealed(const Tick& tick, std::string_view text) {
    if (!active_.timer || !page_ || tick.page != page_ || read_ms_) return {};
    const size_t chars = VisibleGraphemes(text);
    const auto count = std::min<size_t>(chars, config_.auto_max_wait_ms);
    read_ms_ = std::clamp(config_.auto_base_wait_ms + int(count) * config_.auto_ms_per_char,
                          config_.auto_min_wait_ms, config_.auto_max_wait_ms);
    Arm(tick);
    return {chars, read_ms_};
}

void StoryInstantAuto::OnVoiceEnd(uint64_t page, int64_t now_ms) {
    // Callback is advisory. A live playback sample overrides even a matching end.
    if (page_ == page && armed_ && heard_ && ended_at_ < 0 && !blocked_)
        ended_at_ = elapsed_ + std::max<int64_t>(0, now_ms - last_ms_);
}

TickTrace StoryInstantAuto::Step(const Tick& tick) {
    TickTrace trace{};
    if (!read_ms_ || tick.page != page_) return trace;
    if (!tick.automatic || !armed_) {
        Arm(tick);
        trace.elapsed_ms = elapsed_;
        trace.read_ms = read_ms_;
        return trace;
    }
    if (!blocked_ && !tick.blocked && tick.now_ms > last_ms_)
        elapsed_ += tick.now_ms - last_ms_;
    blocked_ = tick.blocked;
    last_ms_ = tick.now_ms;
    expected_ |= tick.expect_voice;
    if (tick.playing != last_playing_) {
        trace.voice_changed = true;
        trace.voice_playing = tick.playing;
        last_playing_ = tick.playing;
    }
    if (tick.playing) {
        heard_ = true;
        ended_at_ = -1;
    } else if (heard_ && ended_at_ < 0) {
        ended_at_ = elapsed_;
    }
    trace.elapsed_ms = elapsed_;
    trace.read_ms = read_ms_;
    const bool voice_waiting =
        tick.playing ||
        (expected_ && !heard_ && elapsed_ < 1000) ||
        (heard_ && elapsed_ - ended_at_ < config_.auto_post_voice_pad_ms);
    if (!blocked_ && voice_waiting && elapsed_ >= config_.auto_voice_timeout_ms && !voice_timed_out_) {
        voice_timed_out_ = true;
        trace.voice_timeout = true;
    }
    if (blocked_ || tick.frame == start_frame_ || elapsed_ < read_ms_) return trace;
    if (voice_waiting && elapsed_ < config_.auto_voice_timeout_ms) return trace;
    trace.advance = true;
    Reset();
    return trace;
}

}  // namespace eris::modules
