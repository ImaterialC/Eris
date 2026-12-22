#pragma once

namespace UIHook {
    bool Install();
    void SetStoryLabels(void* textLabel, void* nameLabel);
    void ClearStoryLabels();
    void RequestRefreshLabels();
    void SyncUIFonts();
}
