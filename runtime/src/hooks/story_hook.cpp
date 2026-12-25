#include "hooks/story_hook.h"

#include "core/config.h"
#include "core/logger.h"
#include "core/text_utils.h"
#include "core/utf.h"
#include "data/translation_store.h"
#include "hook/hook_engine.h"
#include "hooks/ui_hook.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/metadata_resolver.h"

#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace eris::hooks::story {

namespace {

using namespace il2cpp;

using VoidThisFn = void (*)(void* self, const void* method);
using SetPrintTextFn = void (*)(void* self, void* finishAction, const void* method);
using OpenChoiceButtonFn = void (*)(void* self, Il2CppString* labelText, int32_t tagId,
                                    int32_t affectParam, bool isAutoChoice, int32_t cmdIdx,
                                    const void* method);
using SetupLogDataFn = void (*)(void* self, void* pLogInfo, int32_t logIndex,
                                void* voiceCb, void* movieCb, bool isLast,
                                int32_t sfcCharaType, const void* method);
using GetStoryCaptionTitleFn = Il2CppString* (*)(int32_t storyId, const void* method);

VoidThisFn o_StoryMgr_Start = nullptr;
VoidThisFn o_StoryMgr_Exit = nullptr;
VoidThisFn o_TutStoryMgr_Start = nullptr;
VoidThisFn o_TutStoryMgr_Exit = nullptr;
VoidThisFn o_Print_SetCommandParam = nullptr;
VoidThisFn o_Print_ExecCommand = nullptr;
VoidThisFn o_Print_TutExecCommand = nullptr;
SetPrintTextFn o_Print_setPrintText = nullptr;
OpenChoiceButtonFn o_Choice_Open = nullptr;
SetupLogDataFn o_Log_Setup = nullptr;
VoidThisFn p_StoryMgr_CreateAllTextLog = nullptr;
GetStoryCaptionTitleFn p_GetStoryCaptionTitle = nullptr;

struct LogEntry {
    std::string text;
    std::string name;
};

struct CommandData {
    Il2CppString* name = nullptr;
    void* args = nullptr;
    int32_t category = 0;
    int32_t number = -1;
};

struct PageInfo {
    std::string speaker;
    std::string text;
    std::vector<int32_t> printCmdIndices;
    std::vector<int32_t> choiceCmdIndices;
    std::vector<std::string> choiceTexts;
};

std::mutex g_stateMutex;
int32_t g_activeStoryId = 0;
std::set<int32_t> g_preprocessedStories;
std::vector<uintptr_t> g_gcHandles;
std::unordered_map<int32_t, LogEntry> g_logTranslations;

void PinObject(Il2CppObject* obj) {
    if (!obj || !api::il2cpp_gchandle_new) return;
    uintptr_t h = api::il2cpp_gchandle_new(obj, false);
    if (h) {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        g_gcHandles.push_back(h);
    }
}

void FreeAllGcHandles() {
    std::vector<uintptr_t> toFree;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        toFree.swap(g_gcHandles);
    }
    if (!api::il2cpp_gchandle_free) return;
    for (uintptr_t h : toFree) {
        api::il2cpp_gchandle_free(h);
    }
}

int32_t ReadStoryIdFromManager(void* storyMgr) {
    const auto& L = metadata::Layout();
    if (!storyMgr || !L.storyMgr_storyScene || !L.storyScene_playStoryId) return 0;
    void* scene = *L.storyMgr_storyScene.Ptr<void*>(storyMgr);
    if (!scene) return 0;
    return *L.storyScene_playStoryId.Ptr<int32_t>(scene);
}

void* GetStoryCommandList(void* storyMgr) {
    const auto& L = metadata::Layout();
    if (!storyMgr || !L.storyMgr_commandList) return nullptr;
    return *L.storyMgr_commandList.Ptr<void*>(storyMgr);
}

bool ReadCommandData(void* pList, int32_t index, CommandData& out) {
    const auto& L = metadata::Layout();
    if (!L.storyCmd_stride_valid || !L.storyCmd_number) return false;

    void* itemsArr = nullptr;
    int32_t count = 0;
    if (!metadata::ReadListHeader(pList, &itemsArr, &count) || index < 0 || index >= count) {
        return false;
    }

    auto* elem = static_cast<uint8_t*>(metadata::ArrayData(itemsArr)) +
                 static_cast<size_t>(index) * L.storyCmd_stride;
    if (L.storyCmd_name)     out.name = *L.storyCmd_name.Ptr<Il2CppString*>(elem);
    if (L.storyCmd_args)     out.args = *L.storyCmd_args.Ptr<void*>(elem);
    if (L.storyCmd_category) out.category = *L.storyCmd_category.Ptr<int32_t>(elem);
    out.number = *L.storyCmd_number.Ptr<int32_t>(elem);
    return true;
}

Il2CppString* ReadArgString(void* argsList, int32_t argIdx) {
    void* itemsArr = nullptr;
    int32_t count = 0;
    if (!metadata::ReadListHeader(argsList, &itemsArr, &count) || argIdx < 0 || argIdx >= count) {
        return nullptr;
    }
    return reinterpret_cast<Il2CppString**>(metadata::ArrayData(itemsArr))[argIdx];
}

bool WriteArgString(void* argsList, int32_t argIdx, Il2CppString* str) {
    void* itemsArr = nullptr;
    int32_t count = 0;
    if (!str || !metadata::ReadListHeader(argsList, &itemsArr, &count) || argIdx < 0 || argIdx >= count) {
        return false;
    }
    reinterpret_cast<Il2CppString**>(metadata::ArrayData(itemsArr))[argIdx] = str;
    return true;
}

void RegisterStoryLabels(void* printObj) {
    const auto& L = metadata::Layout();
    if (!printObj) return;
    void* textLabel = L.print_textLabel ? *L.print_textLabel.Ptr<void*>(printObj) : nullptr;
    void* nameLabel = L.print_nameLabel ? *L.print_nameLabel.Ptr<void*>(printObj) : nullptr;
    if (textLabel || nameLabel) {
        ui::SetStoryLabels(textLabel, nameLabel);
    }
}

void PreprocessStoryScript(void* storyMgr, int32_t storyId) {
    if (!storyMgr || storyId <= 0) return;

    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        g_activeStoryId = storyId;
        g_logTranslations.clear();
    }
    FreeAllGcHandles();

    auto& store = data::TranslationStore::Instance();
    const auto cfg = config::Snapshot();

    void* pCmdList = GetStoryCommandList(storyMgr);
    if (!pCmdList) return;
    metadata::EnsureStoryListLayout(pCmdList);

    void* itemsArr = nullptr;
    int32_t totalCmds = 0;
    if (!metadata::ReadListHeader(pCmdList, &itemsArr, &totalCmds) || totalCmds <= 0) {
        return;
    }

    const auto& L = metadata::Layout();
    if (!L.storyCmd_stride_valid || !L.storyCmd_number || !L.storyCmd_args) {
        log::Warn("[Story] StoryCommandData layout unresolved; falling back to live setPrintText hook.");
        return;
    }

    // Parse pages from command list
    std::vector<PageInfo> pages;
    PageInfo cur;
    bool inPage = false;

    for (int32_t i = 0; i < totalCmds; ++i) {
        CommandData cmd;
        if (!ReadCommandData(pCmdList, i, cmd)) continue;

        if (cmd.number == 6 /* PRINT */) {
            const std::string speaker = api::StringToUtf8(ReadArgString(cmd.args, 0));
            const std::string text = api::StringToUtf8(ReadArgString(cmd.args, 1));
            if (inPage && cur.speaker == speaker) {
                if (!text.empty()) {
                    if (cur.text.empty()) cur.text = text;
                    else if (text.find(cur.text) == 0) cur.text = text;
                    else if (cur.text.find(text) != 0) cur.text += "\n" + text;
                }
                cur.printCmdIndices.push_back(i);
            } else {
                if (inPage && !cur.printCmdIndices.empty()) {
                    cur.text = text::NormalizeStoryNewlines(cur.text);
                    pages.push_back(std::move(cur));
                }
                cur = PageInfo{};
                cur.speaker = speaker;
                cur.text = text;
                cur.printCmdIndices.push_back(i);
                inPage = true;
            }
        } else if (cmd.number == 11 /* CHOICE */) {
            if (inPage) {
                cur.choiceCmdIndices.push_back(i);
                cur.choiceTexts.push_back(text::NormalizeStoryNewlines(api::StringToUtf8(ReadArgString(cmd.args, 0))));
            }
        } else if (cmd.number == 10 || cmd.number == 104 /* TOUCH / TOUCH_TO_START */) {
            if (inPage && !cur.printCmdIndices.empty()) {
                cur.text = text::NormalizeStoryNewlines(cur.text);
                pages.push_back(std::move(cur));
                cur = PageInfo{};
                inPage = false;
            }
        }
    }
    if (inPage && !cur.printCmdIndices.empty()) {
        cur.text = text::NormalizeStoryNewlines(cur.text);
        pages.push_back(std::move(cur));
    }

    // Lazily load ONLY this story's timeline JSON.
    const bool hasTimeline = cfg.enable_story_translation && store.LoadStoryTimeline(storyId);

    if (hasTimeline) {
        size_t translatedPages = 0;
        for (size_t p = 0; p < pages.size(); ++p) {
            const PageInfo& page = pages[p];
            std::string transText;
            std::string transName;

            if (store.GetActiveStoryBlock(storyId, p, transText, transName)) {
                transText = text::InheritColorTag(page.text, transText);
                if (!transName.empty()) store.RecordTranslatedOutput(transName);
                if (!transText.empty()) store.RecordTranslatedOutput(transText);

                Il2CppString* pNewName = !transName.empty() ? api::Utf8ToString(transName) : nullptr;
                if (pNewName) PinObject(reinterpret_cast<Il2CppObject*>(pNewName));

                const auto chunks = text::SplitContinuationChunks(transText, page.printCmdIndices.size());
                for (size_t c = 0; c < page.printCmdIndices.size(); ++c) {
                    CommandData cmd;
                    if (!ReadCommandData(pCmdList, page.printCmdIndices[c], cmd)) continue;
                    if (pNewName) WriteArgString(cmd.args, 0, pNewName);
                    if (c < chunks.size()) {
                        if (Il2CppString* pChunk = api::Utf8ToString(chunks[c])) {
                            PinObject(reinterpret_cast<Il2CppObject*>(pChunk));
                            WriteArgString(cmd.args, 1, pChunk);
                        }
                    }
                }

                const std::string cleanLog = text::StripOuterColorTag(transText);
                std::lock_guard<std::mutex> lock(g_stateMutex);
                for (int32_t cIdx : page.printCmdIndices) {
                    g_logTranslations[cIdx] = LogEntry{cleanLog, transName};
                }
                ++translatedPages;
            }

            for (size_t c = 0; c < page.choiceCmdIndices.size(); ++c) {
                std::string transChoice;
                if (store.TranslateActiveStoryChoice(storyId, p, c, transChoice)) {
                    store.RecordTranslatedOutput(transChoice);
                    if (Il2CppString* pChoice = api::Utf8ToString(transChoice)) {
                        PinObject(reinterpret_cast<Il2CppObject*>(pChoice));
                        CommandData cmd;
                        if (ReadCommandData(pCmdList, page.choiceCmdIndices[c], cmd)) {
                            WriteArgString(cmd.args, 0, pChoice);
                        }
                    }
                    std::lock_guard<std::mutex> lock(g_stateMutex);
                    g_logTranslations[page.choiceCmdIndices[c]] = LogEntry{transChoice, ""};
                }
            }
        }

        {
            std::lock_guard<std::mutex> lock(g_stateMutex);
            g_preprocessedStories.insert(storyId);
        }

        if (p_StoryMgr_CreateAllTextLog) {
            p_StoryMgr_CreateAllTextLog(storyMgr, nullptr);
        }

        log::Info("[Story] Pre-translated %zu/%zu pages for story %d.", translatedPages, pages.size(), storyId);
    } else if (cfg.dump_missing_strings) {
        if (p_GetStoryCaptionTitle) {
            if (Il2CppString* title = p_GetStoryCaptionTitle(storyId, nullptr)) {
                log::Debug("[Story] Dumping untranslated story %d ('%s', %zu pages).",
                           storyId, api::StringToUtf8(title).c_str(), pages.size());
            }
        }
        for (const auto& pg : pages) {
            if (utf::ContainsJapanese(pg.text)) {
                store.QueueDumpStoryLine(storyId, pg.speaker, pg.text);
            }
        }
    }
}

void HandleStoryStart(void* self, VoidThisFn origFn, const void* method) {
    int32_t storyId = ReadStoryIdFromManager(self);
    if (storyId > 0) {
        PreprocessStoryScript(self, storyId);
    }
    if (origFn) origFn(self, method);
    if (storyId <= 0) {
        storyId = ReadStoryIdFromManager(self);
        if (storyId > 0) {
            bool already = false;
            {
                std::lock_guard<std::mutex> lock(g_stateMutex);
                already = g_preprocessedStories.find(storyId) != g_preprocessedStories.end();
            }
            if (!already) PreprocessStoryScript(self, storyId);
        }
    }
}

void HandleStoryExit(void* self, VoidThisFn origFn, const void* method) {
    if (origFn) origFn(self, method);
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        g_preprocessedStories.erase(g_activeStoryId);
        g_activeStoryId = 0;
        g_logTranslations.clear();
    }
    FreeAllGcHandles();
    data::TranslationStore::Instance().ClearActiveStory();
    ui::ClearStoryLabels();
}

void Hook_StoryMgr_Start(void* self, const void* method) { HandleStoryStart(self, o_StoryMgr_Start, method); }
void Hook_StoryMgr_Exit(void* self, const void* method) { HandleStoryExit(self, o_StoryMgr_Exit, method); }
void Hook_TutStoryMgr_Start(void* self, const void* method) { HandleStoryStart(self, o_TutStoryMgr_Start, method); }
void Hook_TutStoryMgr_Exit(void* self, const void* method) { HandleStoryExit(self, o_TutStoryMgr_Exit, method); }

void Hook_Print_SetCommandParam(void* self, const void* method) {
    RegisterStoryLabels(self);
    if (o_Print_SetCommandParam) o_Print_SetCommandParam(self, method);
}

void Hook_Print_ExecCommand(void* self, const void* method) {
    RegisterStoryLabels(self);
    if (o_Print_ExecCommand) o_Print_ExecCommand(self, method);
}

void Hook_Print_TutExecCommand(void* self, const void* method) {
    RegisterStoryLabels(self);
    if (o_Print_TutExecCommand) o_Print_TutExecCommand(self, method);
}

void Hook_Print_setPrintText(void* self, void* finishAction, const void* method) {
    RegisterStoryLabels(self);
    const auto& L = metadata::Layout();

    int32_t storyId = 0;
    bool preprocessed = false;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        storyId = g_activeStoryId;
        preprocessed = g_preprocessedStories.find(storyId) != g_preprocessedStories.end();
    }

    if (!preprocessed && config::Snapshot().enable_story_translation) {
        Il2CppString* pText = L.print_text ? *L.print_text.Ptr<Il2CppString*>(self) : nullptr;
        if ((!pText || pText->length <= 0) && L.print_newTextStr) {
            pText = *L.print_newTextStr.Ptr<Il2CppString*>(self);
        }
        Il2CppString* pName = L.print_nameText ? *L.print_nameText.Ptr<Il2CppString*>(self) : nullptr;
        if ((!pName || pName->length <= 0) && L.print_newNameStr) {
            pName = *L.print_newNameStr.Ptr<Il2CppString*>(self);
        }

        auto& store = data::TranslationStore::Instance();
        if (pText && pText->length > 0) {
            const std::string origText = text::NormalizeStoryNewlines(api::StringToUtf8(pText));
            std::string trText;
            if (store.TranslateStoryFallback(origText, trText)) {
                trText = text::InheritColorTag(origText, trText);
                store.RecordTranslatedOutput(trText);
                if (Il2CppString* pNew = api::Utf8ToString(trText)) {
                    PinObject(reinterpret_cast<Il2CppObject*>(pNew));
                    if (L.print_text) *L.print_text.Ptr<Il2CppString*>(self) = pNew;
                    if (L.print_newTextStr) *L.print_newTextStr.Ptr<Il2CppString*>(self) = pNew;
                }
            }
        }
        if (pName && pName->length > 0) {
            const std::string origName = api::StringToUtf8(pName);
            std::string trName;
            if (store.TranslateStoryFallback(origName, trName)) {
                store.RecordTranslatedOutput(trName);
                if (Il2CppString* pNew = api::Utf8ToString(trName)) {
                    PinObject(reinterpret_cast<Il2CppObject*>(pNew));
                    if (L.print_nameText) *L.print_nameText.Ptr<Il2CppString*>(self) = pNew;
                    if (L.print_newNameStr) *L.print_newNameStr.Ptr<Il2CppString*>(self) = pNew;
                }
            }
        }
    }

    if (o_Print_setPrintText) o_Print_setPrintText(self, finishAction, method);
}

void Hook_Choice_Open(void* self, Il2CppString* labelText, int32_t tagId,
                      int32_t affectParam, bool isAutoChoice, int32_t cmdIdx,
                      const void* method) {
    bool preprocessed = false;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        preprocessed = g_preprocessedStories.find(g_activeStoryId) != g_preprocessedStories.end();
    }

    if (!preprocessed && labelText && labelText->length > 0 && config::Snapshot().enable_story_translation) {
        const std::string orig = api::StringToUtf8(labelText);
        std::string tr;
        auto& store = data::TranslationStore::Instance();
        if (store.TranslateStoryFallback(orig, tr)) {
            store.RecordTranslatedOutput(tr);
            if (Il2CppString* pNew = api::Utf8ToString(tr)) {
                PinObject(reinterpret_cast<Il2CppObject*>(pNew));
                labelText = pNew;
            }
        }
    }

    if (o_Choice_Open) o_Choice_Open(self, labelText, tagId, affectParam, isAutoChoice, cmdIdx, method);
}

void Hook_Log_Setup(void* self, void* pLogInfo, int32_t logIndex,
                    void* voiceCb, void* movieCb, bool isLast,
                    int32_t sfcCharaType, const void* method) {
    const auto& L = metadata::Layout();
    if (pLogInfo && L.logInfo_commandIndex && L.logInfo_text) {
        const int32_t cmdIdx = *L.logInfo_commandIndex.Ptr<int32_t>(pLogInfo);
        std::string trText;
        std::string trName;
        {
            std::lock_guard<std::mutex> lock(g_stateMutex);
            auto it = g_logTranslations.find(cmdIdx);
            if (it != g_logTranslations.end()) {
                trText = it->second.text;
                trName = it->second.name;
            }
        }

        auto& store = data::TranslationStore::Instance();
        if (trText.empty()) {
            const std::string origText = api::StringToUtf8(*L.logInfo_text.Ptr<Il2CppString*>(pLogInfo));
            if (!origText.empty()) store.TranslateStoryFallback(origText, trText);
        }
        if (trName.empty() && L.logInfo_name) {
            const std::string origName = api::StringToUtf8(*L.logInfo_name.Ptr<Il2CppString*>(pLogInfo));
            if (!origName.empty()) store.TranslateStoryFallback(origName, trName);
        }

        if (!trText.empty()) {
            trText = text::StripOuterColorTag(trText);
            if (Il2CppString* pNew = api::Utf8ToString(trText)) {
                PinObject(reinterpret_cast<Il2CppObject*>(pNew));
                *L.logInfo_text.Ptr<Il2CppString*>(pLogInfo) = pNew;
            }
        }
        if (!trName.empty() && L.logInfo_name) {
            if (Il2CppString* pNew = api::Utf8ToString(trName)) {
                PinObject(reinterpret_cast<Il2CppObject*>(pNew));
                *L.logInfo_name.Ptr<Il2CppString*>(pLogInfo) = pNew;
            }
        }
    }
    if (o_Log_Setup) o_Log_Setup(self, pLogInfo, logIndex, voiceCb, movieCb, isLast, sfcCharaType, method);
}

}  // namespace

bool Install() {
    p_StoryMgr_CreateAllTextLog = reinterpret_cast<VoidThisFn>(
        api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryManager", "CreateAllTextLogDictionary", 0));
    p_GetStoryCaptionTitle = reinterpret_cast<GetStoryCaptionTitleFn>(
        api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryUtility", "GetStoryChaptionTitle", 1));

    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryManager", "StartStory", 0),
                  reinterpret_cast<void*>(&Hook_StoryMgr_Start), reinterpret_cast<void**>(&o_StoryMgr_Start),
                  "StoryManager.StartStory");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryManager", "ExitStory", 0),
                  reinterpret_cast<void*>(&Hook_StoryMgr_Exit), reinterpret_cast<void**>(&o_StoryMgr_Exit),
                  "StoryManager.ExitStory");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "TutorialStoryManager", "StartStory", 0),
                  reinterpret_cast<void*>(&Hook_TutStoryMgr_Start), reinterpret_cast<void**>(&o_TutStoryMgr_Start),
                  "TutorialStoryManager.StartStory");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "TutorialStoryManager", "ExitStory", 0),
                  reinterpret_cast<void*>(&Hook_TutStoryMgr_Exit), reinterpret_cast<void**>(&o_TutStoryMgr_Exit),
                  "TutorialStoryManager.ExitStory");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryCommandPrint", "SetCommandParam", 0),
                  reinterpret_cast<void*>(&Hook_Print_SetCommandParam), reinterpret_cast<void**>(&o_Print_SetCommandParam),
                  "StoryCommandPrint.SetCommandParam");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryCommandPrint", "ExecCommand", 0),
                  reinterpret_cast<void*>(&Hook_Print_ExecCommand), reinterpret_cast<void**>(&o_Print_ExecCommand),
                  "StoryCommandPrint.ExecCommand");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryCommandPrint", "TutorialExecCommand", 0),
                  reinterpret_cast<void*>(&Hook_Print_TutExecCommand), reinterpret_cast<void**>(&o_Print_TutExecCommand),
                  "StoryCommandPrint.TutorialExecCommand");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryCommandPrint", "setPrintText", 1),
                  reinterpret_cast<void*>(&Hook_Print_setPrintText), reinterpret_cast<void**>(&o_Print_setPrintText),
                  "StoryCommandPrint.setPrintText");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryChoiceController", "OpenChoiceButton", 5),
                  reinterpret_cast<void*>(&Hook_Choice_Open), reinterpret_cast<void**>(&o_Choice_Open),
                  "StoryChoiceController.OpenChoiceButton");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "StoryLogContainer", "SetupLogData", 6),
                  reinterpret_cast<void*>(&Hook_Log_Setup), reinterpret_cast<void**>(&o_Log_Setup),
                  "StoryLogContainer.SetupLogData");

    return true;
}

}  // namespace eris::hooks::story
