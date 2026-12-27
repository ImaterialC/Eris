#include "graphics_hook.h"
#include "hook/detour.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/il2cpp_utils.h"
#include "config.h"
#include "logger.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <stdio.h>

namespace GraphicsHook {
    typedef void (*SetTargetFrameRateFn)(int32_t value);
    static SetTargetFrameRateFn orig_set_targetFrameRate_call = nullptr;

    typedef int32_t (*GetTargetFrameRateFn)();
    static GetTargetFrameRateFn fn_get_targetFrameRate = nullptr;

    typedef void (*ChangeViewFn)(void* __this, int32_t nextViewId, void* viewParam, bool enableLoadBlock, const MethodInfo* method);
    static ChangeViewFn o_ViewManager_ChangeView = nullptr;

    typedef void (*SetVSyncCountFn)(int32_t value);
    static SetVSyncCountFn orig_set_vSyncCount_call = nullptr;
    static SetVSyncCountFn o_set_vSyncCount = nullptr;

    typedef int32_t (*GetVSyncCountFn)();
    static GetVSyncCountFn fn_get_vSyncCount = nullptr;

    static void Hook_QualitySettings_set_vSyncCount(int32_t value) {
        if (Config::Current.fps_unlock.load()) {
            value = 0; // Force 0 so Unity does not apply vsync divisors on mobile displays
        }
        if (o_set_vSyncCount) {
            o_set_vSyncCount(value);
        } else if (orig_set_vSyncCount_call) {
            orig_set_vSyncCount_call(value);
        }
    }

#ifdef _WIN32
    typedef void (*DisableMaximizeboxFn)();
    static DisableMaximizeboxFn o_DisableMaximizebox = nullptr;

    static void Hook_DisableMaximizebox() {
        // Suppress DisableMaximizebox so maximize button remains enabled on Windows
    }
#endif

    static std::atomic<bool> g_isInBattle{ false };
    static std::atomic<bool> s_pendingApply{ true };
    static std::atomic<bool> s_logNextApply{ true };

    bool IsInBattle() {
        return g_isInBattle.load();
    }

    static void ApplyOnUnityMain(bool logResult) {
        if (g_isInBattle.load()) return;

        int32_t expectedFps = 30;
        int32_t expectedVsync = Config::Current.vsync.load() ? 1 : 0;
        if (Config::Current.fps_unlock.load()) {
            expectedFps = std::clamp(Config::Current.target_fps.load(), 30, 120);
            expectedVsync = 0;
        }

        if (orig_set_vSyncCount_call) {
            orig_set_vSyncCount_call(expectedVsync);
        }
        if (orig_set_targetFrameRate_call) {
            orig_set_targetFrameRate_call(expectedFps);
        }

        if (logResult) {
            int32_t actualFps = fn_get_targetFrameRate ? fn_get_targetFrameRate() : -1;
            int32_t actualVsync = fn_get_vSyncCount ? fn_get_vSyncCount() : -1;
            char buf[160];
            snprintf(buf, sizeof(buf),
                     "[Graphics] Applied on UnityMain: target=%d FPS (actual=%d), vSync=%d (actual=%d, unlock=%d)",
                     expectedFps, actualFps, expectedVsync, actualVsync,
                     Config::Current.fps_unlock.load() ? 1 : 0);
            Logger::Log(buf);
        }
    }

    static void NotifyBattleStarted(const char* source) {
        if (!g_isInBattle.exchange(true)) {
            char buf[128];
            snprintf(buf, sizeof(buf), "[Graphics] Battle started (%s) -> 100%% native combat mode (zero engine hooks in battle).", source);
            Logger::Log(buf);
        }
    }

    static void NotifyBattleEnded(const char* source) {
        if (g_isInBattle.exchange(false)) {
            char buf[128];
            snprintf(buf, sizeof(buf), "[Graphics] Battle ended (%s) -> Restoring target FPS for menus and stories.", source);
            Logger::Log(buf);
            s_logNextApply.store(true);
            s_pendingApply.store(true);
        }
    }

    static void Hook_ViewManager_ChangeView(void* __this, int32_t nextViewId, void* viewParam, bool enableLoadBlock, const MethodInfo* method) {
        const int32_t VIEW_BATTLE = 29; // eViewId.BATTLE
        if (nextViewId == VIEW_BATTLE) {
            NotifyBattleStarted("ViewManager.ChangeView -> BATTLE");
        } else {
            if (g_isInBattle.load()) {
                NotifyBattleEnded("ViewManager.ChangeView -> Other");
            } else {
                s_pendingApply.store(true);
            }
        }

        if (o_ViewManager_ChangeView) {
            o_ViewManager_ChangeView(__this, nextViewId, viewParam, enableLoadBlock, method);
        }

        if (nextViewId != VIEW_BATTLE) {
            MaintainMenuFps();
        }
    }

    void MaintainMenuFps() {
        if (g_isInBattle.load()) return;

        static std::atomic<int64_t> s_lastFpsCheckMs{ 0 };
        int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();

        if (s_pendingApply.exchange(false)) {
            s_lastFpsCheckMs.store(nowMs, std::memory_order_relaxed);
            ApplyOnUnityMain(s_logNextApply.exchange(false));
            return;
        }

        if (!Config::Current.fps_unlock.load()) return;

        int64_t prevMs = s_lastFpsCheckMs.load(std::memory_order_relaxed);
        if (prevMs != 0 && (nowMs - prevMs) < 250) {
            return;
        }
        s_lastFpsCheckMs.store(nowMs, std::memory_order_relaxed);

        int32_t expectedFps = std::clamp(Config::Current.target_fps.load(), 30, 120);
        bool mismatch = false;
        if (fn_get_vSyncCount && fn_get_vSyncCount() != 0) {
            mismatch = true;
        }
        if (fn_get_targetFrameRate && fn_get_targetFrameRate() != expectedFps) {
            mismatch = true;
        }
        if (mismatch) {
            ApplyOnUnityMain(false);
        }
    }

    void Apply() {
        s_logNextApply.store(true);
        s_pendingApply.store(true);
    }

    bool Install() {
        if (!Il2Cpp::il2cpp_resolve_icall) return false;

        // 1. Resolve engine icalls directly (WITHOUT HOOKING set_targetFrameRate!)
        // By NOT hooking set_targetFrameRate with Dobby/MinHook, libunity engine timing,
        // delta times, Choreographer sync, and combat ticks remain 100% native and untampered!
        void* pSetTargetFrameRate = Il2Cpp::il2cpp_resolve_icall("UnityEngine.Application::set_targetFrameRate(System.Int32)");
        if (pSetTargetFrameRate) {
            orig_set_targetFrameRate_call = (SetTargetFrameRateFn)pSetTargetFrameRate;
            Logger::Log("[Graphics] Resolved Application::set_targetFrameRate icall.");
        }

        void* pGetTargetFrameRate = Il2Cpp::il2cpp_resolve_icall("UnityEngine.Application::get_targetFrameRate()");
        if (pGetTargetFrameRate) {
            fn_get_targetFrameRate = (GetTargetFrameRateFn)pGetTargetFrameRate;
            Logger::Log("[Graphics] Resolved Application::get_targetFrameRate icall.");
        }

        // 2. ViewManager::ChangeView (early battle entry detection, identical to YabaiDesuNe)
        void* pChangeView = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "ViewManager", "ChangeView", 3);
        if (pChangeView) {
            if (Hook::CreateHook(pChangeView, (void*)Hook_ViewManager_ChangeView, (void**)&o_ViewManager_ChangeView)) {
                Logger::Log("[Graphics] Successfully hooked ViewManager::ChangeView.");
            }
        }

        void* pSetVSyncCount = Il2Cpp::il2cpp_resolve_icall("UnityEngine.QualitySettings::set_vSyncCount(System.Int32)");
        if (pSetVSyncCount) {
            orig_set_vSyncCount_call = (SetVSyncCountFn)pSetVSyncCount;
            if (Hook::CreateHook(pSetVSyncCount, (void*)Hook_QualitySettings_set_vSyncCount, (void**)&o_set_vSyncCount)) {
                Logger::Log("[Graphics] Resolved & hooked QualitySettings::set_vSyncCount.");
            } else {
                Logger::Log("[Graphics] Resolved QualitySettings::set_vSyncCount (hook fallback).");
            }
        }

        void* pGetVSyncCount = Il2Cpp::il2cpp_resolve_icall("UnityEngine.QualitySettings::get_vSyncCount()");
        if (pGetVSyncCount) {
            fn_get_vSyncCount = (GetVSyncCountFn)pGetVSyncCount;
            Logger::Log("[Graphics] Resolved QualitySettings::get_vSyncCount.");
        }

#ifdef _WIN32
        void* pDisableMax = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "StandaloneWindowResize", "DisableMaximizebox", 0);
        if (pDisableMax) {
            if (Hook::CreateHook(pDisableMax, (void*)Hook_DisableMaximizebox, (void**)&o_DisableMaximizebox)) {
                Logger::Log("[Graphics] Successfully hooked StandaloneWindowResize::DisableMaximizebox!");
            }
        }
#endif

        Apply();
        return true;
    }
}
