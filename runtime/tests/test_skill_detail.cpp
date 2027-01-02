#include "modules/mod_skill_detail.h"
#include "modules/registry.h"

#include <cassert>

using namespace eris;
namespace skill = eris::modules::skill;

int main() {
    assert(skill::EffectTitle("◆　スキル効果") && skill::EffectTitle("Skill effect"));
    assert(!skill::EffectTitle("スキル効果時間") && !skill::EffectTitle("◆ Desc."));
    assert(skill::EffectKey({"　敵単体\n", "に\r\n", "　123 回"}) == "敵単体に123 回");
    assert(skill::EffectKey({std::string(4096, 'a'), "　\n"}).size() == 4096);
    assert(skill::EffectKey({std::string(4096, 'a'), "x"}).empty());

    auto layout = skill::Fit(428, 24, 2);
    assert(layout.width == 400 && layout.pitch == 27);
    assert(layout.Slot(8) == 9 && layout.Inset(8) == 0 && layout.Slots(9) == 11);
    assert(!skill::Fit(0, 24, 2).width);

    // Panel-relative usable width across Center/Left pivots, asymmetric clip, softness, and scale.
    assert(skill::UsableWidth(0.0f, 566.0f, 0.0f, 4 /*Center*/, -10.0f, 1.0f) == 538);
    assert(skill::UsableWidth(0.0f, 566.0f, 0.0f, 4 /*Center*/, 0.0f, 1.0f) == 518);
    assert(skill::UsableWidth(0.0f, 566.0f, 0.0f, 3 /*Left*/, -260.0f, 1.0f) == 519);
    assert(skill::UsableWidth(0.0f, 566.0f, 20.0f, 3 /*Left*/, -260.0f, 1.0f) == 511);
    assert(skill::UsableWidth(0.0f, 566.0f, 0.0f, 4 /*Center*/, -10.0f, 1.25f) == 430);
    assert(skill::UsableWidth(0.0f, 566.0f, 0.0f, 4 /*Center*/, 250.0f, 1.0f) == 0);
    assert(skill::FitWidth(518, skill::kDefaultFontSize, 2.0f).pitch == 24);
    const auto native = skill::FitWidth(538, skill::kDefaultFontSize, 3.0f);
    assert(skill::kDefaultFontSize == 20 && native.width == 538 && native.pitch == 24);
    assert(native.Slot(12) == 12 && native.Inset(12) == 0 && native.Slots(13) == 13);
    bool stock = false;
    auto face = [&](bool fallback, std::u16string_view line) {
        stock = fallback;
        return stock || line.find(u'►') == line.npos;
    };
    const auto desc = skill::Wrap(u"Deals large damage and additionally inflicts frost",
                                  layout.width, face, [](char16_t) { return 10; });
    assert(desc.size() == 2 && desc[0].text == u"Deals large damage and additionally");
    assert(desc[1].text == u"inflicts frost" && !desc[0].stock);

    // Fullwidth brackets (【CHAIN】) must wrap on word boundaries, never mid-word.
    const auto chain = skill::Wrap(
        u"Deals massive physical damage to all enemies and grants 【CHAIN】 boost.",
        320, face, [](char16_t) { return 10; });
    assert(chain.size() >= 2);
    for (const auto& seg : chain) {
        assert(!seg.text.empty() && seg.text.front() != u' ' && seg.text.back() != u' ');
    }
    assert(chain[0].text == u"Deals massive physical damage to");
    assert(chain[1].text.find(u"【CHAIN】") != std::u16string::npos ||
           (chain.size() > 2 && chain[2].text.find(u"【CHAIN】") != std::u16string::npos));

    auto advance = [&](char16_t c) {
        if (c == u'►') assert(stock);
        return 1;
    };
    const auto rows = skill::Wrap(u"► Deal large damage\n\nHeal", 12, face, advance);
    assert(rows.size() == 4 && rows[0].text == u"► Deal large" && rows[1].text == u"  damage");
    assert(rows[0].stock && rows[1].stock && rows[2].text == u" " && !rows[3].stock);
    auto heading = skill::Wrap(u"Apply [Ice Dragon Mark]", 17, face, advance);
    assert(heading.size() == 2 && heading[1].text == u"[Ice Dragon Mark]");
    assert(!heading[0].stock && !heading[1].stock);
    // Multi-line bullet block keeps the measured face across all wrapped segments.
    const auto multiBullet = skill::Wrap(u"► Deal heavy frost damage over time", 14, face, advance);
    assert(multiBullet.size() >= 2);
    for (const auto& seg : multiBullet) assert(seg.stock);
    assert(skill::Wrap(u"unbreakable", 8, face, advance).empty());
    assert(skill::Wrap(u"► Heal", 12, [](bool, auto) { return false; }, advance).empty());

    config::RuntimeConfig cfg;
    assert(cfg.skill.enabled && cfg.skill_valid);
    modules::Registry registry;
    modules::Capabilities available{};
    available.skill = true;
    assert(registry.Install(available, cfg));
    assert(registry.Status(modules::SkillId) == modules::Health::Ready);
    assert(config::ParseJson(R"({"modules":{"mod_skill_detail":{"enabled":false}}})", cfg));
    registry.ApplyConfig(cfg);
    assert(registry.SkillStatus() == modules::Health::Disabled && cfg.monster.enabled && cfg.ui_regex);
    assert(config::ParseJson(R"({"modules":{"mod_skill_detail":{"enabled":"yes"}}})", cfg));
    registry.ApplyConfig(cfg);
    assert(registry.SkillStatus() == modules::Health::Invalid);
}
