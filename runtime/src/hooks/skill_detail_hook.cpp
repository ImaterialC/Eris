#include "hooks/skill_detail_hook.h"

#include "core/logger.h"
#include "core/text_utils.h"
#include "data/translation_store.h"
#include "hook/hook_engine.h"
#include "hooks/detail_metrics.h"
#include "hooks/ui_hook.h"
#include "modules/registry.h"
#include "platform/services.h"
#include "unity/font_manager.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <unordered_map>
#include <utility>

namespace eris::hooks::skill {
namespace {
using namespace il2cpp;
using namespace detail_ui;
using String = Il2CppString;
namespace policy = modules::skill;

std::atomic<bool> installed{false};
void (*display)(Object*, Method);
Object* (*split)(void*, String*, Method);
void (*initialize)(Object*, Object*, Method);
void (*plateInit)(Object*, int32_t, String*, Method);

struct Schema {
    Il2CppClass *dialog{}, *controller{}, *plate{}, *list{}, *tuple{}, *strings{}, *integers{}, *uiPanel{};
    FieldOffset owner, rows, sizes, label, kind, text, width, height;
    Method construct{}, add{}, init{};
    std::string listName, enumName;
    int stride{};
    uint32_t alignment{};
} schema;

FieldInfo* Field(Il2CppClass* c, const char* name) {
    auto f = c ? api::il2cpp_class_get_field_from_name(c, name) : nullptr;
    return f && !(api::il2cpp_field_get_flags(f) & 0x10) ? f : nullptr;
}

FieldOffset Checked(Il2CppClass* c, const char* name, const char* type, size_t bytes = sizeof(void*)) {
    if (!Field(c, name)) return {};
    auto field = metadata::TypedField(c, name, type);
    if (!field || field.offset % (bytes == 16 ? alignof(float) : std::min(bytes, alignof(void*))) ||
        field.offset + bytes > api::il2cpp_class_instance_size(c)) return {};
    return field;
}

std::string Canonical(std::string s) {
    s.erase(std::remove(s.begin(), s.end(), ' '), s.end());
    std::replace(s.begin(), s.end(), '+', '.');
    if (auto i = s.find("ValueTuple`2<"); i != s.npos) s.erase(i + 10, 2);
    return s;
}

bool UnityClass(Il2CppClass* c) {
    auto base = api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Object");
    for (; c; c = api::il2cpp_class_get_parent(c))
        if (c == base) return true;
    return false;
}

bool ResolveSchema() {
    if (!api::il2cpp_class_get_parent || !api::il2cpp_class_instance_size ||
        !api::il2cpp_class_get_field_from_name || !api::il2cpp_field_get_offset ||
        !api::il2cpp_field_get_type || !api::il2cpp_field_get_flags || !api::il2cpp_field_static_get_value ||
        !api::il2cpp_class_from_type || !api::il2cpp_class_get_element_class || !api::il2cpp_class_is_enum ||
        !api::il2cpp_class_value_size || !api::il2cpp_array_element_size || !api::il2cpp_class_is_valuetype ||
        !api::il2cpp_gchandle_new_weakref || !api::il2cpp_gchandle_get_target ||
        !api::il2cpp_gchandle_free || !ResolveMetrics() || !fontStyle) return false;

    auto& s = schema;
    s.dialog = api::GetClass("Assembly-CSharp.dll", "Elements", "PartsDialogUnitSkillDetail");
    s.controller = api::GetClass("Assembly-CSharp.dll", "Elements", "PartsUnitSkillDetailTextController");
    s.plate = api::GetClass("Assembly-CSharp.dll", "Elements", "PartsUnitSkillDetailTextPlate");
    s.strings = api::GetClass("mscorlib.dll", "System", "String");
    s.integers = api::GetClass("mscorlib.dll", "System", "Int32");
    s.uiPanel = api::GetClass("Assembly-CSharp.dll", "", "UIPanel");
    if (!UnityClass(s.dialog) || !UnityClass(s.controller) || !UnityClass(s.plate) ||
        !UnityClass(s.uiPanel) || !s.strings || !s.integers) return false;
    s.owner = Checked(s.dialog, "textController", "Elements.PartsUnitSkillDetailTextController");
    s.label = Checked(s.plate, "detailText", "Elements.CustomUILabel");
    auto title = Checked(s.plate, "titleText", "Elements.CustomUILabel");
    if (!title || title.offset == s.label.offset || !metadata::Layout().uiLabel_text) return false;
    for (auto name : {"sizeList", "plateSizeList"}) {
        s.sizes = Checked(s.controller, name, "System.Collections.Generic.List<System.Int32>");
        if (s.sizes) break;
    }
    for (auto name : {"detailTextList", "_detailTextList"}) {
        auto field = Field(s.controller, name);
        if (!field) continue;
        auto type = api::il2cpp_field_get_type(field);
        s.listName = api::TypeName(type);
        if (Canonical(s.listName) != "System.Collections.Generic.List<System.ValueTuple<"
                                     "Elements.PartsUnitSkillDetailTextPlate.ePlateType,System.String>>") return false;
        s.rows = Checked(s.controller, name, s.listName.c_str());
        s.list = api::il2cpp_class_from_type(type);
        break;
    }
    if (!s.owner || !s.label || !s.sizes || !s.rows || s.rows.offset == s.sizes.offset ||
        !s.list || api::il2cpp_class_is_valuetype(s.list)) return false;
    auto items = Field(s.list, "_items");
    if (!items || !Checked(s.list, "_size", "System.Int32", 4)) return false;
    auto array = api::il2cpp_class_from_type(api::il2cpp_field_get_type(items));
    if (!array || !(s.tuple = api::il2cpp_class_get_element_class(array)) ||
        !api::il2cpp_class_is_valuetype(s.tuple)) return false;

    // Field offsets refer to boxed values. List.Add receives unboxed storage via runtime_invoke.
    s.stride = api::il2cpp_class_value_size(s.tuple, &s.alignment);
    if (s.stride <= 0 || s.stride > 32 || !s.alignment || s.alignment > 16 ||
        s.stride % s.alignment || s.stride % alignof(void*) ||
        api::il2cpp_array_element_size(array) != s.stride) return false;
    auto first = Field(s.tuple, "Item1");
    if (!first) return false;
    auto type = api::il2cpp_field_get_type(first);
    s.enumName = api::TypeName(type);
    auto kind = api::il2cpp_class_from_type(type);
    uint32_t align = 0;
    if (Canonical(s.enumName) != "Elements.PartsUnitSkillDetailTextPlate.ePlateType" ||
        !kind || !api::il2cpp_class_is_enum(kind) || api::il2cpp_class_value_size(kind, &align) != 4 ||
        align != alignof(int32_t) || !metadata::TypedField(kind, "value__", "System.Int32")) return false;
    auto literal = [&](const char* name, int32_t expected) {
        auto f = api::il2cpp_class_get_field_from_name(kind, name);
        if (!f || (api::il2cpp_field_get_flags(f) & 0x50) != 0x50 ||
            api::il2cpp_class_from_type(api::il2cpp_field_get_type(f)) != kind) return false;
        int32_t value = -1;
        api::il2cpp_field_static_get_value(f, &value);
        return value == expected;
    };
    if (!literal("TITLE", 0) || !literal("DESCRIPTION", 1)) return false;
    s.kind = Checked(s.tuple, "Item1", s.enumName.c_str(), 4);
    s.text = Checked(s.tuple, "Item2", "System.String");
    if (!s.kind || !s.text) return false;
    s.kind.offset -= sizeof(Object);
    s.text.offset -= sizeof(Object);
    if (s.kind.offset + 4 > size_t(s.stride) || s.text.offset + sizeof(String*) > size_t(s.stride) ||
        !(s.kind.offset + 4 <= s.text.offset || s.text.offset + sizeof(String*) <= s.kind.offset)) return false;
    auto vector = api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Vector4");
    if (!vector || !api::il2cpp_class_is_valuetype(vector) ||
        api::il2cpp_class_value_size(vector, &align) != 16 || align != alignof(float) ||
        !Checked(s.uiPanel, "mClipRange", "UnityEngine.Vector4", 16)) return false;
    s.width = Checked(vector, "z", "System.Single", 4);
    s.height = Checked(vector, "w", "System.Single", 4);
    if (!s.width || !s.height || s.width.offset == s.height.offset ||
        std::max(s.width.offset, s.height.offset) + 4 > sizeof(Object) + 16) return false;
    s.width.offset += clip.offset - sizeof(Object);
    s.height.offset += clip.offset - sizeof(Object);
    s.construct = api::ResolveDeclaredInstance(s.list, ".ctor", "System.Void", {});
    auto add = api::il2cpp_class_get_method_from_name(s.list, "Add", 1);
    if (!add || !api::il2cpp_method_get_param) return false;
    auto param = api::il2cpp_method_get_param(add, 0);
    if (!param || api::il2cpp_class_from_type(param) != s.tuple) return false;
    s.add = api::ResolveDeclaredInstance(s.list, "Add", "System.Void", {api::TypeName(param).c_str()});
    return s.construct && s.add && s.add == add;
}

struct Handle {
    uintptr_t id = 0;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle(Handle&& other) noexcept : id(std::exchange(other.id, 0)) {}
    ~Handle() { Reset(); }
    Object* Get() const { return id ? api::il2cpp_gchandle_get_target(id) : nullptr; }
    bool Reset(void* value = nullptr, bool strong = false) {
        auto next = value ? (strong ? api::il2cpp_gchandle_new : api::il2cpp_gchandle_new_weakref)(
            static_cast<Object*>(value), false) : 0;
        if (value && !next) return false;
        if (id) api::il2cpp_gchandle_free(id);
        id = next;
        return id != 0;
    }
};

struct Item {
    int32_t kind;
    String* text;
};
using Rows = std::vector<Item>;

bool ReadRows(Object* list, Rows& rows) {
    void* array = nullptr;
    int32_t count = 0;
    if (!list || list->klass != schema.list || !metadata::ReadListHeader(list, schema.tuple, &array, &count) ||
        count < 1 || count > 512 || api::il2cpp_array_element_size(static_cast<Il2CppArray*>(array)->klass) != schema.stride)
        return false;
    auto data = static_cast<const unsigned char*>(metadata::ArrayData(array));
    if (reinterpret_cast<uintptr_t>(data) % schema.alignment) return false;
    for (int i = 0; i < count; ++i, data += schema.stride) {
        Item row;
        std::memcpy(&row.kind, data + schema.kind.offset, sizeof(row.kind));
        std::memcpy(&row.text, data + schema.text.offset, sizeof(row.text));
        if ((row.kind != 0 && row.kind != 1) || !row.text || row.text->klass != schema.strings ||
            row.text->length < 0 || row.text->length > 4096) return false;
        rows.push_back(row);
    }
    return true;
}

bool MatchesItem(Object* list, size_t index, int kind, String* text) {
    void* array = nullptr;
    int32_t count = 0;
    if (!list || list->klass != schema.list || !metadata::ReadListHeader(list, schema.tuple, &array, &count) ||
        count <= 0 || count > 512 || index >= static_cast<size_t>(count) ||
        api::il2cpp_array_element_size(static_cast<Il2CppArray*>(array)->klass) != schema.stride) return false;
    auto data = static_cast<const unsigned char*>(metadata::ArrayData(array)) + index * schema.stride;
    Item actual;
    std::memcpy(&actual.kind, data + schema.kind.offset, sizeof(actual.kind));
    std::memcpy(&actual.text, data + schema.text.offset, sizeof(actual.text));
    return actual.kind == kind && actual.text == text;
}

bool NativeLayout(Object* controller, Object* list, Rows& rows) {
    if (!metadata::IsUnityObjectAlive(controller) || Read<Object*>(controller, schema.rows) != list ||
        !ReadRows(list, rows)) return false;
    void* array = nullptr;
    int32_t count = 0;
    if (!metadata::ReadListHeader(Read<Object*>(controller, schema.sizes), schema.integers, &array, &count) ||
        count != static_cast<int>(rows.size()) ||
        api::il2cpp_array_element_size(static_cast<Il2CppArray*>(array)->klass) != 4) return false;
    auto pitches = static_cast<const int32_t*>(metadata::ArrayData(array));
    for (int i = 0; i < count; ++i)
        if (pitches[i] != (rows[i].kind == 0 ? 32 : 24)) return false;
    return true;
}

struct Plan {
    modules::monster::Layout layout{};
    ui::DetailRow base;
    Object *named{}, *fallback{}, *stock{};
    int viewportHeight{};
    int wrapBudget{};
    float spacing{};
    int style{};

    const char* Prepare(Object* label, Object* p, const std::string& path, float driftScale = 1.0f) {
        const auto& l = metadata::Layout();
        if (p->klass != schema.uiPanel) return "rejected-panel-type";
        Vec4 range{};
        std::memcpy(&range, clip.ConstPtr<Vec4>(p), sizeof(range));
        const float width = range.z, height = range.w;
        if (!std::isfinite(width) || width < 100 || width > 4096 || !std::isfinite(height) ||
            height < 24 || height > 4096) return "rejected-viewport";
        viewportHeight = static_cast<int>(height);
        stock = static_cast<Object*>(ui::OriginalFace(label));
        if (stock && unity::fonts::Glyph(stock, u'A') != 1) stock = nullptr;
        auto cfg = config::Snapshot();
        data::TextSetting rule;
        if (cfg.enable_text_settings) data::TranslationStore::Instance().GetTextSetting(path, rule);
        if (!stock || !unity::fonts::Generation()) return "rejected-font";
        auto candidates = unity::fonts::Select(rule.font, true);
        named = static_cast<Object*>(candidates.named);
        fallback = static_cast<Object*>(candidates.base);
        base.stock = stock;
        base.generation = candidates.generation;
        if (!metadata::IsUnityObjectAlive(label)) return "label-lost";
        const int origSize = Read<int>(label, l.uiLabel_fontSize);
        const bool hasExplicitSize = rule.hasFontSize || rule.hasFontSizeDelta ||
                                     (rule.hasFontSizeScale && rule.fontSizeScale != 1.0f);
        const int nativeDefault = (origSize >= 8 && origSize <= 48) ? origSize : policy::kDefaultFontSize;
        int size = hasExplicitSize ? rule.EffectiveSize(nativeDefault) : nativeDefault;
        if (rule.hasFontSize && rule.fontSize < 16 && nativeDefault >= 16) {
            size = nativeDefault;
        }
        const bool fractional = Read<bool>(label, useFloat);
        spacing = rule.hasSpacingX ? rule.spacingX :
            fractional ? Read<float>(label, floatX) : Read<int>(label, l.uiLabel_spacingX);
        const float spacingY = rule.hasSpacingY ? rule.spacingY :
            fractional ? Read<float>(label, floatY) : Read<int>(label, l.uiLabel_spacingY);
        style = Read<int>(label, fontStyle);

        int usableW = 0;
        float posX = 0.0f, scaleX = 1.0f;
        if (pivot && ComputePanelRelativeX(label, p, posX, scaleX)) {
            const float softX = clipSoftness ? Read<Vec2>(p, clipSoftness).x : 0.0f;
            const int pv = Read<int>(label, pivot, -1);
            usableW = policy::UsableWidth(range.x, width, softX, pv, posX, scaleX);
        }
        layout = usableW > 0 ? policy::FitWidth(usableW, size, spacingY)
                             : policy::Fit(static_cast<int>(width), size, spacingY);
        if (!layout.width || !std::isfinite(spacing) || std::abs(spacing) > 16 || style < 0 || style > 3)
            return "rejected-metrics";
        const float safeDrift = (std::isfinite(driftScale) && driftScale >= 1.0f && driftScale <= 2.5f)
                                    ? driftScale
                                    : 1.0f;
        wrapBudget = std::max(120, static_cast<int>(std::floor((layout.width - 8) / safeDrift)));
        base.skill = true;
        base.nativeSize = origSize;
        base.nativeX = spacing;
        base.nativeY = spacingY;
        base.fontStyle = style;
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
        s.overflow = 1; // ClampContent
        s.maxLines = 1;
        s.alignment = 1;
        return nullptr;
    }

    std::vector<policy::Row> Wrap(const std::string& text) const {
        Metrics faces[] = {{named, base.setting.fontSize, style, spacing, {}},
                           {fallback, base.setting.fontSize, style, spacing, {}},
                           {stock, base.setting.fontSize, style, spacing, {}}};
        Metrics* metrics = nullptr;
        auto prepare = [&](int index, std::u16string_view line) {
            metrics = &faces[index];
            auto source = std::u16string(line) + u" ";
            if (!metrics->font || base.generation != unity::fonts::Generation() ||
                !unity::fonts::CoversLabel(metrics->font, utf::Utf16ToUtf8(source)) ||
                !metrics->Prepare(source)) return false;
            for (auto ch : source)
                if (metrics->Measure(ch) <= 0) return false;
            return true;
        };
        return policy::Wrap(utf::Utf8ToUtf16(text), wrapBudget,
            [&](bool original, std::u16string_view line) { return prepare(original ? 2 : 0, line); },
            [&](char16_t c) { return metrics->Measure(c); },
            [&](bool, std::u16string_view line) { return prepare(1, line); });
    }
};

using Styles = std::unordered_map<size_t, ui::DetailRow>;

// The list owns its input strings. The pool owns the plates and can recycle
// one for a different row (including a title) on every scroll.
struct Sample {
    Handle plate;
    size_t index{};

    bool Owns(void* label) const {
        auto owner = plate.Get();
        return metadata::IsUnityObjectAlive(owner) && Read<Object*>(owner, schema.label) == label;
    }
};

struct Popup {
    Handle controller, original, replacement, firstSplit, stockRoot;
    Plan firstPlan;
    unsigned epoch = 0;
    bool failed = false, warned = false;
    std::unordered_map<Object*, Sample> samples;
    Styles styles;
    std::string description;
    Rows rows, nativeRows;
    std::chrono::steady_clock::time_point layoutDeadline{};

    bool LayoutPending() const { return layoutDeadline != std::chrono::steady_clock::time_point{}; }
    int probeCount = 0;
    bool sawSplit = false;
    bool driftRetried = false;
    bool pendingDriftRebuild = false;
    float driftScale = 1.0f;
    const char* missing = "sample-missing";

    bool OwnsList() const {
        auto owner = controller.Get();
        auto list = replacement.id ? replacement.Get() : original.Get();
        return list && metadata::IsUnityObjectAlive(owner) && Read<Object*>(owner, schema.rows) == list;
    }

    Sample* Capture(Object* plate, Object* label, String* text) {
        if (!OwnsList()) {
            missing = "list-mismatch";
            return nullptr;
        }
        auto item = std::find_if(rows.begin(), rows.end(),
            [text](Item row) { return row.kind == 1 && row.text == text; });
        if (item == rows.end() || std::find_if(item + 1, rows.end(),
                [text](Item row) { return row.kind == 1 && row.text == text; }) != rows.end()) {
            missing = "tuple-mismatch";
            return nullptr;
        }
        auto& sample = samples[label];
        if (sample.plate.Get() != plate && !sample.plate.Reset(plate)) {
            missing = "plate-handle-failed";
            return nullptr;
        }
        sample.index = static_cast<size_t>(item - rows.begin());
        return &sample;
    }

    void Retire() {
        auto previous = std::exchange(samples, {});
        auto revision = ++epoch;
        probeCount = 0;
        failed = false;
        for (auto& [label, sample] : previous)
            if (revision == epoch && !samples.count(label) && sample.Owns(label)) ui::ReleaseDetailRow(label);
    }

    void Clear() {
        styles.clear();
        rows.clear();
        nativeRows.clear();
        description.clear();
        controller.Reset();
        original.Reset();
        replacement.Reset();
        firstSplit.Reset();
        missing = "sample-missing";
        layoutDeadline = {};
        probeCount = 0;
        sawSplit = false;
        driftRetried = false;
        pendingDriftRebuild = false;
        driftScale = 1.0f;
        firstPlan = {};
        stockRoot.Reset();
        warned = false;
        Retire();
    }
};
thread_local Popup popup;
thread_local bool uiThread = false, collecting = false, busy = false;
thread_local unsigned events = 0;

void Trace(const char* stage, size_t count = 0) {
    if (events < 64) {
        ++events;
        log::Debug("[Skill] %s count=%zu", stage, count);
    }
}

bool Active() {
    return uiThread && modules::Builtins().SkillStatus() == modules::Health::Ready &&
           ui::CanPositionRows() && config::Snapshot().enable_ui_translation;
}

struct Replacement {
    Object* list = api::il2cpp_object_new(schema.list);
    Root root{list};
    Rows expected;
    Styles styles;
    std::vector<std::string> outputs;
    int contentHeight = 0;

    bool Append(Item row, const ui::DetailRow* style = nullptr) {
        if (!row.text || row.text->klass != schema.strings || expected.size() >= 512) return false;
        Root textRoot(row.text);
        alignas(16) unsigned char storage[32]{};
        std::memcpy(storage + schema.kind.offset, &row.kind, sizeof(row.kind));
        std::memcpy(storage + schema.text.offset, &row.text, sizeof(row.text));
        void* args[] = {storage};
        if (!textRoot.handle || !InvokeVoid(schema.add, list, args)) return false;
        expected.push_back(row);
        contentHeight += row.kind == 0 ? 32 : 24;
        if (style) styles.emplace(expected.size() - 1, *style);
        return true;
    }

    bool Block(const Plan& plan, std::vector<policy::Row>& rows, const std::string& translated) {
        const auto start = expected.size();
        auto pad = [&](int slots) {
            while (expected.size() < start + slots)
                if (!Append({1, api::Utf8ToString(" ")})) return false;
            return true;
        };
        int index = 0;
        for (auto& row : rows) {
            if (!pad(plan.layout.Slot(index))) return false;
            auto style = plan.base;
            style.face = row.stock ? plan.stock : row.face == policy::Face::Named ? plan.named : plan.fallback;
            style.role = row.stock ? "stock" : row.face == policy::Face::Named ? "named" : "base";
            style.measuredWidth = row.measuredWidth;
            style.setting.offsetY = -plan.layout.Inset(index) - (plan.layout.pitch - 24) * 0.5f;
            if (!Append({1, api::Utf8ToString(utf::Utf16ToUtf8(row.text))}, &style)) return false;
            ++index;
        }
        outputs.push_back(translated);
        return pad(plan.layout.Slots(index));
    }
};

bool Same(const Rows& a, const Rows& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
        [](Item x, Item y) { return x.kind == y.kind && x.text == y.text; });
}

void RestoreNative(Object* previous = nullptr) {
    auto controller = popup.controller.Get();
    auto original = popup.original.Get();
    auto owns = [&] {
        return controller && controller == popup.controller.Get() && metadata::IsUnityObjectAlive(controller) &&
               (popup.OwnsList() || (previous && Read<Object*>(controller, schema.rows) == previous));
    };
    if (original && popup.replacement.id && owns()) {
        popup.styles.clear();
        popup.pendingDriftRebuild = false;
        popup.rows = popup.nativeRows;
        auto revision = popup.epoch + 1;
        popup.Retire();
        if (revision != popup.epoch) return;
        Rows source;
        if (owns() && ReadRows(original, source) && Same(source, popup.nativeRows)) {
            popup.replacement.Reset();
            void* args[] = {original};
            Rows restored;
            if (!InvokeVoid(schema.init, controller, args) || !NativeLayout(controller, original, restored) ||
                !Same(restored, popup.nativeRows)) log::Warn("[Skill] Failed to restore native list");
            if (revision != popup.epoch) return;
        } else if (owns()) log::Warn("[Skill] Original rows changed, declining restore");
    }
    popup.Clear();
}

bool Rebuild(Object* controller, const Plan& plan) {
    auto revision = popup.epoch;
    const auto native = popup.nativeRows.empty() ? popup.rows : popup.nativeRows;
    Rows desc;
    if (native.empty() || native.front().kind != 0) return false;
    if (!popup.description.empty() && !policy::EffectTitle(api::StringToUtf8(native.front().text))) {
        if (!ReadRows(popup.firstSplit.Get(), desc) || desc.size() >= native.size()) return false;
        for (size_t i = 0; i < desc.size(); ++i)
            if (desc[i].kind != 1 || native[i+1].kind != 1 || desc[i].text != native[i+1].text) return false;
    }
    Trace("description-rows", desc.size());
    Replacement out;
    if (!out.root.handle || !InvokeVoid(schema.construct, out.list, nullptr)) return false;
    for (size_t i = 0; i < native.size();) {
        auto row = native[i];
        std::string translated;
        size_t end = i + 1;
        if (i == 1 && !desc.empty()) {
            translated = popup.description;
            end = i + desc.size();
        } else if (row.kind == 1 && i && native[i-1].kind == 0 &&
                   policy::EffectTitle(api::StringToUtf8(native[i-1].text))) {
            std::vector<std::string> lines;
            end = i;
            while (end < native.size() && native[end].kind == 1)
                lines.push_back(api::StringToUtf8(native[end++].text));
            auto key = policy::EffectKey(lines);
            if (key.empty() || !utf::ContainsJapanese(key) || !ui::TranslateSkill(key, translated) ||
                translated.size() > modules::UiRegex::MaxBytes || utf::ContainsJapanese(translated) ||
                !text::HasBalancedFormatBraces(translated) || !text::PlaceholderParityOk(key, translated) ||
                text::HasIntroducedPlaceholder(key, translated)) translated.clear();
            Trace(translated.empty() ? "effect-miss" : "effect-hit", key.size());
        }
        auto wrapped = plan.Wrap(translated);
        if (!translated.empty()) Trace(wrapped.empty() ? "wrap-failed" : "wrapped", wrapped.size());
        if (!wrapped.empty()) {
            if (!out.Block(plan, wrapped, translated)) return false;
            i = end;
        } else {
            // Preserve exact native string identities on a miss or unavailable face.
            while (i < end)
                if (!out.Append(native[i++])) return false;
        }
    }
    if (out.outputs.empty()) return false;
    if (out.contentHeight > plan.viewportHeight
        && !out.Append({1, api::Utf8ToString(" ")})) return false;
    Rows staged, current;
    Object* expectedList = popup.replacement.id ? popup.replacement.Get() : popup.original.Get();
    Rows original;
    if (revision != popup.epoch || !ReadRows(out.list, staged) || !Same(staged, out.expected) ||
        !ReadRows(popup.original.Get(), original) || !Same(original, popup.nativeRows) ||
        !NativeLayout(controller, expectedList, current) || !Same(current, popup.rows) || !Active() ||
        plan.base.generation != unity::fonts::Generation() || !popup.replacement.Reset(out.list, true)) return false;
    popup.styles.swap(out.styles);
    popup.rows.swap(out.expected);
    popup.Retire();
    if (++revision != popup.epoch) return false;
    void* args[] = {out.list};
    Rows actual;
    if (!metadata::IsUnityObjectAlive(controller) || Read<Object*>(controller, schema.rows) != expectedList ||
        !InvokeVoid(schema.init, controller, args) || popup.failed || !Active() ||
        !NativeLayout(controller, out.list, actual) || !Same(actual, popup.rows)) {
        Trace("rollback");
        if (revision == popup.epoch) RestoreNative(expectedList);
        return false;
    }
    if (revision != popup.epoch) return false;
    for (const auto& output : out.outputs) data::TranslationStore::Instance().RecordTranslatedOutput(output);
    Trace("applied", actual.size());
    return true;
}

void TryLayout() {
    if (!popup.LayoutPending() || busy || collecting) return;
    if (!Active() || !popup.OwnsList()) {
        popup.Clear();
        return;
    }
    if (popup.driftRetried) {
        busy = true;
        popup.layoutDeadline = {};
        auto plan = popup.firstPlan;
        plan.wrapBudget = std::max(120, static_cast<int>(std::floor((plan.layout.width - 8) / popup.driftScale)));
        Trace("wrap-width", plan.wrapBudget);
        if (!Rebuild(popup.controller.Get(), plan)) Trace("retry-failed");
        busy = false;
        return;
    }
    // v330 passes Item2 directly to Initialize, but SetText formats it and
    // may also reuse an equal mText. Only the input has tuple identity.
    Object *label = nullptr, *viewport = nullptr;
    size_t live = 0, equal = 0;
    bool samePointer = false;
    for (auto& [candidate, sample] : popup.samples) {
        if (!sample.Owns(candidate) || !metadata::IsUnityObjectAlive(candidate) ||
            sample.index >= popup.rows.size()) continue;
        ++live;
        auto current = Read<String*>(candidate, metadata::Layout().uiLabel_text);
        auto input = popup.rows[sample.index].text;
        if (!api::StringsEqual(input, current) || !input->length) continue;
        ++equal;
        viewport = Read<Object*>(candidate, panel);
        if (!metadata::IsUnityObjectAlive(viewport)) continue;
        label = candidate;
        samePointer = input == current;
        break;
    }
    if (!label && std::chrono::steady_clock::now() < popup.layoutDeadline) return;

    busy = true;
    popup.layoutDeadline = {};
    if (!label) {
        Trace(!live ? popup.missing : !equal ? "text-mismatch" : "panel-null", live);
    } else {
        ui::LabelScope guard(label);
        auto path = ui::HierarchyPath(label);
        if (events < 64) {
            ++events;
            log::Debug("[Skill] live-plate text=%s path=%s", samePointer ? "same-pointer" : "equal-value",
                       path.empty() ? "<unavailable>" : path.c_str());
        }
        Plan plan;
        if (auto reason = plan.Prepare(label, viewport, path, popup.driftScale)) Trace(reason);
        else if (guard.Current() && popup.stockRoot.Reset(plan.stock, true)) {
            popup.firstPlan = plan;
            Trace("wrap-width", plan.wrapBudget);
            if (!Rebuild(popup.controller.Get(), plan)) Trace("native-rows");
        }
    }
    busy = false;
}

void Display(Object* self, Method method) {
    if (uiThread && (busy || collecting) && popup.controller.id) popup.Clear();
    if (busy || collecting || !Active() || !self || self->klass != schema.dialog ||
        !metadata::IsUnityObjectAlive(self)) return display(self, method);
    auto controller = Read<Object*>(self, schema.owner);
    if (!controller || controller->klass != schema.controller || !metadata::IsUnityObjectAlive(controller))
        return display(self, method);
    collecting = true;
    popup.Clear();
    popup.controller.Reset(controller);
    {
        ui::ScopedConstTextSuppression suppressConstText;
        display(self, method);
    }
    collecting = false;
    if (!popup.LayoutPending()) popup.Clear();
    else TryLayout();
}

// Optimized callers need not preserve the unused receiver. Forward it unchanged.
Object* Split(void* opaque, String* input, Method method) {
    if (!collecting || popup.sawSplit || !Active()) return split(opaque, input, method);
    popup.sawSplit = true;
    if (input && input->klass == schema.strings && input->length > 0 && input->length <= 4096 &&
        config::Snapshot().enable_master_translation) {
        auto source = api::StringToUtf8(input);
        auto& store = data::TranslationStore::Instance();
        if (!utf::ContainsJapanese(source) && (store.WasTranslatedOutput(source) ||
            store.IsMonsterTranslation(source, true))) popup.description = std::move(source);
    }
    auto result = split(opaque, input, method);
    if (!popup.description.empty()) popup.firstSplit.Reset(result, true);
    return result;
}

void Initialize(Object* self, Object* list, Method method) {
    if (!uiThread || busy || !self || self != popup.controller.Get()) return initialize(self, list, method);
    if (!collecting || !Active() || popup.original.id || !popup.original.Reset(list, true) ||
        !ReadRows(list, popup.rows)) {
        popup.Clear();
        return initialize(self, list, method);
    }
    initialize(self, list, method);
    Rows checked;
    if (!NativeLayout(self, list, checked) || !Same(checked, popup.rows)) {
        Trace("rejected-native-layout");
        popup.Clear();
        return;
    }
    popup.nativeRows = popup.rows;
    // Panel callbacks can run several times per frame while the dialog opens.
    popup.layoutDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    Trace("native-layout", checked.size());
}

void Plate(Object* self, int32_t kind, String* text, Method method) {
    if (!uiThread || !self || self->klass != schema.plate || !metadata::IsUnityObjectAlive(self))
        return plateInit(self, kind, text, method);
    auto label = Read<Object*>(self, schema.label);
    if (!metadata::IsUnityObjectAlive(label) || label->klass != metadata::Layout().customUILabelClass) {
        if (kind == 1) popup.missing = "label-missing";
        return plateInit(self, kind, text, method);
    }
    const auto revision = popup.epoch;
    auto identity = metadata::GetUnityCachedPtr(self);
    auto sample = popup.controller.id && kind == 1 && text && Active() ? popup.Capture(self, label, text) : nullptr;
    if (!sample) popup.samples.erase(label);
    const size_t index = sample ? sample->index : popup.rows.size();
    const bool styled = popup.styles.count(index) != 0;
    const auto style = styled ? popup.styles.at(index) : ui::DetailRow{};
    auto expected = styled ? api::StringToUtf8(text) : std::string{};
    ui::LabelScope guard(label, true);
    plateInit(self, kind, text, method);
    if (!styled || revision != popup.epoch || !guard.Current()) return;
    auto owns = [&] {
        if (!Active() || revision != popup.epoch || !popup.OwnsList() ||
            metadata::GetUnityCachedPtr(self) != identity || Read<Object*>(self, schema.label) != label ||
            !popup.samples.count(label) || popup.samples.at(label).index != index ||
            popup.samples.at(label).plate.Get() != self) return false;
        return MatchesItem(popup.replacement.Get(), index, kind, text);
    };
    auto result = ui::CommitDetailRow(label, guard, expected, style, owns);
    if (revision != popup.epoch || result.superseded) return;
    if (!result.finalSize) {
        popup.failed = true;
        return;
    }
    const int written = style.setting.fontSize;
    if (written > 0 && result.finalSize > written) {
        float ratio = static_cast<float>(result.finalSize) / written;
        if (!popup.driftRetried && std::isfinite(ratio) && ratio <= 2.5f) {
            popup.driftRetried = popup.pendingDriftRebuild = true;
            popup.driftScale = ratio;
            log::Warn("[Skill] size-drift written=%d final=%d scale=%.3f", written, result.finalSize, ratio);
        } else if (!popup.pendingDriftRebuild && !popup.warned) {
            popup.warned = true;
            log::Warn("[Skill] persistent or unsupported drift written=%d final=%d", written, result.finalSize);
        }
    }
    if (popup.probeCount < 4) {
        ++popup.probeCount;
        EmitDetailProbe("Skill", label, style, result, index, popup.driftRetried && !popup.pendingDriftRebuild ? 2 : 1);
    }
}
}  // namespace

bool Installed() { return installed.load(std::memory_order_acquire); }

bool IsDetailLabel(void* label) {
    if (!uiThread || popup.samples.empty()) return false;
    auto it = popup.samples.find(static_cast<Object*>(label));
    return it != popup.samples.end() && it->second.Owns(label) && popup.OwnsList() && Active();
}

void PanelTick() {
    if (!Installed()) return;
    uiThread = true;
    if (busy || collecting || !popup.controller.id) return;
    if (!popup.OwnsList() || !Active() || popup.failed ||
        (popup.replacement.id && popup.firstPlan.base.generation != unity::fonts::Generation())) {
        busy = true;
        RestoreNative();
        busy = false;
        return;
    }
    if (popup.pendingDriftRebuild) {
        popup.pendingDriftRebuild = false;
        popup.layoutDeadline = std::chrono::steady_clock::now();
        return TryLayout();
    }
    if (popup.LayoutPending()) TryLayout();
}

void Install() {
    if (!ResolveSchema()) {
        log::Debug("[Skill] Missing or inconsistent JP 330 tuple, list, plate or font metadata");
        return;
    }
    const auto list = schema.listName.c_str();
    Binding hooks[] = {
        Candidate(schema.dialog, "display", "System.Void", {}, Display, display),
        Candidate(schema.dialog, "stringToLineStringList", list, {"System.String"}, Split, split),
        Candidate(schema.controller, "Initialize", "System.Void", {list}, Initialize, initialize),
        Candidate(schema.plate, "Initialize", "System.Void", {schema.enumName.c_str(), "System.String"},
                  Plate, plateInit)
    };
    for (auto& h : hooks) {
        if (!h.target || platform::FunctionSpan(h.target) < 16) {
            log::Debug("[Skill] Rejected target %s", h.name);
            return;
        }
        for (auto prev = hooks; prev != &h; ++prev)
            if (prev->target == h.target) return;
    }
    schema.init = hooks[2].method;
    for (auto& h : hooks) {
        if (!hook::Install(h.target, h.detour, h.original, h.name) || !*h.original) {
            log::Warn("[Skill] Partial install at %s, pass through", h.name);
            return;
        }
    }
    log::Debug("[Skill] verified stride=%d enum=%zu text=%zu", schema.stride, schema.kind.offset,
               schema.text.offset);
    installed.store(true, std::memory_order_release);
}
}  // namespace eris::hooks::skill
