#pragma once
#include <cstdint>

namespace eris::hooks::bundle {
enum class Source { Original, Replacement, Unknown };
Source Classify(int32_t id, void* list);
bool Install();
}  // namespace eris::hooks::bundle
