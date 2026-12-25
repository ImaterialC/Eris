#pragma once

#include <cstddef>

namespace eris::hook {

// Swappable inline-hook facade (backed by pinned source-built Dobby in Phase 1).
bool Init();
bool Install(void* target, void* detour, void** original, const char* name);
bool Remove(void* target);
size_t InstalledCount();
const char* BackendName();

}  // namespace eris::hook
