#pragma once

#include <cstddef>
#include <cstdint>

namespace eris::hook {

struct EhFrameSegment {
    const uint8_t* data = nullptr;
    uintptr_t vaddr = 0;
    size_t size = 0;
};

struct EhFrameView {
    const uint8_t* hdr = nullptr;
    size_t hdr_size = 0;
    uintptr_t hdr_vaddr = 0;
    const EhFrameSegment* segments = nullptr;
    size_t segment_count = 0;
};

// Queries a loaded module's PT_GNU_EH_FRAME (.eh_frame_hdr + .eh_frame) table
// for the remaining byte span of the function containing `address`.
// Returns true and writes `out_span` (> 0) when `address` falls inside a valid
// FDE; returns false when the table is missing, malformed, or does not cover
// `address`.
bool LookupFunctionSpan(const EhFrameView& view, uintptr_t address, size_t& out_span);

// Returns true when an inline detour of `min_bytes` is safe to install given
// a queried `span` (0 means unknown / no EH frame metadata available).
constexpr bool IsInlineHookSpanSafe(size_t span, size_t min_bytes) {
    return span == 0 || span >= min_bytes;
}

}  // namespace eris::hook
