#include "hook/eh_frame.h"

#include <algorithm>
#include <cstring>

namespace eris::hook {
namespace {

constexpr uint8_t kPeOmit = 0xff;
constexpr uint8_t kPeIndirect = 0x80;
constexpr uint8_t kPeFormatMask = 0x0f;
constexpr uint8_t kPeAppMask = 0x70;

constexpr uint8_t kPeAbsptr = 0x00;
constexpr uint8_t kPeUleb128 = 0x01;
constexpr uint8_t kPeUdata2 = 0x02;
constexpr uint8_t kPeUdata4 = 0x03;
constexpr uint8_t kPeUdata8 = 0x04;
constexpr uint8_t kPeSleb128 = 0x09;
constexpr uint8_t kPeSdata2 = 0x0a;
constexpr uint8_t kPeSdata4 = 0x0b;
constexpr uint8_t kPeSdata8 = 0x0c;

constexpr uint8_t kPeDatarel = 0x30;

bool ReadFromSegments(const EhFrameView& view, uintptr_t va, void* dst, size_t len) {
    if (!view.segments || len == 0) return false;
    for (size_t i = 0; i < view.segment_count; ++i) {
        const auto& seg = view.segments[i];
        if (!seg.data || seg.size == 0) continue;
        if (va >= seg.vaddr && va - seg.vaddr <= seg.size &&
            len <= seg.size - (va - seg.vaddr)) {
            std::memcpy(dst, seg.data + (va - seg.vaddr), len);
            return true;
        }
    }
    return false;
}

bool ReadUleb128(const uint8_t* data, size_t size, size_t& cursor, uint64_t& out) {
    uint64_t result = 0;
    unsigned shift = 0;
    while (cursor < size) {
        const uint8_t byte = data[cursor++];
        if (shift >= 64 || (shift == 63 && (byte & 0x7f) > 1)) return false;
        result |= static_cast<uint64_t>(byte & 0x7f) << shift;
        if ((byte & 0x80) == 0) {
            out = result;
            return true;
        }
        shift += 7;
    }
    return false;
}

bool SkipSleb128(const uint8_t* data, size_t size, size_t& cursor) {
    unsigned shift = 0;
    while (cursor < size) {
        const uint8_t byte = data[cursor++];
        if ((byte & 0x80) == 0) return true;
        shift += 7;
        if (shift >= 64) return false;
    }
    return false;
}

size_t FixedEncodingWidth(uint8_t enc) {
    switch (enc & kPeFormatMask) {
        case kPeAbsptr: return sizeof(uintptr_t);
        case kPeUdata2:
        case kPeSdata2: return 2;
        case kPeUdata4:
        case kPeSdata4: return 4;
        case kPeUdata8:
        case kPeSdata8: return 8;
        default: return 0;
    }
}

bool SkipEncodedValue(const uint8_t* data, size_t size, size_t& cursor, uint8_t enc) {
    if (enc == kPeOmit) return true;
    const uint8_t fmt = enc & kPeFormatMask;
    if (fmt == kPeUleb128) {
        uint64_t ignored = 0;
        return ReadUleb128(data, size, cursor, ignored);
    }
    if (fmt == kPeSleb128) return SkipSleb128(data, size, cursor);
    const size_t width = FixedEncodingWidth(enc);
    if (width == 0 || width > size - cursor) return false;
    cursor += width;
    return true;
}

bool ReadUnsignedEncoded(const uint8_t* data, size_t size, size_t& cursor,
                         uint8_t enc, uint64_t& out) {
    if (enc == kPeOmit || (enc & kPeIndirect) != 0 || (enc & kPeAppMask) != 0) return false;
    switch (enc & kPeFormatMask) {
        case kPeUleb128:
            return ReadUleb128(data, size, cursor, out);
        case kPeUdata2: {
            if (2 > size - cursor) return false;
            uint16_t v = 0;
            std::memcpy(&v, data + cursor, sizeof(v));
            cursor += sizeof(v);
            out = v;
            return true;
        }
        case kPeUdata4: {
            if (4 > size - cursor) return false;
            uint32_t v = 0;
            std::memcpy(&v, data + cursor, sizeof(v));
            cursor += sizeof(v);
            out = v;
            return true;
        }
        case kPeSdata4: {
            if (4 > size - cursor) return false;
            int32_t v = 0;
            std::memcpy(&v, data + cursor, sizeof(v));
            cursor += sizeof(v);
            if (v < 0) return false;
            out = static_cast<uint64_t>(v);
            return true;
        }
        case kPeUdata8: {
            if (8 > size - cursor) return false;
            uint64_t v = 0;
            std::memcpy(&v, data + cursor, sizeof(v));
            cursor += sizeof(v);
            out = v;
            return true;
        }
        case kPeAbsptr: {
            if (sizeof(uintptr_t) > size - cursor) return false;
            uintptr_t v = 0;
            std::memcpy(&v, data + cursor, sizeof(v));
            cursor += sizeof(v);
            out = static_cast<uint64_t>(v);
            return true;
        }
        default:
            return false;
    }
}

bool AddRel(uintptr_t base, uint8_t table_enc, const uint8_t* src, uintptr_t& out) {
    if ((table_enc & kPeFormatMask) == kPeSdata4) {
        int32_t rel = 0;
        std::memcpy(&rel, src, sizeof(rel));
        if (rel < 0) {
            const uint64_t mag = static_cast<uint64_t>(-static_cast<int64_t>(rel));
            if (mag > base) return false;
            out = static_cast<uintptr_t>(base - mag);
        } else {
            const uint64_t add = static_cast<uint64_t>(rel);
            if (add > UINTPTR_MAX - base) return false;
            out = static_cast<uintptr_t>(base + add);
        }
        return true;
    }
    if ((table_enc & kPeFormatMask) == kPeUdata4) {
        uint32_t rel = 0;
        std::memcpy(&rel, src, sizeof(rel));
        if (rel > UINTPTR_MAX - base) return false;
        out = static_cast<uintptr_t>(base + rel);
        return true;
    }
    return false;
}

bool ParseCieFdeEncoding(const EhFrameView& view, uintptr_t cie_va, uint8_t& fde_enc) {
    uint32_t header[2]{};
    if (!ReadFromSegments(view, cie_va, header, sizeof(header))) return false;
    const uint32_t cie_len = header[0];
    const uint32_t cie_id = header[1];
    if (cie_len < 8 || cie_len == 0xffffffffu || cie_id != 0) return false;

    const size_t body_len = static_cast<size_t>(cie_len) - 4;
    if (body_len == 0 || body_len > 256) return false;

    uint8_t body[256]{};
    if (!ReadFromSegments(view, cie_va + 8, body, body_len)) return false;

    size_t cursor = 0;
    const uint8_t version = body[cursor++];
    if (version != 1 && version != 3 && version != 4) return false;

    const size_t aug_start = cursor;
    while (cursor < body_len && body[cursor] != 0) ++cursor;
    if (cursor >= body_len) return false;
    const size_t aug_end = cursor;
    ++cursor;  // skip NUL

    fde_enc = kPeAbsptr;
    if (aug_start == aug_end || body[aug_start] != 'z') return true;

    if (version == 4) {
        if (2 > body_len - cursor) return false;
        cursor += 2;  // address_size + segment_selector_size
    }

    uint64_t ignored = 0;
    if (!ReadUleb128(body, body_len, cursor, ignored)) return false;  // code_alignment_factor
    if (!SkipSleb128(body, body_len, cursor)) return false;           // data_alignment_factor
    if (version == 1) {
        if (cursor >= body_len) return false;
        ++cursor;
    } else {
        if (!ReadUleb128(body, body_len, cursor, ignored)) return false;
    }

    uint64_t aug_data_len = 0;
    if (!ReadUleb128(body, body_len, cursor, aug_data_len)) return false;
    if (aug_data_len > body_len - cursor) return false;
    const size_t aug_data_end = cursor + static_cast<size_t>(aug_data_len);

    for (size_t i = aug_start + 1; i < aug_end; ++i) {
        const char ch = static_cast<char>(body[i]);
        if (ch == 'R') {
            if (cursor >= aug_data_end) return false;
            fde_enc = body[cursor++];
            return true;
        }
        if (ch == 'L') {
            if (cursor >= aug_data_end) return false;
            ++cursor;
        } else if (ch == 'P') {
            if (cursor >= aug_data_end) return false;
            const uint8_t pers_enc = body[cursor++];
            if (!SkipEncodedValue(body, aug_data_end, cursor, pers_enc)) return false;
        } else if (ch == 'S') {
            // Signal frame marker has no augmentation payload.
        } else {
            return false;
        }
    }
    return true;
}

}  // namespace

bool LookupFunctionSpan(const EhFrameView& view, uintptr_t address, size_t& out_span) {
    out_span = 0;
    if (!view.hdr || view.hdr_size < 12 || view.hdr[0] != 1) return false;

    const uint8_t eh_ptr_enc = view.hdr[1];
    const uint8_t fde_cnt_enc = view.hdr[2];
    const uint8_t table_enc = view.hdr[3];
    if ((table_enc & kPeIndirect) != 0 || (table_enc & kPeAppMask) != kPeDatarel) return false;
    const uint8_t table_fmt = table_enc & kPeFormatMask;
    if (table_fmt != kPeSdata4 && table_fmt != kPeUdata4) return false;

    size_t cursor = 4;
    if (!SkipEncodedValue(view.hdr, view.hdr_size, cursor, eh_ptr_enc)) return false;
    uint64_t fde_count = 0;
    if (!ReadUnsignedEncoded(view.hdr, view.hdr_size, cursor, fde_cnt_enc, fde_count)) return false;
    if (fde_count == 0 || fde_count > (view.hdr_size - cursor) / 8) return false;

    const size_t table_off = cursor;
    size_t lo = 0;
    size_t hi = static_cast<size_t>(fde_count);
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        uintptr_t fn_va = 0;
        if (!AddRel(view.hdr_vaddr, table_enc, view.hdr + table_off + mid * 8, fn_va)) return false;
        if (fn_va <= address) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo == 0) return false;

    const size_t idx = lo - 1;
    uintptr_t fn_start = 0;
    uintptr_t fde_va = 0;
    if (!AddRel(view.hdr_vaddr, table_enc, view.hdr + table_off + idx * 8, fn_start)) return false;
    if (!AddRel(view.hdr_vaddr, table_enc, view.hdr + table_off + idx * 8 + 4, fde_va)) return false;

    uint32_t fde_hdr[2]{};
    if (!ReadFromSegments(view, fde_va, fde_hdr, sizeof(fde_hdr))) return false;
    const uint32_t fde_len = fde_hdr[0];
    const uint32_t cie_ptr = fde_hdr[1];
    if (fde_len < 8 || fde_len == 0xffffffffu || cie_ptr == 0) return false;
    if (fde_va > UINTPTR_MAX - 4 || cie_ptr > fde_va + 4) return false;
    const uintptr_t cie_va = (fde_va + 4) - cie_ptr;

    uint8_t fde_enc = kPeAbsptr;
    if (!ParseCieFdeEncoding(view, cie_va, fde_enc)) return false;
    const size_t range_width = FixedEncodingWidth(fde_enc);
    if (range_width == 0 || 8 + range_width * 2 > static_cast<size_t>(fde_len) + 4) return false;

    uint64_t pc_range = 0;
    uint8_t raw_range[8]{};
    if (!ReadFromSegments(view, fde_va + 8 + range_width, raw_range, range_width)) return false;
    if (range_width == 2) {
        uint16_t v = 0;
        std::memcpy(&v, raw_range, sizeof(v));
        pc_range = v;
    } else if (range_width == 4) {
        uint32_t v = 0;
        std::memcpy(&v, raw_range, sizeof(v));
        pc_range = v;
    } else if (range_width == 8) {
        std::memcpy(&pc_range, raw_range, sizeof(pc_range));
    } else {
        return false;
    }

    if (pc_range == 0 || address < fn_start) return false;
    const uint64_t offset = static_cast<uint64_t>(address - fn_start);
    if (offset >= pc_range) return false;

    uint64_t remaining = pc_range - offset;
    if (idx + 1 < static_cast<size_t>(fde_count)) {
        uintptr_t next_start = 0;
        if (AddRel(view.hdr_vaddr, table_enc, view.hdr + table_off + (idx + 1) * 8, next_start) &&
            next_start > address) {
            remaining = std::min<uint64_t>(remaining, static_cast<uint64_t>(next_start - address));
        }
    }
    if (remaining == 0) return false;

    out_span = static_cast<size_t>(remaining);
    return true;
}

}  // namespace eris::hook
