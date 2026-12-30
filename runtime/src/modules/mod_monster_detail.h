#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace eris::modules {
inline constexpr char MonsterId[] = "mod_monster_detail";
struct MonsterConfig {
    bool enabled = true;
    std::string shadow_bullet_symbol = u8"►";
};

namespace monster {
using Measure = std::function<int(char16_t)>;
using Coverage = std::function<bool(char16_t)>;
std::string NormalizeSymbol(std::string_view value);
std::u16string SelectMarker(std::u16string_view requested, const Coverage& covers);
struct Row {
    std::u16string text;
    int indent = 0;
};
std::vector<Row> Wrap(std::u16string_view source, bool shadow, std::u16string_view marker,
                      int width, const Measure& measure, char16_t arrow = u'►');

// The controller virtualizes in native 24px TEXT slots. Keep its index and bounds
// calculations intact. Extra slots absorb the accumulated fractional-row offsets.
struct Layout {
    int width;
    int pitch;
    struct Placement { int width; float offsetX; };
    // A centered pivot moves half the removed width to keep the right edge fixed.
    Placement Place(const Row& row) const { return {width - row.indent, row.indent * 0.5f}; }
    int Slot(int row) const { return row * pitch / 24; }
    int Inset(int row) const { return row * pitch % 24; }
    int Slots(int count) const { return (count * pitch + 23) / 24; }
};
Layout Fit(int viewport, int requested, int size, float spacingY);
}  // namespace monster
}  // namespace eris::modules
