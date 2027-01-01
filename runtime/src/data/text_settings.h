#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace eris::data {

struct TextSetting {
    std::string font;
    int32_t EffectiveSize(int32_t original) const;

    bool hasFontSize = false;
    int32_t fontSize = 0;

    bool hasFontSizeScale = false;
    float fontSizeScale = 1.0f;

    bool hasFontSizeDelta = false;
    int32_t fontSizeDelta = 0;

    bool hasOverflow = false;
    int32_t overflow = 0;

    bool hasMaxLines = false;
    int32_t maxLines = 0;

    bool hasAlignment = false;
    int32_t alignment = 0;

    bool hasOffsetX = false;
    float offsetX = 0.0f;

    bool hasOffsetY = false;
    float offsetY = 0.0f;

    bool hasWidth = false;
    int32_t width = 0;

    bool hasWidthScale = false;
    float widthScale = 1.0f;

    bool hasHeight = false;
    int32_t height = 0;

    bool hasHeightScale = false;
    float heightScale = 1.0f;

    bool hasSpacingX = false;
    int32_t spacingX = 0;

    bool hasSpacingY = false;
    int32_t spacingY = 0;

    bool hasEllipsis = false;
    bool ellipsis = false;

    bool operator==(const TextSetting& o) const;
};

// Strips Priconne transient NGUI animation parent segments (WidgetOff, ViewSlideIn_*, etc.).
std::string StripTransitionNodes(std::string_view path);

// Called only for translated NGUI labels. Explicit layout rules take priority.
bool FitTranslatedLabel(TextSetting& setting, std::string_view path, int width, int height,
                        int overflow, int maxLines);

class TextSettings {
public:
    void Clear();
    bool LoadFromJson(std::string_view jsonText, std::string* outError = nullptr);
    bool LoadFromFile(const std::string& filePath);

    bool GetSetting(std::string_view hierarchyPath, TextSetting& outSetting, std::string* matchedKey = nullptr) const;
    std::string GetGlobalFontName() const;
    bool HasAnySettings() const;
    size_t RuleCount() const;

private:
    TextSetting global_;
    bool hasGlobal_ = false;
    enum class PatternKind : uint8_t {
        Exact = 0,
        SingleWildcard = 1,
        MultiWildcard = 2,
    };

    // Key -> TextSetting (exact, single-segment "*", and multi-segment "**" rules)
    struct Entry {
        std::string pattern;
        PatternKind kind = PatternKind::Exact;
        std::string canonicalPattern;
        PatternKind canonicalKind = PatternKind::Exact;
        TextSetting setting;
    };
    static PatternKind ClassifyPattern(std::string_view pattern);
    std::vector<Entry> entries_;
};

}  // namespace eris::data
