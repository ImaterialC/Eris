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

bool CurrentFontSupportsJapanese();
void* GetFontMaterial(void* font);

}  // namespace eris::unity::fonts
