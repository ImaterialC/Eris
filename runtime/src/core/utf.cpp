#include "core/utf.h"

namespace eris::utf {

namespace {

constexpr char16_t kReplacementChar = u'\uFFFD';

inline void AppendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        AppendUtf8(out, 0xFFFDu);
    }
}

inline void AppendUtf16(std::u16string& out, uint32_t cp) {
    if (cp <= 0xFFFFu) {
        if (cp >= 0xD800u && cp <= 0xDFFFu) {
            out.push_back(kReplacementChar);
        } else {
            out.push_back(static_cast<char16_t>(cp));
        }
    } else if (cp <= 0x10FFFFu) {
        cp -= 0x10000u;
        out.push_back(static_cast<char16_t>((cp >> 10) + 0xD800u));
        out.push_back(static_cast<char16_t>((cp & 0x3FFu) + 0xDC00u));
    } else {
        out.push_back(kReplacementChar);
    }
}

inline bool IsContinuationByte(unsigned char b) {
    return (b & 0xC0u) == 0x80u;
}

}  // namespace

std::u16string Utf8ToUtf16(std::string_view utf8) {
    std::u16string out;
    out.reserve(utf8.size());

    size_t i = 0;
    const size_t n = utf8.size();
    while (i < n) {
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        if (b0 < 0x80u) {
            out.push_back(static_cast<char16_t>(b0));
            ++i;
            continue;
        }

        if ((b0 & 0xE0u) == 0xC0u) {
            if (i + 1 >= n || !IsContinuationByte(static_cast<unsigned char>(utf8[i + 1]))) {
                out.push_back(kReplacementChar);
                ++i;
                continue;
            }
            const uint32_t cp = ((b0 & 0x1Fu) << 6) | (static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu);
            if (cp < 0x80u) {
                out.push_back(kReplacementChar);
            } else {
                AppendUtf16(out, cp);
            }
            i += 2;
            continue;
        }

        if ((b0 & 0xF0u) == 0xE0u) {
            if (i + 2 >= n ||
                !IsContinuationByte(static_cast<unsigned char>(utf8[i + 1])) ||
                !IsContinuationByte(static_cast<unsigned char>(utf8[i + 2]))) {
                out.push_back(kReplacementChar);
                ++i;
                continue;
            }
            const uint32_t cp = ((b0 & 0x0Fu) << 12) |
                                ((static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu) << 6) |
                                (static_cast<unsigned char>(utf8[i + 2]) & 0x3Fu);
            if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) {
                out.push_back(kReplacementChar);
            } else {
                AppendUtf16(out, cp);
            }
            i += 3;
            continue;
        }

        if ((b0 & 0xF8u) == 0xF0u) {
            if (i + 3 >= n ||
                !IsContinuationByte(static_cast<unsigned char>(utf8[i + 1])) ||
                !IsContinuationByte(static_cast<unsigned char>(utf8[i + 2])) ||
                !IsContinuationByte(static_cast<unsigned char>(utf8[i + 3]))) {
                out.push_back(kReplacementChar);
                ++i;
                continue;
            }
            const uint32_t cp = ((b0 & 0x07u) << 18) |
                                ((static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu) << 12) |
                                ((static_cast<unsigned char>(utf8[i + 2]) & 0x3Fu) << 6) |
                                (static_cast<unsigned char>(utf8[i + 3]) & 0x3Fu);
            if (cp < 0x10000u || cp > 0x10FFFFu) {
                out.push_back(kReplacementChar);
            } else {
                AppendUtf16(out, cp);
            }
            i += 4;
            continue;
        }

        out.push_back(kReplacementChar);
        ++i;
    }

    return out;
}

std::string Utf16ToUtf8(std::u16string_view utf16) {
    std::string out;
    out.reserve(utf16.size());

    size_t i = 0;
    const size_t n = utf16.size();
    while (i < n) {
        const uint32_t u0 = utf16[i++];
        if (u0 >= 0xD800u && u0 <= 0xDBFFu) {
            if (i < n) {
                const uint32_t u1 = utf16[i];
                if (u1 >= 0xDC00u && u1 <= 0xDFFFu) {
                    ++i;
                    const uint32_t cp = 0x10000u + (((u0 - 0xD800u) << 10) | (u1 - 0xDC00u));
                    AppendUtf8(out, cp);
                    continue;
                }
            }
            AppendUtf8(out, 0xFFFDu);
            continue;
        }
        if (u0 >= 0xDC00u && u0 <= 0xDFFFu) {
            AppendUtf8(out, 0xFFFDu);
            continue;
        }
        AppendUtf8(out, u0);
    }

    return out;
}

bool ContainsJapanese(std::string_view utf8) {
    const std::u16string u16 = Utf8ToUtf16(utf8);
    for (char16_t ch : u16) {
        if ((ch >= 0x3040 && ch <= 0x309F) ||  // Hiragana
            (ch >= 0x30A0 && ch <= 0x30FF && ch != 0x30FB) ||  // Katakana except middle dot
            (ch >= 0x3400 && ch <= 0x4DBF) ||  // CJK Unified Ideographs Extension A
            (ch >= 0x4E00 && ch <= 0x9FFF) ||  // CJK Unified Ideographs
            (ch >= 0xFF66 && ch <= 0xFF9F)) {  // Halfwidth Katakana
            return true;
        }
    }
    return false;
}

uint64_t HashFnv1a64(std::string_view data) {
    uint64_t hash = 14695981039346656037ULL;
    for (unsigned char c : data) {
        hash ^= static_cast<uint64_t>(c);
        hash *= 1099511628211ULL;
    }
    return hash;
}

}  // namespace eris::utf
