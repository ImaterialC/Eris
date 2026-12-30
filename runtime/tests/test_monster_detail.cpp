#include "modules/registry.h"
#include "data/text_settings.h"

#include <cassert>

using namespace eris;
using namespace eris::modules::monster;

int main() {
    auto unit = [](char16_t) { return 1; };
    auto rows = Wrap(u"・one two", true, u"►", 6, unit);
    assert(rows.size() == 2 && rows[0].text == u"► one");
    assert(rows[1].indent == 2 && rows[1].text == u"two");
    rows = Wrap(u"► one two\n\n・four\nend", false, u"*", 6, unit);
    assert(rows.size() == 5 && rows[1].indent == 2 && rows[2].text.empty());
    assert(rows[3].text == u"・ four" && rows[4].text == u"end" && !rows[4].indent);
    rows = Wrap(u"・►abcdef", true, u"*", 5, unit, u'>');
    assert(rows.size() == 2 && rows[0].text == u"> abc" && rows[1].text == u"def");
    assert(SelectMarker(u"•", [](char16_t c) { return c == u'►'; }) == u"►");
    assert(SelectMarker(u"►", [](char16_t c) { return c < 128; }) == u">");
    assert(SelectMarker(u"►", [](char16_t) { return false; }).empty());
    assert(Wrap(u"word", false, u"*", 8, [](char16_t) { return 0; }).empty());

    auto layout = Fit(566, 600, 26, 3);
    auto shadow = Wrap(u"・Jun strikes", true, u"►", 64, [](char16_t ch) {
        return ch == u'►' ? 15 : 6;
    });
    assert(shadow.size() == 2 && shadow[1].text == u"strikes");
    auto first = layout.Place(shadow[0]);
    auto next = layout.Place(shadow[1]);
    assert(first.width == layout.width && first.offsetX == 0);
    assert(next.offsetX - next.width * 0.5f == 21 - first.width * 0.5f);
    assert(next.offsetX + next.width * 0.5f == first.width * 0.5f);
    assert(layout.Place(Row{u"plain"}).offsetX == 0);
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
    assert(rules.GetSetting("Root/DetailLabel", setting));
    assert(setting.font == "bold" && setting.EffectiveSize(28) == 20);
    assert(rules.GetSetting("Root/Other", setting) && setting.EffectiveSize(20) == 30);
}
