#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace eris::utf {

// Strict UTF-8 <-> UTF-16 conversion with proper surrogate-pair handling
// and replacement character (U+FFFD) on malformed sequences.
std::u16string Utf8ToUtf16(std::string_view utf8);
std::string Utf16ToUtf8(std::u16string_view utf16);

// Detects Japanese script ranges (Hiragana, Katakana, Halfwidth Katakana,
// CJK Unified Ideographs, CJK Symbols/Punctuation).
// NOTE: Only used as a lookup/dump pre-filter, NEVER to decide whether an
// Eris-translated label receives styling (use TranslationStore provenance).
bool ContainsJapanese(std::string_view utf8);

// 64-bit FNV-1a hash for compact string provenance tracking.
uint64_t HashFnv1a64(std::string_view data);

}  // namespace eris::utf
