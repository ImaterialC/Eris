#pragma once

#include <string>
#include "data/texture_index.h"

namespace eris::unity::textures {

void Init();
void Reload();

using Fetch = bool (*)(const std::string&, const data::ImageAsset&);
void SetFetcher(Fetch fetch);
bool NeedsAtlasOwner(const std::string& name);
bool IsAtlas(const std::string& name, void* texturePtr);

bool HasReplacement(const std::string& name, bool isAtlas);
void* GetReplacementTexture(const std::string& name, bool isAtlas, void* original,
                            bool secondary, std::string& pending);
void ApplyAtlasOverrides(void* atlasPtr, const std::string& atlasName);

}  // namespace eris::unity::textures
