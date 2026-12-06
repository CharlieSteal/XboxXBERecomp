// committed guest pages for a crash dump. A frame never calls this: the 4 GB
// reservation is mostly untouched, and only the crash path walks it.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>

#include "kernel/memory.h"

struct GuestDumpRange {
    uint64_t base;
    uint32_t size;
};

struct GuestDumpState {
    std::vector<GuestDumpRange> ranges;
    size_t index = 0;
};

inline bool GuestDumpReadable(DWORD protect) {
    if (protect & PAGE_GUARD) return false;
    switch (protect & 0xFF) {
    case PAGE_READONLY:
    case PAGE_READWRITE:
    case PAGE_WRITECOPY:
    case PAGE_EXECUTE_READ:
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY:
        return true;
    default:
        return false;
    }
}

// `query` is VirtualQuery or VirtualQueryEx. The write-combined view at
// 0xF0000000 is the same physical RAM as 0x80000000, so those pages are left out.
template <class Query>
std::vector<GuestDumpRange> GuestCommittedRanges(uint8_t* base, Query&& query) {
    std::vector<GuestDumpRange> ranges;
    if (!base) return ranges;
    const uint64_t skip0 = uint64_t(reinterpret_cast<uintptr_t>(base)) + mem::kWriteCombineBase;
    const uint64_t skip1 = skip0 + mem::kPhysicalSize;
    auto push = [&](uint64_t lo, uint64_t hi) {
        while (lo < hi) {
            uint64_t n = std::min<uint64_t>(hi - lo, 0x40000000ull);
            ranges.push_back({lo, uint32_t(n)});
            lo += n;
        }
    };
    auto add = [&](uint64_t lo, uint64_t hi) {
        if (hi <= lo) return;
        if (hi <= skip0 || lo >= skip1) {
            push(lo, hi);
            return;
        }
        if (lo < skip0) push(lo, skip0);
        if (hi > skip1) push(skip1, hi);
    };

    uint8_t* p = base;
    uint8_t* end = base + (uint64_t(1) << 32);
    while (p < end) {
        MEMORY_BASIC_INFORMATION info{};
        if (!query(p, info)) break;
        auto* region = static_cast<uint8_t*>(info.BaseAddress);
        uint64_t size = info.RegionSize;
        if (!size) break;
        uint8_t* region_end = region + size;
        if (region_end <= p) break;
        uint8_t* lo = region < p ? p : region;
        uint8_t* hi = region_end > end ? end : region_end;
        if (info.State == MEM_COMMIT && GuestDumpReadable(info.Protect))
            add(reinterpret_cast<uint64_t>(lo), reinterpret_cast<uint64_t>(hi));
        p = hi;
    }
    return ranges;
}

inline BOOL CALLBACK GuestDumpCallback(PVOID param, const PMINIDUMP_CALLBACK_INPUT in, PMINIDUMP_CALLBACK_OUTPUT out) {
    if (!in || !out) return FALSE;
    if (in->CallbackType == CancelCallback) {
        out->Cancel = FALSE;
        return TRUE;
    }
    if (in->CallbackType == IncludeVmRegionCallback) {
        out->Continue = TRUE;
        return TRUE;
    }
    if (in->CallbackType != MemoryCallback) return TRUE;
    auto* dump = static_cast<GuestDumpState*>(param);
    if (dump->index >= dump->ranges.size()) return FALSE;
    out->MemoryBase = dump->ranges[dump->index].base;
    out->MemorySize = dump->ranges[dump->index].size;
    dump->index++;
    return TRUE;
}
