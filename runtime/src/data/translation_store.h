#pragma once

#include "data/bundle_index.h"
#include "data/pack_manifest.h"
#include "data/text_settings.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace eris::data {

struct MasterTableEntry {
    std::string table_name;
    bool is_composite_pk = false;
};

struct StoryBlock {
    std::string name;
    std::string text;
    std::string trans_name;
    std::string trans_text;
    std::vector<std::string> choice_data_list;
};

struct StoryTimeline {
    int32_t story_id = 0;
    std::vector<StoryBlock> blocks;
};

class TranslationStore {
public:
    static constexpr size_t kMaxProvenanceEntries = 131072;

    static TranslationStore& Instance();

    TranslationStore() = default;
    ~TranslationStore();

    TranslationStore(const TranslationStore&) = delete;
    TranslationStore& operator=(const TranslationStore&) = delete;

    // Loads static translation assets and builds lazy story index from modDir.
    void LoadAll(const std::string& modDir);
    void StartAsyncLoad(const std::string& modDir);
    void WaitForLoad();
    bool IsLoaded() const { return loaded_.load(std::memory_order_acquire); }

    void Reset();

    // Pack metadata
    PackManifest GetPackManifest() const;

    // MasterDB
    bool TranslateMasterDB(const std::string& tableName,
                           const std::string& rowKey,
                           int32_t colIdx,
                           std::string& outTranslated) const;
    bool LoadMasterTablesOverlayJson(std::string_view jsonText, std::string* outError = nullptr);
    const std::unordered_map<std::string, MasterTableEntry>& GetMasterTableOverlays() const;
    size_t MasterEntryCount() const;

    // ConstText (excludes the 6 Japanese 50-on kana collation IDs)
    static bool IsCollationTextId(int32_t textId);
    bool HasConstText(int32_t textId) const;
    bool TranslateConstText(int32_t textId, std::string& outTranslated) const;
    size_t ConstTextCount() const;

    // UI Paths
    bool TranslateUIPath(const std::string& hierarchyPath,
                         const std::string& origJp,
                         std::string& outTranslated) const;
    size_t UIPathEntryCount() const;

    // Generic story fallback dictionary
    bool TranslateStoryFallback(const std::string& origJp, std::string& outTranslated) const;
    size_t StoryFallbackCount() const;

    // Lazy Story Timeline index & single-story cache
    bool HasStoryTimeline(int32_t storyId) const;
    bool LoadStoryTimeline(int32_t storyId);
    bool GetActiveStoryBlock(int32_t storyId,
                             size_t blockIndex,
                             std::string& outTransText,
                             std::string& outTransName) const;
    bool TranslateActiveStoryChoice(int32_t storyId,
                                    size_t blockIndex,
                                    size_t choiceIndex,
                                    std::string& outTransChoice) const;
    StoryTimeline ActiveStory() const;
    void ClearActiveStory();
    size_t IndexedStoryCount() const;

    // CJK-safe translation provenance tracking (bounded FIFO 64-bit FNV-1a set).
    void RecordTranslatedOutput(std::string_view translated);
    bool IsMonsterTranslation(std::string_view block, bool skill) const;
    bool WasTranslatedOutput(std::string_view candidate) const;

    // TextSettings
    bool GetTextSetting(std::string_view hierarchyPath, TextSetting& outSetting, std::string* matchedKey = nullptr) const;
    std::string GetGlobalFontName() const;
    bool HasTextSettings() const;

    // BundleIndex
    bool HasBundleOverride(std::string_view assetNameOrPath, std::string& outPath) const;
    bool IsCustomBundlePath(std::string_view path) const;
    size_t BundleKeyCount() const;

    // Optional missing-string dumper (active only when config.dump_missing_strings == true)
    void QueueDumpMaster(const std::string& tableName,
                         const std::string& rowKey,
                         int32_t colIdx,
                         const std::string& origJp);
    void QueueDumpConstText(int32_t textId, const std::string& origJp);
    void QueueDumpUIPath(const std::string& hierarchyPath, const std::string& origJp);
    void QueueDumpStoryLine(int32_t storyId, const std::string& speaker, const std::string& text);
    void FlushDumpsNow();

    // Direct JSON loaders (exposed for lean host unit testing)
    bool LoadMasterJson(std::string_view jsonText, std::string* outError = nullptr);
    bool LoadConstTextJson(std::string_view jsonText, std::string* outError = nullptr);
    bool LoadUIPathsJson(std::string_view jsonText, std::string* outError = nullptr);
    bool LoadStoryDictJson(std::string_view jsonText, std::string* outError = nullptr);
    bool LoadStoryIndexJson(std::string_view jsonText,
                            const std::string& storiesDir,
                            std::string* outError = nullptr);
    static bool ParseStoryTimelineJson(std::string_view jsonText,
                                       int32_t fallbackStoryId,
                                       StoryTimeline& outTimeline,
                                       std::string* outError = nullptr);

private:
    struct StoryPackEntry {
        int32_t id;
        uint32_t length;
        uint64_t offset;
    };
    bool IndexStoryPack(const std::string& path);
    const StoryPackEntry* FindPackedStory(int32_t id) const;  // Caller holds mutex_.
    void IndexLooseStories(const std::string& storiesDir);
    void IndexStoriesDirectory(const std::string& storiesDir);
    void EnsureDumpThreadStarted();
    void DumpLoop();

    using MasterTableData = std::unordered_map<std::string, std::unordered_map<int32_t, std::string>>;
    using UIPathData = std::unordered_map<std::string, std::unordered_map<std::string, std::string>>;

    mutable std::shared_mutex mutex_;
    std::string modDir_;
    std::string dumpsDir_;
    PackManifest packManifest_;

    std::unordered_map<std::string, MasterTableData> master_;
    std::unordered_map<std::string, MasterTableEntry> masterTableOverlays_;
    size_t masterEntryCount_ = 0;

    std::unordered_map<int32_t, std::string> constText_;
    UIPathData uiPaths_;
    size_t uiPathEntryCount_ = 0;
    std::unordered_map<std::string, std::string> storyFallback_;

    std::unordered_map<int32_t, std::string> storyPathIndex_;
    std::string storyPackPath_;
    std::vector<StoryPackEntry> storyPackEntries_;
    StoryTimeline activeStory_;

    TextSettings textSettings_;
    BundleIndex bundleIndex_;

    // Bounded FIFO provenance hash set (FNV-1a 64-bit)
    mutable std::shared_mutex provenanceMutex_;
    std::unordered_set<uint64_t> monsterComments_, monsterSkills_;
    std::unordered_set<uint64_t> provenanceSet_;
    std::vector<uint64_t> provenanceRing_;
    size_t provenanceCursor_ = 0;

    // Async load state
    std::atomic<bool> loaded_{false};
    std::mutex loadMutex_;
    std::condition_variable loadCv_;
    std::thread loadThread_;
    bool loadThreadRunning_ = false;

    // Optional missing-string dump queues
    std::mutex dumpMutex_;
    std::condition_variable dumpCv_;
    std::thread dumpThread_;
    bool dumpThreadRunning_ = false;
    bool dumpStop_ = false;
    bool dumpDirty_ = false;
    std::map<std::string, std::map<std::string, std::map<int32_t, std::string>>> dumpedMaster_;
    std::map<int32_t, std::string> dumpedConstText_;
    std::map<std::string, std::map<std::string, std::string>> dumpedUIPaths_;
    std::map<int32_t, std::vector<std::pair<std::string, std::string>>> dumpedStories_;
};

}  // namespace eris::data
