#include "text_setting_mgr.h"
#include "font_mgr.h"
#include "config.h"
#include "json_utils.h"
#include "logger.h"
#include "platform.h"
#include <fstream>
#include <sstream>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <algorithm>
#include <cctype>
#include <filesystem>

namespace TextSettingManager {
    static std::mutex g_settingsMutex;
    static std::unordered_map<std::string, TextSetting> g_settings;
    static TextSetting g_globalSetting;
    static bool g_hasGlobalSetting = false;

    static int ParseOverflow(const std::string& str) {
        std::string s = str;
        for (char& c : s) c = (char)tolower((unsigned char)c);
        if (s == "shrinkcontent" || s == "shrink") return 0;
        if (s == "clampcontent" || s == "clamp") return 1;
        if (s == "resizefreely" || s == "freely") return 2;
        if (s == "resizeheight" || s == "height") return 3;
        if (s == "scalingwidth" || s == "width") return 4;
        try {
            return std::stoi(str);
        } catch (...) {
            return 0;
        }
    }

    static int ParseAlignment(const std::string& str) {
        std::string s = str;
        for (char& c : s) c = (char)tolower((unsigned char)c);
        if (s == "automatic" || s == "auto") return 0;
        if (s == "left") return 1;
        if (s == "center") return 2;
        if (s == "right") return 3;
        if (s == "justified") return 4;
        try {
            return std::stoi(str);
        } catch (...) {
            return 0;
        }
    }

    static bool ParseBool(const std::string& str) {
        std::string s = str;
        for (char& c : s) c = (char)tolower((unsigned char)c);
        return (s == "true" || s == "1" || s == "yes");
    }

    static void ParseSettingBlock(const std::string& block, TextSetting& out) {
        std::string val;

        val = JsonUtils::ExtractRawField(block, "font");
        if (!val.empty()) out.font = val;

        if (JsonUtils::ExtractIntField(block, "font_size", out.fontSize)) out.hasFontSize = true;
        if (JsonUtils::ExtractFloatField(block, "font_size_scale", out.fontSizeScale)) out.hasFontSizeScale = true;
        if (JsonUtils::ExtractIntField(block, "font_size_delta", out.fontSizeDelta)) out.hasFontSizeDelta = true;

        val = JsonUtils::ExtractRawField(block, "overflow");
        if (!val.empty()) {
            out.overflow = ParseOverflow(val);
            out.hasOverflow = true;
        }

        if (JsonUtils::ExtractIntField(block, "max_lines", out.maxLines)) out.hasMaxLines = true;

        val = JsonUtils::ExtractRawField(block, "alignment");
        if (!val.empty()) {
            out.alignment = ParseAlignment(val);
            out.hasAlignment = true;
        }

        if (JsonUtils::ExtractFloatField(block, "offset_x", out.offsetX)) out.hasOffsetX = true;
        if (JsonUtils::ExtractFloatField(block, "offset_y", out.offsetY)) out.hasOffsetY = true;
        if (JsonUtils::ExtractIntField(block, "width", out.width)) out.hasWidth = true;
        if (JsonUtils::ExtractFloatField(block, "width_scale", out.widthScale)) out.hasWidthScale = true;
        if (JsonUtils::ExtractIntField(block, "height", out.height)) out.hasHeight = true;
        if (JsonUtils::ExtractFloatField(block, "height_scale", out.heightScale)) out.hasHeightScale = true;
        if (JsonUtils::ExtractIntField(block, "spacing_x", out.spacingX)) out.hasSpacingX = true;
        if (JsonUtils::ExtractIntField(block, "spacing_y", out.spacingY)) out.hasSpacingY = true;

        val = JsonUtils::ExtractRawField(block, "ellipsis");
        if (!val.empty()) {
            out.ellipsis = ParseBool(val);
            out.hasEllipsis = true;
        }
    }

    static void CreateDefaultTemplateFile(const std::string& path) {
        std::error_code ec;
        std::filesystem::path p(path);
        if (p.has_parent_path()) {
            std::filesystem::create_directories(p.parent_path(), ec);
        }
        std::ofstream file(path);
        if (!file.is_open()) return;

        file << "{\n";
        file << "  \"global\": {\n";
        file << "    \"font_size_scale\": 1.0\n";
        file << "  },\n";
        file << "  \"story_dialogue\": {\n";
        file << "    \"font_size_scale\": 0.95,\n";
        file << "    \"spacing_y\": 1,\n";
        file << "    \"offset_y\": -2.0\n";
        file << "  },\n";
        file << "  \"story_name\": {\n";
        file << "    \"font_size_scale\": 1.0\n";
        file << "  },\n";
        file << "  \"UI Root/ViewFrame/Menu/Header/TitleLabel\": {\n";
        file << "    \"font_size\": 20,\n";
        file << "    \"offset_x\": 0.0,\n";
        file << "    \"offset_y\": -2.0,\n";
        file << "    \"overflow\": \"ShrinkContent\"\n";
        file << "  }\n";
        file << "}\n";
        file.close();
    }

    bool Init() {
        Reload();
        return true;
    }

    void Reload() {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        g_settings.clear();
        g_globalSetting = TextSetting();
        g_hasGlobalSetting = false;

        std::string modDir = Config::GetModDirectory();
        std::string jsonPath = modDir + "/translations/text_settings.json";
        if (GetFileAttributesA(jsonPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
            std::string altPath = modDir + "/text_settings.json";
            if (GetFileAttributesA(altPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                jsonPath = altPath;
            }
        }
        std::string content;
        std::string err;
        JsonUtils::LoadStatus st = JsonUtils::LoadValidatedJsonFile(jsonPath, content, &err, '{');
        if (st == JsonUtils::LoadStatus::NotFound) {
            CreateDefaultTemplateFile(jsonPath);
            return;
        }
        if (st == JsonUtils::LoadStatus::Invalid) {
            Log("[JsonLinter] Rejected malformed JSON '%s': %s\n", jsonPath.c_str(), err.c_str());
            return;
        }

        // Scan top-level keys
        size_t idx = 0;
        while (idx < content.size()) {
            size_t keyStart = content.find('"', idx);
            if (keyStart == std::string::npos) break;

            size_t keyEnd = JsonUtils::FindClosingQuote(content, keyStart + 1);
            if (keyEnd == std::string::npos) break;

            std::string key = JsonUtils::UnescapeString(content.substr(keyStart + 1, keyEnd - keyStart - 1));

            size_t colon = content.find(':', keyEnd + 1);
            if (colon == std::string::npos) break;

            size_t braceStart = content.find('{', colon + 1);
            if (braceStart == std::string::npos) break;

            size_t cur = JsonUtils::FindMatchingContainerEnd(content, braceStart, '{', '}');
            if (cur != std::string::npos) {
                std::string block = content.substr(braceStart, cur - braceStart);
                TextSetting setting;
                ParseSettingBlock(block, setting);

                if (key == "global" || key == "*") {
                    g_globalSetting = setting;
                    g_hasGlobalSetting = true;
                    if (!setting.font.empty()) {
                        FontManager::SetDefaultFontName(setting.font);
                    }
                } else {
                    g_settings[key] = setting;
                }
            }

            idx = cur;
        }

        char buf[256];
        snprintf(buf, sizeof(buf), "[TextSetting] Loaded %zu layout settings from text_settings.json (Global active: %s).",
                 g_settings.size(), g_hasGlobalSetting ? "YES" : "NO");
        Logger::Log(buf);
    }

    static bool SegmentMatch(const std::string& pat, const std::string& str) {
        if (pat == "*") return true;
        return pat == str;
    }

    static bool PathMatches(const std::string& pattern, const std::string& path) {
        if (pattern == "*" || pattern == path) return true;

        std::vector<std::string> patSegs;
        std::vector<std::string> pathSegs;

        std::stringstream ssPat(pattern);
        std::string s;
        while (std::getline(ssPat, s, '/')) {
            if (!s.empty()) patSegs.push_back(s);
        }

        std::stringstream ssPath(path);
        while (std::getline(ssPath, s, '/')) {
            if (!s.empty()) pathSegs.push_back(s);
        }

        if (patSegs.empty() || pathSegs.empty()) return false;

        // Leading "**" matches any hierarchy suffix (e.g. "**/PartsTravelingQuestPlate/.../Label")
        if (patSegs[0] == "**") {
            size_t tailLen = patSegs.size() - 1;
            if (tailLen == 0) return true;
            if (pathSegs.size() < tailLen) return false;
            size_t offset = pathSegs.size() - tailLen;
            for (size_t i = 0; i < tailLen; ++i) {
                if (!SegmentMatch(patSegs[i + 1], pathSegs[offset + i])) return false;
            }
            return true;
        }

        // Allow rules written as "UI Root/..." to match runtime "_Game/UI Root/..."
        size_t pathStart = 0;
        if (pathSegs.size() == patSegs.size() + 1 && pathSegs[0] == "_Game" && patSegs[0] != "_Game") {
            pathStart = 1;
        } else if (patSegs.size() != pathSegs.size()) {
            return false;
        }

        for (size_t i = 0; i < patSegs.size(); ++i) {
            if (!SegmentMatch(patSegs[i], pathSegs[pathStart + i])) return false;
        }
        return true;
    }

    static void ApplySettingOverlay(const TextSetting& src, TextSetting& dst) {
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
        if (!src.font.empty()) dst.font = src.font;
    }

    bool GetSetting(const std::string& hierarchyPath, TextSetting& outSetting) {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        bool found = false;

        if (g_hasGlobalSetting) {
            outSetting = g_globalSetting;
            found = true;
        } else {
            outSetting = TextSetting();
        }

        if (hierarchyPath.empty()) return found;

        // 1. Exact match (full path or _Game/-stripped path)
        auto it = g_settings.find(hierarchyPath);
        if (it == g_settings.end() && hierarchyPath.rfind("_Game/", 0) == 0) {
            it = g_settings.find(hierarchyPath.substr(6));
        }
        if (it != g_settings.end()) {
            ApplySettingOverlay(it->second, outSetting);
            return true;
        }

        // 2. Wildcard & suffix pattern matching
        for (const auto& pair : g_settings) {
            if (pair.first.find('*') != std::string::npos) {
                if (PathMatches(pair.first, hierarchyPath)) {
                    ApplySettingOverlay(pair.second, outSetting);
                    return true;
                }
            }
        }

        return found;
    }

    std::string GetGlobalFontName() {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        if (g_hasGlobalSetting && !g_globalSetting.font.empty()) {
            return g_globalSetting.font;
        }
        return "";
    }

    bool HasAnySettings() {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        return g_hasGlobalSetting || !g_settings.empty();
    }

    void SetOrUpdateSetting(const std::string& hierarchyPath, const TextSetting& setting) {
        if (hierarchyPath.empty()) return;
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        if (hierarchyPath == "global" || hierarchyPath == "*") {
            ApplySettingOverlay(setting, g_globalSetting);
            g_hasGlobalSetting = true;
        } else {
            ApplySettingOverlay(setting, g_settings[hierarchyPath]);
        }
    }

    static std::string EscapeJsonKey(const std::string& s) {
        std::string out;
        out.reserve(s.size());
        for (char c : s) {
            if (c == '\\') out += "\\\\";
            else if (c == '"') out += "\\\"";
            else out.push_back(c);
        }
        return out;
    }

    static void WriteSettingJsonBlock(std::ofstream& file, const std::string& key, const TextSetting& s, bool isLast) {
        file << "  \"" << EscapeJsonKey(key) << "\": {\n";
        std::vector<std::string> fields;
        if (!s.font.empty()) fields.push_back("    \"font\": \"" + EscapeJsonKey(s.font) + "\"");
        if (s.hasFontSize) fields.push_back("    \"font_size\": " + std::to_string(s.fontSize));
        if (s.hasFontSizeScale) fields.push_back("    \"font_size_scale\": " + std::to_string(s.fontSizeScale));
        if (s.hasFontSizeDelta) fields.push_back("    \"font_size_delta\": " + std::to_string(s.fontSizeDelta));
        if (s.hasOverflow) {
            const char* ovName = "ShrinkContent";
            if (s.overflow == 1) ovName = "ClampContent";
            else if (s.overflow == 2) ovName = "ResizeFreely";
            else if (s.overflow == 3) ovName = "ResizeHeight";
            else if (s.overflow == 4) ovName = "ScalingWidth";
            fields.push_back(std::string("    \"overflow\": \"") + ovName + "\"");
        }
        if (s.hasMaxLines) fields.push_back("    \"max_lines\": " + std::to_string(s.maxLines));
        if (s.hasAlignment) fields.push_back("    \"alignment\": " + std::to_string(s.alignment));
        if (s.hasOffsetX) fields.push_back("    \"offset_x\": " + std::to_string(s.offsetX));
        if (s.hasOffsetY) fields.push_back("    \"offset_y\": " + std::to_string(s.offsetY));
        if (s.hasWidth) fields.push_back("    \"width\": " + std::to_string(s.width));
        if (s.hasWidthScale) fields.push_back("    \"width_scale\": " + std::to_string(s.widthScale));
        if (s.hasHeight) fields.push_back("    \"height\": " + std::to_string(s.height));
        if (s.hasHeightScale) fields.push_back("    \"height_scale\": " + std::to_string(s.heightScale));
        if (s.hasSpacingX) fields.push_back("    \"spacing_x\": " + std::to_string(s.spacingX));
        if (s.hasSpacingY) fields.push_back("    \"spacing_y\": " + std::to_string(s.spacingY));
        if (s.hasEllipsis) fields.push_back(std::string("    \"ellipsis\": ") + (s.ellipsis ? "true" : "false"));

        for (size_t i = 0; i < fields.size(); ++i) {
            file << fields[i] << (i + 1 < fields.size() ? ",\n" : "\n");
        }
        file << "  }" << (isLast ? "\n" : ",\n");
    }

    bool SaveSettingsToFile() {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        std::string modDir = Config::GetModDirectory();
        std::string jsonPath = modDir + "/translations/text_settings.json";
        std::error_code ec;
        std::filesystem::path p(jsonPath);
        if (p.has_parent_path()) {
            std::filesystem::create_directories(p.parent_path(), ec);
        }
        std::ofstream file(jsonPath);
        if (!file.is_open()) return false;

        file << "{\n";
        size_t total = g_settings.size() + (g_hasGlobalSetting ? 1 : 0);
        size_t idx = 0;
        if (g_hasGlobalSetting) {
            ++idx;
            WriteSettingJsonBlock(file, "global", g_globalSetting, idx == total);
        }
        for (const auto& kv : g_settings) {
            ++idx;
            WriteSettingJsonBlock(file, kv.first, kv.second, idx == total);
        }
        file << "}\n";
        file.close();
        return true;
    }
}
