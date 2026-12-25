#include "hook/hook_engine.h"

#include "core/logger.h"

#include <atomic>
#include <dobby.h>

namespace eris::hook {

namespace {

std::atomic<bool> g_initialized{false};
std::atomic<size_t> g_installedCount{0};

}  // namespace

bool Init() {
    if (g_initialized.exchange(true)) {
        return true;
    }
#if defined(__aarch64__)
    // Disable ARM64 near-branch (+/-128 MB) trampoline mode because Priconne JP's
    // libil2cpp.so is 309.8 MB; use full 64-bit absolute indirect jumps instead.
    dobby_set_near_trampoline(false);
#endif
    log::Info("[Hook] Initialized %s backend (%s).", BackendName(),
              DobbyGetVersion() ? DobbyGetVersion() : "pinned");
    return true;
}

bool Install(void* target, void* detour, void** original, const char* name) {
    if (!target || !detour) {
        log::Warn("[Hook] Skipped '%s': null address (target=%p, detour=%p).",
                  name ? name : "(unnamed)", target, detour);
        return false;
    }
    if (!g_initialized.load(std::memory_order_relaxed)) {
        Init();
    }

    const int rc = DobbyHook(target, detour, original);
    if (rc != 0) {
        log::Error("[Hook] Failed '%s' @ %p (Dobby rc=%d).",
                   name ? name : "(unnamed)", target, rc);
        return false;
    }

    g_installedCount.fetch_add(1, std::memory_order_relaxed);
    log::Info("[Hook] Installed '%s' @ %p.", name ? name : "(unnamed)", target);
    return true;
}

bool Remove(void* target) {
    if (!target) return false;
    return DobbyDestroy(target) == 0;
}

size_t InstalledCount() {
    return g_installedCount.load(std::memory_order_relaxed);
}

const char* BackendName() {
    return "Dobby";
}

}  // namespace eris::hook
