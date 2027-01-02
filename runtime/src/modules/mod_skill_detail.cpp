#include "modules/mod_skill_detail.h"
#include "modules/mod_ui_regex.h"

#include <algorithm>
#include <cmath>

namespace eris::modules::skill {
bool EffectTitle(std::string_view title) {
    if (title.substr(0, 3) == u8"◆") title.remove_prefix(3);
    while (title.substr(0, 3) == u8"　" || title.substr(0, 1) == " ")
        title.remove_prefix(title.front() == ' ' ? 1 : 3);
    return title == u8"スキル効果" || title == "Skill effect";
}

std::string EffectKey(const std::vector<std::string>& lines) {
    std::string key;
    for (std::string_view line : lines) {
        while (!line.empty()) {
            if (line.substr(0, 3) == u8"　") {
                line.remove_prefix(3);
                continue;
            }
            if (line.front() != '\n' && line.front() != '\r') key += line.front();
            if (key.size() > UiRegex::MaxBytes) return {};
            line.remove_prefix(1);
        }
    }
    return key;
}

int UsableWidth(float clipCenterX, float clipWidth, float clipSoftnessX,
                int pivot, float labelPosX, float labelScaleX) {
    if (!std::isfinite(clipCenterX) || !std::isfinite(clipWidth) || !std::isfinite(clipSoftnessX) ||
        !std::isfinite(labelPosX) || !std::isfinite(labelScaleX)) {
        return 0;
    }
    if (clipWidth < 100.0f || clipWidth > 4096.0f || clipSoftnessX < 0.0f || clipSoftnessX > 256.0f ||
        labelScaleX < 0.1f || labelScaleX > 10.0f || pivot < 0 || pivot > 8) {
        return 0;
    }
    const float clipLeft = clipCenterX - clipWidth * 0.5f + std::max(4.0f, clipSoftnessX * 0.5f);
    const float clipRight = clipCenterX + clipWidth * 0.5f - std::max(24.0f, clipSoftnessX + 12.0f);
    if (clipRight <= clipLeft) return 0;

    // NGUI UIWidget.Pivot: col 0 = Left (0,3,6), col 1 = Center (1,4,7), col 2 = Right (2,5,8).
    const int col = pivot % 3;
    float span = 0.0f;
    if (col == 0) {
        span = clipRight - labelPosX;
    } else if (col == 1) {
        span = 2.0f * std::min(labelPosX - clipLeft, clipRight - labelPosX);
    } else {
        span = labelPosX - clipLeft;
    }
    if (!std::isfinite(span) || span <= 0.0f) return 0;
    const int localWidth = static_cast<int>(std::floor(span / labelScaleX));
    if (localWidth < 200) return 0;
    return std::min(localWidth, 540);
}

monster::Layout FitWidth(int usableWidth, int size, float spacingY) {
    if (usableWidth < 200 || usableWidth > 4096 || size < 8 || size > 48 ||
        !std::isfinite(spacingY) || spacingY < 0 || spacingY > 24) return {};
    return {usableWidth, std::max(24, size + 1 + static_cast<int>(std::ceil(spacingY)))};
}

monster::Layout Fit(int viewport, int size, float spacingY) {
    if (viewport < 100 || viewport > 4096 || size < 8 || size > 48 ||
        !std::isfinite(spacingY) || spacingY < 0 || spacingY > 24) return {};
    return {viewport - 28, std::max(24, size + 1 + static_cast<int>(std::ceil(spacingY)))};
}

std::vector<Row> Wrap(std::u16string_view source, int width, const Prepare& prepare,
                      const monster::Measure& measure, const Prepare& prepareBase) {
    std::vector<Row> rows;
    if (source.empty() || width <= 0) return {};
    for (;;) {
        const auto end = source.find(u'\n');
        auto line = source.substr(0, end);
        if (!line.empty() && line.back() == u'\r') line.remove_suffix(1);
        if (line.empty()) {
            rows.push_back({u" ", true, 0});
        } else {
            const auto face = prepare(false, line) ? Face::Named :
                              prepareBase && prepareBase(false, line) ? Face::Base : Face::Stock;
            const bool stock = face == Face::Stock;
            if (stock && !prepare(true, line)) return {};
            auto chunks = monster::Wrap(line, false, u"►", width, measure, u'►', true);
            if (chunks.empty()) return {};
            for (auto& chunk : chunks) {
                int sum = 0;
                for (char16_t ch : chunk.text) {
                    const int adv = measure(ch);
                    if (adv > 0) sum += adv;
                }
                rows.push_back({std::move(chunk.text), stock, sum, face});
            }
        }
        if (rows.size() > 512) return {};
        if (end == source.npos) return rows;
        source.remove_prefix(end + 1);
    }
}
}  // namespace eris::modules::skill
