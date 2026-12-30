#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace eris::text {

std::string ExtractTableNameFromSql(std::string_view sql);

// Strips Priconne NGUI tags: [rub:furigana]...[/rub], [dot]...[/dot], [RRGGBB], [-],
// [b], [/b], [i], [/i], [u], [/u], [s], [/s], [c], [/c].
std::string StripRubyAndTags(std::string_view input, std::string* outFirstColorPrefix = nullptr);

// Normalizes CR/LF line endings and literal "\n", "\r", "\t", "\"" escapes,
// and converts "{playername}" -> "{0}".
std::string NormalizeStoryNewlines(std::string_view input);
std::string FixLiteralEscapes(std::string_view input);

// Replaces only literal `\"` with `"` (preserves `\n`, `\r`, `\t`, and `\\`).
std::string UnescapeLiteralQuotes(std::string_view input);

// Format placeholder guards (C# `{0}`, `{0:F2}`, `{name}` and printf `%d`/`%s`).
bool HasIntroducedPlaceholder(std::string_view src, std::string_view dst);
bool PlaceholderParityOk(std::string_view src, std::string_view dst);
bool HasBalancedFormatBraces(std::string_view text);

// Inherits leading [RRGGBB] color tag from origText into transText (wrapping with [-])
// if origText begins with a 6-hex-digit color tag and transText does not.
std::string InheritColorTag(std::string_view origText, std::string_view transText);

// Removes an outer [RRGGBB]...[-] wrapper if present (for story backlog entries).
std::string StripOuterColorTag(std::string_view input);

// Splits a translated multi-line dialogue block across N continuation PRINT commands.
std::vector<std::string> SplitContinuationChunks(std::string_view transText, size_t numCmds);

// Strips "(Clone)" / " (Clone)" suffixes and maps all-digit segment names to "*".
std::string NormalizeHierarchyNodeName(std::string_view name);

// Lowercase ASCII helper and slash normalizer.
std::string ToLowerAscii(std::string_view input);
std::string NormalizeSlashes(std::string_view input);

// UnityFS header inspection (pure C++ — used strictly by FontManager, NEVER BundleHook).
struct UnityFsHeaderInfo {
    bool valid = false;
    uint32_t format_version = 0;
    std::string unity_version;  // e.g. "6000.0.62f1" or "2018.4.30f1"
    int major_version = -1;
};

UnityFsHeaderInfo ParseUnityFsHeaderBytes(const uint8_t* data, size_t size);
UnityFsHeaderInfo InspectUnityFsFile(const std::string& filePath);
int ParseUnityMajorVersion(std::string_view versionStr);
bool IsFontBundleCompatible(const UnityFsHeaderInfo& bundleInfo, std::string_view runtimeUnityVersion);

}  // namespace eris::text
