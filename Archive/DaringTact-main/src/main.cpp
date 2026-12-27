#include <stdio.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include "platform.h"
#include "logger.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/il2cpp_utils.h"
#include "hook/detour.h"
#include "hooks/hooks.h"
#include "translation/translation_mgr.h"
#include "translation/texture_mgr.h"
#include "updater/ota_updater.h"
#include "config.h"
#include "plugin/plugin_mgr.h"

#ifdef _WIN32
#include "proxy/dxgi_proxy.h"
#include "gui/gui.h"

[[maybe_unused]] static HINSTANCE g_hInstance = nullptr;
#elif defined(__ANDROID__)
#include "gui/android_gui.h"
#include <sys/stat.h>
#endif

static std::atomic<bool> g_bInitialized = false;

void InitMod() {
    if (g_bInitialized.exchange(true)) return;

    Logger::InitSession(Config::GetModDirectory());
    Config::FlushPendingLogs();
    Log("[DaringTact] InitMod: Starting mod initialization...\n");

    Config::Load();
    OtaUpdater::Init();
#ifdef __ANDROID__
    AndroidGUI::Init();
#endif
    Translation::Init();

    ModuleHandle_t hGameAssembly = Il2Cpp::GetGameAssembly();
    if (!hGameAssembly) {
        Log("[DaringTact] Il2Cpp module not found in process memory!\n");
        return;
    }

    if (!Il2Cpp::Init()) {
        Log("[DaringTact] Failed to resolve Il2Cpp exports!\n");
        return;
    }

    Log("[DaringTact] Unpacking classes (if needed)...\n");
    Il2CppUtils::UnpackAll();

    Log("[DaringTact] Installing hooks...\n");
    Hooks::InstallAll();

    Log("[DaringTact] Initializing plugins...\n");
    PluginManager::Init();

    Log("[DaringTact] Mod successfully initialized!\n");
}

#ifdef _WIN32
static bool IsRunningAsProxy(HINSTANCE hInst) {
    char myPath[MAX_PATH] = { 0 };
    if (!GetModuleFileNameA(hInst, myPath, MAX_PATH)) return false;

    char exePath[MAX_PATH] = { 0 };
    if (!GetModuleFileNameA(nullptr, exePath, MAX_PATH)) return false;

    char* mySlash = strrchr(myPath, '\\');
    char* exeSlash = strrchr(exePath, '\\');
    if (!mySlash || !exeSlash) return false;

    if (_stricmp(mySlash + 1, "dxgi.dll") != 0) {
        return false;
    }

    *mySlash = '\0';
    *exeSlash = '\0';
    bool sameDir = (_stricmp(myPath, exePath) == 0);
    *mySlash = '\\';
    *exeSlash = '\\';

    return sameDir;
}

static DWORD WINAPI BootstrapInitThread(LPVOID lpParam) {
    HINSTANCE hInst = (HINSTANCE)lpParam;
    Log("[DaringTact] BootstrapInitThread: Started outside Loader Lock (TID=%u)\n", GetCurrentThreadId());

    if (!Proxy::Init()) {
        Log("[DaringTact] BootstrapInitThread: Proxy::Init FAILED!\n");
    }

    Config::Load();
    GUI::InitUser32Hooks();

    if (IsRunningAsProxy(hInst)) {
        Log("[DaringTact] Running as proxy dxgi.dll; swapchain hooks install via Proxy_CreateDXGIFactory*.\n");
        return 0;
    }

    Log("[DaringTact] Running as injected plugin; polling DXGI swapchain hook installation...\n");
    Sleep(50);

    bool dxgiHooked = false;
    for (int attempt = 1; attempt <= 30; ++attempt) {
        if (InitDxgiHooks()) {
            dxgiHooked = true;
            Log("[DaringTact] BootstrapInitThread: DXGI swapchain hooks installed successfully on attempt %d.\n", attempt);
            break;
        }
        Sleep(100);
    }

    if (!dxgiHooked) {
        Log("[DaringTact] BootstrapInitThread: Warning - Failed to install DXGI swapchain hooks after retries.\n");
    }

    return 0;
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
    switch (fdwReason) {
        case DLL_PROCESS_ATTACH: {
            g_hInstance = hinstDLL;
            DisableThreadLibraryCalls(hinstDLL);

            // Defer LoadLibrary, file I/O, and MinHook installation out of OS Loader Lock
            HANDLE hThread = CreateThread(nullptr, 0, BootstrapInitThread, (LPVOID)hinstDLL, 0, nullptr);
            if (hThread) {
                CloseHandle(hThread);
            }
            break;
        }
        case DLL_PROCESS_DETACH: {
            if (lpvReserved != nullptr) {
                // Process is terminating: worker threads may already be terminated by OS;
                // flush any uncontested queued dumps without touching FreeLibrary or MinHook.
                TextureManager::Shutdown(false);
            } else {
                Log("[DaringTact] DllMain: DLL_PROCESS_DETACH (dynamic unload)\n");
                PluginManager::Shutdown();
                TextureManager::Shutdown(true);
                GUI::Shutdown();
                Hook::DisableAll();
                Proxy::Shutdown();
            }
            break;
        }
    }
    return TRUE;
}

#else
// Android entry points
#include <pthread.h>
#include <unistd.h>
#include <dlfcn.h>

typedef Il2CppDomain* (*il2cpp_init_t)(const char*);
static il2cpp_init_t o_il2cpp_init = nullptr;

static Il2CppDomain* Hook_il2cpp_init(const char* domain_name) {
    Log("[DaringTact] Hook_il2cpp_init called with domain: %s\n", domain_name ? domain_name : "(null)");
    Il2CppDomain* domain = o_il2cpp_init(domain_name);
    Log("[DaringTact] il2cpp_init finished, domain: %p. Initializing mod...\n", domain);
    InitMod();
    return domain;
}

static void* AndroidInitWorker(void* arg) {
    Log("[DaringTact] Android worker started, waiting for libil2cpp.so...\n");
    void* handle = nullptr;
    while (true) {
        handle = dlopen("libil2cpp.so", RTLD_NOLOAD);
        if (handle != nullptr) {
            break;
        }
        usleep(5000); // 5ms
    }

    Log("[DaringTact] libil2cpp.so detected at %p!\n", handle);

    // IMPORTANT: Do NOT call il2cpp_domain_get() before il2cpp_init() has run!
    // Calling il2cpp_domain_get() before il2cpp_init() triggers Domain::GetCurrent()
    // while s_GlobalMetadata is still NULL, causing a SIGSEGV at offset 0x135.
    void* p_init = dlsym(handle, "il2cpp_init");
    if (p_init) {
        Log("[DaringTact] Installing hook on il2cpp_init (%p)...\n", p_init);
        Hook::CreateHook(p_init, (void*)Hook_il2cpp_init, (void**)&o_il2cpp_init);
        Log("[DaringTact] Hook on il2cpp_init installed successfully!\n");

        // Wait up to 30s for Hook_il2cpp_init to fire
        for (int i = 0; i < 300 && !g_bInitialized.load(); ++i) {
            usleep(100000); // 100ms
        }
        if (!g_bInitialized.load()) {
            Log("[DaringTact] Fallback timer elapsed, initializing mod...\n");
            InitMod();
        }
    } else {
        Log("[DaringTact] il2cpp_init symbol not found via dlsym, polling VM initialization...\n");
        typedef bool (*is_vm_thread_fn)(void*);
        auto p_is_vm = (is_vm_thread_fn)dlsym(handle, "il2cpp_is_vm_thread");

        // Wait up to 30s for Unity IL2CPP to be initialized
        for (int i = 0; i < 300 && !g_bInitialized.load(); ++i) {
            if (p_is_vm && p_is_vm(nullptr)) {
                Log("[DaringTact] Unity VM thread ready detected!\n");
                break;
            }
            usleep(100000); // 100ms
        }
        usleep(500000); // Extra 500ms safety buffer for metadata to settle
        if (!g_bInitialized.load()) {
            InitMod();
        }
    }
    return nullptr;
}

static std::atomic<bool> g_bWorkerStarted{false};

static void StartAndroidWorker() {
    if (g_bWorkerStarted.exchange(true)) return;
    pthread_t thread;
    pthread_create(&thread, nullptr, AndroidInitWorker, nullptr);
    pthread_detach(thread);
}

// JNI_OnLoad (for System.loadLibrary("daringtact") or smali injection)
extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void* reserved) {
    Log("[DaringTact] JNI_OnLoad triggered.\n");
    OtaUpdater::SetJavaVM(vm);
    StartAndroidWorker();
    return JNI_VERSION_1_6;
}

// Native constructor (runs automatically on dlopen, e.g. via Zygisk / patchelf)
__attribute__((constructor)) static void AndroidConstructor() {
    Log("[DaringTact] Android native library constructor called.\n");
    StartAndroidWorker();
}
#endif
