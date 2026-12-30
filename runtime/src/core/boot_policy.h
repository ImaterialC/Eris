#pragma once

#include <cstdint>

namespace eris::boot {

enum class FallbackAction {
    Continue,      // Keep polling
    RunFallback,   // IL2CPP VM confirmed initialized and settled without hook entry
    GiveUpToHook,  // Hook entered, already initialized, probe absent, or timed out safely
};

struct FallbackPollState {
    bool hookInstalled = false;
    bool hasCorlibProbe = false;
    int64_t settleMs = 1500;
    int64_t timeoutMs = 60000;

    int64_t elapsedMs = 0;
    int64_t corlibReadyMs = -1;
    bool warnedAtFiveSec = false;

    FallbackAction Step(int64_t deltaMs,
                        bool initEntered,
                        bool hooksInitialized,
                        bool corlibReady) {
        if (hooksInitialized || initEntered) {
            return FallbackAction::GiveUpToHook;
        }
        if (deltaMs > 0) {
            elapsedMs += deltaMs;
        }
        if (!hasCorlibProbe) {
            // Never trigger a blind fallback when we cannot verify VM initialization.
            return FallbackAction::GiveUpToHook;
        }
        if (corlibReady) {
            if (corlibReadyMs < 0) {
                corlibReadyMs = elapsedMs;
            }
            if (elapsedMs - corlibReadyMs >= settleMs) {
                return FallbackAction::RunFallback;
            }
            if (elapsedMs >= timeoutMs + settleMs) {
                return FallbackAction::GiveUpToHook;
            }
            return FallbackAction::Continue;
        }

        corlibReadyMs = -1;
        if (elapsedMs >= timeoutMs) {
            // Exit worker cleanly without forcing a blind fallback; if Hook_il2cpp_init
            // is installed it still owns initialization whenever Unity calls il2cpp_init.
            return FallbackAction::GiveUpToHook;
        }
        return FallbackAction::Continue;
    }

    bool ShouldLogSlowBoot() {
        if (!warnedAtFiveSec && elapsedMs >= 5000 && corlibReadyMs < 0) {
            warnedAtFiveSec = true;
            return true;
        }
        return false;
    }
};

}  // namespace eris::boot
