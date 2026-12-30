#pragma once
#include "data/texture_index.h"

namespace eris::unity::textures {
bool Dimensions(void* texture, int& width, int& height);
bool ReadThumbnail(void* texture, data::Sig8& pixels);
}
