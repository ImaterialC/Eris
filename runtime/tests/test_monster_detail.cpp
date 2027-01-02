#include "modules/registry.h"
#include "data/text_settings.h"
#include "unity/font_manager.h"

#include <cassert>
#include <cmath>

using namespace eris;
using namespace eris::modules::monster;

static void TestLabelReuse() {
    using namespace unity::fonts;
    auto all = [](char16_t) { return 1; };
    assert(CoversRenderedText(u8"Café [b]Fire[/b]", all, true));
    assert(!CoversRenderedText(u8"Skill ►", all, true));
    assert(!CoversRenderedText(u8"Skill ★", all, true));
    assert(!CoversRenderedText(u8"Item 😀", all, true));
    std::unordered_map<std::string, ParsedCoverageEntry> parsedCov;
    const std::string covJson =
        R"({"schema_version":1,"fonts":{"font_base.unity3d":{"sha256":")" + std::string(64, 'a') +
        R"(","ranges":[[32,126],[9658,9658],[9733,9733],[9825,9825],[12354,12354]]}}})";
    assert(ParseCoverageJson(covJson, parsedCov));
    const auto* compositeTable = parsedCov.at("font_base.unity3d").table.get();
    assert(CoversRenderedText(u8"► Slimy Darling♡ ★ あ", all, false, compositeTable));
    assert(!CoversRenderedText(u8"► 漢", all, false, compositeTable));
    assert(!CoversRenderedText("Fire", [](char16_t c) { return c == u'e' ? -1 : 1; }));
    assert(!CoversRenderedText("Wind", [](char16_t c) { return c == u'd' ? 0 : 1; }));
    struct Binding {
        int font, material;
        void restore(Binding* target) const { *target = *this; }
    } label{1, 2};
    std::unique_ptr<Binding> saved;
    auto bind = [&](std::string_view value) {
        if (CoversRenderedText(value, all, true)) {
            if (!saved) saved = std::make_unique<Binding>(label);
            label = {3, 4};
        } else {
            RestoreStockFont(&label, saved);
        }
    };
    bind("[FF0000]Fire[-]");
    assert(label.font == 3 && label.material == 4);
    bind(u8"Water\n[b]水[/b]");
    assert(!saved && label.font == 1 && label.material == 2);
    label = {5, 6};
    bind("Wind");
    assert(saved && label.font == 3 && label.material == 4);
    bind(u8"►");
    assert(!saved && label.font == 5 && label.material == 6);
}

static void TestContainerFit() {
    using namespace data;
    const WidgetBox bg{0, 0, 276, 70, 4};
    const WidgetBox icon{-93, 0, 76, 76, 4};
    const WidgetBox corner{110, 29.5f, 12, 10, 4};
    auto span = ComputeInnerSpan({24.4f, 0, 58, 24, 4}, bg, {icon, corner}, true);
    assert(span.width == 175 && std::abs(span.offsetX - 14.1f) < 0.1f);
    const WidgetBox achievement{23.7f, 0, 60, 24, 4};
    const WidgetBox achievementIcon{-95, 0, 68, 50, 4};
    span = ComputeInnerSpan(achievement, bg, {achievementIcon}, true);
    assert(span.width == 181 && std::abs(span.offsetX - 11.8f) < 0.1f);
    span = ComputeInnerSpan(achievement, bg, {achievementIcon}, false);
    assert(span.width == 157 && span.offsetX == 0);
    span = ComputeInnerSpan({0, 0, 40, 24, 4}, {0, 0, 58, 26, 4}, {}, true);
    assert(span.width == 52 && span.offsetX == 0);
    TextSetting pill{};
    assert(FitTranslatedLabel(pill, "Weakness", 40, 24, 1, 1, span.width, span.offsetX));
    assert(pill.width == 52 && pill.overflow == 0 && pill.spacingX == -1);
    const WidgetBox rankNum{42, 0, 34, 24, 5};
    const WidgetBox rankLabel{-42, 0, 52, 24, 3};
    assert(ComputeInnerSpan(rankNum, {0, 0, 98, 28, 4}, {rankLabel}, true).width == 0);
    const WidgetBox dynamic{-42, 0, 10, 24, 3, true};
    assert(ComputeInnerSpan(rankNum, {0, 0, 98, 28, 4}, {dynamic}, true).width == 0);
    assert(ComputeInnerSpan(achievement, {0, 0, 276, 97, 4}, {}, true).width == 0);
    assert(ComputeInnerSpan(achievement, {0, 0, 601, 70, 4}, {}, true).width == 0);
    const WidgetBox filter{-8, 0, 104, 24, 4};
    const WidgetBox child{49, 0, 28, 24, 3};
    const WidgetBox filterBg{0, 0, 144, 42, 4};
    auto carved = ComputeInnerSpan(filter, filterBg, {child}, true);
    auto overlay = ComputeInnerSpan(filter, filterBg, {child, {1, 0, 108, 24, 4}}, true);
    assert(carved.width == overlay.width && carved.offsetX == overlay.offsetX);
    TextSetting tab{};
    assert(!FitTranslatedLabel(tab, "PartsCommonTab/Label", 160, 24, 2, 1, 200, 0));
}

static void TestFit() {
    using namespace data;
    TextSetting s;
    // Generic ClampContent (overflow=1) shrinks; compact single-line gets maxLines=1 and spacingX=-1.
    assert(FitTranslatedLabel(s, "ViewEventBoss/ButtonWeak/Label", 60, 24, 1, 1));
    assert(s.hasOverflow && s.overflow == 0 && s.spacingX == -1 && s.maxLines == 1 && !s.ellipsis);
    // Multi-line wide ClampContent shrinks without forcing maxLines=1 or spacingX=-1.
    s = {};
    const auto title = "PartsStoryPlate/TitleObject/storyDetailLabel";
    assert(FitTranslatedLabel(s, title, 300, 40, 1, 2) && !s.hasSpacingX && !s.hasMaxLines);
    // Explicit overflow rule is respected.
    s.overflow = 1;
    assert(!FitTranslatedLabel(s, title, 300, 40, 1, 2) && s.overflow == 1);
    // ResizeFreely (2), ResizeHeight (3), already ShrinkContent (0), and tiny widgets are untouched.
    s = {};
    assert(!FitTranslatedLabel(s, "ViewShop/PartsCommonTab/left_0/Active/Text", 160, 24, 2, 1));
    assert(!FitTranslatedLabel(s, "ViewShop/Desc", 300, 40, 3, 0));
    assert(!FitTranslatedLabel(s, "ViewShop/Tab", 60, 24, 0, 1));
    assert(!FitTranslatedLabel(s, "Tiny/Label", 8, 24, 1, 1));
    // Explicit exclusions: Monster, Skill, Story.
    assert(!FitTranslatedLabel(s, "PartsMonsterDetailTextPlate/DetailLabel", 520, 28, 1, 1));
    assert(!FitTranslatedLabel(s, "PartsUnitSkillDetailTextPlate/DetailLabel", 520, 28, 1, 1));
    assert(!FitTranslatedLabel(s, "story_dialogue", 600, 100, 1, 0));
    assert(!FitTranslatedLabel(s, "story_name", 200, 30, 1, 1));
}

int main() {
    TestLabelReuse();
    TestFit();
    TestContainerFit();
    auto unit = [](char16_t) { return 1; };
    auto rows = Wrap(u"・one two", true, u"►", 6, unit);
    assert(rows.size() == 2 && rows[0].text == u"► one");
    assert(rows[1].text == u"  two");
    rows = Wrap(u"► one two\n\n・four\nend", false, u"*", 6, unit);
    assert(rows.size() == 5 && rows[1].text == u"  two" && rows[2].text.empty());
    assert(rows[3].text == u"・ four" && rows[4].text == u"end");
    rows = Wrap(u"・►abcdef", true, u"*", 5, unit, u'>');
    assert(rows.size() == 2 && rows[0].text == u"> abc" && rows[1].text == u"  def");
    assert(SelectMarker(u"•", [](char16_t c) { return c == u'►'; }) == u"►");
    assert(SelectMarker(u"►", [](char16_t c) { return c < 128; }) == u">");
    assert(SelectMarker(u"►", [](char16_t) { return false; }).empty());
    // Named -> base -> stock fallback: missing bullet falls back cleanly to ASCII '>'.
    auto fallbackRows = Wrap(u"► First line wraps cleanly", true, u"►", 10, unit, u'>');
    assert(fallbackRows.size() >= 2 && fallbackRows[0].text.rfind(u"> ", 0) == 0);
    assert(fallbackRows[1].text.rfind(u"  ", 0) == 0);
    assert(Wrap(u"word", false, u"*", 8, [](char16_t) { return 0; }).empty());

    auto layout = Fit(566, 600, 26, 3);
    auto shadow = Wrap(u"・Jun strikes", true, u"►", 64, [](char16_t ch) {
        return ch == u'►' ? 15 : 6;
    });
    assert(shadow.size() == 2 && shadow[1].text == u"   strikes");
    assert(Fit(566, 520, 20, 3).width == 536);
    assert(layout.width == 538 && layout.pitch == 30);
    assert(layout.Slot(7) * 24 + layout.Inset(7) == 210 && layout.Slots(9) == 12);
    assert(Fit(566, 0, 20, 3).Slots(17) == 17);

    config::RuntimeConfig cfg;
    assert(config::ParseJson("{}", cfg));
    assert(cfg.monster.enabled && cfg.monster.shadow_bullet_symbol == u8"►");
    assert(config::ParseJson(u8R"({"modules":{"mod_monster_detail":{"enabled":false,"shadow_bullet_symbol":" • "}}})", cfg));
    assert(cfg.monster_valid && !cfg.monster.enabled && cfg.monster.shadow_bullet_symbol == u8"•");
    modules::Registry registry;
    modules::Capabilities caps{};
    caps.monster = true;
    assert(registry.Install(caps, cfg) && registry.MonsterStatus() == modules::Health::Disabled);
    assert(config::ParseJson(R"({"modules":{"mod_monster_detail":{"shadow_bullet_symbol":"[b]"}}})", cfg));
    assert(!cfg.monster_valid && cfg.monster.shadow_bullet_symbol == u8"►");
    assert(config::SerializeJson(cfg).find("[b]") != std::string::npos);

    data::TextSettings rules;
    assert(rules.LoadFromJson(R"({
        "global":{"font":"base","font_size_scale":0.5},
        "Root/*":{"font":"bold","font_size":14},
        "Root/DetailLabel":{"font_size":20},
        "Root/Other":{"font_size_scale":1.5}
    })"));
    data::TextSetting setting;
    std::string key;
    assert(rules.GetSetting("Elsewhere", setting, &key) && key == "global");
    assert(rules.GetSetting("Root/Label", setting, &key) && key == "Root/*");
    assert(rules.GetSetting("Root/DetailLabel", setting, &key) && key == "Root/DetailLabel");
    assert(setting.font == "bold" && setting.EffectiveSize(28) == 20);
    assert(rules.GetSetting("Root/Other", setting) && setting.EffectiveSize(20) == 30);
}
