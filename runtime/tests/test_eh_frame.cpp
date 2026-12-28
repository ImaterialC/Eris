#include "hook/eh_frame.h"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

using namespace eris::hook;

namespace {

void PushU8(std::vector<uint8_t>& buf, uint8_t v) { buf.push_back(v); }

void PushU32(std::vector<uint8_t>& buf, uint32_t v) {
    uint8_t raw[4]{};
    std::memcpy(raw, &v, sizeof(raw));
    buf.insert(buf.end(), raw, raw + sizeof(raw));
}

void PushI32(std::vector<uint8_t>& buf, int32_t v) {
    uint8_t raw[4]{};
    std::memcpy(raw, &v, sizeof(raw));
    buf.insert(buf.end(), raw, raw + sizeof(raw));
}

void PushU64(std::vector<uint8_t>& buf, uint64_t v) {
    uint8_t raw[8]{};
    std::memcpy(raw, &v, sizeof(raw));
    buf.insert(buf.end(), raw, raw + sizeof(raw));
}

struct SynthImage {
    static constexpr uintptr_t kBaseVa = 0x10000000ULL;
    static constexpr uintptr_t kHdrVa = kBaseVa + 0x1000;
    static constexpr uintptr_t kEhVa = kBaseVa + 0x2000;

    std::vector<uint8_t> eh;
    std::vector<uint8_t> hdr;
    std::vector<std::pair<uintptr_t, uintptr_t>> entries;  // (fn_va, fde_va)

    size_t AddCieZR(uint8_t fde_enc) {
        const size_t off = eh.size();
        std::vector<uint8_t> body;
        PushU32(body, 0);          // cie_id == 0
        PushU8(body, 1);           // version 1
        PushU8(body, 'z');
        PushU8(body, 'R');
        PushU8(body, 0);
        PushU8(body, 1);           // code_alignment_factor (uleb128)
        PushU8(body, 0x7c);        // data_alignment_factor (-4 sleb128)
        PushU8(body, 30);          // return_address_register
        PushU8(body, 1);           // aug_len
        PushU8(body, fde_enc);     // R: FDE pointer encoding
        PushU32(eh, static_cast<uint32_t>(body.size()));
        eh.insert(eh.end(), body.begin(), body.end());
        return off;
    }

    size_t AddCieZPLR(uint8_t fde_enc) {
        const size_t off = eh.size();
        std::vector<uint8_t> body;
        PushU32(body, 0);          // cie_id == 0
        PushU8(body, 3);           // version 3 (uleb128 ret reg)
        PushU8(body, 'z');
        PushU8(body, 'P');
        PushU8(body, 'L');
        PushU8(body, 'R');
        PushU8(body, 0);
        PushU8(body, 1);           // code_alignment_factor
        PushU8(body, 0x7c);        // data_alignment_factor
        PushU8(body, 30);          // return_address_register (uleb128)
        PushU8(body, 7);           // aug_len: 1(P enc) + 4(P val) + 1(L) + 1(R)
        PushU8(body, 0x1b);        // P encoding: pcrel | sdata4
        PushI32(body, 0x1234);     // personality pointer
        PushU8(body, 0x1b);        // L encoding
        PushU8(body, fde_enc);     // R encoding
        PushU32(eh, static_cast<uint32_t>(body.size()));
        eh.insert(eh.end(), body.begin(), body.end());
        return off;
    }

    void AddFde32(size_t cie_off, uintptr_t fn_va, uint32_t pc_range) {
        const size_t fde_off = eh.size();
        const uintptr_t fde_va = kEhVa + fde_off;
        const uint32_t cie_ptr = static_cast<uint32_t>((fde_off + 4) - cie_off);
        std::vector<uint8_t> body;
        PushU32(body, cie_ptr);
        PushI32(body, static_cast<int32_t>(static_cast<int64_t>(fn_va) - static_cast<int64_t>(fde_va + 8)));
        PushU32(body, pc_range);
        PushU8(body, 0);  // empty aug data
        PushU32(eh, static_cast<uint32_t>(body.size()));
        eh.insert(eh.end(), body.begin(), body.end());
        entries.push_back({fn_va, fde_va});
    }

    void AddFde64(size_t cie_off, uintptr_t fn_va, uint64_t pc_range) {
        const size_t fde_off = eh.size();
        const uintptr_t fde_va = kEhVa + fde_off;
        const uint32_t cie_ptr = static_cast<uint32_t>((fde_off + 4) - cie_off);
        std::vector<uint8_t> body;
        PushU32(body, cie_ptr);
        PushU64(body, static_cast<uint64_t>(fn_va - (fde_va + 8)));
        PushU64(body, pc_range);
        PushU8(body, 0);
        PushU32(eh, static_cast<uint32_t>(body.size()));
        eh.insert(eh.end(), body.begin(), body.end());
        entries.push_back({fn_va, fde_va});
    }

    void BuildHeader() {
        hdr.clear();
        PushU8(hdr, 1);     // version
        PushU8(hdr, 0x1b);  // eh_frame_ptr_enc: pcrel | sdata4
        PushU8(hdr, 0x03);  // fde_count_enc: udata4
        PushU8(hdr, 0x3b);  // table_enc: datarel | sdata4
        PushI32(hdr, static_cast<int32_t>(static_cast<int64_t>(kEhVa) - static_cast<int64_t>(kHdrVa + 4)));
        PushU32(hdr, static_cast<uint32_t>(entries.size()));
        for (const auto& [fn_va, fde_va] : entries) {
            PushI32(hdr, static_cast<int32_t>(static_cast<int64_t>(fn_va) - static_cast<int64_t>(kHdrVa)));
            PushI32(hdr, static_cast<int32_t>(static_cast<int64_t>(fde_va) - static_cast<int64_t>(kHdrVa)));
        }
    }

    EhFrameView View(EhFrameSegment& seg) const {
        seg = {eh.data(), kEhVa, eh.size()};
        return {hdr.data(), hdr.size(), kHdrVa, &seg, 1};
    }
};

void TestValidAndShortFunctions() {
    SynthImage img;
    const size_t cie32 = img.AddCieZR(0x1b);    // pcrel | sdata4 (matches libil2cpp.so)
    const size_t ciePLR = img.AddCieZPLR(0x1b); // personality + LSDA + R
    const size_t cie64 = img.AddCieZR(0x1c);    // pcrel | sdata8

    // Reproduce the 3 short functions in Priconne JP v330 libil2cpp.so + neighbors.
    constexpr uintptr_t kOnPlayEnd = SynthImage::kBaseVa + 0x48a6c4c;
    constexpr uintptr_t kTutVoExec = SynthImage::kBaseVa + 0x48a6c54;
    constexpr uintptr_t kPreinExists = SynthImage::kBaseVa + 0x6f18090;
    constexpr uintptr_t kAssetCrypt = SynthImage::kBaseVa + 0x6f18098;
    constexpr uintptr_t kLoadFile1 = SynthImage::kBaseVa + 0x94dcf80;
    constexpr uintptr_t kOverlapFn = SynthImage::kBaseVa + 0x9500000;
    constexpr uintptr_t kOverlapNext = SynthImage::kBaseVa + 0x9500008;
    constexpr uintptr_t kWideFn = SynthImage::kBaseVa + 0x9600000;

    img.AddFde32(cie32, kOnPlayEnd, 0x08);
    img.AddFde32(cie32, kTutVoExec, 0x174);
    img.AddFde32(ciePLR, kPreinExists, 0x08);
    img.AddFde32(ciePLR, kAssetCrypt, 0x10);
    img.AddFde32(cie32, kLoadFile1, 0x0c);
    img.AddFde32(cie32, kOverlapFn, 0x40);  // Deliberately larger than next FDE distance (8)
    img.AddFde32(cie32, kOverlapNext, 0x20);
    img.AddFde64(cie64, kWideFn, 0x30);
    img.BuildHeader();

    EhFrameSegment seg{};
    const auto view = img.View(seg);
    size_t span = 999;

    // 8-byte StoryCommandVo.OnPlayEnd -> rejected for 16-byte ARM64 hook.
    assert(LookupFunctionSpan(view, kOnPlayEnd, span) && span == 8);
    assert(!IsInlineHookSpanSafe(span, 16));

    // Adjacent 0x174-byte StoryCommandVo.TutorialExecCommand -> safe.
    assert(LookupFunctionSpan(view, kTutVoExec, span) && span == 0x174);
    assert(IsInlineHookSpanSafe(span, 16));

    // 8-byte PreinAssetFileExists (CIE with zPLR) -> rejected.
    assert(LookupFunctionSpan(view, kPreinExists, span) && span == 8);
    assert(!IsInlineHookSpanSafe(span, 16));

    // Exact 16-byte AssetNameToCryptAtRelease -> safe for 16-byte hook.
    assert(LookupFunctionSpan(view, kAssetCrypt, span) && span == 16);
    assert(IsInlineHookSpanSafe(span, 16));
    // Mid-function offset +4 -> only 12 bytes remain -> rejected for 16-byte hook.
    assert(LookupFunctionSpan(view, kAssetCrypt + 4, span) && span == 12);
    assert(!IsInlineHookSpanSafe(span, 16));

    // 12-byte LoadFromFile/1 -> rejected under 16-byte worst-case ARM64 guard.
    assert(LookupFunctionSpan(view, kLoadFile1, span) && span == 12);
    assert(!IsInlineHookSpanSafe(span, 16));

    // Overlapping pc_range is clamped to next_start - address (8 bytes).
    assert(LookupFunctionSpan(view, kOverlapFn, span) && span == 8);
    assert(!IsInlineHookSpanSafe(span, 16));

    // 64-bit FDE encoding.
    assert(LookupFunctionSpan(view, kWideFn, span) && span == 0x30);
    assert(IsInlineHookSpanSafe(span, 16));

    // Out-of-range queries: before first FDE and in padding gap after an FDE.
    assert(!LookupFunctionSpan(view, kOnPlayEnd - 4, span) && span == 0);
    assert(!LookupFunctionSpan(view, kTutVoExec + 0x174, span) && span == 0);
    assert(!LookupFunctionSpan(view, kWideFn + 0x30, span) && span == 0);

    // Unknown span (0) permits fallback hooking when no EH frame is available.
    assert(IsInlineHookSpanSafe(0, 16));
}

void TestMalformedInputs() {
    size_t span = 42;
    assert(!LookupFunctionSpan({}, 0x1000, span) && span == 0);

    // Wrong version byte.
    uint8_t bad_ver[16]{2, 0x1b, 0x03, 0x3b, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0};
    assert(!LookupFunctionSpan({bad_ver, sizeof(bad_ver), 0x1000, nullptr, 0}, 0x1000, span) && span == 0);

    // Declared fde_count exceeds buffer size.
    uint8_t truncated[20]{1, 0x1b, 0x03, 0x3b, 0, 0, 0, 0, 10, 0, 0, 0};
    assert(!LookupFunctionSpan({truncated, sizeof(truncated), 0x1000, nullptr, 0}, 0x1000, span) && span == 0);

    // FDE points outside mapped segments.
    SynthImage img;
    const size_t cie = img.AddCieZR(0x1b);
    img.AddFde32(cie, SynthImage::kBaseVa + 0x5000, 0x20);
    img.BuildHeader();
    EhFrameSegment empty_seg{img.eh.data(), SynthImage::kEhVa + 0x10000, img.eh.size()};
    assert(!LookupFunctionSpan({img.hdr.data(), img.hdr.size(), SynthImage::kHdrVa, &empty_seg, 1},
                               SynthImage::kBaseVa + 0x5000, span) && span == 0);
}

}  // namespace

int main() {
    TestValidAndShortFunctions();
    TestMalformedInputs();
    return 0;
}
