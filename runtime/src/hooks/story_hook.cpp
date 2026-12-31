#include "hooks/story_hook.h"
#include "hooks/bundle_hook.h"
#include "hooks/ui_hook.h"
#include "core/config.h"
#include "core/logger.h"
#include "core/text_utils.h"
#include "data/translation_store.h"
#include "hook/hook_engine.h"
#include "il2cpp/metadata_resolver.h"

#include "modules/registry.h"
#include "hooks/monster_probe.h"
#include "hooks/skill_detail_hook.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <unordered_set>
#include <vector>

namespace eris::hooks::story {
namespace {
using namespace il2cpp;
using Method = const MethodInfo*;
using Str = Il2CppString*;
using VoidFn = void (*)(void*, Method);
using LoadFn = void* (*)(void*, int32_t, Method);
using BoolFn = void (*)(void*, bool, Method);
constexpr auto commands = "System.Collections.Generic.List<Elements.CommandStruct>";
constexpr auto none = "System.Void";

struct Slot {
    int command;
    int arg;
    void* array;
    Str* pointer;
    Str before;
    std::string value;
    bool choice;
};
struct Page {
    std::string speaker, text;
    std::vector<Slot> names, lines, choices;
};
struct Edit {
    Slot slot;
    Str after;
    std::string output;
};
struct Generation {
    int id = 0;
    void* list = nullptr;
    void* items = nullptr;
    int count = 0;
    bool translate = false;
    std::vector<Edit> edits;
    std::vector<Edit> copies;
    std::vector<uintptr_t> handles;

    bool Pin(void* p) {
        auto h = api::il2cpp_gchandle_new(static_cast<Il2CppObject*>(p),true);
        if (h) handles.push_back(h);
        return h != 0;
    }
    void Clear() {
        for (auto& e : copies)
            if (*e.slot.pointer == e.after)
                Store(e.slot.array,e.slot.pointer,e.slot.before);
        copies.clear();
        for (auto& e : edits)
            if (*e.slot.pointer == e.after)
                Store(e.slot.array,e.slot.pointer,e.slot.before);
        for (auto handle : handles) api::il2cpp_gchandle_free(handle);
        handles.clear();
        edits.clear();
        list = items = nullptr;
        id = count = 0;
    }
    static void Store(void* owner, Str* where, Str value) {
        api::il2cpp_gc_wbarrier_set_field(static_cast<Il2CppObject*>(owner),
                                         reinterpret_cast<void**>(where),value);
    }
};

// Story lifecycle and command dispatch are main-thread only. Preloads may
// complete on other threads and receive separate weak list identities.
Generation current;
std::atomic<bool> playing{false};
bool tutorial = false;
unsigned session = 0;
void* manager = nullptr;
Method getScene = nullptr, getId = nullptr;
FieldOffset tutorialList, printArgs, printIndex;
Il2CppClass* stringClass = nullptr;
VoidFn start[2], finish[2], setParams, exec, tutorialExec;
void (*setText)(void*,void*,Method);
void (*choice)(void*,Str,int32_t,int32_t,bool,int32_t,Method);
LoadFn load[4];
std::mutex preloadMutex;
struct Preload { uintptr_t weak; int id; };
std::vector<Preload> preloads;
std::unordered_set<void*> installed;

template<int I>
void* Loaded(void* self, int id, Method m) {
    api::Observed(I%2 ? "loadStoryDataImmidately" : "loadStoryAndLipsyncDataMain",self);
    bundle::StoryLoad scope(self,id,I%2 != 0);
    auto list = load[I](self,id,m);
    scope.Finish(list);
    log::Info("[330] loaded manager=%p id=%d list=%p",self,id,list);
    if (list && id > 0 && api::il2cpp_gchandle_new_weakref &&
        api::il2cpp_gchandle_get_target && api::il2cpp_gchandle_free) {
        std::lock_guard lock(preloadMutex);
        for (auto it = preloads.begin(); it != preloads.end();) {
            auto target = api::il2cpp_gchandle_get_target(it->weak);
            if (target && target != list) { ++it; continue; }
            api::il2cpp_gchandle_free(it->weak);
            it = preloads.erase(it);
        }
        if (preloads.size() >= 64) {
            api::il2cpp_gchandle_free(preloads.front().weak);
            preloads.erase(preloads.begin());
        }
        auto handle = api::il2cpp_gchandle_new_weakref(static_cast<Il2CppObject*>(list),false);
        if (handle) preloads.push_back({handle,id});
    }
    return list;
}

void* SceneOf(void* owner) {
    const auto& l = metadata::Layout();
    Il2CppObject* error = nullptr;
    void* scene = nullptr;
    if (getScene && api::il2cpp_runtime_invoke) {
        scene = api::il2cpp_runtime_invoke(getScene,owner,nullptr,&error);
        if (error) scene = nullptr;
    }
    if (!scene && l.storyMgr_storyScene) scene = *l.storyMgr_storyScene.Ptr<void*>(owner);
    return scene;
}

int ReadId(void* owner, void* list) {
    int loaded = 0;
    {
        std::lock_guard lock(preloadMutex);
        for (const auto& p : preloads)
            if (api::il2cpp_gchandle_get_target(p.weak) == list) loaded = p.id;
    }
    // DialogTutorialAdventure has no confirmed PlayStoryId getter.
    if (tutorial) return loaded;
    const auto& l = metadata::Layout();
    Il2CppObject* error = nullptr;
    auto scene = SceneOf(owner);
    if (!scene) return 0;
    int id = 0;
    if (getId && api::il2cpp_runtime_invoke && api::il2cpp_object_unbox) {
        error = nullptr;
        auto box = api::il2cpp_runtime_invoke(getId,scene,nullptr,&error);
        if (box && !error)
            if (auto value = api::il2cpp_object_unbox(box)) id = *static_cast<int32_t*>(value);
    }
    if (!id && l.storyScene_playStoryId) id = *l.storyScene_playStoryId.Ptr<int32_t>(scene);
    return loaded && loaded != id ? 0 : id;
}

bool ReadPages(void* array, int count, std::vector<Page>& pages) {
    const auto& l = metadata::Layout();
    Page page;
    auto flush = [&] {
        if (page.lines.empty()) return;
        page.text = text::NormalizeStoryNewlines(page.text);
        page.speaker = text::NormalizeStoryNewlines(page.speaker);
        if (!page.text.empty() || !page.speaker.empty() || !page.choices.empty())
            pages.push_back(std::move(page));
        page = {};
    };
    auto data = static_cast<uint8_t*>(metadata::ArrayData(array));
    for (int i = 0; i < count; ++i) {
        void* cmd = data + size_t(i)*l.storyCmd_stride;
        uint32_t number = 0;
        std::memcpy(&number,l.storyCmd_number.Ptr<uint8_t>(cmd),l.storyCmd_numberWidth);
        if (number == 7 || number == 10 || number == 104) { flush(); continue; }
        if (number != 6 && number != 11) continue;
        auto args = *l.storyCmd_args.Ptr<void*>(cmd);
        void* items = nullptr;
        int32_t size = 0;
        if (!metadata::ReadStoryListHeader(args,&items,&size) || size < (number == 6 ? 2 : 1) ||
            !items || !static_cast<Il2CppArray*>(items)->klass ||
            api::il2cpp_class_get_element_class(static_cast<Il2CppArray*>(items)->klass) != stringClass)
            return false;
        auto strings = static_cast<Str*>(metadata::ArrayData(items));
        auto slot = [&](int n) {
            return Slot{i,n,items,strings+n,strings[n],api::StringToUtf8(strings[n]),number == 11};
        };
        if (!strings[0] || (number == 6 && !strings[1])) return false;
        if (number == 11) {
            if (!page.lines.empty()) page.choices.push_back(slot(0));
            else if (!pages.empty()) pages.back().choices.push_back(slot(0));
            continue;
        }
        auto name = slot(0), line = slot(1);
        if (!page.lines.empty() && name.value != page.speaker) flush();
        page.speaker = name.value;
        if (line.value.find(page.text) == 0) page.text = line.value;
        else if (page.text.find(line.value) != 0) page.text += "\n" + line.value;
        page.names.push_back(std::move(name));
        page.lines.push_back(std::move(line));
    }
    flush();
    return true;
}

bool Aligned(const std::vector<Page>& pages, const data::StoryTimeline& tl, int id) {
    if (tl.story_id != id || tl.blocks.size() != pages.size()) return false;
    for (size_t i = 0; i < pages.size(); ++i) {
        const auto& p = pages[i];
        const auto& b = tl.blocks[i];
        if (b.choice_data_list.size() != p.choices.size() ||
            (!b.name.empty() && b.name != p.speaker) ||
            (!b.text.empty() && b.text != p.text)) return false;
    }
    return true;
}

bool Apply(const std::vector<Page>& pages, const config::RuntimeConfig& cfg) {
    auto& store = data::TranslationStore::Instance();
    data::StoryTimeline tl;
    if (store.LoadStoryTimeline(current.id)) tl = store.ActiveStory();
    bool aligned = Aligned(pages,tl,current.id);
    if (!aligned && tl.story_id)
        log::Warn("[Story] rejected timeline %d, using dictionary only",current.id);
    std::vector<Edit> staged;
    std::unordered_set<Str*> destinations;
    auto translate = [&](const std::string& input, std::string output) {
        // Short story keys live only in the common wildcard dictionary.
        if (output.empty() && !store.TranslateUIPath("*", input, output))
            store.TranslateStoryFallback(input, output);
        return output;
    };
    auto stage = [&](const Slot& slot, std::string out) {
        if (out == slot.value) return true;
        if (!out.empty()) out = text::InheritColorTag(slot.value,out);
        if (!destinations.insert(slot.pointer).second || !current.Pin(slot.array) ||
            !current.Pin(slot.before)) return false;
        Str after = api::Utf8ToString(out);
        if (!after || !current.Pin(after)) return false;
        staged.push_back({slot,after,std::move(out)});
        return true;
    };
    for (size_t i = 0; i < pages.size(); ++i) {
        const auto& p = pages[i];
        const data::StoryBlock blank;
        const auto& b = aligned ? tl.blocks[i] : blank;
        auto name = translate(p.speaker,b.trans_name);
        auto line = translate(p.text,b.trans_text);
        if (!name.empty() && name != p.speaker)
            for (const auto& s : p.names) if (!stage(s,name)) return false;
        if (!line.empty() && line != p.text) {
            auto pieces = text::SplitContinuationChunks(line,p.lines.size());
            if (pieces.size() != p.lines.size()) return false;
            for (size_t j = 0; j < pieces.size(); ++j)
                if (!stage(p.lines[j],pieces[j])) return false;
        } else if (cfg.dump_missing_strings && line.empty()) {
            store.QueueDumpStoryLine(current.id,p.speaker,p.text);
        }
        for (size_t j = 0; j < p.choices.size(); ++j) {
            const auto& s = p.choices[j];
            auto output = translate(text::NormalizeStoryNewlines(s.value),aligned ? b.choice_data_list[j] : "");
            if (!output.empty() && !stage(s,output)) return false;
        }
    }
    void* items = nullptr;
    int32_t count = 0;
    if (!metadata::ReadStoryListHeader(current.list,&items,&count) || current.items != items ||
        current.count != count) return false;
    for (const auto& e : staged) if (*e.slot.pointer != e.slot.before) return false;
    current.edits = std::move(staged);
    for (const auto& e : current.edits) {
        Generation::Store(e.slot.array,e.slot.pointer,e.after);
        if (!e.output.empty()) store.RecordTranslatedOutput(e.output);
    }
    log::Info("[Story] session=%u id=%d list=%p aligned=%d pages=%zu edits=%zu",
              session,current.id,current.list,int(aligned),pages.size(),current.edits.size());
    return true;
}

bool HasUtf16EscapedQuote(Str s) {
    if (!s || s->klass != stringClass || s->length < 2) return false;
    for (int32_t i = 0; i + 1 < s->length; ++i) {
        if (s->chars[i] == u'\\' && s->chars[i + 1] == u'"') return true;
    }
    return false;
}

bool SanitizeReplacementQuotes(void* array, int count) {
    const auto& l = metadata::Layout();
    std::vector<Edit> staged;
    std::unordered_set<Str*> destinations;
    auto data = static_cast<uint8_t*>(metadata::ArrayData(array));

    for (int i = 0; i < count; ++i) {
        void* cmd = data + size_t(i) * l.storyCmd_stride;
        uint32_t number = 0;
        std::memcpy(&number, l.storyCmd_number.Ptr<uint8_t>(cmd), l.storyCmd_numberWidth);
        if (number != 0 && number != 1 && number != 6 && number != 11 && number != 40) continue;

        auto args = *l.storyCmd_args.Ptr<void*>(cmd);
        void* items = nullptr;
        int32_t size = 0;
        const int32_t minArgs = (number == 6) ? 2 : 1;
        if (!metadata::ReadStoryListHeader(args, &items, &size) || size < minArgs || !items) continue;
        auto* arr = static_cast<Il2CppArray*>(items);
        if (!arr->klass || arr->bounds ||
            api::il2cpp_class_get_element_class(arr->klass) != stringClass) {
            return false;
        }
        auto strings = static_cast<Str*>(metadata::ArrayData(items));
        const int32_t limit = (number == 6) ? 2 : 1;
        for (int32_t argIdx = 0; argIdx < limit; ++argIdx) {
            Str orig = strings[argIdx];
            if (!HasUtf16EscapedQuote(orig)) continue;
            const std::string beforeUtf8 = api::StringToUtf8(orig);
            std::string cleaned = text::UnescapeLiteralQuotes(beforeUtf8);
            if (cleaned == beforeUtf8) continue;

            Str* ptr = strings + argIdx;
            if (!destinations.insert(ptr).second || !current.Pin(items) || !current.Pin(orig)) {
                return false;
            }
            Str after = api::Utf8ToString(cleaned);
            if (!after || !current.Pin(after)) return false;
            Slot slot{i, argIdx, items, ptr, orig, beforeUtf8, number == 11};
            staged.push_back({std::move(slot), after, std::move(cleaned)});
        }
    }

    if (staged.empty()) return true;

    void* curItems = nullptr;
    int32_t curCount = 0;
    if (!metadata::ReadStoryListHeader(current.list, &curItems, &curCount) ||
        current.items != curItems || current.count != curCount) {
        return false;
    }
    for (const auto& e : staged) {
        if (*e.slot.pointer != e.slot.before) return false;
    }

    auto& store = data::TranslationStore::Instance();
    current.edits = std::move(staged);
    for (const auto& e : current.edits) {
        Generation::Store(e.slot.array, e.slot.pointer, e.after);
        if (!e.output.empty()) store.RecordTranslatedOutput(e.output);
    }
    return true;
}

void Clear() {
    current.Clear();
    data::TranslationStore::Instance().ClearActiveStory();
    ui::ClearStoryLabels();
}

void Reject(const char* reason, int id = 0) {
    // Ready can run several times per command while the list is being populated.
    static unsigned lastSession = 0;
    static const char* lastReason = nullptr;
    if (lastSession == session && lastReason == reason) return;
    lastSession = session;
    lastReason = reason;
    log::Warn("[Story] skip session=%u id=%d tutorial=%d reason=%s",session,id,tutorial,reason);
}

void Ready() {
    if (!playing || !manager) return Reject("no active manager");
    if (!stringClass || !api::il2cpp_gchandle_new || !api::il2cpp_gchandle_free ||
        !api::il2cpp_gc_wbarrier_set_field || !api::il2cpp_class_get_element_class)
        return Reject("missing list or GC API");
    auto cfg = config::Snapshot();
    if (current.list && current.translate != cfg.enable_story_translation) Clear();
    auto offset = tutorial ? tutorialList : metadata::Layout().storyMgr_commandList;
    if (!offset) return Reject("missing command list field");
    auto list = *offset.Ptr<void*>(manager);
    void* items = nullptr;
    int32_t count = 0;
    const char* failure = !list ? "null list" :
        !metadata::EnsureStoryListLayout(list) ? "unresolved list layout" :
        !metadata::ReadStoryListHeader(list,&items,&count) ? "invalid list header" :
        count <= 0 || count > 100000 ? "invalid command count" : nullptr;
    if (failure) {
        if (current.list) Clear();
        return Reject(failure);
    }
    int id = ReadId(manager,list);
    if (current.list == list && current.items == items && current.count == count && current.id == id) return;
    Clear();
    if (id <= 0) return Reject("missing or conflicting story ID");
    if (!current.Pin(list) || !current.Pin(items)) { Clear(); return Reject("pin failed",id); }
    current.id = id;
    current.translate = cfg.enable_story_translation;
    current.list = list;
    current.items = items;
    current.count = count;
    auto source = bundle::Classify(id,list);
    if (source != bundle::Source::Original) {
        if (source == bundle::Source::Replacement && cfg.enable_story_translation) {
            if (!SanitizeReplacementQuotes(items, count)) {
                Clear();
                return Reject("replacement quote sanitize failed", id);
            }
            if (!current.edits.empty()) {
                log::Info("[Story] session=%u id=%d list=%p selected script, sanitized %zu quote escapes",
                          session, id, list, current.edits.size());
                return;
            }
        }
        log::Info("[Story] session=%u id=%d list=%p %s, no writes",session,id,list,
                  source == bundle::Source::Replacement ? "selected script" : "uncertain source");
        return;
    }
    std::vector<Page> pages;
    if (!ReadPages(items,count,pages)) { Clear(); return Reject("invalid PRINT/CHOICE arguments",id); }
    if (pages.empty()) { Clear(); return Reject("no printable pages",id); }
    if (!cfg.enable_story_translation) {
        log::Info("[330] observation only session=%u id=%d list=%p commands=%d pages=%zu",
                  session,id,list,count,pages.size());
        return;
    }
    if (!Apply(pages,cfg)) { Clear(); Reject("edit validation failed",id); }
}

auto& registry = modules::Builtins();
bool backlog = false;
uintptr_t logDialog = 0;
bool logSeenActive = false;
void CancelPage(const char* reason = nullptr);

void ClearBacklog() {
    if (logDialog && api::il2cpp_gchandle_free) api::il2cpp_gchandle_free(logDialog);
    logDialog = 0;
    logSeenActive = false;
    backlog = false;
}

void TrackBacklog(void* dialog) {
    ClearBacklog();
    backlog = true;
    if (dialog && api::il2cpp_gchandle_new_weakref)
        logDialog = api::il2cpp_gchandle_new_weakref(static_cast<Il2CppObject*>(dialog), false);
}

template<int I>
void Start(void* self, Method m) {
    api::Observed(I ? "Tutorial.StartStory" : "StartStory",self);
    CancelPage("exit");
    ClearBacklog();
    Clear();
    unsigned token = ++session;
    manager = self;
    tutorial = I != 0;
    playing = true;
    Ready();
    start[I](self,m);
    if (session == token) Ready();
}
template<int I>
void Exit(void* self, Method m) {
    api::Observed(I ? "Tutorial.ExitStory" : "ExitStory",self);
    unsigned token = session;
    if (manager == self) CancelPage("exit");
    finish[I](self,m);
    if (manager == self && token == session) {
        CancelPage("exit");
        ClearBacklog();
        Clear();
        manager = nullptr;
        playing = false;
        ++session;
    }
}

void PreparePrint(void* self) {
    if (!self || !playing) return;
    const auto& l = metadata::Layout();
    auto field = tutorial ? l.print_tutorialStoryManager : l.print_storyManager;
    if (!field || *field.Ptr<void*>(self) != manager) return;
    Ready();
    auto label = [&](FieldOffset f) { return f ? *f.Ptr<void*>(self) : nullptr; };
    ui::SetStoryLabels(label(l.print_textLabel),label(l.print_nameLabel));
    // SetCommandParam can receive a copy made before the list was ready.
    if (!printArgs || !printIndex || current.edits.empty()) return;
    auto index = *printIndex.Ptr<int32_t>(self);
    auto args = *printArgs.Ptr<Il2CppArray*>(self);
    if (!args || !args->klass || args->bounds || api::il2cpp_class_get_element_class(args->klass) != stringClass) return;
    auto strings = static_cast<Str*>(metadata::ArrayData(args));
    for (auto& e : current.edits) {
        if (e.slot.choice || e.slot.command != index || size_t(e.slot.arg) >= args->max_length ||
            strings[e.slot.arg] != e.slot.before || !current.Pin(args)) continue;
        auto copy = e;
        copy.slot.array = args;
        copy.slot.pointer = strings + e.slot.arg;
        current.copies.push_back(std::move(copy));
        Generation::Store(args,strings + e.slot.arg,e.after);
    }
}
void Params(void* self, Method m) {
    api::Observed("SetCommandParam",self);
    PreparePrint(self);
    setParams(self,m);
}
void Exec(void* self, Method m) {
    PreparePrint(self);
    exec(self,m);
}
void TutorialExec(void* self, Method m) {
    PreparePrint(self);
    tutorialExec(self,m);
}
// Only the main thread touches managed page state.
struct Playback {
    Method writing{}, automatic{}, waiting{}, feedBusy{}, fast{}, voicePage{}, noVoice{}, voice{};
    Method frame{}, menu{}, menuOpen{}, finish{}, next{};
    Method getGameObject{}, activeInHierarchy{};
    FieldOffset labelText;
} methods;
struct ActivePage {
    uint64_t token = 0;
    uintptr_t print = 0;
    void* scene = nullptr;
    bool printing = false;
    bool revealed = false;
    bool finishing = false;
    bool finished = false;
    unsigned completions = 0;
    uint32_t lastMask = modules::kBlockNone;
} page;
constexpr unsigned kMaxNestedPrintDepth = 16;
unsigned printDepth = 0;
struct PrintDepthGuard {
    unsigned& depth;
    explicit PrintDepthGuard(unsigned& d) : depth(d) { ++depth; }
    ~PrintDepthGuard() { --depth; }
};
uint64_t sequence = 0;
VoidFn updateAuto, update, skip, showLog, hideLog, complete;
BoolFn clickNext, finishType;
void* autoScene = nullptr;

void CancelPage(const char* reason) {
    if (page.token && reason)
        log::Debug("[StoryAuto] cancel page=%llu reason=%s",
                   static_cast<unsigned long long>(page.token), reason);
    if (page.print) api::il2cpp_gchandle_free(page.print);
    page = {};
    registry.Reset();
}

void Fallback(const char* reason) {
    log::Warn("[StoryAuto] page=%llu native fallback: %s",
              static_cast<unsigned long long>(page.token), reason);
    CancelPage("fallback");
}

template<class T>
bool Read(Method getter, void* owner, T& out) {
    Il2CppObject* error = nullptr;
    auto box = api::il2cpp_runtime_invoke(getter,owner,nullptr,&error);
    auto value = box && !error ? api::il2cpp_object_unbox(box) : nullptr;
    if (!value) return false;
    out = *static_cast<T*>(value);
    return true;
}

bool BacklogOpen() {
    if (!backlog) return false;
    if (!logDialog || !api::il2cpp_gchandle_get_target) return true;
    auto dialog = api::il2cpp_gchandle_get_target(logDialog);
    if (!dialog || !metadata::IsUnityObjectAlive(dialog)) {
        ClearBacklog();
        return false;
    }
    if (methods.getGameObject && methods.activeInHierarchy && api::il2cpp_runtime_invoke) {
        Il2CppObject* error = nullptr;
        auto go = api::il2cpp_runtime_invoke(methods.getGameObject, dialog, nullptr, &error);
        if (error || !go || !metadata::IsUnityObjectAlive(go)) {
            ClearBacklog();
            return false;
        }
        bool active = false;
        if (Read(methods.activeInHierarchy, go, active)) {
            if (active) logSeenActive = true;
            else if (logSeenActive) {
                ClearBacklog();
                return false;
            }
        }
    }
    return true;
}

struct SampleInfo {
    modules::Tick tick{};
    uint32_t mask = modules::kBlockNone;
    bool backlog = false;
    bool menu = false;
    bool wait = false;
    bool feed = false;
    bool fast = false;
};

bool Sample(SampleInfo& s) {
    auto owner = manager;
    auto scene = page.scene;
    if (!playing || tutorial || !owner || !scene || SceneOf(owner) != scene) return false;
    if (!Read(methods.fast, owner, s.fast)) return false;
    if (s.fast) return true;
    bool voicePage = false, noVoice = false;
    if (!Read(methods.automatic, scene, s.tick.automatic) ||
        !Read(methods.waiting, owner, s.wait) ||
        !Read(methods.feedBusy, owner, s.feed) ||
        !Read(methods.frame, nullptr, s.tick.frame) ||
        !Read(methods.voicePage, owner, voicePage) ||
        !Read(methods.noVoice, owner, noVoice) ||
        !Read(methods.voice, owner, s.tick.playing)) return false;
    // StoryMenu.get_IsOpen() is sampled for DEBUG telemetry only (non-blocking drawer).
    if (methods.menu && methods.menuOpen) {
        Il2CppObject* error = nullptr;
        auto menu = api::il2cpp_runtime_invoke(methods.menu, scene, nullptr, &error);
        if (menu && !error) Read(methods.menuOpen, menu, s.menu);
    }
    using namespace std::chrono;
    s.tick.now_ms = duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    s.backlog = BacklogOpen();
    s.mask = modules::StoryBlockerMask(s.backlog, s.wait, s.feed);
    s.tick.blocked = s.mask != modules::kBlockNone;
    s.tick.expect_voice = voicePage && !noVoice;
    return true;
}

void Drive(bool first) {
    const auto token = page.token;
    if (!token || page.printing || page.finishing) return;
    auto print = api::il2cpp_gchandle_get_target(page.print);
    SampleInfo sample{};
    sample.tick.page = token;
    if (!print || !Sample(sample)) {
        if (token == page.token) Fallback("scene or playback state unavailable");
        return;
    }
    if (token != page.token) return;
    if (sample.fast) {
        CancelPage("fast_forward");
        return;
    }
    auto& policy = registry.Story();
    if (!page.revealed) {
        bool writing;
        if (!Read(methods.writing,print,writing)) return Fallback("typewriter unavailable");
        if (first && policy.OnPrintReady(token,writing && !page.finished && !page.completions)) {
            page.finishing = true;
            bool callback = true;
            void* args[] = {&callback};
            Il2CppObject* error = nullptr;
            api::il2cpp_runtime_invoke(methods.finish,print,args,&error);
            if (token != page.token) return;  // completion may synchronously dispatch another page
            page.finishing = false;
            if (error) return Fallback("FinishTypeWrite failed");
            return Drive(false);
        }
        if (writing) return;  // also handles asynchronous or missed completion notifications
        auto label = *metadata::Layout().print_textLabel.Ptr<void*>(print);
        if (!label) return Fallback("missing dialogue label");
        auto text = *methods.labelText.Ptr<Str>(label);
        const auto summary = policy.OnPageRevealed(sample.tick, text ? api::StringToUtf8(text) : std::string{});
        page.revealed = true;
        log::Debug("[StoryAuto] revealed page=%llu frame=%d chars=%zu read_ms=%d expect_voice=%d playing=%d",
                   static_cast<unsigned long long>(token), sample.tick.frame, summary.chars,
                   summary.read_ms, int(sample.tick.expect_voice), int(sample.tick.playing));
        return;
    }
    if (sample.mask != page.lastMask) {
        page.lastMask = sample.mask;
        log::Debug("[StoryAuto] blocked page=%llu mask=0x%x (backlog=%d menu=%d wait=%d feed=%d)",
                   static_cast<unsigned long long>(token), static_cast<unsigned>(sample.mask),
                   int(sample.backlog), int(sample.menu), int(sample.wait), int(sample.feed));
    }
    const auto trace = policy.Step(sample.tick);
    if (token != page.token) return;
    if (trace.voice_changed) {
        log::Debug("[StoryAuto] voice page=%llu playing=%d elapsed_ms=%lld",
                   static_cast<unsigned long long>(token), int(trace.voice_playing),
                   static_cast<long long>(trace.elapsed_ms));
    }
    if (trace.voice_timeout) {
        log::Debug("[StoryAuto] voice_timeout page=%llu elapsed_ms=%lld",
                   static_cast<unsigned long long>(token),
                   static_cast<long long>(trace.elapsed_ms));
    }
    if (!trace.advance) return;
    // Sample is taken after the native Update. No managed calls between the
    // final voice/feed checks and committing this single automatic click.
    auto scene = page.scene;
    log::Debug("[StoryAuto] advance page=%llu frame=%d elapsed_ms=%lld read_ms=%d",
               static_cast<unsigned long long>(token), sample.tick.frame,
               static_cast<long long>(trace.elapsed_ms), trace.read_ms);
    CancelPage();
    clickNext(scene,true,methods.next);
}

void Print(void* self, void* callback, Method m) {
    api::Observed("setPrintText",self);
    PreparePrint(self);
    const bool sameTarget = page.print && api::il2cpp_gchandle_get_target(page.print) == self;
    const auto action = modules::ClassifyPrintReentry(
        sameTarget,page.printing,page.finishing,page.completions,printDepth,kMaxNestedPrintDepth);
    if (action == modules::PrintReentry::PassThrough) {
        setText(self,callback,m);
        return;
    }
    if (action == modules::PrintReentry::Fallback) {
        if (page.token) Fallback("nested print depth exceeded");
        setText(self,callback,m);
        return;
    }
    PrintDepthGuard depthGuard(printDepth);
    uint64_t token = 0;
    if (registry.Story().Active().timer && playing && !tutorial) {
        CancelPage("new_page");
        auto field = metadata::Layout().print_storyManager;
        if (self && manager && *field.Ptr<void*>(self) == manager) {
            page.scene = SceneOf(manager);
            if (page.scene) page.print = api::il2cpp_gchandle_new(static_cast<Il2CppObject*>(self),false);
            if (page.print) {
                token = page.token = ++sequence;
                page.printing = true;
            } else Fallback("missing scene or print handle");
        }
    }
    setText(self,callback,m);
    if (token && token == page.token) {
        page.printing = false;
        Drive(true);
    }
}

void Choice(void* self, Str value, int tag, int affect, bool automatic, int index, Method m) {
    api::Observed("OpenChoiceButton",self);
    CancelPage("choice");
    Ready();
    for (const auto& e : current.edits) {
        if (e.slot.choice && e.slot.command == index && value == e.slot.before) {
            value = e.after;
            break;
        }
    }
    choice(self,value,tag,affect,automatic,index,m);
}

void Update(void* self, Method m) {
    api::Observed("StoryScene.Update", self);
    update(self,m);
    if (page.token && self == page.scene) Drive(false);
}
void Skip(void* self, Method m) {
    if (self == manager) CancelPage("skip");
    skip(self,m);
}
void ShowLog(void* self, Method m) {
    api::Observed("PartsDialogStoryLog.StartShow", self);
    TrackBacklog(self);
    showLog(self,m);
}
void HideLog(void* self, Method m) {
    api::Observed("PartsDialogStoryLog.StartHide", self);
    hideLog(self,m);
    ClearBacklog();
}
void Complete(void* self, Method m) {
    api::Observed("OnCompleteTypewrite",self);
    if (page.print && api::il2cpp_gchandle_get_target(page.print) == self)
        log::Debug("[StoryAuto] completion page=%llu count=%u",
                   static_cast<unsigned long long>(page.token),++page.completions);
    complete(self,m);
}
void Auto(void* self, Method m) {
    api::Observed("updateAutoPlayStory",self);
    auto previous = autoScene;
    autoScene = self;
    updateAuto(self,m);
    autoScene = previous;
}
void Next(void* self, bool value, Method m) {
    api::Observed(value ? "onClickNextCommand(true)" : "onClickNextCommand(false)",self);
    if (page.token && self == page.scene) {
        bool automatic = false;
        if (value && autoScene == self && registry.Story().Active().timer &&
            manager && SceneOf(manager) == self &&
            Read(methods.automatic,self,automatic) && automatic) return;
        CancelPage("manual");
    }
    clickNext(self,value,m);
}
void Finish(void* self, bool value, Method m) {
    api::Observed(value ? "FinishTypeWrite(true)" : "FinishTypeWrite(false)",self);
    if (page.print && api::il2cpp_gchandle_get_target(page.print) == self) page.finished = true;
    finishType(self,value,m);
}

template<class F>
bool Bind(Il2CppClass* c, const char* name, F detour, F& original,
          std::initializer_list<const char*> args = {}, const char* result = none, Method* resolved = nullptr) {
    auto method = api::Resolve(c,name,false,result,args);
    if (resolved) *resolved = method;
    auto target = api::GetMethodPointer(method);
    if (!target || !installed.insert(target).second) return false;
    return hook::Install(target,reinterpret_cast<void*>(detour),reinterpret_cast<void**>(&original),name);
}

template<int I>
bool Lifecycle(Il2CppClass* c) {
    Bind(c,"loadStoryAndLipsyncDataMain",Loaded<2*I>,load[2*I],{"System.Int32"},commands);
    Bind(c,"loadStoryDataImmidately",Loaded<2*I+1>,load[2*I+1],{"System.Int32"},commands);
    return Bind(c,"ExitStory",Exit<I>,finish[I]) && Bind(c,"StartStory",Start<I>,start[I]);
}

}  // namespace

bool AllowUiFallback() { return !playing.load(); }

bool Install() {
    auto game = [](const char* name) { return api::GetClass("Assembly-CSharp.dll","Elements",name); };
    auto normal = game("StoryManager"), tut = game("TutorialStoryManager");
    auto scene = game("StoryScene"), print = game("StoryCommandPrint");
    stringClass = api::GetClass("mscorlib.dll","System","String");
    getScene = api::Resolve(normal,"get_StoryScene",false,"Elements.StoryScene",{});
    getId = api::Resolve(scene,"get_PlayStoryId",false,"System.Int32",{});
    tutorialList = metadata::TypedField(tut,"storyCommandList",commands);
    printIndex = metadata::TypedField(print,"index","System.Int32");
    printArgs = metadata::TypedField(print,"args","System.String[]");
    bool lifecycle = Lifecycle<0>(normal);
    Lifecycle<1>(tut);
    Bind(print,"SetCommandParam",Params,setParams);
    Bind(print,"ExecCommand",Exec,exec);
    Bind(print,"TutorialExecCommand",TutorialExec,tutorialExec);
    bool printing = Bind(print,"setPrintText",Print,setText,{"EventDelegate.Callback"});
    bool choices = Bind(game("StoryChoiceController"),"OpenChoiceButton",Choice,choice,
         {"System.String","System.Int32","System.Int32","System.Boolean","System.Int32"});
    // SetupLogData receives a value type. No ARM64 detour until its ABI is proven.
    api::Inventory(game("StoryLogContainer"),"SetupLogData");
    bool nativeAuto = Bind(scene,"updateAutoPlayStory",Auto,updateAuto);
    bool next = Bind(scene,"onClickNextCommand",Next,clickNext,{"System.Boolean"},none,&methods.next);
    bool reveal = Bind(print,"FinishTypeWrite",Finish,finishType,{"System.Boolean"},none,&methods.finish);
    // Do not hook StoryCommandVo.OnPlayEnd: it is an 8-byte stub immediately
    // preceding StoryCommandVo.TutorialExecCommand; OnTick polls IsVoicePlay().

    auto cfg = config::Snapshot();
    modules::Capabilities available;
    if (cfg.story_valid && cfg.story.enabled) {
        auto flag = [](Il2CppClass* c, const char* name) {
            return api::Resolve(c,name,false,"System.Boolean",{});
        };
        auto& a = methods;
        a.writing = flag(print,"IsTypeWriting");
        a.automatic = flag(scene,"get_IsAutoPlay");
        a.waiting = flag(normal,"IsWaitTouchFeedPage");
        // IsEnableFeedPage() returns true while busy/skippable and false when ready to advance.
        a.feedBusy = flag(normal,"IsEnableFeedPage");
        a.fast = flag(normal,"get_IsExecutionFastForwardMode");
        a.voicePage = flag(normal,"get_IsVoicePage");
        a.noVoice = flag(normal,"get_NoVoice");
        a.voice = flag(normal,"IsVoicePlay");
        a.menu = api::Resolve(scene,"get_MenuBar",false,"Elements.StoryMenu",{});
        a.menuOpen = flag(game("StoryMenu"),"get_IsOpen");
        auto unity = [](const char* name) {
            return api::GetClass("UnityEngine.CoreModule.dll","UnityEngine",name);
        };
        a.getGameObject = api::Resolve(unity("Component"),"get_gameObject",false,"UnityEngine.GameObject",{});
        a.activeInHierarchy = flag(unity("GameObject"),"get_activeInHierarchy");
        a.frame = api::Resolve(unity("Time"),"get_frameCount",true,"System.Int32",{});
        a.labelText = metadata::TypedField(api::GetClass("Assembly-CSharp.dll","","UILabel"),
                                           "mText","System.String");
        const auto& l = metadata::Layout();
        auto dialog = game("PartsDialogStoryLog");
        available.timer = lifecycle && printing && choices && nativeAuto && next &&
            api::il2cpp_runtime_invoke && api::il2cpp_object_unbox && api::il2cpp_gchandle_new &&
            api::il2cpp_gchandle_free && api::il2cpp_gchandle_get_target &&
            (getScene || l.storyMgr_storyScene) && l.print_storyManager && l.print_textLabel &&
            a.labelText && a.writing && a.automatic && a.waiting && a.feedBusy && a.fast &&
            a.voicePage && a.noVoice && a.voice && a.frame &&
            Bind(normal,"SkipStory",Skip,skip) && Bind(dialog,"StartShow",ShowLog,showLog) &&
            Bind(dialog,"StartHide",HideLog,hideLog) && Bind(scene,"Update",Update,update);
        available.reveal = available.timer && reveal &&
            Bind(print,"OnCompleteTypewrite",Complete,complete);
    }
    available.skill = skill::Installed();
    available.monster = monster::Installed();
    registry.Install(available,cfg);
    return true;
}

}  // namespace eris::hooks::story
