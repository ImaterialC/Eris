#include "hooks/graphics_hook.h"

#include "core/config.h"
#include "core/logger.h"
#include "hook/hook_engine.h"
#include "il2cpp/il2cpp_api.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <ctime>
#include <time.h>

namespace eris::hooks::graphics {

namespace {

using namespace il2cpp;

using SetTargetFrameRateFn = void (*)(int32_t value);
using GetTargetFrameRateFn = int32_t (*)();
using ChangeViewFn = void (*)(void* self, int32_t nextViewId, void* viewParam,
                              bool enableLoadBlock, const void* method);

// IMPORTANT: NEVER inline-hook Application::set_targetFrameRate on Android.
// Calling resolved icalls directly preserves native delta timing at 4x battle speed.
SetTargetFrameRateFn p_set_targetFrameRate = nullptr;
GetTargetFrameRateFn p_get_targetFrameRate = nullptr;
ChangeViewFn o_ViewManager_ChangeView = nullptr;

std::atomic<bool> g_inBattle{false};
std::atomic<int64_t> g_lastMaintainMs{0};
std::atomic<bool> g_pendingInitialApply{false};

constexpr int32_t kViewBattle = 29;
constexpr int64_t kMaintainIntervalMs = 500;

int64_t MonotonicNowMs() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000LL + static_cast<int64_t>(ts.tv_nsec / 1000000L);
}

void Hook_ViewManager_ChangeView(void* self, int32_t nextViewId, void* viewParam,
                                 bool enableLoadBlock, const void* method) {
    if (nextViewId == kViewBattle) {
        if (!g_inBattle.exchange(true, std::memory_order_acq_rel)) {
            log::Info("[Graphics] ViewManager::ChangeView -> VIEW_BATTLE (native combat timing preserved).");
        }
    } else if (g_inBattle.exchange(false, std::memory_order_acq_rel)) {
        log::Info("[Graphics] Exited VIEW_BATTLE -> restoring configured menu/story FPS.");
        Apply();
    }

    if (o_ViewManager_ChangeView) {
        o_ViewManager_ChangeView(self, nextViewId, viewParam, enableLoadBlock, method);
    }
}

}  // namespace

bool IsInBattle() {
    return g_inBattle.load(std::memory_order_acquire);
}

void Apply() {
    if (g_inBattle.load(std::memory_order_acquire) || !p_set_targetFrameRate) {
        return;
    }
    const auto cfg = config::Snapshot();
    const int32_t fps = cfg.fps_unlock ? std::clamp<int32_t>(cfg.target_fps, 30, 60) : 30;
    api::AttachCurrentThread();
    p_set_targetFrameRate(fps);
    log::Info("[Graphics] Applied targetFrameRate=%d (fps_unlock=%d).", fps, cfg.fps_unlock ? 1 : 0);
}

void MaintainMenuFps() {
    if (g_pendingInitialApply.exchange(false, std::memory_order_acq_rel)) {
        Apply();
        return;
    }
    if (g_inBattle.load(std::memory_order_acquire) || !p_set_targetFrameRate || !p_get_targetFrameRate) {
        return;
    }
    const int64_t now = MonotonicNowMs();
    int64_t prev = g_lastMaintainMs.load(std::memory_order_relaxed);
    if (now - prev < kMaintainIntervalMs) {
        return;
    }
    if (!g_lastMaintainMs.compare_exchange_weak(prev, now, std::memory_order_relaxed)) {
        return;
    }

    const auto cfg = config::Snapshot();
    if (!cfg.fps_unlock) return;
    const int32_t target = std::clamp<int32_t>(cfg.target_fps, 30, 60);
    if (p_get_targetFrameRate() != target) {
        p_set_targetFrameRate(target);
    }
}

bool Install(bool applyImmediately) {
    if (!api::il2cpp_resolve_icall) {
        log::Warn("[Graphics] il2cpp_resolve_icall unavailable; FPS control disabled.");
        return false;
    }

    p_set_targetFrameRate = reinterpret_cast<SetTargetFrameRateFn>(
        api::il2cpp_resolve_icall("UnityEngine.Application::set_targetFrameRate(System.Int32)"));
    p_get_targetFrameRate = reinterpret_cast<GetTargetFrameRateFn>(
        api::il2cpp_resolve_icall("UnityEngine.Application::get_targetFrameRate()"));

    if (p_set_targetFrameRate && p_get_targetFrameRate) {
        log::Info("[Graphics] Resolved Application::targetFrameRate icalls (no inline hook).");
    }

    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "ViewManager", "ChangeView", 3),
                  reinterpret_cast<void*>(&Hook_ViewManager_ChangeView),
                  reinterpret_cast<void**>(&o_ViewManager_ChangeView),
                  "ViewManager.ChangeView");

    if (applyImmediately) {
        Apply();
    } else {
        g_pendingInitialApply.store(true, std::memory_order_release);
        log::Info("[Graphics] Deferred initial targetFrameRate apply to Unity main thread.");
    }
    return true;
}

}  // namespace eris::hooks::graphics
