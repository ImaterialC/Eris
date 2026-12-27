#pragma once
#include <string>
#include <vector>
#include <cstdint>

namespace UIHook {
    struct InspectorLabelEntry {
        std::string hierarchyPath;
        std::string origJpText;
        std::string currentText;
        int32_t origFontSize = 24;
        int32_t curFontSize = 24;
        int32_t origOverflow = 0;
        int32_t curOverflow = 0;
        int32_t origMaxLines = 0;
        int32_t curMaxLines = 0;
        int32_t width = 0;
        int32_t height = 0;
        float offsetX = 0.0f;
        float offsetY = 0.0f;
    };

    bool Install();
    void SetStoryLabels(void* textLabel, void* nameLabel);
    void AddStoryLabel(void* label);
    void ClearStoryLabels();
    void SetSubtitleLabels(void* subLabel, void* overrideLabel, void* useLabel);
    void ClearSubtitleLabels();
    void EnsureSubtitleLabelTranslated(void* label, int32_t cueIdx = -1, float cueTime = -1.0f, bool forceCueFallback = false);
    void LogSubtitleLabelDiagnostics(const char* tag, void* label);
    void StartMovieSubtitleTracking(int movieId, void* label, void* movieMgr, void* subMgr, uint32_t playerHandle = 0);
    void StopMovieSubtitleTracking();
    void TickMovieSubtitles();
    void RequestRefreshLabels();
    void SyncUIFonts();
    std::vector<InspectorLabelEntry> GetRecentInspectorLabels();
}
