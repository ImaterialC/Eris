#include <stdio.h>
#include <atomic>
#include "platform.h"
#include "logger.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/il2cpp_utils.h"
#include "hook/detour.h"
#include "hooks/hooks.h"
#include "translation/translation_mgr.h"
#include "config.h"

#ifdef _WIN32
#include "proxy/dxgi_proxy.h"
#include "gui/gui.h"

static HINSTANCE g_hInstance = nullptr;
#endif

static std::atomic<bool> g_bInitialized = false;

void InitMod() {
    if (g_bInitialized.exchange(true)) return;

    Logger::InitSession(Config::GetModDirectory());
    Log("[DaringTact] InitMod: Starting mod initialization...\n");

    Config::Load();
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

static DWORD WINAPI PluginInitThread(LPVOID lpParam) {
    Log("[DaringTact] PluginInitThread: Background worker thread started (TID=%u)\n", GetCurrentThreadId());
    Sleep(50);

    bool dxgiHooked = false;
    for (int attempt = 1; attempt <= 30; ++attempt) {
        if (InitDxgiHooks()) {
            dxgiHooked = true;
            Log("[DaringTact] PluginInitThread: DXGI swapchain hooks installed successfully on attempt %d.\n", attempt);
            break;
        }
        Sleep(100);
    }

    if (!dxgiHooked) {
        Log("[DaringTact] PluginInitThread: Warning - Failed to install DXGI swapchain hooks after retries.\n");
    }

    return 0;
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
    switch (fdwReason) {
        case DLL_PROCESS_ATTACH: {
            g_hInstance = hinstDLL;
            DisableThreadLibraryCalls(hinstDLL);

            Log("[DaringTact] DllMain: DLL_PROCESS_ATTACH\n");

            if (!Proxy::Init()) {
                Log("[DaringTact] DllMain: Proxy::Init FAILED!\n");
                return FALSE;
            }

            Log("[DaringTact] DllMain: Proxy::Init succeeded.\n");

            Config::Load();
            GUI::InitUser32Hooks();

            if (IsRunningAsProxy(hinstDLL)) {
                Log("[DaringTact] Running as proxy dxgi.dll; hooks will install via Proxy_CreateDXGIFactory.\n");
            } else {
                Log("[DaringTact] Running as injected plugin; spawning PluginInitThread.\n");
                HANDLE hThread = CreateThread(nullptr, 0, PluginInitThread, nullptr, 0, nullptr);
                if (hThread) CloseHandle(hThread);
            }
            break;
        }
        case DLL_PROCESS_DETACH: {
            Log("[DaringTact] DllMain: DLL_PROCESS_DETACH\n");
            GUI::Shutdown();
            Hook::DisableAll();
            Proxy::Shutdown();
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

        // Fallback safety check: if il2cpp_init had already finished before our hook was placed,
        // wait 5 seconds and initialize if Hook_il2cpp_init hasn't fired.
        usleep(5000000); // 5s
        if (!g_bInitialized.load()) {
            Log("[DaringTact] Fallback timer elapsed (il2cpp_init already ran), initializing mod...\n");
            InitMod();
        }
    } else {
        Log("[DaringTact] Warning: il2cpp_init symbol not found via dlsym, waiting 5s for Unity init...\n");
        usleep(5000000); // 5s
        InitMod();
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
extern "C" __attribute__((visibility("default"))) int JNI_OnLoad(void* vm, void* reserved) {
    Log("[DaringTact] JNI_OnLoad triggered.\n");
    StartAndroidWorker();
    return 0x00010006; // JNI_VERSION_1_6
}

// Native constructor (runs automatically on dlopen, e.g. via Zygisk / patchelf)
__attribute__((constructor)) static void AndroidConstructor() {
    Log("[DaringTact] Android native library constructor called.\n");
    StartAndroidWorker();
}
#endif
