#pragma once
#include "platform.h"
#include <stdint.h>

namespace Hook {
    bool Init();
    bool CreateHook(void* pTarget, void* pDetour, void** ppOriginal);
    bool RemoveHook(void* pTarget);
    bool EnableAll();
    bool DisableAll();
}
