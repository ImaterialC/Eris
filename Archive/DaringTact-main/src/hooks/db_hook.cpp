#include "db_hook.h"
#include "hook/detour.h"
#include "il2cpp/il2cpp_utils.h"
#include "il2cpp/master_tables.inl"
#include "translation/translation_mgr.h"
#include "config.h"
#include "logger.h"
#include <stdio.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <atomic>
#include <mutex>

namespace DBHook {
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

    struct MasterCellOrigin {
        void* expectedHiddenValue = nullptr;
        std::string tableName;
        std::string rowKey;
        int32_t colIdx = 0;
        std::string originalText;
    };

    struct PendingMasterCell {
        Il2CppString* returnedStrPtr = nullptr;
        std::string tableName;
        std::string rowKey;
        int32_t colIdx = 0;
        std::string originalText;
    };

    static std::unordered_map<std::string, MasterTableInfo> s_tableHashToInfo;
    static std::unordered_map<void*, QueryState> s_activeQueries;
    static std::mutex s_queryMutex;

    // Live hot-reload support: maps cached ObscuredString* instances back to their (tableName, rowKey, colIdx)
    static std::unordered_map<void*, MasterCellOrigin> s_obscuredCells;
    static std::mutex s_obscuredCellsMutex;
    static thread_local std::vector<PendingMasterCell> t_pendingRowCells;
    static thread_local int t_inObscuredFromStr = 0;

    typedef void (*QuerySetupFn)(Il2CppObject* this_ptr, Il2CppObject* conn, Il2CppString* sql, const void* method);
    static QuerySetupFn o_Query_Setup = nullptr;
    static QuerySetupFn o_Query_Ctor = nullptr;
    static QuerySetupFn o_PreparedQuery_Ctor = nullptr;

    typedef Il2CppObject* (*ConnectionQueryFn)(Il2CppObject* this_ptr, Il2CppString* sql, const void* method);
    static ConnectionQueryFn o_Connection_Query = nullptr;
    static ConnectionQueryFn o_Connection_PreparedQuery = nullptr;

    typedef bool (*QueryStepFn)(Il2CppObject* this_ptr, const void* method);
    static QueryStepFn o_Query_Step = nullptr;

    typedef void (*QueryDisposeFn)(Il2CppObject* this_ptr, const void* method);
    static QueryDisposeFn o_Query_Dispose = nullptr;

    typedef int32_t (*QueryGetIntFn)(Il2CppObject* this_ptr, int32_t idx, const void* method);
    static QueryGetIntFn o_Query_GetInt = nullptr;

    typedef Il2CppString* (*QueryGetTextFn)(Il2CppObject* this_ptr, int32_t idx, const void* method);
    static QueryGetTextFn o_Query_GetText = nullptr;

    typedef bool (*PreparedQueryBindIntFn)(Il2CppObject* this_ptr, int32_t idx, int32_t iValue, const void* method);
    static PreparedQueryBindIntFn o_PreparedQuery_BindInt = nullptr;

    typedef bool (*PreparedQueryResetFn)(Il2CppObject* this_ptr, const void* method);
    static PreparedQueryResetFn o_PreparedQuery_Reset = nullptr;

    typedef bool (*ConnectionOpenFn)(Il2CppObject* this_ptr, Il2CppString* fileName, Il2CppString* vfsName, Il2CppObject* key, int32_t cipherType, const void* method);
    static ConnectionOpenFn o_Connection_Open = nullptr;

    // ObscuredString hooks (preserving IL2CPP MethodInfo* in 2nd arg RDX)
    typedef Il2CppObject* (*ObscuredStringFromStrFn)(Il2CppString* str, void* method);
    static ObscuredStringFromStrFn o_ObscuredString_FromStr1 = nullptr;
    static ObscuredStringFromStrFn o_ObscuredString_FromStr2 = nullptr;

    typedef Il2CppString* (*ObscuredStringToStrFn)(Il2CppObject* obs, void* method);
    static ObscuredStringToStrFn o_ObscuredString_ToStrStatic1 = nullptr;
    static ObscuredStringToStrFn o_ObscuredString_ToStrStatic2 = nullptr;
    static ObscuredStringToStrFn o_ObscuredString_ToString = nullptr;
    static ObscuredStringToStrFn o_ObscuredString_InternalDecrypt = nullptr;

    static inline void* ReadHiddenValue(void* obsPtr) {
        if (!obsPtr || (uintptr_t)obsPtr < 0x10000) return nullptr;
        static std::atomic<size_t> s_hiddenValOff{0};
        static std::once_flag s_hiddenOnce;
        std::call_once(s_hiddenOnce, [obsPtr]() {
            size_t off = 0x18;
            if (Il2Cpp::il2cpp_object_get_class && Il2Cpp::il2cpp_class_get_field_from_name && Il2Cpp::il2cpp_field_get_offset) {
                Il2CppClass* klass = Il2Cpp::il2cpp_object_get_class((Il2CppObject*)obsPtr);
                if (klass) {
                    if (FieldInfo* f = Il2Cpp::il2cpp_class_get_field_from_name(klass, "hiddenValue")) {
                        off = Il2Cpp::il2cpp_field_get_offset(f);
                    }
                }
            }
            s_hiddenValOff.store(off, std::memory_order_release);
        });
        size_t off = s_hiddenValOff.load(std::memory_order_acquire);
        void* val = nullptr;
        return SafeReadPtr((const void*)((uintptr_t)obsPtr + off), &val) ? val : nullptr;
    }

    static constexpr size_t kObscuredCellsHardCap = 32768;

    static Il2CppString* ResolveTrackedObscuredString(void* obsPtr) {
        if (!obsPtr || (uintptr_t)obsPtr < 0x10000) return nullptr;

        void* currentHidden = ReadHiddenValue(obsPtr);
        if (!currentHidden) return nullptr;

        MasterCellOrigin cell;
        {
            std::lock_guard<std::mutex> lock(s_obscuredCellsMutex);
            auto it = s_obscuredCells.find(obsPtr);
            if (it == s_obscuredCells.end()) {
                return nullptr;
            }
            if (it->second.expectedHiddenValue != currentHidden) {
                s_obscuredCells.erase(it);
                return nullptr;
            }
            cell = it->second;
        }

        if (Config::Current.enable_master_translation) {
            std::string translated;
            if (Translation::TranslateMasterDB(cell.tableName, cell.rowKey, cell.colIdx, cell.originalText, translated)) {
                Il2CppString* trStr = Il2CppUtils::Utf8ToIl2CppString(translated);
                if (trStr) return trStr;
            }
        }

        return Il2CppUtils::Utf8ToIl2CppString(cell.originalText);
    }

    static void HandleObscuredStringCreated(Il2CppObject* obs, Il2CppString* str) {
        if (!obs || (uintptr_t)obs < 0x10000) return;

        if (str && !t_pendingRowCells.empty()) {
            for (auto it = t_pendingRowCells.begin(); it != t_pendingRowCells.end(); ++it) {
                if (it->returnedStrPtr == str) {
                    void* hiddenVal = ReadHiddenValue(obs);
                    if (hiddenVal) {
                        std::lock_guard<std::mutex> lock(s_obscuredCellsMutex);
                        if (s_obscuredCells.size() >= kObscuredCellsHardCap) {
                            // Constant-time prune: drop oldest 25% to prevent quadratic traversal
                            auto eraseIt = s_obscuredCells.begin();
                            for (size_t i = 0; i < (kObscuredCellsHardCap / 4) && eraseIt != s_obscuredCells.end(); ++i) {
                                eraseIt = s_obscuredCells.erase(eraseIt);
                            }
                        }
                        MasterCellOrigin& cell = s_obscuredCells[obs];
                        cell.expectedHiddenValue = hiddenVal;
                        cell.tableName = it->tableName;
                        cell.rowKey = it->rowKey;
                        cell.colIdx = it->colIdx;
                        cell.originalText = it->originalText;
                    }
                    t_pendingRowCells.erase(it);
                    return;
                }
            }
        }

        // If this address was previously registered with different hidden bytes, update/erase
        void* currentHidden = ReadHiddenValue(obs);
        if (currentHidden) {
            std::lock_guard<std::mutex> lock(s_obscuredCellsMutex);
            auto it = s_obscuredCells.find(obs);
            if (it != s_obscuredCells.end() && it->second.expectedHiddenValue != currentHidden) {
                s_obscuredCells.erase(it);
            }
        }
    }

    static Il2CppObject* Hook_ObscuredString_FromStr1(Il2CppString* str, void* method) {
        t_inObscuredFromStr++;
        Il2CppObject* obs = o_ObscuredString_FromStr1 ? o_ObscuredString_FromStr1(str, method) : nullptr;
        t_inObscuredFromStr--;
        if (t_inObscuredFromStr == 0) {
            HandleObscuredStringCreated(obs, str);
        }
        return obs;
    }

    static Il2CppObject* Hook_ObscuredString_FromStr2(Il2CppString* str, void* method) {
        t_inObscuredFromStr++;
        Il2CppObject* obs = o_ObscuredString_FromStr2 ? o_ObscuredString_FromStr2(str, method) : nullptr;
        t_inObscuredFromStr--;
        if (t_inObscuredFromStr == 0) {
            HandleObscuredStringCreated(obs, str);
        }
        return obs;
    }

    static Il2CppString* Hook_ObscuredString_ToStrStatic1(Il2CppObject* obs, void* method) {
        if (obs) {
            if (Il2CppString* resolved = ResolveTrackedObscuredString(obs)) {
                return resolved;
            }
        }
        return o_ObscuredString_ToStrStatic1 ? o_ObscuredString_ToStrStatic1(obs, method) : nullptr;
    }

    static Il2CppString* Hook_ObscuredString_ToStrStatic2(Il2CppObject* obs, void* method) {
        if (obs) {
            if (Il2CppString* resolved = ResolveTrackedObscuredString(obs)) {
                return resolved;
            }
        }
        return o_ObscuredString_ToStrStatic2 ? o_ObscuredString_ToStrStatic2(obs, method) : nullptr;
    }

    static Il2CppString* Hook_ObscuredString_ToString(Il2CppObject* this_ptr, void* method) {
        if (this_ptr) {
            if (Il2CppString* resolved = ResolveTrackedObscuredString(this_ptr)) {
                return resolved;
            }
        }
        return o_ObscuredString_ToString ? o_ObscuredString_ToString(this_ptr, method) : nullptr;
    }

    static Il2CppString* Hook_ObscuredString_InternalDecrypt(Il2CppObject* this_ptr, void* method) {
        if (this_ptr) {
            if (Il2CppString* resolved = ResolveTrackedObscuredString(this_ptr)) {
                return resolved;
            }
        }
        return o_ObscuredString_InternalDecrypt ? o_ObscuredString_InternalDecrypt(this_ptr, method) : nullptr;
    }

    static void RegisterQueryFromSql(Il2CppObject* queryObj, Il2CppString* sql) {
        if (!queryObj || !sql) return;

        std::string sqlStr = Il2CppUtils::Il2CppStringToUtf8(sql);
        if (sqlStr.empty()) return;

        // Extract v1_<64_hex_chars> table identifier from SQL query
        size_t pos = sqlStr.find("v1_");
        if (pos == std::string::npos || pos + 67 > sqlStr.size()) return;

        std::string tableHash = sqlStr.substr(pos, 67);
        auto it = s_tableHashToInfo.find(tableHash);
        if (it == s_tableHashToInfo.end()) return;

        std::lock_guard<std::mutex> lock(s_queryMutex);
        QueryState& st = s_activeQueries[queryObj];
        st.tableName = it->second.tableName;
        st.isCompositePK = it->second.isCompositePK;
        st.col0 = 0;
        st.col1 = 0;
        st.hasCol0 = false;
        st.hasCol1 = false;
        st.boundId0 = 0;
        st.boundId1 = 0;
        st.hasBoundId0 = false;
        st.hasBoundId1 = false;
    }

    static void Hook_Query_Setup(Il2CppObject* this_ptr, Il2CppObject* conn, Il2CppString* sql, const void* method) {
        if (o_Query_Setup) {
            o_Query_Setup(this_ptr, conn, sql, method);
        }
        RegisterQueryFromSql(this_ptr, sql);
    }

    static void Hook_Query_Ctor(Il2CppObject* this_ptr, Il2CppObject* conn, Il2CppString* sql, const void* method) {
        if (o_Query_Ctor) {
            o_Query_Ctor(this_ptr, conn, sql, method);
        }
        RegisterQueryFromSql(this_ptr, sql);
    }

    static void Hook_PreparedQuery_Ctor(Il2CppObject* this_ptr, Il2CppObject* conn, Il2CppString* sql, const void* method) {
        if (o_PreparedQuery_Ctor) {
            o_PreparedQuery_Ctor(this_ptr, conn, sql, method);
        }
        RegisterQueryFromSql(this_ptr, sql);
    }

    static Il2CppObject* Hook_Connection_Query(Il2CppObject* this_ptr, Il2CppString* sql, const void* method) {
        Il2CppObject* q = o_Connection_Query ? o_Connection_Query(this_ptr, sql, method) : nullptr;
        if (q) {
            RegisterQueryFromSql(q, sql);
        }
        return q;
    }

    static Il2CppObject* Hook_Connection_PreparedQuery(Il2CppObject* this_ptr, Il2CppString* sql, const void* method) {
        Il2CppObject* pq = o_Connection_PreparedQuery ? o_Connection_PreparedQuery(this_ptr, sql, method) : nullptr;
        if (pq) {
            RegisterQueryFromSql(pq, sql);
        }
        return pq;
    }

    static bool Hook_PreparedQuery_BindInt(Il2CppObject* this_ptr, int32_t idx, int32_t iValue, const void* method) {
        if (this_ptr && (idx == 1 || idx == 2)) {
            std::lock_guard<std::mutex> lock(s_queryMutex);
            auto it = s_activeQueries.find(this_ptr);
            if (it != s_activeQueries.end()) {
                if (idx == 1) {
                    it->second.boundId0 = iValue;
                    it->second.hasBoundId0 = true;
                } else if (idx == 2) {
                    it->second.boundId1 = iValue;
                    it->second.hasBoundId1 = true;
                }
            }
        }
        return o_PreparedQuery_BindInt ? o_PreparedQuery_BindInt(this_ptr, idx, iValue, method) : false;
    }

    static bool Hook_PreparedQuery_Reset(Il2CppObject* this_ptr, const void* method) {
        t_pendingRowCells.clear();
        if (this_ptr) {
            std::lock_guard<std::mutex> lock(s_queryMutex);
            auto it = s_activeQueries.find(this_ptr);
            if (it != s_activeQueries.end()) {
                it->second.hasCol0 = false;
                it->second.hasCol1 = false;
                it->second.col0 = 0;
                it->second.col1 = 0;
            }
        }
        return o_PreparedQuery_Reset ? o_PreparedQuery_Reset(this_ptr, method) : false;
    }

    static bool Hook_Query_Step(Il2CppObject* this_ptr, const void* method) {
        t_pendingRowCells.clear();
        bool hasRow = o_Query_Step ? o_Query_Step(this_ptr, method) : false;
        if (this_ptr) {
            std::lock_guard<std::mutex> lock(s_queryMutex);
            auto it = s_activeQueries.find(this_ptr);
            if (it != s_activeQueries.end()) {
                it->second.hasCol0 = false;
                it->second.hasCol1 = false;
                it->second.col0 = 0;
                it->second.col1 = 0;
            }
        }
        return hasRow;
    }

    static void Hook_Query_Dispose(Il2CppObject* this_ptr, const void* method) {
        t_pendingRowCells.clear();
        if (this_ptr) {
            std::lock_guard<std::mutex> lock(s_queryMutex);
            auto it = s_activeQueries.find(this_ptr);
            if (it != s_activeQueries.end()) {
                s_activeQueries.erase(it);
            }
        }
        if (o_Query_Dispose) {
            o_Query_Dispose(this_ptr, method);
        }
    }

    static Il2CppString* Hook_Query_GetText(Il2CppObject* this_ptr, int32_t idx, const void* method) {
        Il2CppString* result = o_Query_GetText ? o_Query_GetText(this_ptr, idx, method) : nullptr;
        if (!result || !this_ptr) {
            return result;
        }
        int32_t resLen = 0;
        if (!SafeReadInt32(&result->length, &resLen) || resLen <= 0 || resLen > (1 << 20)) {
            return result;
        }

        std::string tableName;
        bool isCompositePK = false;
        int32_t col0 = 0;
        int32_t col1 = 0;
        bool needReadCol0 = false;
        bool needReadCol1 = false;

        {
            std::lock_guard<std::mutex> lock(s_queryMutex);
            auto it = s_activeQueries.find(this_ptr);
            if (it == s_activeQueries.end()) {
                return result;
            }
            tableName = it->second.tableName;
            isCompositePK = it->second.isCompositePK;
            if (it->second.hasCol0) {
                col0 = it->second.col0;
            } else {
                needReadCol0 = true;
            }
            if (isCompositePK) {
                if (it->second.hasCol1) {
                    col1 = it->second.col1;
                } else {
                    needReadCol1 = true;
                }
            }
        }

        if (needReadCol0 && o_Query_GetInt) {
            col0 = o_Query_GetInt(this_ptr, 0, method);
            std::lock_guard<std::mutex> lock(s_queryMutex);
            auto it = s_activeQueries.find(this_ptr);
            if (it != s_activeQueries.end()) {
                if (col0 == 0 && it->second.hasBoundId0) {
                    col0 = it->second.boundId0;
                }
                it->second.col0 = col0;
                it->second.hasCol0 = true;
            }
        }

        if (isCompositePK && needReadCol1 && o_Query_GetInt) {
            col1 = o_Query_GetInt(this_ptr, 1, method);
            std::lock_guard<std::mutex> lock(s_queryMutex);
            auto it = s_activeQueries.find(this_ptr);
            if (it != s_activeQueries.end()) {
                if (col1 == 0 && it->second.hasBoundId1) {
                    col1 = it->second.boundId1;
                }
                it->second.col1 = col1;
                it->second.hasCol1 = true;
            }
        }

        if (col0 <= 0) {
            return result;
        }

        // Skip unit_data column 2 (Japanese 50-on kana collation key used for character sorting)
        if (tableName == "unit_data" && idx == 2) {
            return result;
        }

        std::string original = Il2CppUtils::Il2CppStringToUtf8(result);
        if (original.empty() || !Il2CppUtils::ContainsJapanese(original)) {
            return result;
        }

        Translation::MarkKnownDynamicString(original);

        std::string rowKey = isCompositePK
            ? (std::to_string(col0) + "_" + std::to_string(col1))
            : std::to_string(col0);

        if (Config::Current.dump_missing_strings) {
            Translation::DumpMasterDB(tableName, rowKey, idx, original);
        }

        Il2CppString* outStr = result;
        if (Config::Current.enable_master_translation) {
            std::string translated;
            if (Translation::TranslateMasterDB(tableName, rowKey, idx, original, translated)) {
                Il2CppString* trStr = Il2CppUtils::Utf8ToIl2CppString(translated);
                if (trStr) outStr = trStr;
            }
        }

        // Push to current row's pending cells so all ObscuredStrings constructed when the row's .ctor runs get tagged
        if (t_pendingRowCells.size() < 32) {
            PendingMasterCell pending;
            pending.returnedStrPtr = outStr;
            pending.tableName = tableName;
            pending.rowKey = rowKey;
            pending.colIdx = idx;
            pending.originalText = original;
            t_pendingRowCells.push_back(std::move(pending));
        }

        return outStr;
    }

    static bool Hook_Connection_Open(Il2CppObject* this_ptr, Il2CppString* fileName, Il2CppString* vfsName, Il2CppObject* key, int32_t cipherType, const void* method) {
        bool isMaster = false;
        std::string path;
        if (fileName) {
            path = Il2CppUtils::Il2CppStringToUtf8(fileName);
            Logger::Log(("[DBHook] DB Connection opening: " + path).c_str());
            if (path.find("master.mdb") != std::string::npos) {
                isMaster = true;
                std::lock_guard<std::mutex> lock(s_obscuredCellsMutex);
                s_obscuredCells.clear();
            }
        }
        bool ok = o_Connection_Open ? o_Connection_Open(this_ptr, fileName, vfsName, key, cipherType, method) : false;
        if (isMaster) {
            Logger::Log(("[DBHook] DB Connection opened: " + path + " (success: " + (ok ? "true" : "false") + ")").c_str());
        }
        return ok;
    }

    static void InstallObscuredStringHooks() {
        Il2CppClass* obsClass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "CodeStage.AntiCheat.ObscuredTypes", "ObscuredString");
        if (!obsClass) {
            Logger::Log("[DBHook] ObscuredString class not found; skipping ObscuredString hooks.");
            return;
        }

        void* pToStrStatic1    = nullptr;
        void* pFromStr1        = nullptr;
        void* pFromStr2        = nullptr;
        void* pToStrStatic2    = nullptr;
        void* pToString        = Il2CppUtils::GetMethodAddr(obsClass, "ToString", 0);
        void* pInternalDecrypt = nullptr;

        if (Il2Cpp::il2cpp_class_get_methods && Il2Cpp::il2cpp_method_get_name && Il2Cpp::il2cpp_method_get_pointer) {
            std::vector<const MethodInfo*> methods;
            void* iter = nullptr;
            const MethodInfo* method = nullptr;
            while ((method = Il2Cpp::il2cpp_class_get_methods(obsClass, &iter)) != nullptr) {
                methods.push_back(method);
            }

            const char* n8  = (methods.size() == 56) ? Il2Cpp::il2cpp_method_get_name(methods[8])  : nullptr;
            const char* n18 = (methods.size() == 56) ? Il2Cpp::il2cpp_method_get_name(methods[18]) : nullptr;
            if (n8 && n18 && strcmp(n8, n18) == 0) {
                pToStrStatic1    = Il2Cpp::il2cpp_method_get_pointer(methods[8]);
                pInternalDecrypt = Il2Cpp::il2cpp_method_get_pointer(methods[9]);
                pFromStr1        = Il2Cpp::il2cpp_method_get_pointer(methods[18]);
                if (!pToString)  pToString = Il2Cpp::il2cpp_method_get_pointer(methods[29]);
                pToStrStatic2    = Il2Cpp::il2cpp_method_get_pointer(methods[33]);
                pFromStr2        = Il2Cpp::il2cpp_method_get_pointer(methods[55]);
                Logger::Log(("[DBHook] Resolved ObscuredString methods by vtable layout (op_Implicit=" + std::string(n8) + ").").c_str());
            } else {
                // Dynamically identify the dual op_Implicit method name across all game updates (Windows & Android)
                std::string dualName;
                std::unordered_map<std::string, int> method1ParamCounts;
                for (const MethodInfo* m : methods) {
                    const char* mName = Il2Cpp::il2cpp_method_get_name(m);
                    if (mName && mName[0] != '.') {
                        uint32_t pCount = Il2Cpp::il2cpp_method_get_param_count ? Il2Cpp::il2cpp_method_get_param_count(m) : 0;
                        if (pCount == 1) {
                            method1ParamCounts[mName]++;
                        }
                    }
                }
                for (const auto& kv : method1ParamCounts) {
                    if (kv.second == 2) {
                        dualName = kv.first;
                        break;
                    }
                }
                if (dualName.empty()) {
                    const char* knownDuals[] = { "GAFGLBMEFIJ", "FHOALPFLEEC", "IBLDNFMFHGJ", "FOLKHKIMOIO", "OBFLFPCEPIA" };
                    for (const char* cand : knownDuals) {
                        if (Il2CppUtils::GetMethodAddr(obsClass, cand, 1) != nullptr) {
                            dualName = cand;
                            break;
                        }
                    }
                }

                if (!dualName.empty()) {
                    for (const MethodInfo* m : methods) {
                        const char* mName = Il2Cpp::il2cpp_method_get_name(m);
                        if (mName && dualName == mName) {
                            uint32_t pCount = Il2Cpp::il2cpp_method_get_param_count ? Il2Cpp::il2cpp_method_get_param_count(m) : 0;
                            if (pCount == 1) {
                                void* fnPtr = Il2Cpp::il2cpp_method_get_pointer(m);
                                if (!pToStrStatic1) {
                                    pToStrStatic1 = fnPtr;
                                } else if (!pFromStr1) {
                                    pFromStr1 = fnPtr;
                                }
                            }
                        }
                    }
                    Logger::Log(("[DBHook] Resolved ObscuredString op_Implicit methods: " + dualName).c_str());
                }

                // Auxiliary decryption/read methods across versions
                const char* auxToStr[] = { "MHPHEHPLLDE", "NAMHGBJCOGC", "DLEODIJLJNG", "CPCDGABLIBJ", "JADMICLOLOO" };
                for (const char* cand : auxToStr) {
                    void* addr = Il2CppUtils::GetMethodAddr(obsClass, cand, 1);
                    if (addr && addr != pToStrStatic1 && addr != pFromStr1) {
                        pToStrStatic2 = addr;
                        break;
                    }
                }

                const char* auxFromStr[] = { "DGEKMPDKIFF", "PJGDCBGAJNH", "GBJKHKANIJO", "FMDPNEJLLIO", "PIKFMKDKFDN" };
                for (const char* cand : auxFromStr) {
                    void* addr = Il2CppUtils::GetMethodAddr(obsClass, cand, 1);
                    if (addr && addr != pToStrStatic1 && addr != pFromStr1) {
                        pFromStr2 = addr;
                        break;
                    }
                }

                const char* auxDecrypt[] = { "DBHMGMJDCFK", "NAPBKDBEEDK", "AOOFMDLCKCJ", "BJGIOCOBMKN", "PACCGMMDHIH" };
                for (const char* cand : auxDecrypt) {
                    void* addr = Il2CppUtils::GetMethodAddr(obsClass, cand, 0);
                    if (addr) {
                        pInternalDecrypt = addr;
                        break;
                    }
                }
            }

            // Verify and ensure pToStrStatic1 takes ObscuredString and pFromStr1 takes System.String
            if (pToStrStatic1 && pFromStr1 && Il2Cpp::il2cpp_method_get_param && Il2Cpp::il2cpp_type_get_name) {
                for (const MethodInfo* m : methods) {
                    if (Il2Cpp::il2cpp_method_get_pointer(m) == pToStrStatic1) {
                        const Il2CppType* pType = Il2Cpp::il2cpp_method_get_param(m, 0);
                        if (pType) {
                            const char* tName = Il2Cpp::il2cpp_type_get_name(pType);
                            if (tName && strstr(tName, "String") && !strstr(tName, "ObscuredString")) {
                                std::swap(pToStrStatic1, pFromStr1);
                            }
                        }
                        break;
                    }
                }
            }
        }

        // Creation hooks (string -> ObscuredString)
        if (pFromStr1)        Hook::CreateHook(pFromStr1, (void*)Hook_ObscuredString_FromStr1, (void**)&o_ObscuredString_FromStr1);
        if (pFromStr2)        Hook::CreateHook(pFromStr2, (void*)Hook_ObscuredString_FromStr2, (void**)&o_ObscuredString_FromStr2);

        // Decryption/Read hooks (ObscuredString -> string)
        if (pToStrStatic1)    Hook::CreateHook(pToStrStatic1, (void*)Hook_ObscuredString_ToStrStatic1, (void**)&o_ObscuredString_ToStrStatic1);
        if (pToStrStatic2)    Hook::CreateHook(pToStrStatic2, (void*)Hook_ObscuredString_ToStrStatic2, (void**)&o_ObscuredString_ToStrStatic2);
        if (pToString)        Hook::CreateHook(pToString, (void*)Hook_ObscuredString_ToString, (void**)&o_ObscuredString_ToString);
        if (pInternalDecrypt) Hook::CreateHook(pInternalDecrypt, (void*)Hook_ObscuredString_InternalDecrypt, (void**)&o_ObscuredString_InternalDecrypt);

        Logger::Log("[DBHook] Installed ObscuredString hooks for live MasterDB hot-reloading!");
    }

    bool Install() {
        // Populate v1_<hash> -> tableName lookup map from master_tables.inl
        s_tableHashToInfo.reserve(2048);
        for (size_t i = 0; i < sizeof(MASTER_TABLE_DEFS) / sizeof(MASTER_TABLE_DEFS[0]); ++i) {
            MasterTableInfo info;
            info.tableName = MASTER_TABLE_DEFS[i].table_name;
            info.isCompositePK = MASTER_TABLE_DEFS[i].is_composite_pk;
            s_tableHashToInfo[MASTER_TABLE_DEFS[i].v1_hash] = std::move(info);
        }
        Logger::Log(("[DBHook] Initialized " + std::to_string(s_tableHashToInfo.size()) + " master.db v1 table mappings.").c_str());

        void* pQuerySetup = Il2CppUtils::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Query", "_Setup", 2);
        if (pQuerySetup) {
            Hook::CreateHook(pQuerySetup, (void*)Hook_Query_Setup, (void**)&o_Query_Setup);
        }

        void* pQueryCtor = Il2CppUtils::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Query", ".ctor", 2);
        if (pQueryCtor) {
            Hook::CreateHook(pQueryCtor, (void*)Hook_Query_Ctor, (void**)&o_Query_Ctor);
        }

        void* pPrepQueryCtor = Il2CppUtils::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "PreparedQuery", ".ctor", 2);
        if (pPrepQueryCtor) {
            Hook::CreateHook(pPrepQueryCtor, (void*)Hook_PreparedQuery_Ctor, (void**)&o_PreparedQuery_Ctor);
        }

        void* pConnQuery = Il2CppUtils::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Connection", "Query", 1);
        if (pConnQuery) {
            Hook::CreateHook(pConnQuery, (void*)Hook_Connection_Query, (void**)&o_Connection_Query);
        }

        void* pConnPrepQuery = Il2CppUtils::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Connection", "PreparedQuery", 1);
        if (pConnPrepQuery) {
            Hook::CreateHook(pConnPrepQuery, (void*)Hook_Connection_PreparedQuery, (void**)&o_Connection_PreparedQuery);
        }

        void* pBindInt = Il2CppUtils::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "PreparedQuery", "BindInt", 2);
        if (pBindInt) {
            Hook::CreateHook(pBindInt, (void*)Hook_PreparedQuery_BindInt, (void**)&o_PreparedQuery_BindInt);
        }

        void* pReset = Il2CppUtils::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "PreparedQuery", "Reset", 0);
        if (pReset) {
            Hook::CreateHook(pReset, (void*)Hook_PreparedQuery_Reset, (void**)&o_PreparedQuery_Reset);
        }

        void* pStep = Il2CppUtils::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Query", "Step", 0);
        if (pStep) {
            Hook::CreateHook(pStep, (void*)Hook_Query_Step, (void**)&o_Query_Step);
        }

        void* pDispose = Il2CppUtils::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Query", "Dispose", 0);
        if (pDispose) {
            Hook::CreateHook(pDispose, (void*)Hook_Query_Dispose, (void**)&o_Query_Dispose);
        }

        void* pQueryGetInt = Il2CppUtils::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Query", "GetInt", 1);
        if (pQueryGetInt) {
            o_Query_GetInt = (QueryGetIntFn)pQueryGetInt;
        }

        void* pQueryGetText = Il2CppUtils::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Query", "GetText", 1);
        if (pQueryGetText) {
            if (Hook::CreateHook(pQueryGetText, (void*)Hook_Query_GetText, (void**)&o_Query_GetText)) {
                Logger::Log("[DBHook] Successfully hooked Sqlite3Plugin.Query (Setup, Step, GetText, Dispose)!");
            }
        }

        void* pConnOpen = Il2CppUtils::GetMethodAddr("LibNative.Runtime.dll", "Sqlite3Plugin", "Connection", "Open", 4);
        if (pConnOpen) {
            Hook::CreateHook(pConnOpen, (void*)Hook_Connection_Open, (void**)&o_Connection_Open);
        }

        InstallObscuredStringHooks();

        return (o_Query_GetText != nullptr);
    }
}
