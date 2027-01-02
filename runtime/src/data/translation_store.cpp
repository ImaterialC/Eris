#include "data/translation_store.h"

#include "core/logger.h"
#include "core/text_utils.h"
#include "core/utf.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "yyjson.h"

namespace eris::data {

namespace {

std::string ReadWholeFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) return "";
    std::ostringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

yyjson_doc* ReadJson(std::string_view text, std::string* outError) {
    yyjson_read_err err{};
    yyjson_doc* doc = yyjson_read_opts(
        const_cast<char*>(text.data()),
        text.size(),
        YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS,
        nullptr,
        &err);
    if (!doc && outError) {
        *outError = err.msg ? err.msg : "Invalid JSON";
    }
    return doc;
}

std::string GetStr(yyjson_val* obj, const char* key) {
    yyjson_val* v = yyjson_obj_get(obj, key);
    if (v && yyjson_is_str(v)) {
        const char* s = yyjson_get_str(v);
        if (s) return std::string(s, yyjson_get_len(v));
    }
    return "";
}

int32_t ParseStoryIdFromFilename(std::string_view filename) {
    const size_t pos = filename.rfind("storytimeline_");
    if (pos == std::string_view::npos) return 0;
    size_t start = pos + 14;
    int32_t id = 0;
    bool hasDigit = false;
    while (start < filename.size() && filename[start] >= '0' && filename[start] <= '9') {
        id = id * 10 + (filename[start] - '0');
        hasDigit = true;
        ++start;
    }
    return hasDigit ? id : 0;
}

bool WriteTextFile(const std::string& path, const std::string& content) {
    std::error_code ec;
    std::filesystem::path p(path);
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) return false;
    file.write(content.data(), static_cast<std::streamsize>(content.size()));
    return file.good();
}

std::string FinishMutDoc(yyjson_mut_doc* doc) {
    size_t len = 0;
    char* raw = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY_TWO_SPACES | YYJSON_WRITE_NEWLINE_AT_END, &len);
    std::string out = raw ? std::string(raw, len) : "{}";
    if (raw) std::free(raw);
    yyjson_mut_doc_free(doc);
    return out;
}

std::string_view StripDispOrderPrefix(std::string_view s) {
    constexpr std::string_view kPrefix = "{disp_order=";
    if (s.size() <= kPrefix.size() + 1 || s.substr(0, kPrefix.size()) != kPrefix) return s;
    size_t i = kPrefix.size();
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
    if (i > kPrefix.size() && i < s.size() && s[i] == '}') {
        s.remove_prefix(i + 1);
    }
    return s;
}

}  // namespace

TranslationStore& TranslationStore::Instance() {
    static TranslationStore instance;
    return instance;
}

TranslationStore::~TranslationStore() {
    if (loadThreadRunning_ && loadThread_.joinable()) {
        loadThread_.join();
        loadThreadRunning_ = false;
    }
    {
        std::lock_guard<std::mutex> lock(dumpMutex_);
        dumpStop_ = true;
    }
    dumpCv_.notify_all();
    if (dumpThreadRunning_ && dumpThread_.joinable()) {
        dumpThread_.join();
        dumpThreadRunning_ = false;
    }
}

void TranslationStore::Reset() {
    WaitForLoad();
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        modDir_.clear();
        dumpsDir_.clear();
        packManifest_ = PackManifest{};
        master_.clear();
        monsterComments_.clear();
        monsterSkills_.clear();
        masterTableOverlays_.clear();
        masterEntryCount_ = 0;
        constText_.clear();
        uiPaths_.clear();
        uiPathEntryCount_ = 0;
        storyFallback_.clear();
        storyPathIndex_.clear();
        storyPackPath_.clear();
        storyPackEntries_.clear();
        activeStory_ = StoryTimeline{};
        textSettings_.Clear();
        bundleIndex_.Clear();
    }
    {
        std::unique_lock<std::shared_mutex> pLock(provenanceMutex_);
        provenanceSet_.clear();
        provenanceRing_.clear();
        provenanceCursor_ = 0;
    }
    {
        std::lock_guard<std::mutex> dLock(dumpMutex_);
        dumpedMaster_.clear();
        dumpedConstText_.clear();
        dumpedUIPaths_.clear();
        dumpedStories_.clear();
        dumpDirty_ = false;
    }
    loaded_.store(false, std::memory_order_release);
}

bool TranslationStore::IsCollationTextId(int32_t textId) {
    switch (textId) {
        case 1264528800:  // CHARACTER_KANA_A
        case 1396196809:  // CHARACTER_KANA_N
        case 1494424835:  // CHARACTER_KANA_SO
        case 1422318528:  // CHARACTER_KANA_TA
        case 1626577707:  // CHARACTER_KANA_HO
        case 1857597950:  // CHARACTER_KANA_MA
            return true;
        default:
            return false;
    }
}

bool TranslationStore::LoadMasterTablesOverlayJson(std::string_view jsonText, std::string* outError) {
    yyjson_doc* doc = ReadJson(jsonText, outError);
    if (!doc) return false;
    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!root || !yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        if (outError) *outError = "master_tables.json root must be an object";
        return false;
    }

    std::unique_lock<std::shared_mutex> lock(mutex_);
    yyjson_obj_iter it = yyjson_obj_iter_with(root);
    yyjson_val* key = nullptr;
    while ((key = yyjson_obj_iter_next(&it)) != nullptr) {
        yyjson_val* val = yyjson_obj_iter_get_val(key);
        std::string hashKey(yyjson_get_str(key), yyjson_get_len(key));
        if (hashKey.empty() || !val) continue;

        MasterTableEntry entry;
        if (yyjson_is_str(val)) {
            entry.table_name.assign(yyjson_get_str(val), yyjson_get_len(val));
        } else if (yyjson_is_obj(val)) {
            entry.table_name = GetStr(val, "table_name");
            if (entry.table_name.empty()) entry.table_name = GetStr(val, "name");
            yyjson_val* comp = yyjson_obj_get(val, "is_composite_pk");
            if (!comp) comp = yyjson_obj_get(val, "is_composite");
            if (comp && yyjson_is_bool(comp)) entry.is_composite_pk = yyjson_get_bool(comp);
        }

        if (!entry.table_name.empty()) {
            masterTableOverlays_[std::move(hashKey)] = std::move(entry);
        }
    }

    yyjson_doc_free(doc);
    return true;
}

bool TranslationStore::LoadMasterJson(std::string_view jsonText, std::string* outError) {
    yyjson_doc* doc = ReadJson(jsonText, outError);
    if (!doc) return false;
    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!root || !yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        if (outError) *outError = "master.json root must be an object";
        return false;
    }

    std::unique_lock<std::shared_mutex> lock(mutex_);
    yyjson_obj_iter tblIt = yyjson_obj_iter_with(root);
    yyjson_val* tblKey = nullptr;
    while ((tblKey = yyjson_obj_iter_next(&tblIt)) != nullptr) {
        yyjson_val* tblObj = yyjson_obj_iter_get_val(tblKey);
        if (!tblObj || !yyjson_is_obj(tblObj)) continue;

        std::string tableName(yyjson_get_str(tblKey), yyjson_get_len(tblKey));
        auto& tableMap = master_[tableName];

        yyjson_obj_iter rowIt = yyjson_obj_iter_with(tblObj);
        yyjson_val* rowKeyVal = nullptr;
        while ((rowKeyVal = yyjson_obj_iter_next(&rowIt)) != nullptr) {
            yyjson_val* rowObj = yyjson_obj_iter_get_val(rowKeyVal);
            if (!rowObj || !yyjson_is_obj(rowObj)) continue;

            std::string rowKey(yyjson_get_str(rowKeyVal), yyjson_get_len(rowKeyVal));
            auto& rowMap = tableMap[rowKey];

            yyjson_obj_iter colIt = yyjson_obj_iter_with(rowObj);
            yyjson_val* colKeyVal = nullptr;
            while ((colKeyVal = yyjson_obj_iter_next(&colIt)) != nullptr) {
                yyjson_val* textVal = yyjson_obj_iter_get_val(colKeyVal);
                if (!textVal || !yyjson_is_str(textVal)) continue;

                std::string colStr(yyjson_get_str(colKeyVal), yyjson_get_len(colKeyVal));
                char* endPtr = nullptr;
                long colIdx = std::strtol(colStr.c_str(), &endPtr, 10);
                if (endPtr == colStr.c_str()) continue;
                // Old core packs and optional shards can translate fragments before assembly.
                if (static_cast<int32_t>(colIdx) == 19 &&
                    (tableName == "skill_action" || tableName == "labyrinth_skill_action_replace")) continue;

                std::string text = text::FixLiteralEscapes(
                    std::string_view(yyjson_get_str(textVal), yyjson_get_len(textVal)));
                if (text.empty()) continue;

                auto [insIt, inserted] = rowMap.insert_or_assign(static_cast<int32_t>(colIdx), std::move(text));
                if (inserted) ++masterEntryCount_;
                // MasterDB can be cached long before a dialog opens. Keep whole-block
                // provenance separate from the short-lived, general UI output ring.
                if (tableName == "skill_data" && colIdx == 46) {
                    std::string_view rawSkill = insIt->second;
                    std::string_view skill = StripDispOrderPrefix(rawSkill);
                    if (skill.size() != rawSkill.size()) {
                        monsterSkills_.insert(utf::HashFnv1a64(rawSkill));
                    }
                    monsterSkills_.insert(utf::HashFnv1a64(skill));
                    // Boss skills are split on LF by the game before the wrapper.
                    while (!skill.empty()) {
                        auto end = skill.find('\n');
                        if (end) monsterSkills_.insert(utf::HashFnv1a64(skill.substr(0, end)));
                        if (end == skill.npos) break;
                        skill.remove_prefix(end + 1);
                    }
                }
                if ((tableName == "unit_enemy_data" && colIdx == 12) ||
                    (tableName == "enemy_comment_override" && colIdx == 1))
                    monsterComments_.insert(utf::HashFnv1a64(insIt->second));
            }
        }
    }

    yyjson_doc_free(doc);
    return true;
}

bool TranslationStore::LoadConstTextJson(std::string_view jsonText, std::string* outError) {
    yyjson_doc* doc = ReadJson(jsonText, outError);
    if (!doc) return false;
    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!root || !yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        if (outError) *outError = "const_text.json root must be an object";
        return false;
    }

    std::unique_lock<std::shared_mutex> lock(mutex_);
    yyjson_obj_iter it = yyjson_obj_iter_with(root);
    yyjson_val* key = nullptr;
    while ((key = yyjson_obj_iter_next(&it)) != nullptr) {
        yyjson_val* val = yyjson_obj_iter_get_val(key);
        if (!val || !yyjson_is_str(val)) continue;

        std::string keyStr(yyjson_get_str(key), yyjson_get_len(key));
        char* endPtr = nullptr;
        long idLong = std::strtol(keyStr.c_str(), &endPtr, 10);
        if (endPtr == keyStr.c_str()) continue;

        const int32_t textId = static_cast<int32_t>(idLong);
        if (IsCollationTextId(textId)) continue;

        std::string text = text::FixLiteralEscapes(
            std::string_view(yyjson_get_str(val), yyjson_get_len(val)));
        if (!text.empty()) {
            constText_[textId] = std::move(text);
        }
    }

    yyjson_doc_free(doc);
    return true;
}

namespace {
using View = std::string_view;

View TrimLabel(View s) {
    constexpr View wide = u8"\u3000";
    while (!s.empty()) {
        if (View(" \t\r\n").find(s.front()) != View::npos) s.remove_prefix(1);
        else if (s.substr(0, wide.size()) == wide) s.remove_prefix(wide.size());
        else break;
    }
    while (!s.empty()) {
        if (View(" \t\r\n").find(s.back()) != View::npos) s.remove_suffix(1);
        else if (s.size() >= wide.size() && s.substr(s.size() - wide.size()) == wide)
            s.remove_suffix(wide.size());
        else break;
    }
    return s;
}

bool HasParagraphBreak(View label) {
    for (auto lf = label.find('\n'); lf != View::npos; ) {
        const auto next = label.find('\n', lf + 1);
        if (next == View::npos) break;
        const auto line = label.substr(lf + 1, next - lf - 1);
        // Match Python's Unicode whitespace, including ideographic spaces.
        const auto chars = utf::Utf8ToUtf16(line);
        if (std::all_of(chars.begin(), chars.end(), [](char16_t c) {
            return (c >= 0x09 && c <= 0x0D) || (c >= 0x1C && c <= 0x20) ||
                   c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) ||
                   c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
        })) return true;
        lf = next;
    }
    return false;
}

size_t ColorPrefix(View s) {
    constexpr View hex = "0123456789abcdefABCDEF";
    if (s.size() < 8 || s[0] != '[' || s.substr(1, 6).find_first_not_of(hex) != View::npos) return 0;
    if (s[7] == ']') return 8;
    return s.size() >= 15 && s[7] == ',' && s[14] == ']' &&
           s.substr(8, 6).find_first_not_of(hex) == View::npos ? 15 : 0;
}

std::string LabelNewlines(View s) {
    std::string result;
    result.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size() && s[i + 1] == 'n') {
            ++i;
            result += '\n';
        } else if (s[i] == '\r') {
            if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
            result += '\n';
        } else result += s[i];
    }
    return result;
}
}  // namespace

bool TranslationStore::LoadUIPathsJson(std::string_view jsonText, std::string* outError) {
    yyjson_doc* doc = ReadJson(jsonText, outError);
    if (!doc) return false;
    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!root || !yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        if (outError) *outError = "ui_paths.json root must be an object";
        return false;
    }

    std::unique_lock<std::shared_mutex> lock(mutex_);
    yyjson_obj_iter pathIt = yyjson_obj_iter_with(root);
    yyjson_val* pathKey = nullptr;
    while ((pathKey = yyjson_obj_iter_next(&pathIt)) != nullptr) {
        yyjson_val* val = yyjson_obj_iter_get_val(pathKey);
        if (!val) continue;

        std::string uiPath(yyjson_get_str(pathKey), yyjson_get_len(pathKey));
        auto& pathMap = uiPaths_[uiPath];

        if (yyjson_is_str(val)) {
            std::string tr = text::FixLiteralEscapes(
                std::string_view(yyjson_get_str(val), yyjson_get_len(val)));
            if (!tr.empty()) {
                auto [_, inserted] = pathMap.insert_or_assign("", std::move(tr));
                if (inserted) ++uiPathEntryCount_;
            }
        } else if (yyjson_is_obj(val)) {
            yyjson_obj_iter jpIt = yyjson_obj_iter_with(val);
            yyjson_val* jpKey = nullptr;
            while ((jpKey = yyjson_obj_iter_next(&jpIt)) != nullptr) {
                yyjson_val* trVal = yyjson_obj_iter_get_val(jpKey);
                if (!trVal || !yyjson_is_str(trVal)) continue;

                std::string origJp(yyjson_get_str(jpKey), yyjson_get_len(jpKey));
                std::string tr = text::FixLiteralEscapes(
                    std::string_view(yyjson_get_str(trVal), yyjson_get_len(trVal)));
                if (origJp.empty() || tr.empty()) continue;

                if (uiPath == "*") {
                    // Some files pad the left side of '='. Explicit keys always
                    // replace these aliases, independent of JSON member order.
                    const View bare = TrimLabel(origJp);
                    if (!bare.empty() && bare.size() != origJp.size()) {
                        std::string alias(bare);
                        if (!storyFallback_.empty()) storyFallback_.erase(alias);
                        if (pathMap.try_emplace(std::move(alias), TrimLabel(tr)).second)
                            ++uiPathEntryCount_;
                    }
                    if (!storyFallback_.empty()) storyFallback_.erase(origJp);
                }
                auto [_, inserted] = pathMap.insert_or_assign(std::move(origJp), std::move(tr));
                if (inserted) ++uiPathEntryCount_;
            }
        }
    }

    yyjson_doc_free(doc);
    return true;
}

bool TranslationStore::LoadStoryDictJson(std::string_view jsonText, std::string* outError) {
    yyjson_doc* doc = ReadJson(jsonText, outError);
    if (!doc) return false;
    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!root || !yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        if (outError) *outError = "story.json root must be an object";
        return false;
    }

    std::unique_lock<std::shared_mutex> lock(mutex_);
    const auto wildcard = uiPaths_.find("*");
    auto inUI = [&](const std::string& key) {
        return wildcard != uiPaths_.end() && wildcard->second.count(key);
    };
    yyjson_obj_iter it = yyjson_obj_iter_with(root);
    yyjson_val* key = nullptr;
    while ((key = yyjson_obj_iter_next(&it)) != nullptr) {
        yyjson_val* val = yyjson_obj_iter_get_val(key);
        if (!val || !yyjson_is_str(val)) continue;

        std::string origJp = text::FixLiteralEscapes(
            std::string_view(yyjson_get_str(key), yyjson_get_len(key)));
        std::string tr = text::FixLiteralEscapes(
            std::string_view(yyjson_get_str(val), yyjson_get_len(val)));
        if (origJp.empty() || tr.empty()) continue;

        if (!inUI(origJp)) storyFallback_[origJp] = tr;
        const View bare = TrimLabel(origJp);
        if (!bare.empty() && bare.size() != origJp.size()) {
            std::string alias(bare);
            if (!inUI(alias)) storyFallback_.try_emplace(std::move(alias), TrimLabel(tr));
        }
        std::string stripped = text::StripRubyAndTags(origJp);
        if (!stripped.empty() && stripped != origJp && !inUI(stripped)) {
            storyFallback_.try_emplace(std::move(stripped), std::move(tr));
        }
    }

    yyjson_doc_free(doc);
    return true;
}

bool TranslationStore::LoadStoryIndexJson(std::string_view jsonText,
                                          const std::string& storiesDir,
                                          std::string* outError) {
    yyjson_doc* doc = ReadJson(jsonText, outError);
    if (!doc) return false;
    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!root || !yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        if (outError) *outError = "stories/index.json root must be an object";
        return false;
    }

    std::unique_lock<std::shared_mutex> lock(mutex_);
    yyjson_obj_iter it = yyjson_obj_iter_with(root);
    yyjson_val* key = nullptr;
    while ((key = yyjson_obj_iter_next(&it)) != nullptr) {
        yyjson_val* val = yyjson_obj_iter_get_val(key);
        if (!val || !yyjson_is_str(val)) continue;

        std::string keyStr(yyjson_get_str(key), yyjson_get_len(key));
        char* endPtr = nullptr;
        long idLong = std::strtol(keyStr.c_str(), &endPtr, 10);
        if (endPtr != keyStr.data() + keyStr.size() || idLong <= 0 || idLong > INT32_MAX) continue;
        std::string relPath(yyjson_get_str(val), yyjson_get_len(val));
        std::filesystem::path p(relPath);
        if (relPath.empty() || p.is_absolute() || p.has_root_name() ||
            relPath.find("..") != std::string::npos || relPath.find(char(0)) != std::string::npos) continue;
        storyPathIndex_[static_cast<int32_t>(idLong)] = (std::filesystem::path(storiesDir) / p).string();
    }

    yyjson_doc_free(doc);
    return true;
}

bool TranslationStore::ParseStoryTimelineJson(std::string_view jsonText,
                                              int32_t fallbackStoryId,
                                              StoryTimeline& outTimeline,
                                              std::string* outError) {
    yyjson_doc* doc = ReadJson(jsonText, outError);
    if (!doc) return false;
    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!root || !yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        if (outError) *outError = "Story timeline root must be an object";
        return false;
    }

    StoryTimeline tl;
    auto reject = [&]() {
        if (outError) *outError = "Mismatched story_id or invalid timeline slot";
        yyjson_doc_free(doc);
        return false;
    };
    auto id = yyjson_obj_get(root, "story_id");
    if (!yyjson_is_int(id) || fallbackStoryId <= 0 || yyjson_get_sint(id) != fallbackStoryId)
        return reject();
    tl.story_id = fallbackStoryId;

    yyjson_val* listVal = yyjson_obj_get(root, "text_block_list");
    if (!listVal || !yyjson_is_arr(listVal)) {
        yyjson_doc_free(doc);
        if (outError) *outError = "Missing text_block_list array";
        return false;
    }

    const size_t n = yyjson_arr_size(listVal);
    tl.blocks.reserve(n);

    size_t idx = 0;
    size_t max = 0;
    yyjson_val* item = nullptr;
    yyjson_arr_foreach(listVal, idx, max, item) {
        if (!yyjson_is_obj(item)) return reject();
        for (auto key : {"name", "text", "trans_name", "trans_text"}) {
            auto value = yyjson_obj_get(item, key);
            if (value && !yyjson_is_str(value)) return reject();
        }
        if (!yyjson_obj_get(item, "trans_text") && !yyjson_obj_get(item, "trans_name") &&
            !yyjson_obj_get(item, "choice_data_list")) return reject();
        StoryBlock blk;
        blk.name = text::FixLiteralEscapes(GetStr(item, "name"));
        blk.text = text::NormalizeStoryNewlines(GetStr(item, "text"));
        blk.trans_name = text::FixLiteralEscapes(GetStr(item, "trans_name"));
        blk.trans_text = text::NormalizeStoryNewlines(GetStr(item, "trans_text"));

        if (yyjson_val* choices = yyjson_obj_get(item, "choice_data_list")) {
            if (!yyjson_is_arr(choices)) return reject();
            size_t cIdx = 0;
            size_t cMax = 0;
            yyjson_val* cItem = nullptr;
            yyjson_arr_foreach(choices, cIdx, cMax, cItem) {
                if (yyjson_is_str(cItem)) {
                    blk.choice_data_list.push_back(text::NormalizeStoryNewlines(
                        std::string_view(yyjson_get_str(cItem), yyjson_get_len(cItem))));
                } else return reject();
            }
        }
        tl.blocks.push_back(std::move(blk));
    }

    yyjson_doc_free(doc);
    outTimeline = std::move(tl);
    return true;
}

static uint32_t ReadLE32(const unsigned char* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

bool TranslationStore::IndexStoryPack(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const std::streamoff size = in.tellg();
    if (size < 24 || size > (256 << 20)) return false;
    unsigned char header[24];
    if (!in.seekg(0).read(reinterpret_cast<char*>(header), sizeof(header)) ||
        std::memcmp(header, "ERISST01", 8) != 0 || ReadLE32(header + 8) != 1 ||
        ReadLE32(header + 16) != 0 || ReadLE32(header + 20) != 0) return false;
    const uint32_t count = ReadLE32(header + 12);
    const uint64_t dataStart = 24 + 16ULL * count;
    if (count > 100000 || dataStart > static_cast<uint64_t>(size)) return false;
    std::vector<unsigned char> table(16 * count);
    if (count && !in.read(reinterpret_cast<char*>(table.data()), table.size())) return false;
    std::vector<StoryPackEntry> entries;
    entries.reserve(count);
    uint32_t previous = 0;
    uint64_t next = dataStart;
    for (uint32_t i = 0; i < count; ++i) {
        const auto* row = table.data() + 16 * i;
        const uint32_t id = ReadLE32(row);
        const uint32_t length = ReadLE32(row + 4);
        const uint64_t offset = ReadLE32(row + 8) | (uint64_t(ReadLE32(row + 12)) << 32);
        if (id <= previous || id > INT32_MAX || !length || length > (16U << 20) ||
            offset != next || length > static_cast<uint64_t>(size) - offset) return false;
        entries.push_back({static_cast<int32_t>(id), length, offset});
        previous = id;
        next += length;
    }
    if (next != static_cast<uint64_t>(size)) return false;
    std::unique_lock<std::shared_mutex> lock(mutex_);
    storyPackPath_ = path;
    storyPackEntries_ = std::move(entries);
    log::Info("[Store] Indexed %zu stories from stories/timelines.pack (lazy).", storyPackEntries_.size());
    return true;
}

const TranslationStore::StoryPackEntry* TranslationStore::FindPackedStory(int32_t id) const {
    const auto it = std::lower_bound(storyPackEntries_.begin(), storyPackEntries_.end(), id,
        [](const StoryPackEntry& entry, int32_t key) { return entry.id < key; });
    return it != storyPackEntries_.end() && it->id == id ? &*it : nullptr;
}

void TranslationStore::IndexStoriesDirectory(const std::string& storiesDir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(storiesDir, ec) || ec) return;

    const auto pack = storiesDir + "/timelines.pack";
    if (fs::exists(pack, ec)) {
        if (fs::is_regular_file(pack, ec) && IndexStoryPack(pack)) return;
        log::Warn("[Store] Invalid stories/timelines.pack directory. Trying loose stories.");
    }
    IndexLooseStories(storiesDir);
}

void TranslationStore::IndexLooseStories(const std::string& storiesDir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const std::string indexFile = storiesDir + "/index.json";
    if (fs::is_regular_file(indexFile, ec) && !ec) {
        std::string content = ReadWholeFile(indexFile);
        std::string err;
        if (LoadStoryIndexJson(content, storiesDir, &err)) {
            std::shared_lock<std::shared_mutex> lock(mutex_);
            if (!storyPathIndex_.empty()) {
                log::Info("[Store] Indexed %zu stories from stories/index.json (lazy).", storyPathIndex_.size());
                return;
            }
        } else {
            log::Warn("[Store] Failed to parse stories/index.json: %s. Falling back to directory scan.", err.c_str());
        }
    }

    std::unordered_map<int32_t, std::string> localIndex;
    for (fs::recursive_directory_iterator it(storiesDir, fs::directory_options::skip_permission_denied, ec), end;
         it != end && !ec;
         it.increment(ec)) {
        std::error_code entryEc;
        if (!it->is_regular_file(entryEc) || entryEc) continue;
        const fs::path p = it->path();
        if (text::ToLowerAscii(p.extension().string()) != ".json") continue;
        const int32_t storyId = ParseStoryIdFromFilename(p.filename().string());
        if (storyId > 0) {
            localIndex[storyId] = p.string();
        }
    }

    std::unique_lock<std::shared_mutex> lock(mutex_);
    storyPathIndex_ = std::move(localIndex);
    log::Info("[Store] Indexed %zu story files by filename (lazy, zero eager parse).", storyPathIndex_.size());
}

void TranslationStore::LoadAll(const std::string& modDir) {
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        modDir_ = modDir;
        dumpsDir_ = modDir + "/Dumps";
        master_.clear();
        monsterComments_.clear();
        monsterSkills_.clear();
        masterTableOverlays_.clear();
        masterEntryCount_ = 0;
        constText_.clear();
        uiPaths_.clear();
        uiPathEntryCount_ = 0;
        storyFallback_.clear();
        storyPathIndex_.clear();
        storyPackPath_.clear();
        storyPackEntries_.clear();
        activeStory_ = StoryTimeline{};
    }

    const std::string transDir = modDir + "/translations";
    PackManifest manifest = LoadPackManifestFromDir(modDir);
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        packManifest_ = std::move(manifest);
    }

    // 1. Supplemental master_tables.json (optional update resilience)
    if (std::string content = ReadWholeFile(transDir + "/master_tables.json"); !content.empty()) {
        std::string err;
        if (LoadMasterTablesOverlayJson(content, &err)) {
            log::Info("[Store] Loaded %zu master table hash overlays.", GetMasterTableOverlays().size());
        } else {
            log::Warn("[Store] Failed to parse master_tables.json: %s", err.c_str());
        }
    }

    // 2. master.json + optional translations/master/*.json
    if (std::string content = ReadWholeFile(transDir + "/master.json"); !content.empty()) {
        std::string err;
        if (!LoadMasterJson(content, &err)) {
            log::Warn("[Store] Failed to parse master.json: %s", err.c_str());
        }
    }
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const std::string masterSub = transDir + "/master";
        if (fs::is_directory(masterSub, ec) && !ec) {
            for (const auto& entry : fs::directory_iterator(masterSub, ec)) {
                if (ec) break;
                if (!entry.is_regular_file(ec) || text::ToLowerAscii(entry.path().extension().string()) != ".json") continue;
                std::string tblName = entry.path().stem().string();
                std::string content = ReadWholeFile(entry.path().string());
                if (content.empty()) continue;
                // Wrap per-table file into {"tableName": <content>} for uniform parsing.
                std::string wrapped = "{\"" + tblName + "\":" + content + "}";
                std::string err;
                if (!LoadMasterJson(wrapped, &err)) {
                    log::Warn("[Store] Failed to parse master/%s.json: %s", tblName.c_str(), err.c_str());
                }
            }
        }
    }

    // 3. const_text.json
    if (std::string content = ReadWholeFile(transDir + "/const_text.json"); !content.empty()) {
        std::string err;
        if (!LoadConstTextJson(content, &err)) {
            log::Warn("[Store] Failed to parse const_text.json: %s", err.c_str());
        }
    }

    // 4. ui_paths.json
    if (std::string content = ReadWholeFile(transDir + "/ui_paths.json"); !content.empty()) {
        std::string err;
        if (!LoadUIPathsJson(content, &err)) {
            log::Warn("[Store] Failed to parse ui_paths.json: %s", err.c_str());
        }
    }

    // 5. story.json fallback dictionary
    if (std::string content = ReadWholeFile(transDir + "/story.json"); !content.empty()) {
        std::string err;
        if (!LoadStoryDictJson(content, &err)) {
            log::Warn("[Store] Failed to parse story.json: %s", err.c_str());
        }
    }

    // 6. Lazy story index
    IndexStoriesDirectory(transDir + "/stories");

    // 7. text_settings.json
    {
        TextSettings settings;
        settings.LoadFromFile(transDir + "/text_settings.json");
        std::unique_lock<std::shared_mutex> lock(mutex_);
        textSettings_ = std::move(settings);
    }

    // 8. Bundle / movie / audio index
    {
        BundleIndex idx;
        idx.ScanTranslationsDir(transDir);
        std::unique_lock<std::shared_mutex> lock(mutex_);
        bundleIndex_ = std::move(idx);
    }

    log::Info("[Store] Pack ready: master=%zu, const_text=%zu, ui_paths=%zu, story_dict=%zu, stories_indexed=%zu, bundles=%zu",
              MasterEntryCount(), ConstTextCount(), UIPathEntryCount(),
              StoryFallbackCount(), IndexedStoryCount(), BundleKeyCount());

    {
        std::lock_guard<std::mutex> lock(loadMutex_);
        loaded_.store(true, std::memory_order_release);
    }
    loadCv_.notify_all();
}

void TranslationStore::StartAsyncLoad(const std::string& modDir) {
    if (loadThreadRunning_ && loadThread_.joinable()) {
        return;
    }
    loadThreadRunning_ = true;
    loadThread_ = std::thread([this, modDir]() {
        LoadAll(modDir);
    });
}

void TranslationStore::WaitForLoad() {
    std::unique_lock<std::mutex> lock(loadMutex_);
    if (!loaded_.load(std::memory_order_acquire) && loadThreadRunning_) {
        loadCv_.wait(lock, [this]() { return loaded_.load(std::memory_order_acquire); });
    }
    lock.unlock();
    if (loadThreadRunning_ && loadThread_.joinable()) {
        loadThread_.join();
        loadThreadRunning_ = false;
    }
}

PackManifest TranslationStore::GetPackManifest() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return packManifest_;
}

bool TranslationStore::TranslateMasterDB(const std::string& tableName,
                                         const std::string& rowKey,
                                         int32_t colIdx,
                                         std::string& outTranslated) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    auto tIt = master_.find(tableName);
    if (tIt == master_.end()) return false;
    auto rIt = tIt->second.find(rowKey);
    if (rIt == tIt->second.end()) return false;
    auto cIt = rIt->second.find(colIdx);
    if (cIt == rIt->second.end() || cIt->second.empty()) return false;
    outTranslated = cIt->second;
    return true;
}

const std::unordered_map<std::string, MasterTableEntry>& TranslationStore::GetMasterTableOverlays() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return masterTableOverlays_;
}

size_t TranslationStore::MasterEntryCount() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return masterEntryCount_;
}

bool TranslationStore::HasConstText(int32_t textId) const {
    if (IsCollationTextId(textId)) return false;
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return constText_.find(textId) != constText_.end();
}

bool TranslationStore::TranslateConstText(int32_t textId, std::string& outTranslated) const {
    if (IsCollationTextId(textId)) return false;
    std::shared_lock<std::shared_mutex> lock(mutex_);
    auto it = constText_.find(textId);
    if (it == constText_.end() || it->second.empty()) return false;
    outTranslated = it->second;
    return true;
}

size_t TranslationStore::ConstTextCount() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return constText_.size();
}

bool TranslationStore::TranslateUIPath(const std::string& hierarchyPath,
                                       const std::string& origJp,
                                       std::string& outTranslated) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    auto lookup = [&](auto path, const std::string& key, bool joined = false) {
        if (path == uiPaths_.end()) return false;
        auto it = path->second.find(key);
        if (it == path->second.end() || it->second.empty()) return false;
        if (joined && (!text::PlaceholderParityOk(origJp, it->second) ||
                       !text::HasBalancedFormatBraces(it->second))) return false;
        outTranslated = it->second;
        return true;
    };
    auto exact = [&](auto path, const std::string& key) {
        return !key.empty() && (lookup(path, key) ||
            ((key.find('\r') != key.npos || key.find("\\n") != key.npos) &&
             lookup(path, LabelNewlines(key))));
    };
    auto path = hierarchyPath.empty() || hierarchyPath == "*" ? uiPaths_.end() : uiPaths_.find(hierarchyPath);
    if (path != uiPaths_.end() && (exact(path, origJp) || lookup(path, ""))) return true;
    auto wildcard = uiPaths_.find("*");
    if (origJp.empty() || (wildcard == uiPaths_.end() && path == uiPaths_.end())) return false;
    if (exact(wildcard, origJp)) return true;

    View original(origJp);
    View core = TrimLabel(original);
    if (core.empty()) return false;
    auto restore = [&](View whole, View middle) {
        const size_t offset = middle.data() - whole.data();
        outTranslated.insert(0, whole.substr(0, offset));
        outTranslated.append(whole.substr(offset + middle.size()));
    };
    if (core.size() != original.size() && exact(wildcard, std::string(core))) {
        restore(original, core);
        return true;
    }

    const size_t prefix = ColorPrefix(core);
    const bool wrapped = prefix && core.size() >= prefix + 3 && core.find("[-]") == core.size() - 3;
    View inner = wrapped ? core.substr(prefix, core.size() - prefix - 3) : core;
    View bare = TrimLabel(inner);
    if (bare.empty()) return false;
    bool found = wrapped && exact(wildcard, std::string(inner));
    if (!found) {
        found = wrapped && bare.size() != inner.size() && exact(wildcard, std::string(bare));
        if (!found && (bare.find("[rub:") != View::npos || bare.find("[dot]") != View::npos))
            found = exact(wildcard, text::StripRubyAndTags(bare));
        // Last resort for hard-wrapped Japanese. Preserve paragraph breaks,
        // authored output, outer whitespace and the existing color wrapper.
        if (!found && (bare.find_first_of("\r\n") != View::npos || bare.find("\\n") != View::npos) &&
            utf::ContainsJapanese(bare)) {
            auto joined = LabelNewlines(bare);
            if (HasParagraphBreak(joined)) return false;
            joined.erase(std::remove(joined.begin(), joined.end(), '\n'), joined.end());
            if (joined.empty() || !text::PlaceholderParityOk(origJp, joined)) return false;
            found = lookup(path, joined, true) || lookup(wildcard, joined, true);
        }
        if (!found) return false;
        restore(inner, bare);
    }
    if (wrapped && !ColorPrefix(TrimLabel(outTranslated))) restore(core, inner);
    restore(original, core);
    return true;
}

size_t TranslationStore::UIPathEntryCount() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return uiPathEntryCount_;
}

bool TranslationStore::TranslateStoryFallback(const std::string& origJp, std::string& outTranslated) const {
    if (origJp.empty()) return false;
    std::shared_lock<std::shared_mutex> lock(mutex_);
    auto it = storyFallback_.find(origJp);
    if (it != storyFallback_.end() && !it->second.empty()) {
        outTranslated = it->second;
        return true;
    }
    const std::string stripped = text::StripRubyAndTags(origJp);
    if (!stripped.empty() && stripped != origJp) {
        it = storyFallback_.find(stripped);
        if (it != storyFallback_.end() && !it->second.empty()) {
            outTranslated = it->second;
            return true;
        }
    }
    return false;
}

size_t TranslationStore::StoryFallbackCount() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return storyFallback_.size();
}

bool TranslationStore::HasStoryTimeline(int32_t storyId) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return FindPackedStory(storyId) || storyPathIndex_.find(storyId) != storyPathIndex_.end();
}

bool TranslationStore::LoadStoryTimeline(int32_t storyId) {
    std::string path;
    StoryPackEntry packed{};
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        if (activeStory_.story_id == storyId && !activeStory_.blocks.empty()) return true;
        if (const auto* entry = FindPackedStory(storyId)) {
            packed = *entry;
            path = storyPackPath_;
        } else {
            const auto it = storyPathIndex_.find(storyId);
            if (it == storyPathIndex_.end()) return false;
            path = it->second;
        }
    }

    StoryTimeline parsed;
    std::string err;
    if (packed.length) {
        std::ifstream in(path, std::ios::binary);
        std::string content(packed.length, char(0));
        if (!in.seekg(static_cast<std::streamoff>(packed.offset)).read(content.data(), packed.length) ||
            !ParseStoryTimelineJson(content, storyId, parsed, &err)) {
            log::Warn("[Store] Unreadable or invalid packed story %d: %s. Trying loose JSON.", storyId, err.c_str());
            IndexLooseStories(std::filesystem::path(path).parent_path().string());
            std::shared_lock<std::shared_mutex> lock(mutex_);
            const auto it = storyPathIndex_.find(storyId);
            if (it == storyPathIndex_.end()) return false;
            path = it->second;
            packed = {};
        }
    }
    if (!packed.length && !ParseStoryTimelineJson(ReadWholeFile(path), storyId, parsed, &err)) {
        log::Warn("[Store] Failed to parse story %d ('%s'): %s", storyId, path.c_str(), err.c_str());
        return false;
    }

    std::unique_lock<std::shared_mutex> lock(mutex_);
    activeStory_ = std::move(parsed);
    log::Info("[Store] Lazily loaded story %d (%zu blocks).", storyId, activeStory_.blocks.size());
    return true;
}

bool TranslationStore::GetActiveStoryBlock(int32_t storyId,
                                           size_t blockIndex,
                                           std::string& outTransText,
                                           std::string& outTransName) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (activeStory_.story_id != storyId || blockIndex >= activeStory_.blocks.size()) {
        return false;
    }
    const StoryBlock& blk = activeStory_.blocks[blockIndex];
    if (blk.trans_text.empty() && blk.trans_name.empty()) {
        return false;
    }
    outTransText = blk.trans_text;
    outTransName = blk.trans_name;
    return true;
}

bool TranslationStore::TranslateActiveStoryChoice(int32_t storyId,
                                                  size_t blockIndex,
                                                  size_t choiceIndex,
                                                  std::string& outTransChoice) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (activeStory_.story_id != storyId || blockIndex >= activeStory_.blocks.size()) {
        return false;
    }
    const StoryBlock& blk = activeStory_.blocks[blockIndex];
    if (choiceIndex >= blk.choice_data_list.size() || blk.choice_data_list[choiceIndex].empty()) {
        return false;
    }
    outTransChoice = blk.choice_data_list[choiceIndex];
    return true;
}

StoryTimeline TranslationStore::ActiveStory() const {
    std::shared_lock lock(mutex_);
    return activeStory_;
}

void TranslationStore::ClearActiveStory() {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    activeStory_ = StoryTimeline{};
}

size_t TranslationStore::IndexedStoryCount() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return storyPackPath_.empty() ? storyPathIndex_.size() : storyPackEntries_.size();
}

void TranslationStore::RecordTranslatedOutput(std::string_view translated) {
    if (translated.empty()) return;
    const uint64_t hash = utf::HashFnv1a64(translated);

    std::unique_lock<std::shared_mutex> lock(provenanceMutex_);
    if (provenanceSet_.find(hash) != provenanceSet_.end()) {
        return;
    }
    if (provenanceRing_.size() < kMaxProvenanceEntries) {
        provenanceRing_.push_back(hash);
    } else {
        const uint64_t evicted = provenanceRing_[provenanceCursor_];
        provenanceSet_.erase(evicted);
        provenanceRing_[provenanceCursor_] = hash;
        provenanceCursor_ = (provenanceCursor_ + 1) % kMaxProvenanceEntries;
    }
    provenanceSet_.insert(hash);
}

bool TranslationStore::IsMonsterTranslation(std::string_view block, bool skill) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    auto hash = utf::HashFnv1a64(block);
    if (monsterSkills_.count(hash) || (!skill && monsterComments_.count(hash))) return true;
    // Boss skill headings expand {0} before splitting. Do not replace numbers
    // in damage values, durations, or other unrelated prose.
    if (!skill && block.size() > 8 && block.substr(0, 7) == "[Skill ") {
        size_t pos = 7;
        while (pos < block.size()) {
            const unsigned char c = static_cast<unsigned char>(block[pos]);
            if (c >= '0' && c <= '9') {
                ++pos;
            } else if (pos + 2 < block.size() &&
                       static_cast<unsigned char>(block[pos]) == 0xEF &&
                       static_cast<unsigned char>(block[pos + 1]) == 0xBC &&
                       static_cast<unsigned char>(block[pos + 2]) >= 0x90 &&
                       static_cast<unsigned char>(block[pos + 2]) <= 0x99) {
                pos += 3; // UTF-8 fullwidth digit '０'..'９' (U+FF10..U+FF19)
            } else {
                break;
            }
        }
        if (pos > 7 && pos < block.size() && block[pos] == ']') {
            std::string pattern(block);
            pattern.replace(7, pos - 7, "{0}");
            if (monsterSkills_.count(utf::HashFnv1a64(pattern))) return true;
        }
    }
    return false;
}

bool TranslationStore::WasTranslatedOutput(std::string_view candidate) const {
    if (candidate.empty()) return false;
    const uint64_t hash = utf::HashFnv1a64(candidate);
    std::shared_lock<std::shared_mutex> lock(provenanceMutex_);
    return provenanceSet_.find(hash) != provenanceSet_.end();
}

bool TranslationStore::GetTextSetting(std::string_view hierarchyPath, TextSetting& outSetting, std::string* matchedKey) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return textSettings_.GetSetting(hierarchyPath, outSetting, matchedKey);
}

std::string TranslationStore::GetGlobalFontName() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return textSettings_.GetGlobalFontName();
}

bool TranslationStore::HasTextSettings() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return textSettings_.HasAnySettings();
}

bool TranslationStore::HasBundleOverride(std::string_view assetNameOrPath, std::string& outPath) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return bundleIndex_.HasOverride(assetNameOrPath, outPath);
}

bool TranslationStore::IsCustomBundlePath(std::string_view path) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return bundleIndex_.IsCustomPath(path);
}

size_t TranslationStore::BundleKeyCount() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return bundleIndex_.GetKeyCount();
}

void TranslationStore::EnsureDumpThreadStarted() {
    if (dumpThreadRunning_) return;
    dumpStop_ = false;
    dumpThreadRunning_ = true;
    dumpThread_ = std::thread([this]() { DumpLoop(); });
}

void TranslationStore::DumpLoop() {
    std::unique_lock<std::mutex> lock(dumpMutex_);
    while (!dumpStop_) {
        dumpCv_.wait_for(lock, std::chrono::seconds(5), [this]() {
            return dumpStop_ || dumpDirty_;
        });
        if (dumpStop_) break;
        if (!dumpDirty_) continue;
        lock.unlock();
        FlushDumpsNow();
        lock.lock();
    }
}

void TranslationStore::QueueDumpMaster(const std::string& tableName,
                                       const std::string& rowKey,
                                       int32_t colIdx,
                                       const std::string& origJp) {
    if (tableName.empty() || rowKey.empty() || origJp.empty()) return;
    std::lock_guard<std::mutex> lock(dumpMutex_);
    auto& cell = dumpedMaster_[tableName][rowKey];
    if (cell.find(colIdx) == cell.end()) {
        cell[colIdx] = origJp;
        dumpDirty_ = true;
        EnsureDumpThreadStarted();
        dumpCv_.notify_one();
    }
}

void TranslationStore::QueueDumpConstText(int32_t textId, const std::string& origJp) {
    if (IsCollationTextId(textId) || origJp.empty()) return;
    std::lock_guard<std::mutex> lock(dumpMutex_);
    if (dumpedConstText_.find(textId) == dumpedConstText_.end()) {
        dumpedConstText_[textId] = origJp;
        dumpDirty_ = true;
        EnsureDumpThreadStarted();
        dumpCv_.notify_one();
    }
}

void TranslationStore::QueueDumpUIPath(const std::string& hierarchyPath, const std::string& origJp) {
    if (hierarchyPath.empty() || origJp.empty()) return;
    std::lock_guard<std::mutex> lock(dumpMutex_);
    auto& pathMap = dumpedUIPaths_[hierarchyPath];
    if (pathMap.find(origJp) == pathMap.end()) {
        pathMap[origJp] = "";
        dumpDirty_ = true;
        EnsureDumpThreadStarted();
        dumpCv_.notify_one();
    }
}

void TranslationStore::QueueDumpStoryLine(int32_t storyId,
                                          const std::string& speaker,
                                          const std::string& text) {
    if (storyId <= 0 || text.empty()) return;
    std::lock_guard<std::mutex> lock(dumpMutex_);
    dumpedStories_[storyId].emplace_back(speaker, text);
    dumpDirty_ = true;
    EnsureDumpThreadStarted();
    dumpCv_.notify_one();
}

void TranslationStore::FlushDumpsNow() {
    std::string dumpsDir;
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        dumpsDir = dumpsDir_;
    }
    if (dumpsDir.empty()) return;

    decltype(dumpedMaster_) masterSnap;
    decltype(dumpedConstText_) constSnap;
    decltype(dumpedUIPaths_) uiSnap;
    decltype(dumpedStories_) storySnap;
    {
        std::lock_guard<std::mutex> lock(dumpMutex_);
        if (!dumpDirty_) return;
        masterSnap = dumpedMaster_;
        constSnap = dumpedConstText_;
        uiSnap = dumpedUIPaths_;
        storySnap = dumpedStories_;
        dumpDirty_ = false;
    }

    if (!masterSnap.empty()) {
        yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
        yyjson_mut_val* root = yyjson_mut_obj(doc);
        yyjson_mut_doc_set_root(doc, root);
        for (const auto& [tbl, rows] : masterSnap) {
            yyjson_mut_val* tblObj = yyjson_mut_obj(doc);
            for (const auto& [rk, cols] : rows) {
                yyjson_mut_val* rowObj = yyjson_mut_obj(doc);
                for (const auto& [ci, val] : cols) {
                    const std::string ck = std::to_string(ci);
                    yyjson_mut_obj_add_strcpy(doc, rowObj, ck.c_str(), val.c_str());
                }
                yyjson_mut_obj_add_val(doc, tblObj, rk.c_str(), rowObj);
            }
            yyjson_mut_obj_add_val(doc, root, tbl.c_str(), tblObj);
        }
        WriteTextFile(dumpsDir + "/dumped_master.json", FinishMutDoc(doc));
    }

    if (!constSnap.empty()) {
        yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
        yyjson_mut_val* root = yyjson_mut_obj(doc);
        yyjson_mut_doc_set_root(doc, root);
        for (const auto& [id, val] : constSnap) {
            const std::string k = std::to_string(id);
            yyjson_mut_obj_add_strcpy(doc, root, k.c_str(), val.c_str());
        }
        WriteTextFile(dumpsDir + "/dumped_const_text.json", FinishMutDoc(doc));
    }

    if (!uiSnap.empty()) {
        yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
        yyjson_mut_val* root = yyjson_mut_obj(doc);
        yyjson_mut_doc_set_root(doc, root);
        for (const auto& [path, entries] : uiSnap) {
            yyjson_mut_val* obj = yyjson_mut_obj(doc);
            for (const auto& [jp, tr] : entries) {
                yyjson_mut_obj_add_strcpy(doc, obj, jp.c_str(), tr.c_str());
            }
            yyjson_mut_obj_add_val(doc, root, path.c_str(), obj);
        }
        WriteTextFile(dumpsDir + "/dumped_ui_paths.json", FinishMutDoc(doc));
    }

    for (const auto& [storyId, lines] : storySnap) {
        yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
        yyjson_mut_val* root = yyjson_mut_obj(doc);
        yyjson_mut_doc_set_root(doc, root);
        yyjson_mut_obj_add_int(doc, root, "story_id", storyId);
        yyjson_mut_val* arr = yyjson_mut_arr(doc);
        for (const auto& [speaker, text] : lines) {
            yyjson_mut_val* blk = yyjson_mut_obj(doc);
            yyjson_mut_obj_add_strcpy(doc, blk, "name", speaker.c_str());
            yyjson_mut_obj_add_strcpy(doc, blk, "text", text.c_str());
            yyjson_mut_obj_add_str(doc, blk, "trans_name", "");
            yyjson_mut_obj_add_str(doc, blk, "trans_text", "");
            yyjson_mut_arr_append(arr, blk);
        }
        yyjson_mut_obj_add_val(doc, root, "text_block_list", arr);
        WriteTextFile(dumpsDir + "/dumped_stories/storytimeline_" + std::to_string(storyId) + ".json",
                      FinishMutDoc(doc));
    }
}

}  // namespace eris::data
