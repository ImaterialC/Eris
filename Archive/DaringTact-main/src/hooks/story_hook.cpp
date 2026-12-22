#include "story_hook.h"
#include "ui_hook.h"
#include "hook/detour.h"
#include "il2cpp/il2cpp_utils.h"
#include "translation/translation_mgr.h"
#include "config.h"
#include "logger.h"
#include <stdio.h>
#include <vector>
#include <mutex>

namespace StoryHook {
    typedef void (*VoidThisFn)(void* __this, const void* method);
    static VoidThisFn o_StoryManager_StartStory = nullptr;
    static VoidThisFn o_StoryManager_ExitStory = nullptr;
    static VoidThisFn o_TutorialStoryManager_StartStory = nullptr;
    static VoidThisFn o_TutorialStoryManager_ExitStory = nullptr;

    static VoidThisFn o_StoryCommandPrint_SetCommandParam = nullptr;
    static VoidThisFn o_StoryCommandPrint_ExecCommand = nullptr;
    static VoidThisFn o_StoryCommandPrint_TutorialExecCommand = nullptr;

    typedef void (*SetPrintTextFn)(void* __this, void* finishAction, const void* method);
    static SetPrintTextFn o_StoryCommandPrint_setPrintText = nullptr;

    typedef void (*OpenChoiceButtonFn)(void* __this, Il2CppString* labelText, int32_t tagId, int32_t affectParam, bool isAutoChoice, int32_t commandIndex, const void* method);
    static OpenChoiceButtonFn o_StoryChoiceController_OpenChoiceButton = nullptr;

    static std::vector<uintptr_t> s_activeStoryGCHandles;
    static std::mutex s_gcHandlesMutex;
    static int32_t s_lastStoryId = 0;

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
        __try {
            outCmdIdx = *(int32_t*)((uintptr_t)pLogInfo + 0x00);
            if (ppName) *ppName = *(Il2CppString**)((uintptr_t)pLogInfo + 0x10);
            if (ppText) *ppText = *(Il2CppString**)((uintptr_t)pLogInfo + 0x18);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static bool SafeWriteStoryLogInfo(void* pLogInfo, Il2CppString* pName, Il2CppString* pText) {
        if (!pLogInfo) return false;
        __try {
            if (pName) *(Il2CppString**)((uintptr_t)pLogInfo + 0x10) = pName;
            if (pText) *(Il2CppString**)((uintptr_t)pLogInfo + 0x18) = pText;
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    typedef void* (*GetMasterDataManagerFn)();
    typedef void* (*GetMasterStoryDetailFn)(void* __this);
    typedef void* (*GetStoryDetailRowFn)(void* __this, int32_t storyId);
    typedef Il2CppString* (*ObscuredStringToStringFn)(void* __this);
    typedef Il2CppString* (*GetStoryChaptionTitleFn)(int32_t storyId);

    static GetMasterDataManagerFn s_fnGetMasterDataManager = nullptr;
    static GetMasterStoryDetailFn s_fnGetMasterStoryDetail = nullptr;
    static GetStoryDetailRowFn s_fnGetStoryDetailRow = nullptr;
    static ObscuredStringToStringFn s_fnObscuredStringToString = nullptr;
    static GetStoryChaptionTitleFn s_fnGetStoryChaptionTitle = nullptr;
    static bool s_triedResolveStoryMaster = false;

    static void ResolveStoryMaster() {
        if (s_triedResolveStoryMaster) return;
        s_triedResolveStoryMaster = true;

        // 1. Get MasterDataManager instance provider
        void* addrMdm = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StaminaPointUtility", "get_masterDataManager", 0);
        if (!addrMdm) {
            addrMdm = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "ApaUtility", "get_masterDataManager", 0);
        }
        if (!addrMdm) {
            addrMdm = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "BgmResourceReductionUtility", "get_masterDataManager", 0);
        }
        if (!addrMdm) {
            addrMdm = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "ExtraEquipPair", "get_masterDataMgr", 0);
        }
        if (!addrMdm) {
            Il2CppClass* mdmClass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Elements.Data", "MasterDataManager");
            if (mdmClass && Il2Cpp::il2cpp_class_get_parent && Il2Cpp::il2cpp_class_get_method_from_name && Il2Cpp::il2cpp_method_get_pointer) {
                Il2CppClass* parentClass = Il2Cpp::il2cpp_class_get_parent(mdmClass);
                if (parentClass) {
                    const MethodInfo* mi = Il2Cpp::il2cpp_class_get_method_from_name(parentClass, "get_Instance", 0);
                    if (mi) {
                        addrMdm = (void*)Il2Cpp::il2cpp_method_get_pointer(mi);
                    }
                }
            }
        }
        if (addrMdm) {
            s_fnGetMasterDataManager = (GetMasterDataManagerFn)addrMdm;
            Logger::Log("[Story] Resolved MasterDataManager provider!");
        } else {
            Logger::Log("[Story] Could not resolve MasterDataManager provider.");
        }

        // 2. Get masterStoryDetail getter on MasterDataManager
        void* addrStoryDetail = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements.Data", "MasterDataManager", "get_masterStoryDetail", 0);
        if (addrStoryDetail) {
            s_fnGetMasterStoryDetail = (GetMasterStoryDetailFn)addrStoryDetail;
            Logger::Log("[Story] Resolved MasterDataManager::get_masterStoryDetail!");
        } else {
            Logger::Log("[Story] Could not resolve MasterDataManager::get_masterStoryDetail.");
        }

        // 3. Get row getter on story_detail master table (BEEMCBAGCAE in new update, JNMONIALJPG in old)
        Il2CppClass* jnClass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "", "BEEMCBAGCAE");
        if (!jnClass) {
            jnClass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "", "JNMONIALJPG");
        }
        if (jnClass) {
            void* addrRow = Il2CppUtils::GetMethodAddr(jnClass, "BCLGOLJFIHD", 1);
            if (!addrRow) {
                addrRow = Il2CppUtils::GetMethodAddr(jnClass, "GBBKCPKMALH", 1);
            }
            if (!addrRow) {
                addrRow = Il2CppUtils::GetMethodAddr(jnClass, "PAHKBAIHOBF", 1);
            }
            if (!addrRow) {
                addrRow = Il2CppUtils::GetMethodAddr(jnClass, "FGGNGJDACAC", 1);
            }
            if (!addrRow) {
                addrRow = Il2CppUtils::GetMethodAddr(jnClass, "HPLIALLHNAG", 1);
            }
            if (!addrRow) {
                addrRow = Il2CppUtils::GetMethodAddr(jnClass, "LNJJODDLLHJ", 1);
            }
            if (addrRow) {
                s_fnGetStoryDetailRow = (GetStoryDetailRowFn)addrRow;
                Logger::Log("[Story] Resolved story_detail row getter!");
            } else {
                Logger::Log("[Story] Could not resolve story_detail row getter.");
            }
        } else {
            Logger::Log("[Story] Could not find class BEEMCBAGCAE / JNMONIALJPG.");
        }

        // 4. Get ObscuredString::ToString
        void* addrToString = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "CodeStage.AntiCheat.ObscuredTypes", "ObscuredString", "ToString", 0);
        if (addrToString) {
            s_fnObscuredStringToString = (ObscuredStringToStringFn)addrToString;
            Logger::Log("[Story] Resolved ObscuredString::ToString!");
        } else {
            Logger::Log("[Story] Could not resolve ObscuredString::ToString.");
        }

        // 5. Fallback caption title: Elements.StoryUtility::GetStoryChaptionTitle
        void* addrCaption = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryUtility", "GetStoryChaptionTitle", 1);
        if (addrCaption) {
            s_fnGetStoryChaptionTitle = (GetStoryChaptionTitleFn)addrCaption;
            Logger::Log("[Story] Resolved Elements.StoryUtility::GetStoryChaptionTitle!");
        }
    }

    static void* SafeGetMasterDataManager(GetMasterDataManagerFn fn) {
        if (!fn) return nullptr;
        __try {
            return fn();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static void* SafeGetMasterStoryDetail(GetMasterStoryDetailFn fn, void* pMdm) {
        if (!pMdm) return nullptr;
        __try {
            if (fn) return fn(pMdm);
            return *(void**)((uintptr_t)pMdm + 0x430);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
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
        __try {
            return *(void**)((uintptr_t)ptr + offset);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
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
        if (s_fnGetMasterDataManager && s_fnGetStoryDetailRow && s_fnObscuredStringToString) {
            void* pMdm = SafeGetMasterDataManager(s_fnGetMasterDataManager);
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

                        char diagBuf[1024];
                        snprintf(diagBuf, sizeof(diagBuf),
                            "[Story] story_detail %d row strings: 0x28='%s', 0x30='%s', 0x60='%s', 0x78='%s'",
                            storyId, s28.c_str(), s30.c_str(), s60.c_str(), s78.c_str());
                        Logger::Log(diagBuf);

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
            if (pCaption && pCaption->length > 0) {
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

    static std::set<int32_t> s_preprocessedStories;

    struct PageInfo {
        std::string speaker;
        std::string text;
        std::vector<int32_t> printCmdIndices;
        std::vector<int32_t> choiceCmdIndices;
        std::vector<std::string> choiceTexts;
    };

    static void* GetStoryCommandList(void* pStoryMgr) {
        if (!pStoryMgr) return nullptr;
        __try {
            Il2CppClass* klass = Il2Cpp::il2cpp_object_get_class((Il2CppObject*)pStoryMgr);
            for (Il2CppClass* c = klass; c != nullptr; c = Il2Cpp::il2cpp_class_get_parent(c)) {
                FieldInfo* field = Il2Cpp::il2cpp_class_get_field_from_name(c, "storyCommandList");
                if (field) {
                    size_t offset = Il2Cpp::il2cpp_field_get_offset(field);
                    return *(void**)((uintptr_t)pStoryMgr + offset);
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        return nullptr;
    }

    static int32_t SafeGetCommandListCount(void* pList) {
        if (!pList) return 0;
        __try {
            return *(int32_t*)((uintptr_t)pList + 0x18);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return 0;
        }
    }

    static bool SafeGetCommandData(void* pList, int32_t index, CommandData& outCmd) {
        if (!pList || index < 0) return false;
        __try {
            int32_t count = *(int32_t*)((uintptr_t)pList + 0x18);
            if (index >= count) return false;
            void* items = *(void**)((uintptr_t)pList + 0x10);
            if (!items) return false;
            uintptr_t elem = (uintptr_t)items + 0x20 + (size_t)index * 24;
            outCmd.name = *(Il2CppString**)(elem + 0x00);
            outCmd.args = *(void**)(elem + 0x08);
            outCmd.category = *(int32_t*)(elem + 0x10);
            outCmd.number = *(int32_t*)(elem + 0x14);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static Il2CppString* SafeGetArgString(void* argsList, int32_t argIdx) {
        if (!argsList || argIdx < 0) return nullptr;
        __try {
            int32_t count = *(int32_t*)((uintptr_t)argsList + 0x18);
            if (argIdx >= count) return nullptr;
            void* items = *(void**)((uintptr_t)argsList + 0x10);
            if (!items) return nullptr;
            return *(Il2CppString**)((uintptr_t)items + 0x20 + (size_t)argIdx * 8);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static bool SafeSetArgString(void* argsList, int32_t argIdx, Il2CppString* newStr) {
        if (!argsList || argIdx < 0 || !newStr) return false;
        __try {
            int32_t count = *(int32_t*)((uintptr_t)argsList + 0x18);
            if (argIdx >= count) return false;
            void* items = *(void**)((uintptr_t)argsList + 0x10);
            if (!items) return false;
            *(Il2CppString**)((uintptr_t)items + 0x20 + (size_t)argIdx * 8) = newStr;
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static void PreprocessStoryScript(void* pStoryMgr, int32_t storyId) {
        if (!pStoryMgr || storyId <= 0) return;
        FreeAllStoryGCHandles();

        {
            std::lock_guard<std::mutex> lock(s_logTranslationMutex);
            s_cmdIndexToLogTranslation.clear();
        }

        void* pCmdList = GetStoryCommandList(pStoryMgr);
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
                if (cmd.number == 0 || cmd.number == 40 || cmdName == "title" || cmdName == "title_telop") {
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
                        if (curPage.text.empty()) {
                            curPage.text = text;
                        } else if (text.find(curPage.text) == 0) {
                            curPage.text = text;
                        } else if (curPage.text.find(text) != 0) {
                            curPage.text += "\n" + text;
                        }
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
                std::string choiceText = sChoice ? Il2CppUtils::Il2CppStringToUtf8(sChoice) : "";
                if (inPage) {
                    curPage.choiceCmdIndices.push_back(i);
                    curPage.choiceTexts.push_back(Translation::NormalizeStoryNewlines(choiceText));
                }
            } else if (cmd.number == 10 || cmd.number == 104) { // TOUCH or TOUCH_TO_START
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

        s_preprocessedStories.insert(storyId);

        bool hasTimeline = Translation::HasStoryTimeline(storyId);

        if (hasTimeline && Config::Current.enable_story_translation) {
            size_t translatedCount = 0;
            for (size_t p = 0; p < pages.size(); ++p) {
                const auto& page = pages[p];
                std::string transText;
                std::string transName;

                if (Translation::GetStoryTimelineBlock(storyId, p, transText, transName)) {
                    // Register active story pair for Backlog and generic label lookups
                    if (!page.speaker.empty() && !transName.empty()) {
                        Translation::RegisterActiveStoryPair(page.speaker, transName, true);
                    }
                    if (!page.text.empty() && !transText.empty()) {
                        Translation::RegisterActiveStoryPair(page.text, transText, false);
                    }

                    // Inherit scene color prefix (e.g. [3C404E]) if translated text doesn't have one
                    if (page.text.size() >= 8 && page.text[0] == '[' && page.text[7] == ']') {
                        bool isHex = true;
                        for (size_t k = 1; k <= 6; ++k) {
                            if (!isxdigit((unsigned char)page.text[k])) { isHex = false; break; }
                        }
                        if (isHex && (transText.empty() || transText[0] != '[')) {
                            std::string colorCode = page.text.substr(0, 8);
                            transText = colorCode + transText + "[-]";
                        }
                    }

                    Il2CppString* pNewName = !transName.empty() ? Il2CppUtils::Utf8ToIl2CppString(transName) : nullptr;
                    if (pNewName) {
                        PinObject((Il2CppObject*)pNewName);
                    }
                    size_t numCmds = page.printCmdIndices.size();

                    if (numCmds > 0) {
                        std::vector<std::string> chunks(numCmds, "");
                        if (numCmds == 1) {
                            chunks[0] = transText;
                        } else {
                            // Split transText by newline to distribute across continuation commands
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
                                        chunks[0] = lines[0];
                                    } else {
                                        chunks[i] = (!lines[i].empty() && lines[i][0] == '\n') ? lines[i] : ("\n" + lines[i]);
                                    }
                                }
                            } else {
                                for (size_t i = 0; i < numCmds - 1; ++i) {
                                    if (i == 0) {
                                        chunks[0] = lines[0];
                                    } else {
                                        chunks[i] = (!lines[i].empty() && lines[i][0] == '\n') ? lines[i] : ("\n" + lines[i]);
                                    }
                                }
                                for (size_t i = numCmds - 1; i < lines.size(); ++i) {
                                    std::string prefix = (i == numCmds - 1 && chunks[numCmds - 1].empty()) ? "" : "\n";
                                    chunks[numCmds - 1] += prefix + lines[i];
                                }
                            }
                        }

                        for (size_t c = 0; c < numCmds; ++c) {
                            CommandData cmd;
                            if (SafeGetCommandData(pCmdList, page.printCmdIndices[c], cmd)) {
                                if (pNewName) SafeSetArgString(cmd.args, 0, pNewName);
                                Il2CppString* pChunk = Il2CppUtils::Utf8ToIl2CppString(chunks[c]);
                                if (pChunk) {
                                    PinObject((Il2CppObject*)pChunk);
                                    SafeSetArgString(cmd.args, 1, pChunk);
                                }
                            }
                        }
                        translatedCount++;
                    }

                    // Map all print commands of this page for exact Backlog lookup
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

                    {
                        std::lock_guard<std::mutex> lock(s_logTranslationMutex);
                        for (int32_t cIdx : page.printCmdIndices) {
                            s_cmdIndexToLogTranslation[cIdx] = { cleanLogText, transName };
                        }
                    }
                }

                for (size_t c = 0; c < page.choiceCmdIndices.size(); ++c) {
                    std::string transChoice;
                    std::string origChoice = (c < page.choiceTexts.size()) ? page.choiceTexts[c] : "";
                    if (!origChoice.empty()) {
                        if (Translation::TranslateTimelineChoice(storyId, p, c, origChoice, transChoice)) {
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

            snprintf(buf, sizeof(buf), "[Story] Successfully in-memory pre-translated %zu / %zu pages for Story %d!",
                     translatedCount, pages.size(), storyId);
            Logger::Log(buf);

            // Rebuild game's internal AllTextLogDictionary from modified command list
            VoidThisFn pCreateAllTextLog = (VoidThisFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryManager", "CreateAllTextLogDictionary", 0);
            if (pCreateAllTextLog) {
                SafeRebuildAllTextLog(pStoryMgr, pCreateAllTextLog);
                Logger::Log("[Story] Rebuilt AllTextLogDictionary from pre-translated storyCommandList.");
            }
        } else if (!hasTimeline && Config::Current.dump_missing_strings) {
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
    }

    static void UpdateStoryIdFromManager(void* pStoryMgr) {
        if (!pStoryMgr) return;
        int32_t storyId = 0;
        __try {
            // StoryScene is at offset 0x198 in StoryManager
            void* pScene = *(void**)((uintptr_t)pStoryMgr + 0x198);
            if (pScene) {
                // PlayStoryId is at offset 0x304 in StoryScene
                storyId = *(int32_t*)((uintptr_t)pScene + 0x304);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}

        if (storyId > 0) {
            s_lastStoryId = storyId;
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
            if (storyId > 0 && s_preprocessedStories.find(storyId) == s_preprocessedStories.end()) {
                PreprocessStoryScript(__this, storyId);
            }
        }
        char buf[128];
        snprintf(buf, sizeof(buf), "[Story] StoryManager::StartStory (Active Story ID: %d)", storyId);
        Logger::Log(buf);
    }

    static void Hook_StoryManager_ExitStory(void* __this, const void* method) {
        if (o_StoryManager_ExitStory) o_StoryManager_ExitStory(__this, method);
        s_preprocessedStories.erase(Translation::GetActiveStoryId());
        FreeAllStoryGCHandles();
        {
            std::lock_guard<std::mutex> lock(s_logTranslationMutex);
            s_cmdIndexToLogTranslation.clear();
        }
        Translation::OnStoryFinish();
        UIHook::ClearStoryLabels();
        Logger::Log("[Story] StoryManager::ExitStory (Finished Story)");
    }

    static void Hook_TutorialStoryManager_StartStory(void* __this, const void* method) {
        UpdateStoryIdFromManager(__this);
        int32_t storyId = Translation::GetActiveStoryId();
        if (storyId > 0) {
            PreprocessStoryScript(__this, storyId);
        }
        if (o_TutorialStoryManager_StartStory) o_TutorialStoryManager_StartStory(__this, method);
        if (storyId <= 0) {
            UpdateStoryIdFromManager(__this);
            storyId = Translation::GetActiveStoryId();
            if (storyId > 0 && s_preprocessedStories.find(storyId) == s_preprocessedStories.end()) {
                PreprocessStoryScript(__this, storyId);
            }
        }
        char buf[128];
        snprintf(buf, sizeof(buf), "[Story] TutorialStoryManager::StartStory (Active Story ID: %d)", storyId);
        Logger::Log(buf);
    }

    static void Hook_TutorialStoryManager_ExitStory(void* __this, const void* method) {
        if (o_TutorialStoryManager_ExitStory) o_TutorialStoryManager_ExitStory(__this, method);
        s_preprocessedStories.erase(Translation::GetActiveStoryId());
        FreeAllStoryGCHandles();
        {
            std::lock_guard<std::mutex> lock(s_logTranslationMutex);
            s_cmdIndexToLogTranslation.clear();
        }
        Translation::OnStoryFinish();
        UIHook::ClearStoryLabels();
        Logger::Log("[Story] TutorialStoryManager::ExitStory (Finished Story)");
    }

    static bool SafeReadPrintPointers(void* __this, void** ppStoryMgr, Il2CppString** ppOrigName, Il2CppString** ppOrigText) {
        __try {
            if (ppStoryMgr) {
                void* mgr = *(void**)((uintptr_t)__this + 0x30); // storyManager
                if (!mgr) mgr = *(void**)((uintptr_t)__this + 0x38); // tutorialStoryManager
                *ppStoryMgr = mgr;
            }
            if (ppOrigName) {
                Il2CppString* sName = *(Il2CppString**)((uintptr_t)__this + 0x78); // <NameText>k__BackingField
                if (!sName || sName->length <= 0) sName = *(Il2CppString**)((uintptr_t)__this + 0x88); // newNameStr
                *ppOrigName = sName;
            }
            if (ppOrigText) {
                Il2CppString* sText = *(Il2CppString**)((uintptr_t)__this + 0x80); // <Text>k__BackingField
                if (!sText || sText->length <= 0) sText = *(Il2CppString**)((uintptr_t)__this + 0x90); // newTextStr
                *ppOrigText = sText;
            }
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static bool SafeWritePrintPointers(void* __this, Il2CppString* newName, Il2CppString* newText) {
        __try {
            if (newText) {
                *(Il2CppString**)((uintptr_t)__this + 0x80) = newText; // <Text>k__BackingField
                *(Il2CppString**)((uintptr_t)__this + 0x90) = newText; // newTextStr
            }
            if (newName) {
                *(Il2CppString**)((uintptr_t)__this + 0x78) = newName; // <NameText>k__BackingField
                *(Il2CppString**)((uintptr_t)__this + 0x88) = newName; // newNameStr
            }
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static void RegisterStoryLabels(void* __this) {
        void* textLabel = nullptr;
        void* nameLabel = nullptr;
        __try {
            textLabel = *(void**)((uintptr_t)__this + 0x48); // textLabel
            nameLabel = *(void**)((uintptr_t)__this + 0x50); // nameLabel
        } __except (EXCEPTION_EXECUTE_HANDLER) {}

        if (textLabel || nameLabel) {
            UIHook::SetStoryLabels(textLabel, nameLabel);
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

        // Ensure active story ID is retrieved
        if (Translation::GetActiveStoryId() <= 0 && pStoryMgr) {
            UpdateStoryIdFromManager(pStoryMgr);
        }

        std::string origName = Il2CppUtils::Il2CppStringToUtf8(pOrigName);
        std::string origText = Translation::NormalizeStoryNewlines(Il2CppUtils::Il2CppStringToUtf8(pOrigText));

        if (origText.empty()) return;
        char logBuf[512];
        snprintf(logBuf, sizeof(logBuf), "[Story] ProcessStoryPrint: Speaker='%s', Text='%.80s...'", origName.c_str(), origText.c_str());
        Logger::Log(logBuf);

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
                    if (isHex && (transText.empty() || transText[0] != '[')) {
                        std::string colorCode = origText.substr(0, 8);
                        transText = colorCode + transText;
                    }
                }

                Il2CppString* newText = Il2CppUtils::Utf8ToIl2CppString(transText);
                Il2CppString* newName = (!transName.empty() && transName != origName) ? Il2CppUtils::Utf8ToIl2CppString(transName) : nullptr;
                if (newText) PinObject((Il2CppObject*)newText);
                if (newName) PinObject((Il2CppObject*)newName);

                SafeWritePrintPointers(__this, newName, newText);
            }
        }

        // If not translated, dump full sentence cleanly (once per line) only if not preprocessed by full dumper
        if (!translated && Config::Current.dump_missing_strings) {
            if (s_preprocessedStories.find(Translation::GetActiveStoryId()) == s_preprocessedStories.end()) {
                if (Il2CppUtils::ContainsJapanese(origText)) {
                    Translation::DumpStoryBlock(origName, origText);
                }
            }
        }
    }

    static void Hook_StoryCommandPrint_SetCommandParam(void* __this, const void* method) {
        RegisterStoryLabels(__this);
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
        if (o_StoryCommandPrint_TutorialExecCommand) {
            o_StoryCommandPrint_TutorialExecCommand(__this, method);
        }
    }

    static void Hook_StoryCommandPrint_setPrintText(void* __this, void* finishAction, const void* method) {
        RegisterStoryLabels(__this);
        int32_t activeStoryId = Translation::GetActiveStoryId();
        if (activeStoryId <= 0) {
            void* pStoryMgr = nullptr;
            SafeReadPrintPointers(__this, &pStoryMgr, nullptr, nullptr);
            if (pStoryMgr) UpdateStoryIdFromManager(pStoryMgr);
            activeStoryId = Translation::GetActiveStoryId();
        }

        if (s_preprocessedStories.find(activeStoryId) == s_preprocessedStories.end()) {
            ProcessStoryPrint(__this);
        }
        if (o_StoryCommandPrint_setPrintText) {
            o_StoryCommandPrint_setPrintText(__this, finishAction, method);
        }
    }

    static void Hook_StoryChoiceController_OpenChoiceButton(void* __this, Il2CppString* labelText, int32_t tagId, int32_t affectParam, bool isAutoChoice, int32_t commandIndex, const void* method) {
        if (s_preprocessedStories.find(Translation::GetActiveStoryId()) != s_preprocessedStories.end()) {
            if (o_StoryChoiceController_OpenChoiceButton) {
                o_StoryChoiceController_OpenChoiceButton(__this, labelText, tagId, affectParam, isAutoChoice, commandIndex, method);
            }
            return;
        }

        if (labelText && labelText->length > 0 && Config::Current.enable_story_translation) {
            std::string origText = Il2CppUtils::Il2CppStringToUtf8(labelText);
            if (!origText.empty() && Il2CppUtils::ContainsJapanese(origText)) {
                std::string transChoice;
                if (Translation::TranslateStoryChoice(commandIndex, origText, transChoice) ||
                    Translation::TranslateStory(origText, transChoice)) {
                    Il2CppString* pNew = Il2CppUtils::Utf8ToIl2CppString(transChoice);
                    if (pNew) {
                        PinObject((Il2CppObject*)pNew);
                        labelText = pNew;
                    }
                } else if (Config::Current.dump_missing_strings) {
                    if (s_preprocessedStories.find(Translation::GetActiveStoryId()) == s_preprocessedStories.end()) {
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

                char logBuf[512];
                snprintf(logBuf, sizeof(logBuf), "[StoryLog] SetupLogData: cmdIdx=%d, logIdx=%d, origName='%s', transName='%s', origText='%.40s...', transText='%.40s...'",
                         cmdIdx, logIndex, origName.c_str(), transName.c_str(), origText.c_str(), transText.c_str());
                Logger::Log(logBuf);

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

        // 3. Hook StoryCommandPrint SetCommandParam, ExecCommand, and setPrintText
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

        return true;
    }
}
