#pragma once

#include "core/logger.h"
#include <string>

namespace eris::platform {
// Selected at link time alongside hook/hook_engine.h.
std::string DefaultDirectory();
std::string NormalizeStorageAlias(std::string path);
void SystemLog(log::Level level, const char* message);
void* FindSymbol(void* library, const char* name);
bool Executable(void* address);
}  // namespace eris::platform
