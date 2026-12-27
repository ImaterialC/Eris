#include "story_hook.h"
#include "ui_hook.h"
#include "hook/detour.h"
#include "il2cpp/il2cpp_utils.h"
#include "translation/translation_mgr.h"
#include "config.h"
#include "logger.h"
#include "platform.h"
#include <ctype.h>
#include <stdio.h>
#include <atomic>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <mutex>
#if !defined(_WIN32)
#include <dlfcn.h>
#endif

namespace StoryHook {
    typedef void (*VoidThisFn)(void* __this, const void* method);
    static VoidThisFn o_StoryManager_StartStory = nullptr;
    static VoidThisFn o_StoryManager_ExitStory = nullptr;
    static VoidThisFn o_TutorialStoryManager_StartStory = nullptr;
    static VoidThisFn o_TutorialStoryManager_ExitStory = nullptr;

    static VoidThisFn o_StoryCommandPrint_SetCommandParam = nullptr;
    static VoidThisFn o_StoryCommandPrint_ExecCommand = nullptr;
    static VoidThisFn o_StoryCommandPrint_TutorialExecCommand = nullptr;
    static VoidThisFn o_StoryCommandPrint_OnCompleteTypewrite = nullptr;
    static VoidThisFn o_StoryCommandPrint_TutorialOnCompleteTypewrite = nullptr;

    typedef void (*FinishTypeWriteFn)(void* __this, bool isForce, const void* method);
    static FinishTypeWriteFn o_StoryCommandPrint_FinishTypeWrite = nullptr;
    static FinishTypeWriteFn o_StoryCommandPrint_TutorialFinishTypeWrite = nullptr;

    typedef void (*SetPrintTextFn)(void* __this, void* finishAction, const void* method);
    static SetPrintTextFn o_StoryCommandPrint_setPrintText = nullptr;

    typedef void (*OpenChoiceButtonFn)(void* __this, Il2CppString* labelText, int32_t tagId, int32_t affectParam, bool isAutoChoice, int32_t commandIndex, const void* method);
    static OpenChoiceButtonFn o_StoryChoiceController_OpenChoiceButton = nullptr;

    static std::vector<uintptr_t> s_activeStoryGCHandles;
    static std::mutex s_gcHandlesMutex;

    static std::unordered_map<void*, std::pair<Il2CppString*, Il2CppString*>> s_lastPrintApplied;
    static std::mutex s_printCacheMutex;

    static std::unordered_set<void*> s_translatedSubtitleDataSet;
    static std::mutex s_subtitleMutex;

    static bool SafeResolveFieldOffsetInternal(void* obj, const char* fieldName, const char* altName, size_t* outOffset) {
        if (!obj || !fieldName || !outOffset) return false;
        __try {
            Il2CppClass* klass = Il2Cpp::il2cpp_object_get_class((Il2CppObject*)obj);
            for (Il2CppClass* c = klass; c != nullptr;
                 c = Il2Cpp::il2cpp_class_get_parent ? Il2Cpp::il2cpp_class_get_parent(c) : nullptr) {
                FieldInfo* f = Il2Cpp::il2cpp_class_get_field_from_name(c, fieldName);
                if (!f && altName && altName[0] != '\0') {
                    f = Il2Cpp::il2cpp_class_get_field_from_name(c, altName);
                }
                if (f) {
                    *outOffset = Il2Cpp::il2cpp_field_get_offset(f);
                    return true;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        return false;
    }

    static size_t ResolveFieldOffset(void* obj, const char* fieldName, size_t fallback,
                                     std::atomic<bool>& resolvedFlag, size_t& cachedOffset) {
        if (resolvedFlag.load(std::memory_order_acquire)) {
            return cachedOffset;
        }
        size_t result = fallback;
        bool found = false;
        if (obj && fieldName && Il2Cpp::il2cpp_object_get_class &&
            Il2Cpp::il2cpp_class_get_field_from_name && Il2Cpp::il2cpp_field_get_offset) {
            void* kp = nullptr;
            if (SafeReadPtr(obj, &kp) && kp) {
                std::string altName;
                if (fieldName[0] == '<') {
                    std::string s(fieldName);
                    size_t gt = s.find('>');
                    if (gt != std::string::npos) {
                        altName = "_" + s.substr(1, gt - 1) + "_" + s.substr(gt + 1);
                    }
                }
                size_t offset = 0;
                if (SafeResolveFieldOffsetInternal(obj, fieldName, altName.empty() ? nullptr : altName.c_str(), &offset)) {
                    result = offset;
                    found = true;
                }
            }
        }
        if (found) {
            static std::mutex s_fieldCacheMutex;
            std::lock_guard<std::mutex> lock(s_fieldCacheMutex);
            cachedOffset = result;
            resolvedFlag.store(true, std::memory_order_release);
        }
        return result;
    }

    struct LogTranslationEntry {
        std::string text;
        std::string name;
    };
    static std::unordered_map<int32_t, LogTranslationEntry> s_cmdIndexToLogTranslation;
    static std::mutex s_logTranslationMutex;

    static void SafeFreeGCHandle(uintptr_t handle) {
        __try {
            if (Il2Cpp::il2cpp_gchandle_free) {
                Il2Cpp::il2cpp_gchandle_free(handle);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeRebuildAllTextLog(void* pStoryMgr, VoidThisFn fn) {
        if (!pStoryMgr || !fn) return;
        __try {
            fn(pStoryMgr, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static bool SafeReadStoryLogInfo(void* pLogInfo, int32_t& outCmdIdx, Il2CppString** ppName, Il2CppString** ppText) {
        if (!pLogInfo) return false;
        int32_t cmdIdx = 0;
        Il2CppString* name = nullptr;
        Il2CppString* text = nullptr;
        if (!SafeReadInt32((const void*)((uintptr_t)pLogInfo + 0x00), &cmdIdx)) return false;
        SafeReadMemory((const void*)((uintptr_t)pLogInfo + 0x10), &name);
        SafeReadMemory((const void*)((uintptr_t)pLogInfo + 0x18), &text);
        outCmdIdx = cmdIdx;
        if (ppName) *ppName = name;
        if (ppText) *ppText = text;
        return true;
    }

    static bool SafeWriteStoryLogInfo(void* pLogInfo, Il2CppString* pName, Il2CppString* pText) {
        if (!pLogInfo) return false;
        bool ok = true;
        if (pName && !SafeWritePtr((void*)((uintptr_t)pLogInfo + 0x10), pName)) ok = false;
        if (pText && !SafeWritePtr((void*)((uintptr_t)pLogInfo + 0x18), pText)) ok = false;
        return ok;
    }

    typedef void* (*GetMasterDataManagerFn)(const MethodInfo* method);
    typedef void* (*GetMasterStoryDetailFn)(void* __this);
    typedef void* (*GetStoryDetailRowFn)(void* __this, int32_t storyId);
    typedef Il2CppString* (*ObscuredStringToStringFn)(void* __this);
    typedef Il2CppString* (*GetStoryChaptionTitleFn)(int32_t storyId);

    static GetMasterDataManagerFn s_fnGetMasterDataManager = nullptr;
    static const MethodInfo* s_miGetMasterDataManager = nullptr;
    static GetMasterStoryDetailFn s_fnGetMasterStoryDetail = nullptr;
    static GetStoryDetailRowFn s_fnGetStoryDetailRow = nullptr;
    static ObscuredStringToStringFn s_fnObscuredStringToString = nullptr;
    static GetStoryChaptionTitleFn s_fnGetStoryChaptionTitle = nullptr;
    static std::once_flag s_resolveStoryMasterOnce;

    static void ResolveStoryMaster() {
        std::call_once(s_resolveStoryMasterOnce, []() {
            // 1. Get MasterDataManager instance via ManagerSingleton<MasterDataManager>.get_Instance()
            void* addrMdm = nullptr;
            const MethodInfo* miMdm = nullptr;
            Il2CppClass* mdmClass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Elements.Data", "MasterDataManager");
            if (mdmClass && Il2Cpp::il2cpp_class_get_parent && Il2Cpp::il2cpp_class_get_method_from_name && Il2Cpp::il2cpp_method_get_pointer) {
                Il2CppClass* parentClass = Il2Cpp::il2cpp_class_get_parent(mdmClass);
                if (parentClass) {
                    miMdm = Il2Cpp::il2cpp_class_get_method_from_name(parentClass, "get_Instance", 0);
                    if (miMdm) {
                        addrMdm = (void*)Il2Cpp::il2cpp_method_get_pointer(miMdm);
                    }
                }
            }
            if (addrMdm && miMdm) {
                s_fnGetMasterDataManager = (GetMasterDataManagerFn)addrMdm;
                s_miGetMasterDataManager = miMdm;
            } else {
                Logger::Log("[Story] Could not resolve MasterDataManager::get_Instance.");
            }

            // 2. Get masterStoryDetail getter on MasterDataManager
            void* addrStoryDetail = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements.Data", "MasterDataManager", "get_masterStoryDetail", 0);
            if (addrStoryDetail) {
                s_fnGetMasterStoryDetail = (GetMasterStoryDetailFn)addrStoryDetail;
            } else {
                Logger::Log("[Story] Could not resolve MasterDataManager::get_masterStoryDetail.");
            }

            // 3. Dynamically resolve row getter on the live masterStoryDetail instance (cross-platform)
            Il2CppClass* detailClass = nullptr;
            if (s_fnGetMasterDataManager && s_miGetMasterDataManager && s_fnGetMasterStoryDetail && Il2Cpp::il2cpp_object_get_class) {
                void* pMdm = nullptr;
                void* pDetail = nullptr;
#ifdef _WIN32
                __try { pMdm = s_fnGetMasterDataManager(s_miGetMasterDataManager); } __except (EXCEPTION_EXECUTE_HANDLER) { pMdm = nullptr; }
                if (pMdm) {
                    __try { pDetail = s_fnGetMasterStoryDetail(pMdm); } __except (EXCEPTION_EXECUTE_HANDLER) { pDetail = nullptr; }
                }
#else
                pMdm = s_fnGetMasterDataManager(s_miGetMasterDataManager);
                if (pMdm) {
                    pDetail = s_fnGetMasterStoryDetail(pMdm);
                }
#endif
                if (pDetail) {
                    detailClass = Il2Cpp::il2cpp_object_get_class((Il2CppObject*)pDetail);
                }
            }
            if (detailClass && Il2Cpp::il2cpp_class_get_methods && Il2Cpp::il2cpp_method_get_param_count &&
                Il2Cpp::il2cpp_method_get_param && Il2Cpp::il2cpp_type_get_name &&
                Il2Cpp::il2cpp_method_get_name && Il2Cpp::il2cpp_method_get_pointer) {
                void* iter = nullptr;
                while (const MethodInfo* mi = Il2Cpp::il2cpp_class_get_methods(detailClass, &iter)) {
                    if (Il2Cpp::il2cpp_method_get_param_count(mi) != 1) continue;
                    const char* mName = Il2Cpp::il2cpp_method_get_name(mi);
                    if (!mName || mName[0] == '.' || strncmp(mName, "set_", 4) == 0 ||
                        strcmp(mName, "ContainsKey") == 0 || strcmp(mName, "Remove") == 0 ||
                        strcmp(mName, "Equals") == 0) continue;
                    const Il2CppType* paramType = Il2Cpp::il2cpp_method_get_param(mi, 0);
                    if (!paramType) continue;
                    const char* pTypeName = Il2Cpp::il2cpp_type_get_name(paramType);
                    if (pTypeName && (strcmp(pTypeName, "System.Int32") == 0 || strcmp(pTypeName, "System.UInt32") == 0)) {
                        void* addrRow = (void*)Il2Cpp::il2cpp_method_get_pointer(mi);
                        if (addrRow) {
                            s_fnGetStoryDetailRow = (GetStoryDetailRowFn)addrRow;
                            break;
                        }
                    }
                }
            }

            // 4. Get ObscuredString::ToString
            void* addrToString = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "CodeStage.AntiCheat.ObscuredTypes", "ObscuredString", "ToString", 0);
            if (addrToString) {
                s_fnObscuredStringToString = (ObscuredStringToStringFn)addrToString;
            }

            // 5. Fallback caption title: Elements.StoryUtility::GetStoryChaptionTitle
            void* addrCaption = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryUtility", "GetStoryChaptionTitle", 1);
            if (addrCaption) {
                s_fnGetStoryChaptionTitle = (GetStoryChaptionTitleFn)addrCaption;
            }
        });
    }

    static void* SafeGetMasterDataManager(GetMasterDataManagerFn fn, const MethodInfo* mi) {
        if (!fn || !mi) return nullptr;
        __try {
            return fn(mi);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static void* SafeGetMasterStoryDetail(GetMasterStoryDetailFn fn, void* pMdm) {
        if (!pMdm) return nullptr;
        if (fn) {
            __try {
                return fn(pMdm);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return nullptr;
            }
        }
        void* pDetail = nullptr;
#ifdef _WIN32
        const uintptr_t offset = 0x430; // MasterDataManager.masterStoryDetail on Windows x64
#else
        const uintptr_t offset = 0x440; // MasterDataManager.masterStoryDetail on Android ARM64
#endif
        return SafeReadPtr((const void*)((uintptr_t)pMdm + offset), &pDetail) ? pDetail : nullptr;
    }

    static void* SafeGetStoryDetailRow(GetStoryDetailRowFn fn, void* pTable, int32_t storyId) {
        if (!fn || !pTable) return nullptr;
        __try {
            return fn(pTable, storyId);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static void* SafeGetPtrOffset(void* ptr, uintptr_t offset) {
        if (!ptr) return nullptr;
        void* out = nullptr;
        return SafeReadPtr((const void*)((uintptr_t)ptr + offset), &out) ? out : nullptr;
    }

    static bool IsEpisodeStub(const std::string& str) {
        if (str.empty()) return true;
        // Check if ends with "話" (3 bytes in UTF-8: \xE8\xA9\xB1)
        if (str.length() >= 3 && (unsigned char)str[str.length() - 3] == 0xE8 &&
            (unsigned char)str[str.length() - 2] == 0xA9 && (unsigned char)str[str.length() - 1] == 0xB1) {
            // Find "第" (\xE7\xAC\xAC)
            size_t daiPos = str.rfind("\xE7\xAC\xAC");
            if (daiPos != std::string::npos) {
                // If everything between 第 and 話 is digits, it's an episode stub
                bool allDigits = true;
                size_t numStart = daiPos + 3;
                size_t numEnd = str.length() - 3;
                if (numStart < numEnd) {
                    for (size_t i = numStart; i < numEnd; ++i) {
                        if (!isdigit((unsigned char)str[i])) {
                            allDigits = false;
                            break;
                        }
                    }
                    if (allDigits) return true;
                }
            }
        }
        return false;
    }

    static Il2CppString* SafeCallObscuredToString(ObscuredStringToStringFn fn, void* pObs) {
        if (!fn || !pObs) return nullptr;
        __try {
            return fn(pObs);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static Il2CppString* SafeCallGetStoryChaptionTitle(GetStoryChaptionTitleFn fn, int32_t storyId) {
        if (!fn) return nullptr;
        __try {
            return fn(storyId);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static std::string GetMasterStoryTitle(int32_t storyId) {
        if (storyId <= 0) return "";
        ResolveStoryMaster();

        // 1. Try to query the exact chapter title from master story_detail
        if (s_fnGetMasterDataManager && s_miGetMasterDataManager && s_fnGetStoryDetailRow && s_fnObscuredStringToString) {
            void* pMdm = SafeGetMasterDataManager(s_fnGetMasterDataManager, s_miGetMasterDataManager);
            if (pMdm) {
                void* pTable = SafeGetMasterStoryDetail(s_fnGetMasterStoryDetail, pMdm);
                if (pTable) {
                    void* pRow = SafeGetStoryDetailRow(s_fnGetStoryDetailRow, pTable, storyId);
                    if (pRow) {
                        void* pObs28 = SafeGetPtrOffset(pRow, 0x28);
                        void* pObs30 = SafeGetPtrOffset(pRow, 0x30);
                        void* pObs60 = SafeGetPtrOffset(pRow, 0x60);
                        void* pObs78 = SafeGetPtrOffset(pRow, 0x78);

                        std::string s28, s30, s60, s78;
                        if (pObs28) {
                            Il2CppString* str = SafeCallObscuredToString(s_fnObscuredStringToString, pObs28);
                            if (str) s28 = Il2CppUtils::Il2CppStringToUtf8(str);
                        }
                        if (pObs30) {
                            Il2CppString* str = SafeCallObscuredToString(s_fnObscuredStringToString, pObs30);
                            if (str) s30 = Il2CppUtils::Il2CppStringToUtf8(str);
                        }
                        if (pObs60) {
                            Il2CppString* str = SafeCallObscuredToString(s_fnObscuredStringToString, pObs60);
                            if (str) s60 = Il2CppUtils::Il2CppStringToUtf8(str);
                        }
                        if (pObs78) {
                            Il2CppString* str = SafeCallObscuredToString(s_fnObscuredStringToString, pObs78);
                            if (str) s78 = Il2CppUtils::Il2CppStringToUtf8(str);
                        }

                        // Pick the actual chapter title:
                        // 1. If 0x30 (sub_title) is a descriptive title (not an episode stub), it's the chapter title!
                        if (!s30.empty() && !IsEpisodeStub(s30)) {
                            return s30;
                        }
                        // 2. If 0x28 (title) is a descriptive title (not an episode stub), use it
                        if (!s28.empty() && !IsEpisodeStub(s28)) {
                            return s28;
                        }
                        // 3. Check other string fields if any is a valid non-stub title
                        if (!s78.empty() && !IsEpisodeStub(s78)) {
                            return s78;
                        }
                        if (!s60.empty() && !IsEpisodeStub(s60)) {
                            return s60;
                        }
                        // Fallback to whichever is not empty
                        if (!s30.empty()) return s30;
                        if (!s28.empty()) return s28;
                    }
                }
            }
        }

        // 2. Fallback to StoryUtility::GetStoryChaptionTitle
        if (s_fnGetStoryChaptionTitle) {
            Il2CppString* pCaption = SafeCallGetStoryChaptionTitle(s_fnGetStoryChaptionTitle, storyId);
            if (pCaption) {
                std::string caption = Il2CppUtils::Il2CppStringToUtf8(pCaption);
                if (!caption.empty()) {
                    char logBuf[512];
                    snprintf(logBuf, sizeof(logBuf), "[Story] Using fallback caption title for story %d: '%s'", storyId, caption.c_str());
                    Logger::Log(logBuf);
                    return caption;
                }
            }
        }

        return "";
    }

    static void PinObject(Il2CppObject* obj) {
        if (!obj || !Il2Cpp::il2cpp_gchandle_new) return;
        std::lock_guard<std::mutex> lock(s_gcHandlesMutex);
        uintptr_t handle = Il2Cpp::il2cpp_gchandle_new(obj, false);
        if (handle) {
            s_activeStoryGCHandles.push_back(handle);
        }
    }

    static void FreeAllStoryGCHandles() {
        std::lock_guard<std::mutex> lock(s_gcHandlesMutex);
        for (uintptr_t handle : s_activeStoryGCHandles) {
            SafeFreeGCHandle(handle);
        }
        s_activeStoryGCHandles.clear();
    }

    struct CommandData {
        Il2CppString* name = nullptr;
        void* args = nullptr;
        int32_t category = 0;
        int32_t number = -1;
    };

    static std::mutex s_storyStateMutex;
    static std::set<int32_t> s_preprocessedStories;   // Stories inspected/dumped at StartStory
    static std::set<int32_t> s_pretranslatedStories;  // Stories pre-translated via storytimeline_<id>.json
    static std::unordered_set<int32_t> s_pretranslatedCmdIndices; // storyCommandList indices rewritten in PreprocessStoryScript

    static bool IsCommandPretranslated(void* __this) {
        if (!__this) return false;
        static std::atomic<bool> rIdx{false};
        static size_t offIdx = 0x20;
        size_t idxOff = ResolveFieldOffset(__this, "index", 0x20, rIdx, offIdx);
        int32_t cmdIdx = -1;
        if (!SafeReadInt32((const void*)((uintptr_t)__this + idxOff), &cmdIdx) || cmdIdx < 0) return false;
        std::lock_guard<std::mutex> lock(s_storyStateMutex);
        return s_pretranslatedCmdIndices.find(cmdIdx) != s_pretranslatedCmdIndices.end();
    }

    static bool IsStoryPreprocessed(int32_t storyId) {
        if (storyId <= 0) return false;
        std::lock_guard<std::mutex> lock(s_storyStateMutex);
        return s_preprocessedStories.find(storyId) != s_preprocessedStories.end();
    }

    static bool IsStoryPretranslated(int32_t storyId) {
        if (storyId <= 0) return false;
        std::lock_guard<std::mutex> lock(s_storyStateMutex);
        return s_pretranslatedStories.find(storyId) != s_pretranslatedStories.end();
    }

    static void ClearStoryState(int32_t storyId) {
        std::lock_guard<std::mutex> lock(s_storyStateMutex);
        if (storyId > 0) {
            s_preprocessedStories.erase(storyId);
            s_pretranslatedStories.erase(storyId);
        }
        s_pretranslatedCmdIndices.clear();
    }

    void OnReloadTranslations() {
        std::lock_guard<std::mutex> lock(s_storyStateMutex);
        s_preprocessedStories.clear();
        s_pretranslatedStories.clear();
        s_pretranslatedCmdIndices.clear();
    }

    struct PageInfo {
        std::string speaker;
        std::string text;
        std::vector<int32_t> printCmdIndices;
        std::vector<int32_t> choiceCmdIndices;
        std::vector<std::string> choiceTexts;
    };

    static void* GetStoryCommandList(void* pStoryMgr) {
        if (!pStoryMgr) return nullptr;
        void* klassProbe = nullptr;
        if (SafeReadPtr(pStoryMgr, &klassProbe) && klassProbe) {
            if (Il2Cpp::il2cpp_object_get_class && Il2Cpp::il2cpp_class_get_parent &&
                Il2Cpp::il2cpp_class_get_field_from_name && Il2Cpp::il2cpp_field_get_offset) {
                __try {
                    Il2CppClass* klass = Il2Cpp::il2cpp_object_get_class((Il2CppObject*)pStoryMgr);
                    for (Il2CppClass* c = klass; c != nullptr; c = Il2Cpp::il2cpp_class_get_parent(c)) {
                        FieldInfo* field = Il2Cpp::il2cpp_class_get_field_from_name(c, "storyCommandList");
                        if (field) {
                            size_t offset = Il2Cpp::il2cpp_field_get_offset(field);
                            void* outList = nullptr;
                            if (SafeReadPtr((const void*)((uintptr_t)pStoryMgr + offset), &outList) && outList) {
                                return outList;
                            }
                        }
                    }
                } __except (EXCEPTION_EXECUTE_HANDLER) {}
            }
        }
        // Direct offset fallback: BaseStoryManager::storyCommandList is at +0xb0
        void* fallbackList = nullptr;
        if (SafeReadPtr((const void*)((uintptr_t)pStoryMgr + 0xb0), &fallbackList) && fallbackList) {
            return fallbackList;
        }
        return nullptr;
    }

    static int32_t SafeGetCommandListCount(void* pList) {
        if (!pList) return 0;
        int32_t count = 0;
        return SafeReadInt32((const void*)((uintptr_t)pList + 0x18), &count) ? count : 0;
    }

    static bool SafeGetCommandData(void* pList, int32_t index, CommandData& outCmd) {
        if (!pList || index < 0) return false;
        int32_t count = 0;
        if (!SafeReadInt32((const void*)((uintptr_t)pList + 0x18), &count) || index >= count) return false;
        void* items = nullptr;
        if (!SafeReadPtr((const void*)((uintptr_t)pList + 0x10), &items) || !items) return false;
        uintptr_t elem = (uintptr_t)items + 0x20 + (size_t)index * 24;
        if (!SafeReadMemory((const void*)(elem + 0x00), &outCmd.name)) return false;
        if (!SafeReadPtr((const void*)(elem + 0x08), &outCmd.args)) return false;
        if (!SafeReadInt32((const void*)(elem + 0x10), &outCmd.category)) return false;
        if (!SafeReadInt32((const void*)(elem + 0x14), &outCmd.number)) return false;
        return true;
    }

    static Il2CppString* SafeGetArgString(void* argsList, int32_t argIdx) {
        if (!argsList || argIdx < 0) return nullptr;
        int32_t count = 0;
        if (!SafeReadInt32((const void*)((uintptr_t)argsList + 0x18), &count) || argIdx >= count) return nullptr;
        void* items = nullptr;
        if (!SafeReadPtr((const void*)((uintptr_t)argsList + 0x10), &items) || !items) return nullptr;
        Il2CppString* str = nullptr;
        return SafeReadMemory((const void*)((uintptr_t)items + 0x20 + (size_t)argIdx * 8), &str) ? str : nullptr;
    }

    static bool SafeSetArgString(void* argsList, int32_t argIdx, Il2CppString* newStr) {
        if (!argsList || argIdx < 0 || !newStr) return false;
        int32_t count = 0;
        if (!SafeReadInt32((const void*)((uintptr_t)argsList + 0x18), &count) || argIdx >= count) return false;
        void* items = nullptr;
        if (!SafeReadPtr((const void*)((uintptr_t)argsList + 0x10), &items) || !items) return false;
        return SafeWritePtr((void*)((uintptr_t)items + 0x20 + (size_t)argIdx * 8), newStr);
    }

    static int32_t ResolveTutorialStoryIdFromCommandList(void* pCmdList) {
        if (!pCmdList) return 0;
        int32_t totalCmds = SafeGetCommandListCount(pCmdList);
        if (totalCmds <= 0) return 0;

        for (int32_t i = 0; i < totalCmds; ++i) {
            CommandData cmd;
            if (!SafeGetCommandData(pCmdList, i, cmd)) continue;
            if (cmd.number == 12) { // VO command
                Il2CppString* sVo = SafeGetArgString(cmd.args, 0);
                if (!sVo) continue;
                std::string vo = Il2CppUtils::Il2CppStringToUtf8(sVo);
                size_t prefixPos = vo.find("vo_adv_");
                if (prefixPos != std::string::npos) {
                    size_t numStart = prefixPos + 7;
                    size_t under = vo.find('_', numStart);
                    std::string idStr = (under != std::string::npos) ?
                        vo.substr(numStart, under - numStart) : vo.substr(numStart);
                    if (!idStr.empty()) {
                        try {
                            int32_t sId = std::stoi(idStr);
                            if (sId > 0) {
                                char buf[128];
                                snprintf(buf, sizeof(buf), "[Story] Resolved tutorial story ID %d from VO command: '%s'", sId, vo.c_str());
                                Logger::Log(buf);
                                return sId;
                            }
                        } catch (...) {}
                    }
                }
            }
        }

        // Unvoiced tutorial fallback (Kokkoro tutorial 113)
        Logger::Log("[Story] No VO command found in tutorial storyCommandList, falling back to Story 113.");
        return 113;
    }

    static void PreprocessStoryScript(void* pStoryMgr, int32_t storyId, bool isTutorial = false) {
        if (!pStoryMgr || storyId <= 0) return;
        FreeAllStoryGCHandles();

        {
            std::lock_guard<std::mutex> lock(s_storyStateMutex);
            s_pretranslatedCmdIndices.clear();
        }
        {
            std::lock_guard<std::mutex> lock(s_logTranslationMutex);
            s_cmdIndexToLogTranslation.clear();
        }

        void* pCmdList = GetStoryCommandList(pStoryMgr);
        if (!pCmdList) {
            SafeReadPtr((const void*)((uintptr_t)pStoryMgr + 0xb0), &pCmdList);
        }
        if (!pCmdList) {
            Logger::Log("[Story] Could not retrieve storyCommandList from StoryManager.");
            return;
        }

        int32_t totalCmds = SafeGetCommandListCount(pCmdList);
        if (totalCmds <= 0) return;

        char buf[128];
        snprintf(buf, sizeof(buf), "[Story] Inspecting storyCommandList for Story %d (%d commands)...", storyId, totalCmds);
        Logger::Log(buf);

        std::vector<PageInfo> pages;
        PageInfo curPage;
        bool inPage = false;
        std::string storyTitle;

        // 1. Primary: query official story title from master data (StoryUtility::GetStoryChaptionTitle)
        std::string masterTitle = GetMasterStoryTitle(storyId);
        if (!masterTitle.empty()) {
            storyTitle = Translation::StripRubyAndTags(masterTitle);
            Translation::SetActiveStoryTitle(storyTitle);
            char tBuf[512];
            snprintf(tBuf, sizeof(tBuf), "[Story] Master Data Story %d Title: '%s'", storyId, storyTitle.c_str());
            Logger::Log(tBuf);
        }

        for (int32_t i = 0; i < totalCmds; ++i) {
            CommandData cmd;
            if (!SafeGetCommandData(pCmdList, i, cmd)) continue;

            // 2. Fallback: if master data title was not found, inspect script commands
            if (storyTitle.empty()) {
                std::string cmdName = cmd.name ? Il2CppUtils::Il2CppStringToUtf8(cmd.name) : "";
                if (cmd.number == 0 || cmd.number == 1 || cmd.number == 40 || cmdName == "title" || cmdName == "title_telop") {
                    Il2CppString* sTitle = SafeGetArgString(cmd.args, 0);
                    if (sTitle) {
                        std::string t = Il2CppUtils::Il2CppStringToUtf8(sTitle);
                        if (!t.empty()) {
                            storyTitle = Translation::StripRubyAndTags(t);
                            Translation::SetActiveStoryTitle(storyTitle);
                            snprintf(buf, sizeof(buf), "[Story] Fallback Script Story %d Title: '%s'", storyId, storyTitle.c_str());
                            Logger::Log(buf);
                        }
                    }
                }
            }

            if (cmd.number == 6) { // PRINT
                Il2CppString* sSpeaker = SafeGetArgString(cmd.args, 0);
                Il2CppString* sText = SafeGetArgString(cmd.args, 1);
                std::string speaker = sSpeaker ? Il2CppUtils::Il2CppStringToUtf8(sSpeaker) : "";
                std::string text = sText ? Il2CppUtils::Il2CppStringToUtf8(sText) : "";

                if (inPage && curPage.speaker == speaker) {
                    if (!text.empty()) {
                        curPage.text += text;
                    }
                    curPage.printCmdIndices.push_back(i);
                } else {
                    if (inPage && !curPage.printCmdIndices.empty()) {
                        curPage.text = Translation::NormalizeStoryNewlines(curPage.text);
                        pages.push_back(curPage);
                    }
                    curPage = PageInfo();
                    curPage.speaker = speaker;
                    curPage.text = text;
                    curPage.printCmdIndices.push_back(i);
                    inPage = true;
                }
            } else if (cmd.number == 11) { // CHOICE
                Il2CppString* sChoice = SafeGetArgString(cmd.args, 0);
                std::string choiceText = Translation::NormalizeStoryNewlines(
                    sChoice ? Il2CppUtils::Il2CppStringToUtf8(sChoice) : "");
                if (!choiceText.empty()) {
                    if (inPage) {
                        curPage.choiceCmdIndices.push_back(i);
                        curPage.choiceTexts.push_back(choiceText);
                    } else if (!pages.empty()) {
                        // In Priconne scripts, CHOICE commands typically follow TOUCH (10), after the dialogue page was closed.
                        pages.back().choiceCmdIndices.push_back(i);
                        pages.back().choiceTexts.push_back(choiceText);
                    }
                }
            } else if (cmd.number == 7 || cmd.number == 10 || cmd.number == 104) { // TAG, TOUCH, or TOUCH_TO_START
                if (inPage && !curPage.printCmdIndices.empty()) {
                    curPage.text = Translation::NormalizeStoryNewlines(curPage.text);
                    pages.push_back(curPage);
                    curPage = PageInfo();
                    inPage = false;
                }
            }
        }
        if (inPage && !curPage.printCmdIndices.empty()) {
            curPage.text = Translation::NormalizeStoryNewlines(curPage.text);
            pages.push_back(curPage);
        }

        snprintf(buf, sizeof(buf), "[Story] Parsed %zu dialogue pages in Story %d.", pages.size(), storyId);
        Logger::Log(buf);

        bool hasTimeline = Translation::HasStoryTimeline(storyId);

        if (!hasTimeline && Config::Current.dump_missing_strings) {
            std::vector<std::pair<std::string, std::string>> dumpPages;
            std::vector<std::vector<std::string>> dumpChoices;
            dumpPages.reserve(pages.size());
            dumpChoices.reserve(pages.size());

            for (const auto& pg : pages) {
                dumpPages.push_back({ pg.speaker, pg.text });
                dumpChoices.push_back(pg.choiceTexts);
            }

            Translation::SaveFullStoryTimeline(storyId, storyTitle, dumpPages, dumpChoices);
            snprintf(buf, sizeof(buf), "[Story] Instantly dumped full story timeline %d ('%s', %zu pages) to JSON!",
                     storyId, storyTitle.c_str(), pages.size());
            Logger::Log(buf);
        }

        size_t translatedCount = 0;
        size_t nextTimelineIdx = 0;

        if (Config::Current.enable_story_translation) {
            for (size_t p = 0; p < pages.size(); ++p) {
                const auto& page = pages[p];
                std::string transText;
                std::string transName;

                bool matchedPage = false;
                size_t matchedIdx = p;
                if (hasTimeline) {
                    matchedIdx = nextTimelineIdx;
                    if (Translation::MatchStoryTimelinePage(storyId, nextTimelineIdx, pages.size(),
                                                            page.text, page.speaker, transText, transName, &matchedIdx)) {
                        nextTimelineIdx = matchedIdx + 1;
                        matchedPage = true;
                    }
                }

                if (!matchedPage) {
                    if (!page.text.empty()) {
                        Translation::TranslateStory(page.text, transText);
                    }
                    if (!page.speaker.empty()) {
                        Translation::TranslateStory(page.speaker, transName);
                    }
                }

                if (page.speaker.empty()) {
                    transName.clear();
                }

                if (!transText.empty() || (!page.speaker.empty() && !transName.empty() && transName != page.speaker)) {
                    if (!page.speaker.empty() && !transName.empty()) {
                        Translation::RegisterActiveStoryPair(page.speaker, transName, true);
                    }
                    if (!page.text.empty() && !transText.empty()) {
                        Translation::RegisterActiveStoryPair(page.text, transText, false);
                    }

                    std::string cleanLogText = transText;
                    if (cleanLogText.size() >= 8 && cleanLogText[0] == '[' && cleanLogText[7] == ']') {
                        bool isHex = true;
                        for (size_t k = 1; k <= 6; ++k) {
                            if (!isxdigit((unsigned char)cleanLogText[k])) { isHex = false; break; }
                        }
                        if (isHex) {
                            cleanLogText = cleanLogText.substr(8);
                            if (cleanLogText.size() >= 3 && cleanLogText.substr(cleanLogText.size() - 3) == "[-]") {
                                cleanLogText = cleanLogText.substr(0, cleanLogText.size() - 3);
                            }
                        }
                    }

                    std::string colorCode;
                    bool hadResetTag = (page.text.size() >= 3 && page.text.compare(page.text.size() - 3, 3, "[-]") == 0);
                    if (page.text.size() >= 8 && page.text[0] == '[' && page.text[7] == ']') {
                        bool isHex = true;
                        for (size_t k = 1; k <= 6; ++k) {
                            if (!isxdigit((unsigned char)page.text[k])) { isHex = false; break; }
                        }
                        if (isHex && !transText.empty() && transText[0] != '[') {
                            colorCode = page.text.substr(0, 8);
                        }
                    }

                    Il2CppString* pNewName = (!page.speaker.empty() && !transName.empty())
                        ? Il2CppUtils::Utf8ToIl2CppString(transName) : nullptr;
                    if (pNewName) {
                        PinObject((Il2CppObject*)pNewName);
                    }

                    size_t numCmds = page.printCmdIndices.size();
                    if (numCmds > 0) {
                        std::vector<std::string> chunks(numCmds, "");
                        if (!transText.empty()) {
                            if (numCmds == 1) {
                                chunks[0] = colorCode + transText + (hadResetTag && !colorCode.empty() ? "[-]" : "");
                            } else {
                                std::vector<std::string> lines;
                                size_t start = 0;
                                while (start < transText.size()) {
                                    size_t end = transText.find('\n', start);
                                    if (end == std::string::npos) {
                                        lines.push_back(transText.substr(start));
                                        break;
                                    }
                                    lines.push_back(transText.substr(start, end - start));
                                    start = end + 1;
                                }
                                if (lines.empty()) lines.push_back("");

                                if (lines.size() <= numCmds) {
                                    for (size_t i = 0; i < lines.size(); ++i) {
                                        if (i == 0) {
                                            chunks[0] = colorCode + lines[0];
                                        } else {
                                            chunks[i] = "\n" + colorCode + lines[i];
                                        }
                                    }
                                } else {
                                    for (size_t i = 0; i < numCmds - 1; ++i) {
                                        if (i == 0) {
                                            chunks[0] = colorCode + lines[0];
                                        } else {
                                            chunks[i] = "\n" + colorCode + lines[i];
                                        }
                                    }
                                    std::string tail;
                                    for (size_t i = numCmds - 1; i < lines.size(); ++i) {
                                        tail += "\n";
                                        if (i == numCmds - 1 && !colorCode.empty()) {
                                            tail += colorCode;
                                        }
                                        tail += lines[i];
                                    }
                                    chunks[numCmds - 1] = tail;
                                }

                                if (hadResetTag && !colorCode.empty()) {
                                    for (size_t i = numCmds; i-- > 0; ) {
                                        if (!chunks[i].empty()) {
                                            chunks[i] += "[-]";
                                            break;
                                        }
                                    }
                                }
                            }
                        }

                        for (size_t c = 0; c < numCmds; ++c) {
                            CommandData cmd;
                            if (SafeGetCommandData(pCmdList, page.printCmdIndices[c], cmd)) {
                                if (pNewName) SafeSetArgString(cmd.args, 0, pNewName);
                                if (!transText.empty()) {
                                    Il2CppString* pChunk = Il2CppUtils::Utf8ToIl2CppString(chunks[c]);
                                    if (pChunk) {
                                        PinObject((Il2CppObject*)pChunk);
                                        if (SafeSetArgString(cmd.args, 1, pChunk)) {
                                            std::lock_guard<std::mutex> stateLock(s_storyStateMutex);
                                            s_pretranslatedCmdIndices.insert(page.printCmdIndices[c]);
                                        }
                                    }
                                }
                            }
                        }
                        if (!transText.empty()) {
                            translatedCount++;
                        }
                    }

                    std::string finalLogName = !transName.empty() ? transName : page.speaker;
                    {
                        std::lock_guard<std::mutex> lock(s_logTranslationMutex);
                        for (int32_t cIdx : page.printCmdIndices) {
                            s_cmdIndexToLogTranslation[cIdx] = { cleanLogText, finalLogName };
                        }
                    }
                }

                const size_t choiceBlockIdx = matchedPage ? matchedIdx : p;
                for (size_t c = 0; c < page.choiceCmdIndices.size(); ++c) {
                    std::string transChoice;
                    std::string origChoice = (c < page.choiceTexts.size()) ? page.choiceTexts[c] : "";
                    if (!origChoice.empty()) {
                        bool gotChoice = (hasTimeline && Translation::TranslateTimelineChoice(storyId, choiceBlockIdx, c, origChoice, transChoice));
                        if (!gotChoice) {
                            gotChoice = Translation::TranslateStory(origChoice, transChoice);
                        }
                        if (gotChoice && !transChoice.empty()) {
                            Translation::RegisterActiveStoryPair(origChoice, transChoice, false);
                            {
                                std::lock_guard<std::mutex> lock(s_logTranslationMutex);
                                s_cmdIndexToLogTranslation[page.choiceCmdIndices[c]] = { transChoice, "" };
                            }
                            Il2CppString* pNewChoice = Il2CppUtils::Utf8ToIl2CppString(transChoice);
                            if (pNewChoice) {
                                PinObject((Il2CppObject*)pNewChoice);
                                CommandData choiceCmd;
                                if (SafeGetCommandData(pCmdList, page.choiceCmdIndices[c], choiceCmd)) {
                                    SafeSetArgString(choiceCmd.args, 0, pNewChoice);
                                }
                            }
                        }
                    }
                }
            }

            snprintf(buf, sizeof(buf), "[Story] Pre-translated %zu / %zu story pages for Story %d (%s)!",
                     translatedCount, pages.size(), storyId, hasTimeline ? "timeline+dict" : "dict");
            Logger::Log(buf);

            // Rebuild game's internal AllTextLogDictionary only for genuine StoryManager (never TutorialStoryManager)
            if (translatedCount > 0 && !isTutorial && pStoryMgr) {
                bool isStoryMgr = false;
                if (Il2Cpp::il2cpp_object_get_class) {
                    Il2CppClass* k = Il2Cpp::il2cpp_object_get_class((Il2CppObject*)pStoryMgr);
                    Il2CppClass* storyMgrClass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Elements", "StoryManager");
                    if (k && storyMgrClass == k) isStoryMgr = true;
                }
                if (isStoryMgr) {
                    VoidThisFn pCreateAllTextLog = (VoidThisFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryManager", "CreateAllTextLogDictionary", 0);
                    if (pCreateAllTextLog) {
                        SafeRebuildAllTextLog(pStoryMgr, pCreateAllTextLog);
                        Logger::Log("[Story] Rebuilt AllTextLogDictionary from pre-translated storyCommandList.");
                    }
                }
            }
        }

        {
            std::lock_guard<std::mutex> lock(s_storyStateMutex);
            s_preprocessedStories.insert(storyId);
            if (Config::Current.enable_story_translation && !pages.empty() && translatedCount == pages.size()) {
                s_pretranslatedStories.insert(storyId);
            } else {
                s_pretranslatedStories.erase(storyId);
            }
        }
    }

    static void UpdateStoryIdFromManager(void* pStoryMgr) {
        if (!pStoryMgr) return;

        using GetPtrPropFn = void* (*)(void*, const void*);
        using GetIntPropFn = int32_t (*)(void*, const void*);
        static GetPtrPropFn s_getStoryScene = nullptr;
        static GetIntPropFn s_getPlayStoryId = nullptr;
        static GetPtrPropFn s_getTextLabel = nullptr;
        static GetPtrPropFn s_getNameLabel = nullptr;
        static GetPtrPropFn s_getDoubleLabel = nullptr;
        static std::once_flag s_scenePropsOnce;
        std::call_once(s_scenePropsOnce, []() {
            s_getStoryScene = (GetPtrPropFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryManager", "get_StoryScene", 0);
            s_getPlayStoryId = (GetIntPropFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryScene", "get_PlayStoryId", 0);
            s_getTextLabel = (GetPtrPropFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryScene", "get_TextLabel", 0);
            s_getNameLabel = (GetPtrPropFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryScene", "get_NameLabel", 0);
            s_getDoubleLabel = (GetPtrPropFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryScene", "get_DoubleLabel", 0);
        });

        int32_t storyId = 0;
        void* pScene = nullptr;
        if (s_getStoryScene) {
            __try { pScene = s_getStoryScene(pStoryMgr, nullptr); } __except (EXCEPTION_EXECUTE_HANDLER) { pScene = nullptr; }
        }
        if (pScene) {
            if (s_getPlayStoryId) {
                __try { storyId = s_getPlayStoryId(pScene, nullptr); } __except (EXCEPTION_EXECUTE_HANDLER) { storyId = 0; }
            }
            void* sTxt = nullptr;
            void* sNam = nullptr;
            void* sDbl = nullptr;
            __try {
                if (s_getTextLabel) sTxt = s_getTextLabel(pScene, nullptr);
                if (s_getNameLabel) sNam = s_getNameLabel(pScene, nullptr);
                if (s_getDoubleLabel) sDbl = s_getDoubleLabel(pScene, nullptr);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
            if (sTxt || sNam) UIHook::SetStoryLabels(sTxt, sNam);
            if (sDbl) UIHook::AddStoryLabel(sDbl);
        }

        if (storyId > 0) {
            Translation::OnStoryStart(storyId);
        }
    }

    static void Hook_StoryManager_StartStory(void* __this, const void* method) {
        UpdateStoryIdFromManager(__this);
        int32_t storyId = Translation::GetActiveStoryId();
        if (storyId > 0) {
            PreprocessStoryScript(__this, storyId);
        }
        if (o_StoryManager_StartStory) o_StoryManager_StartStory(__this, method);
        if (storyId <= 0) {
            UpdateStoryIdFromManager(__this);
            storyId = Translation::GetActiveStoryId();
            if (storyId > 0 && !IsStoryPreprocessed(storyId)) {
                PreprocessStoryScript(__this, storyId);
            }
        }
        char buf[128];
        snprintf(buf, sizeof(buf), "[Story] StoryManager::StartStory (Active Story ID: %d)", storyId);
        Logger::Log(buf);
    }

    static void Hook_StoryManager_ExitStory(void* __this, const void* method) {
        if (o_StoryManager_ExitStory) o_StoryManager_ExitStory(__this, method);
        ClearStoryState(Translation::GetActiveStoryId());
        FreeAllStoryGCHandles();
        {
            std::lock_guard<std::mutex> lock(s_logTranslationMutex);
            s_cmdIndexToLogTranslation.clear();
        }
        {
            std::lock_guard<std::mutex> lock(s_printCacheMutex);
            s_lastPrintApplied.clear();
        }
        Translation::OnStoryFinish();
        UIHook::ClearStoryLabels();
        Logger::Log("[Story] StoryManager::ExitStory (Finished Story)");
    }

    static void Hook_TutorialStoryManager_StartStory(void* __this, const void* method) {
        // Clear any stale active story ID from previous stories
        Translation::OnStoryFinish();
        {
            std::lock_guard<std::mutex> lock(s_printCacheMutex);
            s_lastPrintApplied.clear();
        }
        // Do NOT call UpdateStoryIdFromManager on TutorialStoryManager*
        if (o_TutorialStoryManager_StartStory) {
            o_TutorialStoryManager_StartStory(__this, method);
        }
        if (__this) {
            void* pCmdList = GetStoryCommandList(__this);
            if (!pCmdList) {
                SafeReadPtr((const void*)((uintptr_t)__this + 0xb0), &pCmdList);
            }
            int32_t tutStoryId = ResolveTutorialStoryIdFromCommandList(pCmdList);
            if (tutStoryId > 0) {
                ClearStoryState(tutStoryId);
                Translation::OnStoryStart(tutStoryId);
                PreprocessStoryScript(__this, tutStoryId, true /* isTutorial */);
            }
        }
        Logger::Log("[Story] TutorialStoryManager::StartStory (preprocessed tutorial script)");
    }

    static void Hook_TutorialStoryManager_ExitStory(void* __this, const void* method) {
        if (o_TutorialStoryManager_ExitStory) o_TutorialStoryManager_ExitStory(__this, method);
        ClearStoryState(Translation::GetActiveStoryId());
        FreeAllStoryGCHandles();
        {
            std::lock_guard<std::mutex> lock(s_logTranslationMutex);
            s_cmdIndexToLogTranslation.clear();
        }
        {
            std::lock_guard<std::mutex> lock(s_printCacheMutex);
            s_lastPrintApplied.clear();
        }
        Translation::OnStoryFinish();
        UIHook::ClearStoryLabels();
        Logger::Log("[Story] TutorialStoryManager::ExitStory (Finished Story)");
    }

    static bool HasNonEmptyIl2CppString(Il2CppString* str) {
        if (!str) return false;
        int32_t len = 0;
        return SafeReadInt32(&str->length, &len) && len > 0;
    }

    static bool SafeReadPrintPointers(void* __this, void** ppStoryMgr, Il2CppString** ppOrigName, Il2CppString** ppOrigText) {
        if (!__this) return false;
        static std::atomic<bool> rMgr{false}, rNameBak{false}, rNewName{false}, rTextBak{false}, rNewText{false};
        static size_t offMgr = 0x30, offNameBak = 0x78, offNewName = 0x88, offTextBak = 0x80, offNewText = 0x90;

        if (ppStoryMgr) {
            void* mgr = nullptr;
            size_t mgrOff = ResolveFieldOffset(__this, "storyManager", 0x30, rMgr, offMgr);
            if (!SafeReadPtr((const void*)((uintptr_t)__this + mgrOff), &mgr)) return false;
            *ppStoryMgr = mgr; // Strictly storyManager; NEVER fall back to tutorialStoryManager
        }
        if (ppOrigName) {
            Il2CppString* sName = nullptr;
            size_t nbOff = ResolveFieldOffset(__this, "<NameText>k__BackingField", 0x78, rNameBak, offNameBak);
            size_t nnOff = ResolveFieldOffset(__this, "newNameStr", 0x88, rNewName, offNewName);
            if (!SafeReadMemory((const void*)((uintptr_t)__this + nbOff), &sName)) return false;
            if (!HasNonEmptyIl2CppString(sName)) {
                SafeReadMemory((const void*)((uintptr_t)__this + nnOff), &sName);
            }
            *ppOrigName = sName;
        }
        if (ppOrigText) {
            Il2CppString* sText = nullptr;
            size_t tbOff = ResolveFieldOffset(__this, "<Text>k__BackingField", 0x80, rTextBak, offTextBak);
            size_t ntOff = ResolveFieldOffset(__this, "newTextStr", 0x90, rNewText, offNewText);
            if (!SafeReadMemory((const void*)((uintptr_t)__this + tbOff), &sText)) return false;
            if (!HasNonEmptyIl2CppString(sText)) {
                SafeReadMemory((const void*)((uintptr_t)__this + ntOff), &sText);
            }
            *ppOrigText = sText;
        }
        return true;
    }

    static bool SafeWritePrintPointers(void* __this, Il2CppString* newName, Il2CppString* newText) {
        if (!__this) return false;
        static std::atomic<bool> rNameBak{false}, rNewName{false}, rTextBak{false}, rNewText{false};
        static size_t offNameBak = 0x78, offNewName = 0x88, offTextBak = 0x80, offNewText = 0x90;
        bool ok = true;
        if (newText) {
            size_t tbOff = ResolveFieldOffset(__this, "<Text>k__BackingField", 0x80, rTextBak, offTextBak);
            size_t ntOff = ResolveFieldOffset(__this, "newTextStr", 0x90, rNewText, offNewText);
            if (!SafeWritePtr((void*)((uintptr_t)__this + tbOff), newText)) ok = false;
            if (!SafeWritePtr((void*)((uintptr_t)__this + ntOff), newText)) ok = false;
        }
        if (newName) {
            size_t nbOff = ResolveFieldOffset(__this, "<NameText>k__BackingField", 0x78, rNameBak, offNameBak);
            size_t nnOff = ResolveFieldOffset(__this, "newNameStr", 0x88, rNewName, offNewName);
            if (!SafeWritePtr((void*)((uintptr_t)__this + nbOff), newName)) ok = false;
            if (!SafeWritePtr((void*)((uintptr_t)__this + nnOff), newName)) ok = false;
        }
        return ok;
    }

    static void RegisterStoryLabels(void* __this) {
        if (!__this) return;
        static std::atomic<bool> rTxtLbl{false}, rNamLbl{false};
        static size_t offTxtLbl = 0x48, offNamLbl = 0x50;
        void* textLabel = nullptr;
        void* nameLabel = nullptr;
        SafeReadPtr((const void*)((uintptr_t)__this + ResolveFieldOffset(__this, "textLabel", 0x48, rTxtLbl, offTxtLbl)), &textLabel);
        SafeReadPtr((const void*)((uintptr_t)__this + ResolveFieldOffset(__this, "nameLabel", 0x50, rNamLbl, offNamLbl)), &nameLabel);

        if (textLabel || nameLabel) {
            UIHook::SetStoryLabels(textLabel, nameLabel);
        }
    }

    static void EnsurePrintAppliedIfReverted(void* __this) {
        if (!__this) return;
        Il2CppString* cachedName = nullptr;
        Il2CppString* cachedText = nullptr;
        {
            std::lock_guard<std::mutex> lock(s_printCacheMutex);
            auto it = s_lastPrintApplied.find(__this);
            if (it == s_lastPrintApplied.end()) return;
            cachedName = it->second.first;
            cachedText = it->second.second;
        }

        Il2CppString* curName = nullptr;
        Il2CppString* curText = nullptr;
        SafeReadPrintPointers(__this, nullptr, &curName, &curText);

        Il2CppString* restoreName = nullptr;
        Il2CppString* restoreText = nullptr;
        if (cachedText && curText && curText != cachedText) {
            std::string curUtf8 = Il2CppUtils::Il2CppStringToUtf8(curText);
            if (Translation::IsUntranslatedJapaneseStoryField(curUtf8)) {
                restoreText = cachedText;
            }
        }
        if (cachedName && curName && curName != cachedName) {
            std::string curNameUtf8 = Il2CppUtils::Il2CppStringToUtf8(curName);
            if (Translation::IsUntranslatedJapaneseStoryField(curNameUtf8)) {
                restoreName = cachedName;
            }
        }
        if (restoreName || restoreText) {
            SafeWritePrintPointers(__this, restoreName, restoreText);
        }
    }

    static void ProcessStoryPrint(void* __this) {
        if (!__this) return;

        RegisterStoryLabels(__this);

        void* pStoryMgr = nullptr;
        Il2CppString* pOrigName = nullptr;
        Il2CppString* pOrigText = nullptr;

        if (!SafeReadPrintPointers(__this, &pStoryMgr, &pOrigName, &pOrigText)) {
            return;
        }

        if (Translation::GetActiveStoryId() <= 0 && pStoryMgr) {
            UpdateStoryIdFromManager(pStoryMgr);
        }

        std::string origName = Il2CppUtils::Il2CppStringToUtf8(pOrigName);
        std::string origText = Translation::NormalizeStoryNewlines(Il2CppUtils::Il2CppStringToUtf8(pOrigText));
        if (origText.empty()) return;

        bool alreadyPretranslated = IsCommandPretranslated(__this);
        bool textHasJp = !alreadyPretranslated && Translation::IsUntranslatedJapaneseStoryField(origText);
        bool nameHasJp = !origName.empty() && Translation::IsUntranslatedJapaneseStoryField(origName);

        // If already pre-translated in PreprocessStoryScript (no Japanese remains), skip block matching/dumping
        if (!textHasJp) {
            if (nameHasJp && Config::Current.enable_story_translation) {
                std::string trName;
                if (Translation::TranslateStory(origName, trName) && !trName.empty()) {
                    Il2CppString* pNewName = Il2CppUtils::Utf8ToIl2CppString(trName);
                    if (pNewName) {
                        PinObject((Il2CppObject*)pNewName);
                        SafeWritePrintPointers(__this, pNewName, nullptr);
                    }
                }
            }
            return;
        }

        bool translated = false;
        std::string transText;
        std::string transName;

        if (Config::Current.enable_story_translation) {
            if (Translation::TranslateStoryBlock(origText, origName, transText, transName)) {
                translated = true;

                // Preserve hex color tag (e.g. [3C404E]) if origText had one and transText does not
                if (origText.size() >= 8 && origText[0] == '[' && origText[7] == ']') {
                    bool isHex = true;
                    for (size_t k = 1; k <= 6; ++k) {
                        if (!isxdigit((unsigned char)origText[k])) { isHex = false; break; }
                    }
                    if (isHex && !transText.empty() && transText[0] != '[') {
                        std::string colorCode = origText.substr(0, 8);
                        transText = colorCode + transText;
                    }
                }

                Il2CppString* newText = !transText.empty() ? Il2CppUtils::Utf8ToIl2CppString(transText) : nullptr;
                Il2CppString* newName = (!origName.empty() && !transName.empty() && transName != origName)
                    ? Il2CppUtils::Utf8ToIl2CppString(transName) : nullptr;
                if (newText) PinObject((Il2CppObject*)newText);
                if (newName) PinObject((Il2CppObject*)newName);

                SafeWritePrintPointers(__this, newName, newText);
                {
                    std::lock_guard<std::mutex> lock(s_printCacheMutex);
                    s_lastPrintApplied[__this] = { newName, newText };
                }
            }
        }

        if (!translated && Config::Current.dump_missing_strings) {
            if (!IsStoryPreprocessed(Translation::GetActiveStoryId())) {
                Translation::DumpStoryBlock(origName, origText);
            }
        }
    }

    static void EnsureTutorialPreprocessedFromPrint(void* __this) {
        if (!__this || Translation::GetActiveStoryId() > 0) return;
        static std::atomic<bool> rTutMgr{false};
        static size_t offTutMgr = 0x38;
        void* pTutMgr = nullptr;
        size_t tmOff = ResolveFieldOffset(__this, "tutorialStoryManager", 0x38, rTutMgr, offTutMgr);
        if (SafeReadPtr((const void*)((uintptr_t)__this + tmOff), &pTutMgr) && pTutMgr) {
            void* pCmdList = GetStoryCommandList(pTutMgr);
            if (!pCmdList) {
                SafeReadPtr((const void*)((uintptr_t)pTutMgr + 0xb0), &pCmdList);
            }
            int32_t tutStoryId = ResolveTutorialStoryIdFromCommandList(pCmdList);
            if (tutStoryId > 0) {
                Translation::OnStoryStart(tutStoryId);
                if (!IsStoryPreprocessed(tutStoryId)) {
                    PreprocessStoryScript(pTutMgr, tutStoryId, true /* isTutorial */);
                }
            }
        }
    }

    static void Hook_StoryCommandPrint_SetCommandParam(void* __this, const void* method) {
        RegisterStoryLabels(__this);
        EnsureTutorialPreprocessedFromPrint(__this);
        if (o_StoryCommandPrint_SetCommandParam) {
            o_StoryCommandPrint_SetCommandParam(__this, method);
        }
    }

    static void Hook_StoryCommandPrint_ExecCommand(void* __this, const void* method) {
        RegisterStoryLabels(__this);
        if (o_StoryCommandPrint_ExecCommand) {
            o_StoryCommandPrint_ExecCommand(__this, method);
        }
    }

    static void Hook_StoryCommandPrint_TutorialExecCommand(void* __this, const void* method) {
        RegisterStoryLabels(__this);
        EnsureTutorialPreprocessedFromPrint(__this);
        if (o_StoryCommandPrint_TutorialExecCommand) {
            o_StoryCommandPrint_TutorialExecCommand(__this, method);
        }
    }

    static void Hook_StoryCommandPrint_setPrintText(void* __this, void* finishAction, const void* method) {
        RegisterStoryLabels(__this);
        int32_t activeStoryId = Translation::GetActiveStoryId();
        if (activeStoryId <= 0 && __this) {
            void* pStoryMgr = nullptr;
            SafeReadPrintPointers(__this, &pStoryMgr, nullptr, nullptr);
            if (pStoryMgr) {
                UpdateStoryIdFromManager(pStoryMgr);
                activeStoryId = Translation::GetActiveStoryId();
            } else {
                static std::atomic<bool> rTutMgr{false};
                static size_t offTutMgr = 0x38;
                void* pTutMgr = nullptr;
                size_t tmOff = ResolveFieldOffset(__this, "tutorialStoryManager", 0x38, rTutMgr, offTutMgr);
                if (SafeReadPtr((const void*)((uintptr_t)__this + tmOff), &pTutMgr) && pTutMgr) {
                    void* pCmdList = GetStoryCommandList(pTutMgr);
                    if (!pCmdList) {
                        SafeReadPtr((const void*)((uintptr_t)pTutMgr + 0xb0), &pCmdList);
                    }
                    int32_t tutStoryId = ResolveTutorialStoryIdFromCommandList(pCmdList);
                    if (tutStoryId > 0) {
                        Translation::OnStoryStart(tutStoryId);
                        activeStoryId = tutStoryId;
                        if (!IsStoryPreprocessed(activeStoryId)) {
                            PreprocessStoryScript(pTutMgr, activeStoryId, true /* isTutorial */);
                        }
                    }
                }
            }
        }

        ProcessStoryPrint(__this);
        if (o_StoryCommandPrint_setPrintText) {
            o_StoryCommandPrint_setPrintText(__this, finishAction, method);
        }
    }

    static void Hook_StoryCommandPrint_OnCompleteTypewrite(void* __this, const void* method) {
        RegisterStoryLabels(__this);
        EnsurePrintAppliedIfReverted(__this);
        if (o_StoryCommandPrint_OnCompleteTypewrite) {
            o_StoryCommandPrint_OnCompleteTypewrite(__this, method);
        }
    }

    static void Hook_StoryCommandPrint_FinishTypeWrite(void* __this, bool isForce, const void* method) {
        RegisterStoryLabels(__this);
        EnsurePrintAppliedIfReverted(__this);
        if (o_StoryCommandPrint_FinishTypeWrite) {
            o_StoryCommandPrint_FinishTypeWrite(__this, isForce, method);
        }
    }

    static void Hook_StoryCommandPrint_TutorialOnCompleteTypewrite(void* __this, const void* method) {
        RegisterStoryLabels(__this);
        EnsurePrintAppliedIfReverted(__this);
        if (o_StoryCommandPrint_TutorialOnCompleteTypewrite) {
            o_StoryCommandPrint_TutorialOnCompleteTypewrite(__this, method);
        }
    }

    static void Hook_StoryCommandPrint_TutorialFinishTypeWrite(void* __this, bool isForce, const void* method) {
        RegisterStoryLabels(__this);
        EnsurePrintAppliedIfReverted(__this);
        if (o_StoryCommandPrint_TutorialFinishTypeWrite) {
            o_StoryCommandPrint_TutorialFinishTypeWrite(__this, isForce, method);
        }
    }

    static void Hook_StoryChoiceController_OpenChoiceButton(void* __this, Il2CppString* labelText, int32_t tagId, int32_t affectParam, bool isAutoChoice, int32_t commandIndex, const void* method) {
        if (IsStoryPretranslated(Translation::GetActiveStoryId())) {
            if (o_StoryChoiceController_OpenChoiceButton) {
                o_StoryChoiceController_OpenChoiceButton(__this, labelText, tagId, affectParam, isAutoChoice, commandIndex, method);
            }
            return;
        }

        if (labelText && Config::Current.enable_story_translation) {
            std::string origText = Il2CppUtils::Il2CppStringToUtf8(labelText);
            if (!origText.empty() && Translation::IsUntranslatedJapaneseStoryField(origText)) {
                std::string transChoice;
                if (Translation::TranslateStoryChoice(commandIndex, origText, transChoice) ||
                    Translation::TranslateStory(origText, transChoice)) {
                    Il2CppString* pNew = Il2CppUtils::Utf8ToIl2CppString(transChoice);
                    if (pNew) {
                        PinObject((Il2CppObject*)pNew);
                        labelText = pNew;
                    }
                } else if (Config::Current.dump_missing_strings) {
                    if (!IsStoryPreprocessed(Translation::GetActiveStoryId())) {
                        Translation::DumpStoryChoice(origText);
                    }
                }
            }
        }

        if (o_StoryChoiceController_OpenChoiceButton) {
            o_StoryChoiceController_OpenChoiceButton(__this, labelText, tagId, affectParam, isAutoChoice, commandIndex, method);
        }
    }

    typedef void (*SetupLogDataFn)(void* __this, void* pLogInfo, int32_t logIndex, void* voicePlayCallback, void* moviePlayCallback, bool isAllTextLastLog, int32_t sfcCharaType, const void* method);
    static SetupLogDataFn o_StoryLogContainer_SetupLogData = nullptr;

    static void Hook_StoryLogContainer_SetupLogData(void* __this, void* pLogInfo, int32_t logIndex, void* voicePlayCallback, void* moviePlayCallback, bool isAllTextLastLog, int32_t sfcCharaType, const void* method) {
        if (pLogInfo) {
            int32_t cmdIdx = 0;
            Il2CppString* pText = nullptr;
            Il2CppString* pName = nullptr;

            if (SafeReadStoryLogInfo(pLogInfo, cmdIdx, &pName, &pText)) {
                std::string origText = pText ? Il2CppUtils::Il2CppStringToUtf8(pText) : "";
                std::string origName = pName ? Il2CppUtils::Il2CppStringToUtf8(pName) : "";

                std::string transText;
                std::string transName;

                // 1. Exact match by CommandIndex in preprocessed story script
                {
                    std::lock_guard<std::mutex> lock(s_logTranslationMutex);
                    auto it = s_cmdIndexToLogTranslation.find(cmdIdx);
                    if (it != s_cmdIndexToLogTranslation.end()) {
                        transText = it->second.text;
                        transName = it->second.name;
                    }
                }

                // 2. Fallback to dictionary / story translation lookup by original text
                if (transText.empty() && !origText.empty()) {
                    Translation::TranslateStory(origText, transText);
                    if (transText.empty()) {
                        Translation::TranslateText(origText, transText);
                    }
                }
                if (transName.empty() && !origName.empty()) {
                    Translation::TranslateStory(origName, transName);
                    if (transName.empty()) {
                        Translation::TranslateText(origName, transName);
                    }
                }

                // Strip any inherited scene color prefix [XXXXXX]...[-] if present in transText
                if (transText.size() >= 8 && transText[0] == '[' && transText[7] == ']') {
                    bool isHex = true;
                    for (size_t k = 1; k <= 6; ++k) {
                        if (!isxdigit((unsigned char)transText[k])) { isHex = false; break; }
                    }
                    if (isHex) {
                        transText = transText.substr(8);
                        if (transText.size() >= 3 && transText.substr(transText.size() - 3) == "[-]") {
                            transText = transText.substr(0, transText.size() - 3);
                        }
                    }
                }

                Il2CppString* pNewText = nullptr;
                Il2CppString* pNewName = nullptr;

                if (!transText.empty()) {
                    pNewText = Il2CppUtils::Utf8ToIl2CppString(transText);
                    if (pNewText) PinObject((Il2CppObject*)pNewText);
                }

                if (!transName.empty()) {
                    pNewName = Il2CppUtils::Utf8ToIl2CppString(transName);
                    if (pNewName) PinObject((Il2CppObject*)pNewName);
                }

                SafeWriteStoryLogInfo(pLogInfo, pNewName, pNewText);
            }
        }

        if (o_StoryLogContainer_SetupLogData) {
            o_StoryLogContainer_SetupLogData(__this, pLogInfo, logIndex, voicePlayCallback, moviePlayCallback, isAllTextLastLog, sfcCharaType, method);
        }
    }

    // ------------------------------------------------------------------------
    // Elements.StoryCommandMovie & SubtitleData In-Memory Translation (Issue C)
    // ------------------------------------------------------------------------
    typedef void (*StoryCommandMovie_ExecCommandFn)(void* __this, const void* method);
    static StoryCommandMovie_ExecCommandFn o_StoryCommandMovie_SetCommandParam = nullptr;
    static StoryCommandMovie_ExecCommandFn o_StoryCommandMovie_ExecCommand = nullptr;
    static StoryCommandMovie_ExecCommandFn o_StoryCommandMovie_TutorialExecCommand = nullptr;

    typedef void (*SubtitleManager_InitializeFn)(void* __this, int64_t movieId, const void* method);
    typedef void (*SubtitleManager_UpdateTimeFn)(void* __this, float time, const void* method);
    typedef void (*SubtitleManager_SetOverrideLabelFn)(void* __this, void* label, const void* method);
    static SubtitleManager_InitializeFn o_SubtitleManager_Initialize = nullptr;
    static SubtitleManager_UpdateTimeFn o_SubtitleManager_UpdateTime = nullptr;
    static SubtitleManager_SetOverrideLabelFn o_SubtitleManager_SetOverrideSubtitleLabel = nullptr;
    static VoidThisFn o_SubtitleManager_Exit = nullptr;
    static VoidThisFn o_SubtitleManager_Wakeup = nullptr;
    static VoidThisFn o_SubtitleManager_Sleep = nullptr;

    static void ResolveSubtitleArrayHelpers(Il2CppClass* (*&fnGetElemClass)(Il2CppClass*),
                                            uint32_t (*&fnArrayElemSize)(Il2CppClass*)) {
        static bool s_resolved = false;
        static Il2CppClass* (*s_fnGetElem)(Il2CppClass*) = nullptr;
        static uint32_t (*s_fnElemSize)(Il2CppClass*) = nullptr;
        if (!s_resolved) {
            s_resolved = true;
#if !defined(_WIN32)
            ModuleHandle_t ga = Il2Cpp::GetGameAssembly();
            if (ga) {
                s_fnGetElem = (Il2CppClass* (*)(Il2CppClass*))dlsym(ga, "il2cpp_class_get_element_class");
                s_fnElemSize = (uint32_t (*)(Il2CppClass*))dlsym(ga, "il2cpp_array_element_size");
            }
#endif
        }
        fnGetElemClass = s_fnGetElem;
        fnArrayElemSize = s_fnElemSize;
    }

    static bool TryTranslateSubtitleRecordList(void* pRecordList, void* pSubtitleDataKey = nullptr) {
        if (!pRecordList) return false;
        if (!Config::Current.enable_story_translation && !Config::Current.enable_ui_translation) return false;

        // SubtitleData.recordList is a List<SubtitleRecord>
        // _items is at +0x10, _size is at +0x18 on 64-bit IL2CPP
        int32_t count = 0;
        if (!SafeReadInt32((const void*)((uintptr_t)pRecordList + 0x18), &count) || count <= 0 || count > 5000) return false;
        void* items = nullptr;
        if (!SafeReadPtr((const void*)((uintptr_t)pRecordList + 0x10), &items) || !items) return false;

        int activeMovieId = Translation::GetActiveMovieId();

        Il2CppClass* (*fnGetElemClass)(Il2CppClass*) = nullptr;
        uint32_t (*fnArrayElemSize)(Il2CppClass*) = nullptr;
        ResolveSubtitleArrayHelpers(fnGetElemClass, fnArrayElemSize);

        bool isValueType = true; // .SubtitleRecord is a C# ValueType struct
        size_t elemStride = sizeof(float) * 2 + sizeof(void*); // 16 bytes on ARM64
        size_t textOffset = sizeof(void*);                      // +0x08 unboxed
        size_t startTimeOffset = 0x00;

        Il2CppClass* itemsClass = Il2Cpp::il2cpp_object_get_class ? Il2Cpp::il2cpp_object_get_class((Il2CppObject*)items) : nullptr;
        Il2CppClass* elemClass = (itemsClass && fnGetElemClass) ? fnGetElemClass(itemsClass) : nullptr;
        if (!elemClass) {
            elemClass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "", "SubtitleRecord");
            if (!elemClass) {
                elemClass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Elements", "SubtitleRecord");
            }
        }

        if (elemClass && Il2Cpp::il2cpp_class_is_valuetype) {
            isValueType = Il2Cpp::il2cpp_class_is_valuetype(elemClass);
        }
        if (itemsClass && fnArrayElemSize) {
            uint32_t sz = fnArrayElemSize(itemsClass);
            if (sz > 0 && sz <= 256) elemStride = sz;
        } else if (!isValueType) {
            elemStride = sizeof(void*);
        }

        const size_t objHeaderSize = sizeof(void*) * 2; // 0x10 on 64-bit
        if (elemClass && Il2Cpp::il2cpp_class_get_field_from_name && Il2Cpp::il2cpp_field_get_offset) {
            FieldInfo* tf = Il2Cpp::il2cpp_class_get_field_from_name(elemClass, "text");
            if (!tf) tf = Il2Cpp::il2cpp_class_get_field_from_name(elemClass, "_text");
            if (tf) {
                size_t rawOff = Il2Cpp::il2cpp_field_get_offset(tf);
                textOffset = isValueType && rawOff >= objHeaderSize ? (rawOff - objHeaderSize) : rawOff;
            } else if (!isValueType) {
                textOffset = 0x18;
            }

            FieldInfo* sf = Il2Cpp::il2cpp_class_get_field_from_name(elemClass, "startTime");
            if (!sf) sf = Il2Cpp::il2cpp_class_get_field_from_name(elemClass, "_startTime");
            if (sf) {
                size_t rawOff = Il2Cpp::il2cpp_field_get_offset(sf);
                startTimeOffset = isValueType && rawOff >= objHeaderSize ? (rawOff - objHeaderSize) : rawOff;
            } else if (!isValueType) {
                startTimeOffset = 0x10;
            }
        } else if (!isValueType) {
            startTimeOffset = 0x10;
            textOffset = 0x18;
        }

        int32_t translatedCount = 0;
        for (int32_t i = 0; i < count; ++i) {
            void* recBase = nullptr;
            uintptr_t slotAddr = (uintptr_t)items + 0x20 + (size_t)i * elemStride;
            if (isValueType) {
                recBase = (void*)slotAddr;
            } else {
                if (!SafeReadPtr((const void*)slotAddr, &recBase) || !recBase) continue;
                void* klassProbe = nullptr;
                if (!SafeReadPtr(recBase, &klassProbe) || !klassProbe) continue;
            }

            Il2CppString* sOrig = nullptr;
            if (!SafeReadMemory((const void*)((uintptr_t)recBase + textOffset), &sOrig) || !sOrig) continue;
            std::string origUtf8 = Il2CppUtils::Il2CppStringToUtf8(sOrig);
            if (origUtf8.empty()) continue;

            float startTime = -1.0f;
            SafeReadMemory((const void*)((uintptr_t)recBase + startTimeOffset), &startTime);

            std::string tl;
            if (!Translation::TranslateMovieSubtitle(activeMovieId, i, startTime, origUtf8, tl)) {
                if (!Translation::TranslateUIPath("*", origUtf8, tl)) {
                    Translation::TranslateText(origUtf8, tl);
                }
            }

            if (!tl.empty() && tl != origUtf8) {
                Il2CppString* sNew = Il2CppUtils::Utf8ToIl2CppString(tl);
                if (sNew) {
                    PinObject((Il2CppObject*)sNew);
                    if (SafeWritePtr((void*)((uintptr_t)recBase + textOffset), sNew)) {
                        translatedCount++;
                    }
                }
            }
        }

        if (pSubtitleDataKey) {
            std::lock_guard<std::mutex> lock(s_subtitleMutex);
            s_translatedSubtitleDataSet.insert(pSubtitleDataKey);
        }

        char logBuf[192];
        snprintf(logBuf, sizeof(logBuf),
                 "[Movie] SubtitleData parsed %d cues (%s, stride=%zu, textOff=0x%zx): translated %d (movieId=%d).",
                 count, isValueType ? "ValueType" : "Class", elemStride, textOffset, translatedCount, activeMovieId);
        Logger::Log(logBuf);
        return true;
    }

    static void ProcessSubtitleManager(void* pSubMgr, bool translateData, int32_t* outRecCount = nullptr, void** outDataPtr = nullptr) {
        if (outRecCount) *outRecCount = 0;
        if (outDataPtr) *outDataPtr = nullptr;
        if (!pSubMgr) return;
        static std::atomic<bool> rData{false}, rSub{false}, rOvr{false}, rUse{false}, rRecList{false};
        static size_t offData = 0x28, offSub = 0x18, offOvr = 0x30, offUse = 0x40, offRecList = 0x10;

        size_t oSub = ResolveFieldOffset(pSubMgr, "subTitleLabel", 0x18, rSub, offSub);
        size_t oOvr = ResolveFieldOffset(pSubMgr, "overrideSubtitleLabel", 0x30, rOvr, offOvr);
        size_t oUse = ResolveFieldOffset(pSubMgr, "useLabel", 0x40, rUse, offUse);
        void* pSubLbl = nullptr;
        void* pOvrLbl = nullptr;
        void* pUseLbl = nullptr;
        SafeReadPtr((const void*)((uintptr_t)pSubMgr + oSub), &pSubLbl);
        SafeReadPtr((const void*)((uintptr_t)pSubMgr + oOvr), &pOvrLbl);
        SafeReadPtr((const void*)((uintptr_t)pSubMgr + oUse), &pUseLbl);
        if (pSubLbl || pOvrLbl || pUseLbl) {
            UIHook::SetSubtitleLabels(pSubLbl, pOvrLbl, pUseLbl);
        }

        size_t oData = ResolveFieldOffset(pSubMgr, "data", 0x28, rData, offData);
        void* pData = nullptr;
        if (SafeReadPtr((const void*)((uintptr_t)pSubMgr + oData), &pData) && pData) {
            if (outDataPtr) *outDataPtr = pData;
            size_t oRecList = ResolveFieldOffset(pData, "recordList", 0x10, rRecList, offRecList);
            void* pRecList = nullptr;
            if (SafeReadPtr((const void*)((uintptr_t)pData + oRecList), &pRecList) && pRecList) {
                int32_t cnt = 0;
                if (SafeReadInt32((const void*)((uintptr_t)pRecList + 0x18), &cnt) && cnt > 0 && cnt <= 5000) {
                    if (outRecCount) *outRecCount = cnt;
                }
                if (translateData) {
                    bool alreadyDone = false;
                    {
                        std::lock_guard<std::mutex> lock(s_subtitleMutex);
                        alreadyDone = (s_translatedSubtitleDataSet.find(pData) != s_translatedSubtitleDataSet.end());
                    }
                    if (!alreadyDone) {
                        TryTranslateSubtitleRecordList(pRecList, pData);
                    }
                }
            }
        }
    }

    static std::atomic<int> s_movieUpdateDiagCount{0};
    static float s_lastMovieUpdateDiagTime = -999.0f;

    static void Hook_SubtitleManager_Initialize(void* __this, int64_t movieId, const void* method) {
        if (movieId > 0) {
            Translation::SetActiveMovieId((int)movieId);
        }
        s_movieUpdateDiagCount.store(0);
        s_lastMovieUpdateDiagTime = -999.0f;
        {
            std::lock_guard<std::mutex> lock(s_subtitleMutex);
            s_translatedSubtitleDataSet.clear();
        }
        if (o_SubtitleManager_Initialize) {
            o_SubtitleManager_Initialize(__this, movieId, method);
        }
        if (movieId > 0) {
            Translation::SetActiveMovieId((int)movieId);
        }
        int32_t recCount = 0;
        void* pData = nullptr;
        ProcessSubtitleManager(__this, true, &recCount, &pData);

        static std::atomic<bool> rSub{false}, rOvr{false}, rUse{false}, rShow{false}, rUseOvr{false};
        static size_t offSub = 0x18, offOvr = 0x30, offUse = 0x40, offShow = 0x24, offUseOvr = 0x38;
        void* pSubLbl = nullptr;
        void* pOvrLbl = nullptr;
        void* pUseLbl = nullptr;
        uint8_t isShow = 0, isUseOvr = 0;
        if (__this) {
            SafeReadPtr((const void*)((uintptr_t)__this + ResolveFieldOffset(__this, "subTitleLabel", 0x18, rSub, offSub)), &pSubLbl);
            SafeReadPtr((const void*)((uintptr_t)__this + ResolveFieldOffset(__this, "overrideSubtitleLabel", 0x30, rOvr, offOvr)), &pOvrLbl);
            SafeReadPtr((const void*)((uintptr_t)__this + ResolveFieldOffset(__this, "useLabel", 0x40, rUse, offUse)), &pUseLbl);
            SafeReadMemory((const void*)((uintptr_t)__this + ResolveFieldOffset(__this, "_IsShow_k__BackingField", 0x24, rShow, offShow)), &isShow);
            SafeReadMemory((const void*)((uintptr_t)__this + ResolveFieldOffset(__this, "isUseOverrideLabel", 0x38, rUseOvr, offUseOvr)), &isUseOvr);
        }

        char logBuf[256];
        snprintf(logBuf, sizeof(logBuf),
                 "[Movie] SubtitleManager::Initialize(movieId=%lld, active=%d) mgr=%p data=%p recCount=%d isShow=%u useOvr=%u sub=%p ovr=%p use=%p hasSubJson=%d",
                 (long long)movieId, Translation::GetActiveMovieId(), __this, pData, recCount,
                 (unsigned)isShow, (unsigned)isUseOvr, pSubLbl, pOvrLbl, pUseLbl,
                 Translation::HasMovieSubtitles(Translation::GetActiveMovieId()) ? 1 : 0);
        Logger::Log(logBuf);
        void* diagLbl = pUseLbl ? pUseLbl : (pOvrLbl ? pOvrLbl : pSubLbl);
        if (diagLbl) UIHook::LogSubtitleLabelDiagnostics("Init", diagLbl);
    }

    static void Hook_SubtitleManager_UpdateTime(void* __this, float time, const void* method) {
        int32_t recCount = 0;
        void* pData = nullptr;
        ProcessSubtitleManager(__this, true, &recCount, &pData);
        if (o_SubtitleManager_UpdateTime) {
            o_SubtitleManager_UpdateTime(__this, time, method);
        }
        if (!__this) return;

        static std::atomic<bool> rUse{false}, rSub{false}, rIdx{false}, rShow{false};
        static size_t offUse = 0x40, offSub = 0x18, offIdx = 0x20, offShow = 0x24;
        void* activeLbl = nullptr;
        SafeReadPtr((const void*)((uintptr_t)__this + ResolveFieldOffset(__this, "useLabel", 0x40, rUse, offUse)), &activeLbl);
        if (!activeLbl) {
            SafeReadPtr((const void*)((uintptr_t)__this + ResolveFieldOffset(__this, "subTitleLabel", 0x18, rSub, offSub)), &activeLbl);
        }
        int32_t cueIdx = -1;
        uint8_t isShow = 0;
        SafeReadInt32((const void*)((uintptr_t)__this + ResolveFieldOffset(__this, "idx", 0x20, rIdx, offIdx)), &cueIdx);
        SafeReadMemory((const void*)((uintptr_t)__this + ResolveFieldOffset(__this, "_IsShow_k__BackingField", 0x24, rShow, offShow)), &isShow);

        bool forceCueFallback = (pData == nullptr || recCount <= 0);
        int diagN = s_movieUpdateDiagCount.load();
        if (diagN < 4 || (time - s_lastMovieUpdateDiagTime >= 3.0f && diagN < 12)) {
            s_movieUpdateDiagCount.fetch_add(1);
            s_lastMovieUpdateDiagTime = time;
            char dbuf[224];
            snprintf(dbuf, sizeof(dbuf),
                     "[MovieDiag] UpdateTime(t=%.2f) active=%d pData=%p recCount=%d idx=%d isShow=%u activeLbl=%p fallback=%d",
                     time, Translation::GetActiveMovieId(), pData, recCount, cueIdx, (unsigned)isShow,
                     activeLbl, forceCueFallback ? 1 : 0);
            Logger::Log(dbuf);
            if (activeLbl) UIHook::LogSubtitleLabelDiagnostics("UpdateTime", activeLbl);
        }

        if (activeLbl) {
            UIHook::EnsureSubtitleLabelTranslated(activeLbl, cueIdx, time, forceCueFallback);
        }
    }

    static void Hook_SubtitleManager_SetOverrideSubtitleLabel(void* __this, void* label, const void* method) {
        if (label) {
            UIHook::SetSubtitleLabels(nullptr, label, label);
        }
        if (o_SubtitleManager_SetOverrideSubtitleLabel) {
            o_SubtitleManager_SetOverrideSubtitleLabel(__this, label, method);
        }
        ProcessSubtitleManager(__this, false);
        char dbuf[160];
        snprintf(dbuf, sizeof(dbuf), "[MovieDiag] SubtitleManager::SetOverrideSubtitleLabel(mgr=%p, label=%p)", __this, label);
        Logger::Log(dbuf);
        if (label) UIHook::LogSubtitleLabelDiagnostics("SetOverride", label);
    }

    static VoidThisFn o_MovieManager_ExitSubTitle = nullptr;
    typedef void (*MovieManager_DispSubTitleFn)(void* __this, void* playerInfo, const void* method);
    static MovieManager_DispSubTitleFn o_MovieManager_dispSubTitle = nullptr;

    static void Hook_SubtitleManager_Wakeup(void* __this, const void* method) {
        if (o_SubtitleManager_Wakeup) o_SubtitleManager_Wakeup(__this, method);
        char dbuf[128];
        snprintf(dbuf, sizeof(dbuf), "[MovieDiag] SubtitleManager::Wakeup(mgr=%p, activeMovie=%d)", __this, Translation::GetActiveMovieId());
        Logger::Log(dbuf);
    }

    static void Hook_SubtitleManager_Sleep(void* __this, const void* method) {
        UIHook::StopMovieSubtitleTracking();
        Translation::SetActiveMovieId(0);
        if (o_SubtitleManager_Sleep) o_SubtitleManager_Sleep(__this, method);
        char dbuf[128];
        snprintf(dbuf, sizeof(dbuf), "[MovieDiag] SubtitleManager::Sleep(mgr=%p, activeMovie=%d)", __this, Translation::GetActiveMovieId());
        Logger::Log(dbuf);
    }

    static void Hook_MovieManager_dispSubTitle(void* __this, void* playerInfo, const void* method) {
        if (o_MovieManager_dispSubTitle) o_MovieManager_dispSubTitle(__this, playerInfo, method);

        int activeMovieId = Translation::GetActiveMovieId();

        // Resolve SubtitleManager from MovieManager
        static std::atomic<bool> rSubMgr{false};
        static size_t offSubMgr = 0;
        size_t subOff = ResolveFieldOffset(__this, "subtitle", 0, rSubMgr, offSubMgr);
        void* pSubMgr = nullptr;
        if (subOff > 0) {
            SafeReadPtr((const void*)((uintptr_t)__this + subOff), &pSubMgr);
        }

        void* activeLbl = nullptr;
        if (pSubMgr) {
            int32_t recCount = 0;
            void* pData = nullptr;
            ProcessSubtitleManager(pSubMgr, true, &recCount, &pData);

            static std::atomic<bool> rSub{false}, rOvr{false}, rUse{false};
            static size_t offSub = 0x18, offOvr = 0x30, offUse = 0x40;
            void* pSubLbl = nullptr;
            void* pOvrLbl = nullptr;
            void* pUseLbl = nullptr;
            SafeReadPtr((const void*)((uintptr_t)pSubMgr + ResolveFieldOffset(pSubMgr, "subTitleLabel", 0x18, rSub, offSub)), &pSubLbl);
            SafeReadPtr((const void*)((uintptr_t)pSubMgr + ResolveFieldOffset(pSubMgr, "overrideSubtitleLabel", 0x30, rOvr, offOvr)), &pOvrLbl);
            SafeReadPtr((const void*)((uintptr_t)pSubMgr + ResolveFieldOffset(pSubMgr, "useLabel", 0x40, rUse, offUse)), &pUseLbl);

            activeLbl = pUseLbl ? pUseLbl : (pOvrLbl ? pOvrLbl : pSubLbl);
            UIHook::SetSubtitleLabels(pSubLbl, pOvrLbl, activeLbl);
        }

        uint32_t playerHandle = 0;
        if (playerInfo) {
            static std::atomic<bool> rHandle{false};
            static size_t offHandle = 0x10;
            size_t handleOff = ResolveFieldOffset(playerInfo, "Handle", 0x10, rHandle, offHandle);
            void* rawHandle = nullptr;
            if (SafeReadPtr((const void*)((uintptr_t)playerInfo + handleOff), &rawHandle)) {
                playerHandle = (uint32_t)(uintptr_t)rawHandle;
            }
        }

        // Start autonomous subtitle tracking
        UIHook::StartMovieSubtitleTracking(activeMovieId, activeLbl, __this, pSubMgr, playerHandle);
    }

    static void Hook_MovieManager_ExitSubTitle(void* __this, const void* method) {
        UIHook::StopMovieSubtitleTracking();
        Translation::SetActiveMovieId(0);
        if (o_MovieManager_ExitSubTitle) o_MovieManager_ExitSubTitle(__this, method);
        Logger::Log("[MovieDiag] MovieManager::ExitSubTitle()");
    }

    static void Hook_SubtitleManager_Exit(void* __this, const void* method) {
        UIHook::StopMovieSubtitleTracking();
        Translation::SetActiveMovieId(0);
        if (o_SubtitleManager_Exit) {
            o_SubtitleManager_Exit(__this, method);
        }
        {
            std::lock_guard<std::mutex> lock(s_subtitleMutex);
            s_translatedSubtitleDataSet.clear();
        }
        UIHook::ClearSubtitleLabels();
    }

    static bool SafeMatchStoryCommandMovieKlass(void* obj, Il2CppClass* movieCmdClass, Il2CppClass** outKlass) {
        if (!obj || !outKlass || !Il2Cpp::il2cpp_object_get_class) return false;
        __try {
            Il2CppClass* klass = Il2Cpp::il2cpp_object_get_class((Il2CppObject*)obj);
            if (!klass) return false;
            if (movieCmdClass) {
                bool matches = false;
                for (Il2CppClass* p = klass; p != nullptr;
                     p = Il2Cpp::il2cpp_class_get_parent ? Il2Cpp::il2cpp_class_get_parent(p) : nullptr) {
                    if (p == movieCmdClass) {
                        matches = true;
                        break;
                    }
                }
                if (!matches) return false;
            }
            *outKlass = klass;
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static bool IsEmptyRetStub(void* addr) {
        if (!addr) return true;
#if defined(_WIN32)
        uint8_t b[4] = {};
        if (!SafeReadMemory(addr, &b)) return false;
        if (b[0] == 0xC3) return true;
        if (b[0] == 0xC2 && b[1] == 0x00 && b[2] == 0x00) return true;
#elif defined(__aarch64__)
        uint32_t insn = 0;
        if (!SafeReadMemory(addr, &insn)) return false;
        if (insn == 0xD65F03C0u) return true;
#endif
        return false;
    }

    static void InspectStoryCommandMovie(void* __this) {
        if (!__this || !Il2Cpp::il2cpp_object_get_class || !Il2Cpp::il2cpp_class_get_field_from_name || !Il2Cpp::il2cpp_field_get_offset) {
            return;
        }
        void* klassProbe = nullptr;
        if (!SafeReadPtr(__this, &klassProbe) || !klassProbe) return;

        Il2CppClass* movieCmdClass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Elements", "StoryCommandMovie");
        Il2CppClass* klass = nullptr;
        if (!SafeMatchStoryCommandMovieKlass(__this, movieCmdClass, &klass) || !klass) {
            return;
        }

        // StoryCommandMovie.movieId is protected long (Int64) at 0x48
        FieldInfo* midField = Il2Cpp::il2cpp_class_get_field_from_name(klass, "movieId");
        if (!midField) midField = Il2Cpp::il2cpp_class_get_field_from_name(klass, "_movieId");
        if (midField) {
            size_t off = Il2Cpp::il2cpp_field_get_offset(midField);
            int64_t val64 = 0;
            if (SafeReadPtr((const void*)((uintptr_t)__this + off), (void**)&val64) && val64 > 100 && val64 <= INT32_MAX) {
                Translation::SetActiveMovieId((int32_t)val64);
            }
        }

        // Also inspect StoryCommandMovie.movieManager -> MovieManager.subtitle (SubtitleManager)
        FieldInfo* mmField = Il2Cpp::il2cpp_class_get_field_from_name(klass, "movieManager");
        if (mmField) {
            size_t mmOff = Il2Cpp::il2cpp_field_get_offset(mmField);
            void* pMovieMgr = nullptr;
            if (SafeReadPtr((const void*)((uintptr_t)__this + mmOff), &pMovieMgr) && pMovieMgr) {
                static std::atomic<bool> rSubMgr{false};
                static size_t offSubMgr = 0;
                Il2CppClass* mmKlass = Il2Cpp::il2cpp_object_get_class((Il2CppObject*)pMovieMgr);
                if (mmKlass) {
                    size_t subOff = ResolveFieldOffset(pMovieMgr, "subtitle", 0, rSubMgr, offSubMgr);
                    if (subOff > 0) {
                        void* pSubMgr = nullptr;
                        if (SafeReadPtr((const void*)((uintptr_t)pMovieMgr + subOff), &pSubMgr) && pSubMgr) {
                            ProcessSubtitleManager(pSubMgr, true);
                        }
                    }
                }
            }
        }
    }

    static void Hook_StoryCommandMovie_SetCommandParam(void* __this, const void* method) {
        InspectStoryCommandMovie(__this);
        if (o_StoryCommandMovie_SetCommandParam) o_StoryCommandMovie_SetCommandParam(__this, method);
        InspectStoryCommandMovie(__this);
    }

    static void Hook_StoryCommandMovie_ExecCommand(void* __this, const void* method) {
        InspectStoryCommandMovie(__this);
        if (o_StoryCommandMovie_ExecCommand) o_StoryCommandMovie_ExecCommand(__this, method);
        InspectStoryCommandMovie(__this);
    }

    static void Hook_StoryCommandMovie_TutorialExecCommand(void* __this, const void* method) {
        InspectStoryCommandMovie(__this);
        if (o_StoryCommandMovie_TutorialExecCommand) o_StoryCommandMovie_TutorialExecCommand(__this, method);
        InspectStoryCommandMovie(__this);
    }

    bool Install() {
        // 1. Hook StoryManager StartStory and ExitStory
        void* pStartStory = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryManager", "StartStory", 0);
        if (pStartStory) {
            if (Hook::CreateHook(pStartStory, (void*)Hook_StoryManager_StartStory, (void**)&o_StoryManager_StartStory)) {
                Logger::Log("[Story] Hooked StoryManager::StartStory.");
            }
        }

        void* pExitStory = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryManager", "ExitStory", 0);
        if (pExitStory) {
            if (Hook::CreateHook(pExitStory, (void*)Hook_StoryManager_ExitStory, (void**)&o_StoryManager_ExitStory)) {
                Logger::Log("[Story] Hooked StoryManager::ExitStory.");
            }
        }

        // 2. Hook TutorialStoryManager
        void* pTutStartStory = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "TutorialStoryManager", "StartStory", 0);
        if (pTutStartStory) {
            if (Hook::CreateHook(pTutStartStory, (void*)Hook_TutorialStoryManager_StartStory, (void**)&o_TutorialStoryManager_StartStory)) {
                Logger::Log("[Story] Hooked TutorialStoryManager::StartStory.");
            }
        }

        void* pTutExitStory = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "TutorialStoryManager", "ExitStory", 0);
        if (pTutExitStory) {
            if (Hook::CreateHook(pTutExitStory, (void*)Hook_TutorialStoryManager_ExitStory, (void**)&o_TutorialStoryManager_ExitStory)) {
                Logger::Log("[Story] Hooked TutorialStoryManager::ExitStory.");
            }
        }

        // 3. Hook StoryCommandPrint SetCommandParam, ExecCommand, setPrintText, and typewriter completion
        void* pSetCommandParam = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryCommandPrint", "SetCommandParam", 0);
        if (pSetCommandParam) {
            if (Hook::CreateHook(pSetCommandParam, (void*)Hook_StoryCommandPrint_SetCommandParam, (void**)&o_StoryCommandPrint_SetCommandParam)) {
                Logger::Log("[Story] Hooked StoryCommandPrint::SetCommandParam.");
            }
        }

        void* pExecCommand = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryCommandPrint", "ExecCommand", 0);
        if (pExecCommand) {
            if (Hook::CreateHook(pExecCommand, (void*)Hook_StoryCommandPrint_ExecCommand, (void**)&o_StoryCommandPrint_ExecCommand)) {
                Logger::Log("[Story] Hooked StoryCommandPrint::ExecCommand.");
            }
        }

        void* pTutExecCommand = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryCommandPrint", "TutorialExecCommand", 0);
        if (pTutExecCommand) {
            if (Hook::CreateHook(pTutExecCommand, (void*)Hook_StoryCommandPrint_TutorialExecCommand, (void**)&o_StoryCommandPrint_TutorialExecCommand)) {
                Logger::Log("[Story] Hooked StoryCommandPrint::TutorialExecCommand.");
            }
        }

        void* pSetPrintText = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryCommandPrint", "setPrintText", 1);
        if (pSetPrintText) {
            if (Hook::CreateHook(pSetPrintText, (void*)Hook_StoryCommandPrint_setPrintText, (void**)&o_StoryCommandPrint_setPrintText)) {
                Logger::Log("[Story] Hooked StoryCommandPrint::setPrintText.");
            }
        }

        void* pOnCompleteTw = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryCommandPrint", "OnCompleteTypewrite", 0);
        if (pOnCompleteTw) {
            if (Hook::CreateHook(pOnCompleteTw, (void*)Hook_StoryCommandPrint_OnCompleteTypewrite, (void**)&o_StoryCommandPrint_OnCompleteTypewrite)) {
                Logger::Log("[Story] Hooked StoryCommandPrint::OnCompleteTypewrite.");
            }
        }

        void* pFinishTw = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryCommandPrint", "FinishTypeWrite", 1);
        if (pFinishTw) {
            if (Hook::CreateHook(pFinishTw, (void*)Hook_StoryCommandPrint_FinishTypeWrite, (void**)&o_StoryCommandPrint_FinishTypeWrite)) {
                Logger::Log("[Story] Hooked StoryCommandPrint::FinishTypeWrite.");
            }
        }

        void* pTutOnCompleteTw = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryCommandPrint", "TutorialOnCompleteTypewrite", 0);
        if (pTutOnCompleteTw) {
            if (Hook::CreateHook(pTutOnCompleteTw, (void*)Hook_StoryCommandPrint_TutorialOnCompleteTypewrite, (void**)&o_StoryCommandPrint_TutorialOnCompleteTypewrite)) {
                Logger::Log("[Story] Hooked StoryCommandPrint::TutorialOnCompleteTypewrite.");
            }
        }

        void* pTutFinishTw = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryCommandPrint", "TutorialFinishTypeWrite", 1);
        if (pTutFinishTw) {
            if (Hook::CreateHook(pTutFinishTw, (void*)Hook_StoryCommandPrint_TutorialFinishTypeWrite, (void**)&o_StoryCommandPrint_TutorialFinishTypeWrite)) {
                Logger::Log("[Story] Hooked StoryCommandPrint::TutorialFinishTypeWrite.");
            }
        }

        // 4. Hook StoryChoiceController OpenChoiceButton
        void* pOpenChoice = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryChoiceController", "OpenChoiceButton", 5);
        if (pOpenChoice) {
            if (Hook::CreateHook(pOpenChoice, (void*)Hook_StoryChoiceController_OpenChoiceButton, (void**)&o_StoryChoiceController_OpenChoiceButton)) {
                Logger::Log("[Story] Hooked StoryChoiceController::OpenChoiceButton.");
            }
        }

        // 5. Hook StoryLogContainer SetupLogData for Backlog translation
        void* pSetupLogData = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryLogContainer", "SetupLogData", 6);
        if (pSetupLogData) {
            if (Hook::CreateHook(pSetupLogData, (void*)Hook_StoryLogContainer_SetupLogData, (void**)&o_StoryLogContainer_SetupLogData)) {
                Logger::Log("[Story] Hooked StoryLogContainer::SetupLogData.");
            }
        }

        // 6. Hook StoryCommandMovie (Assembly-CSharp.dll Elements.StoryCommandMovie)
        Il2CppClass* movieCmdClass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Elements", "StoryCommandMovie");
        if (movieCmdClass) {
            void* pSetParam = Il2CppUtils::FindMethodAddr(movieCmdClass, "SetCommandParam", -1);
            if (!pSetParam) pSetParam = Il2CppUtils::GetMethodAddr(movieCmdClass, "SetCommandParam", 0);
            if (pSetParam && !IsEmptyRetStub(pSetParam) &&
                Hook::CreateHook(pSetParam, (void*)Hook_StoryCommandMovie_SetCommandParam, (void**)&o_StoryCommandMovie_SetCommandParam)) {
                Logger::Log("[Story] Hooked StoryCommandMovie::SetCommandParam.");
            }

            void* pExec = Il2CppUtils::FindMethodAddr(movieCmdClass, "ExecCommand", -1);
            if (!pExec) pExec = Il2CppUtils::GetMethodAddr(movieCmdClass, "ExecCommand", 0);
            if (pExec && !IsEmptyRetStub(pExec) &&
                Hook::CreateHook(pExec, (void*)Hook_StoryCommandMovie_ExecCommand, (void**)&o_StoryCommandMovie_ExecCommand)) {
                Logger::Log("[Story] Hooked StoryCommandMovie::ExecCommand.");
            }

            void* pTutExec = Il2CppUtils::FindMethodAddr(movieCmdClass, "TutorialExecCommand", -1);
            if (!pTutExec) pTutExec = Il2CppUtils::GetMethodAddr(movieCmdClass, "TutorialExecCommand", 0);
            if (pTutExec && !IsEmptyRetStub(pTutExec) &&
                Hook::CreateHook(pTutExec, (void*)Hook_StoryCommandMovie_TutorialExecCommand, (void**)&o_StoryCommandMovie_TutorialExecCommand)) {
                Logger::Log("[Story] Hooked StoryCommandMovie::TutorialExecCommand.");
            } else if (pTutExec && IsEmptyRetStub(pTutExec)) {
                Logger::Log("[Story] Skipped StoryCommandMovie::TutorialExecCommand (empty ret stub / ICF folded).");
            }
        }

        // 7. Hook SubtitleManager (Initialize, UpdateTime, SetOverrideSubtitleLabel, Exit)
        Il2CppClass* subMgrClass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Elements", "SubtitleManager");
        if (subMgrClass) {
            void* pSubInit = Il2CppUtils::GetMethodAddr(subMgrClass, "Initialize", 1);
            if (pSubInit && Hook::CreateHook(pSubInit, (void*)Hook_SubtitleManager_Initialize, (void**)&o_SubtitleManager_Initialize)) {
                Logger::Log("[Movie] Hooked SubtitleManager::Initialize.");
            }
            void* pSubUpdate = Il2CppUtils::GetMethodAddr(subMgrClass, "UpdateTime", 1);
            if (pSubUpdate && Hook::CreateHook(pSubUpdate, (void*)Hook_SubtitleManager_UpdateTime, (void**)&o_SubtitleManager_UpdateTime)) {
                Logger::Log("[Movie] Hooked SubtitleManager::UpdateTime.");
            }
            void* pSubOvr = Il2CppUtils::GetMethodAddr(subMgrClass, "SetOverrideSubtitleLabel", 1);
            if (pSubOvr && Hook::CreateHook(pSubOvr, (void*)Hook_SubtitleManager_SetOverrideSubtitleLabel, (void**)&o_SubtitleManager_SetOverrideSubtitleLabel)) {
                Logger::Log("[Movie] Hooked SubtitleManager::SetOverrideSubtitleLabel.");
            }
            void* pSubExit = Il2CppUtils::GetMethodAddr(subMgrClass, "Exit", 0);
            if (pSubExit && Hook::CreateHook(pSubExit, (void*)Hook_SubtitleManager_Exit, (void**)&o_SubtitleManager_Exit)) {
                Logger::Log("[Movie] Hooked SubtitleManager::Exit.");
            }
            void* pSubWake = Il2CppUtils::GetMethodAddr(subMgrClass, "Wakeup", 0);
            if (pSubWake && Hook::CreateHook(pSubWake, (void*)Hook_SubtitleManager_Wakeup, (void**)&o_SubtitleManager_Wakeup)) {
                Logger::Log("[Movie] Hooked SubtitleManager::Wakeup.");
            }
            void* pSubSleep = Il2CppUtils::GetMethodAddr(subMgrClass, "Sleep", 0);
            if (pSubSleep && Hook::CreateHook(pSubSleep, (void*)Hook_SubtitleManager_Sleep, (void**)&o_SubtitleManager_Sleep)) {
                Logger::Log("[Movie] Hooked SubtitleManager::Sleep.");
            }
        }

        Il2CppClass* movieMgrClass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Elements", "MovieManager");
        if (movieMgrClass) {
            void* pDispSub = Il2CppUtils::GetMethodAddr(movieMgrClass, "dispSubTitle", 1);
            if (pDispSub && Hook::CreateHook(pDispSub, (void*)Hook_MovieManager_dispSubTitle, (void**)&o_MovieManager_dispSubTitle)) {
                Logger::Log("[Movie] Hooked MovieManager::dispSubTitle.");
            }
            void* pExitSub = Il2CppUtils::GetMethodAddr(movieMgrClass, "ExitSubTitle", 0);
            if (pExitSub && Hook::CreateHook(pExitSub, (void*)Hook_MovieManager_ExitSubTitle, (void**)&o_MovieManager_ExitSubTitle)) {
                Logger::Log("[Movie] Hooked MovieManager::ExitSubTitle.");
            }
        }

        return true;
    }
}
