#include "modules/mod_monster_detail.h"
#include "core/utf.h"

#include <algorithm>
#include <cmath>

namespace eris::modules::monster {
std::string NormalizeSymbol(std::string_view value) {
    auto s = utf::Utf8ToUtf16(value);
    auto first = s.find_first_not_of(u" \u3000");
    if (first == s.npos) return {};
    s = s.substr(first, s.find_last_not_of(u" \u3000") - first + 1);
    if (s.size() > 8 || s.find_first_of(u"[]<>") != s.npos) return {};
    for (auto c : s)
        if (c <= 32 || (c >= 127 && c <= 160) || (c >= 0x2000 && c <= 0x200f) ||
            (c >= 0x2028 && c <= 0x202f) || (c >= 0x205f && c <= 0x206f) ||
            (c >= 0xd800 && c <= 0xdfff) || c == 0x3000 || c == 0xfeff || c == 0xfffd)
            return {};
    return utf::Utf16ToUtf8(s);
}

std::u16string SelectMarker(std::u16string_view requested, const Coverage& covers) {
    for (auto s : {requested, std::u16string_view(u"►"), std::u16string_view(u">")})
        if (!s.empty() && std::all_of(s.begin(), s.end(), covers)) return std::u16string(s);
    return {};
}

Layout Fit(int viewport, int requested, int size, float spacingY) {
    int limit = std::clamp(viewport - 28, 0, 540);
    return {requested > 0 ? std::clamp(requested, std::min(536, limit), limit) : limit,
            std::max(24, size + 1 + static_cast<int>(std::ceil(spacingY)))};
}

std::vector<Row> Wrap(std::u16string_view source, bool shadow, std::u16string_view marker,
                      int width, const Measure& measure, char16_t arrow, bool strict) {
    std::vector<Row> rows;
    if (source.empty() || marker.empty() || width <= 0) return {};
    bool synthetic = shadow && source.front() == u'・';
    if (synthetic) source.remove_prefix(1);
    for (;;) {
        auto end = source.find(u'\n');
        auto line = source.substr(0, end);
        if (!line.empty() && line.back() == u'\r') line.remove_suffix(1);
        auto trim = [&] { while (!line.empty() && line.front() == u' ') line.remove_prefix(1); };
        trim();
        std::u16string prefix;
        if (!line.empty() && (line.front() == u'►' || line.front() == u'・')) {
            prefix = line.front() == u'►' ? arrow : line.front();
            line.remove_prefix(1);
        } else if (synthetic) {
            prefix = marker;
        }
        synthetic = false;
        trim();
        if (!prefix.empty() && !line.empty()) prefix += u' ';
        int indent = 0;
        for (auto c : prefix) {
            int advance = measure(c);
            if (advance <= 0) return {};
            indent += advance;
        }
        if (indent >= width) return {};
        // The controller can reposition recycled plates. Keep the hanging indent
        // in the text and budget the actual padding at this font's space advance.
        std::u16string padding;
        int padded = 0;
        if (indent && !line.empty()) {
            const int space = measure(u' ');
            if (space <= 0) return {};
            const int count = std::max(1, (indent + (space - 1) / 2) / space);
            padding.assign(count, u' ');
            padded = count * space;
        }
        bool first = true;
        do {
            int used = first ? indent : padded;
            size_t pos = 0, split = 0;
            bool heading = false;
            for (; pos < line.size(); ++pos) {
                auto c = line[pos] == u'►' ? arrow : line[pos];
                if (c == u'[') heading = true;
                if (c == u']') heading = false;
                if (!heading && c == u' ') split = pos;
                int advance = measure(c);
                if (advance <= 0) return {};
                if (used + advance > width) break;
                used += advance;
                if (!heading && c == u'-') split = pos + 1;
            }
            if (strict && pos < line.size() && !split) return {};
            if (pos < line.size() && split) pos = split;
            if (!pos && !line.empty()) return {};
            auto chunk = line.substr(0, pos);
            while (!chunk.empty() && chunk.back() == u' ') chunk.remove_suffix(1);
            rows.push_back({(first ? prefix : padding) + std::u16string(chunk)});
            if (arrow != u'►') std::replace(rows.back().text.begin(), rows.back().text.end(), u'►', arrow);
            first = false;
            line.remove_prefix(pos);
            trim();
        } while (!line.empty());
        if (end == source.npos) break;
        source.remove_prefix(end + 1);
    }
    return rows;
}
}  // namespace eris::modules::monster
