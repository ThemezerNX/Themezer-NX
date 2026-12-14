// make -C desktop test: the heap is the largest part of the loader's that can be written (heap::largestClean).

#include "sys/heap.hpp"

#include <cassert>
#include <cstdio>
#include <vector>

namespace
{
using tz::heap::Piece;

// pieces as the kernel would describe them: each ends where the next starts
auto kernel(const std::vector<Piece>& pieces)
{
    return [pieces](uintptr_t at, Piece& piece) {
        for (const Piece& candidate : pieces)
        {
            if (at < candidate.end)
            {
                piece = candidate;
                return true;
            }
        }
        return false;
    };
}
} // namespace

int main()
{
    // nothing locked: all of it, as libnx would
    auto clean = tz::heap::largestClean(0x1000, 0x9000, kernel({{0x10000, true}}));
    assert(clean.known && clean.start == 0x1000 && clean.end == 0x9000 && clean.lockedPieces == 0);

    // a stack left mapped low and transfer memory high: the large middle, and what was left out
    clean = tz::heap::largestClean(0x1000, 0x20000,
                                   kernel({{0x2000, true}, {0x3000, false}, {0x18000, true}, {0x19000, false},
                                           {0x30000, true}}));
    assert(clean.known && clean.start == 0x3000 && clean.end == 0x18000);
    assert(clean.lockedPieces == 2 && clean.lockedBytes == 0x2000);

    // two usable pieces side by side are one part
    clean = tz::heap::largestClean(0, 0x8000, kernel({{0x1000, false}, {0x4000, true}, {0x8000, true}}));
    assert(clean.start == 0x1000 && clean.end == 0x8000 && clean.lockedPieces == 1);

    // the kernel not saying, or nothing usable: the whole range, marked unknown
    clean = tz::heap::largestClean(0x1000, 0x9000, kernel({{0x4000, true}}));
    assert(!clean.known && clean.start == 0x1000 && clean.end == 0x9000);
    clean = tz::heap::largestClean(0x1000, 0x9000, kernel({{0x10000, false}}));
    assert(!clean.known && clean.start == 0x1000 && clean.end == 0x9000 && clean.lockedPieces == 1);

    // a piece that doesn't move forward stops the walk instead of looping
    clean = tz::heap::largestClean(0x1000, 0x9000, [](uintptr_t, Piece& piece) {
        piece = {0x1000, true};
        return true;
    });
    assert(!clean.known);

    std::puts("heap_test: ok");
    return 0;
}
