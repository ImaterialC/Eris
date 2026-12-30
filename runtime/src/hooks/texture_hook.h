#pragma once
#include <string>

namespace eris::hooks::texture {
bool Install();
void ClearCache();
void Ready(std::string sha);
void Tick();
void MarkMainThread();
}  // namespace eris::hooks::texture
