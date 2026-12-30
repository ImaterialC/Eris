#pragma once
#include "data/texture_index.h"

namespace eris::unity::textures {
bool InitializeTexture(void* texture, int width, int height, std::string& error);
bool Dimensions(void* texture, int& width, int& height, std::string& error);
bool ReadThumbnail(void* texture, data::Sig8& pixels, std::string& error);
}
