#include "text_setting_mgr.h"
#include "font_mgr.h"
#include "config.h"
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

    static void Trim(std::string& s) {
        size_t start = s.find_first_not_of(" \t\r\n");
        if (start == std::string::npos) {
            s.clear();
            return;
        }
        size_t end = s.find_last_not_of(" \t\r\n");
        s = s.substr(start, end - start + 1);
    }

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

    static std::string ExtractField(const std::string& block, const std::string& key) {
        size_t pos = block.find("\"" + key + "\"");
        if (pos == std::string::npos) return "";

        size_t colon = block.find(':', pos);
        if (colon == std::string::npos) return "";

        size_t start = block.find_first_not_of(" \t\r\n", colon + 1);
        if (start == std::string::npos) return "";

        if (block[start] == '"') {
            start++;
            size_t end = block.find('"', start);
            if (end == std::string::npos) return "";
            return block.substr(start, end - start);
        } else {
            size_t end = block.find_first_of(",}\r\n", start);
            if (end == std::string::npos) end = block.size();
            std::string val = block.substr(start, end - start);
            Trim(val);
            return val;
        }
    }

    static void ParseSettingBlock(const std::string& block, TextSetting& out) {
        std::string val;

        val = ExtractField(block, "font");
        if (!val.empty()) out.font = val;

        val = ExtractField(block, "font_size");
        if (!val.empty()) {
            try { out.fontSize = std::stoi(val); out.hasFontSize = true; } catch (...) {}
        }

        val = ExtractField(block, "font_size_scale");
        if (!val.empty()) {
            try { out.fontSizeScale = std::stof(val); out.hasFontSizeScale = true; } catch (...) {}
        }

        val = ExtractField(block, "font_size_delta");
        if (!val.empty()) {
            try { out.fontSizeDelta = std::stoi(val); out.hasFontSizeDelta = true; } catch (...) {}
        }

        val = ExtractField(block, "overflow");
        if (!val.empty()) {
            out.overflow = ParseOverflow(val);
            out.hasOverflow = true;
        }

        val = ExtractField(block, "max_lines");
        if (!val.empty()) {
            try { out.maxLines = std::stoi(val); out.hasMaxLines = true; } catch (...) {}
        }

        val = ExtractField(block, "alignment");
        if (!val.empty()) {
            out.alignment = ParseAlignment(val);
            out.hasAlignment = true;
        }

        val = ExtractField(block, "offset_x");
        if (!val.empty()) {
            try { out.offsetX = std::stof(val); out.hasOffsetX = true; } catch (...) {}
        }

        val = ExtractField(block, "offset_y");
        if (!val.empty()) {
            try { out.offsetY = std::stof(val); out.hasOffsetY = true; } catch (...) {}
        }

        val = ExtractField(block, "width");
        if (!val.empty()) {
            try { out.width = std::stoi(val); out.hasWidth = true; } catch (...) {}
        }

        val = ExtractField(block, "width_scale");
        if (!val.empty()) {
            try { out.widthScale = std::stof(val); out.hasWidthScale = true; } catch (...) {}
        }

        val = ExtractField(block, "height");
        if (!val.empty()) {
            try { out.height = std::stoi(val); out.hasHeight = true; } catch (...) {}
        }

        val = ExtractField(block, "height_scale");
        if (!val.empty()) {
            try { out.heightScale = std::stof(val); out.hasHeightScale = true; } catch (...) {}
        }

        val = ExtractField(block, "spacing_x");
        if (!val.empty()) {
            try { out.spacingX = std::stoi(val); out.hasSpacingX = true; } catch (...) {}
        }

        val = ExtractField(block, "spacing_y");
        if (!val.empty()) {
            try { out.spacingY = std::stoi(val); out.hasSpacingY = true; } catch (...) {}
        }

        val = ExtractField(block, "ellipsis");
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

        std::string jsonPath = Config::GetModDirectory() + "/translations/text_settings.json";
        std::ifstream file(jsonPath);
        if (!file.is_open()) {
            CreateDefaultTemplateFile(jsonPath);
            return;
        }

        std::stringstream ss;
        ss << file.rdbuf();
        std::string content = ss.str();
        file.close();

        // Scan top-level keys
        size_t idx = 0;
        while (idx < content.size()) {
            size_t keyStart = content.find('"', idx);
            if (keyStart == std::string::npos) break;

            size_t keyEnd = content.find('"', keyStart + 1);
            if (keyEnd == std::string::npos) break;

            std::string key = content.substr(keyStart + 1, keyEnd - keyStart - 1);

            size_t colon = content.find(':', keyEnd + 1);
            if (colon == std::string::npos) break;

            size_t braceStart = content.find('{', colon + 1);
            if (braceStart == std::string::npos) break;

            // Find matching closing brace
            int depth = 1;
            size_t cur = braceStart + 1;
            while (cur < content.size() && depth > 0) {
                if (content[cur] == '{') depth++;
                else if (content[cur] == '}') depth--;
                cur++;
            }

            if (depth == 0) {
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

        if (patSegs.size() != pathSegs.size()) return false;

        for (size_t i = 0; i < patSegs.size(); ++i) {
            if (!SegmentMatch(patSegs[i], pathSegs[i])) return false;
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

        // 1. Exact match
        auto it = g_settings.find(hierarchyPath);
        if (it != g_settings.end()) {
            ApplySettingOverlay(it->second, outSetting);
            return true;
        }

        // 2. Wildcard pattern matching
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
}
