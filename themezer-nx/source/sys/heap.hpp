#pragma once

#include <cstddef>
#include <cstdint>

namespace tz::heap
{
// A piece of memory as the kernel describes it (svcQueryMemory): where it ends, and whether it can be written.
struct Piece
{
    uintptr_t end = 0;
    bool usable = false;
};

// The largest part of a range made of usable pieces, and how much of it isn't usable.
struct Clean
{
    uintptr_t start = 0, end = 0;
    size_t lockedPieces = 0, lockedBytes = 0;
    bool known = true; // false: the kernel didn't say, or nothing was usable; the whole range then, as libnx takes it
};

// A homebrew that ran before in the same loader can leave pages of the heap it hands on locked (a thread's stack
// still mapped, transfer memory): malloc writing there faulted (4.0.0's crashes in _malloc_r, memcpy and
// SDL_ResampleAudio, all on fresh heap pages). query(at, piece) fills the piece at `at`, false when it can't say.
// It allocates nothing: it runs before malloc may.
template <class Query>
Clean largestClean(uintptr_t start, uintptr_t end, Query query)
{
    Clean clean{start, start};
    uintptr_t run = start;
    for (uintptr_t at = start; at < end;)
    {
        Piece piece;
        if (!query(at, piece) || piece.end <= at)
            return {start, end, 0, 0, false};
        const uintptr_t to = piece.end < end ? piece.end : end;
        if (!piece.usable)
        {
            ++clean.lockedPieces;
            clean.lockedBytes += to - at;
            run = to;
        }
        else if (to - run > clean.end - clean.start)
        {
            clean.start = run;
            clean.end = to;
        }
        at = to;
    }
    if (clean.end == clean.start && start < end)
        return {start, end, clean.lockedPieces, clean.lockedBytes, false};
    return clean;
}
} // namespace tz::heap
