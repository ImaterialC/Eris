#include "modules/registry.h"
#include "data/text_settings.h"
#include "unity/font_manager.h"

#include <cassert>

using namespace eris;
using namespace eris::modules::monster;

static void TestLabelReuse() {
    using namespace unity::fonts;
    auto all = [](char16_t) { return 1; };
    assert(CoversRenderedText(u8"Café [b]Fire[/b]", all, true));
    assert(!CoversRenderedText(u8"Skill ►", all, true));
    assert(!CoversRenderedText(u8"Skill ★", all, true));
    assert(!CoversRenderedText(u8"Item 😀", all, true));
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

static void TestFit() {
    using namespace data;
    TextSetting s;
    assert(!FitTranslatedLabel(s, "ViewUnitTop/contents/FilterTab/TabButton_Talent_0/Label", 40, 24, 1, 1));
    assert(FitTranslatedLabel(s, "ViewUnitTop/WidgetOff/contents/FilterTab/TabButton_Talent_2/Label", 40, 24, 1, 1));
    assert(s.hasOverflow && !s.overflow && s.spacingX == -1 && s.maxLines == 1 && !s.ellipsis);
    s = {};
    s.hasFontSize = true;
    s.fontSize = 10;
    assert(FitTranslatedLabel(s, "ViewShop/Main/TabPos/PartsShopTab04/NormalShopTab/TabButton_1/State_Active/Label",
                              48, 24, 2, 0));
    assert(s.fontSize == 10 && s.overflow == 0 && s.spacingX == -1);
    s = {};
    const auto title = "PartsStoryPlate/TitleObject/storyDetailLabel";
    assert(!FitTranslatedLabel(s, title, 300, 40, 2, 1));
    assert(FitTranslatedLabel(s, title, 300, 40, 1, 2) && !s.hasSpacingX && !s.hasMaxLines);
    s.overflow = 1;
    assert(!FitTranslatedLabel(s, title, 300, 40, 1, 2) && s.overflow == 1);
    s = {};
    s.hasFontSize = true;
    assert(!FitTranslatedLabel(s, "PartsMonsterDetailTextPlate/Label", 50, 25, 1, 1));
    assert(!FitTranslatedLabel(s, "Button/Label", 50, 25, 1, 2));
    assert(FitTranslatedLabel(s, "Button/Label", 50, 25, 1, 1));
}

int main() {
    TestLabelReuse();
    TestFit();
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
