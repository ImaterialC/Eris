#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include <set>
#include <shared_mutex>
#include <mutex>
#include "il2cpp/il2cpp_api.h"

namespace Translation {
    bool Init();
    void Reload();

    // Story lifecycle hooks
    void OnStoryStart(int32_t storyId);
    void OnStoryFinish();
    int32_t GetActiveStoryId();
    void SetActiveStoryTitle(const std::string& title);
    void SetPlayerName(const std::string& name);
    std::string GetPlayerName();
    bool TryTranslateJapaneseStoryHeading(const std::string& input, std::string& outTranslated);
    std::string ReplaceString(std::string subject, const std::string& search, const std::string& replace);
    std::string StripRubyAndTags(const std::string& input, std::string* outColorPrefix = nullptr);
    std::string StripRubyOnly(const std::string& input);
    std::string NormalizeStoryNewlines(const std::string& input);
    bool IsUntranslatedJapaneseStoryField(const std::string& text);

    // Lookups
    bool TranslateText(const std::string& original, std::string& translated);
    bool TranslateStory(const std::string& original, std::string& translated);
    bool TranslateStoryBlock(const std::string& origText, const std::string& origName,
                             std::string& transText, std::string& transName);
    bool TranslateStoryChoice(int index, const std::string& original, std::string& translated);

    // ConstText ID lookups & dumping (Stage 2)
    bool TranslateConstText(int32_t textId, std::string& outText);
    void DumpConstText(int32_t textId, const std::string& origText);
    size_t GetLoadedConstTextCount();

    // MasterDB ID-based lookups & dumping (Stage 3)
    bool TranslateMasterDB(const std::string& tableName, const std::string& rowKey, int32_t colIdx, const std::string& origText, std::string& outTranslated);
    void DumpMasterDB(const std::string& tableName, const std::string& rowKey, int32_t colIdx, const std::string& origText);
    void FlushDumpedMasterDB();
    size_t GetLoadedMasterDBCount();
    size_t GetLoadedMasterDBTableCount();

    // Component Hierarchy Path UI lookups & dumping (Stage 4)
    bool TranslateUIPath(const std::string& hierarchyPath, const std::string& origText, std::string& outTranslated);
    bool TryTranslateWithBBCode(const std::string& hierarchyPath, const std::string& origText, std::string& outTranslated);
    void DumpUIPath(const std::string& hierarchyPath, const std::string& origText);
    void FlushDumpedUIPaths();
    void MarkKnownDynamicString(const std::string& text);
    bool IsKnownDynamicString(const std::string& text);
    size_t GetLoadedUIPathCount();
    size_t GetLoadedUIPathNodeCount();

    // ========================================================================
    // Movie Subtitle Translation (Issue C, Zero PCRE2)
    // ========================================================================
    struct MovieSubtitleCue {
        int index = 0;
        float start_time = 0.0f;
        float end_time = 0.0f;
        std::string text;
    };

    void LoadMovieSubtitles(const std::string& directoryPath = "");
    void SetActiveMovieId(int movieId);
    void SetActiveMovieId(const std::string& movieId);
    int GetActiveMovieId();
    bool HasMovieSubtitles(int movieId = 0);
    bool HasMovieSubtitles(const std::string& movieId);
    bool GetMovieSubtitleCues(int movieId, std::vector<MovieSubtitleCue>& outCues);
    bool TranslateMovieSubtitle(int movieId, int cueIndex, float cueStartTime, const std::string& origText, std::string& out);
    bool TranslateMovieSubtitle(const std::string& origText, size_t cueIndexHint, std::string& outTranslated, size_t* outMatchedCueIndex = nullptr);
    size_t GetLoadedMovieSubtitleCount();
    size_t GetLoadedMovieCueCount();

    // Direct Story Timeline access for in-memory script pre-translation and instant dumping (Stage 1)
    bool HasStoryTimeline(int32_t storyId);
    bool GetStoryTimelineBlock(int32_t storyId, size_t blockIdx, std::string& outTransText, std::string& outTransName);
    bool MatchStoryTimelinePage(int32_t storyId, size_t pageIdxHint, size_t totalPages,
                                const std::string& origText, const std::string& origName,
                                std::string& outTransText, std::string& outTransName,
                                size_t* outMatchedIdx = nullptr);
    bool TranslateTimelineChoice(int32_t storyId, size_t blockIdx, size_t choiceIdx, const std::string& origChoice, std::string& outTransChoice);
    void SaveFullStoryTimeline(int32_t storyId, const std::string& storyTitle, const std::vector<std::pair<std::string, std::string>>& pages, const std::vector<std::vector<std::string>>& choices);
    void RegisterActiveStoryPair(const std::string& japanese, const std::string& english, bool isName = false);

    // Structured JSON dumpers
    void DumpStoryBlock(const std::string& speakerName, const std::string& text);
    void DumpStoryChoice(const std::string& choiceText);

    size_t GetLoadedStoryCount();
    size_t GetLoadedStoryTimelineCount();

    // Runtime Text Debugger (F1 Menu)
    struct TextDebugEntry {
        uint64_t seq = 0;
        std::string timestamp;
        std::string section;     // "UI" or "Story"
        std::string sourceType;  // "UIPath", "UIPath(*)", "ConstText", "MasterDB", "StoryTimeline", "StoryDict", "MovieSubtitle", "Untranslated"
        std::string context;
        std::string original;
        std::string translated;
        std::string sourceFile;
        int32_t sourceLine = 0;
        bool matched = false;
    };

    void RecordTextDebug(const std::string& section, const std::string& sourceType,
                         const std::string& context, const std::string& original,
                         const std::string& translated, const std::string& sourceFile,
                         int32_t sourceLine, bool matched);
    std::vector<TextDebugEntry> GetTextDebugHistory(const std::string& sectionFilter = "");
    void ClearTextDebugHistory();
    void SetTextDebugEnabled(bool enabled);
    bool IsTextDebugEnabled();
    int32_t ResolveDebugEntrySourceLine(uint64_t seq);
}
