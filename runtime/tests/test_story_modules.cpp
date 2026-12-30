#include "modules/registry.h"
#include "hooks/bundle_hook.h"
#include "hooks/monster_probe.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/metadata_resolver.h"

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
void ClosedListHeaders() {
    using namespace il2cpp;
    using metadata::ReadListHeader;
    // The two classes intentionally disagree about field order. No open List exists.
    struct Rows { Il2CppObject obj; Il2CppArray* items; int32_t size; };
    struct Sizes { Il2CppObject obj; int32_t size; Il2CppArray* items; };
    struct Layout { size_t items, size; uint32_t bytes; };
    static Layout strings{offsetof(Rows, items), offsetof(Rows, size), sizeof(Rows)};
    static Layout integers{offsetof(Sizes, items), offsetof(Sizes, size), sizeof(Sizes)};
    api::il2cpp_class_get_field_from_name = [](Il2CppClass* c, const char* name) -> FieldInfo* {
        auto layout = static_cast<Layout*>(c);
        if (std::string_view(name) == "_items") return &layout->items;
        if (std::string_view(name) == "_size") return &layout->size;
        return nullptr;
    };
    api::il2cpp_field_get_offset = [](FieldInfo* f) { return *static_cast<size_t*>(f); };
    api::il2cpp_class_instance_size = [](Il2CppClass* c) { return static_cast<Layout*>(c)->bytes; };
    api::il2cpp_class_get_element_class = [](Il2CppClass* c) { return *static_cast<Il2CppClass**>(c); };

    Il2CppClass* str = &strings, *i32 = &integers;
    Il2CppArray lines{&str, nullptr, nullptr, 3}, heights{&i32, nullptr, nullptr, 1};
    Rows rows{{&strings, nullptr}, &lines, 2};
    Sizes sizes{{&integers, nullptr}, 1, &heights};
    void* items = nullptr;
    int32_t count = -1;
    const char* reason = nullptr;
    assert(ReadListHeader(&rows.obj, str, &items, &count) && items == &lines && count == 2);
    assert(ReadListHeader(&sizes.obj, i32, &items, &count) && items == &heights && count == 1);
    assert(!ReadListHeader(&rows.obj, i32, &items, &count, &reason));
    assert(reason && std::string_view(reason) == "element-mismatch" && items == &heights && count == 1);
    rows.size = 4;
    assert(!ReadListHeader(&rows.obj, str, &items, &count, &reason));
    assert(reason && std::string_view(reason) == "size-exceeds-capacity");
    rows.size = 0;
    assert(ReadListHeader(&rows.obj, str, &items, &count, &reason) && !reason && count == 0);

    Layout bad = strings;
    rows.obj.klass = &bad;
    bad.items = bad.bytes;
    assert(!ReadListHeader(&rows.obj, str, &items, &count, &reason));
    assert(reason && std::string_view(reason) == "invalid-items-offset");
    bad.items = strings.items + 1;
    assert(!ReadListHeader(&rows.obj, str, &items, &count, &reason));
    assert(reason && std::string_view(reason) == "invalid-items-offset");
    bad.items = bad.size = strings.items;
    assert(!ReadListHeader(&rows.obj, str, &items, &count, &reason));
    assert(reason && std::string_view(reason) == "overlapping-fields");
    api::il2cpp_class_get_field_from_name = nullptr;
    api::il2cpp_field_get_offset = nullptr;
    api::il2cpp_class_instance_size = nullptr;
    api::il2cpp_class_get_element_class = nullptr;
}

void MonsterProbeParameters() {
    using namespace il2cpp::api;
    constexpr auto opaque = Parameter::ReferenceClass();
    constexpr auto tag = Parameter::ReferenceClass("Elements.PartsEnemyTag.TagUnitInfo",
                                                    "Elements.PartsEnemyTag+TagUnitInfo");
    int type = 0x12;  // IL2CPP_TYPE_CLASS
    assert(!opaque.Matches(&type, "Rotated.Name"));  // No metadata exports yet.
    il2cpp_type_is_byref = [](const void*) { return false; };
    il2cpp_type_get_type = [](const void* t) { return *static_cast<const int*>(t); };
    il2cpp_class_from_type = [](const void* t) { return const_cast<void*>(t); };
    il2cpp_class_is_valuetype = [](void*) { return false; };
    assert(opaque.Matches(&type, "Rotated.Name"));
    assert(tag.Matches(&type, "Elements.PartsEnemyTag.TagUnitInfo"));
    assert(tag.Matches(&type, "Elements.PartsEnemyTag+TagUnitInfo"));
    assert(!tag.Matches(&type, "Other.TagUnitInfo"));
    assert(!Parameter("System.Int32").Matches(&type, "System.UInt32"));
    type = 0x0f;  // IL2CPP_TYPE_PTR
    assert(!opaque.Matches(&type, "Rotated.Name*"));
    type = 0x12;
    il2cpp_class_is_valuetype = [](void*) { return true; };
    assert(!opaque.Matches(&type, "Rotated.Name"));
    il2cpp_class_is_valuetype = [](void*) { return false; };
    il2cpp_type_is_byref = [](const void*) { return true; };
    assert(!opaque.Matches(&type, "Rotated.Name"));
    il2cpp_type_is_byref = nullptr;
    il2cpp_type_get_type = nullptr;
    il2cpp_class_from_type = nullptr;
    il2cpp_class_is_valuetype = nullptr;
}

void MonsterProbeHelpers() {
    using namespace hooks::monster;

    // 1. Empty / comment-only trace file -> wildcard mode (arbitrary bosses & shadows).
    auto wild = ProbeFilter::Parse("# empty filter\n   \n");
    assert(wild.wildcard);
    assert(wild.AllowsDialog(602501, 900001));
    assert(wild.AllowsDb(DbTable::UnitEnemyComment, 602501));
    assert(wild.AllowsDb(DbTable::EnemyCommentOverride, 105790401));
    assert(wild.AllowsDb(DbTable::SkillDescription, 1002002));

    // 2. Targeted filter syntax: bare unit IDs + unit=/enemy=/skill= keys.
    auto filtered = ProbeFilter::Parse(
        "# targeted trace\n301803\nunit=600201, enemy=105790401; skill=1002002\ninvalid=abc\n");
    assert(!filtered.wildcard);
    assert(filtered.unitCount == 2 && filtered.enemyCount == 1 && filtered.skillCount == 1);
    assert(filtered.AllowsDialog(301803, 0));
    assert(filtered.AllowsDialog(600201, 0));
    assert(filtered.AllowsDialog(999999, 105790401));
    assert(!filtered.AllowsDialog(999999, 888888));
    assert(filtered.AllowsDb(DbTable::SkillDescription, 1002002));
    assert(!filtered.AllowsDb(DbTable::SkillDescription, 1002003));
    assert(filtered.AllowsDb(DbTable::EnemyCommentOverride, 105790401));

    // 3. Per-unit (2) and total distinct unit (16) budget caps.
    OpenBudget budget;
    int openNum = 0;
    bool newlyTruncated = false;
    assert(budget.TryAcquire(602501, openNum, newlyTruncated) && openNum == 1 && !newlyTruncated);
    assert(budget.TryAcquire(602501, openNum, newlyTruncated) && openNum == 2 && !newlyTruncated);
    assert(!budget.TryAcquire(602501, openNum, newlyTruncated) && !newlyTruncated);
    for (int32_t u = 1; u < static_cast<int32_t>(OpenBudget::kMaxTrackedUnits); ++u) {
        assert(budget.TryAcquire(300000 + u, openNum, newlyTruncated) && openNum == 1);
    }
    assert(!budget.TryAcquire(399999, openNum, newlyTruncated) && newlyTruncated);
    assert(!budget.TryAcquire(399998, openNum, newlyTruncated) && !newlyTruncated);

    // 4. DB ring-buffer correlation + newest-wins deduplication.
    DbRingBuffer ring;
    ring.Push(DbTable::UnitEnemyComment, 600201, 12, Return::Miss, Sample{0x1111u, 10, 1, "other"});
    ring.Push(DbTable::UnitEnemyComment, 600201, 12, Return::Translated, Sample{0x2222u, 20, 2, "other"});
    ring.Push(DbTable::EnemyCommentOverride, 105790401, 1, Return::Miss, Sample{0x3333u, 15, 0, "other"});
    ring.Push(DbTable::SkillDescription, 1002002, 46, Return::Translated, Sample{0x4444u, 40, 0, "other"});
    ring.Push(DbTable::SkillDescription, 9999999, 46, Return::Translated, Sample{0x5555u, 40, 0, "other"});
    ring.Push(DbTable::SkillDescription, 8888888, 46, Return::Translated, Sample{0xaaaaU, 30, 0, "other"});

    const uint32_t blockHashes[] = {0xaaaaU};
    DbRecord matches[8]{};
    const size_t n = ring.CollectMatches(600201, 105790401, 100201, blockHashes, 1, matches, 8);
    assert(n == 4);
    bool sawComment = false, sawOverride = false, sawShadowSkill = false, sawHashSkill = false;
    for (size_t i = 0; i < n; ++i) {
        if (matches[i].table == DbTable::UnitEnemyComment && matches[i].id == 600201) {
            assert(matches[i].outcome == Return::Translated && matches[i].sample.hash == 0x2222u);
            sawComment = true;
        } else if (matches[i].table == DbTable::EnemyCommentOverride && matches[i].id == 105790401) {
            sawOverride = true;
        } else if (matches[i].table == DbTable::SkillDescription && matches[i].id == 1002002) {
            sawShadowSkill = true;
        } else if (matches[i].table == DbTable::SkillDescription && matches[i].id == 8888888) {
            sawHashSkill = true;
        }
    }
    assert(sawComment && sawOverride && sawShadowSkill && sawHashSkill);
    assert(ClassifyDbCell("enemy_comment_override", 1) == DbTable::EnemyCommentOverride);
    assert(ClassifyDbCell("unit_enemy_data", 12) == DbTable::UnitEnemyComment);
    assert(ClassifyDbCell("skill_data", 46) == DbTable::SkillDescription);
    assert(ClassifyDbCell("unit_data", 1) == DbTable::Unknown);
}
}

int main() {
    CopiedLists();
    ClosedListHeaders();
    MonsterProbeParameters();
    MonsterProbeHelpers();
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
    // Blocker-mask polarity (JP 330 libil2cpp.so: IsWaitTouchFeedPage && !IsEnableFeedPage).
    assert(StoryBlockerMask(false, true, false) == kBlockNone);
    assert(StoryBlockerMask(true, true, false) == kBlockBacklog);
    assert(StoryBlockerMask(false, false, false) == kBlockNotWaiting);
    assert(StoryBlockerMask(false, false, true) == (kBlockNotWaiting | kBlockFeedBusy));
    assert(StoryBlockerMask(true, false, true) == (kBlockBacklog | kBlockNotWaiting | kBlockFeedBusy));

    // Step() transition telemetry: 40 vs 60 ms/char, voice 0->1->0 + post-voice pad,
    // watchdog timeout, and backlog pause/resume without permanent latch.
    cfg.story = {};
    cfg.story.enabled = true;
    registry.ApplyConfig(cfg);
    auto reveal = [&](std::string_view text, bool expected = false, bool playing = false, bool blocked = false) {
        assert(story.OnPrintReady(++token, true));
        return story.OnPageRevealed({token, 1, 0, true, blocked, expected, playing}, text);
    };
    auto step = [&](int ms, bool playing = false, bool blocked = false, bool automatic = true) {
        return story.Step({token, ms + 2, ms, automatic, blocked, false, playing});
    };

    // 50-char silent line: 40 ms/char -> 2450 ms; 60 ms/char -> 3450 ms.
    auto r40 = reveal(line);
    assert(r40.chars == 50 && r40.read_ms == 2450);
    auto t40a = step(2449);
    assert(!t40a.advance && !t40a.voice_changed && !t40a.voice_timeout && t40a.elapsed_ms == 2449);
    auto t40b = step(2450);
    assert(t40b.advance && t40b.elapsed_ms == 2450 && t40b.read_ms == 2450);

    cfg.story.auto_ms_per_char = 60;
    registry.ApplyConfig(cfg);
    auto r60 = reveal(line);
    assert(r60.chars == 50 && r60.read_ms == 3450);
    assert(!step(3449).advance);
    auto t60 = step(3450);
    assert(t60.advance && t60.elapsed_ms == 3450 && t60.read_ms == 3450);

    // Voice polling 0 -> 1 -> 0 transition + auto_post_voice_pad_ms (300 ms).
    cfg.story.auto_ms_per_char = 40;
    cfg.story.auto_post_voice_pad_ms = 300;
    cfg.story.auto_voice_timeout_ms = 5000;
    registry.ApplyConfig(cfg);
    auto rv = reveal("Hello!", true, false);
    assert(rv.chars == 6 && rv.read_ms == 1000);
    auto tv0 = step(100, false);
    assert(!tv0.voice_changed && !tv0.advance);
    auto tv1 = step(200, true);
    assert(tv1.voice_changed && tv1.voice_playing && !tv1.advance);
    auto tv2 = step(1500, true);
    assert(!tv2.voice_changed && !tv2.advance);
    auto tv3 = step(2000, false);
    assert(tv3.voice_changed && !tv3.voice_playing && !tv3.advance && tv3.elapsed_ms == 2000);
    assert(!step(2299, false).advance);
    auto tv4 = step(2300, false);
    assert(tv4.advance && !tv4.voice_changed && !tv4.voice_timeout && tv4.elapsed_ms == 2300);

    // Watchdog expiry logs voice_timeout once and releases voice wait.
    reveal("Stuck voice", true, true);
    auto tw0 = step(4999, true);
    assert(!tw0.voice_timeout && !tw0.advance);
    auto tw1 = step(5000, true);
    assert(tw1.voice_timeout && tw1.advance && tw1.elapsed_ms == 5000);

    // Backlog blocker enter -> pause elapsed -> leave -> resume -> advance (no latch).
    reveal("Short", false, false, StoryBlockerMask(false, true, false) != kBlockNone);
    assert(!step(400, false, StoryBlockerMask(false, true, false) != kBlockNone).advance);
    // Enter backlog at t=500 -> blocked; hold until t=10000 -> elapsed stays frozen at 400.
    assert(!step(500, false, StoryBlockerMask(true, true, false) != kBlockNone).advance);
    auto tb = step(10000, false, StoryBlockerMask(false, true, false) != kBlockNone);
    assert(!tb.advance && tb.elapsed_ms == 400);
    assert(!step(10599, false, StoryBlockerMask(false, true, false) != kBlockNone).advance);
    auto ta = step(10600, false, StoryBlockerMask(false, true, false) != kBlockNone);
    assert(ta.advance && ta.elapsed_ms == 1000 && ta.read_ms == 1000);

    page("");
    cfg.story.enabled = false;
    registry.ApplyConfig(cfg);
    assert(!tick(30000));
}
