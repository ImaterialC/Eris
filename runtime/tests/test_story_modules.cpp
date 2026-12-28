#include "modules/registry.h"
#include "hooks/bundle_hook.h"
#include "il2cpp/il2cpp_api.h"

#include <cassert>
#include <string>

using namespace eris;
using namespace eris::modules;

namespace {
void CopiedLists() {
    using namespace il2cpp;
    using hooks::bundle::StoryLoad;
    static Il2CppObject* recorded[2]{};
    static int count = 0;
    api::il2cpp_gchandle_new_weakref = [](Il2CppObject* obj, bool) -> uintptr_t {
        assert(count < 2);
        recorded[count++] = obj;
        return count;
    };
    api::il2cpp_gchandle_get_target = [](uintptr_t h) { return recorded[h-1]; };
    api::il2cpp_gchandle_free = [](uintptr_t) {};
    int manager{}, inner{}, outer{}, other{};
    {
        StoryLoad load(&manager,11,false);
        {
            StoryLoad immediate(&manager,11,true);
            immediate.Parsed("digest");
            immediate.Finish(&inner);
        }
        load.Finish(&outer);
    }
    assert(count == 2 && static_cast<void*>(recorded[0]) == &inner &&
           static_cast<void*>(recorded[1]) == &outer);
    for (bool ambiguous : {false,true}) {
        StoryLoad load(&manager,11,false);
        {
            StoryLoad immediate(&manager,11,true);
            immediate.Parsed("conflict");
            if (ambiguous) immediate.Parsed("second");
            immediate.Finish(ambiguous ? &other : &inner);
        }
        load.Finish(&other);
    }
    assert(count == 2);
}
}

int main() {
    CopiedLists();
    // Synchronous continuation re-entry classification for StoryAuto.
    assert(ClassifyPrintReentry(false, false, false, 0, 0) == PrintReentry::Rotate);
    assert(ClassifyPrintReentry(true, true, false, 0, 1) == PrintReentry::PassThrough);
    assert(ClassifyPrintReentry(true, false, true, 0, 1) == PrintReentry::PassThrough);
    // After OnCompleteTypewrite (completions > 0), re-entered setPrintText is a new chunk.
    assert(ClassifyPrintReentry(true, true, false, 1, 1) == PrintReentry::Rotate);
    assert(ClassifyPrintReentry(true, false, true, 1, 1) == PrintReentry::Rotate);
    assert(ClassifyPrintReentry(false, true, false, 0, 1) == PrintReentry::Rotate);
    // Depth cap forces native fallback even on same-chunk or continuation re-entry.
    assert(ClassifyPrintReentry(true, true, false, 1, 16, 16) == PrintReentry::Fallback);
    assert(ClassifyPrintReentry(true, true, false, 0, 16, 16) == PrintReentry::Fallback);

    assert(VisibleGraphemes(u8"[b]Cafe\u0301[/b]\r\n") == 4);
    assert(VisibleGraphemes("[ff88AB]Ayo, [rub:abc]kita[/rub]![-]") == 10);
    assert(VisibleGraphemes(u8"\U0001f469\u200d\U0001f4bb\U0001f1ee\U0001f1e9") == 2);
    Registry registry;
    config::RuntimeConfig cfg;
    assert(registry.Install({true,true},cfg) && !registry.Install({},cfg));
    assert(registry.Status(StoryId) == Health::Disabled && registry.Status("other") == Health::Uninstalled);
    auto& story = registry.Story();
    assert(!story.OnPrintReady(1,true));
    cfg.story.enabled = true;
    cfg.story_valid = false;
    registry.ApplyConfig(cfg);
    assert(registry.Status(StoryId) == Health::Invalid);
    cfg.story_valid = true;
    Registry unavailable, partial;
    unavailable.Install({true,false},cfg);
    partial.Install({false,true},cfg);
    assert(unavailable.Status(StoryId) == Health::Unavailable && !unavailable.Story().Active().reveal);
    assert(partial.Status(StoryId) == Health::Degraded && partial.Story().Active().timer);
    registry.ApplyConfig(cfg);
    assert(registry.Status(StoryId) == Health::Ready);

    uint64_t token = 1;
    auto page = [&](std::string_view text, bool expected = false, bool playing = false) {
        assert(story.OnPrintReady(++token,true));
        assert(!story.OnPrintReady(token,true));
        story.OnPageRevealed({token,1,0,true,false,expected,playing},text);
    };
    auto tick = [&](int ms, bool playing = false, bool blocked = false, bool automatic = true) {
        return story.OnTick({token,ms+2,ms,automatic,blocked,false,playing});
    };
    std::string line(50,'x');
    page(line);
    cfg.story.auto_ms_per_char = 60;
    registry.ApplyConfig(cfg);
    assert(!tick(2449) && tick(2450) && !tick(2451));
    page(line);
    assert(!tick(3449) && tick(3450));
    page("");
    assert(!tick(999) && !story.OnTick({token,1,1000,true,false,false,false}) && tick(1001));

    cfg.story.auto_min_wait_ms = 200;
    cfg.story.auto_base_wait_ms = 0;
    cfg.story.auto_voice_timeout_ms = 5000;
    registry.ApplyConfig(cfg);
    page("",true);
    assert(!tick(999) && tick(1000));  // expected, missing
    page("",true);
    assert(!tick(500) && !tick(900,true));
    story.OnVoiceEnd(token-1,920);
    assert(!tick(2000,true));
    story.OnVoiceEnd(token,4000);
    assert(!tick(4299) && tick(4300));
    page("",true,true);
    story.OnVoiceEnd(token-1,100);
    assert(!tick(1000) && !tick(1299) && tick(1300));  // polling fallback
    page("",true,true);
    story.OnVoiceEnd(token,100);
    assert(!tick(4999,true) && tick(5000,true));
    page(std::string(300,'x'),true,true);
    assert(!tick(5000,true) && !tick(11999,true) && tick(12000,true));
    page("");
    assert(!tick(100) && !tick(150,false,true) && !tick(8000) && !tick(8099) && tick(8100));
    page("");
    assert(!tick(150,false,false,false) && !tick(9000) && !tick(9199) && tick(9200));
    page("");
    registry.Reset();  // manual advance, skip, choice or exit
    assert(!tick(30000));
    page("");
    cfg.story.enabled = false;
    registry.ApplyConfig(cfg);
    assert(!tick(30000));
}
