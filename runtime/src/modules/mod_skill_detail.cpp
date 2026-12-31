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

monster::Layout Fit(int viewport, int size, float spacingY) {
    if (viewport < 100 || viewport > 4096 || size < 8 || size > 48 ||
        !std::isfinite(spacingY) || spacingY < 0 || spacingY > 24) return {};
    return {viewport - 28, std::max(24, size + 1 + static_cast<int>(std::ceil(spacingY)))};
}

std::vector<Row> Wrap(std::u16string_view source, int width, const Prepare& prepare,
                      const monster::Measure& measure) {
    std::vector<Row> rows;
    if (source.empty() || width <= 0) return {};
    for (;;) {
        const auto end = source.find(u'\n');
        auto line = source.substr(0, end);
        if (!line.empty() && line.back() == u'\r') line.remove_suffix(1);
        if (line.empty()) {
            rows.push_back({u" ", true});
        } else {
            const bool stock = !prepare(false, line);
            if (stock && !prepare(true, line)) return {};
            auto chunks = monster::Wrap(line, false, u"►", width, measure, u'►', true);
            if (chunks.empty()) return {};
            for (auto& chunk : chunks) rows.push_back({std::move(chunk.text), stock});
        }
        if (rows.size() > 512) return {};
        if (end == source.npos) return rows;
        source.remove_prefix(end + 1);
    }
}
}  // namespace eris::modules::skill
