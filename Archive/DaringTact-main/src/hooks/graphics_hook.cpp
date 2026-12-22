#include "graphics_hook.h"
#include "hook/detour.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/il2cpp_utils.h"
#include "config.h"
#include "logger.h"
#include <algorithm>
#include <atomic>
#include <stdio.h>

namespace GraphicsHook {
    typedef void (*SetTargetFrameRateFn)(int32_t value);
    static SetTargetFrameRateFn orig_set_targetFrameRate_call = nullptr;

    typedef int32_t (*GetTargetFrameRateFn)();
    static GetTargetFrameRateFn fn_get_targetFrameRate = nullptr;

    typedef void (*ChangeViewFn)(void* __this, int32_t nextViewId, void* viewParam, bool enableLoadBlock, const MethodInfo* method);
    static ChangeViewFn o_ViewManager_ChangeView = nullptr;

#ifdef _WIN32
    typedef void (*SetVSyncCountFn)(int32_t value);
    static SetVSyncCountFn o_set_vSyncCount = nullptr;

    typedef void (*DisableMaximizeboxFn)(void* __this);
    static DisableMaximizeboxFn o_DisableMaximizebox = nullptr;

    static void Hook_DisableMaximizebox(void* __this) {
        // Suppress DisableMaximizebox so maximize button remains enabled on Windows
    }
#endif

    static std::atomic<bool> g_isInBattle{ false };

    bool IsInBattle() {
        return g_isInBattle.load();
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
            snprintf(buf, sizeof(buf), "[Graphics] Battle ended (%s) -> Restoring 60 FPS for menus and stories.", source);
            Logger::Log(buf);
            Apply();
        }
    }

    static void Hook_ViewManager_ChangeView(void* __this, int32_t nextViewId, void* viewParam, bool enableLoadBlock, const MethodInfo* method) {
        const int32_t VIEW_BATTLE = 29; // eViewId.BATTLE
        if (nextViewId == VIEW_BATTLE) {
            NotifyBattleStarted("ViewManager.ChangeView -> BATTLE");
        } else if (g_isInBattle.load()) {
            NotifyBattleEnded("ViewManager.ChangeView -> Other");
        }

        if (o_ViewManager_ChangeView) {
            o_ViewManager_ChangeView(__this, nextViewId, viewParam, enableLoadBlock, method);
        }
    }

    void MaintainMenuFps() {
        if (g_isInBattle.load()) return;
        if (!Config::Current.fps_unlock) return;

        if (orig_set_targetFrameRate_call && fn_get_targetFrameRate) {
            int32_t current = fn_get_targetFrameRate();
            int32_t target = std::clamp(Config::Current.target_fps, 30, 60);
            if (current != target) {
                orig_set_targetFrameRate_call(target);
            }
        }
    }

    void Apply() {
        if (g_isInBattle.load()) {
            return;
        }

        if (Il2Cpp::il2cpp_thread_attach && Il2Cpp::il2cpp_domain_get) {
            Il2CppDomain* domain = Il2Cpp::il2cpp_domain_get();
            if (domain) {
                Il2Cpp::il2cpp_thread_attach(domain);
            }
        }

        if (orig_set_targetFrameRate_call) {
            int32_t fps = 30;
            if (Config::Current.fps_unlock) {
                fps = std::clamp(Config::Current.target_fps, 30, 60);
            }
            orig_set_targetFrameRate_call(fps);
            char buf[128];
            snprintf(buf, sizeof(buf), "[Graphics] Applied targetFrameRate: %d FPS (unlock: %d)", fps, Config::Current.fps_unlock ? 1 : 0);
            Logger::Log(buf);
        }

#ifdef _WIN32
        if (o_set_vSyncCount) {
            int vsync = Config::Current.vsync ? 1 : 0;
            o_set_vSyncCount(vsync);
        }
#endif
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

#ifdef _WIN32
        void* pSetVSyncCount = Il2Cpp::il2cpp_resolve_icall("UnityEngine.QualitySettings::set_vSyncCount(System.Int32)");
        if (pSetVSyncCount) {
            o_set_vSyncCount = (SetVSyncCountFn)pSetVSyncCount;
        }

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
