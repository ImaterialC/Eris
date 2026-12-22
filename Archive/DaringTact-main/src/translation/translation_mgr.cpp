#include "translation_mgr.h"
#include "texture_mgr.h"
#include "config.h"
#include "il2cpp/il2cpp_utils.h"
#include "logger.h"
#include "platform.h"
#include <fstream>
#include <sstream>
#include <iostream>
#include <filesystem>
#include <vector>
#include <algorithm>
#include <cctype>
#include <thread>
#include <atomic>

namespace Translation {
    struct StoryBlockEntry {
        std::string name;
        std::string text;
        std::string trans_name;
        std::string trans_text;
        std::vector<std::string> choice_data_list;
    };

    struct StoryTimelineData {
        int32_t story_id = 0;
        std::string title;
        std::vector<StoryBlockEntry> blocks;
    };

    static std::shared_mutex g_dictMutex;
    static std::unordered_map<std::string, std::string> g_storyDict;

    // ConstText ID-based dictionary and tracking
    static std::unordered_map<int32_t, std::string> g_constTextDict;
    static std::set<int32_t> g_constTextKnownKeys;
    static std::unordered_map<int32_t, std::string> g_dumpedConstText;

    // MasterDB ID-based dictionary and tracking (Stage 3: tableName -> rowKey -> colIdx -> text)
    using MasterTableData = std::map<std::string, std::map<int32_t, std::string>>;
    static std::unordered_map<std::string, MasterTableData> g_masterDBDict;
    static std::unordered_map<std::string, std::set<std::string>> g_masterDBKnownKeys;
    static std::unordered_map<std::string, MasterTableData> g_dumpedMasterDB;
    static std::set<std::string> g_dirtyDumpedMasterTables;
    static size_t g_loadedMasterDBEntryCount = 0;

    // Component Hierarchy Path UI dictionary and tracking (Stage 4: path -> origJp -> translatedEn)
    using UIPathTableData = std::map<std::string, std::map<std::string, std::string>>;
    static UIPathTableData g_uiPathDict;
    static std::map<std::string, std::set<std::string>> g_uiPathKnownKeys;
    static UIPathTableData g_dumpedUIPaths;
    static std::atomic<bool> g_dirtyUIPaths = false;
    static size_t g_loadedUIPathEntryCount = 0;

    // Set of Japanese strings known to originate from ConstText (eTextId) or master.mdb
    static std::mutex g_knownDynamicMutex;
    static std::unordered_set<std::string> g_knownDynamicStrings;

    // Story timelines loaded from translations/stories/*.json
    static std::unordered_map<int32_t, StoryTimelineData> g_storyTimelines;

    // Runtime story state
    static std::mutex g_storyStateMutex;
    static int32_t g_currentStoryId = 0;
    static size_t g_currentBlockIndex = 0;

    // Dumping state
    static std::mutex g_dumpMutex;
    static std::unordered_map<int32_t, StoryTimelineData> g_dumpedStoryTimelines;
    static std::atomic<bool> g_dirtyConstText = false;
    static std::atomic<bool> g_flushThreadStarted = false;

    static bool IsHex6Tag(const std::string& str, size_t pos) {
        if (pos + 7 >= str.size()) return false;
        if (str[pos] != '[' || str[pos + 7] != ']') return false;
        for (size_t i = 1; i <= 6; ++i) {
            char c = str[pos + i];
            if (!isxdigit((unsigned char)c)) return false;
        }
        return true;
    }

    // Strips Priconne NGUI [rub:furigana]Kanji[/rub], [dot]...[/dot], [ffffff], [-], [b], [i], etc.
    std::string StripRubyAndTags(const std::string& input, std::string* outColorPrefix) {
        std::string out;
        out.reserve(input.size());
        size_t i = 0;
        bool capturedFirstColor = false;

        while (i < input.size()) {
            if (input[i] == '[') {
                if (input.compare(i, 5, "[rub:") == 0) {
                    size_t sep = input.find(']', i + 5);
                    if (sep != std::string::npos) {
                        i = sep + 1; // skip [rub:furigana]
                        continue;
                    }
                } else if (input.compare(i, 6, "[/rub]") == 0) {
                    i += 6;
                    continue;
                } else if (input.compare(i, 5, "[dot]") == 0) {
                    i += 5;
                    continue;
                } else if (input.compare(i, 6, "[/dot]") == 0) {
                    i += 6;
                    continue;
                } else if (input.compare(i, 3, "[-]") == 0) {
                    i += 3;
                    continue;
                } else if (IsHex6Tag(input, i)) {
                    if (outColorPrefix && !capturedFirstColor) {
                        *outColorPrefix = input.substr(i, 8);
                        capturedFirstColor = true;
                    }
                    i += 8;
                    continue;
                } else if (input.compare(i, 3, "[b]") == 0 || input.compare(i, 4, "[/b]") == 0 ||
                           input.compare(i, 3, "[i]") == 0 || input.compare(i, 4, "[/i]") == 0 ||
                           input.compare(i, 3, "[u]") == 0 || input.compare(i, 4, "[/u]") == 0 ||
                           input.compare(i, 3, "[s]") == 0 || input.compare(i, 4, "[/s]") == 0 ||
                           input.compare(i, 3, "[c]") == 0 || input.compare(i, 4, "[/c]") == 0) {
                    size_t endBracket = input.find(']', i);
                    if (endBracket != std::string::npos) {
                        i = endBracket + 1;
                        continue;
                    }
                }
            }
            out.push_back(input[i]);
            i++;
        }
        return out;
    }

    static std::string UnescapeJsonString(const std::string& input) {
        std::string out;
        out.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            if (input[i] == '\\' && i + 1 < input.size()) {
                char next = input[i + 1];
                if (next == 'n') { out.push_back('\n'); i++; }
                else if (next == 'r') { out.push_back('\r'); i++; }
                else if (next == 't') { out.push_back('\t'); i++; }
                else if (next == '"') { out.push_back('"'); i++; }
                else if (next == '\\') { out.push_back('\\'); i++; }
                else { out.push_back(input[i]); }
            } else {
                out.push_back(input[i]);
            }
        }
        return out;
    }

    static std::string EscapeJsonString(const std::string& input) {
        std::string out;
        out.reserve(input.size() + 16);
        for (char c : input) {
            if (c == '"') out += "\\\"";
            else if (c == '\\') out += "\\\\";
            else if (c == '\n') out += "\\n";
            else if (c == '\r') out += "\\r";
            else if (c == '\t') out += "\\t";
            else out += c;
        }
        return out;
    }

    static void LoadDictionaryFile(const std::string& filePath, std::unordered_map<std::string, std::string>& dict) {
        std::ifstream file(filePath);
        if (!file.is_open()) return;

        std::stringstream ss;
        ss << file.rdbuf();
        std::string content = ss.str();

        size_t idx = 0;
        while (idx < content.size()) {
            size_t keyStartQuote = content.find('"', idx);
            if (keyStartQuote == std::string::npos) break;

            size_t keyEndQuote = keyStartQuote + 1;
            while (keyEndQuote < content.size()) {
                if (content[keyEndQuote] == '"' && content[keyEndQuote - 1] != '\\') break;
                keyEndQuote++;
            }
            if (keyEndQuote >= content.size()) break;

            std::string key = content.substr(keyStartQuote + 1, keyEndQuote - keyStartQuote - 1);
            size_t colon = content.find(':', keyEndQuote);
            if (colon == std::string::npos) break;

            size_t valStartQuote = content.find('"', colon);
            if (valStartQuote == std::string::npos) break;

            size_t valEndQuote = valStartQuote + 1;
            while (valEndQuote < content.size()) {
                if (content[valEndQuote] == '"' && content[valEndQuote - 1] != '\\') break;
                valEndQuote++;
            }
            if (valEndQuote >= content.size()) break;

            std::string val = content.substr(valStartQuote + 1, valEndQuote - valStartQuote - 1);
            std::string unKey = UnescapeJsonString(key);
            std::string unVal = UnescapeJsonString(val);

            if (!unVal.empty()) {
                dict[unKey] = unVal;

                std::string strippedKey = StripRubyAndTags(unKey);
                if (strippedKey != unKey && !strippedKey.empty()) {
                    dict[strippedKey] = unVal;
                }
            }

            idx = valEndQuote + 1;
        }
    }

    static void SaveDumpedConstTextSnapshot(const std::unordered_map<int32_t, std::string>& snapshot) {
        if (snapshot.empty()) return;
        std::string dumpsDir = Config::GetDumpsDirectory();
        try {
            std::filesystem::create_directories(dumpsDir);
        } catch (...) {}

        std::string path = dumpsDir + "/dumped_const_text.json";
        std::ofstream file(path);
        if (!file.is_open()) return;

        file << "{\n";
        size_t count = 0;
        for (const auto& pair : snapshot) {
            count++;
            file << "  \"" << pair.first << "\": \"" << EscapeJsonString(pair.second) << "\""
                 << (count < snapshot.size() ? ",\n" : "\n");
        }
        file << "}\n";
    }

    static bool IsCollationTextId(int32_t textId) {
        switch (textId) {
            case 1264528800: // CHARACTER_KANA_A
            case 1396196809: // CHARACTER_KANA_N
            case 1494424835: // CHARACTER_KANA_SO
            case 1422318528: // CHARACTER_KANA_TA
            case 1626577707: // CHARACTER_KANA_HO
            case 1857597950: // CHARACTER_KANA_MA
                return true;
            default:
                return false;
        }
    }

    static void LoadConstTextFile(const std::string& filePath, std::unordered_map<int32_t, std::string>& dict) {
        std::ifstream file(filePath);
        if (!file.is_open()) return;

        std::stringstream ss;
        ss << file.rdbuf();
        std::string content = ss.str();

        size_t idx = 0;
        while (idx < content.size()) {
            size_t keyStartQuote = content.find('"', idx);
            if (keyStartQuote == std::string::npos) break;

            size_t keyEndQuote = keyStartQuote + 1;
            while (keyEndQuote < content.size()) {
                if (content[keyEndQuote] == '"' && content[keyEndQuote - 1] != '\\') break;
                keyEndQuote++;
            }
            if (keyEndQuote >= content.size()) break;

            std::string key = content.substr(keyStartQuote + 1, keyEndQuote - keyStartQuote - 1);
            size_t colon = content.find(':', keyEndQuote);
            if (colon == std::string::npos) break;

            size_t valStartQuote = content.find('"', colon);
            if (valStartQuote == std::string::npos) break;

            size_t valEndQuote = valStartQuote + 1;
            while (valEndQuote < content.size()) {
                if (content[valEndQuote] == '"' && content[valEndQuote - 1] != '\\') break;
                valEndQuote++;
            }
            if (valEndQuote >= content.size()) break;

            std::string val = content.substr(valStartQuote + 1, valEndQuote - valStartQuote - 1);
            std::string unVal = UnescapeJsonString(val);

            try {
                int32_t textId = std::stoi(key);
                if (!IsCollationTextId(textId)) {
                    g_constTextKnownKeys.insert(textId);
                    if (!unVal.empty()) {
                        dict[textId] = unVal;
                    }
                }
            } catch (...) {}

            idx = valEndQuote + 1;
        }
    }

    static void LoadDumpedConstTextFile(const std::string& filePath) {
        std::ifstream file(filePath);
        if (!file.is_open()) return;

        std::stringstream ss;
        ss << file.rdbuf();
        std::string content = ss.str();

        size_t idx = 0;
        while (idx < content.size()) {
            size_t keyStartQuote = content.find('"', idx);
            if (keyStartQuote == std::string::npos) break;

            size_t keyEndQuote = keyStartQuote + 1;
            while (keyEndQuote < content.size()) {
                if (content[keyEndQuote] == '"' && content[keyEndQuote - 1] != '\\') break;
                keyEndQuote++;
            }
            if (keyEndQuote >= content.size()) break;

            std::string key = content.substr(keyStartQuote + 1, keyEndQuote - keyStartQuote - 1);
            size_t colon = content.find(':', keyEndQuote);
            if (colon == std::string::npos) break;

            size_t valStartQuote = content.find('"', colon);
            if (valStartQuote == std::string::npos) break;

            size_t valEndQuote = valStartQuote + 1;
            while (valEndQuote < content.size()) {
                if (content[valEndQuote] == '"' && content[valEndQuote - 1] != '\\') break;
                valEndQuote++;
            }
            if (valEndQuote >= content.size()) break;

            std::string val = content.substr(valStartQuote + 1, valEndQuote - valStartQuote - 1);
            std::string unVal = UnescapeJsonString(val);

            try {
                int32_t textId = std::stoi(key);
                g_dumpedConstText[textId] = unVal;
                if (!unVal.empty()) {
                    std::lock_guard<std::mutex> kdLock(g_knownDynamicMutex);
                    g_knownDynamicStrings.insert(unVal);
                }
            } catch (...) {}

            idx = valEndQuote + 1;
        }
    }

    static void FixLiteralEscapes(std::string& str) {
        size_t pos = 0;
        while ((pos = str.find("\\n", pos)) != std::string::npos) {
            str.replace(pos, 2, "\n");
            pos += 1;
        }
        pos = 0;
        while ((pos = str.find("\\r", pos)) != std::string::npos) {
            str.replace(pos, 2, "\r");
            pos += 1;
        }
        pos = 0;
        while ((pos = str.find("\\t", pos)) != std::string::npos) {
            str.replace(pos, 2, "\t");
            pos += 1;
        }
        pos = 0;
        while ((pos = str.find("{playername}", pos)) != std::string::npos) {
            str.replace(pos, 12, "{0}");
            pos += 3;
        }
    }

    static std::string ExtractJsonField(const std::string& objStr, const std::string& key) {
        std::string pattern = "\"" + key + "\"";
        size_t pos = objStr.find(pattern);
        if (pos == std::string::npos) return "";

        size_t colon = objStr.find(':', pos + pattern.size());
        if (colon == std::string::npos) return "";

        size_t startQuote = objStr.find('"', colon);
        if (startQuote == std::string::npos) return "";

        size_t endQuote = startQuote + 1;
        while (endQuote < objStr.size()) {
            if (objStr[endQuote] == '"' && objStr[endQuote - 1] != '\\') break;
            endQuote++;
        }
        if (endQuote >= objStr.size()) return "";

        return UnescapeJsonString(objStr.substr(startQuote + 1, endQuote - startQuote - 1));
    }

    static std::vector<std::string> ExtractJsonStringArray(const std::string& objStr, const std::string& key) {
        std::vector<std::string> result;
        std::string pattern = "\"" + key + "\"";
        size_t pos = objStr.find(pattern);
        if (pos == std::string::npos) return result;

        size_t bracketOpen = objStr.find('[', pos + pattern.size());
        if (bracketOpen == std::string::npos) return result;

        size_t bracketClose = objStr.find(']', bracketOpen);
        if (bracketClose == std::string::npos) return result;

        size_t idx = bracketOpen + 1;
        while (idx < bracketClose) {
            size_t startQ = objStr.find('"', idx);
            if (startQ == std::string::npos || startQ >= bracketClose) break;

            size_t endQ = startQ + 1;
            while (endQ < bracketClose) {
                if (objStr[endQ] == '"' && objStr[endQ - 1] != '\\') break;
                endQ++;
            }
            if (endQ >= bracketClose) break;

            result.push_back(UnescapeJsonString(objStr.substr(startQ + 1, endQ - startQ - 1)));
            idx = endQ + 1;
        }
        return result;
    }

    static void LoadStoryTimelineFile(const std::string& filePath) {
        std::ifstream file(filePath);
        if (!file.is_open()) return;

        std::stringstream ss;
        ss << file.rdbuf();
        std::string content = ss.str();

        int32_t storyId = 0;
        size_t posName = filePath.rfind("storytimeline_");
        if (posName != std::string::npos) {
            size_t numStart = posName + 14;
            size_t dot = filePath.find('.', numStart);
            if (dot != std::string::npos) {
                std::string numStr = filePath.substr(numStart, dot - numStart);
                try { storyId = std::stoi(numStr); } catch (...) {}
            }
        }

        if (storyId == 0) {
            size_t idPos = content.find("\"story_id\"");
            if (idPos != std::string::npos) {
                size_t colon = content.find(':', idPos);
                if (colon != std::string::npos) {
                    size_t startNum = content.find_first_of("0123456789", colon);
                    if (startNum != std::string::npos) {
                        size_t endNum = content.find_first_not_of("0123456789", startNum);
                        std::string sId = content.substr(startNum, endNum - startNum);
                        try { storyId = std::stoi(sId); } catch (...) {}
                    }
                }
            }
        }

        size_t listPos = content.find("\"text_block_list\"");
        if (listPos == std::string::npos) return;

        size_t openBracket = content.find('[', listPos);
        if (openBracket == std::string::npos) return;

        StoryTimelineData timeline;
        timeline.story_id = storyId;

        size_t idx = openBracket + 1;
        while (idx < content.size()) {
            size_t objStart = content.find('{', idx);
            if (objStart == std::string::npos) break;

            int braceCount = 1;
            size_t objEnd = objStart + 1;
            while (objEnd < content.size() && braceCount > 0) {
                if (content[objEnd] == '"') {
                    objEnd++;
                    while (objEnd < content.size() && (content[objEnd] != '"' || content[objEnd - 1] == '\\')) {
                        objEnd++;
                    }
                } else if (content[objEnd] == '{') {
                    braceCount++;
                } else if (content[objEnd] == '}') {
                    braceCount--;
                }
                objEnd++;
            }

            std::string blockObj = content.substr(objStart, objEnd - objStart);

            StoryBlockEntry entry;
            entry.name = ReplaceString(ExtractJsonField(blockObj, "name"), "{playername}", "{0}");
            entry.text = NormalizeStoryNewlines(ReplaceString(ExtractJsonField(blockObj, "text"), "{playername}", "{0}"));
            entry.trans_name = ReplaceString(ExtractJsonField(blockObj, "trans_name"), "{playername}", "{0}");
            entry.trans_text = NormalizeStoryNewlines(ReplaceString(ExtractJsonField(blockObj, "trans_text"), "{playername}", "{0}"));
            entry.choice_data_list = ExtractJsonStringArray(blockObj, "choice_data_list");
            for (auto& ch : entry.choice_data_list) {
                ch = NormalizeStoryNewlines(ReplaceString(ch, "{playername}", "{0}"));
            }

            if (entry.trans_text.empty() && !entry.text.empty() && !Il2CppUtils::ContainsJapanese(entry.text)) {
                entry.trans_text = entry.text;
            }
            if (entry.trans_name.empty() && !entry.name.empty() && !Il2CppUtils::ContainsJapanese(entry.name)) {
                entry.trans_name = entry.name;
            }

            if (!entry.trans_text.empty()) {
                g_storyDict[entry.text] = entry.trans_text;
            }
            if (!entry.trans_name.empty()) {
                g_storyDict[entry.name] = entry.trans_name;
            }

            timeline.blocks.push_back(entry);
            idx = objEnd;
        }

        if (storyId != 0 && !timeline.blocks.empty()) {
            g_storyTimelines[storyId] = timeline;
        }
    }

    static void ScanDirectoryForStoryFiles(const std::string& dir, std::vector<std::string>& files) {
        std::string searchPath = dir + "/*";
        WIN32_FIND_DATAA fd;
        HANDLE hFind = FindFirstFileA(searchPath.c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;

        do {
            if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
            std::string fullPath = dir + "/" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                ScanDirectoryForStoryFiles(fullPath, files);
            } else {
                std::string name(fd.cFileName);
                if (name.size() > 5 && name.substr(name.size() - 5) == ".json") {
                    files.push_back(fullPath);
                }
            }
        } while (FindNextFileA(hFind, &fd));
        FindClose(hFind);
    }

    static void SaveDumpedMasterDBSnapshot(const std::unordered_map<std::string, MasterTableData>& snapshot) {
        std::string dumpsDir = Config::GetDumpsDirectory();
        try {
            std::filesystem::create_directories(dumpsDir);
        } catch (...) {}

        std::string path = dumpsDir + "/dumped_master.json";
        if (snapshot.empty()) {
            try {
                std::filesystem::remove(path);
            } catch (...) {}
            return;
        }

        std::ofstream file(path);
        if (!file.is_open()) return;

        file << "{\n";
        size_t tblIdx = 0;
        for (const auto& tblPair : snapshot) {
            tblIdx++;
            file << "  \"" << EscapeJsonString(tblPair.first) << "\": {\n";
            size_t rowIdx = 0;
            for (const auto& rowPair : tblPair.second) {
                rowIdx++;
                file << "    \"" << EscapeJsonString(rowPair.first) << "\": {\n";
                size_t colIdx = 0;
                for (const auto& colPair : rowPair.second) {
                    colIdx++;
                    file << "      \"" << colPair.first << "\": \"" << EscapeJsonString(colPair.second) << "\""
                         << (colIdx < rowPair.second.size() ? ",\n" : "\n");
                }
                file << "    }" << (rowIdx < tblPair.second.size() ? ",\n" : "\n");
            }
            file << "  }" << (tblIdx < snapshot.size() ? ",\n" : "\n");
        }
        file << "}\n";
    }

    static void ParseMasterDBTableContent(const std::string& content, const std::string& tableName, bool isDumped) {
        size_t idx = 0;
        while (idx < content.size()) {
            // Find row key string: "rowKey": { ... }
            size_t rowKeyStart = content.find('"', idx);
            if (rowKeyStart == std::string::npos) break;

            size_t rowKeyEnd = rowKeyStart + 1;
            while (rowKeyEnd < content.size()) {
                if (content[rowKeyEnd] == '"' && content[rowKeyEnd - 1] != '\\') break;
                rowKeyEnd++;
            }
            if (rowKeyEnd >= content.size()) break;

            std::string rowKey = UnescapeJsonString(content.substr(rowKeyStart + 1, rowKeyEnd - rowKeyStart - 1));
            size_t colon = content.find(':', rowKeyEnd);
            if (colon == std::string::npos) break;

            size_t openBrace = content.find('{', colon);
            if (openBrace == std::string::npos) break;

            // Find matching close brace for this row object
            int braceDepth = 1;
            size_t closeBrace = openBrace + 1;
            while (closeBrace < content.size() && braceDepth > 0) {
                if (content[closeBrace] == '"') {
                    closeBrace++;
                    while (closeBrace < content.size() && (content[closeBrace] != '"' || content[closeBrace - 1] == '\\')) {
                        closeBrace++;
                    }
                } else if (content[closeBrace] == '{') {
                    braceDepth++;
                } else if (content[closeBrace] == '}') {
                    braceDepth--;
                }
                closeBrace++;
            }

            std::string rowBody = content.substr(openBrace + 1, (closeBrace > openBrace + 1) ? (closeBrace - openBrace - 2) : 0);

            // Parse inner "colIdx": "text" pairs
            size_t innerIdx = 0;
            while (innerIdx < rowBody.size()) {
                size_t colKeyStart = rowBody.find('"', innerIdx);
                if (colKeyStart == std::string::npos) break;

                size_t colKeyEnd = colKeyStart + 1;
                while (colKeyEnd < rowBody.size()) {
                    if (rowBody[colKeyEnd] == '"' && rowBody[colKeyEnd - 1] != '\\') break;
                    colKeyEnd++;
                }
                if (colKeyEnd >= rowBody.size()) break;

                std::string colKeyStr = rowBody.substr(colKeyStart + 1, colKeyEnd - colKeyStart - 1);
                size_t innerColon = rowBody.find(':', colKeyEnd);
                if (innerColon == std::string::npos) break;

                size_t valStart = rowBody.find('"', innerColon);
                if (valStart == std::string::npos) break;

                size_t valEnd = valStart + 1;
                while (valEnd < rowBody.size()) {
                    if (rowBody[valEnd] == '"' && rowBody[valEnd - 1] != '\\') break;
                    valEnd++;
                }
                if (valEnd >= rowBody.size()) break;

                std::string unVal = UnescapeJsonString(rowBody.substr(valStart + 1, valEnd - valStart - 1));
                try {
                    int32_t colNum = std::stoi(colKeyStr);
                    if (isDumped) {
                        g_dumpedMasterDB[tableName][rowKey][colNum] = unVal;
                        if (!unVal.empty()) {
                            std::lock_guard<std::mutex> kdLock(g_knownDynamicMutex);
                            g_knownDynamicStrings.insert(unVal);
                        }
                    } else {
                        std::string compositeKey = rowKey + ":" + std::to_string(colNum);
                        if (g_masterDBKnownKeys[tableName].find(compositeKey) == g_masterDBKnownKeys[tableName].end()) {
                            g_masterDBKnownKeys[tableName].insert(compositeKey);
                            if (!unVal.empty()) {
                                g_masterDBDict[tableName][rowKey][colNum] = unVal;
                                g_loadedMasterDBEntryCount++;
                            }
                        } else {
                            if (!unVal.empty()) {
                                g_masterDBDict[tableName][rowKey][colNum] = unVal;
                            }
                        }
                    }
                } catch (...) {}

                innerIdx = valEnd + 1;
            }

            idx = closeBrace;
        }
    }

    static void LoadMasterDBTableFile(const std::string& filePath, const std::string& tableName, bool isDumped) {
        std::ifstream file(filePath);
        if (!file.is_open()) return;

        std::stringstream ss;
        ss << file.rdbuf();
        std::string content = ss.str();
        ParseMasterDBTableContent(content, tableName, isDumped);
    }

    static void LoadNestedMasterDBFile(const std::string& filePath, bool isDumped) {
        std::ifstream file(filePath);
        if (!file.is_open()) return;

        std::stringstream ss;
        ss << file.rdbuf();
        std::string content = ss.str();

        size_t idx = 0;
        while (idx < content.size()) {
            size_t tblStartQuote = content.find('"', idx);
            if (tblStartQuote == std::string::npos) break;

            size_t tblEndQuote = tblStartQuote + 1;
            while (tblEndQuote < content.size()) {
                if (content[tblEndQuote] == '"' && content[tblEndQuote - 1] != '\\') break;
                tblEndQuote++;
            }
            if (tblEndQuote >= content.size()) break;

            std::string tableName = UnescapeJsonString(content.substr(tblStartQuote + 1, tblEndQuote - tblStartQuote - 1));
            size_t colon = content.find(':', tblEndQuote);
            if (colon == std::string::npos) break;

            size_t openBrace = content.find('{', colon);
            if (openBrace == std::string::npos) break;

            int braceDepth = 1;
            size_t closeBrace = openBrace + 1;
            while (closeBrace < content.size() && braceDepth > 0) {
                if (content[closeBrace] == '"') {
                    closeBrace++;
                    while (closeBrace < content.size() && (content[closeBrace] != '"' || content[closeBrace - 1] == '\\')) {
                        closeBrace++;
                    }
                } else if (content[closeBrace] == '{') {
                    braceDepth++;
                } else if (content[closeBrace] == '}') {
                    braceDepth--;
                }
                closeBrace++;
            }

            std::string tableBody = content.substr(openBrace, closeBrace - openBrace);
            ParseMasterDBTableContent(tableBody, tableName, isDumped);

            idx = closeBrace;
        }
    }

    static std::string GetTableNameFromPath(const std::string& filePath) {
        size_t slash = filePath.find_last_of("\\/");
        size_t start = (slash == std::string::npos) ? 0 : (slash + 1);
        size_t dot = filePath.rfind(".json");
        if (dot != std::string::npos && dot > start) {
            return filePath.substr(start, dot - start);
        }
        return "";
    }

    static void SaveDumpedUIPathsSnapshot(const UIPathTableData& snapshot) {
        if (snapshot.empty()) return;
        std::string dumpsDir = Config::GetDumpsDirectory();
        try {
            std::filesystem::create_directories(dumpsDir);
        } catch (...) {}

        std::string path = dumpsDir + "/dumped_ui_paths.json";
        std::ofstream file(path);
        if (!file.is_open()) return;

        file << "{\n";
        size_t pathCount = 0;
        for (const auto& pathPair : snapshot) {
            pathCount++;
            file << "  \"" << EscapeJsonString(pathPair.first) << "\": {\n";
            size_t strCount = 0;
            for (const auto& strPair : pathPair.second) {
                strCount++;
                file << "    \"" << EscapeJsonString(strPair.first) << "\": \"" << EscapeJsonString(strPair.second) << "\""
                     << (strCount < pathPair.second.size() ? ",\n" : "\n");
            }
            file << "  }" << (pathCount < snapshot.size() ? ",\n" : "\n");
        }
        file << "}\n";
    }

    static void LoadUIPathsFile(const std::string& filePath, bool isDumped) {
        std::ifstream file(filePath);
        if (!file.is_open()) return;

        std::stringstream ss;
        ss << file.rdbuf();
        std::string content = ss.str();

        size_t idx = 0;
        while (idx < content.size()) {
            size_t pathStartQuote = content.find('"', idx);
            if (pathStartQuote == std::string::npos) break;

            size_t pathEndQuote = pathStartQuote + 1;
            while (pathEndQuote < content.size()) {
                if (content[pathEndQuote] == '"' && content[pathEndQuote - 1] != '\\') break;
                pathEndQuote++;
            }
            if (pathEndQuote >= content.size()) break;

            std::string uiPath = UnescapeJsonString(content.substr(pathStartQuote + 1, pathEndQuote - pathStartQuote - 1));
            size_t colon = content.find(':', pathEndQuote);
            if (colon == std::string::npos) break;

            size_t nextNonSpace = content.find_first_not_of(" \t\r\n", colon + 1);
            if (nextNonSpace == std::string::npos) break;

            if (content[nextNonSpace] == '"') {
                // Direct path -> string mapping ("UI Root/.../Label": "Translated")
                size_t valStart = nextNonSpace;
                size_t valEnd = valStart + 1;
                while (valEnd < content.size()) {
                    if (content[valEnd] == '"' && content[valEnd - 1] != '\\') break;
                    valEnd++;
                }
                if (valEnd >= content.size()) break;
                std::string unVal = UnescapeJsonString(content.substr(valStart + 1, valEnd - valStart - 1));
                if (!isDumped && !unVal.empty()) {
                    g_uiPathDict[uiPath][""] = unVal;
                    g_uiPathKnownKeys[uiPath].insert("");
                    g_loadedUIPathEntryCount++;
                }
                idx = valEnd + 1;
                continue;
            }

            if (content[nextNonSpace] != '{') {
                idx = nextNonSpace + 1;
                continue;
            }

            size_t openBrace = nextNonSpace;
            size_t closeBrace = openBrace + 1;
            bool inStr = false;
            int depth = 1;
            while (closeBrace < content.size() && depth > 0) {
                char c = content[closeBrace];
                if (c == '"' && content[closeBrace - 1] != '\\') {
                    inStr = !inStr;
                } else if (!inStr) {
                    if (c == '{') depth++;
                    else if (c == '}') depth--;
                }
                closeBrace++;
            }
            if (depth != 0) break;

            std::string body = content.substr(openBrace + 1, closeBrace - openBrace - 2);
            size_t innerIdx = 0;
            while (innerIdx < body.size()) {
                size_t jpStart = body.find('"', innerIdx);
                if (jpStart == std::string::npos) break;

                size_t jpEnd = jpStart + 1;
                while (jpEnd < body.size()) {
                    if (body[jpEnd] == '"' && body[jpEnd - 1] != '\\') break;
                    jpEnd++;
                }
                if (jpEnd >= body.size()) break;

                std::string origJp = UnescapeJsonString(body.substr(jpStart + 1, jpEnd - jpStart - 1));
                size_t innerColon = body.find(':', jpEnd);
                if (innerColon == std::string::npos) break;

                size_t valStart = body.find('"', innerColon);
                if (valStart == std::string::npos) break;

                size_t valEnd = valStart + 1;
                while (valEnd < body.size()) {
                    if (body[valEnd] == '"' && body[valEnd - 1] != '\\') break;
                    valEnd++;
                }
                if (valEnd >= body.size()) break;

                std::string unVal = UnescapeJsonString(body.substr(valStart + 1, valEnd - valStart - 1));
                if (isDumped) {
                    if (!origJp.empty()) {
                        g_dumpedUIPaths[uiPath][origJp] = unVal;
                    }
                } else {
                    if (!origJp.empty()) {
                        g_uiPathKnownKeys[uiPath].insert(origJp);
                        if (!unVal.empty()) {
                            g_uiPathDict[uiPath][origJp] = unVal;
                            g_loadedUIPathEntryCount++;
                        }
                    }
                }

                innerIdx = valEnd + 1;
            }

            idx = closeBrace;
        }
    }

    static void BackgroundDumpFlushThread() {
        while (true) {
            Sleep(2000);
            FlushDumpedMasterDB();
            FlushDumpedUIPaths();

            if (g_dirtyConstText.exchange(false)) {
                std::unordered_map<int32_t, std::string> snapshot;
                {
                    std::lock_guard<std::mutex> lock(g_dumpMutex);
                    snapshot = g_dumpedConstText;
                }
                SaveDumpedConstTextSnapshot(snapshot);
            }
        }
    }

    bool Init() {
        Reload();
        if (!g_flushThreadStarted.exchange(true)) {
            std::thread(BackgroundDumpFlushThread).detach();
        }
        return true;
    }

    void Reload() {
        std::unique_lock<std::shared_mutex> lock(g_dictMutex);
        g_storyDict.clear();
        g_storyTimelines.clear();
        g_constTextDict.clear();
        g_constTextKnownKeys.clear();
        g_masterDBDict.clear();
        g_masterDBKnownKeys.clear();
        g_loadedMasterDBEntryCount = 0;
        g_uiPathDict.clear();
        g_uiPathKnownKeys.clear();
        g_loadedUIPathEntryCount = 0;

        std::string baseDir = Config::GetModDirectory() + "/translations/";
        std::string dumpsDir = Config::GetDumpsDirectory() + "/";

        LoadDictionaryFile(baseDir + "story.json", g_storyDict);
        LoadConstTextFile(baseDir + "const_text.json", g_constTextDict);

        std::string dumpedConstPath = dumpsDir + "dumped_const_text.json";
        if (GetFileAttributesA(dumpedConstPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            LoadDumpedConstTextFile(dumpedConstPath);
        } else {
            LoadDumpedConstTextFile(baseDir + "dumped_const_text.json");
        }

        LoadUIPathsFile(baseDir + "ui_paths.json", false);

        {
            std::lock_guard<std::mutex> dumpLock(g_dumpMutex);
            g_dumpedUIPaths.clear();
            std::string dumpedUiPath = dumpsDir + "dumped_ui_paths.json";
            if (GetFileAttributesA(dumpedUiPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                LoadUIPathsFile(dumpedUiPath, true);
            } else {
                LoadUIPathsFile(baseDir + "dumped_ui_paths.json", true);
            }

            // Auto-purge any keys in dumped_ui_paths.json that are now in ui_paths.json
            bool uiPathsPurged = false;
            for (auto pathIt = g_dumpedUIPaths.begin(); pathIt != g_dumpedUIPaths.end(); ) {
                auto itKnownPath = g_uiPathKnownKeys.find(pathIt->first);
                if (itKnownPath != g_uiPathKnownKeys.end()) {
                    if (itKnownPath->second.find("") != itKnownPath->second.end()) {
                        pathIt = g_dumpedUIPaths.erase(pathIt);
                        uiPathsPurged = true;
                        continue;
                    }
                    auto& strMap = pathIt->second;
                    for (auto strIt = strMap.begin(); strIt != strMap.end(); ) {
                        if (itKnownPath->second.find(strIt->first) != itKnownPath->second.end()) {
                            strIt = strMap.erase(strIt);
                            uiPathsPurged = true;
                        } else {
                            ++strIt;
                        }
                    }
                    if (strMap.empty()) {
                        pathIt = g_dumpedUIPaths.erase(pathIt);
                        continue;
                    }
                }
                ++pathIt;
            }
            if (uiPathsPurged) {
                SaveDumpedUIPathsSnapshot(g_dumpedUIPaths);
            }
        }

        // Load primary nested master.json first
        std::string masterJsonPath = baseDir + "master.json";
        if (GetFileAttributesA(masterJsonPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            LoadNestedMasterDBFile(masterJsonPath, false);
        }

        // Overlay any modular or legacy table files from translations/master/*.json
        std::vector<std::string> masterFiles;
        ScanDirectoryForStoryFiles(baseDir + "master", masterFiles);
        for (const auto& path : masterFiles) {
            std::string tbl = GetTableNameFromPath(path);
            if (!tbl.empty()) {
                LoadMasterDBTableFile(path, tbl, false);
            }
        }

        {
            std::lock_guard<std::mutex> dumpLock(g_dumpMutex);
            g_dumpedMasterDB.clear();
            g_dirtyDumpedMasterTables.clear();

            // Load dumped_master.json
            std::string dumpedMasterPath = dumpsDir + "dumped_master.json";
            if (GetFileAttributesA(dumpedMasterPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                LoadNestedMasterDBFile(dumpedMasterPath, true);
            } else {
                std::string legacyDumpedMasterPath = baseDir + "dumped_master.json";
                if (GetFileAttributesA(legacyDumpedMasterPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    LoadNestedMasterDBFile(legacyDumpedMasterPath, true);
                }
            }

            // Also load any legacy per-table files from dumped_master/*.json for seamless migration
            std::vector<std::string> dumpedMasterFiles;
            ScanDirectoryForStoryFiles(dumpsDir + "dumped_master", dumpedMasterFiles);
            if (dumpedMasterFiles.empty()) {
                ScanDirectoryForStoryFiles(baseDir + "dumped_master", dumpedMasterFiles);
            }
            for (const auto& path : dumpedMasterFiles) {
                std::string tbl = GetTableNameFromPath(path);
                if (!tbl.empty()) {
                    LoadMasterDBTableFile(path, tbl, true);
                }
            }

            // Auto-purge any keys in dumped_master.json that are now in master.json or master/*.json
            bool masterPurged = false;
            for (auto tblIt = g_dumpedMasterDB.begin(); tblIt != g_dumpedMasterDB.end(); ) {
                auto itKnownTbl = g_masterDBKnownKeys.find(tblIt->first);
                if (itKnownTbl != g_masterDBKnownKeys.end()) {
                    auto& rowMap = tblIt->second;
                    for (auto rowIt = rowMap.begin(); rowIt != rowMap.end(); ) {
                        auto& colMap = rowIt->second;
                        for (auto colIt = colMap.begin(); colIt != colMap.end(); ) {
                            std::string compositeKey = rowIt->first + ":" + std::to_string(colIt->first);
                            if (itKnownTbl->second.find(compositeKey) != itKnownTbl->second.end()) {
                                colIt = colMap.erase(colIt);
                                masterPurged = true;
                            } else {
                                ++colIt;
                            }
                        }
                        if (colMap.empty()) {
                            rowIt = rowMap.erase(rowIt);
                        } else {
                            ++rowIt;
                        }
                    }
                    if (rowMap.empty()) {
                        tblIt = g_dumpedMasterDB.erase(tblIt);
                        continue;
                    }
                }
                ++tblIt;
            }

            if (masterPurged) {
                SaveDumpedMasterDBSnapshot(g_dumpedMasterDB);
            }
        }

        std::vector<std::string> storyFiles;
        ScanDirectoryForStoryFiles(baseDir + "stories", storyFiles);
        for (const auto& path : storyFiles) {
            LoadStoryTimelineFile(path);
        }

        // Auto-purge any keys in dumped_const_text.json that are now in const_text.json
        {
            std::lock_guard<std::mutex> dumpLock(g_dumpMutex);
            bool purgedConst = false;
            for (auto it = g_dumpedConstText.begin(); it != g_dumpedConstText.end(); ) {
                if (g_constTextKnownKeys.find(it->first) != g_constTextKnownKeys.end()) {
                    it = g_dumpedConstText.erase(it);
                    purgedConst = true;
                } else {
                    ++it;
                }
            }
            if (purgedConst) {
                SaveDumpedConstTextSnapshot(g_dumpedConstText);
            }
        }

        char logBuf[320];
        snprintf(logBuf, sizeof(logBuf),
                 "[Translation] Loaded %zu ConstText strings, %zu UIPath entries (%zu paths), %zu MasterDB entries (%zu tables), %zu Story strings, %zu Story Timelines.",
                 g_constTextDict.size(), g_loadedUIPathEntryCount, g_uiPathDict.size(), g_loadedMasterDBEntryCount, g_masterDBDict.size(), g_storyDict.size(), g_storyTimelines.size());
        Logger::Log(logBuf);

        TextureManager::Reload();
    }

    static std::string g_currentStoryTitle = "";

    void OnStoryStart(int32_t storyId) {
        std::lock_guard<std::mutex> lock(g_storyStateMutex);
        g_currentStoryId = storyId;
        g_currentStoryTitle = "";
        g_currentBlockIndex = 0;
    }

    void SetActiveStoryTitle(const std::string& title) {
        std::lock_guard<std::mutex> lock(g_storyStateMutex);
        g_currentStoryTitle = title;
    }

    void OnStoryFinish() {
        std::lock_guard<std::mutex> lock(g_storyStateMutex);
        g_currentStoryId = 0;
        g_currentStoryTitle = "";
        g_currentBlockIndex = 0;
    }

    std::string ReplaceString(std::string subject, const std::string& search, const std::string& replace) {
        if (search.empty()) return subject;
        size_t pos = 0;
        while ((pos = subject.find(search, pos)) != std::string::npos) {
            subject.replace(pos, search.length(), replace);
            pos += replace.length();
        }
        return subject;
    }

    int32_t GetActiveStoryId() {
        std::lock_guard<std::mutex> lock(g_storyStateMutex);
        return g_currentStoryId;
    }

    void RegisterActiveStoryPair(const std::string& japanese, const std::string& english, bool isName) {
        if (japanese.empty() || english.empty()) return;
        std::unique_lock<std::shared_mutex> lock(g_dictMutex);
        if (isName) {
            g_storyDict[japanese] = english;
            std::string stripped = StripRubyAndTags(japanese);
            if (!stripped.empty() && stripped != japanese) {
                g_storyDict[stripped] = english;
            }
        } else {
            std::string cleanEnglish = english;
            // Strip scene BBCode color prefix [XXXXXX]...[-] if present
            if (cleanEnglish.size() >= 8 && cleanEnglish[0] == '[' && cleanEnglish[7] == ']') {
                bool isHex = true;
                for (size_t k = 1; k <= 6; ++k) {
                    if (!isxdigit((unsigned char)cleanEnglish[k])) { isHex = false; break; }
                }
                if (isHex) {
                    cleanEnglish = cleanEnglish.substr(8);
                    if (cleanEnglish.size() >= 3 && cleanEnglish.substr(cleanEnglish.size() - 3) == "[-]") {
                        cleanEnglish = cleanEnglish.substr(0, cleanEnglish.size() - 3);
                    }
                }
            }

            g_storyDict[japanese] = cleanEnglish;
            std::string stripped = StripRubyAndTags(japanese);
            if (!stripped.empty() && stripped != japanese) {
                g_storyDict[stripped] = cleanEnglish;
            }

            // Also normalize CRLF to LF
            std::string noCR = ReplaceString(japanese, "\r\n", "\n");
            if (noCR != japanese) {
                g_storyDict[noCR] = cleanEnglish;
                std::string strippedNoCR = StripRubyAndTags(noCR);
                if (!strippedNoCR.empty()) {
                    g_storyDict[strippedNoCR] = cleanEnglish;
                }
            }
        }
    }

    bool TranslateStory(const std::string& original, std::string& translated) {
        if (!Config::Current.enable_story_translation || original.empty()) return false;
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        bool res = false;

        auto it = g_storyDict.find(original);
        if (it != g_storyDict.end() && !it->second.empty()) {
            translated = it->second;
            res = true;
        }

        if (!res) {
            std::string stripped = StripRubyAndTags(original);
            if (!stripped.empty() && stripped != original) {
                auto itStrip = g_storyDict.find(stripped);
                if (itStrip != g_storyDict.end() && !itStrip->second.empty()) {
                    translated = itStrip->second;
                    res = true;
                }
            }
            if (!res && !stripped.empty()) {
                size_t first = stripped.find_first_not_of(" \t\r\n");
                if (first != std::string::npos) {
                    size_t last = stripped.find_last_not_of(" \t\r\n");
                    std::string trimmed = stripped.substr(first, last - first + 1);
                    auto itTrim = g_storyDict.find(trimmed);
                    if (itTrim != g_storyDict.end() && !itTrim->second.empty()) {
                        translated = stripped.substr(0, first) + itTrim->second + stripped.substr(last + 1);
                        res = true;
                    }
                }
            }
        }

        if (res) {
            FixLiteralEscapes(translated);
            return true;
        }
        return false;
    }

    bool TranslateText(const std::string& original, std::string& translated) {
        if (original.empty()) return false;
        if (!Il2CppUtils::ContainsJapanese(original)) return false;

        if (Config::Current.enable_story_translation && TranslateStory(original, translated)) {
            FixLiteralEscapes(translated);
            return true;
        }

        return false;
    }

    bool TranslateStoryBlock(const std::string& origText, const std::string& origName,
                             std::string& transText, std::string& transName) {
        if (!Config::Current.enable_story_translation || origText.empty()) return false;

        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        std::lock_guard<std::mutex> stateLock(g_storyStateMutex);

        std::string cleanText = NormalizeStoryNewlines(StripRubyAndTags(origText));
        std::string cleanName = StripRubyAndTags(origName);

        if (g_currentStoryId != 0) {
            auto itTl = g_storyTimelines.find(g_currentStoryId);
            if (itTl != g_storyTimelines.end()) {
                const auto& blocks = itTl->second.blocks;

                // 1. Try matching the expected sequential block
                if (g_currentBlockIndex < blocks.size()) {
                    const auto& blk = blocks[g_currentBlockIndex];
                    if (!blk.trans_text.empty()) {
                        bool nameMatch = origName.empty() || blk.name.empty() ||
                                         blk.name == origName || blk.name == cleanName ||
                                         blk.trans_name == origName || blk.trans_name == cleanName;
                        if (nameMatch) {
                            if (blk.text == origText || blk.text == cleanText) {
                                transText = blk.trans_text;
                                transName = !blk.trans_name.empty() ? blk.trans_name : blk.name;
                                g_currentBlockIndex++;
                                FixLiteralEscapes(transText);
                                FixLiteralEscapes(transName);
                                return true;
                            } else if (!cleanText.empty() && cleanText.length() >= 4 && blk.text.find(cleanText) == 0) {
                                transText = blk.trans_text;
                                transName = !blk.trans_name.empty() ? blk.trans_name : blk.name;
                                g_currentBlockIndex++;
                                FixLiteralEscapes(transText);
                                FixLiteralEscapes(transName);
                                return true;
                            }
                        }
                    }
                }

                // 2. Search sequentially starting from the current block index
                for (size_t i = g_currentBlockIndex; i < blocks.size(); ++i) {
                    if (!blocks[i].trans_text.empty()) {
                        bool nameMatch = origName.empty() || blocks[i].name.empty() ||
                                         blocks[i].name == origName || blocks[i].name == cleanName ||
                                         blocks[i].trans_name == origName || blocks[i].trans_name == cleanName;
                        if (nameMatch && (blocks[i].text == origText || blocks[i].text == cleanText)) {
                            transText = blocks[i].trans_text;
                            transName = !blocks[i].trans_name.empty() ? blocks[i].trans_name : blocks[i].name;
                            g_currentBlockIndex = i + 1;
                            FixLiteralEscapes(transText);
                            FixLiteralEscapes(transName);
                            return true;
                        }
                    }
                }

                // 3. Search anywhere in the story blocks with strict exact matching
                for (size_t i = 0; i < blocks.size(); ++i) {
                    if (!blocks[i].trans_text.empty()) {
                        bool nameMatch = origName.empty() || blocks[i].name.empty() ||
                                         blocks[i].name == origName || blocks[i].name == cleanName ||
                                         blocks[i].trans_name == origName || blocks[i].trans_name == cleanName;
                        if (nameMatch && (blocks[i].text == origText || blocks[i].text == cleanText)) {
                            transText = blocks[i].trans_text;
                            transName = !blocks[i].trans_name.empty() ? blocks[i].trans_name : blocks[i].name;
                            g_currentBlockIndex = i + 1;
                            FixLiteralEscapes(transText);
                            FixLiteralEscapes(transName);
                            return true;
                        }
                    }
                }
            }
        }

        auto itStr = g_storyDict.find(origText);
        if (itStr == g_storyDict.end()) itStr = g_storyDict.find(cleanText);
        if (itStr != g_storyDict.end() && !itStr->second.empty()) {
            transText = itStr->second;
            if (!origName.empty()) {
                auto itName = g_storyDict.find(origName);
                if (itName == g_storyDict.end()) itName = g_storyDict.find(cleanName);
                if (itName != g_storyDict.end()) transName = itName->second;
            }
            g_currentBlockIndex++;
            FixLiteralEscapes(transText);
            FixLiteralEscapes(transName);
            return true;
        }

        return false;
    }

    bool TranslateStoryChoice(int index, const std::string& original, std::string& translated) {
        if (!Config::Current.enable_story_translation || original.empty()) return false;

        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        std::lock_guard<std::mutex> stateLock(g_storyStateMutex);

        std::string cleanOrig = StripRubyAndTags(original);

        if (g_currentStoryId != 0) {
            auto itTl = g_storyTimelines.find(g_currentStoryId);
            if (itTl != g_storyTimelines.end()) {
                const auto& blocks = itTl->second.blocks;
                size_t blkIdx = (g_currentBlockIndex > 0) ? (g_currentBlockIndex - 1) : 0;
                if (blkIdx < blocks.size()) {
                    const auto& choices = blocks[blkIdx].choice_data_list;
                    if (index >= 0 && (size_t)index < choices.size()) {
                        translated = choices[index];
                        return true;
                    }
                }
            }
        }

        auto it = g_storyDict.find(original);
        if (it == g_storyDict.end()) it = g_storyDict.find(cleanOrig);
        if (it != g_storyDict.end() && !it->second.empty()) {
            translated = it->second;
            return true;
        }
        return false;
    }

    static std::string GetStoryTimelineRelativePath(int32_t storyId) {
        if (storyId <= 0) {
            return "storytimeline_common.json";
        }
        std::string s = std::to_string(storyId);
        if (s.length() >= 5) {
            std::string group = s.substr(0, 2);
            std::string chapter = s.substr(0, 4);
            return group + "/" + chapter + "/storytimeline_" + s + ".json";
        } else if (s.length() >= 3) {
            std::string group = s.substr(0, 2);
            return group + "/storytimeline_" + s + ".json";
        }
        return "storytimeline_" + s + ".json";
    }

    static void SaveDumpedStoryTimeline(int32_t storyId, const StoryTimelineData& timeline) {
        std::string relPath = GetStoryTimelineRelativePath(storyId);
        std::string dir = Config::GetDumpsDirectory() + "/dumped_stories";
        std::string path = dir + "/" + relPath;

        try {
            std::filesystem::path p(path);
            if (p.has_parent_path()) {
                std::filesystem::create_directories(p.parent_path());
            }
        } catch (...) {}

        std::ofstream file(path);
        if (!file.is_open()) return;

        file << "{\n";
        if (!timeline.title.empty()) {
            file << "  \"title\": \"" << EscapeJsonString(timeline.title) << "\",\n";
        } else if (storyId != 0) {
            file << "  \"story_id\": " << storyId << ",\n";
        }
        file << "  \"text_block_list\": [\n";

        for (size_t i = 0; i < timeline.blocks.size(); ++i) {
            const auto& blk = timeline.blocks[i];
            file << "    {\n";
            file << "      \"name\": \"" << EscapeJsonString(blk.name) << "\",\n";
            file << "      \"text\": \"" << EscapeJsonString(blk.text) << "\"";

            if (!blk.choice_data_list.empty()) {
                file << ",\n      \"choice_data_list\": [\n";
                for (size_t c = 0; c < blk.choice_data_list.size(); ++c) {
                    file << "        \"" << EscapeJsonString(blk.choice_data_list[c]) << "\""
                         << (c + 1 < blk.choice_data_list.size() ? ",\n" : "\n");
                }
                file << "      ]\n";
            } else {
                file << "\n";
            }

            file << "    }" << (i + 1 < timeline.blocks.size() ? ",\n" : "\n");
        }

        file << "  ]\n";
        file << "}\n";
    }

    void DumpStoryBlock(const std::string& speakerName, const std::string& text) {
        if (!Config::Current.dump_missing_strings || text.empty()) return;
        if (!Il2CppUtils::ContainsJapanese(text)) return;

        std::lock_guard<std::mutex> lock(g_dumpMutex);
        int32_t storyId = 0;
        std::string storyTitle;
        {
            std::lock_guard<std::mutex> stateLock(g_storyStateMutex);
            storyId = g_currentStoryId;
            storyTitle = g_currentStoryTitle;
        }
        if (storyId == 0) {
            storyId = GetActiveStoryId();
            if (storyId != 0) {
                std::lock_guard<std::mutex> stateLock(g_storyStateMutex);
                g_currentStoryId = storyId;
            }
        }

        auto& timeline = g_dumpedStoryTimelines[storyId];
        if (timeline.blocks.size() > 1) {
            return;
        }
        timeline.story_id = storyId;
        if (timeline.title.empty() && !storyTitle.empty()) {
            timeline.title = storyTitle;
        }

        std::string cleanText = NormalizeStoryNewlines(StripRubyAndTags(text));
        std::string cleanName = StripRubyAndTags(speakerName);

        if (!timeline.blocks.empty() && timeline.blocks.back().name == cleanName) {
            auto& lastText = timeline.blocks.back().text;
            if (lastText == cleanText) {
                return;
            }
            if (cleanText.find(lastText) == 0) {
                lastText = cleanText;
                SaveDumpedStoryTimeline(storyId, timeline);
                return;
            }
            if (lastText.find(cleanText) == 0) {
                return;
            }
        }

        StoryBlockEntry entry;
        entry.name = cleanName;
        entry.text = cleanText;
        timeline.blocks.push_back(entry);

        SaveDumpedStoryTimeline(storyId, timeline);
    }

    void DumpStoryChoice(const std::string& choiceText) {
        if (!Config::Current.dump_missing_strings || choiceText.empty()) return;
        if (!Il2CppUtils::ContainsJapanese(choiceText)) return;

        std::lock_guard<std::mutex> lock(g_dumpMutex);
        int32_t storyId = 0;
        {
            std::lock_guard<std::mutex> stateLock(g_storyStateMutex);
            storyId = g_currentStoryId;
        }
        if (storyId == 0) {
            storyId = GetActiveStoryId();
            if (storyId != 0) {
                std::lock_guard<std::mutex> stateLock(g_storyStateMutex);
                g_currentStoryId = storyId;
            }
        }

        std::string cleanChoice = StripRubyAndTags(choiceText);

        auto& timeline = g_dumpedStoryTimelines[storyId];
        if (timeline.blocks.size() > 1) {
            return;
        }
        if (!timeline.blocks.empty()) {
            auto& choices = timeline.blocks.back().choice_data_list;
            if (std::find(choices.begin(), choices.end(), cleanChoice) == choices.end()) {
                choices.push_back(cleanChoice);
                SaveDumpedStoryTimeline(storyId, timeline);
            }
        }
    }

    size_t GetLoadedStoryCount() {
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        return g_storyDict.size();
    }

    size_t GetLoadedStoryTimelineCount() {
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        return g_storyTimelines.size();
    }

    bool TranslateConstText(int32_t textId, std::string& outText) {
        if (!Config::Current.enable_ui_translation) return false;
        if (IsCollationTextId(textId)) return false;
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        auto it = g_constTextDict.find(textId);
        if (it != g_constTextDict.end() && !it->second.empty()) {
            outText = it->second;
            FixLiteralEscapes(outText);
            return true;
        }
        return false;
    }

    void DumpConstText(int32_t textId, const std::string& origText) {
        if (!Config::Current.dump_missing_strings || origText.empty()) return;
        if (IsCollationTextId(textId)) return;
        if (!Il2CppUtils::ContainsJapanese(origText)) return;

        {
            std::shared_lock<std::shared_mutex> dictLock(g_dictMutex);
            if (g_constTextKnownKeys.find(textId) != g_constTextKnownKeys.end()) return;
            if (g_constTextDict.find(textId) != g_constTextDict.end()) return;
        }

        std::lock_guard<std::mutex> lock(g_dumpMutex);
        if (g_dumpedConstText.find(textId) != g_dumpedConstText.end()) return;

        g_dumpedConstText[textId] = origText;
        g_dirtyConstText.store(true);
    }

    size_t GetLoadedConstTextCount() {
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        return g_constTextDict.size();
    }

    bool TranslateMasterDB(const std::string& tableName, const std::string& rowKey, int32_t colIdx, const std::string& origText, std::string& outTranslated) {
        if (!Config::Current.enable_master_translation || tableName.empty() || rowKey.empty()) return false;
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);

        auto tryFind = [&](const std::string& tbl, const std::string& rKey, int32_t cIdx) -> bool {
            auto itTbl = g_masterDBDict.find(tbl);
            if (itTbl == g_masterDBDict.end()) return false;
            auto itRow = itTbl->second.find(rKey);
            if (itRow == itTbl->second.end()) return false;
            auto itCol = itRow->second.find(cIdx);
            if (itCol == itRow->second.end() || itCol->second.empty()) return false;
            if (itCol->second == origText) return false;
            outTranslated = itCol->second;
            FixLiteralEscapes(outTranslated);
            return true;
        };

        if (tryFind(tableName, rowKey, colIdx)) {
            return true;
        }

        // Cross-table fallback for character names (unit_name) duplicated across unit_profile,
        // unlock_unit_condition, unit_background, and story_data so translating unit_data.json
        // automatically localizes character names everywhere unless overridden.
        if (colIdx == 1 && (tableName == "unit_profile" || tableName == "unlock_unit_condition" || tableName == "unit_background")) {
            if (tryFind("unit_data", rowKey, 1)) {
                return true;
            }
        } else if (colIdx == 3 && tableName == "story_data" && rowKey.size() == 4) {
            if (tryFind("unit_data", rowKey + "01", 1)) {
                return true;
            }
        }

        return false;
    }

    void DumpMasterDB(const std::string& tableName, const std::string& rowKey, int32_t colIdx, const std::string& origText) {
        if (!Config::Current.dump_missing_strings || tableName.empty() || rowKey.empty() || origText.empty()) return;
        if (!Il2CppUtils::ContainsJapanese(origText)) return;

        std::string compositeKey = rowKey + ":" + std::to_string(colIdx);
        {
            std::shared_lock<std::shared_mutex> dictLock(g_dictMutex);
            auto itKnownTbl = g_masterDBKnownKeys.find(tableName);
            if (itKnownTbl != g_masterDBKnownKeys.end()) {
                if (itKnownTbl->second.find(compositeKey) != itKnownTbl->second.end()) {
                    return;
                }
            }
        }

        std::lock_guard<std::mutex> lock(g_dumpMutex);
        auto& colMap = g_dumpedMasterDB[tableName][rowKey];
        if (colMap.find(colIdx) != colMap.end()) {
            return;
        }
        colMap[colIdx] = origText;
        g_dirtyDumpedMasterTables.insert(tableName);
    }

    void FlushDumpedMasterDB() {
        std::unordered_map<std::string, MasterTableData> snapshot;
        {
            std::lock_guard<std::mutex> lock(g_dumpMutex);
            if (g_dirtyDumpedMasterTables.empty()) return;
            g_dirtyDumpedMasterTables.clear();
            snapshot = g_dumpedMasterDB;
        }
        SaveDumpedMasterDBSnapshot(snapshot);
    }

    size_t GetLoadedMasterDBCount() {
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        return g_loadedMasterDBEntryCount;
    }

    size_t GetLoadedMasterDBTableCount() {
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        return g_masterDBDict.size();
    }

    void MarkKnownDynamicString(const std::string& text) {
        if (text.empty()) return;
        std::lock_guard<std::mutex> lock(g_knownDynamicMutex);
        g_knownDynamicStrings.insert(text);
    }

    bool IsKnownDynamicString(const std::string& text) {
        if (text.empty()) return false;
        std::lock_guard<std::mutex> lock(g_knownDynamicMutex);
        return g_knownDynamicStrings.find(text) != g_knownDynamicStrings.end();
    }

    bool TranslateUIPath(const std::string& hierarchyPath, const std::string& origText, std::string& outTranslated) {
        if (!Config::Current.enable_ui_translation || hierarchyPath.empty() || origText.empty()) return false;
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);

        auto tryLookup = [&](const std::string& pathKey) -> bool {
            auto itPath = g_uiPathDict.find(pathKey);
            if (itPath == g_uiPathDict.end()) return false;
            const auto& strMap = itPath->second;

            auto itStr = strMap.find(origText);
            if (itStr != strMap.end() && !itStr->second.empty()) {
                outTranslated = itStr->second;
                FixLiteralEscapes(outTranslated);
                return true;
            }
            auto itWild = strMap.find("");
            if (itWild != strMap.end() && !itWild->second.empty()) {
                outTranslated = itWild->second;
                FixLiteralEscapes(outTranslated);
                return true;
            }
            return false;
        };

        if (tryLookup(hierarchyPath)) return true;
        if (hierarchyPath != "*" && tryLookup("*")) return true;
        return false;
    }

    void DumpUIPath(const std::string& hierarchyPath, const std::string& origText) {
        if (!Config::Current.dump_missing_strings || hierarchyPath.empty() || origText.empty()) return;
        if (!Il2CppUtils::ContainsJapanese(origText)) return;
        if (IsKnownDynamicString(origText)) return;

        {
            std::shared_lock<std::shared_mutex> dictLock(g_dictMutex);
            auto itKnownPath = g_uiPathKnownKeys.find(hierarchyPath);
            if (itKnownPath != g_uiPathKnownKeys.end()) {
                if (itKnownPath->second.find(origText) != itKnownPath->second.end() ||
                    itKnownPath->second.find("") != itKnownPath->second.end()) {
                    return;
                }
            }
            auto itWildPath = g_uiPathKnownKeys.find("*");
            if (itWildPath != g_uiPathKnownKeys.end()) {
                if (itWildPath->second.find(origText) != itWildPath->second.end()) {
                    return;
                }
            }
        }

        std::lock_guard<std::mutex> lock(g_dumpMutex);
        auto& strMap = g_dumpedUIPaths[hierarchyPath];
        if (strMap.find(origText) != strMap.end()) {
            return;
        }
        strMap[origText] = "";
        g_dirtyUIPaths.store(true);
    }

    void FlushDumpedUIPaths() {
        if (!g_dirtyUIPaths.exchange(false)) return;
        UIPathTableData snapshot;
        {
            std::lock_guard<std::mutex> lock(g_dumpMutex);
            snapshot = g_dumpedUIPaths;
        }
        SaveDumpedUIPathsSnapshot(snapshot);
    }

    size_t GetLoadedUIPathCount() {
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        return g_loadedUIPathEntryCount;
    }

    size_t GetLoadedUIPathNodeCount() {
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        return g_uiPathDict.size();
    }

    bool HasStoryTimeline(int32_t storyId) {
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        auto it = g_storyTimelines.find(storyId);
        if (it != g_storyTimelines.end() && !it->second.blocks.empty()) {
            return true;
        }
        return false;
    }

    bool GetStoryTimelineBlock(int32_t storyId, size_t blockIdx, std::string& outTransText, std::string& outTransName) {
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        auto it = g_storyTimelines.find(storyId);
        if (it == g_storyTimelines.end()) return false;
        if (blockIdx >= it->second.blocks.size()) return false;
        const auto& blk = it->second.blocks[blockIdx];
        if (blk.trans_text.empty() && blk.trans_name.empty()) return false;
        outTransText = blk.trans_text;
        outTransName = !blk.trans_name.empty() ? blk.trans_name : blk.name;
        FixLiteralEscapes(outTransText);
        FixLiteralEscapes(outTransName);
        return true;
    }

    bool TranslateTimelineChoice(int32_t storyId, size_t blockIdx, size_t choiceIdx, const std::string& origChoice, std::string& outTransChoice) {
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        auto it = g_storyTimelines.find(storyId);
        if (it != g_storyTimelines.end()) {
            if (blockIdx < it->second.blocks.size()) {
                const auto& choices = it->second.blocks[blockIdx].choice_data_list;
                if (choiceIdx < choices.size() && !choices[choiceIdx].empty()) {
                    outTransChoice = choices[choiceIdx];
                    FixLiteralEscapes(outTransChoice);
                    return true;
                }
            }
        }
        return TranslateText(origChoice, outTransChoice);
    }

    std::string StripRubyOnly(const std::string& input) {
        std::string out;
        out.reserve(input.size());
        size_t i = 0;
        while (i < input.size()) {
            if (input[i] == '[') {
                if (input.compare(i, 5, "[rub:") == 0) {
                    size_t sep = input.find(']', i + 5);
                    if (sep != std::string::npos) {
                        i = sep + 1;
                        continue;
                    }
                } else if (input.compare(i, 6, "[/rub]") == 0) {
                    i += 6;
                    continue;
                } else if (input.compare(i, 5, "[dot]") == 0) {
                    i += 5;
                    continue;
                } else if (input.compare(i, 6, "[/dot]") == 0) {
                    i += 6;
                    continue;
                }
            }
            out.push_back(input[i]);
            i++;
        }
        return out;
    }

    std::string NormalizeStoryNewlines(const std::string& input) {
        if (input.empty()) return "";

        std::string intermediate;
        intermediate.reserve(input.size());

        // 1. Convert literal "\\n" and "\r" into single '\n'
        for (size_t i = 0; i < input.size(); ++i) {
            if (input[i] == '\\' && i + 1 < input.size() && input[i + 1] == 'n') {
                intermediate.push_back('\n');
                i++; // skip 'n'
            } else if (input[i] == '\r') {
                if (i + 1 < input.size() && input[i + 1] == '\n') {
                    continue; // skip \r in \r\n
                }
                intermediate.push_back('\n');
            } else {
                intermediate.push_back(input[i]);
            }
        }

        // 2. Collapse consecutive '\n' to a single '\n'
        std::string out;
        out.reserve(intermediate.size());
        bool lastWasNewline = false;

        for (char c : intermediate) {
            if (c == '\n') {
                if (!lastWasNewline) {
                    out.push_back('\n');
                    lastWasNewline = true;
                }
            } else {
                out.push_back(c);
                lastWasNewline = false;
            }
        }

        // 3. Trim leading and trailing newlines
        size_t start = 0;
        while (start < out.size() && out[start] == '\n') start++;
        size_t end = out.size();
        while (end > start && out[end - 1] == '\n') end--;

        return out.substr(start, end - start);
    }

    void SaveFullStoryTimeline(int32_t storyId, const std::string& storyTitle, const std::vector<std::pair<std::string, std::string>>& pages, const std::vector<std::vector<std::string>>& choices) {
        std::lock_guard<std::mutex> lock(g_dumpMutex);
        StoryTimelineData timeline;
        timeline.story_id = storyId;
        timeline.title = storyTitle;
        for (size_t i = 0; i < pages.size(); ++i) {
            StoryBlockEntry entry;
            entry.name = StripRubyOnly(pages[i].first);
            entry.text = NormalizeStoryNewlines(StripRubyOnly(pages[i].second));
            if (i < choices.size()) {
                for (const auto& ch : choices[i]) {
                    entry.choice_data_list.push_back(NormalizeStoryNewlines(StripRubyOnly(ch)));
                }
            }
            timeline.blocks.push_back(entry);
        }
        g_dumpedStoryTimelines[storyId] = timeline;
        SaveDumpedStoryTimeline(storyId, timeline);
    }

}
