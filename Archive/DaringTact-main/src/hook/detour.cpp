#include "detour.h"
#include "logger.h"
#include "il2cpp/il2cpp_api.h"

#ifdef _WIN32
#include "minhook/MinHook.h"
#else
#include "dobby/include/dobby.h"
#endif

namespace Hook {
    static bool g_inited = false;

    bool Init() {
        if (g_inited) return true;
#ifdef _WIN32
        MH_STATUS s = MH_Initialize();
        if (s == MH_OK || s == MH_ERROR_ALREADY_INITIALIZED) {
            g_inited = true;
            return true;
        }
        Log("[DaringTact] MH_Initialize failed: %d\n", s);
        return false;
#else
        // Dobby requires no explicit initialization
        g_inited = true;
        Log("[DaringTact] Dobby hook engine initialized.\n");
        return true;
#endif
    }

    bool EnsureAddressDecrypted(void* pTarget) {
        if (!pTarget) return false;

#ifdef _WIN32
        MEMORY_BASIC_INFORMATION mi;
        if (VirtualQuery(pTarget, &mi, sizeof(mi))) {
            if (mi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) {
                return true;
            }
        }

        uintptr_t pageSize = 4096;
        uintptr_t mask = ~(pageSize - 1);
        uintptr_t uptr = (uintptr_t)pTarget;

        auto safeTouch = [](uintptr_t page) {
            if (!Il2Cpp::il2cpp_class_is_valuetype) return;
            __try {
                Il2Cpp::il2cpp_class_is_valuetype((Il2CppClass*)page);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        };

        safeTouch((uptr - 0x100) & mask);
        safeTouch(uptr & mask);
        safeTouch((uptr + 0x100) & mask);

        if (VirtualQuery(pTarget, &mi, sizeof(mi))) {
            if (mi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) {
                return true;
            }
            DWORD oldProt = 0;
            VirtualProtect(mi.BaseAddress, mi.RegionSize, PAGE_EXECUTE_READWRITE, &oldProt);
            return true;
        }
        return false;
#else
        // On Android, code memory is readable/executable by default.
        // If write permissions are needed for inline patching, Dobby handles mprotect internally.
        return true;
#endif
    }

    bool CreateHook(void* pTarget, void* pDetour, void** ppOriginal) {
        if (!pTarget || !pDetour) return false;
        if (!g_inited) Init();

        EnsureAddressDecrypted(pTarget);

#ifdef _WIN32
        MH_STATUS status = MH_CreateHook(pTarget, pDetour, ppOriginal);
        if (status != MH_OK) {
            Log("[DaringTact] MH_CreateHook failed with status %d on %p\n", (int)status, pTarget);
            return false;
        }

        status = MH_EnableHook(pTarget);
        if (status != MH_OK) {
            Log("[DaringTact] MH_EnableHook failed with status %d on %p\n", (int)status, pTarget);
            return false;
        }
        return true;
#else
        int ret = DobbyHook(pTarget, (void*)pDetour, (void**)ppOriginal);
        if (ret != 0) {
            Log("[DaringTact] DobbyHook failed with code %d on %p\n", ret, pTarget);
            return false;
        }
        return true;
#endif
    }

    bool RemoveHook(void* pTarget) {
#ifdef _WIN32
        return (MH_RemoveHook(pTarget) == MH_OK);
#else
        return (DobbyDestroy(pTarget) == 0);
#endif
    }

    bool EnableAll() {
#ifdef _WIN32
        return (MH_EnableHook(MH_ALL_HOOKS) == MH_OK);
#else
        return true;
#endif
    }

    bool DisableAll() {
#ifdef _WIN32
        return (MH_DisableHook(MH_ALL_HOOKS) == MH_OK);
#else
        return true;
#endif
    }
}
