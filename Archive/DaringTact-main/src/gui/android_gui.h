#pragma once

#ifdef __ANDROID__
#include <jni.h>

namespace AndroidGUI {
    void Init(JavaVM* vm = nullptr);
    void ToggleMenu();
    bool IsMenuOpen();
    void UpdateFloatingBadgeVisibility();
    void RefreshGuiStatus();
}
#endif
