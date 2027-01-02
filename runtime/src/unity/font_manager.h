#pragma once

#include "core/text_utils.h"
#include "core/utf.h"

#include <algorithm>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace eris::unity::fonts {

struct CoverageRange {
    char16_t lo = 0;
    char16_t hi = 0;
};

struct CoverageTable {
    std::vector<CoverageRange> ranges;

    bool Empty() const { return ranges.empty(); }

    bool Contains(char16_t c) const {
        const auto it = std::lower_bound(
            ranges.begin(), ranges.end(), c,
            [](const CoverageRange& r, char16_t code) { return r.hi < code; });
        return it != ranges.end() && it->lo <= c;
    }
};

struct ParsedCoverageEntry {
    std::string sha256;
    std::shared_ptr<const CoverageTable> table;
};

bool ParseCoverageJson(std::string_view jsonText,
                       std::unordered_map<std::string, ParsedCoverageEntry>& out);

// Defers AssetBundle loading until first access on the Unity main thread.
void Init();
void Reload();
void EnsureLoaded();
unsigned Generation();
bool Loading();
bool IsCustom(void* face);
bool IsComposite(void* face);

// Named and default faces are tried in this order, before the label's own stock.
struct Candidates {
    void* named = nullptr;
    void* base = nullptr;
    unsigned generation = 0;
};
Candidates Select(const std::string& name, bool translated);

bool HasCustomFont();
void* GetDefaultFont();
void* GetFont(const std::string& fontNameOrFile);
void SetDefaultFontName(const std::string& name);
std::string GetDefaultFontName();
std::vector<std::string> GetAvailableFontNames();

int Glyph(void* font, char16_t code);  // 1 present, 0 missing, -1 unknown
// Intersection of the two pinned TTF Unicode cmaps (format 4, nonzero
// glyphs). A positive OS fallback probe alone is insufficient for Nunito.
inline bool NunitoCharacter(char16_t c) {
    if (c < 128) return c >= 32 && c <= 126;
    static constexpr char16_t ranges[][2] = {
        {0x000d, 0x000d}, {0x0020, 0x007e}, {0x00a0, 0x0131}, {0x0134, 0x017e}, {0x018f, 0x018f},
        {0x0192, 0x0192}, {0x01a0, 0x01a1}, {0x01af, 0x01b0}, {0x01c4, 0x01cc}, {0x01ce, 0x01ce},
        {0x01d4, 0x01d4}, {0x01e5, 0x01e7}, {0x01e9, 0x01eb}, {0x01ef, 0x01ef}, {0x01fa, 0x021b},
        {0x021f, 0x021f}, {0x0227, 0x0228}, {0x022a, 0x022d}, {0x0230, 0x0233}, {0x0237, 0x0237},
        {0x0259, 0x0259}, {0x0292, 0x0292}, {0x02bb, 0x02bc}, {0x02be, 0x02bf}, {0x02c6, 0x02cc},
        {0x02d8, 0x02dd}, {0x0300, 0x0304}, {0x0306, 0x030c}, {0x030f, 0x030f}, {0x0311, 0x0312},
        {0x031b, 0x031b}, {0x0323, 0x0324}, {0x0326, 0x0328}, {0x032e, 0x032e}, {0x0331, 0x0331},
        {0x0335, 0x0335}, {0x0394, 0x0394}, {0x03a3, 0x03a3}, {0x03a9, 0x03a9}, {0x03bc, 0x03bc},
        {0x03c0, 0x03c0}, {0x0400, 0x045f}, {0x0462, 0x0463}, {0x046a, 0x046b}, {0x0472, 0x0475},
        {0x048a, 0x04a5}, {0x04a8, 0x04ff}, {0x0510, 0x0513}, {0x051a, 0x051d}, {0x0524, 0x0529},
        {0x052e, 0x052f}, {0x1e08, 0x1e09}, {0x1e0c, 0x1e0f}, {0x1e14, 0x1e17}, {0x1e1c, 0x1e1d},
        {0x1e20, 0x1e21}, {0x1e24, 0x1e25}, {0x1e2a, 0x1e2b}, {0x1e2e, 0x1e2f}, {0x1e36, 0x1e37},
        {0x1e3a, 0x1e3b}, {0x1e42, 0x1e49}, {0x1e4c, 0x1e53}, {0x1e5a, 0x1e5b}, {0x1e5e, 0x1e69},
        {0x1e6c, 0x1e6f}, {0x1e78, 0x1e7b}, {0x1e80, 0x1e85}, {0x1e8e, 0x1e8f}, {0x1e92, 0x1e93},
        {0x1e97, 0x1e97}, {0x1e9e, 0x1e9e}, {0x1ea0, 0x1ef9}, {0x2007, 0x200b}, {0x2010, 0x2010},
        {0x2012, 0x2015}, {0x2018, 0x201a}, {0x201c, 0x201e}, {0x2020, 0x2022}, {0x2026, 0x2026},
        {0x2030, 0x2030}, {0x2032, 0x2033}, {0x2039, 0x203a}, {0x2044, 0x2044}, {0x2052, 0x2052},
        {0x2070, 0x2070}, {0x2074, 0x2079}, {0x2080, 0x2089}, {0x20a1, 0x20a1}, {0x20a3, 0x20a4},
        {0x20a6, 0x20a7}, {0x20a9, 0x20a9}, {0x20ab, 0x20ae}, {0x20b1, 0x20b2}, {0x20b4, 0x20b5},
        {0x20b8, 0x20ba}, {0x20bc, 0x20bd}, {0x2113, 0x2113}, {0x2116, 0x2116}, {0x2122, 0x2122},
        {0x2126, 0x2126}, {0x212e, 0x212e}, {0x2202, 0x2202}, {0x2205, 0x2206}, {0x220f, 0x220f},
        {0x2211, 0x2212}, {0x2215, 0x2215}, {0x2219, 0x221a}, {0x221e, 0x221e}, {0x222b, 0x222b},
        {0x2248, 0x2248}, {0x2260, 0x2260}, {0x2264, 0x2265}, {0x25ca, 0x25ca}, {0x27e8, 0x27e9},
        {0xf8ff, 0xf8ff}, {0xfb01, 0xfb02},
    };
    const auto it = std::lower_bound(std::begin(ranges), std::end(ranges), c,
                                     [](const auto& range, char16_t code) { return range[1] < code; });
    return it != std::end(ranges) && (*it)[0] <= c;
}

// A label has a single binding. Never treat an unknown probe as a hit.
template <class Probe>
bool CoversRenderedText(std::string_view value, Probe probe, bool nunito = false,
                        const CoverageTable* coverage = nullptr) {
    auto visible = text::StripRubyAndTags(value);
    bool printable = false;
    for (char16_t c : utf::Utf8ToUtf16(visible)) {
        if (c == u'\n' || c == u'\r' || c == u'\t' || c == u'\u200b') continue;
        if (c < 0x20 || (c >= 0xd800 && c <= 0xdfff) || c == 0xfffd) return false;
        if (coverage) {
            if (!coverage->Contains(c)) return false;
        } else if (nunito && !NunitoCharacter(c)) {
            return false;
        }
        if (probe(c) != 1) return false;
        printable = true;
    }
    return printable;
}

// Release all saved bindings together so the next assignment captures the
// current stock face, even when the prefab changed between uses.
template <class Label, class Saved>
bool RestoreStockFont(Label* label, std::unique_ptr<Saved>& saved) {
    if (!saved) return false;
    saved->restore(label);
    saved.reset();
    return true;
}

bool CoversLabel(void* font, std::string_view value);
bool CurrentFontSupportsJapanese();
void* GetFontMaterial(void* font);

}  // namespace eris::unity::fonts
