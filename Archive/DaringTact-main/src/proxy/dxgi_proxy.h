#pragma once
#include "platform.h"

namespace Proxy {
    bool Init();
    void Shutdown();
}

bool InitDxgiHooks();
