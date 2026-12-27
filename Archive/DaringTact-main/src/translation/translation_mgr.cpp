#include "translation_mgr.h"
#include "texture_mgr.h"
#include "config.h"
#include "json_utils.h"
#include "il2cpp/il2cpp_utils.h"
#include "logger.h"
#include "platform.h"
#include <fstream>
#include <sstream>
#include <iostream>
#include <filesystem>
#include <vector>
#include <deque>
#include <algorithm>
#include <cctype>
#include <thread>
#include <atomic>
#include <chrono>
#include <ctime>

namespace Translation {
    struct StoryBlockEntry {
        std::string name;
        std::string text;
        std::string trans_name;
        std::string trans_text;
        std::string orig_name;
        std::string orig_text;
        std::vector<std::string> choice_data_list;
        uint32_t source_line = 0;
    };

    struct StoryTimelineData {
        int32_t story_id = 0;
        std::string title;
        std::string source_file;
        std::vector<StoryBlockEntry> blocks;
    };

    static std::shared_mutex g_dictMutex;
    static std::shared_mutex g_storyMutex;
    static std::unordered_map<std::string, std::string> g_storyDict;
    static std::unordered_map<std::string, std::string> g_activeStoryDict;

    // Source file tracking & Runtime Text Debugger
    static std::string g_storyDictSourceFile;
    static std::string g_constTextSourceFile;
    static std::string g_uiPathsSourceFile;
    static std::unordered_map<std::string, std::string> g_masterDBSourceFiles;
    static std::unordered_map<int, std::string> g_movieSubSourceFiles;

    static std::mutex g_debugMutex;
    static std::deque<TextDebugEntry> g_debugHistory;
    static uint64_t g_debugSeq = 0;
    static std::atomic<bool> g_textDebugEnabled{ true };
    static constexpr size_t kMaxTextDebugEntries = 180;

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

    static bool ReadValidatedTranslationJson(const std::string& filePath, std::string& outContent, char expectedRoot = '{') {
        std::string err;
        JsonUtils::LoadStatus st = JsonUtils::LoadValidatedJsonFile(filePath, outContent, &err, expectedRoot);
        if (st == JsonUtils::LoadStatus::Invalid) {
            Log("[JsonLinter] Rejected malformed JSON '%s': %s\n", filePath.c_str(), err.c_str());
            return false;
        }
        return st == JsonUtils::LoadStatus::Ok;
    }

    static void LoadDictionaryFile(const std::string& filePath, std::unordered_map<std::string, std::string>& dict) {
        std::string content;
        if (!ReadValidatedTranslationJson(filePath, content)) return;

        size_t idx = 0;
        while (idx < content.size()) {
            size_t keyStartQuote = content.find('"', idx);
            if (keyStartQuote == std::string::npos) break;

            size_t keyEndQuote = JsonUtils::FindClosingQuote(content, keyStartQuote + 1);
            if (keyEndQuote == std::string::npos) break;

            std::string key = content.substr(keyStartQuote + 1, keyEndQuote - keyStartQuote - 1);
            size_t colon = content.find(':', keyEndQuote + 1);
            if (colon == std::string::npos) break;

            size_t valStartQuote = content.find('"', colon + 1);
            if (valStartQuote == std::string::npos) break;

            size_t valEndQuote = JsonUtils::FindClosingQuote(content, valStartQuote + 1);
            if (valEndQuote == std::string::npos) break;

            std::string val = content.substr(valStartQuote + 1, valEndQuote - valStartQuote - 1);
            std::string unKey = JsonUtils::UnescapeString(key);
            std::string unVal = JsonUtils::UnescapeString(val);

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
            file << "  \"" << pair.first << "\": \"" << JsonUtils::EscapeString(pair.second) << "\""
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
        std::string content;
        if (!ReadValidatedTranslationJson(filePath, content)) return;

        size_t idx = 0;
        while (idx < content.size()) {
            size_t keyStartQuote = content.find('"', idx);
            if (keyStartQuote == std::string::npos) break;

            size_t keyEndQuote = JsonUtils::FindClosingQuote(content, keyStartQuote + 1);
            if (keyEndQuote == std::string::npos) break;

            std::string key = content.substr(keyStartQuote + 1, keyEndQuote - keyStartQuote - 1);
            size_t colon = content.find(':', keyEndQuote + 1);
            if (colon == std::string::npos) break;

            size_t valStartQuote = content.find('"', colon + 1);
            if (valStartQuote == std::string::npos) break;

            size_t valEndQuote = JsonUtils::FindClosingQuote(content, valStartQuote + 1);
            if (valEndQuote == std::string::npos) break;

            std::string val = content.substr(valStartQuote + 1, valEndQuote - valStartQuote - 1);
            std::string unVal = JsonUtils::UnescapeString(val);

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
        std::string content;
        if (!ReadValidatedTranslationJson(filePath, content)) return;

        size_t idx = 0;
        while (idx < content.size()) {
            size_t keyStartQuote = content.find('"', idx);
            if (keyStartQuote == std::string::npos) break;

            size_t keyEndQuote = JsonUtils::FindClosingQuote(content, keyStartQuote + 1);
            if (keyEndQuote == std::string::npos) break;

            std::string key = content.substr(keyStartQuote + 1, keyEndQuote - keyStartQuote - 1);
            size_t colon = content.find(':', keyEndQuote + 1);
            if (colon == std::string::npos) break;

            size_t valStartQuote = content.find('"', colon + 1);
            if (valStartQuote == std::string::npos) break;

            size_t valEndQuote = JsonUtils::FindClosingQuote(content, valStartQuote + 1);
            if (valEndQuote == std::string::npos) break;

            std::string val = content.substr(valStartQuote + 1, valEndQuote - valStartQuote - 1);
            std::string unVal = JsonUtils::UnescapeString(val);

            try {
                int32_t textId = std::stoi(key);
                g_dumpedConstText[textId] = unVal;
                if (!unVal.empty()) {
                    MarkKnownDynamicString(unVal);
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

    // Distinguishes untouched Japanese story fields from translations that happen to retain
    // CJK punctuation (e.g. '、', '。', '「', '」', '　') alongside non-Japanese text.
    bool IsUntranslatedJapaneseStoryField(const std::string& text) {
        if (text.empty()) return false;
        bool hasKanaOrKanji = false;
        bool hasCjkPunct = false;
        bool hasAsciiAlnum = false;

        size_t i = 0;
        while (i < text.size()) {
            unsigned char b = (unsigned char)text[i];
            if (b == '{' || b == '[') {
                char closeCh = (b == '{') ? '}' : ']';
                size_t closePos = text.find(closeCh, i + 1);
                if (closePos != std::string::npos) {
                    i = closePos + 1;
                    continue;
                }
            }

            uint32_t cp = 0;
            size_t len = 1;
            if (b < 0x80) {
                cp = b;
            } else if ((b & 0xE0) == 0xC0 && i + 1 < text.size()) {
                cp = ((b & 0x1F) << 6) | ((unsigned char)text[i + 1] & 0x3F);
                len = 2;
            } else if ((b & 0xF0) == 0xE0 && i + 2 < text.size()) {
                cp = ((b & 0x0F) << 12) | (((unsigned char)text[i + 1] & 0x3F) << 6) | ((unsigned char)text[i + 2] & 0x3F);
                len = 3;
            } else if ((b & 0xF8) == 0xF0 && i + 3 < text.size()) {
                cp = ((b & 0x07) << 18) | (((unsigned char)text[i + 1] & 0x3F) << 12) | (((unsigned char)text[i + 2] & 0x3F) << 6) | ((unsigned char)text[i + 3] & 0x3F);
                len = 4;
            }
            i += len;

            if ((cp >= 0x3040 && cp <= 0x309F) ||
                (cp >= 0x30A0 && cp <= 0x30FF) ||
                (cp >= 0x4E00 && cp <= 0x9FFF) ||
                (cp >= 0xFF66 && cp <= 0xFF9F)) {
                hasKanaOrKanji = true;
                break;
            }
            if ((cp >= 0x3000 && cp <= 0x303F) ||
                (cp >= 0xFF01 && cp <= 0xFF0F) ||
                (cp >= 0xFF1A && cp <= 0xFF20) ||
                (cp >= 0xFF3B && cp <= 0xFF40) ||
                (cp >= 0xFF5B && cp <= 0xFF65)) {
                hasCjkPunct = true;
            } else if ((cp >= 'A' && cp <= 'Z') ||
                       (cp >= 'a' && cp <= 'z') ||
                       (cp >= '0' && cp <= '9')) {
                hasAsciiAlnum = true;
            }
        }

        if (hasKanaOrKanji) return true;
        return hasCjkPunct && !hasAsciiAlnum;
    }

    static void LoadStoryTimelineFile(const std::string& filePath) {
        std::string content;
        if (!ReadValidatedTranslationJson(filePath, content)) return;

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

        size_t listEnd = JsonUtils::FindMatchingContainerEnd(content, openBracket, '[', ']');
        if (listEnd == std::string::npos) listEnd = content.size();

        StoryTimelineData timeline;
        timeline.story_id = storyId;
        timeline.source_file = filePath;

        size_t translatedBlocks = 0;
        size_t idx = openBracket + 1;
        uint32_t curLine = 1;
        size_t lastLinePos = 0;
        while (idx < listEnd) {
            size_t objStart = content.find('{', idx);
            if (objStart == std::string::npos || objStart >= listEnd) break;

            for (size_t p = lastLinePos; p < objStart; ++p) {
                if (content[p] == '\n') curLine++;
            }
            lastLinePos = objStart;

            size_t objEnd = JsonUtils::FindMatchingContainerEnd(content, objStart, '{', '}');
            if (objEnd == std::string::npos || objEnd > listEnd) break;

            std::string blockObj = content.substr(objStart, objEnd - objStart);

            uint32_t entryLine = curLine;
            size_t fieldPos = blockObj.find("\"trans_text\"");
            if (fieldPos == std::string::npos) fieldPos = blockObj.find("\"text\"");
            if (fieldPos != std::string::npos) {
                for (size_t p = 0; p < fieldPos; ++p) {
                    if (blockObj[p] == '\n') entryLine++;
                }
            }

            StoryBlockEntry entry;
            entry.source_line = entryLine;
            entry.name = ReplaceString(JsonUtils::ExtractStringField(blockObj, "name"), "{playername}", "{0}");
            entry.text = NormalizeStoryNewlines(ReplaceString(JsonUtils::ExtractStringField(blockObj, "text"), "{playername}", "{0}"));
            entry.trans_name = ReplaceString(JsonUtils::ExtractStringField(blockObj, "trans_name"), "{playername}", "{0}");
            entry.trans_text = NormalizeStoryNewlines(ReplaceString(JsonUtils::ExtractStringField(blockObj, "trans_text"), "{playername}", "{0}"));

            // Extract optional orig_name and orig_text
            std::string origName = ReplaceString(JsonUtils::ExtractStringField(blockObj, "orig_name"), "{playername}", "{0}");
            std::string origText = NormalizeStoryNewlines(ReplaceString(JsonUtils::ExtractStringField(blockObj, "orig_text"), "{playername}", "{0}"));
            entry.orig_name = origName;
            entry.orig_text = origText;

            entry.choice_data_list = JsonUtils::ExtractStringArray(blockObj, "choice_data_list");
            for (auto& ch : entry.choice_data_list) {
                ch = NormalizeStoryNewlines(ReplaceString(ch, "{playername}", "{0}"));
            }

            if (entry.trans_text.empty() && !entry.text.empty() && !IsUntranslatedJapaneseStoryField(entry.text)) {
                entry.trans_text = entry.text;
            }
            if (entry.trans_name.empty() && !entry.name.empty() && !IsUntranslatedJapaneseStoryField(entry.name)) {
                entry.trans_name = entry.name;
            }
            if (!entry.trans_text.empty()) {
                translatedBlocks++;
            }

            timeline.blocks.push_back(entry);
            idx = objEnd;
        }

        if (storyId != 0 && !timeline.blocks.empty()) {
            auto isCanonicalCategoryPath = [](const std::string& p) {
                return p.find("/Main/") != std::string::npos ||
                       p.find("/Event/") != std::string::npos ||
                       p.find("/Character/") != std::string::npos ||
                       p.find("/Other/") != std::string::npos;
            };

            std::unique_lock<std::shared_mutex> lock(g_storyMutex);
            auto existingIt = g_storyTimelines.find(storyId);
            if (existingIt != g_storyTimelines.end()) {
                size_t existingTranslated = 0;
                for (const auto& eb : existingIt->second.blocks) {
                    if (!eb.trans_text.empty() || (!eb.text.empty() && !IsUntranslatedJapaneseStoryField(eb.text))) {
                        existingTranslated++;
                    }
                }
                if (translatedBlocks < existingTranslated) {
                    return;
                }
                if (translatedBlocks == existingTranslated && timeline.blocks.size() < existingIt->second.blocks.size()) {
                    return;
                }
                if (translatedBlocks == existingTranslated && timeline.blocks.size() == existingIt->second.blocks.size() &&
                    !isCanonicalCategoryPath(filePath)) {
                    return;
                }
            }
            g_storyTimelines[storyId] = timeline;

            // Register fallback dictionary entries for stories with dumped Japanese text
            auto registerStoryEntry = [&](const std::string& orig, const std::string& trans) {
                if (orig.empty() || trans.empty() || orig == trans) return;
                g_storyDict[orig] = trans;

                std::string stripped = StripRubyAndTags(orig);
                if (!stripped.empty() && stripped != orig) {
                    g_storyDict[stripped] = trans;
                }

                std::string crlf = ReplaceString(orig, "\n", "\r\n");
                if (crlf != orig) {
                    g_storyDict[crlf] = trans;
                    std::string strippedCrlf = StripRubyAndTags(crlf);
                    if (!strippedCrlf.empty() && strippedCrlf != crlf) {
                        g_storyDict[strippedCrlf] = trans;
                    }
                }
                std::string lf = ReplaceString(orig, "\r\n", "\n");
                if (lf != orig) {
                    g_storyDict[lf] = trans;
                    std::string strippedLf = StripRubyAndTags(lf);
                    if (!strippedLf.empty() && strippedLf != lf) {
                        g_storyDict[strippedLf] = trans;
                    }
                }
                std::string flat = ReplaceString(lf, "\n", "");
                if (!flat.empty() && flat != lf) {
                    g_storyDict[flat] = trans;
                }
            };

            for (const auto& blk : timeline.blocks) {
                // 1. Text dictionary fallback
                if (!blk.orig_text.empty() && !blk.trans_text.empty()) {
                    registerStoryEntry(blk.orig_text, blk.trans_text);
                } else if (!blk.text.empty() && !blk.trans_text.empty() && blk.text != blk.trans_text) {
                    registerStoryEntry(blk.text, blk.trans_text);
                }

                // 2. Name dictionary fallback
                if (!blk.orig_name.empty() && !blk.trans_name.empty()) {
                    g_storyDict[blk.orig_name] = blk.trans_name;
                    std::string strippedName = StripRubyAndTags(blk.orig_name);
                    if (!strippedName.empty() && strippedName != blk.orig_name) {
                        g_storyDict[strippedName] = blk.trans_name;
                    }
                } else if (!blk.name.empty() && !blk.trans_name.empty() && blk.name != blk.trans_name) {
                    g_storyDict[blk.name] = blk.trans_name;
                    std::string strippedName = StripRubyAndTags(blk.name);
                    if (!strippedName.empty() && strippedName != blk.name) {
                        g_storyDict[strippedName] = blk.trans_name;
                    }
                }
            }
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
            file << "  \"" << JsonUtils::EscapeString(tblPair.first) << "\": {\n";
            size_t rowIdx = 0;
            for (const auto& rowPair : tblPair.second) {
                rowIdx++;
                file << "    \"" << JsonUtils::EscapeString(rowPair.first) << "\": {\n";
                size_t colIdx = 0;
                for (const auto& colPair : rowPair.second) {
                    colIdx++;
                    file << "      \"" << colPair.first << "\": \"" << JsonUtils::EscapeString(colPair.second) << "\""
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

            size_t rowKeyEnd = JsonUtils::FindClosingQuote(content, rowKeyStart + 1);
            if (rowKeyEnd == std::string::npos) break;

            std::string rowKey = JsonUtils::UnescapeString(content.substr(rowKeyStart + 1, rowKeyEnd - rowKeyStart - 1));
            size_t colon = content.find(':', rowKeyEnd + 1);
            if (colon == std::string::npos) break;

            size_t openBrace = content.find('{', colon + 1);
            if (openBrace == std::string::npos) break;

            size_t closeBrace = JsonUtils::FindMatchingContainerEnd(content, openBrace, '{', '}');
            if (closeBrace == std::string::npos) break;

            std::string rowBody = content.substr(openBrace + 1, (closeBrace > openBrace + 1) ? (closeBrace - openBrace - 2) : 0);

            // Parse inner "colIdx": "text" pairs
            size_t innerIdx = 0;
            while (innerIdx < rowBody.size()) {
                size_t colKeyStart = rowBody.find('"', innerIdx);
                if (colKeyStart == std::string::npos) break;

                size_t colKeyEnd = JsonUtils::FindClosingQuote(rowBody, colKeyStart + 1);
                if (colKeyEnd == std::string::npos) break;

                std::string colKeyStr = rowBody.substr(colKeyStart + 1, colKeyEnd - colKeyStart - 1);
                size_t innerColon = rowBody.find(':', colKeyEnd + 1);
                if (innerColon == std::string::npos) break;

                size_t valStart = rowBody.find('"', innerColon + 1);
                if (valStart == std::string::npos) break;

                size_t valEnd = JsonUtils::FindClosingQuote(rowBody, valStart + 1);
                if (valEnd == std::string::npos) break;

                std::string unVal = JsonUtils::UnescapeString(rowBody.substr(valStart + 1, valEnd - valStart - 1));
                try {
                    int32_t colNum = std::stoi(colKeyStr);
                    if (isDumped) {
                        g_dumpedMasterDB[tableName][rowKey][colNum] = unVal;
                        if (!unVal.empty()) {
                            MarkKnownDynamicString(unVal);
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
        std::string content;
        if (!ReadValidatedTranslationJson(filePath, content)) return;
        ParseMasterDBTableContent(content, tableName, isDumped);
    }

    static void LoadNestedMasterDBFile(const std::string& filePath, bool isDumped) {
        std::string content;
        if (!ReadValidatedTranslationJson(filePath, content)) return;

        size_t idx = 0;
        while (idx < content.size()) {
            size_t tblStartQuote = content.find('"', idx);
            if (tblStartQuote == std::string::npos) break;

            size_t tblEndQuote = JsonUtils::FindClosingQuote(content, tblStartQuote + 1);
            if (tblEndQuote == std::string::npos) break;

            std::string tableName = JsonUtils::UnescapeString(content.substr(tblStartQuote + 1, tblEndQuote - tblStartQuote - 1));
            size_t colon = content.find(':', tblEndQuote + 1);
            if (colon == std::string::npos) break;

            size_t openBrace = content.find('{', colon + 1);
            if (openBrace == std::string::npos) break;

            size_t closeBrace = JsonUtils::FindMatchingContainerEnd(content, openBrace, '{', '}');
            if (closeBrace == std::string::npos) break;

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
            file << "  \"" << JsonUtils::EscapeString(pathPair.first) << "\": {\n";
            size_t strCount = 0;
            for (const auto& strPair : pathPair.second) {
                strCount++;
                file << "    \"" << JsonUtils::EscapeString(strPair.first) << "\": \"" << JsonUtils::EscapeString(strPair.second) << "\""
                     << (strCount < pathPair.second.size() ? ",\n" : "\n");
            }
            file << "  }" << (pathCount < snapshot.size() ? ",\n" : "\n");
        }
        file << "}\n";
    }

    static bool ShouldSuppressUIPathDump(const std::string& hierarchyPath, const std::string& text) {
        if (hierarchyPath.find("ProgressBarTitle") != std::string::npos ||
            hierarchyPath.find("LabelPRogressPercent") != std::string::npos) {
            return true;
        }
        if (hierarchyPath.find("ViewStory") != std::string::npos &&
            (hierarchyPath.find("TextFrame/TextLabel") != std::string::npos ||
             hierarchyPath.find("TextFrame/DoubleLabel") != std::string::npos)) {
            return true;
        }
        if (text.find("Downloading") != std::string::npos ||
            text.find("Starting Game") != std::string::npos) {
            return true;
        }
        return false;
    }

    static void LoadUIPathsFile(const std::string& filePath, bool isDumped) {
        std::string content;
        if (!ReadValidatedTranslationJson(filePath, content)) return;

        size_t idx = 0;
        while (idx < content.size()) {
            size_t pathStartQuote = content.find('"', idx);
            if (pathStartQuote == std::string::npos) break;

            size_t pathEndQuote = JsonUtils::FindClosingQuote(content, pathStartQuote + 1);
            if (pathEndQuote == std::string::npos) break;

            std::string uiPath = JsonUtils::UnescapeString(content.substr(pathStartQuote + 1, pathEndQuote - pathStartQuote - 1));
            size_t colon = content.find(':', pathEndQuote);
            if (colon == std::string::npos) break;

            size_t nextNonSpace = JsonUtils::SkipWhitespace(content, colon + 1);
            if (nextNonSpace >= content.size()) break;

            if (content[nextNonSpace] == '"') {
                // Direct path -> string mapping ("UI Root/.../Label": "Translated")
                size_t valStart = nextNonSpace;
                size_t valEnd = JsonUtils::FindClosingQuote(content, valStart + 1);
                if (valEnd == std::string::npos) break;
                std::string unVal = JsonUtils::UnescapeString(content.substr(valStart + 1, valEnd - valStart - 1));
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
            size_t closeBrace = JsonUtils::FindMatchingContainerEnd(content, openBrace, '{', '}');
            if (closeBrace == std::string::npos) break;

            std::string body = content.substr(openBrace + 1, closeBrace - openBrace - 2);
            size_t innerIdx = 0;
            while (innerIdx < body.size()) {
                size_t jpStart = body.find('"', innerIdx);
                if (jpStart == std::string::npos) break;

                size_t jpEnd = JsonUtils::FindClosingQuote(body, jpStart + 1);
                if (jpEnd == std::string::npos) break;

                std::string origJp = JsonUtils::UnescapeString(body.substr(jpStart + 1, jpEnd - jpStart - 1));
                size_t innerColon = body.find(':', jpEnd);
                if (innerColon == std::string::npos) break;

                size_t valStart = body.find('"', innerColon);
                if (valStart == std::string::npos) break;

                size_t valEnd = JsonUtils::FindClosingQuote(body, valStart + 1);
                if (valEnd == std::string::npos) break;

                std::string unVal = JsonUtils::UnescapeString(body.substr(valStart + 1, valEnd - valStart - 1));
                if (isDumped) {
                    if (!origJp.empty() && !ShouldSuppressUIPathDump(uiPath, origJp) && !IsKnownDynamicString(origJp)) {
                        g_dumpedUIPaths[uiPath][origJp] = unVal;
                    } else if (!origJp.empty()) {
                        g_dirtyUIPaths.store(true);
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

    static std::string ResolveTranslationFile(const std::string& filename) {
        std::string modDir = Config::GetModDirectory();
        std::string p1 = modDir + "/translations/" + filename;
        if (GetFileAttributesA(p1.c_str()) != INVALID_FILE_ATTRIBUTES) return p1;
        std::string p2 = modDir + "/" + filename;
        if (GetFileAttributesA(p2.c_str()) != INVALID_FILE_ATTRIBUTES) return p2;
        return p1;
    }

    static std::string ResolveTranslationDir(const std::string& dirName) {
        std::string modDir = Config::GetModDirectory();
        std::string p1 = modDir + "/translations/" + dirName;
        if (GetFileAttributesA(p1.c_str()) != INVALID_FILE_ATTRIBUTES) return p1;
        std::string p2 = modDir + "/" + dirName;
        if (GetFileAttributesA(p2.c_str()) != INVALID_FILE_ATTRIBUTES) return p2;
        return p1;
    }

    struct SingleSlotTemplate {
        std::string prefix;
        std::string suffix;
        std::string enTemplate;
    };

    struct SingleSlotBucketIndex {
        std::unordered_map<std::string, std::vector<SingleSlotTemplate>> byPrefix6;
        std::unordered_map<std::string, std::vector<SingleSlotTemplate>> bySuffix6;
    };

    static SingleSlotBucketIndex g_uiSlotIndex;
    static SingleSlotBucketIndex g_storySlotIndex;

    template <typename MapType>
    static void BuildSingleSlotIndex(const MapType& dict, SingleSlotBucketIndex& outIndex) {
        outIndex.byPrefix6.clear();
        outIndex.bySuffix6.clear();
        for (const auto& kv : dict) {
            const std::string& jp = kv.first;
            const std::string& en = kv.second;
            if (jp.size() < 18 || en.empty()) continue;
            size_t pos = jp.find("{0}");
            if (pos == std::string::npos) continue;
            if (jp.find("{0}", pos + 3) != std::string::npos) continue;
            if (jp.find("{1}") != std::string::npos) continue;
            if (en.find("{0}") == std::string::npos) continue;

            std::string prefix = jp.substr(0, pos);
            std::string suffix = jp.substr(pos + 3);
            if (prefix.size() + suffix.size() < 15) continue;

            SingleSlotTemplate tpl{prefix, suffix, en};
            if (prefix.size() >= 6) {
                outIndex.byPrefix6[prefix.substr(0, 6)].push_back(std::move(tpl));
            } else if (suffix.size() >= 6) {
                outIndex.bySuffix6[suffix.substr(suffix.size() - 6, 6)].push_back(std::move(tpl));
            }
        }
    }

    static bool IsValidCapturedSlotValue(const std::string& captured) {
        if (captured.empty() || captured.size() > 28) return false;
        for (size_t i = 0; i < captured.size(); ++i) {
            unsigned char c = static_cast<unsigned char>(captured[i]);
            if (c < 0x20 || c == '[' || c == ']' || c == '{' || c == '}') return false;
            if (c == 0xE3 && i + 2 < captured.size() && static_cast<unsigned char>(captured[i + 1]) == 0x80) {
                unsigned char b2 = static_cast<unsigned char>(captured[i + 2]);
                // Reject JP sentence punctuation '、' (81), '。' (82), '「' (8C), '」' (8D)
                if (b2 == 0x81 || b2 == 0x82 || b2 == 0x8C || b2 == 0x8D) return false;
            }
        }
        return true;
    }

    static bool MatchSingleSlotFromBucket(const std::vector<SingleSlotTemplate>& bucket,
                                          const std::string& orig,
                                          std::string& outTranslated) {
        for (const auto& tpl : bucket) {
            if (orig.size() <= tpl.prefix.size() + tpl.suffix.size()) continue;
            size_t capLen = orig.size() - tpl.prefix.size() - tpl.suffix.size();
            if (capLen == 0 || capLen > 28) continue;
            if (!tpl.prefix.empty() && orig.compare(0, tpl.prefix.size(), tpl.prefix) != 0) continue;
            if (!tpl.suffix.empty() && orig.compare(orig.size() - tpl.suffix.size(), tpl.suffix.size(), tpl.suffix) != 0) continue;

            std::string captured = orig.substr(tpl.prefix.size(), capLen);
            if (!IsValidCapturedSlotValue(captured)) continue;

            if (tpl.prefix.size() + tpl.suffix.size() >= 24 && GetPlayerName().empty()) {
                bool digitsOnly = std::all_of(captured.begin(), captured.end(), [](unsigned char c) {
                    return (c >= '0' && c <= '9') || c == '.' || c == ',';
                });
                if (!digitsOnly) {
                    SetPlayerName(captured);
                }
            }
            outTranslated = ReplaceString(tpl.enTemplate, "{0}", captured);
            return true;
        }
        return false;
    }

    static bool MatchSingleSlotIndexLocked(const SingleSlotBucketIndex& index,
                                           const std::string& orig,
                                           std::string& outTranslated) {
        if (orig.size() < 16) return false;
        if (orig.size() >= 6) {
            auto it = index.byPrefix6.find(orig.substr(0, 6));
            if (it != index.byPrefix6.end() && MatchSingleSlotFromBucket(it->second, orig, outTranslated)) {
                return true;
            }
            auto itSuf = index.bySuffix6.find(orig.substr(orig.size() - 6, 6));
            if (itSuf != index.bySuffix6.end() && MatchSingleSlotFromBucket(itSuf->second, orig, outTranslated)) {
                return true;
            }
        }
        return false;
    }

    // ------------------------------------------------------------------------
    // Movie Subtitle State & Helpers (Issue C, Zero PCRE2)
    // ------------------------------------------------------------------------
    static std::atomic<int> g_activeMovieId{0};
    static std::unordered_map<int, std::vector<MovieSubtitleCue>> g_movieSubtitles;

    static int NormalizeMovieIdInt(const std::string& rawId) {
        if (rawId.empty()) return 0;
        std::string lower = rawId;
        for (char& c : lower) {
            c = (char)std::tolower((unsigned char)c);
        }

        size_t idStart = std::string::npos;
        size_t pos1 = lower.find("storydata_movie_");
        if (pos1 != std::string::npos) {
            idStart = pos1 + 16;
        } else {
            size_t pos2 = lower.find("movie_");
            if (pos2 != std::string::npos) {
                idStart = pos2 + 6;
            } else {
                idStart = lower.find_first_of("0123456789");
            }
        }
        if (idStart == std::string::npos || idStart >= lower.size()) return 0;
        if (!isdigit((unsigned char)lower[idStart])) return 0;

        size_t idEnd = idStart;
        while (idEnd < lower.size() && isdigit((unsigned char)lower[idEnd])) {
            ++idEnd;
        }
        std::string idStr = lower.substr(idStart, idEnd - idStart);
        if (idStr.empty()) return 0;
        try {
            return std::stoi(idStr);
        } catch (...) {
            return 0;
        }
    }

    static void LoadMovieSubtitleFile(const std::string& filePath,
                                      std::unordered_map<int, std::vector<MovieSubtitleCue>>* targetMap = nullptr,
                                      std::unordered_map<int, std::string>* targetSourceFiles = nullptr) {
        std::string content;
        if (!ReadValidatedTranslationJson(filePath, content)) return;

        int movieId = 0;
        if (!JsonUtils::ExtractIntField(content, "movie_id", movieId) || movieId <= 0) {
            movieId = NormalizeMovieIdInt(filePath);
        }
        if (movieId <= 0) return;

        size_t cuesPos = content.find("\"subtitles\"");
        if (cuesPos == std::string::npos) {
            cuesPos = content.find("\"cues\"");
        }
        if (cuesPos == std::string::npos) return;

        size_t openBracket = content.find('[', cuesPos);
        if (openBracket == std::string::npos) return;

        std::vector<MovieSubtitleCue> cues;
        size_t idx = openBracket + 1;
        while (idx < content.size()) {
            size_t nextOpen = content.find('{', idx);
            size_t nextCloseBracket = content.find(']', idx);
            if (nextCloseBracket != std::string::npos && (nextOpen == std::string::npos || nextCloseBracket < nextOpen)) {
                break;
            }
            if (nextOpen == std::string::npos) break;
            size_t objStart = nextOpen;

            size_t objEnd = JsonUtils::FindMatchingContainerEnd(content, objStart, '{', '}');
            if (objEnd == std::string::npos) break;

            std::string cueObj = content.substr(objStart, objEnd - objStart);
            MovieSubtitleCue cue;
            JsonUtils::ExtractIntField(cueObj, "index", cue.index);
            if (!JsonUtils::ExtractFloatField(cueObj, "start_time", cue.start_time)) {
                JsonUtils::ExtractFloatField(cueObj, "start_sec", cue.start_time);
            }
            if (!JsonUtils::ExtractFloatField(cueObj, "end_time", cue.end_time)) {
                JsonUtils::ExtractFloatField(cueObj, "end_sec", cue.end_time);
            }

            std::string text = JsonUtils::ExtractStringField(cueObj, "text");
            if (text.empty()) {
                text = JsonUtils::ExtractStringField(cueObj, "trans");
            }
            FixLiteralEscapes(text);
            cue.text = text;

            cues.push_back(std::move(cue));
            idx = objEnd;
        }

        if (!cues.empty()) {
            std::sort(cues.begin(), cues.end(), [](const MovieSubtitleCue& a, const MovieSubtitleCue& b) {
                if (a.index != b.index) return a.index < b.index;
                return a.start_time < b.start_time;
            });
            if (targetMap) {
                (*targetMap)[movieId] = std::move(cues);
                if (targetSourceFiles) {
                    (*targetSourceFiles)[movieId] = filePath;
                } else {
                    g_movieSubSourceFiles[movieId] = filePath;
                }
            } else {
                std::unique_lock<std::shared_mutex> lock(g_dictMutex);
                g_movieSubtitles[movieId] = std::move(cues);
                g_movieSubSourceFiles[movieId] = filePath;
            }
        }
    }

    void LoadMovieSubtitles(const std::string& directoryPath) {
        std::string dir = directoryPath.empty() ? ResolveTranslationDir("movies") : directoryPath;
        std::vector<std::string> movieFiles;
        ScanDirectoryForStoryFiles(dir, movieFiles);
        std::unordered_map<int, std::vector<MovieSubtitleCue>> loaded;
        std::unordered_map<int, std::string> loadedSources;
        for (const auto& path : movieFiles) {
            LoadMovieSubtitleFile(path, &loaded, &loadedSources);
        }
        std::unique_lock<std::shared_mutex> lock(g_dictMutex);
        g_movieSubtitles = std::move(loaded);
        for (auto& kv : loadedSources) {
            g_movieSubSourceFiles[kv.first] = std::move(kv.second);
        }
    }

    void SetActiveMovieId(int movieId) {
        g_activeMovieId.store(movieId, std::memory_order_release);
    }

    void SetActiveMovieId(const std::string& movieId) {
        int id = NormalizeMovieIdInt(movieId);
        if (id > 0) {
            SetActiveMovieId(id);
        }
    }

    int GetActiveMovieId() {
        return g_activeMovieId.load(std::memory_order_acquire);
    }

    static void EnsureMovieSubtitleLoaded(int movieId) {
        if (movieId <= 0) return;
        {
            std::shared_lock<std::shared_mutex> lock(g_dictMutex);
            if (g_movieSubtitles.find(movieId) != g_movieSubtitles.end()) return;
        }
        std::string movieDir = ResolveTranslationDir("movies");
        std::string path = movieDir + "/movie_" + std::to_string(movieId) + ".json";
        std::error_code ec;
        if (std::filesystem::exists(path, ec)) {
            std::unique_lock<std::shared_mutex> lock(g_dictMutex);
            if (g_movieSubtitles.find(movieId) == g_movieSubtitles.end()) {
                LoadMovieSubtitleFile(path, &g_movieSubtitles);
            }
        }
    }

    bool HasMovieSubtitles(int movieId) {
        if (movieId <= 0) {
            movieId = GetActiveMovieId();
        }
        if (movieId <= 0) return false;
        EnsureMovieSubtitleLoaded(movieId);
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        auto it = g_movieSubtitles.find(movieId);
        return it != g_movieSubtitles.end() && !it->second.empty();
    }

    bool HasMovieSubtitles(const std::string& movieId) {
        int id = NormalizeMovieIdInt(movieId);
        return HasMovieSubtitles(id);
    }

    bool GetMovieSubtitleCues(int movieId, std::vector<MovieSubtitleCue>& outCues) {
        outCues.clear();
        if (movieId <= 0) {
            movieId = GetActiveMovieId();
        }
        if (movieId <= 0) return false;
        EnsureMovieSubtitleLoaded(movieId);
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        auto it = g_movieSubtitles.find(movieId);
        if (it == g_movieSubtitles.end() || it->second.empty()) return false;
        outCues = it->second;
        return true;
    }

    size_t GetLoadedMovieSubtitleCount() {
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        return g_movieSubtitles.size();
    }

    size_t GetLoadedMovieCueCount() {
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        size_t total = 0;
        for (const auto& kv : g_movieSubtitles) total += kv.second.size();
        return total;
    }

    bool TranslateMovieSubtitle(int movieId, int cueIndex, float cueStartTime,
                                const std::string& origText, std::string& out) {
        if (!Config::Current.enable_story_translation && !Config::Current.enable_ui_translation) return false;
        if (origText.empty() && cueIndex < 0 && cueStartTime < 0.0f) return false;

        if (movieId <= 0) {
            movieId = GetActiveMovieId();
        }
        if (movieId <= 0) return false;
        EnsureMovieSubtitleLoaded(movieId);

        {
            std::shared_lock<std::shared_mutex> lock(g_dictMutex);
            auto itSrc = g_movieSubSourceFiles.find(movieId);
            std::string movieSrcFile = (itSrc != g_movieSubSourceFiles.end()) ? itSrc->second : "";
            auto it = g_movieSubtitles.find(movieId);
            if (it != g_movieSubtitles.end() && !it->second.empty()) {
                const auto& cues = it->second;

                // 1. Timestamp lookup first if valid timestamp provided
                if (cueStartTime >= 0.0f) {
                    for (const auto& c : cues) {
                        if ((c.start_time - 0.1f <= cueStartTime && cueStartTime <= c.end_time + 0.1f) ||
                            std::abs(c.start_time - cueStartTime) <= 0.35f) {
                            if (!c.text.empty() && c.text != origText) {
                                out = c.text;
                                RecordTextDebug("Story", "MovieSubtitle",
                                                "movieId=" + std::to_string(movieId) + " cue=" + std::to_string(c.index),
                                                origText, out, movieSrcFile, 0, true);
                                return true;
                            }
                        }
                    }
                }

                // 2. Cue index lookup (matching c.index == cueIndex, not raw vector index)
                if (cueIndex >= 0) {
                    for (const auto& c : cues) {
                        if (c.index == cueIndex) {
                            if (cueStartTime >= 0.0f && std::abs(c.start_time - cueStartTime) > 1.0f) {
                                break;
                            }
                            if (!c.text.empty() && c.text != origText) {
                                out = c.text;
                                RecordTextDebug("Story", "MovieSubtitle",
                                                "movieId=" + std::to_string(movieId) + " cue=" + std::to_string(c.index),
                                                origText, out, movieSrcFile, 0, true);
                                return true;
                            }
                            break;
                        }
                    }
                }
            }
        }

        // 3. Fallback to storyDict and uiPathDict["*"]
        if (!origText.empty()) {
            {
                std::shared_lock<std::shared_mutex> storyLock(g_storyMutex);
                auto itStory = g_storyDict.find(origText);
                if (itStory != g_storyDict.end() && !itStory->second.empty() && itStory->second != origText) {
                    out = itStory->second;
                    RecordTextDebug("Story", "StoryDict",
                                    "movieId=" + std::to_string(movieId),
                                    origText, out, g_storyDictSourceFile, 0, true);
                    return true;
                }
            }
            {
                std::shared_lock<std::shared_mutex> lock(g_dictMutex);
                auto itWild = g_uiPathDict.find("*");
                if (itWild != g_uiPathDict.end()) {
                    auto itExact = itWild->second.find(origText);
                    if (itExact != itWild->second.end() && !itExact->second.empty() && itExact->second != origText) {
                        out = itExact->second;
                        RecordTextDebug("Story", "UIPath(*)",
                                        "movieId=" + std::to_string(movieId),
                                        origText, out, g_uiPathsSourceFile, 0, true);
                        return true;
                    }
                }
            }
        }

        return false;
    }

    bool TranslateMovieSubtitle(const std::string& origText, size_t cueIndexHint,
                                std::string& outTranslated, size_t* outMatchedCueIndex) {
        int activeId = GetActiveMovieId();
        bool res = TranslateMovieSubtitle(activeId, (int)cueIndexHint, -1.0f, origText, outTranslated);
        if (res && outMatchedCueIndex) {
            *outMatchedCueIndex = cueIndexHint;
        }
        return res;
    }

    void Reload() {
        {
            std::unique_lock<std::shared_mutex> storyLock(g_storyMutex);
            g_storyDict.clear();
            g_storyTimelines.clear();
            g_storyDictSourceFile = ResolveTranslationFile("story.json");
            LoadDictionaryFile(g_storyDictSourceFile, g_storyDict);
        }

        std::vector<std::string> storyFiles;
        ScanDirectoryForStoryFiles(ResolveTranslationDir("stories"), storyFiles);
        for (const auto& path : storyFiles) {
            LoadStoryTimelineFile(path);
        }

        size_t constCount = 0;
        size_t uiEntryCount = 0;
        size_t uiNodeCount = 0;
        size_t masterEntryCount = 0;
        size_t masterTableCount = 0;
        size_t movieCount = 0;
        size_t movieCueCount = 0;

        {
            std::unique_lock<std::shared_mutex> lock(g_dictMutex);
            g_constTextDict.clear();
            g_constTextKnownKeys.clear();
            g_masterDBDict.clear();
            g_masterDBKnownKeys.clear();
            g_loadedMasterDBEntryCount = 0;
            g_uiPathDict.clear();
            g_uiPathKnownKeys.clear();
            g_loadedUIPathEntryCount = 0;
            g_movieSubtitles.clear();

            std::string dumpsDir = Config::GetDumpsDirectory() + "/";

            g_masterDBSourceFiles.clear();
            g_movieSubSourceFiles.clear();

            g_constTextSourceFile = ResolveTranslationFile("const_text.json");
            LoadConstTextFile(g_constTextSourceFile, g_constTextDict);

            std::string dumpedConstPath = dumpsDir + "dumped_const_text.json";
            if (GetFileAttributesA(dumpedConstPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                LoadDumpedConstTextFile(dumpedConstPath);
            } else {
                LoadDumpedConstTextFile(ResolveTranslationFile("dumped_const_text.json"));
            }

            g_uiPathsSourceFile = ResolveTranslationFile("ui_paths.json");
            LoadUIPathsFile(g_uiPathsSourceFile, false);

            {
                std::lock_guard<std::mutex> dumpLock(g_dumpMutex);
                g_dumpedUIPaths.clear();
                std::string dumpedUiPath = dumpsDir + "dumped_ui_paths.json";
                if (GetFileAttributesA(dumpedUiPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    LoadUIPathsFile(dumpedUiPath, true);
                } else {
                    LoadUIPathsFile(ResolveTranslationFile("dumped_ui_paths.json"), true);
                }
            }

        // Load primary nested master.json first
        std::string masterJsonPath = ResolveTranslationFile("master.json");
        if (GetFileAttributesA(masterJsonPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            g_masterDBSourceFiles["*master.json*"] = masterJsonPath;
            LoadNestedMasterDBFile(masterJsonPath, false);
        }

        // Overlay any modular or legacy table files from translations/master/*.json
        std::vector<std::string> masterFiles;
        ScanDirectoryForStoryFiles(ResolveTranslationDir("master"), masterFiles);
        for (const auto& path : masterFiles) {
            std::string tbl = GetTableNameFromPath(path);
            if (!tbl.empty()) {
                g_masterDBSourceFiles[tbl] = path;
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
                std::string legacyDumpedMasterPath = ResolveTranslationFile("dumped_master.json");
                if (GetFileAttributesA(legacyDumpedMasterPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    LoadNestedMasterDBFile(legacyDumpedMasterPath, true);
                }
            }

            // Also load any legacy per-table files from dumped_master/*.json for seamless migration
            std::vector<std::string> dumpedMasterFiles;
            ScanDirectoryForStoryFiles(dumpsDir + "dumped_master", dumpedMasterFiles);
            if (dumpedMasterFiles.empty()) {
                ScanDirectoryForStoryFiles(ResolveTranslationDir("dumped_master"), dumpedMasterFiles);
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

            // Load movie subtitle files
            std::vector<std::string> movieFiles;
            ScanDirectoryForStoryFiles(ResolveTranslationDir("movies"), movieFiles);
            for (const auto& path : movieFiles) {
                LoadMovieSubtitleFile(path, &g_movieSubtitles);
            }

            constCount = g_constTextDict.size();
            uiEntryCount = g_loadedUIPathEntryCount;
            uiNodeCount = g_uiPathDict.size();
            masterEntryCount = g_loadedMasterDBEntryCount;
            masterTableCount = g_masterDBDict.size();
            movieCount = g_movieSubtitles.size();
            for (const auto& kv : g_movieSubtitles) movieCueCount += kv.second.size();
        }

        // Auto-purge dumped_ui_paths.json against ui_paths.json, dynamic strings, noise filters, and story.json
        bool uiPathsPurged = false;
        {
            std::shared_lock<std::shared_mutex> dictLock(g_dictMutex);
            std::lock_guard<std::mutex> dumpLock(g_dumpMutex);
            auto itWildKnown = g_uiPathKnownKeys.find("*");
            for (auto pathIt = g_dumpedUIPaths.begin(); pathIt != g_dumpedUIPaths.end(); ) {
                auto itKnownPath = g_uiPathKnownKeys.find(pathIt->first);
                if (itKnownPath != g_uiPathKnownKeys.end() && itKnownPath->second.find("") != itKnownPath->second.end()) {
                    pathIt = g_dumpedUIPaths.erase(pathIt);
                    uiPathsPurged = true;
                    continue;
                }
                auto& strMap = pathIt->second;
                for (auto strIt = strMap.begin(); strIt != strMap.end(); ) {
                    bool knownUi = (itKnownPath != g_uiPathKnownKeys.end() && itKnownPath->second.find(strIt->first) != itKnownPath->second.end()) ||
                                   (itWildKnown != g_uiPathKnownKeys.end() && itWildKnown->second.find(strIt->first) != itWildKnown->second.end());
                    if (knownUi || ShouldSuppressUIPathDump(pathIt->first, strIt->first) || IsKnownDynamicString(strIt->first)) {
                        strIt = strMap.erase(strIt);
                        uiPathsPurged = true;
                    } else {
                        ++strIt;
                    }
                }
                if (strMap.empty()) {
                    pathIt = g_dumpedUIPaths.erase(pathIt);
                } else {
                    ++pathIt;
                }
            }
        }

        size_t storyCount = 0;
        size_t storyTimelineCount = 0;
        {
            std::shared_lock<std::shared_mutex> storyLock(g_storyMutex);
            storyCount = g_storyDict.size();
            storyTimelineCount = g_storyTimelines.size();

            std::lock_guard<std::mutex> dumpLock(g_dumpMutex);
            for (auto pathIt = g_dumpedUIPaths.begin(); pathIt != g_dumpedUIPaths.end(); ) {
                auto& strMap = pathIt->second;
                for (auto strIt = strMap.begin(); strIt != strMap.end(); ) {
                    std::string norm = NormalizeStoryNewlines(StripRubyAndTags(strIt->first));
                    std::string flat = ReplaceString(norm, "\n", "");
                    bool inStory = (g_storyDict.find(strIt->first) != g_storyDict.end()) ||
                                   (!norm.empty() && g_storyDict.find(norm) != g_storyDict.end()) ||
                                   (!flat.empty() && g_storyDict.find(flat) != g_storyDict.end());
                    if (inStory) {
                        strIt = strMap.erase(strIt);
                        uiPathsPurged = true;
                    } else {
                        ++strIt;
                    }
                }
                if (strMap.empty()) {
                    pathIt = g_dumpedUIPaths.erase(pathIt);
                } else {
                    ++pathIt;
                }
            }
            if (uiPathsPurged) {
                SaveDumpedUIPathsSnapshot(g_dumpedUIPaths);
            }
        }

        {
            std::unique_lock<std::shared_mutex> dictWriteLock(g_dictMutex);
            auto itWild = g_uiPathDict.find("*");
            if (itWild != g_uiPathDict.end()) {
                BuildSingleSlotIndex(itWild->second, g_uiSlotIndex);
            } else {
                g_uiSlotIndex.byPrefix6.clear();
                g_uiSlotIndex.bySuffix6.clear();
            }
        }
        {
            std::unique_lock<std::shared_mutex> storyWriteLock(g_storyMutex);
            BuildSingleSlotIndex(g_storyDict, g_storySlotIndex);
        }

        char logBuf[512];
        snprintf(logBuf, sizeof(logBuf),
                 "[Translation] Loaded %zu ConstText strings, %zu UIPath entries (%zu paths), %zu MasterDB entries (%zu tables), %zu Story strings, %zu Story Timelines, %zu Movie Subtitles (%zu cues).",
                 constCount, uiEntryCount, uiNodeCount, masterEntryCount, masterTableCount, storyCount, storyTimelineCount,
                 movieCount, movieCueCount);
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
        {
            std::unique_lock<std::shared_mutex> sLock(g_storyMutex);
            g_activeStoryDict.clear();
        }
        std::lock_guard<std::mutex> lock(g_storyStateMutex);
        g_currentStoryId = 0;
        g_currentStoryTitle = "";
        g_currentBlockIndex = 0;
        SetActiveMovieId(0);
    }

    static std::mutex g_playerNameMutex;
    static std::string g_playerName;

    void SetPlayerName(const std::string& name) {
        if (name.empty() || name.size() > 64) return;
        for (unsigned char c : name) {
            if (c < 0x20 || c == '\x7f') return;
        }
        std::lock_guard<std::mutex> lock(g_playerNameMutex);
        g_playerName = name;
    }

    std::string GetPlayerName() {
        std::lock_guard<std::mutex> lock(g_playerNameMutex);
        return g_playerName;
    }

    static std::string ExpandPlayerNameInResult(std::string translated, const std::string& playerName) {
        if (playerName.empty()) return translated;
        if (translated.find("{playername}") != std::string::npos) {
            translated = ReplaceString(translated, "{playername}", playerName);
        }
        if (translated.find("{0}") != std::string::npos) {
            translated = ReplaceString(translated, "{0}", playerName);
        }
        return translated;
    }

    static std::string NormalizeHeadingDigitsAndSpaces(const std::string& input) {
        std::string out;
        out.reserve(input.size());
        for (size_t i = 0; i < input.size(); ) {
            unsigned char c = static_cast<unsigned char>(input[i]);
            if (c == 0xE3 && i + 2 < input.size() &&
                static_cast<unsigned char>(input[i + 1]) == 0x80 &&
                static_cast<unsigned char>(input[i + 2]) == 0x80) {
                out.push_back(' ');
                i += 3;
            } else if (c == 0xEF && i + 2 < input.size() &&
                       static_cast<unsigned char>(input[i + 1]) == 0xBC &&
                       static_cast<unsigned char>(input[i + 2]) >= 0x90 &&
                       static_cast<unsigned char>(input[i + 2]) <= 0x99) {
                out.push_back(static_cast<char>('0' + (static_cast<unsigned char>(input[i + 2]) - 0x90)));
                i += 3;
            } else {
                out.push_back(input[i]);
                i++;
            }
        }
        return out;
    }

    static void SkipHeadingSeparators(const std::string& s, size_t& pos) {
        while (pos < s.size()) {
            if (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n') {
                pos++;
            } else if (pos + 2 < s.size() && s.compare(pos, 3, "\xE3\x83\xBB") == 0) { // U+30FB '・'
                pos += 3;
            } else {
                break;
            }
        }
    }

    static bool ConsumeLiteral(const std::string& s, size_t& pos, const char* lit) {
        size_t len = strlen(lit);
        if (pos + len <= s.size() && s.compare(pos, len, lit) == 0) {
            pos += len;
            return true;
        }
        return false;
    }

    static bool ParseDigitsToken(const std::string& s, size_t& pos, std::string& outNum, bool allowDot = false) {
        size_t start = pos;
        bool seenDigit = false;
        while (pos < s.size()) {
            char c = s[pos];
            if (c >= '0' && c <= '9') {
                seenDigit = true;
                pos++;
            } else if (allowDot && seenDigit && c == '.' && pos + 1 < s.size() && s[pos + 1] >= '0' && s[pos + 1] <= '9') {
                pos++;
            } else {
                break;
            }
        }
        if (!seenDigit) {
            pos = start;
            return false;
        }
        outNum = s.substr(start, pos - start);
        return true;
    }

    static std::string ParseRomanOrDigitsSuffix(const std::string& s, size_t& pos) {
        SkipHeadingSeparators(s, pos);
        if (pos >= s.size()) return "";
        std::string digits;
        if (ParseDigitsToken(s, pos, digits, false)) {
            return digits;
        }
        // Check UTF-8 Roman numerals Ⅰ..Ⅹ (U+2160..U+2169: E2 85 A0..A9)
        if (pos + 2 < s.size() &&
            static_cast<unsigned char>(s[pos]) == 0xE2 &&
            static_cast<unsigned char>(s[pos + 1]) == 0x85) {
            unsigned char b2 = static_cast<unsigned char>(s[pos + 2]);
            if (b2 >= 0xA0 && b2 <= 0xA9) {
                pos += 3;
                return std::to_string((b2 - 0xA0) + 1);
            }
        }
        // Check ASCII Roman numeral token (I, II, III, IV, V, VI, VII, VIII, IX, X)
        size_t start = pos;
        int val = 0;
        std::string tok;
        while (pos < s.size() && (s[pos] == 'I' || s[pos] == 'V' || s[pos] == 'X' ||
                                  s[pos] == 'i' || s[pos] == 'v' || s[pos] == 'x')) {
            tok.push_back(static_cast<char>(toupper(static_cast<unsigned char>(s[pos]))));
            pos++;
        }
        if (!tok.empty()) {
            int prev = 0;
            bool ok = true;
            for (auto it = tok.rbegin(); it != tok.rend(); ++it) {
                int v = (*it == 'I') ? 1 : (*it == 'V') ? 5 : (*it == 'X') ? 10 : 0;
                if (v == 0) { ok = false; break; }
                val += (v < prev) ? -v : v;
                prev = v;
            }
            if (ok && val > 0) return std::to_string(val);
            pos = start;
        }
        return "";
    }

    bool TryTranslateJapaneseStoryHeading(const std::string& input, std::string& outTranslated) {
        if (input.empty() || input.size() > 96) return false;
        if (input.find('\n') != std::string::npos || input.find('[') != std::string::npos) return false;

        std::string norm = NormalizeHeadingDigitsAndSpaces(input);
        size_t first = norm.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) return false;
        size_t last = norm.find_last_not_of(" \t\r\n");
        norm = norm.substr(first, last - first + 1);

        if (norm == "\xE5\xBA\x8F\xE7\xAB\xA0" || norm == "\xE3\x83\x97\xE3\x83\xAD\xE3\x83\xAD\xE3\x83\xBC\xE3\x82\xB0") { // 序章 / プロローグ
            outTranslated = "Prologue";
            return true;
        }
        if (norm == "\xE7\xB5\x82\xE7\xAB\xA0" || norm == "\xE6\x9C\x80\xE7\xB5\x82\xE7\xAB\xA0") { // 終章 / 最終章
            outTranslated = "Final Chapter";
            return true;
        }
        if (norm == "\xE3\x82\xA8\xE3\x83\xB3\xE3\x83\x87\xE3\x82\xA3\xE3\x83\xB3\xE3\x82\xB0") { // エンディング
            outTranslated = "Ending";
            return true;
        }
        if (norm == "\xE3\x82\xA8\xE3\x83\x94\xE3\x83\xAD\xE3\x83\xBC\xE3\x82\xB0") { // エピローグ
            outTranslated = "Epilogue";
            return true;
        }
        if (norm == "\xE5\xB9\x95\xE9\x96\x93") { // 幕間
            outTranslated = "Interlude";
            return true;
        }

        size_t pos = 0;
        std::string partNum, chNum, epNum, tailSuffix;

        // 1. Optional [第]<digits>部
        {
            size_t save = pos;
            ConsumeLiteral(norm, pos, "\xE7\xAC\xAC"); // 第
            std::string num;
            if (ParseDigitsToken(norm, pos, num, false) && ConsumeLiteral(norm, pos, "\xE9\x83\xA8")) { // 部
                partNum = num;
            } else {
                pos = save;
            }
        }

        // 2. Optional 第<digits>章
        SkipHeadingSeparators(norm, pos);
        {
            size_t save = pos;
            if (ConsumeLiteral(norm, pos, "\xE7\xAC\xAC")) { // 第
                std::string num;
                if (ParseDigitsToken(norm, pos, num, false) && ConsumeLiteral(norm, pos, "\xE7\xAB\xA0")) { // 章
                    chNum = num;
                } else {
                    pos = save;
                }
            }
        }

        // 3. Optional 第<digits[.digits]>話 / 幕間 / オープニング / エンディング / 前編 / 後編 / プロローグ / エピローグ
        SkipHeadingSeparators(norm, pos);
        if (pos < norm.size()) {
            size_t save = pos;
            if (ConsumeLiteral(norm, pos, "\xE7\xAC\xAC")) { // 第
                std::string num;
                if (ParseDigitsToken(norm, pos, num, true) && ConsumeLiteral(norm, pos, "\xE8\xA9\xB1")) { // 話
                    epNum = num;
                } else {
                    pos = save;
                }
            } else if (ConsumeLiteral(norm, pos, "\xE5\xB9\x95\xE9\x96\x93")) { // 幕間
                std::string intNum = ParseRomanOrDigitsSuffix(norm, pos);
                tailSuffix = intNum.empty() ? "Interlude" : ("Interlude " + intNum);
            } else if (ConsumeLiteral(norm, pos, "\xE3\x82\xAA\xE3\x83\xBC\xE3\x83\x97\xE3\x83\x8B\xE3\x83\xB3\xE3\x82\xB0")) { // オープニング
                tailSuffix = "Opening";
            } else if (ConsumeLiteral(norm, pos, "\xE3\x82\xA8\xE3\x83\xB3\xE3\x83\x87\xE3\x82\xA3\xE3\x83\xB3\xE3\x82\xB0")) { // エンディング
                tailSuffix = "Ending";
            } else if (ConsumeLiteral(norm, pos, "\xE3\x83\x97\xE3\x83\xAD\xE3\x83\xAD\xE3\x83\xBC\xE3\x82\xB0")) { // プロローグ
                tailSuffix = "Prologue";
            } else if (ConsumeLiteral(norm, pos, "\xE3\x82\xA8\xE3\x83\x94\xE3\x83\xAD\xE3\x83\xBC\xE3\x82\xB0")) { // エピローグ
                tailSuffix = "Epilogue";
            } else if (ConsumeLiteral(norm, pos, "\xE5\x89\x8D\xE7\xB7\xA8")) { // 前編
                tailSuffix = "Part 1";
            } else if (ConsumeLiteral(norm, pos, "\xE5\xBE\x8C\xE7\xB7\xA8")) { // 後編
                tailSuffix = "Part 2";
            }
        }

        SkipHeadingSeparators(norm, pos);
        if (pos != norm.size()) {
            return false;
        }
        if (partNum.empty() && chNum.empty() && epNum.empty() && tailSuffix.empty()) {
            return false;
        }

        std::string res;
        if (!partNum.empty()) {
            res = "Part " + partNum;
        }
        if (!chNum.empty()) {
            if (!res.empty()) res += " ";
            res += (partNum.empty() && epNum.empty() && tailSuffix.empty())
                   ? ("Chapter " + chNum)
                   : ("Ch. " + chNum);
        }
        if (!epNum.empty()) {
            if (!res.empty()) res += " ";
            res += (partNum.empty() && chNum.empty())
                   ? ("Episode " + epNum)
                   : ("Ep. " + epNum);
        }
        if (!tailSuffix.empty()) {
            if (!res.empty()) res += " ";
            res += tailSuffix;
        }
        outTranslated = res;
        return !outTranslated.empty();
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
        std::unique_lock<std::shared_mutex> lock(g_storyMutex);
        if (isName) {
            g_activeStoryDict[japanese] = english;
            std::string stripped = StripRubyAndTags(japanese);
            if (!stripped.empty() && stripped != japanese) {
                g_activeStoryDict[stripped] = english;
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

            g_activeStoryDict[japanese] = cleanEnglish;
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

    static std::string TrimStoryWhitespace(const std::string& input) {
        size_t start = 0;
        while (start < input.size()) {
            unsigned char c = (unsigned char)input[start];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                start++;
            } else if (start + 2 < input.size() &&
                       (unsigned char)input[start] == 0xE3 &&
                       (unsigned char)input[start + 1] == 0x80 &&
                       (unsigned char)input[start + 2] == 0x80) {
                start += 3;
            } else {
                break;
            }
        }
        size_t end = input.size();
        while (end > start) {
            unsigned char c = (unsigned char)input[end - 1];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                end--;
            } else if (end >= start + 3 &&
                       (unsigned char)input[end - 3] == 0xE3 &&
                       (unsigned char)input[end - 2] == 0x80 &&
                       (unsigned char)input[end - 1] == 0x80) {
                end -= 3;
            } else {
                break;
            }
        }
        return input.substr(start, end - start);
    }

    static bool EqualsIgnoreAsciiCase(const std::string& a, const std::string& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i])) return false;
        }
        return true;
    }

    static size_t CountMeaningfulStoryChars(const std::string& s) {
        size_t count = 0;
        size_t i = 0;
        while (i < s.size()) {
            unsigned char b = (unsigned char)s[i];
            uint32_t cp = 0;
            size_t len = 1;
            if (b < 0x80) {
                cp = b;
            } else if ((b & 0xE0) == 0xC0 && i + 1 < s.size()) {
                cp = ((b & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F);
                len = 2;
            } else if ((b & 0xF0) == 0xE0 && i + 2 < s.size()) {
                cp = ((b & 0x0F) << 12) | (((unsigned char)s[i + 1] & 0x3F) << 6) | ((unsigned char)s[i + 2] & 0x3F);
                len = 3;
            } else if ((b & 0xF8) == 0xF0 && i + 3 < s.size()) {
                cp = ((b & 0x07) << 18) | (((unsigned char)s[i + 1] & 0x3F) << 12) | (((unsigned char)s[i + 2] & 0x3F) << 6) | ((unsigned char)s[i + 3] & 0x3F);
                len = 4;
            }
            i += len;

            if (cp <= 0x20 || (cp >= 0x21 && cp <= 0x2F) || (cp >= 0x3A && cp <= 0x40) ||
                (cp >= 0x5B && cp <= 0x60) || (cp >= 0x7B && cp <= 0x7E)) {
                continue;
            }
            if ((cp >= 0x2000 && cp <= 0x206F) ||
                (cp >= 0x2500 && cp <= 0x257F) ||
                (cp >= 0x3000 && cp <= 0x303F) ||
                (cp >= 0xFF01 && cp <= 0xFF0F) ||
                (cp >= 0xFF1A && cp <= 0xFF20) ||
                (cp >= 0xFF3B && cp <= 0xFF40) ||
                (cp >= 0xFF5B && cp <= 0xFF65) ||
                cp == 0x3063 || cp == 0x30C3) {
                continue;
            }
            count++;
        }
        return count;
    }

    // Must be called with g_storyMutex held
    static bool NamesCompatibleForBlock(const std::string& origName, const std::string& cleanName,
                                        const StoryBlockEntry& blk, bool allowUndictPositional = false) {
        std::string tOrig = TrimStoryWhitespace(cleanName);
        std::string blkOrig = TrimStoryWhitespace(StripRubyAndTags(blk.orig_name));
        std::string blkName = TrimStoryWhitespace(StripRubyAndTags(blk.name));
        std::string blkTrans = TrimStoryWhitespace(StripRubyAndTags(blk.trans_name));

        if (tOrig.empty()) {
            // Game has no speaker nameplate (narration). Never match a named character's block.
            bool blkIsNarration = (blkOrig.empty() || blkOrig == "ナレーション") &&
                                  (blkName.empty() || blkName == "Narration" || blkName == "ナレーション");
            return blkIsNarration;
        }

        // Game has a speaker nameplate; never match an unlabelled narration block.
        if (blkOrig.empty() && blkName.empty() && blkTrans.empty()) {
            return false;
        }

        if (!blkOrig.empty()) {
            if (tOrig == blkOrig || origName == blk.orig_name) return true;
            if (!Il2CppUtils::ContainsJapanese(tOrig)) {
                return EqualsIgnoreAsciiCase(tOrig, blkName) || EqualsIgnoreAsciiCase(tOrig, blkTrans);
            }
            return false;
        }

        // EN-only timeline without orig_name
        std::string normOrig = ReplaceString(tOrig, "\xEF\xBC\x9F", "?");
        if (tOrig == blkName || normOrig == blkName || origName == blk.name ||
            tOrig == blkTrans || normOrig == blkTrans || origName == blk.trans_name) {
            return true;
        }
        bool isAsciiOnly = true;
        for (unsigned char c : normOrig) {
            if (c >= 0x80) { isAsciiOnly = false; break; }
        }
        if (isAsciiOnly) {
            return EqualsIgnoreAsciiCase(normOrig, blkName) || EqualsIgnoreAsciiCase(normOrig, blkTrans);
        }

        auto itDict = g_storyDict.find(origName);
        if (itDict == g_storyDict.end()) itDict = g_storyDict.find(cleanName);
        if (itDict == g_storyDict.end()) itDict = g_storyDict.find(tOrig);
        if (itDict != g_storyDict.end() && !itDict->second.empty()) {
            std::string dictTrim = TrimStoryWhitespace(StripRubyAndTags(itDict->second));
            return (!blkName.empty() && EqualsIgnoreAsciiCase(dictTrim, blkName)) ||
                   (!blkTrans.empty() && EqualsIgnoreAsciiCase(dictTrim, blkTrans));
        }

        return allowUndictPositional && !blkName.empty();
    }

    static bool LookupStoryDictNormalized(const std::string& original, std::string& translated) {
        auto findInBoth = [&](const std::string& key, std::string& out) -> bool {
            auto it = g_storyDict.find(key);
            if (it != g_storyDict.end() && !it->second.empty()) {
                out = it->second;
                return true;
            }
            auto itAct = g_activeStoryDict.find(key);
            if (itAct != g_activeStoryDict.end() && !itAct->second.empty()) {
                out = itAct->second;
                return true;
            }
            return false;
        };

        if (findInBoth(original, translated)) {
            return true;
        }

        std::string stripped = StripRubyAndTags(original);
        if (!stripped.empty() && stripped != original && findInBoth(stripped, translated)) {
            return true;
        }

        std::string norm = NormalizeStoryNewlines(stripped);
        if (!norm.empty() && norm != stripped) {
            auto itNorm = g_storyDict.find(norm);
            if (itNorm != g_storyDict.end() && !itNorm->second.empty()) {
                translated = itNorm->second;
                return true;
            }
        }

        std::string flat = ReplaceString(norm, "\n", "");
        if (!flat.empty() && flat != norm) {
            auto itFlat = g_storyDict.find(flat);
            if (itFlat != g_storyDict.end() && !itFlat->second.empty()) {
                translated = itFlat->second;
                return true;
            }
        }

        if (!stripped.empty()) {
            size_t first = stripped.find_first_not_of(" \t\r\n");
            if (first != std::string::npos) {
                size_t last = stripped.find_last_not_of(" \t\r\n");
                std::string trimmed = stripped.substr(first, last - first + 1);
                auto itTrim = g_storyDict.find(trimmed);
                if (itTrim == g_storyDict.end()) {
                    std::string trimmedFlat = ReplaceString(NormalizeStoryNewlines(trimmed), "\n", "");
                    itTrim = g_storyDict.find(trimmedFlat);
                }
                if (itTrim != g_storyDict.end() && !itTrim->second.empty()) {
                    translated = stripped.substr(0, first) + itTrim->second + stripped.substr(last + 1);
                    return true;
                }
            }
        }
        return false;
    }

    bool TranslateStory(const std::string& original, std::string& translated) {
        if (!Config::Current.enable_story_translation || original.empty()) return false;
        std::shared_lock<std::shared_mutex> lock(g_storyMutex);
        std::string pName = GetPlayerName();
        std::string storyCtx = (g_currentStoryId != 0) ? ("storyId=" + std::to_string(g_currentStoryId)) : "";
        if (LookupStoryDictNormalized(original, translated)) {
            FixLiteralEscapes(translated);
            translated = ExpandPlayerNameInResult(translated, pName);
            RecordTextDebug("Story", "StoryDict", storyCtx, original, translated, g_storyDictSourceFile, 0, true);
            return true;
        }
        if (TryTranslateJapaneseStoryHeading(original, translated)) {
            RecordTextDebug("Story", "StoryHeading", storyCtx, original, translated, "", 0, true);
            return true;
        }
        std::vector<std::string> playerCandidates;
        if (!pName.empty()) playerCandidates.push_back(pName);
        if (pName != "佑樹") playerCandidates.push_back("佑樹");
        for (const auto& nameCand : playerCandidates) {
            if (original.find(nameCand) != std::string::npos) {
                const char* placeholders[2] = {"{0}", "{playername}"};
                for (const char* ph : placeholders) {
                    std::string templated = ReplaceString(original, nameCand, ph);
                    if (templated != original && LookupStoryDictNormalized(templated, translated)) {
                        FixLiteralEscapes(translated);
                        translated = ExpandPlayerNameInResult(translated, !pName.empty() ? pName : nameCand);
                        RecordTextDebug("Story", "StoryDict", storyCtx, original, translated, g_storyDictSourceFile, 0, true);
                        return true;
                    }
                }
            }
        }
        if (MatchSingleSlotIndexLocked(g_storySlotIndex, original, translated)) {
            FixLiteralEscapes(translated);
            RecordTextDebug("Story", "StoryDict", storyCtx, original, translated, g_storyDictSourceFile, 0, true);
            return true;
        }
        return false;
    }

    static bool IsNguiColorOpenTag(const std::string& str, size_t pos, size_t& tagLen);

    bool TranslateText(const std::string& original, std::string& translated) {
        if (original.empty()) return false;
        if (!Il2CppUtils::ContainsJapanese(original)) return false;

        if (Config::Current.enable_story_translation) {
            size_t openTagLen = 0;
            if (IsNguiColorOpenTag(original, 0, openTagLen) &&
                original.size() >= openTagLen + 3 &&
                original.compare(original.size() - 3, 3, "[-]") == 0) {
                std::string inner = original.substr(openTagLen, original.size() - openTagLen - 3);
                if (inner.find("[-]") == std::string::npos && TranslateStory(inner, translated)) {
                    FixLiteralEscapes(translated);
                    if (!translated.empty() && translated[0] != '[') {
                        translated = original.substr(0, openTagLen) + translated + "[-]";
                    }
                    return true;
                }
            }
            if (TranslateStory(original, translated)) {
                FixLiteralEscapes(translated);
                return true;
            }
        }

        return false;
    }

    bool TranslateStoryBlock(const std::string& origText, const std::string& origName,
                             std::string& transText, std::string& transName) {
        if (!Config::Current.enable_story_translation || origText.empty()) return false;

        std::shared_lock<std::shared_mutex> lock(g_storyMutex);
        std::lock_guard<std::mutex> stateLock(g_storyStateMutex);

        std::string cleanText = NormalizeStoryNewlines(StripRubyAndTags(origText));
        std::string flatText = ReplaceString(cleanText, "\n", "");
        std::string cleanName = StripRubyAndTags(origName);
        size_t meaningfulChars = CountMeaningfulStoryChars(cleanText);

        auto resolveSpeaker = [&](const StoryBlockEntry* optBlk) -> std::string {
            if (origName.empty()) return "";
            std::string nameOut;
            if (optBlk) {
                nameOut = !optBlk->trans_name.empty() ? optBlk->trans_name : optBlk->name;
            }
            if (nameOut.empty() || IsUntranslatedJapaneseStoryField(nameOut)) {
                auto itName = g_storyDict.find(origName);
                if (itName == g_storyDict.end()) itName = g_storyDict.find(cleanName);
                if (itName != g_storyDict.end() && !itName->second.empty()) {
                    nameOut = itName->second;
                }
            }
            return nameOut;
        };

        auto getBlockTranslation = [](const StoryBlockEntry& blk) -> std::string {
            if (!blk.trans_text.empty()) return blk.trans_text;
            if (!blk.text.empty() && !IsUntranslatedJapaneseStoryField(blk.text)) return blk.text;
            return "";
        };

        if (g_currentStoryId != 0) {
            auto itTl = g_storyTimelines.find(g_currentStoryId);
            if (itTl != g_storyTimelines.end()) {
                const auto& blocks = itTl->second.blocks;

                // 1. Try matching the expected sequential block
                if (g_currentBlockIndex < blocks.size()) {
                    const auto& blk = blocks[g_currentBlockIndex];
                    std::string outCand = getBlockTranslation(blk);
                    if (!outCand.empty() && NamesCompatibleForBlock(origName, cleanName, blk)) {
                        std::string candOrig = !blk.orig_text.empty() ? blk.orig_text : blk.text;
                        std::string cleanCandOrig = NormalizeStoryNewlines(StripRubyAndTags(candOrig));
                        std::string flatCandOrig = ReplaceString(cleanCandOrig, "\n", "");

                        bool textMatch = (candOrig == origText || cleanCandOrig == cleanText ||
                                          (!flatText.empty() && flatCandOrig == flatText));
                        bool bidiMatch = false;
                        if (!textMatch && meaningfulChars >= 4 && CountMeaningfulStoryChars(cleanCandOrig) >= 4) {
                            bidiMatch = (cleanCandOrig.find(cleanText) == 0 || cleanText.find(cleanCandOrig) == 0 ||
                                         (!flatText.empty() && !flatCandOrig.empty() &&
                                          (flatCandOrig.find(flatText) == 0 || flatText.find(flatCandOrig) == 0)));
                        }
                        if (textMatch || bidiMatch) {
                            transText = outCand;
                            transName = resolveSpeaker(&blk);
                            bool isFullBlock = textMatch ||
                                               cleanText.find(cleanCandOrig) == 0 ||
                                               (!flatCandOrig.empty() && flatText.find(flatCandOrig) == 0);
                            if (isFullBlock) {
                                g_currentBlockIndex++;
                            }
                            FixLiteralEscapes(transText);
                            FixLiteralEscapes(transName);
                            RecordTextDebug("Story", "StoryTimeline",
                                            "storyId=" + std::to_string(g_currentStoryId) + " blk=" + std::to_string(g_currentBlockIndex > 0 && isFullBlock ? g_currentBlockIndex - 1 : g_currentBlockIndex),
                                            origText, transText, itTl->second.source_file, (int32_t)blk.source_line, true);
                            return true;
                        }
                    }
                }

                // 2. Search sequentially forward from g_currentBlockIndex
                //    Allow adjacent block (index + 1) for exact match of any length; further jumps require >= 4 meaningful chars.
                for (size_t i = g_currentBlockIndex; i < blocks.size(); ++i) {
                    if (i > g_currentBlockIndex + 1 && meaningfulChars < 4) break;
                    const auto& blk = blocks[i];
                    std::string outCand = getBlockTranslation(blk);
                    if (!outCand.empty() && NamesCompatibleForBlock(origName, cleanName, blk)) {
                        std::string candOrig = !blk.orig_text.empty() ? blk.orig_text : blk.text;
                        std::string cleanCandOrig = NormalizeStoryNewlines(StripRubyAndTags(candOrig));
                        std::string flatCandOrig = ReplaceString(cleanCandOrig, "\n", "");
                        bool textMatch = (candOrig == origText || cleanCandOrig == cleanText ||
                                          (!flatText.empty() && flatCandOrig == flatText));
                        if (textMatch) {
                            transText = outCand;
                            transName = resolveSpeaker(&blk);
                            g_currentBlockIndex = i + 1;
                            FixLiteralEscapes(transText);
                            FixLiteralEscapes(transName);
                            RecordTextDebug("Story", "StoryTimeline",
                                            "storyId=" + std::to_string(g_currentStoryId) + " blk=" + std::to_string(i),
                                            origText, transText, itTl->second.source_file, (int32_t)blk.source_line, true);
                            return true;
                        }
                    }
                }

                // 3. Search anywhere in the story blocks only for substantial dialogue lines
                if (meaningfulChars >= 4) {
                    for (size_t i = 0; i < blocks.size(); ++i) {
                        const auto& blk = blocks[i];
                        std::string outCand = getBlockTranslation(blk);
                        if (!outCand.empty() && NamesCompatibleForBlock(origName, cleanName, blk)) {
                            std::string candOrig = !blk.orig_text.empty() ? blk.orig_text : blk.text;
                            std::string cleanCandOrig = NormalizeStoryNewlines(StripRubyAndTags(candOrig));
                            std::string flatCandOrig = ReplaceString(cleanCandOrig, "\n", "");
                            bool textMatch = (candOrig == origText || cleanCandOrig == cleanText ||
                                              (!flatText.empty() && flatCandOrig == flatText));
                            if (textMatch) {
                                transText = outCand;
                                transName = resolveSpeaker(&blk);
                                g_currentBlockIndex = i + 1;
                                FixLiteralEscapes(transText);
                                FixLiteralEscapes(transName);
                                RecordTextDebug("Story", "StoryTimeline",
                                                "storyId=" + std::to_string(g_currentStoryId) + " blk=" + std::to_string(i),
                                                origText, transText, itTl->second.source_file, (int32_t)blk.source_line, true);
                                return true;
                            }
                        }
                    }
                }
            }
        }

        if (LookupStoryDictNormalized(origText, transText)) {
            transName = resolveSpeaker(nullptr);
            // Do not advance g_currentBlockIndex on dictionary match
            FixLiteralEscapes(transText);
            FixLiteralEscapes(transName);
            RecordTextDebug("Story", "StoryDict",
                            "storyId=" + std::to_string(g_currentStoryId),
                            origText, transText, g_storyDictSourceFile, 0, true);
            return true;
        }

        return false;
    }

    bool TranslateStoryChoice(int index, const std::string& original, std::string& translated) {
        if (!Config::Current.enable_story_translation || original.empty()) return false;

        std::shared_lock<std::shared_mutex> lock(g_storyMutex);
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
            file << "  \"title\": \"" << JsonUtils::EscapeString(timeline.title) << "\",\n";
        } else if (storyId != 0) {
            file << "  \"story_id\": " << storyId << ",\n";
        }
        file << "  \"text_block_list\": [\n";

        for (size_t i = 0; i < timeline.blocks.size(); ++i) {
            const auto& blk = timeline.blocks[i];
            file << "    {\n";
            file << "      \"name\": \"" << JsonUtils::EscapeString(blk.name) << "\",\n";
            file << "      \"text\": \"" << JsonUtils::EscapeString(blk.text) << "\"";

            if (!blk.choice_data_list.empty()) {
                file << ",\n      \"choice_data_list\": [\n";
                for (size_t c = 0; c < blk.choice_data_list.size(); ++c) {
                    file << "        \"" << JsonUtils::EscapeString(blk.choice_data_list[c]) << "\""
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

        std::string cleanChoice = NormalizeStoryNewlines(StripRubyAndTags(choiceText));

        auto& timeline = g_dumpedStoryTimelines[storyId];
        if (!timeline.blocks.empty()) {
            auto& choices = timeline.blocks.back().choice_data_list;
            if (std::find(choices.begin(), choices.end(), cleanChoice) == choices.end()) {
                choices.push_back(cleanChoice);
                SaveDumpedStoryTimeline(storyId, timeline);
            }
        }
    }

    size_t GetLoadedStoryCount() {
        std::shared_lock<std::shared_mutex> lock(g_storyMutex);
        return g_storyDict.size();
    }

    size_t GetLoadedStoryTimelineCount() {
        std::shared_lock<std::shared_mutex> lock(g_storyMutex);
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
            RecordTextDebug("UI", "ConstText", "textId=" + std::to_string(textId), "", outText, g_constTextSourceFile, 0, true);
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

        auto getMasterSourceFile = [&](const std::string& tbl) -> std::string {
            auto itSf = g_masterDBSourceFiles.find(tbl);
            if (itSf != g_masterDBSourceFiles.end()) return itSf->second;
            auto itMf = g_masterDBSourceFiles.find("*master.json*");
            if (itMf != g_masterDBSourceFiles.end()) return itMf->second;
            return "";
        };

        auto recordMasterMatch = [&](const std::string& tbl, const std::string& rKey, int32_t cIdx) {
            RecordTextDebug("UI", "MasterDB",
                            tbl + "[" + rKey + "][" + std::to_string(cIdx) + "]",
                            origText, outTranslated, getMasterSourceFile(tbl), 0, true);
        };

        if (tryFind(tableName, rowKey, colIdx)) {
            recordMasterMatch(tableName, rowKey, colIdx);
            return true;
        }

        // Composite key reverse fallback (e.g. Android unit_id_comment_id vs Windows comment_id_unit_id)
        size_t under = rowKey.find('_');
        if (under != std::string::npos) {
            std::string revKey = rowKey.substr(under + 1) + "_" + rowKey.substr(0, under);
            if (tryFind(tableName, revKey, colIdx)) {
                recordMasterMatch(tableName, revKey, colIdx);
                return true;
            }
        }

        // Cross-table fallback for character names (unit_name) duplicated across unit_profile,
        // unlock_unit_condition, unit_background, and story_data so translating unit_data.json
        // automatically localizes character names everywhere unless overridden.
        if (colIdx == 1 && (tableName == "unit_profile" || tableName == "unlock_unit_condition" || tableName == "unit_background")) {
            if (tryFind("unit_data", rowKey, 1)) {
                recordMasterMatch("unit_data", rowKey, 1);
                return true;
            }
        } else if (colIdx == 3 && tableName == "story_data" && rowKey.size() == 4) {
            if (tryFind("unit_data", rowKey + "01", 1)) {
                recordMasterMatch("unit_data", rowKey + "01", 1);
                return true;
            }
        }

        // Global story dictionary fallback by exact original text
        if (!origText.empty()) {
            std::string storyTrans;
            if (TranslateStory(origText, storyTrans) && !storyTrans.empty() && storyTrans != origText) {
                outTranslated = storyTrans;
                FixLiteralEscapes(outTranslated);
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
        std::string norm = NormalizeStoryNewlines(text);
        std::string stripped = StripRubyAndTags(norm);
        std::string flat = ReplaceString(norm, "\n", "");
        std::string strippedFlat = ReplaceString(stripped, "\n", "");

        std::lock_guard<std::mutex> lock(g_knownDynamicMutex);
        g_knownDynamicStrings.insert(text);
        if (!norm.empty() && norm != text) g_knownDynamicStrings.insert(norm);
        if (!stripped.empty() && stripped != norm) g_knownDynamicStrings.insert(stripped);
        if (!flat.empty() && flat != norm) g_knownDynamicStrings.insert(flat);
        if (!strippedFlat.empty() && strippedFlat != flat) g_knownDynamicStrings.insert(strippedFlat);
    }

    bool IsKnownDynamicString(const std::string& text) {
        if (text.empty()) return false;
        std::string norm = NormalizeStoryNewlines(text);
        std::string stripped = StripRubyAndTags(norm);
        std::string flat = ReplaceString(norm, "\n", "");

        std::lock_guard<std::mutex> lock(g_knownDynamicMutex);
        if (g_knownDynamicStrings.find(text) != g_knownDynamicStrings.end()) return true;
        if (!norm.empty() && g_knownDynamicStrings.find(norm) != g_knownDynamicStrings.end()) return true;
        if (!stripped.empty() && g_knownDynamicStrings.find(stripped) != g_knownDynamicStrings.end()) return true;
        if (!flat.empty() && g_knownDynamicStrings.find(flat) != g_knownDynamicStrings.end()) return true;
        return false;
    }

    // ---------------------------------------------------------------------------
    // NGUI BBCode & Dynamic Byte Size Suffix Helpers (Zero-Regex)
    // ---------------------------------------------------------------------------

    static bool IsNguiColorOpenTag(const std::string& str, size_t pos, size_t& tagLen) {
        if (pos >= str.size() || str[pos] != '[') return false;
        size_t close = str.find(']', pos);
        if (close == std::string::npos || close == pos + 1) return false;

        // Reset tag [-] is NOT an opening color tag
        if (close == pos + 2 && str[pos + 1] == '-') return false;

        size_t innerLen = close - (pos + 1);
        if (innerLen < 3 || innerLen > 32) return false;

        size_t segStart = pos + 1;
        for (size_t i = pos + 1; i <= close; ++i) {
            if (i == close || str[i] == ',') {
                size_t segLen = i - segStart;
                if (segLen != 3 && segLen != 6 && segLen != 8) {
                    return false;
                }
                segStart = i + 1;
            } else if (!isxdigit(static_cast<unsigned char>(str[i]))) {
                return false;
            }
        }

        tagLen = close - pos + 1;
        return true;
    }

    static bool ParseDynamicByteSizeSuffix(const std::string& s, size_t& suffixStart,
                                          std::string& sizeValue, std::string& separator) {
        if (s.size() < 4 || s.back() != ')') return false;

        size_t openParen = s.rfind('(');
        if (openParen == std::string::npos || openParen == 0) return false;

        std::string inner = s.substr(openParen + 1, s.size() - openParen - 2);
        size_t start = inner.find_first_not_of(" \t");
        size_t end = inner.find_last_not_of(" \t");
        if (start == std::string::npos || end == std::string::npos) return false;
        inner = inner.substr(start, end - start + 1);

        size_t spacePos = inner.find_first_of(" \t");
        if (spacePos == std::string::npos) return false;

        std::string numStr = inner.substr(0, spacePos);
        std::string unitStr = inner.substr(spacePos + 1);
        size_t uStart = unitStr.find_first_not_of(" \t");
        if (uStart != std::string::npos) unitStr = unitStr.substr(uStart);

        bool hasDigit = false;
        for (char c : numStr) {
            if (isdigit(static_cast<unsigned char>(c))) hasDigit = true;
            else if (c != '.' && c != ',') return false;
        }
        if (!hasDigit) return false;

        std::string uUpper;
        for (char c : unitStr) uUpper.push_back((char)toupper(static_cast<unsigned char>(c)));

        if (uUpper != "B" && uUpper != "KB" && uUpper != "MB" && uUpper != "GB" &&
            uUpper != "TB" && uUpper != "PB" && uUpper != "BYTES") {
            return false;
        }

        sizeValue = inner;

        if (openParen >= 2 && s[openParen - 2] == '\r' && s[openParen - 1] == '\n') {
            separator = "\r\n";
            suffixStart = openParen - 2;
        } else if (openParen >= 1 && s[openParen - 1] == '\n') {
            separator = "\n";
            suffixStart = openParen - 1;
        } else if (openParen >= 1 && s[openParen - 1] == ' ') {
            separator = " ";
            suffixStart = openParen - 1;
        } else {
            separator = "";
            suffixStart = openParen;
        }

        return true;
    }

    // Internal helper called while holding g_dictMutex
    static bool TryTranslateDynamicSizeSuffixLocked(const std::string& text,
                                                   const std::string& hierarchyPath,
                                                   std::string& translated) {
        size_t suffixStart = 0;
        std::string sizeVal, sep;
        if (!ParseDynamicByteSizeSuffix(text, suffixStart, sizeVal, sep)) {
            return false;
        }

        std::string prefix = text.substr(0, suffixStart);
        std::string suffix = text.substr(suffixStart);

        auto tryLookup = [&](const std::string& pathKey, const std::string& query, std::string& res) -> bool {
            auto itPath = g_uiPathDict.find(pathKey);
            if (itPath == g_uiPathDict.end()) return false;
            auto itStr = itPath->second.find(query);
            if (itStr != itPath->second.end() && !itStr->second.empty()) {
                res = itStr->second;
                FixLiteralEscapes(res);
                return true;
            }
            if (query.find('\n') != std::string::npos || query.find('\r') != std::string::npos) {
                std::string stripped;
                stripped.reserve(query.size());
                for (char c : query) {
                    if (c != '\r' && c != '\n') stripped.push_back(c);
                }
                auto itStripped = itPath->second.find(stripped);
                if (itStripped != itPath->second.end() && !itStripped->second.empty()) {
                    res = itStripped->second;
                    FixLiteralEscapes(res);
                    return true;
                }
            }
            return false;
        };

        auto lookupQuery = [&](const std::string& query, std::string& res) -> bool {
            if (!hierarchyPath.empty() && hierarchyPath != "*") {
                if (tryLookup(hierarchyPath, query, res)) return true;
            }
            return tryLookup("*", query, res);
        };

        // 1. Template lookup with {0}
        std::string templateJp = prefix + sep + "({0})";
        std::string transTemplate;
        if (lookupQuery(templateJp, transTemplate)) {
            translated = ReplaceString(transTemplate, "{0}", sizeVal);
            return true;
        }

        if (!sep.empty()) {
            std::string templateJpNoSep = prefix + "({0})";
            if (lookupQuery(templateJpNoSep, transTemplate)) {
                translated = ReplaceString(transTemplate, "{0}", sizeVal);
                return true;
            }
        }

        // 2. Prefix lookup
        std::string transPrefix;
        if (lookupQuery(prefix, transPrefix)) {
            translated = transPrefix + suffix;
            return true;
        }

        // 3. Trimmed prefix lookup
        size_t pStart = prefix.find_first_not_of(" \t\r\n");
        size_t pEnd = prefix.find_last_not_of(" \t\r\n");
        if (pStart != std::string::npos && pEnd != std::string::npos && (pStart > 0 || pEnd + 1 < prefix.size())) {
            std::string leadWs = prefix.substr(0, pStart);
            std::string trimPrefix = prefix.substr(pStart, pEnd - pStart + 1);
            std::string trailWs = prefix.substr(pEnd + 1);
            if (lookupQuery(trimPrefix, transPrefix)) {
                translated = leadWs + transPrefix + trailWs + suffix;
                return true;
            }
        }

        return false;
    }

    static bool LookupUIPathEntryLocked(const std::string& pathKey,
                                        const std::string& origText,
                                        bool allowEmptyWildcard,
                                        std::string& outTranslated) {
        auto itPath = g_uiPathDict.find(pathKey);
        if (itPath == g_uiPathDict.end()) return false;
        const auto& strMap = itPath->second;

        auto itStr = strMap.find(origText);
        if (itStr != strMap.end() && !itStr->second.empty()) {
            outTranslated = itStr->second;
            FixLiteralEscapes(outTranslated);
            return true;
        }

        size_t first = origText.find_first_not_of(" \t\r\n");
        if (first != std::string::npos) {
            size_t last = origText.find_last_not_of(" \t\r\n");
            if (first > 0 || last + 1 < origText.size()) {
                std::string trimmed = origText.substr(first, last - first + 1);
                auto itTrim = strMap.find(trimmed);
                if (itTrim != strMap.end() && !itTrim->second.empty()) {
                    std::string tr = itTrim->second;
                    FixLiteralEscapes(tr);
                    outTranslated = origText.substr(0, first) + tr + origText.substr(last + 1);
                    return true;
                }
            }
        }

        if (origText.find('\n') != std::string::npos || origText.find('\r') != std::string::npos) {
            std::string stripped;
            stripped.reserve(origText.size());
            for (char c : origText) {
                if (c != '\r' && c != '\n') {
                    stripped.push_back(c);
                }
            }
            auto itStripped = strMap.find(stripped);
            if (itStripped != strMap.end() && !itStripped->second.empty()) {
                outTranslated = itStripped->second;
                FixLiteralEscapes(outTranslated);
                return true;
            }
        }

        if (allowEmptyWildcard) {
            auto itWild = strMap.find("");
            if (itWild != strMap.end() && !itWild->second.empty()) {
                outTranslated = itWild->second;
                FixLiteralEscapes(outTranslated);
                return true;
            }
        }
        return false;
    }

    // Internal helper called while holding g_dictMutex
    static bool TryTranslateWithBBCodeLocked(const std::string& hierarchyPath,
                                            const std::string& origText,
                                            std::string& outTranslated) {
        if (origText.empty()) return false;

        auto lookupQuery = [&](const std::string& query, std::string& res) -> bool {
            if (!hierarchyPath.empty() && hierarchyPath != "*") {
                if (LookupUIPathEntryLocked(hierarchyPath, query, false, res)) return true;
            }
            return LookupUIPathEntryLocked("*", query, false, res);
        };

        auto translateInner = [&](const std::string& inner, std::string& res) -> bool {
            // Case 3: Try dynamic size suffix on inner text first
            if (TryTranslateDynamicSizeSuffixLocked(inner, hierarchyPath, res)) {
                return true;
            }
            if (lookupQuery(inner, res)) {
                return true;
            }
            size_t start = inner.find_first_not_of(" \t\r\n");
            size_t end = inner.find_last_not_of(" \t\r\n");
            if (start != std::string::npos && end != std::string::npos && (start > 0 || end + 1 < inner.size())) {
                std::string leadWs = inner.substr(0, start);
                std::string trimInner = inner.substr(start, end - start + 1);
                std::string trailWs = inner.substr(end + 1);
                if (lookupQuery(trimInner, res)) {
                    res = leadWs + res + trailWs;
                    return true;
                }
            }
            return false;
        };

        // Case 1: Outer NGUI BBCode [HEX...] ... [-] wrapping the entire string
        size_t openTagLen = 0;
        if (IsNguiColorOpenTag(origText, 0, openTagLen) &&
            origText.size() >= openTagLen + 3 &&
            origText.compare(origText.size() - 3, 3, "[-]") == 0) {
            
            std::string inner = origText.substr(openTagLen, origText.size() - openTagLen - 3);
            if (inner.find("[-]") == std::string::npos) {
                std::string transInner;
                if (translateInner(inner, transInner)) {
                    outTranslated = origText.substr(0, openTagLen) + transInner + "[-]";
                    return true;
                }
                return false;
            }
        }

        // Case 2: Multi-segment BBCode scan
        std::string reconstructed;
        bool anySegmentTranslated = false;
        size_t idx = 0;
        const size_t n = origText.size();

        while (idx < n) {
            size_t openLen = 0;
            size_t nextOpenBracket = origText.find('[', idx);
            if (nextOpenBracket == std::string::npos) {
                reconstructed += origText.substr(idx);
                break;
            }

            if (nextOpenBracket > idx) {
                reconstructed += origText.substr(idx, nextOpenBracket - idx);
                idx = nextOpenBracket;
            }

            if (IsNguiColorOpenTag(origText, idx, openLen)) {
                std::string openTag = origText.substr(idx, openLen);
                size_t closePos = origText.find("[-]", idx + openLen);
                if (closePos != std::string::npos) {
                    std::string inner = origText.substr(idx + openLen, closePos - (idx + openLen));
                    std::string transInner;
                    if (translateInner(inner, transInner)) {
                        reconstructed += openTag + transInner + "[-]";
                        anySegmentTranslated = true;
                    } else {
                        reconstructed += openTag + inner + "[-]";
                    }
                    idx = closePos + 3;
                    continue;
                }
            }

            reconstructed.push_back(origText[idx]);
            idx++;
        }

        if (anySegmentTranslated) {
            outTranslated = reconstructed;
            return true;
        }

        // Case 3: Dynamic byte size suffix on plain string (without BBCode)
        if (TryTranslateDynamicSizeSuffixLocked(origText, hierarchyPath, outTranslated)) {
            return true;
        }

        return false;
    }

    bool TryTranslateWithBBCode(const std::string& hierarchyPath, const std::string& origText, std::string& outTranslated) {
        if (!Config::Current.enable_ui_translation || origText.empty()) return false;
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        return TryTranslateWithBBCodeLocked(hierarchyPath, origText, outTranslated);
    }

    static bool TryTranslateUIPathCoreLocked(const std::string& hierarchyPath, const std::string& query, std::string& outTranslated) {
        if (LookupUIPathEntryLocked(hierarchyPath, query, true, outTranslated)) return true;
        if (hierarchyPath != "*" && LookupUIPathEntryLocked("*", query, true, outTranslated)) return true;
        if (TryTranslateWithBBCodeLocked(hierarchyPath, query, outTranslated)) return true;
        return false;
    }

    bool TranslateUIPath(const std::string& hierarchyPath, const std::string& origText, std::string& outTranslated) {
        if (!Config::Current.enable_ui_translation || hierarchyPath.empty() || origText.empty()) return false;
        std::shared_lock<std::shared_mutex> lock(g_dictMutex);
        std::string pName = GetPlayerName();

        if (TryTranslateUIPathCoreLocked(hierarchyPath, origText, outTranslated)) {
            outTranslated = ExpandPlayerNameInResult(outTranslated, pName);
            RecordTextDebug("UI", "UIPath", hierarchyPath, origText, outTranslated, g_uiPathsSourceFile, 0, true);
            return true;
        }

        if (TryTranslateJapaneseStoryHeading(origText, outTranslated)) {
            RecordTextDebug("UI", "StoryHeading", hierarchyPath, origText, outTranslated, "", 0, true);
            return true;
        }

        std::vector<std::string> uiPlayerCandidates;
        if (!pName.empty()) uiPlayerCandidates.push_back(pName);
        if (pName != "佑樹") uiPlayerCandidates.push_back("佑樹");
        for (const auto& nameCand : uiPlayerCandidates) {
            if (origText.find(nameCand) != std::string::npos) {
                const char* placeholders[2] = {"{0}", "{playername}"};
                for (const char* ph : placeholders) {
                    std::string templated = ReplaceString(origText, nameCand, ph);
                    if (templated != origText && TryTranslateUIPathCoreLocked(hierarchyPath, templated, outTranslated)) {
                        outTranslated = ExpandPlayerNameInResult(outTranslated, !pName.empty() ? pName : nameCand);
                        RecordTextDebug("UI", "UIPath", hierarchyPath, origText, outTranslated, g_uiPathsSourceFile, 0, true);
                        return true;
                    }
                }
            }
        }

        if (MatchSingleSlotIndexLocked(g_uiSlotIndex, origText, outTranslated)) {
            FixLiteralEscapes(outTranslated);
            RecordTextDebug("UI", "UIPath", hierarchyPath, origText, outTranslated, g_uiPathsSourceFile, 0, true);
            return true;
        }

        return false;
    }

    void DumpUIPath(const std::string& hierarchyPath, const std::string& origText) {
        if (!Config::Current.dump_missing_strings || hierarchyPath.empty() || origText.empty()) return;
        if (!Il2CppUtils::ContainsJapanese(origText)) return;
        if (ShouldSuppressUIPathDump(hierarchyPath, origText)) return;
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
        std::shared_lock<std::shared_mutex> lock(g_storyMutex);
        auto it = g_storyTimelines.find(storyId);
        if (it != g_storyTimelines.end() && !it->second.blocks.empty()) {
            return true;
        }
        return false;
    }

    bool GetStoryTimelineBlock(int32_t storyId, size_t blockIdx, std::string& outTransText, std::string& outTransName) {
        std::shared_lock<std::shared_mutex> lock(g_storyMutex);
        auto it = g_storyTimelines.find(storyId);
        if (it == g_storyTimelines.end()) return false;
        if (blockIdx >= it->second.blocks.size()) return false;
        const auto& blk = it->second.blocks[blockIdx];
        std::string transText = !blk.trans_text.empty() ? blk.trans_text : blk.text;
        std::string transName = !blk.trans_name.empty() ? blk.trans_name : blk.name;
        if (transText.empty() && transName.empty()) return false;
        outTransText = transText;
        outTransName = transName;
        FixLiteralEscapes(outTransText);
        FixLiteralEscapes(outTransName);
        RecordTextDebug("Story", "StoryTimeline",
                        "storyId=" + std::to_string(storyId) + " blk=" + std::to_string(blockIdx),
                        !blk.orig_text.empty() ? blk.orig_text : blk.name,
                        outTransText, it->second.source_file, (int32_t)blk.source_line, true);
        return true;
    }

    bool MatchStoryTimelinePage(int32_t storyId, size_t pageIdxHint, size_t totalPages,
                                const std::string& origText, const std::string& origName,
                                std::string& outTransText, std::string& outTransName,
                                size_t* outMatchedIdx) {
        if (!Config::Current.enable_story_translation || storyId == 0 || origText.empty()) return false;
        std::shared_lock<std::shared_mutex> lock(g_storyMutex);
        auto it = g_storyTimelines.find(storyId);
        if (it == g_storyTimelines.end()) return false;

        const auto& blocks = it->second.blocks;
        if (blocks.empty()) return false;

        std::string cleanOrigText = NormalizeStoryNewlines(StripRubyAndTags(origText));
        std::string flatOrigText = ReplaceString(cleanOrigText, "\n", "");
        std::string cleanOrigName = StripRubyAndTags(origName);
        size_t meaningfulChars = CountMeaningfulStoryChars(cleanOrigText);

        size_t origBackedCount = 0;
        for (const auto& blk : blocks) {
            if (!blk.orig_text.empty()) origBackedCount++;
        }

        auto populateResult = [&](size_t idx) -> bool {
            const auto& blk = blocks[idx];
            std::string transText = blk.trans_text;
            if (transText.empty() && !blk.text.empty() && !IsUntranslatedJapaneseStoryField(blk.text)) {
                transText = blk.text;
            }
            if (transText.empty()) return false;

            std::string transName;
            if (!origName.empty()) {
                transName = !blk.trans_name.empty() ? blk.trans_name : blk.name;
                if (transName.empty() || IsUntranslatedJapaneseStoryField(transName)) {
                    auto itN = g_storyDict.find(origName);
                    if (itN == g_storyDict.end()) itN = g_storyDict.find(cleanOrigName);
                    if (itN != g_storyDict.end() && !itN->second.empty()) {
                        transName = itN->second;
                    }
                }
            }
            outTransText = transText;
            outTransName = transName;
            FixLiteralEscapes(outTransText);
            FixLiteralEscapes(outTransName);
            if (outMatchedIdx) *outMatchedIdx = idx;
            RecordTextDebug("Story", "StoryTimeline",
                            "storyId=" + std::to_string(storyId) + " page=" + std::to_string(idx),
                            origText, outTransText, it->second.source_file, (int32_t)blk.source_line, true);
            return true;
        };

        if (origBackedCount > 0) {
            auto matchesOrigBacked = [&](size_t idx) -> bool {
                const auto& blk = blocks[idx];
                if (!NamesCompatibleForBlock(origName, cleanOrigName, blk)) return false;
                std::string blkOrig = !blk.orig_text.empty() ? blk.orig_text : blk.text;
                std::string cleanBlkOrig = NormalizeStoryNewlines(StripRubyAndTags(blkOrig));
                std::string flatBlkOrig = ReplaceString(cleanBlkOrig, "\n", "");
                if (blkOrig != origText && cleanBlkOrig != cleanOrigText &&
                    (flatOrigText.empty() || flatBlkOrig != flatOrigText)) {
                    return false;
                }
                return true;
            };

            size_t nearWindow = (meaningfulChars >= 4) ? 8 : 2;
            size_t winStart = pageIdxHint;
            size_t winEnd = (std::min)(blocks.size(), pageIdxHint + nearWindow);
            for (size_t i = winStart; i < winEnd; ++i) {
                if (matchesOrigBacked(i) && populateResult(i)) return true;
            }
            if (meaningfulChars >= 4) {
                for (size_t i = 0; i < blocks.size(); ++i) {
                    if (i >= winStart && i < winEnd) continue;
                    if (matchesOrigBacked(i) && populateResult(i)) return true;
                }
            }
            return false;
        }

        // EN-only timeline without orig_text: only allow positional match when page counts closely align and speaker parity matches
        long countDiff = (long)blocks.size() - (long)totalPages;
        if (countDiff < 0) countDiff = -countDiff;
        if (totalPages > 0 && countDiff > 2) {
            return false;
        }

        size_t maxLookahead = (size_t)countDiff + 1;
        size_t winEnd = (std::min)(blocks.size(), pageIdxHint + maxLookahead + 1);
        for (size_t idx = pageIdxHint; idx < winEnd; ++idx) {
            const auto& blk = blocks[idx];
            if (NamesCompatibleForBlock(origName, cleanOrigName, blk, true)) {
                if (populateResult(idx)) return true;
            }
        }
        return false;
    }

    bool TranslateTimelineChoice(int32_t storyId, size_t blockIdx, size_t choiceIdx, const std::string& origChoice, std::string& outTransChoice) {
        std::shared_lock<std::shared_mutex> lock(g_storyMutex);
        auto it = g_storyTimelines.find(storyId);
        if (it != g_storyTimelines.end()) {
            if (blockIdx < it->second.blocks.size()) {
                const auto& choices = it->second.blocks[blockIdx].choice_data_list;
                if (choiceIdx < choices.size() && !choices[choiceIdx].empty()) {
                    std::string cand = choices[choiceIdx];
                    FixLiteralEscapes(cand);
                    if (!(cand == origChoice && IsUntranslatedJapaneseStoryField(cand))) {
                        outTransChoice = std::move(cand);
                        RecordTextDebug("Story", "StoryTimeline",
                                        "storyId=" + std::to_string(storyId) + " blk=" + std::to_string(blockIdx) + " choice=" + std::to_string(choiceIdx),
                                        origChoice, outTransChoice, it->second.source_file,
                                        (int32_t)it->second.blocks[blockIdx].source_line, true);
                        return true;
                    }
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

    static int32_t CountLinesUpToOffset(const std::string& content, size_t offset) {
        if (offset == std::string::npos || offset > content.size()) return 0;
        int32_t line = 1;
        for (size_t i = 0; i < offset; ++i) {
            if (content[i] == '\n') line++;
        }
        return line;
    }

    void RecordTextDebug(const std::string& section, const std::string& sourceType,
                         const std::string& context, const std::string& original,
                         const std::string& translated, const std::string& sourceFile,
                         int32_t sourceLine, bool matched) {
        if (!g_textDebugEnabled.load(std::memory_order_relaxed)) return;

        auto now = std::chrono::system_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
        std::time_t tt = std::chrono::system_clock::to_time_t(now);
        std::tm tmBuf{};
#ifdef _WIN32
        localtime_s(&tmBuf, &tt);
#else
        localtime_r(&tt, &tmBuf);
#endif
        char ts[32];
        snprintf(ts, sizeof(ts), "%02d:%02d:%02d.%03d",
                 tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec, (int)ms.count());

        std::lock_guard<std::mutex> lock(g_debugMutex);
        // Deduplicate against recent entries so frame-by-frame UI polling doesn't flood history
        for (auto it = g_debugHistory.rbegin(); it != g_debugHistory.rend(); ++it) {
            if (it->section == section && it->sourceType == sourceType &&
                it->context == context && it->original == original &&
                it->translated == translated) {
                it->timestamp = ts;
                if (sourceLine > 0 && it->sourceLine == 0) it->sourceLine = sourceLine;
                return;
            }
        }

        TextDebugEntry e;
        e.seq = ++g_debugSeq;
        e.timestamp = ts;
        e.section = section;
        e.sourceType = sourceType;
        e.context = context;
        e.original = original;
        e.translated = translated;
        e.sourceFile = sourceFile;
        e.sourceLine = sourceLine;
        e.matched = matched;

        if (g_debugHistory.size() >= kMaxTextDebugEntries) {
            g_debugHistory.pop_front();
        }
        g_debugHistory.push_back(std::move(e));
    }

    std::vector<TextDebugEntry> GetTextDebugHistory(const std::string& sectionFilter) {
        std::lock_guard<std::mutex> lock(g_debugMutex);
        std::vector<TextDebugEntry> out;
        out.reserve(g_debugHistory.size());
        for (auto it = g_debugHistory.rbegin(); it != g_debugHistory.rend(); ++it) {
            if (sectionFilter.empty() || it->section == sectionFilter) {
                out.push_back(*it);
            }
        }
        return out;
    }

    void ClearTextDebugHistory() {
        std::lock_guard<std::mutex> lock(g_debugMutex);
        g_debugHistory.clear();
    }

    void SetTextDebugEnabled(bool enabled) {
        g_textDebugEnabled.store(enabled, std::memory_order_relaxed);
    }

    bool IsTextDebugEnabled() {
        return g_textDebugEnabled.load(std::memory_order_relaxed);
    }

    int32_t ResolveDebugEntrySourceLine(uint64_t seq) {
        std::string file;
        std::string sourceType;
        std::string context;
        std::string original;
        std::string translated;
        {
            std::lock_guard<std::mutex> lock(g_debugMutex);
            for (const auto& e : g_debugHistory) {
                if (e.seq == seq) {
                    if (e.sourceLine > 0) return e.sourceLine;
                    file = e.sourceFile;
                    sourceType = e.sourceType;
                    context = e.context;
                    original = e.original;
                    translated = e.translated;
                    break;
                }
            }
        }
        if (file.empty()) return 0;

        std::ifstream f(file, std::ios::binary);
        if (!f.is_open()) return 0;
        std::stringstream ss;
        ss << f.rdbuf();
        std::string content = ss.str();
        if (content.empty()) return 0;

        size_t foundPos = std::string::npos;
        if (sourceType == "ConstText") {
            size_t eq = context.find("textId=");
            if (eq != std::string::npos) {
                std::string key = "\"" + context.substr(eq + 7) + "\"";
                foundPos = content.find(key);
            }
        } else if (sourceType == "UIPath" || sourceType == "UIPath(*)") {
            std::string pathKey = (sourceType == "UIPath(*)") ? "\"*\"" : ("\"" + JsonUtils::EscapeString(context) + "\"");
            size_t pathPos = content.find(pathKey);
            if (pathPos != std::string::npos) {
                if (!original.empty()) {
                    std::string origKey = "\"" + JsonUtils::EscapeString(original) + "\"";
                    size_t p2 = content.find(origKey, pathPos);
                    if (p2 != std::string::npos) foundPos = p2;
                }
                if (foundPos == std::string::npos && !translated.empty()) {
                    std::string trVal = "\"" + JsonUtils::EscapeString(translated) + "\"";
                    size_t p2 = content.find(trVal, pathPos);
                    if (p2 != std::string::npos) foundPos = p2;
                }
                if (foundPos == std::string::npos) foundPos = pathPos;
            }
        } else if (sourceType == "MasterDB") {
            std::string rowKey;
            size_t b1 = context.find('[');
            size_t b2 = (b1 != std::string::npos) ? context.find(']', b1 + 1) : std::string::npos;
            if (b1 != std::string::npos && b2 != std::string::npos) {
                rowKey = context.substr(b1 + 1, b2 - b1 - 1);
            } else {
                size_t c1 = context.find(':');
                size_t c2 = (c1 != std::string::npos) ? context.find(':', c1 + 1) : std::string::npos;
                if (c1 != std::string::npos && c2 != std::string::npos) {
                    rowKey = context.substr(c1 + 1, c2 - c1 - 1);
                }
            }
            size_t startPos = 0;
            if (!rowKey.empty()) {
                size_t rp = content.find("\"" + JsonUtils::EscapeString(rowKey) + "\"");
                if (rp != std::string::npos) startPos = rp;
            }
            if (!translated.empty()) {
                size_t tp = content.find("\"" + JsonUtils::EscapeString(translated) + "\"", startPos);
                if (tp != std::string::npos) foundPos = tp;
            }
            if (foundPos == std::string::npos && startPos > 0) foundPos = startPos;
        }

        if (foundPos == std::string::npos && !original.empty()) {
            foundPos = content.find("\"" + JsonUtils::EscapeString(original) + "\"");
        }
        if (foundPos == std::string::npos && !translated.empty()) {
            foundPos = content.find("\"" + JsonUtils::EscapeString(translated) + "\"");
        }

        int32_t line = (foundPos != std::string::npos) ? CountLinesUpToOffset(content, foundPos) : 0;
        if (line > 0) {
            std::lock_guard<std::mutex> lock(g_debugMutex);
            for (auto& e : g_debugHistory) {
                if (e.seq == seq) {
                    e.sourceLine = line;
                    break;
                }
            }
        }
        return line;
    }

}
