#pragma once

#include <string>

namespace eris::unity::textures {

void Init();
void Reload();

void RegisterAtlas(const std::string& name, void* texturePtr);
bool IsAtlas(const std::string& name, void* texturePtr);

bool HasReplacement(const std::string& name, bool isAtlas);
void* GetReplacementTexture(const std::string& name, bool isAtlas);
void ApplyAtlasOverrides(void* atlasPtr, const std::string& atlasName);

}  // namespace eris::unity::textures
