#pragma once

#include "modules/mod_monster_detail.h"

namespace eris::modules {
inline constexpr char SkillId[] = "mod_skill_detail";
struct SkillConfig {
    bool enabled = true;
};

namespace skill {
constexpr int kDefaultFontSize = 17;

bool EffectTitle(std::string_view title);
std::string EffectKey(const std::vector<std::string>& lines);
int UsableWidth(float clipCenterX, float clipWidth, float clipSoftnessX,
                int pivot, float labelPosX, float labelScaleX);
monster::Layout Fit(int viewport, int size, float spacingY);
monster::Layout FitWidth(int usableWidth, int size, float spacingY);

enum class Face { Named, Base, Stock };
struct Row {
    std::u16string text;
    bool stock;
    int measuredWidth = 0;
    Face face = Face::Stock;
};
// Prepare checks the entire logical line on a single face before any advances are read.
using Prepare = std::function<bool(bool stock, std::u16string_view line)>;
std::vector<Row> Wrap(std::u16string_view source, int width, const Prepare& prepare,
                      const monster::Measure& measure, const Prepare& prepareBase = {});
}  // namespace skill
}  // namespace eris::modules
