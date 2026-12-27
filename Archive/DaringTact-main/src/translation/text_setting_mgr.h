#pragma once
#include <string>
#include <unordered_map>
#include <vector>

namespace TextSettingManager {
    struct TextSetting {
        bool hasFontSize = false;
        int32_t fontSize = 0;

        bool hasFontSizeScale = false;
        float fontSizeScale = 1.0f;

        bool hasFontSizeDelta = false;
        int32_t fontSizeDelta = 0;

        bool hasOverflow = false;
        int32_t overflow = 0; // 0=ShrinkContent, 1=ClampContent, 2=ResizeFreely, 3=ResizeHeight, 4=ScalingWidth

        bool hasMaxLines = false;
        int32_t maxLines = 0;

        bool hasAlignment = false;
        int32_t alignment = 0; // 0=Auto, 1=Left, 2=Center, 3=Right, 4=Justified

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

        std::string font; // font family name or font file name
    };

    bool Init();
    void Reload();

    bool GetSetting(const std::string& hierarchyPath, TextSetting& outSetting);
    void SetOrUpdateSetting(const std::string& hierarchyPath, const TextSetting& setting);
    bool SaveSettingsToFile();
    std::string GetGlobalFontName();
    bool HasAnySettings();
}
