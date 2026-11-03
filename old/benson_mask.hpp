#pragma once
#include "core.hpp"
#include <bit>

// ============================================================================
// BensonMask: one colour's Benson area (unconditionally alive chains plus the
// regions they enclose) on bitmasks (bit m*N + n). Only that colour's stones
// matter; every other point counts as empty. Same result as
// bensonRegionFast() (benson_fast.hpp); test_benson_incremental.cpp checks it.
//
//   area(S)              the area of stone set S (with an early exit when
//                        fewer than two regions could be vital at all).
//   decide<Komi>(Ab, Aw) +1 if black's area Ab alone beats the rest, -1 if
//                        white's area Aw does, 0 neither.
//
// Within a move the area of the side that did not move never changes: its
// stones only lose chains that are not alive (captures, the forward search's
// Benson cleanup), and removing such a chain changes nothing -- its points
// cannot be next to any other chain of that colour, so the region they join
// can never be vital. test_benson_mask.cpp and the forward search's checks
// cover this.
// ============================================================================
template <int M, int N>
struct BensonMask {
    static constexpr int C = M * N;
    static_assert(C <= 64, "BensonMask: 64-bit masks");
    using Mask = u64;
    static constexpr Mask FULL = C == 64 ? ~0ULL : ((1ULL << C) - 1);
    static constexpr Mask colMask(int col) {
        Mask m = 0;
        for (int r = 0; r < M; r++) m |= 1ULL << (r * N + col);
        return m;
    }
    static constexpr Mask NOT_LEFT = FULL & ~colMask(0), NOT_RIGHT = FULL & ~colMask(N - 1);

    static Mask nbr(Mask s) { return ((s << N) | (s >> N) | ((s & NOT_RIGHT) << 1) | ((s & NOT_LEFT) >> 1)) & FULL; }
    static Mask fill(Mask set, Mask seed) {
        Mask a = set & seed, prev = 0;
        while (a != prev) { prev = a; a |= set & nbr(a); }
        return a;
    }

    static Mask area(Mask S) {
        // Early exit: a vital region has every point next to a stone, and an alive chain needs two of
        // them. Discard every region with a point next to no stone; fewer than two left -> no life.
        {
            const Mask E = FULL & ~S, cand = E & ~fill(E, E & ~nbr(S));
            if (!cand || !(cand & ~fill(cand, cand & -cand))) return 0;
        }
        Mask chain[C], region[C];
        int nc = 0, nr = 0;
        for (Mask rest = S; rest; rest &= ~chain[nc++]) chain[nc] = fill(S, rest & -rest);
        const Mask E = FULL & ~S;
        for (Mask rest = E; rest; rest &= ~region[nr++]) region[nr] = fill(E, rest & -rest);
        if (nc == 0) return 0;
        // Per region: the chains it touches and the chains it is vital to (all its points next to the chain).
        u64 touches[C], vital[C]; // bit c: chain c
        for (int r = 0; r < nr; r++) {
            touches[r] = vital[r] = 0;
            for (int c = 0; c < nc; c++) {
                Mask nb = nbr(chain[c]);
                if (nb & region[r]) touches[r] |= 1ULL << c;
                if ((region[r] & ~nb) == 0) vital[r] |= 1ULL << c;
            }
        }
        u64 alive = nc == 64 ? ~0ULL : (1ULL << nc) - 1;
        for (bool changed = true; changed;) {
            changed = false;
            int count[C] = {};
            for (int r = 0; r < nr; r++) {
                if (touches[r] & ~alive) continue; // borders a chain that is not alive
                for (u64 v = vital[r] & alive; v; v &= v - 1) count[std::countr_zero(v)]++;
            }
            for (int c = 0; c < nc; c++)
                if ((alive >> c & 1) && count[c] < 2) alive &= ~(1ULL << c), changed = true;
        }
        Mask out = 0;
        for (int c = 0; c < nc; c++)
            if (alive >> c & 1) out |= chain[c];
        for (int r = 0; r < nr; r++)
            if ((vital[r] & alive) && !(touches[r] & ~alive)) out |= region[r];
        return out;
    }

    template <float Komi>
    static int decide(Mask areaB, Mask areaW) {
        int bc = std::popcount(areaB), wc = std::popcount(areaW);
        if (bc > Komi + (C - bc)) return 1;
        if (wc + Komi > (C - wc)) return -1;
        return 0;
    }
};
