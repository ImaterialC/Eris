#pragma once

#include "modules/mod_monster_detail.h"

namespace eris::modules {
inline constexpr char SkillId[] = "mod_skill_detail";
struct SkillConfig {
    bool enabled = true;
};

namespace skill {
bool EffectTitle(std::string_view title);
std::string EffectKey(const std::vector<std::string>& lines);
monster::Layout Fit(int viewport, int size, float spacingY);

struct Row {
    std::u16string text;
    bool stock;
};
// Prepare checks the entire logical line on a single face before any advances are read.
using Prepare = std::function<bool(bool stock, std::u16string_view line)>;
std::vector<Row> Wrap(std::u16string_view source, int width, const Prepare& prepare,
                      const monster::Measure& measure);
}  // namespace skill
}  // namespace eris::modules
