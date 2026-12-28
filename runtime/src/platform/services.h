#pragma once

#include "core/logger.h"
#include <cstddef>
#include <string>

namespace eris::platform {
// Selected at link time alongside hook/hook_engine.h.
std::string DefaultDirectory();
std::string NormalizeStorageAlias(std::string path);
void SystemLog(log::Level level, const char* message);
void* FindSymbol(void* library, const char* name);
bool Executable(void* address);
// Returns remaining function byte span from PT_GNU_EH_FRAME, or 0 if unavailable.
size_t FunctionSpan(void* address);
}  // namespace eris::platform
