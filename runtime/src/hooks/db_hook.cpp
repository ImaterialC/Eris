#include "hooks/db_hook.h"
#include "hooks/monster_probe.h"

#include "core/config.h"
#include "core/logger.h"
#include "core/text_utils.h"
#include "core/utf.h"
#include "data/translation_store.h"
#include "hook/hook_engine.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/master_tables.inl"

#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace eris::hooks::db {

namespace {

using namespace il2cpp;

struct MasterTableInfo {
    std::string tableName;
    bool isCompositePK = false;
};

struct QueryState {
    std::string tableName;
    bool isCompositePK = false;
    int32_t col0 = 0;
    int32_t col1 = 0;
    bool hasCol0 = false;
    bool hasCol1 = false;
    int32_t boundId0 = 0;
    int32_t boundId1 = 0;
    bool hasBoundId0 = false;
    bool hasBoundId1 = false;
};

std::unordered_map<std::string, MasterTableInfo> g_tableHashMap;
std::unordered_map<void*, QueryState> g_activeQueries;
std::mutex g_queryMutex;

using QuerySetupFn = void (*)(Il2CppObject* self, Il2CppObject* conn, Il2CppString* sql, const void* method);
using ConnectionQueryFn = Il2CppObject* (*)(Il2CppObject* self, Il2CppString* sql, const void* method);
using QueryStepFn = bool (*)(Il2CppObject* self, const void* method);
using QueryDisposeFn = void (*)(Il2CppObject* self, const void* method);
using QueryGetIntFn = int32_t (*)(Il2CppObject* self, int32_t idx, const void* method);
using QueryGetTextFn = Il2CppString* (*)(Il2CppObject* self, int32_t idx, const void* method);
using PreparedQueryBindIntFn = bool (*)(Il2CppObject* self, int32_t idx, int32_t value, const void* method);
using PreparedQueryResetFn = bool (*)(Il2CppObject* self, const void* method);
using ConnectionOpenFn = bool (*)(Il2CppObject* self, Il2CppString* fileName, Il2CppString* vfsName,
                                  Il2CppObject* key, int32_t cipherType, const void* method);

QuerySetupFn o_Query_Setup = nullptr;
QuerySetupFn o_Query_Ctor = nullptr;
QuerySetupFn o_PreparedQuery_Ctor = nullptr;
ConnectionQueryFn o_Connection_Query = nullptr;
ConnectionQueryFn o_Connection_PreparedQuery = nullptr;
QueryStepFn o_Query_Step = nullptr;
QueryDisposeFn o_Query_Dispose = nullptr;
QueryGetTextFn o_Query_GetText = nullptr;
PreparedQueryBindIntFn o_PreparedQuery_BindInt = nullptr;
PreparedQueryResetFn o_PreparedQuery_Reset = nullptr;
ConnectionOpenFn o_Connection_Open = nullptr;

// IMPORTANT: Never inline-hook Sqlite3Plugin.Query.GetInt — call directly by resolved address.
QueryGetIntFn p_Query_GetInt = nullptr;

void RebuildTableHashMap() {
    g_tableHashMap.clear();
    const size_t baseCount = sizeof(MASTER_TABLE_DEFS) / sizeof(MASTER_TABLE_DEFS[0]);
    const auto& overlays = data::TranslationStore::Instance().GetMasterTableOverlays();
    g_tableHashMap.reserve(baseCount + overlays.size());

    for (size_t i = 0; i < baseCount; ++i) {
        g_tableHashMap[MASTER_TABLE_DEFS[i].v1_hash] = MasterTableInfo{
            MASTER_TABLE_DEFS[i].table_name,
            MASTER_TABLE_DEFS[i].is_composite_pk,
        };
    }
    for (const auto& [hashKey, info] : overlays) {
        g_tableHashMap[hashKey] = MasterTableInfo{info.table_name, info.is_composite_pk};
    }
}

bool IsPhysicalHash(const std::string& s) {
    const auto split = s.find('_');
    constexpr auto letters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    if (split == std::string::npos || !split || s.size() - split != 65 ||
        s.find_first_of(letters) != 0) return false;
    return s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == split &&
           s.find_first_not_of("0123456789abcdef", split + 1) == std::string::npos;
}

void RegisterQueryFromSql(Il2CppObject* queryObj, Il2CppString* sql) {
    if (!queryObj) return;
    const auto hash = sql && sql->length > 0
        ? text::ExtractTableNameFromSql(api::StringToUtf8(sql)) : std::string{};
    bool warn = false;
    {
        std::lock_guard<std::mutex> lock(g_queryMutex);
        auto it = g_tableHashMap.find(hash);
        if (it != g_tableHashMap.end()) {
            QueryState state;
            state.tableName = it->second.tableName;
            state.isCompositePK = it->second.isCompositePK;
            g_activeQueries[queryObj] = std::move(state);
        } else {
            g_activeQueries.erase(queryObj);
            static std::unordered_set<std::string> misses;
            warn = misses.size() < 8 && IsPhysicalHash(hash) && misses.insert(hash).second;
        }
    }
    if (warn) log::Warn("Unmapped MasterDB table %s", hash.c_str());
}

void Hook_Query_Setup(Il2CppObject* self, Il2CppObject* conn, Il2CppString* sql, const void* method) {
    if (o_Query_Setup) o_Query_Setup(self, conn, sql, method);
    RegisterQueryFromSql(self, sql);
}

void Hook_Query_Ctor(Il2CppObject* self, Il2CppObject* conn, Il2CppString* sql, const void* method) {
    if (o_Query_Ctor) o_Query_Ctor(self, conn, sql, method);
    RegisterQueryFromSql(self, sql);
}

void Hook_PreparedQuery_Ctor(Il2CppObject* self, Il2CppObject* conn, Il2CppString* sql, const void* method) {
    if (o_PreparedQuery_Ctor) o_PreparedQuery_Ctor(self, conn, sql, method);
    RegisterQueryFromSql(self, sql);
}

Il2CppObject* Hook_Connection_Query(Il2CppObject* self, Il2CppString* sql, const void* method) {
    Il2CppObject* q = o_Connection_Query ? o_Connection_Query(self, sql, method) : nullptr;
    if (q) RegisterQueryFromSql(q, sql);
    return q;
}

Il2CppObject* Hook_Connection_PreparedQuery(Il2CppObject* self, Il2CppString* sql, const void* method) {
    Il2CppObject* pq = o_Connection_PreparedQuery ? o_Connection_PreparedQuery(self, sql, method) : nullptr;
    if (pq) RegisterQueryFromSql(pq, sql);
    return pq;
}

bool Hook_PreparedQuery_BindInt(Il2CppObject* self, int32_t idx, int32_t value, const void* method) {
    if (self && (idx == 1 || idx == 2)) {
        std::lock_guard<std::mutex> lock(g_queryMutex);
        auto it = g_activeQueries.find(self);
        if (it != g_activeQueries.end()) {
            if (idx == 1) {
                it->second.boundId0 = value;
                it->second.hasBoundId0 = true;
            } else {
                it->second.boundId1 = value;
                it->second.hasBoundId1 = true;
            }
        }
    }
    return o_PreparedQuery_BindInt ? o_PreparedQuery_BindInt(self, idx, value, method) : false;
}

bool Hook_PreparedQuery_Reset(Il2CppObject* self, const void* method) {
    if (self) {
        std::lock_guard<std::mutex> lock(g_queryMutex);
        auto it = g_activeQueries.find(self);
        if (it != g_activeQueries.end()) {
            it->second.hasCol0 = false;
            it->second.hasCol1 = false;
            it->second.col0 = 0;
            it->second.col1 = 0;
        }
    }
    return o_PreparedQuery_Reset ? o_PreparedQuery_Reset(self, method) : false;
}

bool Hook_Query_Step(Il2CppObject* self, const void* method) {
    const bool hasRow = o_Query_Step ? o_Query_Step(self, method) : false;
    if (self) {
        std::lock_guard<std::mutex> lock(g_queryMutex);
        auto it = g_activeQueries.find(self);
        if (it != g_activeQueries.end()) {
            it->second.hasCol0 = false;
            it->second.hasCol1 = false;
            it->second.col0 = 0;
            it->second.col1 = 0;
        }
    }
    return hasRow;
}

void Hook_Query_Dispose(Il2CppObject* self, const void* method) {
    if (self) {
        std::lock_guard<std::mutex> lock(g_queryMutex);
        g_activeQueries.erase(self);
    }
    if (o_Query_Dispose) o_Query_Dispose(self, method);
}

Il2CppString* Hook_Query_GetText(Il2CppObject* self, int32_t idx, const void* method) {
    Il2CppString* result = o_Query_GetText ? o_Query_GetText(self, idx, method) : nullptr;
    if (!result || result->length <= 0 || !self) {
        return result;
    }

    std::string tableName;
    bool isCompositePK = false;
    int32_t col0 = 0;
    int32_t col1 = 0;
    bool needCol0 = false;
    bool needCol1 = false;

    {
        std::lock_guard<std::mutex> lock(g_queryMutex);
        auto it = g_activeQueries.find(self);
        if (it == g_activeQueries.end()) return result;
        tableName = it->second.tableName;
        isCompositePK = it->second.isCompositePK;
        if (it->second.hasCol0) {
            col0 = it->second.col0;
        } else {
            needCol0 = true;
        }
        if (isCompositePK) {
            if (it->second.hasCol1) {
                col1 = it->second.col1;
            } else {
                needCol1 = true;
            }
        }
    }

    if (needCol0 && p_Query_GetInt) {
        col0 = p_Query_GetInt(self, 0, nullptr);
        std::lock_guard<std::mutex> lock(g_queryMutex);
        auto it = g_activeQueries.find(self);
        if (it != g_activeQueries.end()) {
            if (col0 == 0 && it->second.hasBoundId0) col0 = it->second.boundId0;
            it->second.col0 = col0;
            it->second.hasCol0 = true;
        }
    }

    if (isCompositePK && needCol1 && p_Query_GetInt) {
        col1 = p_Query_GetInt(self, 1, nullptr);
        std::lock_guard<std::mutex> lock(g_queryMutex);
        auto it = g_activeQueries.find(self);
        if (it != g_activeQueries.end()) {
            if (col1 == 0 && it->second.hasBoundId1) col1 = it->second.boundId1;
            it->second.col1 = col1;
            it->second.hasCol1 = true;
        }
    }

    if (col0 <= 0) return result;

    // Preserve unit_data column 2 (Japanese 50-on kana collation sort key).
    if (tableName == "unit_data" && idx == 2) return result;

    const auto cfg = config::Snapshot();
    const std::string rowKey = isCompositePK
        ? (std::to_string(col0) + "_" + std::to_string(col1))
        : std::to_string(col0);

    auto& store = data::TranslationStore::Instance();
    auto outcome = monster::Return::Disabled;
    if (cfg.enable_master_translation) {
        outcome = monster::Return::Miss;
        std::string translated;
        if (store.TranslateMasterDB(tableName, rowKey, idx, translated)) {
            if (Il2CppString* trStr = api::Utf8ToString(translated)) {
                store.RecordTranslatedOutput(translated);
                monster::ObserveReturn(tableName, col0, idx, trStr, monster::Return::Translated);
                return trStr;
            }
            outcome = monster::Return::AllocationFailed;
        }
    }

    monster::ObserveReturn(tableName, col0, idx, result, outcome);
    if (cfg.dump_missing_strings) {
        const std::string orig = api::StringToUtf8(result);
        if (!orig.empty() && utf::ContainsJapanese(orig)) {
            store.QueueDumpMaster(tableName, rowKey, idx, orig);
        }
    }

    return result;
}

bool Hook_Connection_Open(Il2CppObject* self, Il2CppString* fileName, Il2CppString* vfsName,
                          Il2CppObject* key, int32_t cipherType, const void* method) {
    if (fileName) {
        log::Debug("[DB] Opening SQLite DB: %s", api::StringToUtf8(fileName).c_str());
    }
    return o_Connection_Open ? o_Connection_Open(self, fileName, vfsName, key, cipherType, method) : false;
}

}  // namespace

bool Install() {
    RebuildTableHashMap();
    log::Info("[DB] Loaded %zu MasterDB table hash mappings.", g_tableHashMap.size());

    p_Query_GetInt = reinterpret_cast<QueryGetIntFn>(
        api::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Query", "GetInt", 1));

    hook::Install(api::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Query", "_Setup", 2),
                  reinterpret_cast<void*>(&Hook_Query_Setup), reinterpret_cast<void**>(&o_Query_Setup),
                  "Sqlite3Plugin.Query._Setup");
    hook::Install(api::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Query", ".ctor", 2),
                  reinterpret_cast<void*>(&Hook_Query_Ctor), reinterpret_cast<void**>(&o_Query_Ctor),
                  "Sqlite3Plugin.Query..ctor");
    hook::Install(api::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "PreparedQuery", ".ctor", 2),
                  reinterpret_cast<void*>(&Hook_PreparedQuery_Ctor), reinterpret_cast<void**>(&o_PreparedQuery_Ctor),
                  "Sqlite3Plugin.PreparedQuery..ctor");
    hook::Install(api::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Connection", "Query", 1),
                  reinterpret_cast<void*>(&Hook_Connection_Query), reinterpret_cast<void**>(&o_Connection_Query),
                  "Sqlite3Plugin.Connection.Query");
    hook::Install(api::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Connection", "PreparedQuery", 1),
                  reinterpret_cast<void*>(&Hook_Connection_PreparedQuery), reinterpret_cast<void**>(&o_Connection_PreparedQuery),
                  "Sqlite3Plugin.Connection.PreparedQuery");
    hook::Install(api::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "PreparedQuery", "BindInt", 2),
                  reinterpret_cast<void*>(&Hook_PreparedQuery_BindInt), reinterpret_cast<void**>(&o_PreparedQuery_BindInt),
                  "Sqlite3Plugin.PreparedQuery.BindInt");
    hook::Install(api::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "PreparedQuery", "Reset", 0),
                  reinterpret_cast<void*>(&Hook_PreparedQuery_Reset), reinterpret_cast<void**>(&o_PreparedQuery_Reset),
                  "Sqlite3Plugin.PreparedQuery.Reset");
    hook::Install(api::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Query", "Step", 0),
                  reinterpret_cast<void*>(&Hook_Query_Step), reinterpret_cast<void**>(&o_Query_Step),
                  "Sqlite3Plugin.Query.Step");
    hook::Install(api::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Query", "Dispose", 0),
                  reinterpret_cast<void*>(&Hook_Query_Dispose), reinterpret_cast<void**>(&o_Query_Dispose),
                  "Sqlite3Plugin.Query.Dispose");
    hook::Install(api::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Connection", "Open", 4),
                  reinterpret_cast<void*>(&Hook_Connection_Open), reinterpret_cast<void**>(&o_Connection_Open),
                  "Sqlite3Plugin.Connection.Open");

    const bool ok = hook::Install(
        api::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Query", "GetText", 1),
        reinterpret_cast<void*>(&Hook_Query_GetText), reinterpret_cast<void**>(&o_Query_GetText),
        "Sqlite3Plugin.Query.GetText");

    return ok;
}

}  // namespace eris::hooks::db
