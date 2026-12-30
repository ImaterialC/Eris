#pragma once

#include "il2cpp/il2cpp_api.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace eris::hooks::monster {

enum class Return { Translated, Miss, Disabled, AllocationFailed };

enum class DbTable : uint8_t {
    Unknown = 0,
    UnitEnemyComment,
    EnemyCommentOverride,
    SkillDescription,
};

// Same FNV-1a over UTF-16 code units at both observation points. Never log text.
struct Sample {
    uint32_t hash = 2166136261u;
    int length = -1;
    int breaks = 0;
    const char* prefix = "other";
};

struct ProbeFilter {
    static constexpr size_t kMaxIds = 32;

    std::array<int32_t, kMaxIds> units{};
    std::array<int32_t, kMaxIds> enemies{};
    std::array<int32_t, kMaxIds> skills{};
    size_t unitCount = 0;
    size_t enemyCount = 0;
    size_t skillCount = 0;
    bool wildcard = true;
    bool truncated = false;

    static ProbeFilter Parse(std::string_view text);
    bool AllowsDialog(int32_t unitId, int32_t enemyId) const;
    bool AllowsDb(DbTable table, int32_t id) const;
};

struct OpenBudget {
    static constexpr size_t kMaxTrackedUnits = 16;
    static constexpr int kMaxOpensPerUnit = 2;
    static constexpr int kMaxTotalOpens = 32;

    struct Entry {
        int32_t unitId = 0;
        int opens = 0;
    };

    std::array<Entry, kMaxTrackedUnits> entries{};
    size_t entryCount = 0;
    int totalOpens = 0;
    bool budgetTruncated = false;

    bool Exhausted() const { return totalOpens >= kMaxTotalOpens; }
    bool TryAcquire(int32_t unitId, int& outOpen, bool& outNewlyTruncated);
};

struct DbRecord {
    DbTable table = DbTable::Unknown;
    int32_t id = 0;
    int32_t column = 0;
    Return outcome = Return::Disabled;
    Sample sample{};
    uint64_t seq = 0;
};

struct DbRingBuffer {
    static constexpr size_t kCapacity = 256;

    std::array<DbRecord, kCapacity> slots{};
    size_t writePos = 0;
    size_t count = 0;
    uint64_t nextSeq = 0;

    void Clear();
    void Push(DbTable table, int32_t id, int32_t column, Return outcome, const Sample& sample);
    size_t CollectMatches(int32_t unitId, int32_t enemyId, int32_t shadowUnitId,
                          const uint32_t* blockHashes, size_t blockHashCount,
                          DbRecord* out, size_t maxOut) const;
};

const char* TableName(DbTable table);
DbTable ClassifyDbCell(std::string_view table, int column);

// QA only. No hooks or per-dialog state until the Android startup gates pass.
// Empty traceFileContent enables wildcard capture for any opened boss/shadow.
bool Installed();
void InstallProbe(std::string_view traceFileContent = {}, bool diagnostics = true);
void PanelTick();
void ObserveReturn(std::string_view table, int id, int column,
                   const il2cpp::Il2CppString* value, Return outcome);

}  // namespace eris::hooks::monster
