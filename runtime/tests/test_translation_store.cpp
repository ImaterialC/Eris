#include "data/bundle_index.h"
#include "data/story_assets.h"
#include "data/text_settings.h"
#include "data/translation_store.h"

#include <cassert>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

using namespace eris::data;
namespace fs = std::filesystem;

static void WriteFile(const fs::path& p, const std::string& content) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << content;
}

int main() {
    const fs::path tmpDir = fs::temp_directory_path() / "eris_runtime_store_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);

    {
        const auto root = tmpDir / "asset-test";
        fs::create_directories(root);
        const auto android = root / "story_bundles" / "android";
        const std::string name = "storydata_2000003.unity3d";
        const std::string bundle = "UnityFS-test";
        const std::string scripts = R"({"storydata_2000003.unity3d":")" + Sha256("script") + R"("})";
        assert(IndexStoryAssets(root.string()).empty());
        WriteFile(android / name, bundle);
        WriteFile(android / "scripts.json", scripts);
        assert(IndexStoryAssets(root.string()).empty());
        WriteFile(root / "pack-checksums.core.json",
                  R"({"story_bundles/android/scripts.json":")" + Sha256(scripts) +
                  R"(","story_bundles/android/storydata_2000003.unity3d":")" + Sha256(bundle) + R"("})");
        auto indexed = IndexStoryAssets(root.string());
        assert(indexed.size() == 2 && indexed.at(name).id == 2000003);
        WriteFile(android / "scripts.json", scripts + " ");
        assert(IndexStoryAssets(root.string()).empty());
        WriteFile(android / "scripts.json", scripts);
        WriteFile(android / name, bundle + "!");
        assert(IndexStoryAssets(root.string()).empty());
    }

    // Prepare miniature multi-script translation pack on disk.
    const fs::path transDir = tmpDir / "translations";
    WriteFile(transDir / "master.json", R"({
        "unit_data": { "100101": { "1": "Hiyori" } },
        "skill_action": {
            "123300102": { "19": "LEAKED_ACTION" },
            "131100307": { "20": "Bind Success" }
        },
        "enemy_comment_override": { "1001": { "1": "►Boss comment" } },
        "skill_data": { "2001": { "46": "First line\nSecond line" }, "2002": { "46": "{disp_order=2}[Skill {0}]\n► Deals magic damage" } }
    })");
    WriteFile(transDir / "master/labyrinth_skill_action_replace.json", R"({
        "9001": { "019": "LEAKED_LABYRINTH_ACTION" },
        "9002": { "20": "Kept Col 20" }
    })");
    WriteFile(transDir / "master_tables.json", R"({
        "v1_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa": {
            "table_name": "new_event_table",
            "is_composite_pk": true
        }
    })");
    WriteFile(transDir / "const_text.json", R"({
        "100": "Start",
        "1264528800": "MUST_BE_EXCLUDED_KANA_A"
    })");
    WriteFile(transDir / "ui_paths.json", R"({
        "UI Root/Menu/Title": { "メニュー": "Menu", "■ご注意■": "Scoped Override",
                                "一段\n \n二段": "One\n\nTwo" },
        "*": { "■ご注意■": "Priconne TL Team", "キャンセル": "Cancel", " 表示 ": " Show ",
               "開始\n終了": "Start\nEnd", "開始終了": "Both", "決定": "[ABCDEF]OK[-]",
               "一段 二段": "Joined", "一段\t\u3000二段": "Joined",
               "物語{0}": "Story" }
    })");
    WriteFile(transDir / "story.json", R"({"キャンセル":"Duplicate","物語":"Story"," 物語 ":"Padded"," 表示":"Duplicate"})");
    WriteFile(transDir / "stories/Main/storytimeline_100101001.json", R"({
        "story_id": 100101001,
        "text_block_list": [
            {
                "name": "ペコリーヌ",
                "text": "やばいですね☆",
                "trans_name": "Pecorine",
                "trans_text": "That's crazy!",
                "choice_data_list": ["Yes!", "Of course!"]
            }
        ]
    })");
    WriteFile(transDir / "text_settings.json", R"({
        "global": { "font": "Nunito-Bold", "font_size_scale": 0.9 },
        "UI Root/List/*/Label": { "font_size": 20, "overflow": "ShrinkContent" },
        "_Game/UI Root/ViewsArea/PartsFooter/SlideBottom/**/Label": { "font": "font_nunitoextrabold.unity3d" },
        "_Game/UI Root/ViewsArea/PartsFooter/SlideBottom/ButtonHome/Normal/Label": { "font_size": 16 }
    })");
    WriteFile(transDir / "bundles/storydata_movie_200000103.unity3d", "UnityFS-stub");
    WriteFile(transDir / "bundles/lipsync_love_100101.unity3d", "UnityFS-stub");
    WriteFile(transDir / "movies/cutin_100101.usm", "CRID");

    TranslationStore store;
    store.LoadAll(tmpDir.string());

    // 1. MasterDB + extensible master_tables.json overlay
    std::string out;
    assert(store.TranslateMasterDB("unit_data", "100101", 1, out) && out == "Hiyori");
    assert(!store.TranslateMasterDB("skill_action", "123300102", 19, out));
    assert(store.TranslateMasterDB("skill_action", "131100307", 20, out) && out == "Bind Success");
    assert(!store.TranslateMasterDB("labyrinth_skill_action_replace", "9001", 19, out));
    assert(store.TranslateMasterDB("labyrinth_skill_action_replace", "9002", 20, out) && out == "Kept Col 20");
    assert(store.TranslateMasterDB("enemy_comment_override", "1001", 1, out) && out == u8"►Boss comment");
    assert(store.TranslateMasterDB("skill_data", "2001", 46, out) && out == "First line\nSecond line");
    assert(store.IsMonsterTranslation("[Skill {0}]", true));
    assert(store.IsMonsterTranslation("[Skill {0}]", false));
    assert(store.IsMonsterTranslation(u8"► Deals magic damage", true));
    for (int i = 1; i <= 10; ++i) {
        const auto heading = "[Skill " + std::to_string(i) + "]";
        assert(store.IsMonsterTranslation(heading, false));
        assert(!store.IsMonsterTranslation(heading, true));
    }
    for (const auto* heading : {u8"[Skill １]", u8"[Skill ２]", u8"[Skill ３]", u8"[Skill ４]",
                                u8"[Skill ５]", u8"[Skill ６]", u8"[Skill ７]", u8"[Skill ８]", u8"[Skill ９]"}) {
        assert(store.IsMonsterTranslation(heading, false));
        assert(!store.IsMonsterTranslation(heading, true));
    }
    assert(!store.IsMonsterTranslation("[Skill 2] unrelated", false));
    assert(store.IsMonsterTranslation(u8"►Boss comment", false));
    assert(!store.IsMonsterTranslation(u8"►Boss comment", true));
    assert(store.GetMasterTableOverlays().size() == 1);

    // 2. ConstText + kana collation exclusion
    assert(store.TranslateConstText(100, out) && out == "Start");
    assert(!store.HasConstText(1264528800));
    assert(!store.TranslateConstText(1264528800, out));

    // 3. UI Paths (exact path + global "*" fallback)
    assert(store.TranslateUIPath("UI Root/Menu/Title", u8"メニュー", out) && out == "Menu");
    assert(store.TranslateUIPath("UI Root/Menu/Title", u8"■ご注意■", out) && out == "Scoped Override");
    assert(store.TranslateUIPath("Any/Unknown/Path", u8"■ご注意■", out) && out == "Priconne TL Team");
    assert(!store.TranslateUIPath("Any/Unknown/Path", "", out));

    assert(store.TranslateUIPath("*", " 表示 ", out) && out == " Show ");
    assert(store.TranslateUIPath("*", "表示", out) && out == "Show");
    assert(!store.TranslateStoryFallback("表示", out));
    assert(store.TranslateUIPath("*", "開始\\n終了", out) && out == "Start\nEnd");
    assert(store.TranslateUIPath("*", "　キャンセル\t\r\n", out) && out == "　Cancel\t\r\n");
    assert(store.TranslateUIPath("*", "開始\r\n終了", out) && out == "Start\nEnd");
    assert(!store.TranslateUIPath("*", "開始\n\n終了", out));
    assert(!store.TranslateUIPath("*", "一段\n \n二段", out));
    assert(!store.TranslateUIPath("*", "一段\n\t　\n二段", out));
    assert(store.TranslateUIPath("UI Root/Menu/Title", "一段\r\n \r\n二段", out) && out == "One\n\nTwo");
    assert(store.TranslateUIPath("*", " [aBc123]キャン\nセル[-]", out) && out == " [aBc123]Cancel[-]");
    assert(!store.TranslateUIPath("*", "物語\n{0}", out));
    assert(store.TranslateUIPath("*", "[aBc123]キャンセル[-]", out) && out == "[aBc123]Cancel[-]");
    assert(store.TranslateUIPath("*", " [000000,FFFFFF] キャンセル　[-]\t", out) &&
           out == " [000000,FFFFFF] Cancel　[-]\t");
    assert(store.TranslateUIPath("*", "[123456]決定[-]", out) && out == "[ABCDEF]OK[-]");
    assert(store.TranslateUIPath("*", "[rub:よみ]キャン[/rub][dot]セル[/dot]", out) && out == "Cancel");
    assert(!store.TranslateUIPath("*", "[zz0000]キャンセル[-]", out));
    assert(!store.TranslateStoryFallback("キャンセル", out));
    assert(store.TranslateStoryFallback("物語", out) && out == "Story");

    // 4. Lazy story timeline indexing & on-demand load/clear
    assert(store.IndexedStoryCount() == 1);
    assert(store.HasStoryTimeline(100101001));
    std::string trText, trName;
    assert(!store.GetActiveStoryBlock(100101001, 0, trText, trName));  // Not eagerly parsed!
    assert(store.LoadStoryTimeline(100101001));
    assert(store.GetActiveStoryBlock(100101001, 0, trText, trName));
    assert(trName == "Pecorine" && trText == "That's crazy!");
    assert(store.TranslateActiveStoryChoice(100101001, 0, 1, out) && out == "Of course!");
    store.ClearActiveStory();
    assert(!store.GetActiveStoryBlock(100101001, 0, trText, trName));

    // 5. Multi-script provenance tracking (Simplified Chinese, Cyrillic, Korean, Latin)
    const std::string zhText = u8"获得了 100 个宝石！";
    const std::string ruText = u8"Получено 100 самоцветов!";
    const std::string koText = u8"보석 100개를 획득했습니다!";
    const std::string untouchedJp = u8"ジュエルを100個獲得しました！";
    store.RecordTranslatedOutput(zhText);
    store.RecordTranslatedOutput(ruText);
    store.RecordTranslatedOutput(koText);
    assert(store.WasTranslatedOutput(zhText));
    assert(store.WasTranslatedOutput(ruText));
    assert(store.WasTranslatedOutput(koText));
    assert(!store.WasTranslatedOutput(untouchedJp));

    // 6. TextSettings global + "*" + "**" + exact composition
    TextSetting setting;
    assert(store.GetTextSetting("UI Root/List/42/Label", setting));
    assert(setting.font == "Nunito-Bold");
    assert(setting.hasFontSize && setting.fontSize == 20);
    assert(setting.hasOverflow && setting.overflow == 0);

    // "**" matches 2 intermediate segments and composes with exact font_size without forcing overflow.
    assert(store.GetTextSetting("_Game/UI Root/ViewsArea/PartsFooter/SlideBottom/ButtonHome/Normal/Label", setting));
    assert(setting.font == "font_nunitoextrabold.unity3d");
    assert(setting.hasFontSize && setting.fontSize == 16);
    assert(!setting.hasOverflow);

    // "**" matches 2 intermediate segments (unlisted exact path) and 0 intermediate segments.
    assert(store.GetTextSetting("_Game/UI Root/ViewsArea/PartsFooter/SlideBottom/ButtonQuest/Selected/Label", setting));
    assert(setting.font == "font_nunitoextrabold.unity3d");
    assert(!setting.hasFontSize);
    assert(store.GetTextSetting("_Game/UI Root/ViewsArea/PartsFooter/SlideBottom/Label", setting));
    assert(setting.font == "font_nunitoextrabold.unity3d");

    // Transition-node canonical matching (WidgetOff / ViewSlideIn_* / ViewFadeOut_*) + raw exact precedence.
    {
        TextSettings ts;
        assert(ts.LoadFromJson(R"({
            "_Game/ViewShop/Main/WidgetOff/Tab/Label": { "font_size": 10 },
            "_Game/ViewShop/Main/ViewSlideIn_Right/Tab/Label": { "font_size": 12 }
        })"));
        assert(StripTransitionNodes("_Game/ViewShop/Main/ViewFadeOut_1/Tab/Label") == "_Game/ViewShop/Main/Tab/Label");
        assert(ts.GetSetting("_Game/ViewShop/Main/Tab/Label", setting) && setting.fontSize == 10);
        assert(ts.GetSetting("_Game/ViewShop/Main/ViewSlideIn_Left/Tab/Label", setting) && setting.fontSize == 10);
        assert(ts.GetSetting("_Game/ViewShop/Main/ViewFadeOut_Normal/Tab/Label", setting) && setting.fontSize == 10);
        assert(ts.GetSetting("_Game/ViewShop/Main/ViewSlideIn_Right/Tab/Label", setting) && setting.fontSize == 12);
    }

    // 7. BundleIndex logical prefixes (a/, b/, m/, s/)
    assert(store.HasBundleOverride("a/storydata_movie_200000103.unity3d", out));
    assert(store.HasBundleOverride("storydata_movie_200000103", out));
    assert(store.HasBundleOverride("a/lipsync_love_100101.unity3d", out));
    assert(store.HasBundleOverride("m/cutin_100101.usm", out));
    assert(store.IsCustomBundlePath(out));

    // Build an independent little-endian fixture with a nonzero second payload offset.
    {
        const auto stories = transDir / "stories";
        const auto pack = stories / "timelines.pack";
        WriteFile(stories / "index.json", R"({"100101001":"Main/storytimeline_100101001.json"})");
        const std::string first = R"({"story_id":7,"text_block_list":[{"trans_name":"","trans_text":"First"}]})";
        const std::string second = R"({"story_id":100101001,"text_block_list":[{"trans_name":"Pecorine","trans_text":"Packed","choice_data_list":["Go"]}]})";
        std::string bytes = "ERISST01";
        const auto append = [&](uint64_t value, int width = 4) {
            for (int i = 0; i < width; ++i) bytes.push_back(static_cast<char>((value >> (8 * i)) & 255));
        };
        append(1); append(2); append(0); append(0);
        append(7); append(first.size()); append(56, 8);
        append(100101001); append(second.size()); append(56 + first.size(), 8);
        bytes += first + second;
        WriteFile(pack, bytes);
        TranslationStore packed;
        packed.LoadAll(tmpDir.string());
        assert(packed.IndexedStoryCount() == 2 && packed.HasStoryTimeline(7));
        assert(!packed.HasStoryTimeline(8) && !packed.LoadStoryTimeline(8));
        assert(!packed.GetActiveStoryBlock(100101001, 0, trText, trName));
        assert(packed.LoadStoryTimeline(100101001));
        assert(packed.GetActiveStoryBlock(100101001, 0, trText, trName) && trText == "Packed");
        assert(packed.TranslateActiveStoryChoice(100101001, 0, 0, out) && out == "Go");
        assert(packed.LoadStoryTimeline(7));
        assert(packed.GetActiveStoryBlock(7, 0, trText, trName) && trText == "First");
        packed.ClearActiveStory();
        assert(!packed.GetActiveStoryBlock(7, 0, trText, trName));

        const auto expectLoose = [&](const std::string& broken, bool validDirectory) {
            WriteFile(pack, broken);
            packed.LoadAll(tmpDir.string());
            assert(packed.HasStoryTimeline(7) == validDirectory);
            assert(packed.LoadStoryTimeline(100101001));
            assert(packed.GetActiveStoryBlock(100101001, 0, trText, trName) && trText == "That's crazy!");
        };
        auto badId = bytes;
        badId[bytes.find("100101001", 56)] = '2';
        expectLoose(badId, true);
        WriteFile(stories / "index.json", "{}");
        expectLoose(badId, true);
        WriteFile(stories / "index.json", R"({"100101001":"Main/storytimeline_100101001.json"})");
        expectLoose(bytes.substr(0, bytes.size() - 1), false);
        for (size_t pos : {0, 8, 12, 16, 20, 24, 31, 32, 55}) {
            auto broken = bytes;
            broken[pos] = static_cast<char>(0xff);
            if (pos == 24) broken.replace(24, 4, bytes.substr(40, 4));  // duplicate ID
            expectLoose(broken, false);
        }
    }

    // 8. Optional cross-layer Python <-> C++ contract verification (invoked by Pack CI)
    if (const char* fixtureDir = std::getenv("ERIS_CONTRACT_FIXTURE_DIR"); fixtureDir && fixtureDir[0] != '\0') {
        TranslationStore contractStore;
        contractStore.LoadAll(fixtureDir);

        const PackManifest pm = contractStore.GetPackManifest();
        assert(pm.loaded && pm.compatible);
        assert(!pm.language.empty());
        assert(contractStore.MasterEntryCount() == 25);
        assert(contractStore.TranslateMasterDB("unit_data", "100101", 1, out) && out == "Hiyori");
        assert(!contractStore.TranslateMasterDB("unit_data", "100101", 2, out));
        assert(!contractStore.TranslateMasterDB("fixture_pair", "7", 2, out));
        const auto& overlays = contractStore.GetMasterTableOverlays();
        assert(overlays.size() == 6);
        for (const auto* hash : {
                 "v1_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                 "v2_bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"}) {
            const auto it = overlays.find(hash);
            assert(it != overlays.end());
            assert(it->second.table_name == "fixture_pair");
            assert(it->second.is_composite_pk);
            const auto* key = it->second.is_composite_pk ? "7_9" : "7";
            assert(contractStore.TranslateMasterDB(it->second.table_name, key, 2, out));
            assert(out == "Pecorine");
        }
        assert(contractStore.ConstTextCount() > 0);
        assert(contractStore.UIPathEntryCount() > 0);
        assert(contractStore.TranslateUIPath("Any/Path", u8"■ご注意■", out));
        assert(out.find("Priconne TL Team") != std::string::npos);

        assert(contractStore.IndexedStoryCount() > 0);
        assert(contractStore.LoadStoryTimeline(1001001));
        assert(contractStore.GetActiveStoryBlock(1001001, 0, trText, trName));
        assert(!trText.empty() && !trName.empty());

        assert(contractStore.HasTextSettings());
        assert(contractStore.GetTextSetting("_Game/UI Root/ViewsArea/PartsFooter/SlideBottom/ButtonHome/Normal/Label", setting));
        assert(setting.font == "font_nunitoextrabold.unity3d");
        assert(setting.hasFontSize && setting.fontSize == 16);
        assert(!setting.hasOverflow);

        assert(contractStore.BundleKeyCount() > 0);
        std::puts("[PASS] ERIS_CONTRACT_FIXTURE_DIR parity check");
    }

    fs::remove_all(tmpDir, ec);
    std::puts("[PASS] test_translation_store");
    return 0;
}
