#include "hooks/monster_probe.h"

#include "core/logger.h"
#include "hook/hook_engine.h"
#include "il2cpp/metadata_resolver.h"
#include "platform/services.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>

namespace eris::hooks::monster {
namespace {

using namespace il2cpp;
using Object = Il2CppObject;
using String = Il2CppString;
using Method = const MethodInfo*;
using Clock = std::chrono::steady_clock;

Object* (*detail)(void*, Object*, Object*, Method);
Object* (*shadow)(void*, Object*, int32_t, Method);
Object* (*split)(void*, String*, bool, Method);
void (*initialize)(Object*, Object*, int32_t, int32_t, Object*, Method);
void (*setText)(Object*, String*, Method);

std::atomic<bool> enabled{false};
std::atomic<unsigned> dbEvents{0};
FieldOffset detailText, sizes, panel, clip, useFloat, floatX, floatY;
Method hasCharacter;
Il2CppClass* strings;

constexpr int kBoss = 301803, kYui = 600201;
constexpr unsigned kDbLimit = 32, kOpenLimit = 72;

// Same FNV-1a over UTF-16 code units at both observation points. Never log text.
struct Sample {
    uint32_t hash = 2166136261u;
    int length = -1, breaks = 0;
    const char* prefix = "other";
};

Sample Describe(const String* s) {
    Sample out;
    if (!s || s->klass != strings || s->length < 0 || s->length > 65536) return out;
    out.length = s->length;
    for (int i = 0; i < s->length; ++i) {
        auto c = s->chars[i];
        out.hash = (out.hash ^ c) * 16777619u;
        out.breaks += c == u'\n';
    }
    if (out.length) {
        switch (s->chars[0]) {
            case u'\u30fb': out.prefix = "30FB"; break;
            case u'\u25ba': out.prefix = "25BA"; break;
            case u'\u3000': out.prefix = "3000"; break;
            case u'[': out.prefix = "005B"; break;
            case u'\u3010': out.prefix = "3010"; break;
        }
    }
    return out;
}

struct Weak {
    uintptr_t handle = 0;
    void reset(void* obj = nullptr) {
        if (handle) api::il2cpp_gchandle_free(handle);
        handle = obj ? api::il2cpp_gchandle_new_weakref(static_cast<Object*>(obj), false) : 0;
    }
    bool matches(const void* obj) const {
        return obj && handle && api::il2cpp_gchandle_get_target(handle) == obj;
    }
};

struct Block {
    Sample input;
    int rows = -1;
    bool shadow = false, indent = false;
    int offset = -1;
};

// Only the thread observed in UIPanel.LateUpdate may touch the capture or invoke Unity.
// Buffer wrapper observations until Initialize supplies a unit ID and the same list.
struct Capture {
    Weak list, checkedFont;
    int control = -1, marker = -1;
    std::array<Block, 32> blocks{};
    std::array<Weak, 128> lines{};
    int blockCount = 0, lineCount = 0;
    int unit = 0, open = 0, shadowUnit = 0;
    unsigned events = 0;
    bool truncated = false;
    unsigned inInit = 0, sampling = 0;
    Clock::time_point expires{};

    bool emit() {
        if (events < kOpenLimit) {
            ++events;
            return true;
        }
        if (!truncated) log::Debug("[Monster] unit=%d open=%d truncated=1", unit, open);
        truncated = true;
        return false;
    }
    void clear() {
        list.reset();
        checkedFont.reset();
        for (int i = 0; i < lineCount; ++i) lines[i].reset();
        *this = Capture{};
    }
};

thread_local bool uiThread = false;
thread_local int bossOpens = 0, yuiOpens = 0;
thread_local Capture trace;
thread_local unsigned building = 0, shadowDepth = 0;

struct Scope {
    unsigned& depth;
    explicit Scope(unsigned& d) : depth(d) { ++depth; }
    ~Scope() { --depth; }
};

template<class T>
T Read(const void* owner, FieldOffset field, T fallback = {}) {
    return owner && field ? *field.ConstPtr<T>(owner) : fallback;
}

template<class T>
const T* Items(Object* list, int& count) {
    void* items = nullptr;
    count = -1;
    if (!metadata::ReadListHeader(list, &items, &count)) return nullptr;
    return static_cast<const T*>(metadata::ArrayData(items));
}

Object* Detail(void* self, Object* unit, Object* enemy, Method method) {
    if (!uiThread || trace.inInit || trace.sampling || (bossOpens >= 2 && yuiOpens >= 2))
        return detail(self, unit, enemy, method);
    Scope scope(building);
    if (building != 1) {
        trace.truncated = true;
        return detail(self, unit, enemy, method);
    }
    trace.clear();
    auto result = detail(self, unit, enemy, method);
    trace.list.reset(result);
    trace.expires = Clock::now() + std::chrono::seconds(2);
    return result;
}

Object* Shadow(void* self, Object* enemy, int32_t unit, Method method) {
    if (building != 1) return shadow(self, enemy, unit, method);
    trace.shadowUnit = unit;
    Scope scope(shadowDepth);
    return shadow(self, enemy, unit, method);
}

// x0 is dead in optimized JP callers. It can even hold a Boolean.
Object* Split(void* opaque, String* input, bool flag, Method method) {
    if (building != 1) return split(opaque, input, flag, method);
    if (trace.blockCount == static_cast<int>(trace.blocks.size())) {
        trace.truncated = true;
        return split(opaque, input, flag, method);
    }
    auto& b = trace.blocks[trace.blockCount++];
    b.input = Describe(input);
    b.shadow = shadowDepth != 0;
    b.indent = flag;
    auto result = split(opaque, input, flag, method);
    auto rows = Items<String*>(result, b.rows);
    if (rows && b.rows > 0) {
        if (b.rows > static_cast<int>(trace.lines.size()) - trace.lineCount) {
            trace.truncated = true;
        } else {
            b.offset = trace.lineCount;
            for (int i = 0; i < b.rows; ++i) trace.lines[trace.lineCount++].reset(rows[i]);
        }
    }
    return result;
}

// Only attribute a block if its entire ordered sequence survives exactly once.
int FindBlock(const Block& b, String* const* rows, int count) {
    if (b.offset < 0) return -1;
    int first = -1;
    for (int i = 0; i + b.rows <= count; ++i) {
        int j = 0;
        while (j < b.rows && trace.lines[b.offset + j].matches(rows[i + j])) ++j;
        if (j != b.rows) continue;
        if (first >= 0) return -1;
        first = i;
    }
    return first;
}

int UniqueRow(const String* text) {
    if (!text || text->klass != strings || text->length <= 0) return -1;
    int row = -1;
    for (int i = 0; i < trace.lineCount; ++i) {
        if (!trace.lines[i].matches(text)) continue;
        if (row >= 0) return -1;
        row = i;
    }
    return row;
}

void Initialize(Object* self, Object* list, int32_t enemy, int32_t unit, Object* tags, Method method) {
    if (!uiThread || trace.inInit || trace.sampling || building)
        return initialize(self, list, enemy, unit, tags, method);

    int& opens = unit == kYui ? yuiOpens : bossOpens;
    if ((unit != kBoss && unit != kYui) || opens >= 2) {
        trace.clear();
        return initialize(self, list, enemy, unit, tags, method);
    }
    int open = ++opens;
    bool linked = Clock::now() < trace.expires && trace.list.matches(list);
    int count = -1;
    auto rows = linked ? Items<String*>(list, count) : nullptr;
    if (!rows || count < 0 || count > static_cast<int>(trace.lines.size())) {
        log::Debug("[Monster] unit=%d open=%d listMatch=%d rows=%d skipped=1 truncated=%d",
                   unit, open, linked, count, count > static_cast<int>(trace.lines.size()));
        trace.clear();
        return initialize(self, list, enemy, unit, tags, method);
    }

    trace.list.reset();
    trace.unit = unit;
    trace.open = open;
    log::Debug("[Monster] unit=%d open=%d enemy=%d listMatch=1 shadowArg=%d blocks=%d rows=%d truncated=%d",
               unit, open, enemy, trace.shadowUnit, trace.blockCount, count, trace.truncated);
    for (int i = 0; i < trace.blockCount; ++i) {
        auto& b = trace.blocks[i];
        int first = FindBlock(b, rows, count);
        if (trace.emit())
            log::Debug("[Monster] unit=%d open=%d block=%d shadow=%d indent=%d len=%d lf=%d prefix=%s hash=%08x lines=%d first=%d",
                       unit, open, i, b.shadow, b.indent, b.input.length, b.input.breaks, b.input.prefix,
                       b.input.hash, b.rows, first);
    }
    // Reuse the bounded handle array for the final list, including separators.
    for (int i = count; i < trace.lineCount; ++i) trace.lines[i].reset();
    trace.lineCount = count;
    for (int i = 0; i < count; ++i) {
        trace.lines[i].reset(rows[i]);
        if (rows[i] && !trace.lines[i].handle) {
            log::Debug("[Monster] unit=%d open=%d rowHandles=failed skipped=1", unit, open);
            trace.clear();
            return initialize(self, list, enemy, unit, tags, method);
        }
    }
    Scope scope(trace.inInit);
    initialize(self, list, enemy, unit, tags, method);
    trace.expires = Clock::now() + std::chrono::seconds(15);

    int n = -1;
    auto heights = Items<int32_t>(Read<Object*>(self, sizes), n);
    // Header/tag rows precede TEXT. Report the observed tail, never force pitch.
    int tail = heights && count > 0 && n >= count ? heights[n - 1] : -1;
    log::Debug("[Monster] unit=%d open=%d plateSizes=%d lastPitch=%d", unit, open, n, tail);
}

int Glyph(Object* font, char16_t code) {
    if (!hasCharacter || !api::il2cpp_runtime_invoke || !api::il2cpp_object_unbox) return -1;
    void* args[] = {&code};
    Object* error = nullptr;
    auto box = api::il2cpp_runtime_invoke(hasCharacter, font, args, &error);
    if (error || !box) return -1;
    auto result = static_cast<const uint8_t*>(api::il2cpp_object_unbox(box));
    return result && *result <= 1 ? *result : -1;
}

void SampleLabel(Object* plate, int row, const char* stage) {
    if (!trace.emit()) return;
    const auto& l = metadata::Layout();
    auto label = Read<Object*>(plate, detailText);
    if (!metadata::IsUnityObjectAlive(label) || label->klass != l.customUILabelClass) {
        log::Debug("[Monster] unit=%d open=%d row=%d %s label=unknown", trace.unit, trace.open, row, stage);
        return;
    }
    // Reading UIFont.dynamicFont via its getter can swap the font.
    auto direct = Read<Object*>(label, l.uiLabel_trueTypeFont);
    auto bitmap = Read<Object*>(label, l.uiLabel_bitmapFont);
    Object* font = nullptr;
    if (l.uiLabel_trueTypeFont && l.uiLabel_bitmapFont && !(direct && bitmap)) {
        if (direct) font = direct;
        else if (metadata::IsUnityObjectAlive(bitmap)) font = Read<Object*>(bitmap, l.uiFont_dynamicFont);
    }
    if (!metadata::IsUnityObjectAlive(font) || font->klass != l.fontClass) font = nullptr;
    if (font && !trace.checkedFont.matches(font)) {
        trace.checkedFont.reset(font);
        trace.control = Glyph(font, u'A');
        trace.marker = trace.control == 1 ? Glyph(font, u'\u25ba') : -1;
    }

    auto p = Read<Object*>(label, panel);
    struct Range { float x, y, width, height; } range{0, 0, -1, -1};
    if (clip && metadata::IsUnityObjectAlive(p))
        std::memcpy(&range, clip.ConstPtr<Range>(p), sizeof(range));
    bool fractional = Read<bool>(label, useFloat);
    auto spacing = [&](FieldOffset real, FieldOffset integer) -> float {
        if (!useFloat) return -1;
        return fractional ? Read<float>(label, real, -1) : Read<int>(label, integer, -1);
    };
    auto bound = Describe(Read<String*>(label, l.uiLabel_text));
    log::Debug("[Monster] unit=%d open=%d row=%d %s label=%p len=%d hash=%08x size=%dx%d "
               "pt=%d spacing=%.2f,%.2f clip=%.1fx%.1f font=%p A=%d U25BA=%d",
               trace.unit, trace.open, row, stage, static_cast<void*>(label), bound.length, bound.hash,
               Read<int>(label, l.uiWidget_width, -1), Read<int>(label, l.uiWidget_height, -1),
               Read<int>(label, l.uiLabel_fontSize, -1), spacing(floatX, l.uiLabel_spacingX),
               spacing(floatY, l.uiLabel_spacingY), range.width, range.height,
               static_cast<void*>(font), font ? trace.control : -1, font ? trace.marker : -1);
}

void SetText(Object* self, String* text, Method method) {
    if (!uiThread || !trace.unit || building || trace.sampling ||
        (!trace.inInit && Clock::now() >= trace.expires))
        return setText(self, text, method);
    int row = UniqueRow(text);
    if (row < 0) {
        if (trace.inInit && trace.emit())
            log::Debug("[Monster] unit=%d open=%d row=unknown", trace.unit, trace.open);
        return setText(self, text, method);
    }
    Scope scope(trace.sampling);
    SampleLabel(self, row, "before");
    setText(self, text, method);
    SampleLabel(self, row, "after");
}

struct Binding {
    const char* name;
    void* target;
    void* detour;
    void** original;
};

template<class Fn>
Binding Candidate(Il2CppClass* owner, const char* name, const char* ret,
                  std::initializer_list<const char*> args, Fn detour, Fn& original) {
    auto method = api::Resolve(owner, name, false, ret, args);
    return {name, api::GetMethodPointer(method), reinterpret_cast<void*>(detour),
            reinterpret_cast<void**>(&original)};
}
}  // namespace

void PanelTick() {
    if (!enabled.load(std::memory_order_acquire)) return;
    uiThread = true;
    if (!building && !trace.inInit && !trace.sampling && trace.expires != Clock::time_point{} &&
        Clock::now() >= trace.expires) trace.clear();
}

void ObserveReturn(std::string_view table, int id, int column, const String* value, Return outcome) {
    if (!enabled.load(std::memory_order_acquire)) return;
    bool comment = column == 12 && (id == kBoss || id == kYui) && table == "unit_enemy_data";
    bool skill = column == 46 && (id == 3018031 || (id >= 1002001 && id <= 1002003) ||
                                  id == 1002011 || id == 1002012) && table == "skill_data";
    if (!comment && !skill) return;
    auto event = dbEvents.fetch_add(1, std::memory_order_relaxed);
    if (event == kDbLimit) log::Debug("[Monster] db truncated=1");
    if (event >= kDbLimit) return;
    const char* status = "original-disabled";
    switch (outcome) {
        case Return::Translated: status = "translated"; break;
        case Return::Miss: status = "original-miss"; break;
        case Return::AllocationFailed: status = "original-allocation-failed"; break;
        case Return::Disabled: break;
    }
    auto sample = Describe(value);
    log::Debug("[Monster] db table=%.*s id=%d col=%d return=%s len=%d lf=%d hash=%08x",
               static_cast<int>(table.size()), table.data(), id, column, status,
               sample.length, sample.breaks, sample.hash);
}

void InstallProbe() {
    const auto& l = metadata::Layout();
    strings = api::GetClass("mscorlib.dll", "System", "String");
    if (!strings || !l.list_items || !l.list_size || !api::il2cpp_gchandle_get_target ||
        !api::il2cpp_gchandle_free || !api::il2cpp_gchandle_new_weakref) {
        log::Warn("[Monster] Missing list metadata or weak handle support. Probe disabled.");
        return;
    }

    auto dialog = api::GetClass("Assembly-CSharp.dll", "Elements", "PartsDialogMonsterDetail");
    auto controller = api::GetClass("Assembly-CSharp.dll", "Elements", "PartsMonsterDetailTextController");
    auto plate = api::GetClass("Assembly-CSharp.dll", "Elements", "PartsMonsterDetailTextPlate");
    constexpr auto list = "System.Collections.Generic.List<System.String>";
    constexpr auto parameter = "Elements.Data.MasterEnemyParameter+EnemyParameter";
    Binding bindings[] = {
        Candidate(dialog, "createDetailStringList", list,
                  {"Elements.Data.MasterUnitEnemyData+UnitEnemyData", parameter}, Detail, detail),
        Candidate(dialog, "createShadowSkillDescription", list, {parameter, "System.Int32"}, Shadow, shadow),
        Candidate(dialog, "noColorStringToLineStringList", list, {"System.String", "System.Boolean"}, Split, split),
        Candidate(controller, "Initialize", "System.Void",
                  {list, "System.Int32", "System.Int32", "Elements.PartsEnemyTag+TagUnitInfo"}, Initialize, initialize),
        Candidate(plate, "SetText", "System.Void", {"System.String"}, SetText, setText),
    };
    for (auto& b : bindings) {
        size_t span = b.target ? platform::FunctionSpan(b.target) : 0;
        if (span < 16) {
            log::Warn("[Monster] %s missing or unsafe span=%zu. Probe disabled.", b.name, span);
            return;
        }
        for (auto prior = bindings; prior != &b; ++prior) {
            if (prior->target == b.target) {
                log::Warn("[Monster] Shared target %s. Probe disabled.", b.name);
                return;
            }
        }
    }

    detailText = metadata::TypedField(plate, "detailText", "Elements.CustomUILabel");
    sizes = metadata::TypedField(controller, "plateSizeList", "System.Collections.Generic.List<System.Int32>");
    auto widget = api::GetClass("Assembly-CSharp.dll", "", "UIWidget");
    auto label = api::GetClass("Assembly-CSharp.dll", "", "UILabel");
    auto uiPanel = api::GetClass("Assembly-CSharp.dll", "", "UIPanel");
    panel = metadata::TypedField(widget, "panel", "UIPanel");
    clip = metadata::TypedField(uiPanel, "mClipRange", "UnityEngine.Vector4");
    useFloat = metadata::TypedField(label, "mUseFloatSpacing", "System.Boolean");
    floatX = metadata::TypedField(label, "mFloatSpacingX", "System.Single");
    floatY = metadata::TypedField(label, "mFloatSpacingY", "System.Single");
    hasCharacter = api::Resolve(l.fontClass, "HasCharacter", false, "System.Boolean", {"System.Char"});

    // PanelTick enables observation only after all five trampolines are ready.
    for (auto& b : bindings) {
        if (!hook::Install(b.target, b.detour, b.original, b.name) || !*b.original) {
            log::Warn("[Monster] Incomplete install at %s. Probe disabled.", b.name);
            return;
        }
    }
    enabled.store(true, std::memory_order_release);
    log::Debug("[Monster] JP 330 probe enabled. Glyphs 1=yes 0=no -1=unknown.");
}

}  // namespace eris::hooks::monster
