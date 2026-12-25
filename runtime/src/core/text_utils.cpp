#include "core/text_utils.h"

#include <cctype>
#include <fstream>

namespace eris::text {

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
        }
        out.push_back(input[i]);
    }
    ReplaceAll(out, "{playername}", "{0}");
    return out;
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
