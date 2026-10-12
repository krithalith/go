#pragma once
#include "benson_fast.hpp"
#include <vector>

// ============================================================================
// BensonTable: one colour's Benson area (unconditionally alive chains plus the
// regions they enclose) for every stone mask, as a mask (bit m*N + n). Not part
// of the game: it is an optimization for the forward search (adjudication) and
// for the wall bound (bonus).
//
// The area depends only on that colour's stones, so it is tabulated once:
// 2^C entries of 32 bits (128 MB for 5x5), built in parallel on first use if
// compiled with OpenMP.
//
// Use in the game (plain rules): a player whose Benson area alone beats the
// other side (area > komi + rest for black, area + komi > rest for white) wins.
// test_ref_retro_dense.cpp checks that against the full solutions.
// ============================================================================
template <int M, int N>
struct BensonTable {
    static constexpr int C = M * N;
    static_assert(C <= 30, "BensonTable: 32-bit masks");
    using Mask = u32;

    static const std::vector<Mask> &table() {
        static const std::vector<Mask> t = [] {
            std::vector<Mask> t((size_t)1 << C);
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic, 4096)
#endif
            for (long long m = 0; m < (1LL << C); m++) {
                Board<M, N> bd{};
                for (int i = 0; i < C; i++) bd[i / N][i % N] = (m >> i) & 1;
                Board<M, N> r = bensonRegionFast(bd);
                Mask out      = 0;
                for (int i = 0; i < C; i++)
                    if (r[i / N][i % N]) out |= 1u << i;
                t[m] = out;
            }
            return t;
        }();
        return t;
    }
    static Mask area(Mask stones) { return table()[stones]; }

    // +1 black's Benson area alone wins, -1 white's does, 0 neither.
    template <float Komi>
    static int decide(Mask b, Mask w) {
        int bc = __builtin_popcount(area(b)), wc = __builtin_popcount(area(w));
        if (bc > Komi + (C - bc)) return 1;
        if (wc + Komi > (C - wc)) return -1;
        return 0;
    }
};
