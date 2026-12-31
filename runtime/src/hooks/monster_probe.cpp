#include "hooks/monster_probe.h"

#include "core/logger.h"
#include "core/utf.h"
#include "data/translation_store.h"
#include "hooks/ui_hook.h"
#include "modules/registry.h"
#include "unity/font_manager.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include "hook/hook_engine.h"
#include "il2cpp/metadata_resolver.h"
#include "platform/services.h"

#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <climits>
#include <cstring>
#include <mutex>
#include <type_traits>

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
ProbeFilter g_filter;
std::mutex g_dbMutex;
DbRingBuffer g_dbRing;

FieldOffset detailText, sizes, panel, clip, useFloat, floatX, floatY;
namespace policy = modules::monster;
Method hasCharacter, requestCharacters, characterInfo;
FieldOffset characterWidth, fontStyle, pivot;
bool unityController = false;

bool LiveController(Object* controller) {
    return controller && (!unityController || metadata::IsUnityObjectAlive(controller));
}
bool metricsReady = false, diagnostics = false;
bool Active() {
    return modules::Builtins().MonsterStatus() == modules::Health::Ready && ui::CanPositionRows();
}
Il2CppClass* strings;
Il2CppClass* integers;

constexpr unsigned kDbLimit = 64, kOpenLimit = 72;

bool ContainsId(const std::array<int32_t, ProbeFilter::kMaxIds>& arr, size_t count, int32_t id) {
    for (size_t i = 0; i < count; ++i) {
        if (arr[i] == id) return true;
    }
    return false;
}

void AppendId(std::array<int32_t, ProbeFilter::kMaxIds>& arr, size_t& count,
              int32_t id, bool& truncated) {
    if (id <= 0 || ContainsId(arr, count, id)) return;
    if (count < arr.size()) {
        arr[count++] = id;
    } else {
        truncated = true;
    }
}

bool ParsePositiveInt32(std::string_view sv, int32_t& out) {
    if (sv.empty()) return false;
    int64_t val = 0;
    for (char c : sv) {
        if (c < '0' || c > '9') return false;
        val = val * 10 + (c - '0');
        if (val > INT32_MAX) return false;
    }
    if (val <= 0) return false;
    out = static_cast<int32_t>(val);
    return true;
}

bool StartsWithInsensitive(std::string_view sv, std::string_view prefix) {
    if (sv.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(sv[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

const char* ReturnStatusName(Return outcome) {
    switch (outcome) {
        case Return::Translated: return "translated";
        case Return::Miss: return "original-miss";
        case Return::AllocationFailed: return "original-allocation-failed";
        case Return::Disabled: break;
    }
    return "original-disabled";
}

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
    std::u16string source;
    int first = -1;
    Sample input;
    int rows = -1;
    const char* rejection = nullptr;
    bool shadow = false, indent = false;
    int offset = -1;
};

// Only the thread observed in UIPanel.LateUpdate may touch the capture or invoke Unity.
// Buffer wrapper observations until Initialize supplies a unit ID and the same list.
struct Capture {
    Weak list, checkedFont, sampleLabel;
    bool logging = false;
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
        if (!logging) return false;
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
        sampleLabel.reset();
        for (int i = 0; i < lineCount; ++i) lines[i].reset();
        *this = Capture{};
    }
};

thread_local bool uiThread = false;
thread_local OpenBudget budget;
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
const T* Items(Object* list, int& count, const char*& rejection) {
    static_assert(std::is_same_v<T, String*> || std::is_same_v<T, int32_t>);
    auto element = std::is_same_v<T, String*> ? strings : integers;
    void* items = nullptr;
    count = -1;
    if (!metadata::ReadListHeader(list, element, &items, &count, &rejection)) return nullptr;
    return static_cast<const T*>(metadata::ArrayData(items));
}

Object* Detail(void* self, Object* unit, Object* enemy, Method method) {
    if (!uiThread || trace.inInit || trace.sampling || (!Active() && budget.Exhausted()))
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
    if (Active() && b.input.length > 0 && config::Snapshot().enable_master_translation) {
        std::u16string_view source(input->chars, input->length);
        auto body = source;
        if (b.shadow && body.front() == u'・') body.remove_prefix(1);
        if (!body.empty() && data::TranslationStore::Instance().IsMonsterTranslation(
                utf::Utf16ToUtf8(body), b.shadow))
            b.source.assign(source);
    }
    auto result = split(opaque, input, flag, method);
    auto rows = Items<String*>(result, b.rows, b.rejection);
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

using unity::fonts::Glyph;

struct Root {
    uintptr_t handle;
    explicit Root(void* object) : handle(object ? api::il2cpp_gchandle_new(static_cast<Object*>(object), false) : 0) {}
    Root(const Root&) = delete;
    ~Root() { if (handle) api::il2cpp_gchandle_free(handle); }
};

struct BoundRow {
    Weak text, label;
    ui::MonsterRow style;
};
struct RowBindings {
    Weak controller;
    std::vector<BoundRow> rows;

    void clear() {
        Scope scope(trace.sampling); // MarkAsChanged can enter other UI hooks.
        controller.reset();
        for (auto& row : rows) {
            row.text.reset();
            if (row.label.handle) {
                auto label = api::il2cpp_gchandle_get_target(row.label.handle);
                row.label.reset();
                if (label) ui::FinishMonsterRow(label, false);
            }
        }
        rows.clear();
    }
};
thread_local RowBindings bindings;

Object* StockFont(Object* label) {
    const auto& l = metadata::Layout();
    // Do not call UIFont.get_dynamicFont. The getter can replace the font.
    auto direct = Read<Object*>(label, l.uiLabel_trueTypeFont);
    auto bitmap = Read<Object*>(label, l.uiLabel_bitmapFont);
    if (!l.uiLabel_trueTypeFont || !l.uiLabel_bitmapFont || (direct && bitmap)) return nullptr;
    auto font = direct;
    if (metadata::IsUnityObjectAlive(bitmap)) font = Read<Object*>(bitmap, l.uiFont_dynamicFont);
    return metadata::IsUnityObjectAlive(font) && font->klass == l.fontClass ? font : nullptr;
}

bool InvokeVoid(Method method, Object* target, void** args) {
    if (!method || !target) return false;
    Object* error = nullptr;
    api::il2cpp_runtime_invoke(method, target, args, &error);
    return !error;
}

// Unity returns an unboxed CharacterInfo through an out parameter. Field offsets
// include the boxed header, unlike the storage supplied to runtime_invoke.
struct Metrics {
    Object* font;
    int size, style;
    float spacing;
    std::unordered_map<char16_t, int> widths;

    bool Prepare(const std::u16string& text) {
        auto str = api::Utf8ToString(utf::Utf16ToUtf8(text));
        Root root(str);
        void* args[] = {str, &size, &style};
        return root.handle && metadata::IsUnityObjectAlive(font) && InvokeVoid(requestCharacters, font, args);
    }

    int Measure(char16_t code) {
        if (auto it = widths.find(code); it != widths.end()) return it->second;
        if (!metadata::IsUnityObjectAlive(font) || (code >= 0xd800 && code <= 0xdfff)) return 0;
        alignas(16) std::array<unsigned char, 128> data{};
        void* args[] = {&code, data.data(), &size, &style};
        Object* error = nullptr;
        auto result = api::il2cpp_runtime_invoke(characterInfo, font, args, &error);
        if (error || !result) return 0;
        auto ok = static_cast<const uint8_t*>(api::il2cpp_object_unbox(result));
        if (!ok || *ok != 1) return 0;
        float width;
        std::memcpy(&width, data.data() + characterWidth.offset - sizeof(Object), sizeof(width));
        if (!std::isfinite(width) || width <= 0 || width > 512) return 0;
        return widths[code] = static_cast<int>(std::ceil(width + spacing));
    }
};

struct RowPlan {
    policy::Layout layout{};
    ui::MonsterRow base;
    Object* stock = nullptr;
    Object* custom = nullptr;
    float spacingX = 0;
    int style = 0;
    std::u16string symbol;

    bool Prepare(Object* label) {
        const auto& l = metadata::Layout();
        if (!metadata::IsUnityObjectAlive(label) || label->klass != l.customUILabelClass ||
            Read<int>(label, l.uiWidget_width) != 520 || Read<int>(label, l.uiWidget_height) != 28 ||
            (pivot && Read<int>(label, pivot) != 4) || !ui::DetailPositionValid(label)) return false;
        auto path = ui::HierarchyPath(label);
        if (path.find("PartsMonsterDetailTextPlate") == path.npos ||
            path.find("ScrollView/") == path.npos) return false;
        auto p = Read<Object*>(label, panel);
        // The panel isn't assigned during the first SetText on a cold open.
        // Only the pinned build and the verified plate geometry may use its prefab clip.
        struct Range { float x, y, width, height; };
        if (p) {
            if (!metadata::IsUnityObjectAlive(p)) return false;
            auto range = Read<Range>(p, clip);
            if (range.width != 566 || range.height != 304) return false;
        }
        stock = StockFont(label);
        if (!stock || Glyph(stock, u'A') != 1) return false;
        auto cfg = config::Snapshot();
        data::TextSetting rule;
        if (cfg.enable_text_settings) data::TranslationStore::Instance().GetTextSetting(path, rule);
        if (cfg.enable_custom_font && api::il2cpp_gc_wbarrier_set_field)
            custom = static_cast<Object*>(unity::fonts::GetFont(rule.font));
        if (!metadata::IsUnityObjectAlive(custom) || custom->klass != l.fontClass) custom = nullptr;
        if (!metadata::IsUnityObjectAlive(label)) return false;
        int size = rule.EffectiveSize(Read<int>(label, l.uiLabel_fontSize));
        bool fractional = Read<bool>(label, useFloat);
        spacingX = rule.hasSpacingX ? rule.spacingX :
            fractional ? Read<float>(label, floatX) : Read<int>(label, l.uiLabel_spacingX);
        float spacingY = rule.hasSpacingY ? rule.spacingY :
            fractional ? Read<float>(label, floatY) : Read<int>(label, l.uiLabel_spacingY);
        style = Read<int>(label, fontStyle);
        if (size < 8 || size > 48 || style < 0 || style > 3 || !std::isfinite(spacingX) ||
            !std::isfinite(spacingY) || std::abs(spacingX) > 16 || spacingY < 0 || spacingY > 24) return false;
        layout = policy::Fit(566, rule.hasWidth ? rule.width : 0, size, spacingY);
        symbol = utf::Utf8ToUtf16(modules::Builtins().Monster().shadow_bullet_symbol);
        auto& s = base.setting;
        s.font = rule.font;
        s.hasFontSize = s.hasWidth = s.hasHeight = s.hasOverflow = s.hasMaxLines = true;
        s.hasOffsetY = s.hasAlignment = s.hasEllipsis = true;
        s.hasSpacingX = rule.hasSpacingX;
        s.hasSpacingY = rule.hasSpacingY;
        s.spacingX = rule.spacingX;
        s.spacingY = rule.spacingY;
        s.fontSize = size;
        s.width = layout.width;
        s.height = layout.pitch + 4;
        s.overflow = 1; // ClampContent. The measured rows must never shrink.
        s.maxLines = 1;
        s.alignment = 1; // Left
        return layout.width > 0;
    }

    std::vector<policy::Row> Wrap(const Block& block, Object* font) const {
        auto covers = [&](char16_t c) { return Glyph(font, c) == 1; };
        if (!covers(u'A')) return {};
        auto source = block.source;
        bool synthetic = block.shadow && source.front() == u'・';
        bool authored = source.find(u'►') != source.npos;
        char16_t arrow = u'►';
        std::u16string marker = u"►";
        if (synthetic || authored) {
            // One NGUI label has one font. Prefer a verified stock arrow over
            // substituting an ASCII glyph in an otherwise viable custom font.
            if (font != stock && ((authored && !covers(u'►')) ||
                (synthetic && !std::all_of(symbol.begin(), symbol.end(), covers)))) return {};
            if (synthetic) marker = policy::SelectMarker(symbol, covers);
            if (authored && !covers(u'►')) {
                if (!covers(u'>')) return {};
                arrow = u'>';
            }
        }
        // Choose the face before measuring. Include synthetic marker and padding
        // so Wrap and the eventual row binding cannot select different fonts.
        if (font != stock && !unity::fonts::CoversLabel(font, utf::Utf16ToUtf8(
                (synthetic ? marker + u" " + source.substr(1) : source) + u" "))) return {};
        Metrics metrics{font, base.setting.fontSize, style, spacingX, {}};
        if (marker.empty() || !metrics.Prepare(source + u" " + marker + arrow)) return {};
        return policy::Wrap(source, block.shadow, marker, layout.width - 4,
                            [&](char16_t c) { return metrics.Measure(c); }, arrow);
    }
};

// Construct through the actual closed List<string> class. Never edit the game's
// backing array, plateSizeList or scroll view. The controller owns virtualization.
struct Replacement {
    Object* list;
    Root root;
    Method add;
    int count = 0;
    RowBindings pending;
    explicit Replacement(Il2CppClass* type)
        : list(api::il2cpp_object_new(type)), root(list),
          add(api::il2cpp_class_get_method_from_name(type, "Add", 1)) {}
    ~Replacement() { pending.clear(); }

    bool Append(String* text, const ui::MonsterRow* style = nullptr) {
        if (!text || text->klass != strings || count >= 512) return false;
        Root item(text);
        void* args[] = {text};
        if (!item.handle || !InvokeVoid(add, list, args)) return false;
        ++count;
        if (style) {
            auto& row = pending.rows.emplace_back();
            row.text.reset(text);
            if (!row.text.handle) return false;
            row.style = *style;
        }
        return true;
    }

    bool AppendBlock(const RowPlan& plan, const Block& block) {
        auto lines = plan.custom ? plan.Wrap(block, plan.custom) : std::vector<policy::Row>{};
        auto style = plan.base;
        style.stockFont = lines.empty();
        if (lines.empty()) lines = plan.Wrap(block, plan.stock);
        if (lines.empty()) return false;
        int start = count, index = 0;
        auto pad = [&](int slots) {
            while (count < start + slots)
                if (!Append(api::Utf8ToString(" "))) return false;
            return true;
        };
        for (auto& line : lines) {
            if (!pad(plan.layout.Slot(index))) return false;
            auto& s = style.setting;
            s.offsetY = -plan.layout.Inset(index) - (plan.layout.pitch - 24) * 0.5f;
            if (line.text.empty()) line.text = u" ";
            if (!Append(api::Utf8ToString(utf::Utf16ToUtf8(line.text)), &style)) return false;
            ++index;
        }
        return pad(plan.layout.Slots(index));
    }
};

bool NativePitch(Object* self, int count, int headers) {
    if (!LiveController(self) || count <= 0 || headers < 0) return false;
    int n;
    const char* reason = nullptr;
    auto h = Items<int32_t>(Read<Object*>(self, sizes), n, reason);
    return h && n == headers + count &&
        std::all_of(h + headers, h + n, [](int pitch) { return pitch == 24; });
}

void Reflow(Object* self, Object* list, int enemy, int unit, Object* tags, Method method, int headers) {
    if (trace.truncated || !trace.sampleLabel.handle || !NativePitch(self, trace.lineCount, headers)) return;
    int previous = 0;
    bool translated = false;
    for (int i = 0; i < trace.blockCount; ++i) {
        auto& b = trace.blocks[i];
        if (b.first < previous || b.rows <= 0 || b.first + b.rows > trace.lineCount) return;
        previous = b.first + b.rows;
        translated |= !b.source.empty();
    }
    if (!translated) return;
    auto label = api::il2cpp_gchandle_get_target(trace.sampleLabel.handle);
    RowPlan plan;
    if (!plan.Prepare(label)) return;
    int n;
    const char* reason = nullptr;
    auto rows = Items<String*>(list, n, reason);
    if (!rows || n != trace.lineCount) return;
    for (int i = 0; i < n; ++i)
        if (!trace.lines[i].matches(rows[i])) return;

    Replacement out(list->klass);
    if (!out.root.handle || !out.add ||
        !InvokeVoid(api::il2cpp_class_get_method_from_name(list->klass, ".ctor", 0), out.list, nullptr)) return;
    int cursor = 0;
    for (int i = 0; i < trace.blockCount; ++i) {
        auto& b = trace.blocks[i];
        if (b.source.empty()) continue;
        while (cursor < b.first)
            if (!out.Append(rows[cursor++])) return;
        if (!out.AppendBlock(plan, b)) return;
        cursor = b.first + b.rows;
    }
    while (cursor < n)
        if (!out.Append(rows[cursor++])) return;
    // The 28px centered widget extends 2px past its 24px slot. Leave one
    // native trailing slot only on scrolling lists, for clipping and outlines.
    if (out.count * 24 > 304 && !out.Append(api::Utf8ToString(" "))) return;
    if (!Items<String*>(out.list, n, reason) || n != out.count || !LiveController(self)) return;
    out.pending.controller.reset(self);
    if (!out.pending.controller.handle) return;
    std::swap(bindings, out.pending);
    initialize(self, out.list, enemy, unit, tags, method);
    if (!NativePitch(self, out.count, headers)) {
        bindings.clear();
        if (LiveController(self)) initialize(self, list, enemy, unit, tags, method);
    }
}

void Initialize(Object* self, Object* list, int32_t enemy, int32_t unit, Object* tags, Method method) {
    if (!uiThread || trace.inInit || trace.sampling || building)
        return initialize(self, list, enemy, unit, tags, method);

    const bool active = Active();
    if (bindings.controller.handle) bindings.clear();
    trace.logging = diagnostics && g_filter.AllowsDialog(unit, enemy);
    if (!active && !trace.logging) {
        trace.clear();
        return initialize(self, list, enemy, unit, tags, method);
    }

    int open = 0;
    bool newlyTruncated = false;
    if (trace.logging && !budget.TryAcquire(unit, open, newlyTruncated)) {
        if (newlyTruncated) {
            log::Debug("[Monster] budget truncated=1 unit=%d tracked=%zu total=%d",
                       unit, budget.entryCount, budget.totalOpens);
        }
        trace.logging = false;
        if (!active) {
            trace.clear();
            return initialize(self, list, enemy, unit, tags, method);
        }
    }

    bool linked = Clock::now() < trace.expires && trace.list.matches(list);
    int count = -1;
    const char* rejection = "list-unmatched";
    auto rows = linked ? Items<String*>(list, count, rejection) : nullptr;
    if (!rows || count < 0 || count > static_cast<int>(trace.lines.size())) {
        if (trace.logging) log::Debug("[Monster] unit=%d open=%d listMatch=%d rows=%d skipped=1 truncated=%d reason=%s",
                   unit, open, linked, count, count > static_cast<int>(trace.lines.size()),
                   rejection ? rejection : "row-limit");
        trace.clear();
        return initialize(self, list, enemy, unit, tags, method);
    }

    trace.list.reset();
    trace.unit = unit;
    trace.open = open;
    if (trace.logging) log::Debug("[Monster] unit=%d open=%d enemy=%d listMatch=1 shadowArg=%d blocks=%d rows=%d truncated=%d",
               unit, open, enemy, trace.shadowUnit, trace.blockCount, count, trace.truncated);

    std::array<uint32_t, 32> blockHashes{};
    size_t blockHashCount = 0;
    for (int i = 0; i < trace.blockCount; ++i) {
        auto& b = trace.blocks[i];
        if (b.input.length > 0 && blockHashCount < blockHashes.size()) {
            blockHashes[blockHashCount++] = b.input.hash;
        }
        int first = b.first = FindBlock(b, rows, count);
        if (trace.emit())
            log::Debug("[Monster] unit=%d open=%d block=%d shadow=%d indent=%d len=%d lf=%d prefix=%s hash=%08x lines=%d first=%d%s%s",
                       unit, open, i, b.shadow, b.indent, b.input.length, b.input.breaks, b.input.prefix,
                       b.input.hash, b.rows, first, b.rejection ? " reason=" : "", b.rejection ? b.rejection : "");
    }

    // Flush correlated DB returns observed prior to or during dialog construction.
    std::array<DbRecord, 16> matchedDb{};
    size_t matchedDbCount = 0;
    {
        std::lock_guard<std::mutex> lock(g_dbMutex);
        matchedDbCount = g_dbRing.CollectMatches(
            unit, enemy, trace.shadowUnit, blockHashes.data(), blockHashCount,
            matchedDb.data(), matchedDb.size());
    }
    for (size_t i = 0; i < matchedDbCount; ++i) {
        const auto& rec = matchedDb[i];
        if (trace.emit()) {
            log::Debug("[Monster] unit=%d open=%d db table=%s id=%d col=%d return=%s len=%d lf=%d hash=%08x",
                       unit, open, TableName(rec.table), rec.id, rec.column,
                       ReturnStatusName(rec.outcome), rec.sample.length,
                       rec.sample.breaks, rec.sample.hash);
        }
    }

    // Reuse the bounded handle array for the final list, including separators.
    for (int i = count; i < trace.lineCount; ++i) trace.lines[i].reset();
    trace.lineCount = count;
    for (int i = 0; i < count; ++i) {
        trace.lines[i].reset(rows[i]);
        if (rows[i] && !trace.lines[i].handle) {
            if (trace.logging) log::Debug("[Monster] unit=%d open=%d rowHandles=failed skipped=1", unit, open);
            trace.clear();
            return initialize(self, list, enemy, unit, tags, method);
        }
    }
    Scope scope(trace.inInit);
    initialize(self, list, enemy, unit, tags, method);
    trace.expires = Clock::now() + std::chrono::seconds(15);

    int n = -1;
    rejection = "invalid-plateSizeList-field";
    auto heights = sizes && LiveController(self) ? Items<int32_t>(Read<Object*>(self, sizes), n, rejection) : nullptr;
    // Header/tag rows precede TEXT. Report the observed tail, never force pitch.
    int tail = heights && count > 0 && n >= count ? heights[n - 1] : -1;
    if (trace.logging) log::Debug("[Monster] unit=%d open=%d plateSizes=%d lastPitch=%d%s%s", unit, open, n, tail,
               rejection ? " reason=" : "", rejection ? rejection : "");
    if (active && heights && count > 0) Reflow(self, list, enemy, unit, tags, method, n - count);
}

void SampleLabel(Object* plate, int row, const char* stage) {
    if (!trace.emit() || !metadata::IsUnityObjectAlive(plate)) return;
    const auto& l = metadata::Layout();
    auto label = Read<Object*>(plate, detailText);
    if (!metadata::IsUnityObjectAlive(label) || label->klass != l.customUILabelClass) {
        log::Debug("[Monster] unit=%d open=%d row=%d %s label=unknown", trace.unit, trace.open, row, stage);
        return;
    }
    auto font = StockFont(label);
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
    Object* label = nullptr;
    if (uiThread && !building && !trace.sampling && detailText && metadata::IsUnityObjectAlive(self)) {
        label = Read<Object*>(self, detailText);
        if (!metadata::IsUnityObjectAlive(label) || label->klass != metadata::Layout().customUILabelClass)
            label = nullptr;
        if (label && !Active()) {
            ui::FinishMonsterRow(label, false);
            label = nullptr;
        }
        if (label) {
            for (auto& row : bindings.rows) {
                if (row.text.matches(text)) {
                    Scope scope(trace.sampling);
                    if (!row.label.matches(label)) row.label.reset(label);
                    ui::BindMonsterRow(label, api::StringToUtf8(text), &row.style);
                    setText(self, text, method);
                    if (metadata::IsUnityObjectAlive(self) && Read<Object*>(self, detailText) == label)
                        ui::FinishMonsterRow(label, Active());
                    return;
                }
            }
            ui::FinishMonsterRow(label, false);
        }
    }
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
    if (label && trace.inInit && metadata::IsUnityObjectAlive(label) &&
        (!trace.sampleLabel.handle || metadata::IsUnityObjectAlive(Read<Object*>(label, panel))))
        trace.sampleLabel.reset(label);
    SampleLabel(self, row, "after");
}

struct Binding {
    const char* name;
    Method method;
    void* target;
    void* detour;
    void** original;
};

template<class Fn>
Binding Candidate(Il2CppClass* owner, const char* name, const char* ret,
                  std::initializer_list<api::Parameter> args, Fn detour, Fn& original) {
    auto method = api::ResolveDeclaredInstance(owner, name, ret, args);
    return {name, method, api::GetMethodPointer(method), reinterpret_cast<void*>(detour),
            reinterpret_cast<void**>(&original)};
}

}  // namespace

const char* TableName(DbTable table) {
    switch (table) {
        case DbTable::UnitEnemyComment: return "unit_enemy_data";
        case DbTable::EnemyCommentOverride: return "enemy_comment_override";
        case DbTable::SkillDescription: return "skill_data";
        case DbTable::Unknown: break;
    }
    return "unknown";
}

DbTable ClassifyDbCell(std::string_view table, int column) {
    if (column == 12 && table == "unit_enemy_data") return DbTable::UnitEnemyComment;
    if (column == 1 && table == "enemy_comment_override") return DbTable::EnemyCommentOverride;
    if (column == 46 && table == "skill_data") return DbTable::SkillDescription;
    return DbTable::Unknown;
}

ProbeFilter ProbeFilter::Parse(std::string_view text) {
    ProbeFilter out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string_view::npos) eol = text.size();
        std::string_view line = text.substr(pos, eol - pos);
        pos = (eol < text.size()) ? eol + 1 : text.size();

        if (size_t hash = line.find('#'); hash != std::string_view::npos) {
            line = line.substr(0, hash);
        }

        size_t i = 0;
        while (i < line.size()) {
            while (i < line.size() && (std::isspace(static_cast<unsigned char>(line[i])) ||
                                       line[i] == ',' || line[i] == ';')) {
                ++i;
            }
            size_t start = i;
            while (i < line.size() && !std::isspace(static_cast<unsigned char>(line[i])) &&
                   line[i] != ',' && line[i] != ';') {
                ++i;
            }
            if (i <= start) continue;

            std::string_view tok = line.substr(start, i - start);
            int32_t id = 0;
            if (StartsWithInsensitive(tok, "unit=")) {
                if (ParsePositiveInt32(tok.substr(5), id)) {
                    AppendId(out.units, out.unitCount, id, out.truncated);
                }
            } else if (StartsWithInsensitive(tok, "enemy=")) {
                if (ParsePositiveInt32(tok.substr(6), id)) {
                    AppendId(out.enemies, out.enemyCount, id, out.truncated);
                }
            } else if (StartsWithInsensitive(tok, "skill=")) {
                if (ParsePositiveInt32(tok.substr(6), id)) {
                    AppendId(out.skills, out.skillCount, id, out.truncated);
                }
            } else if (ParsePositiveInt32(tok, id)) {
                AppendId(out.units, out.unitCount, id, out.truncated);
            }
        }
    }
    out.wildcard = (out.unitCount == 0 && out.enemyCount == 0 && out.skillCount == 0);
    return out;
}

bool ProbeFilter::AllowsDialog(int32_t unitId, int32_t enemyId) const {
    if (wildcard) return true;
    if (unitCount == 0 && enemyCount == 0) return true;
    if (unitCount > 0 && ContainsId(units, unitCount, unitId)) return true;
    if (enemyCount > 0 && ContainsId(enemies, enemyCount, enemyId)) return true;
    return false;
}

bool ProbeFilter::AllowsDb(DbTable table, int32_t id) const {
    if (wildcard) return true;
    switch (table) {
        case DbTable::UnitEnemyComment:
            return unitCount > 0 && ContainsId(units, unitCount, id);
        case DbTable::EnemyCommentOverride:
            return enemyCount > 0 && ContainsId(enemies, enemyCount, id);
        case DbTable::SkillDescription:
            return skillCount > 0 && ContainsId(skills, skillCount, id);
        case DbTable::Unknown:
            return false;
    }
    return false;
}

bool OpenBudget::TryAcquire(int32_t unitId, int& outOpen, bool& outNewlyTruncated) {
    outOpen = 0;
    outNewlyTruncated = false;
    if (unitId <= 0) return false;
    if (totalOpens >= kMaxTotalOpens) {
        if (!budgetTruncated) {
            budgetTruncated = true;
            outNewlyTruncated = true;
        }
        return false;
    }
    for (size_t i = 0; i < entryCount; ++i) {
        if (entries[i].unitId == unitId) {
            if (entries[i].opens >= kMaxOpensPerUnit) return false;
            outOpen = ++entries[i].opens;
            ++totalOpens;
            return true;
        }
    }
    if (entryCount >= entries.size()) {
        if (!budgetTruncated) {
            budgetTruncated = true;
            outNewlyTruncated = true;
        }
        return false;
    }
    entries[entryCount++] = {unitId, 1};
    ++totalOpens;
    outOpen = 1;
    return true;
}

void DbRingBuffer::Clear() {
    writePos = 0;
    count = 0;
    nextSeq = 0;
}

void DbRingBuffer::Push(DbTable table, int32_t id, int32_t column, Return outcome, const Sample& sample) {
    if (table == DbTable::Unknown || id <= 0) return;
    slots[writePos] = DbRecord{table, id, column, outcome, sample, ++nextSeq};
    writePos = (writePos + 1) % kCapacity;
    if (count < kCapacity) ++count;
}

size_t DbRingBuffer::CollectMatches(int32_t unitId, int32_t enemyId, int32_t shadowUnitId,
                                    const uint32_t* blockHashes, size_t blockHashCount,
                                    DbRecord* out, size_t maxOut) const {
    if (!out || maxOut == 0 || count == 0) return 0;

    auto hashMatched = [&](const Sample& s) {
        if (s.length <= 0 || !blockHashes) return false;
        for (size_t i = 0; i < blockHashCount; ++i) {
            if (blockHashes[i] == s.hash) return true;
        }
        return false;
    };

    auto recordRelevant = [&](const DbRecord& rec) {
        switch (rec.table) {
            case DbTable::UnitEnemyComment:
                return rec.id == unitId || (shadowUnitId > 0 && rec.id == shadowUnitId);
            case DbTable::EnemyCommentOverride:
                return enemyId > 0 && rec.id == enemyId;
            case DbTable::SkillDescription: {
                if (hashMatched(rec.sample)) return true;
                if (unitId > 0 && rec.id / 10 == unitId) return true;
                if (shadowUnitId >= 100000 && rec.id / 1000 == shadowUnitId / 100) return true;
                return false;
            }
            case DbTable::Unknown:
                return false;
        }
        return false;
    };

    size_t matched = 0;
    // Walk newest-to-oldest so deduplication keeps the latest observation per (table, id, column).
    for (size_t age = 0; age < count && matched < maxOut; ++age) {
        const size_t idx = (writePos + kCapacity - 1 - age) % kCapacity;
        const auto& rec = slots[idx];
        if (!recordRelevant(rec)) continue;
        bool duplicate = false;
        for (size_t j = 0; j < matched; ++j) {
            if (out[j].table == rec.table && out[j].id == rec.id && out[j].column == rec.column) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            out[matched++] = rec;
        }
    }
    return matched;
}

void PanelTick() {
    if (!enabled.load(std::memory_order_acquire)) return;
    uiThread = true;
    if (!trace.inInit && !trace.sampling && bindings.controller.handle &&
        (!Active() || !LiveController(api::il2cpp_gchandle_get_target(bindings.controller.handle)))) {
        bindings.clear();
    }
    if (!building && !trace.inInit && !trace.sampling && trace.expires != Clock::time_point{} &&
        Clock::now() >= trace.expires) trace.clear();
}

void ObserveReturn(std::string_view table, int id, int column, const String* value, Return outcome) {
    if (!enabled.load(std::memory_order_acquire)) return;
    const DbTable kind = ClassifyDbCell(table, column);
    if (kind == DbTable::Unknown || id <= 0) return;

    if (!diagnostics) return;
    const Sample sample = Describe(value);
    {
        std::lock_guard<std::mutex> lock(g_dbMutex);
        g_dbRing.Push(kind, id, column, outcome, sample);
    }

    const bool logImmediate =
        (!g_filter.wildcard && g_filter.AllowsDb(kind, id)) ||
        (uiThread && building > 0);
    if (!logImmediate) return;

    auto event = dbEvents.fetch_add(1, std::memory_order_relaxed);
    if (event == kDbLimit) log::Debug("[Monster] db truncated=1");
    if (event >= kDbLimit) return;

    log::Debug("[Monster] db table=%.*s id=%d col=%d return=%s len=%d lf=%d hash=%08x",
               static_cast<int>(table.size()), table.data(), id, column,
               ReturnStatusName(outcome), sample.length, sample.breaks, sample.hash);
}

bool Installed() {
    return enabled.load(std::memory_order_acquire) && metricsReady;
}

void InstallProbe(std::string_view traceFileContent, bool traceEnabled) {
    diagnostics = traceEnabled;
    const auto& l = metadata::Layout();
    strings = api::GetClass("mscorlib.dll", "System", "String");
    integers = api::GetClass("mscorlib.dll", "System", "Int32");
    if (!strings || !api::il2cpp_class_get_field_from_name || !api::il2cpp_field_get_offset ||
        !api::il2cpp_class_instance_size || !api::il2cpp_class_get_element_class ||
        !api::il2cpp_gchandle_get_target ||
        !api::il2cpp_gchandle_free || !api::il2cpp_gchandle_new_weakref) {
        log::Warn("[Monster] Missing list metadata or weak handle support. Probe disabled.");
        return;
    }

    auto dialog = api::GetClass("Assembly-CSharp.dll", "Elements", "PartsDialogMonsterDetail");
    auto controller = api::GetClass("Assembly-CSharp.dll", "Elements", "PartsMonsterDetailTextController");
    auto unityObject = api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Object");
    if (!unityObject || !api::il2cpp_class_get_parent) return;
    for (auto c = controller; c; c = api::il2cpp_class_get_parent(c))
        if (c == unityObject) unityController = true;
    auto plate = api::GetClass("Assembly-CSharp.dll", "Elements", "PartsMonsterDetailTextPlate");
    constexpr auto list = "System.Collections.Generic.List<System.String>";
    // BeeByte rotates both MasterDB names. The detours only forward these objects.
    constexpr auto opaque = api::Parameter::ReferenceClass();
    constexpr auto tags = api::Parameter::ReferenceClass("Elements.PartsEnemyTag.TagUnitInfo",
                                                         "Elements.PartsEnemyTag+TagUnitInfo");
    const auto builder = Candidate(dialog, "createDetailStringList", list,
                                   {opaque, opaque}, Detail, detail);
    const auto shadowBuilder = Candidate(dialog, "createShadowSkillDescription", list,
                                         {opaque, "System.Int32"}, Shadow, shadow);
    Binding bindings[] = {
        builder, shadowBuilder,
        Candidate(dialog, "noColorStringToLineStringList", list, {"System.String", "System.Boolean"}, Split, split),
        Candidate(controller, "Initialize", "System.Void",
                  {list, "System.Int32", "System.Int32", tags}, Initialize, initialize),
        Candidate(plate, "SetText", "System.Void", {"System.String"}, SetText, setText),
    };
    for (auto& b : bindings) {
        if (!b.target) {
            log::Warn("[Monster] %s unresolved. Probe disabled.", b.name);
            return;
        }
        size_t span = platform::FunctionSpan(b.target);
        if (span < 16) {
            log::Warn("[Monster] %s unsafe span=%zu. Probe disabled.", b.name, span);
            return;
        }
        for (auto prior = bindings; prior != &b; ++prior) {
            if (prior->target == b.target) {
                log::Warn("[Monster] Shared target %s. Probe disabled.", b.name);
                return;
            }
        }
    }

    // Detail(unit, enemy) and Shadow(enemy, id) must agree on the same enemy class.
    auto paramClass = [](Method method, uint32_t index) {
        return api::il2cpp_class_from_type(api::il2cpp_method_get_param(method, index));
    };
    auto unit = paramClass(builder.method, 0);
    auto enemy = paramClass(builder.method, 1);
    if (!unit || !enemy || unit == enemy || enemy != paramClass(shadowBuilder.method, 0)) {
        log::Warn("[Monster] Inconsistent MasterDB parameter classes. Probe disabled.");
        return;
    }

    detailText = metadata::TypedField(plate, "detailText", "Elements.CustomUILabel");
    sizes = metadata::TypedField(controller, "plateSizeList", "System.Collections.Generic.List<System.Int32>");
    if (sizes && (sizes.offset % alignof(Object*) ||
                  sizes.offset + sizeof(Object*) > api::il2cpp_class_instance_size(controller))) sizes = {};
    auto widget = api::GetClass("Assembly-CSharp.dll", "", "UIWidget");
    auto label = api::GetClass("Assembly-CSharp.dll", "", "UILabel");
    auto uiPanel = api::GetClass("Assembly-CSharp.dll", "", "UIPanel");
    pivot = metadata::TypedField(widget, "mPivot", "UIWidget+Pivot");
    if (!pivot) pivot = metadata::TypedField(widget, "mPivot", "UIWidget.Pivot");
    panel = metadata::TypedField(widget, "panel", "UIPanel");
    clip = metadata::TypedField(uiPanel, "mClipRange", "UnityEngine.Vector4");
    useFloat = metadata::TypedField(label, "mUseFloatSpacing", "System.Boolean");
    floatX = metadata::TypedField(label, "mFloatSpacingX", "System.Single");
    floatY = metadata::TypedField(label, "mFloatSpacingY", "System.Single");
    hasCharacter = api::Resolve(l.fontClass, "HasCharacter", false, "System.Boolean", {"System.Char"});

    requestCharacters = api::Resolve(l.fontClass, "RequestCharactersInTexture", false, "System.Void",
        {"System.String", "System.Int32", "UnityEngine.FontStyle"});
    characterInfo = api::Resolve(l.fontClass, "GetCharacterInfo", false, "System.Boolean",
        {"System.Char", "UnityEngine.CharacterInfo&", "System.Int32", "UnityEngine.FontStyle"});
    fontStyle = metadata::TypedField(label, "mFontStyle", "UnityEngine.FontStyle");
    auto ci = api::GetClass("UnityEngine.TextRenderingModule.dll", "UnityEngine", "CharacterInfo");
    characterWidth = metadata::TypedField(ci, "width", "System.Single");
    uint32_t alignment = 0;
    int bytes = ci && api::il2cpp_class_value_size ? api::il2cpp_class_value_size(ci, &alignment) : 0;
    metricsReady = characterWidth && bytes > 0 && bytes <= 128 && alignment <= 16 &&
        characterWidth.offset + sizeof(float) <= sizeof(Object) + static_cast<size_t>(bytes) &&
        detailText && sizes && panel && clip && useFloat && floatX && floatY &&
        l.uiLabel_fontSize && l.uiLabel_alignment && l.uiLabel_maxLineCount && l.uiLabel_overflow &&
        l.uiLabel_shouldBeProcessed && l.uiWidget_width && l.uiWidget_height &&
        hasCharacter && requestCharacters && characterInfo && api::il2cpp_object_new &&
        api::il2cpp_runtime_invoke && api::il2cpp_object_unbox && api::il2cpp_gchandle_new &&
        api::il2cpp_class_get_method_from_name;
    if (!metricsReady) {
        log::Warn("[Monster] Missing metrics or managed list support, keeping original rows.");
        if (!diagnostics) return;
    }
    g_filter = ProbeFilter::Parse(traceFileContent);
    {
        std::lock_guard<std::mutex> lock(g_dbMutex);
        g_dbRing.Clear();
    }
    dbEvents.store(0, std::memory_order_relaxed);

    // PanelTick enables observation only after all five trampolines are ready.
    for (auto& b : bindings) {
        if (!hook::Install(b.target, b.detour, b.original, b.name) || !*b.original) {
            log::Warn("[Monster] Incomplete install at %s. Probe disabled.", b.name);
            return;
        }
    }
    enabled.store(true, std::memory_order_release);
    if (!diagnostics) return;
    if (g_filter.wildcard) {
        log::Debug("[Monster] JP 330 probe enabled (mode=wildcard, maxUnits=%zu, maxOpens=%d). "
                   "Glyphs 1=yes 0=no -1=unknown.",
                   OpenBudget::kMaxTrackedUnits, OpenBudget::kMaxTotalOpens);
    } else {
        log::Debug("[Monster] JP 330 probe enabled (mode=filtered, units=%zu, enemies=%zu, skills=%zu, truncated=%d). "
                   "Glyphs 1=yes 0=no -1=unknown.",
                   g_filter.unitCount, g_filter.enemyCount, g_filter.skillCount,
                   g_filter.truncated ? 1 : 0);
    }
}

}  // namespace eris::hooks::monster
