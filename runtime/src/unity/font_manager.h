#pragma once

#include <string>
#include <vector>

namespace eris::unity::fonts {

// Defers AssetBundle loading until first access on the Unity main thread.
void Init();
void Reload();

bool HasCustomFont();
void* GetDefaultFont();
void* GetFont(const std::string& fontNameOrFile);
void SetDefaultFontName(const std::string& name);
std::string GetDefaultFontName();
std::vector<std::string> GetAvailableFontNames();

int Glyph(void* font, char16_t code);  // 1 present, 0 missing, -1 unknown
bool CurrentFontSupportsJapanese();
void* GetFontMaterial(void* font);

}  // namespace eris::unity::fonts
