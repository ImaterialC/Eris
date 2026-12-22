#pragma once
#include <string>
#include <vector>

namespace FontManager {
    bool Init();
    void Reload();

    bool HasCustomFont();
    void* GetDefaultFont();
    void* GetFont(const std::string& fontNameOrFile);
    std::string GetDefaultFontName();
    void SetDefaultFontName(const std::string& name);
    std::vector<std::string> GetAvailableFontNames();
    bool CurrentFontSupportsJapanese();
    void* GetFontMaterial(void* font);
}
