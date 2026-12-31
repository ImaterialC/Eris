#include "data/text_settings.h"

#include "core/logger.h"
#include "core/text_utils.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

#include "yyjson.h"

namespace eris::data {

int32_t TextSetting::EffectiveSize(int32_t original) const {
    double size = hasFontSize ? fontSize : static_cast<double>(original);
    if (!hasFontSize && hasFontSizeScale && std::isfinite(fontSizeScale))
        size = std::trunc(size * fontSizeScale);
    if (hasFontSizeDelta) size += fontSizeDelta;
    return static_cast<int32_t>(std::clamp(size, 8.0, 512.0));
}

namespace {

int32_t ParseOverflowValue(yyjson_val* v) {
    if (yyjson_is_int(v)) return static_cast<int32_t>(yyjson_get_sint(v));
    if (!yyjson_is_str(v)) return 0;
    const std::string s = text::ToLowerAscii(std::string_view(yyjson_get_str(v), yyjson_get_len(v)));
    if (s == "shrinkcontent" || s == "shrink") return 0;
    if (s == "clampcontent" || s == "clamp") return 1;
    if (s == "resizefreely" || s == "freely") return 2;
    if (s == "resizeheight" || s == "height") return 3;
    if (s == "scalingwidth" || s == "width") return 4;
    return static_cast<int32_t>(std::strtol(s.c_str(), nullptr, 10));
}

int32_t ParseAlignmentValue(yyjson_val* v) {
    if (yyjson_is_int(v)) return static_cast<int32_t>(yyjson_get_sint(v));
    if (!yyjson_is_str(v)) return 0;
    const std::string s = text::ToLowerAscii(std::string_view(yyjson_get_str(v), yyjson_get_len(v)));
    if (s == "automatic" || s == "auto") return 0;
    if (s == "left") return 1;
    if (s == "center") return 2;
    if (s == "right") return 3;
    if (s == "justified") return 4;
    return static_cast<int32_t>(std::strtol(s.c_str(), nullptr, 10));
}

bool ParseBoolValue(yyjson_val* v) {
    if (yyjson_is_bool(v)) return yyjson_get_bool(v);
    if (yyjson_is_int(v)) return yyjson_get_sint(v) != 0;
    if (yyjson_is_str(v)) {
        const std::string s = text::ToLowerAscii(std::string_view(yyjson_get_str(v), yyjson_get_len(v)));
        return s == "true" || s == "1" || s == "yes";
    }
    return false;
}

bool ReadNumberAsFloat(yyjson_val* v, float& out) {
    if (!v) return false;
    if (yyjson_is_real(v) || yyjson_is_int(v)) {
        out = static_cast<float>(yyjson_get_num(v));
        return true;
    }
    return false;
}

bool ReadNumberAsInt(yyjson_val* v, int32_t& out) {
    if (!v) return false;
    if (yyjson_is_int(v)) {
        out = static_cast<int32_t>(yyjson_get_sint(v));
        return true;
    }
    if (yyjson_is_real(v)) {
        out = static_cast<int32_t>(yyjson_get_real(v));
        return true;
    }
    return false;
}

TextSetting ParseSettingObject(yyjson_val* obj) {
    TextSetting s;
    yyjson_val* v = nullptr;

    if ((v = yyjson_obj_get(obj, "font")) && yyjson_is_str(v)) {
        s.font.assign(yyjson_get_str(v), yyjson_get_len(v));
    }
    if ((v = yyjson_obj_get(obj, "font_size")) && ReadNumberAsInt(v, s.fontSize)) {
        s.hasFontSize = true;
    }
    if ((v = yyjson_obj_get(obj, "font_size_scale")) && ReadNumberAsFloat(v, s.fontSizeScale)) {
        s.hasFontSizeScale = true;
    }
    if ((v = yyjson_obj_get(obj, "font_size_delta")) && ReadNumberAsInt(v, s.fontSizeDelta)) {
        s.hasFontSizeDelta = true;
    }
    if ((v = yyjson_obj_get(obj, "overflow"))) {
        s.overflow = ParseOverflowValue(v);
        s.hasOverflow = true;
    }
    if ((v = yyjson_obj_get(obj, "max_lines")) && ReadNumberAsInt(v, s.maxLines)) {
        s.hasMaxLines = true;
    }
    if ((v = yyjson_obj_get(obj, "alignment"))) {
        s.alignment = ParseAlignmentValue(v);
        s.hasAlignment = true;
    }
    if ((v = yyjson_obj_get(obj, "offset_x")) && ReadNumberAsFloat(v, s.offsetX)) {
        s.hasOffsetX = true;
    }
    if ((v = yyjson_obj_get(obj, "offset_y")) && ReadNumberAsFloat(v, s.offsetY)) {
        s.hasOffsetY = true;
    }
    if ((v = yyjson_obj_get(obj, "width")) && ReadNumberAsInt(v, s.width)) {
        s.hasWidth = true;
    }
    if ((v = yyjson_obj_get(obj, "width_scale")) && ReadNumberAsFloat(v, s.widthScale)) {
        s.hasWidthScale = true;
    }
    if ((v = yyjson_obj_get(obj, "height")) && ReadNumberAsInt(v, s.height)) {
        s.hasHeight = true;
    }
    if ((v = yyjson_obj_get(obj, "height_scale")) && ReadNumberAsFloat(v, s.heightScale)) {
        s.hasHeightScale = true;
    }
    if ((v = yyjson_obj_get(obj, "spacing_x")) && ReadNumberAsInt(v, s.spacingX)) {
        s.hasSpacingX = true;
    }
    if ((v = yyjson_obj_get(obj, "spacing_y")) && ReadNumberAsInt(v, s.spacingY)) {
        s.hasSpacingY = true;
    }
    if ((v = yyjson_obj_get(obj, "ellipsis"))) {
        s.ellipsis = ParseBoolValue(v);
        s.hasEllipsis = true;
    }
    return s;
}

void OverlaySetting(const TextSetting& src, TextSetting& dst) {
    if (!src.font.empty()) dst.font = src.font;
    if (src.hasFontSize || src.hasFontSizeScale)
        dst.hasFontSize = dst.hasFontSizeScale = false;
    if (src.hasFontSize) { dst.fontSize = src.fontSize; dst.hasFontSize = true; }
    if (src.hasFontSizeScale) { dst.fontSizeScale = src.fontSizeScale; dst.hasFontSizeScale = true; }
    if (src.hasFontSizeDelta) { dst.fontSizeDelta = src.fontSizeDelta; dst.hasFontSizeDelta = true; }
    if (src.hasOverflow) { dst.overflow = src.overflow; dst.hasOverflow = true; }
    if (src.hasMaxLines) { dst.maxLines = src.maxLines; dst.hasMaxLines = true; }
    if (src.hasAlignment) { dst.alignment = src.alignment; dst.hasAlignment = true; }
    if (src.hasOffsetX) { dst.offsetX = src.offsetX; dst.hasOffsetX = true; }
    if (src.hasOffsetY) { dst.offsetY = src.offsetY; dst.hasOffsetY = true; }
    if (src.hasWidth) { dst.width = src.width; dst.hasWidth = true; }
    if (src.hasWidthScale) { dst.widthScale = src.widthScale; dst.hasWidthScale = true; }
    if (src.hasHeight) { dst.height = src.height; dst.hasHeight = true; }
    if (src.hasHeightScale) { dst.heightScale = src.heightScale; dst.hasHeightScale = true; }
    if (src.hasSpacingX) { dst.spacingX = src.spacingX; dst.hasSpacingX = true; }
    if (src.hasSpacingY) { dst.spacingY = src.spacingY; dst.hasSpacingY = true; }
    if (src.hasEllipsis) { dst.ellipsis = src.ellipsis; dst.hasEllipsis = true; }
}

std::vector<std::string_view> SplitSegments(std::string_view path) {
    std::vector<std::string_view> segs;
    size_t start = 0;
    while (start < path.size()) {
        size_t slash = path.find('/', start);
        if (slash == std::string_view::npos) {
            if (start < path.size()) segs.push_back(path.substr(start));
            break;
        }
        if (slash > start) segs.push_back(path.substr(start, slash - start));
        start = slash + 1;
    }
    return segs;
}

bool WildcardPathMatches(std::string_view pattern, std::string_view path) {
    if (pattern == "*" || pattern == "**" || pattern == path) return true;
    const auto patSegs = SplitSegments(pattern);
    const auto pathSegs = SplitSegments(path);

    size_t pi = 0;
    size_t si = 0;
    size_t starPi = std::string_view::npos;
    size_t starSi = 0;

    while (si < pathSegs.size()) {
        if (pi < patSegs.size() && patSegs[pi] == "**") {
            starPi = pi++;
            starSi = si;
        } else if (pi < patSegs.size() && (patSegs[pi] == "*" || patSegs[pi] == pathSegs[si])) {
            ++pi;
            ++si;
        } else if (starPi != std::string_view::npos) {
            pi = starPi + 1;
            si = ++starSi;
        } else {
            return false;
        }
    }
    while (pi < patSegs.size() && patSegs[pi] == "**") {
        ++pi;
    }
    return pi == patSegs.size();
}

}  // namespace

void TextSettings::Clear() {
    global_ = TextSetting{};
    hasGlobal_ = false;
    entries_.clear();
}

bool TextSettings::LoadFromJson(std::string_view jsonText, std::string* outError) {
    Clear();
    yyjson_read_err err{};
    yyjson_doc* doc = yyjson_read_opts(
        const_cast<char*>(jsonText.data()),
        jsonText.size(),
        YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS,
        nullptr,
        &err);
    if (!doc) {
        if (outError) *outError = err.msg ? err.msg : "Invalid JSON";
        return false;
    }

    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!root || !yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        if (outError) *outError = "Root JSON value must be an object";
        return false;
    }

    yyjson_obj_iter iter = yyjson_obj_iter_with(root);
    yyjson_val* key = nullptr;
    while ((key = yyjson_obj_iter_next(&iter)) != nullptr) {
        yyjson_val* val = yyjson_obj_iter_get_val(key);
        if (!val || !yyjson_is_obj(val)) continue;

        std::string keyStr(yyjson_get_str(key), yyjson_get_len(key));
        TextSetting setting = ParseSettingObject(val);
        if (keyStr == "global" || keyStr == "*") {
            global_ = std::move(setting);
            hasGlobal_ = true;
        } else {
            Entry e;
            const auto segs = SplitSegments(keyStr);
            bool hasMulti = false;
            bool hasSingle = false;
            for (const auto seg : segs) {
                if (seg == "**") {
                    hasMulti = true;
                } else if (seg == "*") {
                    hasSingle = true;
                }
            }
            if (hasMulti) {
                e.kind = PatternKind::MultiWildcard;
            } else if (hasSingle || keyStr.find('*') != std::string::npos) {
                e.kind = PatternKind::SingleWildcard;
            } else {
                e.kind = PatternKind::Exact;
            }
            e.pattern = std::move(keyStr);
            e.setting = std::move(setting);
            entries_.push_back(std::move(e));
        }
    }

    yyjson_doc_free(doc);
    return true;
}

bool TextSettings::LoadFromFile(const std::string& filePath) {
    std::ifstream file(filePath, std::ios::binary);
    if (!file.is_open()) {
        Clear();
        return false;
    }
    std::ostringstream ss;
    ss << file.rdbuf();
    std::string err;
    if (!LoadFromJson(ss.str(), &err)) {
        log::Warn("[TextSettings] Failed to parse '%s': %s", filePath.c_str(), err.c_str());
        return false;
    }
    log::Info("[TextSettings] Loaded %zu rules from '%s' (global=%d).",
              entries_.size(), filePath.c_str(), hasGlobal_ ? 1 : 0);
    return true;
}

bool FitTranslatedLabel(TextSetting& s, std::string_view path, int width, int height,
                        int overflow, int maxLines) {
    if (s.hasOverflow || width <= 0 || height <= 0 || path.find("PartsMonsterDetailTextPlate/") != path.npos)
        return false;
    auto ends = [&](std::string_view suffix) {
        return path.size() >= suffix.size() && path.substr(path.size() - suffix.size()) == suffix;
    };
    constexpr std::string_view talent = "/FilterTab/TabButton_Talent_";
    auto pos = path.find(talent);
    bool element = path.find("ViewUnitTop/") != path.npos && pos != path.npos &&
                   path.size() == pos + talent.size() + 7 && ends("/Label") &&
                   path[pos + talent.size()] >= '1' && path[pos + talent.size()] <= '5';
    bool shop = path.find("ViewShop/") != path.npos && path.find("/TabPos/") != path.npos &&
                path.find("/TabButton_") != path.npos &&
                (ends("/State_Normal/Label") || ends("/State_Active/Label"));
    bool title = path.find("PartsStoryPlate/") != path.npos &&
                 (ends("/TitleObject/storyDetailLabel") || ends("/TitleObject/storyTitleLabel"));
    bool narrow = overflow == 1 && s.hasFontSize && maxLines == 1 && width <= 96 && height <= 36;
    if (!element && !shop && !(title && overflow == 1) && !narrow) return false;
    s.hasOverflow = true;
    s.overflow = 0; // ShrinkContent
    if (!s.hasMaxLines && (element || shop)) {
        s.hasMaxLines = true;
        s.maxLines = 1;
    }
    if (!s.hasSpacingX && (element || shop)) {
        s.hasSpacingX = true;
        s.spacingX = -1;
    }
    if (!s.hasEllipsis) {
        s.hasEllipsis = true;
        s.ellipsis = false;
    }
    return true;
}

bool TextSettings::GetSetting(std::string_view hierarchyPath, TextSetting& outSetting, std::string* matchedKey) const {
    if (matchedKey) *matchedKey = hasGlobal_ ? "global" : "";
    bool found = false;
    if (hasGlobal_) {
        outSetting = global_;
        found = true;
    } else {
        outSetting = TextSetting{};
    }

    if (hierarchyPath.empty()) return found;

    // Compose rules in strict specificity order: global -> "**" -> "*" -> exact.
    for (const auto& entry : entries_) {
        if (entry.kind == PatternKind::MultiWildcard && WildcardPathMatches(entry.pattern, hierarchyPath)) {
            OverlaySetting(entry.setting, outSetting);
            if (matchedKey) *matchedKey = entry.pattern;
            found = true;
        }
    }

    for (const auto& entry : entries_) {
        if (entry.kind == PatternKind::SingleWildcard && WildcardPathMatches(entry.pattern, hierarchyPath)) {
            OverlaySetting(entry.setting, outSetting);
            if (matchedKey) *matchedKey = entry.pattern;
            found = true;
        }
    }

    for (const auto& entry : entries_) {
        if (entry.kind == PatternKind::Exact && entry.pattern == hierarchyPath) {
            OverlaySetting(entry.setting, outSetting);
            if (matchedKey) *matchedKey = entry.pattern;
            found = true;
        }
    }

    return found;
}

std::string TextSettings::GetGlobalFontName() const {
    return hasGlobal_ ? global_.font : "";
}

bool TextSettings::HasAnySettings() const {
    return hasGlobal_ || !entries_.empty();
}

size_t TextSettings::RuleCount() const {
    return entries_.size();
}

}  // namespace eris::data
