#include "core/text_utils.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <unordered_map>
#include <unordered_set>

namespace eris::text {

std::string ExtractTableNameFromSql(std::string_view sql) {
    if (sql.find('\0') != std::string_view::npos) return {};
    enum class Phase { Start, Projection, Source, Qualified, Table, Alias, AfterAlias, Tail, Done };
    Phase phase = Phase::Start;
    std::string table;
    size_t depth = 0;
    bool projected = false, qualified = false;
    auto wordChar = [](unsigned char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
               (c >= '0' && c <= '9') || c == '_' || c == '$' || c >= 128;
    };
    for (size_t i = 0; i < sql.size();) {
        char c = sql[i++];
        if (std::isspace(static_cast<unsigned char>(c))) continue;
        if (c == '-' && i < sql.size() && sql[i] == '-') {
            while (i < sql.size() && sql[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i < sql.size() && sql[i] == '*') {
            auto end = sql.find("*/", i + 1);
            if (end == std::string_view::npos) return {};
            i = end + 2;
            continue;
        }
        if (phase == Phase::Done) return {};
        std::string value, keyword;
        bool identifier = false;
        if (c == '"' || c == '`' || c == '[' || c == '\'') {
            const char close = c == '[' ? ']' : c;
            bool closed = false;
            while (i < sql.size()) {
                char ch = sql[i++];
                if (ch == close) {
                    if (c != '[' && i < sql.size() && sql[i] == close) ++i;
                    else { closed = true; break; }
                }
                value += ch;
            }
            if (!closed) return {};
            identifier = c != '\'' && !value.empty();
        } else if (wordChar(c)) {
            const size_t start = i - 1;
            while (i < sql.size() && wordChar(sql[i])) ++i;
            value.assign(sql.substr(start, i - start));
            identifier = !(c >= '0' && c <= '9') && c != '$';
            keyword = value;
            for (char& ch : keyword) {
                if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
            }
        }
        if (phase == Phase::Start) {
            if (keyword != "SELECT") return {};
            phase = Phase::Projection;
            continue;
        }
        if (keyword == "SELECT" || keyword == "UNION" || keyword == "INTERSECT" ||
            keyword == "EXCEPT" || keyword == "JOIN") return {};
        if (c == ';') {
            if (depth || (phase != Phase::Table && phase != Phase::AfterAlias &&
                          phase != Phase::Tail)) return {};
            phase = Phase::Done;
            continue;
        }
        if (c == '(') {
            if (phase != Phase::Projection && phase != Phase::Tail) return {};
            if (phase == Phase::Projection) projected = true;
            ++depth;
            continue;
        }
        if (c == ')') {
            if (!depth) return {};
            --depth;
            continue;
        }
        if (depth) continue;
        if (phase == Phase::Projection) {
            if (keyword == "FROM") {
                if (!projected) return {};
                phase = Phase::Source;
            } else projected = true;
            continue;
        }
        if (keyword == "FROM") return {};
        bool clause = keyword == "WHERE" || keyword == "ORDER" || keyword == "GROUP" ||
                      keyword == "HAVING" || keyword == "LIMIT" || keyword == "WINDOW";
        if (phase == Phase::Tail) continue;
        if (phase == Phase::Table && c == '.') {
            if (qualified) return {};
            qualified = true;
            table.clear();
            phase = Phase::Qualified;
            continue;
        }
        if (clause && (phase == Phase::Table || phase == Phase::AfterAlias)) {
            phase = Phase::Tail;
            continue;
        }
        if (!identifier || clause || phase == Phase::AfterAlias) return {};
        if (keyword == "AS") {
            if (phase != Phase::Table) return {};
            phase = Phase::Alias;
        } else if (phase == Phase::Source || phase == Phase::Qualified) {
            table = value;
            phase = Phase::Table;
        } else {
            phase = Phase::AfterAlias;
        }
    }
    if (depth || phase == Phase::Alias || phase == Phase::Qualified) return {};
    return table;
}

namespace {

bool IsHex6ColorTagAt(std::string_view s, size_t pos) {
    if (pos + 8 > s.size()) return false;
    if (s[pos] != '[' || s[pos + 7] != ']') return false;
    for (size_t i = 1; i <= 6; ++i) {
        if (!std::isxdigit(static_cast<unsigned char>(s[pos + i]))) {
            return false;
        }
    }
    return true;
}

bool StartsWithAt(std::string_view s, size_t pos, std::string_view prefix) {
    return pos + prefix.size() <= s.size() && s.substr(pos, prefix.size()) == prefix;
}

void ReplaceAll(std::string& s, std::string_view from, std::string_view to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

uint32_t ReadBigEndianU32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

}  // namespace

std::string StripRubyAndTags(std::string_view input, std::string* outFirstColorPrefix) {
    std::string out;
    out.reserve(input.size());
    bool capturedColor = false;

    size_t i = 0;
    while (i < input.size()) {
        if (input[i] == '[') {
            if (StartsWithAt(input, i, "[rub:")) {
                size_t close = input.find(']', i + 5);
                if (close != std::string_view::npos) {
                    i = close + 1;
                    continue;
                }
            } else if (StartsWithAt(input, i, "[/rub]")) {
                i += 6;
                continue;
            } else if (StartsWithAt(input, i, "[dot]")) {
                i += 5;
                continue;
            } else if (StartsWithAt(input, i, "[/dot]")) {
                i += 6;
                continue;
            } else if (StartsWithAt(input, i, "[-]")) {
                i += 3;
                continue;
            } else if (IsHex6ColorTagAt(input, i)) {
                if (outFirstColorPrefix && !capturedColor) {
                    outFirstColorPrefix->assign(input.substr(i, 8));
                    capturedColor = true;
                }
                i += 8;
                continue;
            } else if (StartsWithAt(input, i, "[b]") || StartsWithAt(input, i, "[i]") ||
                       StartsWithAt(input, i, "[u]") || StartsWithAt(input, i, "[s]") ||
                       StartsWithAt(input, i, "[c]")) {
                i += 3;
                continue;
            } else if (StartsWithAt(input, i, "[/b]") || StartsWithAt(input, i, "[/i]") ||
                       StartsWithAt(input, i, "[/u]") || StartsWithAt(input, i, "[/s]") ||
                       StartsWithAt(input, i, "[/c]")) {
                i += 4;
                continue;
            }
        }
        out.push_back(input[i]);
        ++i;
    }
    return out;
}

std::string FixLiteralEscapes(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '\\' && i + 1 < input.size()) {
            const char next = input[i + 1];
            if (next == 'n') {
                out.push_back('\n');
                ++i;
                continue;
            }
            if (next == 'r') {
                out.push_back('\r');
                ++i;
                continue;
            }
            if (next == 't') {
                out.push_back('\t');
                ++i;
                continue;
            }
            if (next == '"') {
                out.push_back('"');
                ++i;
                continue;
            }
        }
        out.push_back(input[i]);
    }
    ReplaceAll(out, "{playername}", "{0}");
    return out;
}

std::string UnescapeLiteralQuotes(std::string_view input) {
    if (input.find("\\\"") == std::string_view::npos) {
        return std::string(input);
    }
    std::string out;
    out.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '\\' && i + 1 < input.size() && input[i + 1] == '"') {
            out.push_back('"');
            ++i;
            continue;
        }
        out.push_back(input[i]);
    }
    return out;
}

namespace {

bool IsCSharpPlaceholderKeyChar(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool IsPrintfFlagOrLenChar(char c) {
    switch (c) {
        case '-': case '+': case '0': case '1': case '2': case '3': case '4':
        case '5': case '6': case '7': case '8': case '9': case '#': case '.':
        case 'h': case 'l': case 'L':
            return true;
        default:
            return false;
    }
}

bool IsPrintfSpecChar(char c) {
    switch (c) {
        case 'd': case 'i': case 'u': case 'o': case 'x': case 'X':
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
        case 'c': case 's': case 'p':
            return true;
        default:
            return false;
    }
}

struct ExtractedPlaceholders {
    std::unordered_set<std::string> csharp;
    std::unordered_map<std::string, size_t> printfCounts;
};

ExtractedPlaceholders ExtractPlaceholders(std::string_view text) {
    ExtractedPlaceholders out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '{') {
            if (i + 1 < text.size() && text[i + 1] == '{') {
                ++i;
                continue;
            }
            size_t j = i + 1;
            while (j < text.size() && IsCSharpPlaceholderKeyChar(text[j])) ++j;
            if (j > i + 1 && j < text.size()) {
                size_t close = j;
                if (text[j] == ':') {
                    close = text.find('}', j + 1);
                }
                if (close != std::string_view::npos && close < text.size() && text[close] == '}') {
                    out.csharp.emplace(text.substr(i + 1, close - (i + 1)));
                    i = close;
                    continue;
                }
            }
        } else if (text[i] == '%') {
            if (i + 1 < text.size() && text[i + 1] == '%') {
                ++i;
                continue;
            }
            size_t j = i + 1;
            while (j < text.size() && IsPrintfFlagOrLenChar(text[j])) ++j;
            if (j < text.size() && IsPrintfSpecChar(text[j])) {
                ++out.printfCounts[std::string(text.substr(i, j - i + 1))];
                i = j;
            }
        }
    }
    return out;
}

}  // namespace

bool HasIntroducedPlaceholder(std::string_view src, std::string_view dst) {
    if (dst.find('{') == std::string_view::npos && dst.find('%') == std::string_view::npos) {
        return false;
    }
    const auto dstPh = ExtractPlaceholders(dst);
    if (dstPh.csharp.empty() && dstPh.printfCounts.empty()) {
        return false;
    }
    const auto srcPh = ExtractPlaceholders(src);
    for (const auto& tok : dstPh.csharp) {
        if (srcPh.csharp.find(tok) == srcPh.csharp.end()) return true;
    }
    for (const auto& [spec, count] : dstPh.printfCounts) {
        auto it = srcPh.printfCounts.find(spec);
        if (it == srcPh.printfCounts.end() || count > it->second) return true;
    }
    return false;
}

bool PlaceholderParityOk(std::string_view src, std::string_view dst) {
    const auto srcPh = ExtractPlaceholders(src);
    const auto dstPh = ExtractPlaceholders(dst);
    return srcPh.csharp == dstPh.csharp && srcPh.printfCounts == dstPh.printfCounts;
}

bool HasBalancedFormatBraces(std::string_view text) {
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '{') {
            if (i + 1 < text.size() && text[i + 1] == '{') {
                ++i;
                continue;
            }
            // C# String.Format requires numeric index: {digits[,[-]digits][:format]}
            size_t j = i + 1;
            if (j >= text.size() || !std::isdigit(static_cast<unsigned char>(text[j]))) {
                return false;
            }
            while (j < text.size() && std::isdigit(static_cast<unsigned char>(text[j]))) ++j;
            if (j < text.size() && text[j] == ',') {
                ++j;
                if (j < text.size() && text[j] == '-') ++j;
                if (j >= text.size() || !std::isdigit(static_cast<unsigned char>(text[j]))) {
                    return false;
                }
                while (j < text.size() && std::isdigit(static_cast<unsigned char>(text[j]))) ++j;
            }
            if (j < text.size() && text[j] == ':') {
                ++j;
                while (j < text.size() && text[j] != '}') {
                    if (text[j] == '{') return false;
                    ++j;
                }
            }
            if (j >= text.size() || text[j] != '}') {
                return false;
            }
            i = j;
        } else if (text[i] == '}') {
            if (i + 1 < text.size() && text[i + 1] == '}') {
                ++i;
                continue;
            }
            return false;
        }
    }
    return true;
}

std::string NormalizeStoryNewlines(std::string_view input) {
    std::string out = FixLiteralEscapes(input);
    ReplaceAll(out, "\r\n", "\n");
    ReplaceAll(out, "\r", "\n");

    // Trim trailing whitespace/newlines commonly emitted on single story blocks.
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
        out.pop_back();
    }
    return out;
}

std::string InheritColorTag(std::string_view origText, std::string_view transText) {
    if (!IsHex6ColorTagAt(origText, 0)) {
        return std::string(transText);
    }
    if (!transText.empty() && transText[0] == '[') {
        return std::string(transText);
    }
    std::string out;
    out.reserve(transText.size() + 11);
    out.append(origText.substr(0, 8));
    out.append(transText);
    out.append("[-]");
    return out;
}

std::string StripOuterColorTag(std::string_view input) {
    if (!IsHex6ColorTagAt(input, 0)) {
        return std::string(input);
    }
    std::string_view trimmed = input.substr(8);
    if (trimmed.size() >= 3 && trimmed.substr(trimmed.size() - 3) == "[-]") {
        trimmed.remove_suffix(3);
    }
    return std::string(trimmed);
}

std::vector<std::string> SplitContinuationChunks(std::string_view transText, size_t numCmds) {
    if (numCmds == 0) return {};
    if (numCmds == 1) return { std::string(transText) };

    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= transText.size()) {
        size_t nl = transText.find('\n', start);
        if (nl == std::string_view::npos) {
            lines.emplace_back(transText.substr(start));
            break;
        }
        lines.emplace_back(transText.substr(start, nl - start));
        start = nl + 1;
    }
    if (lines.empty()) lines.emplace_back();

    std::vector<std::string> chunks(numCmds);
    if (lines.size() <= numCmds) {
        for (size_t i = 0; i < lines.size(); ++i) {
            if (i == 0) {
                chunks[i] = lines[i];
            } else {
                chunks[i] = (!lines[i].empty() && lines[i][0] == '\n') ? lines[i] : ("\n" + lines[i]);
            }
        }
    } else {
        for (size_t i = 0; i < numCmds - 1; ++i) {
            if (i == 0) {
                chunks[i] = lines[i];
            } else {
                chunks[i] = (!lines[i].empty() && lines[i][0] == '\n') ? lines[i] : ("\n" + lines[i]);
            }
        }
        for (size_t i = numCmds - 1; i < lines.size(); ++i) {
            chunks[numCmds - 1].push_back('\n');
            chunks[numCmds - 1].append(lines[i]);
        }
    }
    return chunks;
}

std::string NormalizeHierarchyNodeName(std::string_view name) {
    std::string out(name);
    if (out.empty()) return out;

    ReplaceAll(out, " (Clone)", "");
    ReplaceAll(out, "(Clone)", "");

    if (!out.empty()) {
        bool allDigits = true;
        for (unsigned char c : out) {
            if (!std::isdigit(c)) {
                allDigits = false;
                break;
            }
        }
        if (allDigits) {
            return "*";
        }
    }
    return out;
}

std::string ToLowerAscii(std::string_view input) {
    std::string out(input);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string NormalizeSlashes(std::string_view input) {
    std::string out(input);
    for (char& c : out) {
        if (c == '\\') c = '/';
    }
    return out;
}

int ParseUnityMajorVersion(std::string_view versionStr) {
    if (versionStr.empty()) return -1;
    int value = 0;
    size_t digits = 0;
    for (char c : versionStr) {
        if (!std::isdigit(static_cast<unsigned char>(c))) break;
        value = value * 10 + (c - '0');
        ++digits;
        if (digits > 6) return -1;
    }
    return digits > 0 ? value : -1;
}

UnityFsHeaderInfo ParseUnityFsHeaderBytes(const uint8_t* data, size_t size) {
    UnityFsHeaderInfo info;
    // Minimum UnityFS header: "UnityFS\0" (8) + version u32 (4) + playerVer\0 + unityVer\0
    if (!data || size < 16) return info;

    static constexpr const char kMagic[] = "UnityFS";
    for (size_t i = 0; i < 8; ++i) {
        if (data[i] != static_cast<uint8_t>(kMagic[i])) {
            return info;
        }
    }

    info.format_version = ReadBigEndianU32(data + 8);
    size_t pos = 12;

    // Skip null-terminated player version string (e.g. "5.x.x").
    while (pos < size && data[pos] != 0) ++pos;
    if (pos >= size) return info;
    ++pos;

    // Read null-terminated Unity generator version string (e.g. "6000.0.62f1").
    const size_t verStart = pos;
    while (pos < size && data[pos] != 0) ++pos;
    if (pos >= size) return info;

    info.unity_version.assign(reinterpret_cast<const char*>(data + verStart), pos - verStart);
    info.major_version = ParseUnityMajorVersion(info.unity_version);
    info.valid = true;
    return info;
}

UnityFsHeaderInfo InspectUnityFsFile(const std::string& filePath) {
    std::ifstream file(filePath, std::ios::binary);
    if (!file.is_open()) {
        return UnityFsHeaderInfo{};
    }
    uint8_t header[128]{};
    file.read(reinterpret_cast<char*>(header), sizeof(header));
    const auto n = static_cast<size_t>(file.gcount());
    return ParseUnityFsHeaderBytes(header, n);
}

bool IsFontBundleCompatible(const UnityFsHeaderInfo& bundleInfo, std::string_view runtimeUnityVersion) {
    if (!bundleInfo.valid) return false;
    const int runtimeMajor = ParseUnityMajorVersion(runtimeUnityVersion);
    if (runtimeMajor <= 0 || bundleInfo.major_version <= 0) {
        return true;  // Unknown version; let caller warn and decide.
    }
    // Reject major version mismatches (e.g. Unity 2018 format 6 inside Unity 6000 format 8).
    return bundleInfo.major_version == runtimeMajor;
}

}  // namespace eris::text
