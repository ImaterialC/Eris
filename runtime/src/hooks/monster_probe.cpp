#include "hooks/monster_probe.h"

#include "core/logger.h"
#include "core/utf.h"
#include "data/translation_store.h"
#include "hooks/ui_hook.h"
#include "hooks/detail_metrics.h"
#include "modules/mod_skill_detail.h"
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
#include <memory>
#include <optional>
#include <utility>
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
Object* (*colorSplit)(void*, String*, Method);
void (*initialize)(Object*, Object*, int32_t, int32_t, Object*, Method);
void (*setText)(Object*, String*, Method);

std::atomic<bool> enabled{false};
std::atomic<unsigned> dbEvents{0};
ProbeFilter g_filter;
std::mutex g_dbMutex;
DbRingBuffer g_dbRing;

FieldOffset detailText, sizes;
using namespace detail_ui;
namespace policy = modules::monster;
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

struct PendingReflow {
    Weak controller;
    std::shared_ptr<Root> list, tags;
    Method method = nullptr;
    int enemy = 0, unit = 0, headers = 0;
    Clock::time_point deadline{};

    bool active() const { return deadline != Clock::time_point{}; }
    void clear() {
        controller.reset();
        list.reset();
        tags.reset();
        method = nullptr;
        enemy = unit = headers = 0;
        deadline = {};
    }
};

// Only the thread observed in UIPanel.LateUpdate may touch the capture or invoke Unity.
// Buffer wrapper observations until Initialize supplies a unit ID and the same list.
struct Capture {
    Weak list, checkedFont, sampleLabel;
    bool logging = false;
    int control = -1, marker = -1;
    std::array<Block, 64> blocks{};
    std::array<Weak, 256> lines{};
    int blockCount = 0, lineCount = 0;
    int unit = 0, open = 0, shadowUnit = 0;
    unsigned events = 0;
    bool truncated = false;
    unsigned inInit = 0, sampling = 0;
    Clock::time_point expires{};
    PendingReflow pending;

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
        pending.clear();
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

void RecordSplitResult(Block& b, Object* result) {
    auto rows = Items<String*>(result, b.rows, b.rejection);
    if (rows && b.rows > 0) {
        if (b.rows > static_cast<int>(trace.lines.size()) - trace.lineCount) {
            trace.truncated = true;
        } else {
            b.offset = trace.lineCount;
            for (int i = 0; i < b.rows; ++i) trace.lines[trace.lineCount++].reset(rows[i]);
        }
    }
}

void PrepareSplitBlock(Block& b, String* input, bool flag) {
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
}

// x0 is dead in optimized JP callers. It can even hold a Boolean.
Object* Split(void* opaque, String* input, bool flag, Method method) {
    if (building != 1) return split(opaque, input, flag, method);
    if (trace.blockCount == static_cast<int>(trace.blocks.size())) {
        trace.truncated = true;
        return split(opaque, input, flag, method);
    }
    auto& b = trace.blocks[trace.blockCount++];
    PrepareSplitBlock(b, input, flag);
    auto result = split(opaque, input, flag, method);
    RecordSplitResult(b, result);
    return result;
}

Object* ColorSplit(void* opaque, String* input, Method method) {
    if (building != 1) return colorSplit(opaque, input, method);
    if (trace.blockCount == static_cast<int>(trace.blocks.size())) {
        trace.truncated = true;
        return colorSplit(opaque, input, method);
    }
    auto& b = trace.blocks[trace.blockCount++];
    PrepareSplitBlock(b, input, false);
    auto result = colorSplit(opaque, input, method);
    RecordSplitResult(b, result);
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

struct BoundRow {
    Weak text, label, plate;
    int index = 0;
    ui::DetailRow style;
};

// v330 consumes List<string> and creates a new List<PlateInfo> on every
// Initialize. The TEXT tail preserves the input references after any tags.
FieldOffset plateInfos, plateText;
Il2CppClass* plateListClass;
Il2CppClass* plateInfoClass;

bool ResolvePlates(Il2CppClass* controller) {
    if (!controller || !api::il2cpp_field_get_flags || !api::il2cpp_field_get_type ||
        !api::il2cpp_class_from_type || !api::il2cpp_class_is_valuetype) return false;
    auto instance = [](Il2CppClass* c, const char* name) {
        auto f = api::il2cpp_class_get_field_from_name(c, name);
        return f && !(api::il2cpp_field_get_flags(f) & 0x10) ? api::il2cpp_field_get_type(f) : nullptr;
    };
    auto fits = [](Il2CppClass* c, FieldOffset field) {
        return field && field.offset % alignof(Object*) == 0 &&
               field.offset + sizeof(Object*) <= api::il2cpp_class_instance_size(c);
    };
    auto type = instance(controller, "plateInfos");
    if (!type) return false;
    auto name = api::TypeName(type);
    if (name != "System.Collections.Generic.List<Elements.PartsMonsterDetailTextController.PlateInfo>" &&
        name != "System.Collections.Generic.List<Elements.PartsMonsterDetailTextController+PlateInfo>") return false;
    plateInfos = metadata::TypedField(controller, "plateInfos", name.c_str());
    if (!fits(controller, plateInfos) || plateInfos.offset == sizes.offset) return false;
    plateListClass = api::il2cpp_class_from_type(type);
    auto items = plateListClass ? instance(plateListClass, "_items") : nullptr;
    auto array = items ? api::il2cpp_class_from_type(items) : nullptr;
    plateInfoClass = array ? api::il2cpp_class_get_element_class(array) : nullptr;
    constexpr auto text = "<Text>k__BackingField";
    if (!plateInfoClass || api::il2cpp_class_is_valuetype(plateInfoClass) ||
        !instance(plateInfoClass, text)) return false;
    plateText = metadata::TypedField(plateInfoClass, text, "System.String");
    return fits(plateInfoClass, plateText);
}

Object* InstalledPlates(Object* self, int headers, const std::vector<String*>& expected) {
    if (!LiveController(self) || headers < 0 || expected.empty()) return nullptr;
    auto list = Read<Object*>(self, plateInfos);
    void* array = nullptr;
    int n;
    if (!list || list->klass != plateListClass ||
        !metadata::ReadListHeader(list, plateInfoClass, &array, &n, nullptr) ||
        n < headers || static_cast<size_t>(n - headers) != expected.size()) return nullptr;
    auto items = static_cast<Object* const*>(metadata::ArrayData(array));
    for (size_t i = 0; i < expected.size(); ++i) {
        auto plate = items[headers + i];
        if (!plate || plate->klass != plateInfoClass || Read<String*>(plate, plateText) != expected[i])
            return nullptr;
    }
    return list;
}

thread_local unsigned bindingEpoch = 0;
thread_local int reflowTraceEvents = 0;

void TraceReflow(const char* event, int count = -1) {
    if (log::GetLevel() != log::Level::Debug || reflowTraceEvents >= 64) return;
    ++reflowTraceEvents;
    if (count >= 0) log::Debug("[Monster] reflow=%s count=%d", event, count);
    else log::Debug("[Monster] reflow=%s", event);
}

struct RowBindings {
    Weak controller, plates;
    std::shared_ptr<Root> original, tags;
    Method method = nullptr;
    int enemy = 0, unit = 0, headers = 0;
    unsigned generation = 0;
    bool failed = false;
    std::vector<String*> native, installed;
    std::vector<BoundRow> rows;
    int probeCount = 0;

    bool Owns() {
        auto owner = controller.handle ? api::il2cpp_gchandle_get_target(controller.handle) : nullptr;
        auto current = InstalledPlates(owner, headers, installed);
        // SetText can run synchronously inside Initialize, before it returns.
        // Only the first verified installation may bind this epoch.
        if (current && !plates.handle && trace.inInit) plates.reset(current);
        return plates.matches(current);
    }

    void clear() {
        auto old = std::exchange(rows, {});
        auto revision = controller.handle ? ++bindingEpoch : bindingEpoch;
        controller.reset();
        plates.reset();
        installed.clear();
        original.reset();
        tags.reset();
        native.clear();
        failed = false;
        probeCount = 0;
        for (auto& row : old) {
            auto label = row.label.handle ? api::il2cpp_gchandle_get_target(row.label.handle) : nullptr;
            auto plate = row.plate.handle ? api::il2cpp_gchandle_get_target(row.plate.handle) : nullptr;
            row.text.reset();
            row.label.reset();
            row.plate.reset();
            if (revision == bindingEpoch && label && metadata::IsUnityObjectAlive(plate) &&
                Read<Object*>(plate, detailText) == label) ui::ReleaseDetailRow(label);
        }
    }
};
thread_local RowBindings bindings;

struct RowPlan {
    policy::Layout layout{};
    ui::DetailRow base;
    Object* stock = nullptr;
    Object *named = nullptr, *fallback = nullptr;
    int viewportHeight = 304;
    float spacingX = 0;
    int style = 0;
    std::u16string symbol;

    const char* Prepare(Object* label) {
        const auto& l = metadata::Layout();
        const int origWidth = Read<int>(label, l.uiWidget_width);
        const int origHeight = Read<int>(label, l.uiWidget_height);
        if (!metadata::IsUnityObjectAlive(label) || label->klass != l.customUILabelClass ||
            origWidth < 200 || origWidth > 2048 || origHeight < 20 || origHeight > 40) return "bad-plate-geometry";
        auto path = ui::HierarchyPath(label);
        if (path.find("PartsMonsterDetailTextPlate") == path.npos ||
            path.find("ScrollView/") == path.npos) return "bad-path";
        auto p = Read<Object*>(label, panel);
        // The panel isn't assigned during the first SetText on a cold open.
        // Fall back to the v330 prefab clip (566x304) only when panel is null.
        int viewportW = 566;
        viewportHeight = 304;
        int usableW = 0;
        if (p) {
            if (!metadata::IsUnityObjectAlive(p)) return "dead-panel";
            Vec4 range{};
            std::memcpy(&range, clip.ConstPtr<Vec4>(p), sizeof(range));
            if (!std::isfinite(range.z) || range.z < 100 || range.z > 4096 ||
                !std::isfinite(range.w) || range.w < 24 || range.w > 4096) return "bad-clip";
            viewportW = static_cast<int>(range.z);
            viewportHeight = static_cast<int>(range.w);
            float posX = 0.0f, scaleX = 1.0f;
            if (pivot && ComputePanelRelativeX(label, p, posX, scaleX)) {
                const float softX = clipSoftness ? Read<Vec2>(p, clipSoftness).x : 0.0f;
                const int pv = Read<int>(label, pivot, -1);
                usableW = modules::skill::UsableWidth(range.x, range.z, softX, pv, posX, scaleX);
            }
        }
        stock = static_cast<Object*>(ui::OriginalFace(label));
        if (!stock) return "no-stock-font";
        if (!unity::fonts::Generation()) return "fonts-unloaded";
        if (Glyph(stock, u'A') != 1) return "no-stock-glyph";
        auto cfg = config::Snapshot();
        data::TextSetting rule;
        if (cfg.enable_text_settings) data::TranslationStore::Instance().GetTextSetting(path, rule);
        auto candidates = unity::fonts::Select(rule.font, true);
        named = static_cast<Object*>(candidates.named);
        fallback = static_cast<Object*>(candidates.base);
        base.stock = stock;
        base.generation = candidates.generation;
        if (!metadata::IsUnityObjectAlive(label)) return "label-died";
        base.nativeSize = Read<int>(label, l.uiLabel_fontSize);
        int size = rule.EffectiveSize(base.nativeSize);
        // Ignore stale legacy _01.resizer.txt 14px overrides when native prefab is >= 16px (20px).
        if (rule.hasFontSize && rule.fontSize < 16 && base.nativeSize >= 16) {
            size = base.nativeSize;
        }
        bool fractional = Read<bool>(label, useFloat);
        spacingX = rule.hasSpacingX ? rule.spacingX :
            fractional ? Read<float>(label, floatX) : Read<int>(label, l.uiLabel_spacingX);
        float spacingY = rule.hasSpacingY ? rule.spacingY :
            fractional ? Read<float>(label, floatY) : Read<int>(label, l.uiLabel_spacingY);
        style = Read<int>(label, fontStyle);
        if (size < 8 || size > 48 || style < 0 || style > 3 || !std::isfinite(spacingX) ||
            !std::isfinite(spacingY) || std::abs(spacingX) > 16 || spacingY < 0 || spacingY > 24) return "bad-metrics";
        base.nativeX = spacingX;
        base.nativeY = spacingY;
        base.fontStyle = style;
        if (rule.hasWidth) {
            layout = policy::Fit(viewportW, rule.width, size, spacingY);
        } else if (usableW > 0) {
            layout = modules::skill::FitWidth(usableW, size, spacingY);
        } else {
            layout = policy::Fit(viewportW, 0, size, spacingY);
        }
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
        return layout.width > 0 ? nullptr : "bad-layout-width";
    }

    std::vector<policy::Row> Wrap(const Block& block, Object* font) const {
        auto covers = [&](char16_t c) { return Glyph(font, c) == 1; };
        if (base.generation != unity::fonts::Generation() || !covers(u'A')) return {};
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
        auto rendered = (synthetic ? marker + u" " + source.substr(1) : source) + u" ";
        if (arrow != u'►') std::replace(rendered.begin(), rendered.end(), u'►', arrow);
        if (!unity::fonts::CoversLabel(font, utf::Utf16ToUtf8(rendered))) return {};
        Metrics metrics{font, base.setting.fontSize, style, spacingX, {}};
        if (marker.empty() || !metrics.Prepare(rendered) || metrics.Measure(u' ') <= 0) return {};
        return policy::Wrap(source, block.shadow, marker, layout.width - 8,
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

    bool Append(String* text, const ui::DetailRow* style = nullptr) {
        if (!text || text->klass != strings || count >= 512) return false;
        Root item(text);
        void* args[] = {text};
        if (!item.handle || !InvokeVoid(add, list, args)) return false;
        pending.installed.push_back(text);
        ++count;
        if (style) {
            auto& row = pending.rows.emplace_back();
            row.text.reset(text);
            if (!row.text.handle) return false;
            row.index = count - 1;
            row.style = *style;
        }
        return true;
    }

    bool AppendBlock(const RowPlan& plan, const Block& block) {
        std::vector<policy::Row> lines;
        auto style = plan.base;
        for (auto face : {plan.named, plan.fallback, plan.stock}) {
            if (!face) continue;
            lines = plan.Wrap(block, face);
            if (lines.empty()) continue;
            style.face = face;
            style.role = face == plan.stock ? "stock" : face == plan.named ? "named" : "base";
            break;
        }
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
            style.measuredWidth = 0;
            if (log::GetLevel() == log::Level::Debug) {
                Metrics probeMetrics{static_cast<Object*>(style.face), s.fontSize, plan.style, plan.spacingX, {}};
                if (probeMetrics.Prepare(line.text)) {
                    for (char16_t ch : line.text) {
                        const int adv = probeMetrics.Measure(ch);
                        if (adv > 0) style.measuredWidth += adv;
                    }
                }
            }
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

bool SameList(Object* list, const std::vector<String*>& expected) {
    int n;
    const char* reason = nullptr;
    auto items = Items<String*>(list, n, reason);
    return items && n == static_cast<int>(expected.size()) && std::equal(expected.begin(), expected.end(), items);
}

void RestoreNative() {
    Scope scope(trace.inInit);
    if (!bindings.Owns()) return bindings.clear();
    auto self = api::il2cpp_gchandle_get_target(bindings.controller.handle);
    auto original = bindings.original, tags = bindings.tags;
    auto list = api::il2cpp_gchandle_get_target(original->handle);
    auto plates = api::il2cpp_gchandle_get_target(bindings.plates.handle);
    auto installed = std::move(bindings.installed);
    const auto method = bindings.method;
    const int enemy = bindings.enemy, unit = bindings.unit, headers = bindings.headers;
    auto native = std::move(bindings.native);
    auto revision = bindingEpoch + 1;
    bindings.clear();
    if (revision != bindingEpoch || InstalledPlates(self, headers, installed) != plates) return;
    if (!SameList(list, native)) {
        log::Warn("[Monster] Original rows changed, declining restore");
        return;
    }
    initialize(self, list, enemy, unit, tags ? api::il2cpp_gchandle_get_target(tags->handle) : nullptr, method);
    if (revision != bindingEpoch) return;
    if (!NativePitch(self, static_cast<int>(native.size()), headers) || !InstalledPlates(self, headers, native) ||
        !SameList(list, native)) log::Warn("[Monster] Failed to restore native list");
}

void Reflow(Object* self, Object* list, int enemy, int unit, Object* tags, Method method, int headers) {
    if (trace.truncated) return TraceReflow("truncated");
    if (!trace.sampleLabel.handle) return TraceReflow("no-sample");
    if (!NativePitch(self, trace.lineCount, headers)) return TraceReflow("bad-pitch", trace.lineCount);
    int previous = 0;
    bool translated = false;
    for (int i = 0; i < trace.blockCount; ++i) {
        auto& b = trace.blocks[i];
        if (b.first < previous || b.rows <= 0 || b.first + b.rows > trace.lineCount)
            return TraceReflow("bad-block-span", i);
        previous = b.first + b.rows;
        translated |= !b.source.empty();
    }
    if (!translated) return TraceReflow("no-translated", trace.blockCount);
    auto label = api::il2cpp_gchandle_get_target(trace.sampleLabel.handle);
    ui::LabelScope measurement(label);
    RowPlan plan;
    if (const char* reason = plan.Prepare(label)) return TraceReflow(reason);
    int n;
    const char* reason = nullptr;
    auto rows = Items<String*>(list, n, reason);
    if (!rows || n != trace.lineCount) return TraceReflow("row-count-mismatch", n);
    for (int i = 0; i < n; ++i)
        if (!trace.lines[i].matches(rows[i])) return TraceReflow("row-identity-mismatch", i);

    Replacement out(list->klass);
    out.pending.native.assign(rows, rows + n);
    auto originalPlates = InstalledPlates(self, headers, out.pending.native);
    if (!originalPlates) return TraceReflow("plate-rows-mismatch");
    rows = out.pending.native.data();
    if (!out.root.handle || !out.add ||
        !InvokeVoid(api::il2cpp_class_get_method_from_name(list->klass, ".ctor", 0), out.list, nullptr))
        return TraceReflow("list-ctor-failed");
    int cursor = 0;
    for (int i = 0; i < trace.blockCount; ++i) {
        auto& b = trace.blocks[i];
        if (b.source.empty()) continue;
        while (cursor < b.first)
            if (!out.Append(rows[cursor++])) return TraceReflow("append-prefix-failed", cursor);
        if (!out.AppendBlock(plan, b)) return TraceReflow("append-block-failed", i);
        cursor = b.first + b.rows;
    }
    while (cursor < n)
        if (!out.Append(rows[cursor++])) return TraceReflow("append-tail-failed", cursor);
    // The 28px centered widget extends 2px past its 24px slot. Leave one
    // native trailing slot only on scrolling lists, for clipping and outlines.
    if (out.count * 24 > plan.viewportHeight && !out.Append(api::Utf8ToString(" "))) return TraceReflow("append-pad-failed");
    auto& pending = out.pending;
    if (!measurement.Current() || !Active() || !SameList(out.list, pending.installed) ||
        InstalledPlates(self, headers, pending.native) != originalPlates || !SameList(list, pending.native) ||
        plan.base.generation != unity::fonts::Generation()) return TraceReflow("pre-apply-guard-failed");
    pending.original = std::make_shared<Root>(list);
    if (tags) pending.tags = std::make_shared<Root>(tags);
    pending.enemy = enemy;
    pending.unit = unit;
    pending.headers = headers;
    pending.method = method;
    pending.generation = plan.base.generation;
    if (!pending.original->handle || (tags && !pending.tags->handle))
        return TraceReflow("handle-alloc-failed");
    pending.controller.reset(self);
    if (!pending.controller.handle) return TraceReflow("controller-handle-failed");
    std::swap(bindings, out.pending);
    auto revision = ++bindingEpoch;
    initialize(self, out.list, enemy, unit, tags, method);
    if (revision != bindingEpoch) return;
    if (!bindings.Owns() || bindings.failed || !Active() || !SameList(out.list, bindings.installed) ||
        !NativePitch(self, out.count, headers)) {
        TraceReflow(bindings.failed ? "rollback-commit-failed" : "rollback-post-init", out.count);
        RestoreNative();
        return;
    }
    TraceReflow("applied", out.count);
}

void Initialize(Object* self, Object* list, int32_t enemy, int32_t unit, Object* tags, Method method) {
    if (!uiThread || trace.inInit || trace.sampling || building) {
        if (uiThread && bindings.controller.matches(self)) bindings.clear();
        return initialize(self, list, enemy, unit, tags, method);
    }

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

    std::array<uint32_t, 64> blockHashes{};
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
    if (active && heights && count > 0) {
        if (trace.sampleLabel.handle) {
            Reflow(self, list, enemy, unit, tags, method, n - count);
        } else {
            trace.pending.clear();
            trace.pending.controller.reset(self);
            trace.pending.list = std::make_shared<Root>(list);
            if (tags) trace.pending.tags = std::make_shared<Root>(tags);
            trace.pending.enemy = enemy;
            trace.pending.unit = unit;
            trace.pending.headers = n - count;
            trace.pending.method = method;
            if (trace.pending.controller.handle && trace.pending.list->handle &&
                (!tags || trace.pending.tags->handle)) {
                trace.pending.deadline = Clock::now() + std::chrono::seconds(2);
            } else {
                trace.pending.clear();
                TraceReflow("pending-handle-failed");
            }
        }
    }
}

void SampleLabel(Object* plate, int row, const char* stage) {
    if (!trace.emit() || !metadata::IsUnityObjectAlive(plate)) return;
    const auto& l = metadata::Layout();
    auto label = Read<Object*>(plate, detailText);
    if (!metadata::IsUnityObjectAlive(label) || label->klass != l.customUILabelClass) {
        log::Debug("[Monster] unit=%d open=%d row=%d %s label=unknown", trace.unit, trace.open, row, stage);
        return;
    }
    auto font = DisplayedFont(label);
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
    std::optional<ui::LabelScope> guard;
    if (uiThread && !building && detailText && metadata::IsUnityObjectAlive(self)) {
        label = Read<Object*>(self, detailText);
        if (!metadata::IsUnityObjectAlive(label) || label->klass != metadata::Layout().customUILabelClass)
            label = nullptr;
    }
    if (label) {
        auto revision = bindingEpoch;
        auto identity = metadata::GetUnityCachedPtr(self);
        size_t match = bindings.rows.size();
        bool ambiguous = false;
        for (size_t i = 0; i < bindings.rows.size(); ++i) {
            auto& row = bindings.rows[i];
            if (row.label.matches(label)) {
                row.label.reset();
                row.plate.reset();
            }
            if (row.text.matches(text)) {
                ambiguous |= match != bindings.rows.size();
                match = i;
            }
        }
        if (!ambiguous && match < bindings.rows.size() && Active() && bindings.Owns()) {
            auto style = bindings.rows[match].style;
            auto index = bindings.rows[match].index;
            auto expected = api::StringToUtf8(text);
            bindings.rows[match].label.reset(label);
            bindings.rows[match].plate.reset(self);
            guard.emplace(label, true);
            setText(self, text, method);
            if (revision != bindingEpoch || !guard->Current()) return;
            auto owns = [&] {
                if (!Active() || revision != bindingEpoch || !bindings.Owns() ||
                    metadata::GetUnityCachedPtr(self) != identity || Read<Object*>(self, detailText) != label ||
                    match >= bindings.rows.size() || !bindings.rows[match].label.matches(label) ||
                    !bindings.rows[match].plate.matches(self)) return false;
                return index >= 0 && static_cast<size_t>(index) < bindings.installed.size() &&
                       bindings.installed[index] == text;
            };
            auto result = ui::CommitDetailRow(label, *guard, expected, style, owns);
            if (revision != bindingEpoch || result.superseded) return;
            if (!result.finalSize) bindings.failed = true;
            else if (bindings.probeCount < 4) {
                ++bindings.probeCount;
                EmitDetailProbe("Monster", label, style, result, index, 1);
            }
            return;
        }
        guard.emplace(label, true);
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
    if (label && (trace.inInit || trace.pending.active()) && metadata::IsUnityObjectAlive(label) &&
        (!trace.sampleLabel.handle || metadata::IsUnityObjectAlive(Read<Object*>(label, panel))))
        trace.sampleLabel.reset(label);
    SampleLabel(self, row, "after");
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
        (!Active() || bindings.failed || !bindings.Owns() || bindings.generation != unity::fonts::Generation())) {
        RestoreNative();
    }
    if (!building && !trace.inInit && !trace.sampling && trace.pending.active()) {
        if (trace.sampleLabel.handle) {
            auto owner = trace.pending.controller.handle
                             ? api::il2cpp_gchandle_get_target(trace.pending.controller.handle)
                             : nullptr;
            auto listRoot = std::move(trace.pending.list);
            auto tagsRoot = std::move(trace.pending.tags);
            const int enemy = trace.pending.enemy;
            const int unit = trace.pending.unit;
            const int headers = trace.pending.headers;
            const auto method = trace.pending.method;
            trace.pending.clear();
            auto listObj = listRoot && listRoot->handle
                               ? api::il2cpp_gchandle_get_target(listRoot->handle)
                               : nullptr;
            auto tagsObj = tagsRoot && tagsRoot->handle
                               ? api::il2cpp_gchandle_get_target(tagsRoot->handle)
                               : nullptr;
            if (Active() && LiveController(owner) && listObj) {
                Scope scope(trace.inInit);
                Reflow(owner, listObj, enemy, unit, tagsObj, method, headers);
            }
        } else if (Clock::now() >= trace.pending.deadline) {
            TraceReflow("no-sample-timeout");
            trace.pending.clear();
        }
    }
    if (!building && !trace.inInit && !trace.sampling && !trace.pending.active() &&
        trace.expires != Clock::time_point{} && Clock::now() >= trace.expires) trace.clear();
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
    metricsReady = ResolveMetrics() && detailText && sizes && ResolvePlates(controller);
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
    // Optional colorStringToLineStringList hook (fail-open if absent or aliased).
    const auto colorSplitBind = Candidate(dialog, "colorStringToLineStringList", list,
                                          {"System.String"}, ColorSplit, colorSplit);
    if (colorSplitBind.target && platform::FunctionSpan(colorSplitBind.target) >= 16) {
        bool shared = false;
        for (const auto& b : bindings) {
            if (b.target == colorSplitBind.target) {
                shared = true;
                break;
            }
        }
        if (!shared) {
            hook::Install(colorSplitBind.target, colorSplitBind.detour, colorSplitBind.original, colorSplitBind.name);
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
