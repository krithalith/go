#pragma once
#include "core.hpp"
#include <cstdint>
#include <array>

// ============================================================================
// A faster (but equivalent) implementation of the same strict Benson
// algorithm as bensonRegionClassical(), for small boards (up to 64 chains,
// which in practice means up to roughly 64 cells -- comfortably covers
// anything this enumeration is used for).
//
// Differences from the classical implementation, all aimed at cutting
// constant-factor overhead rather than changing the algorithm:
//   - No heap allocation anywhere: chain/region labels and flood-fill stacks
//     are fixed-size std::array<_, M*N>, sized at compile time.
//   - Chain/region ADJACENCY (which chains a region touches, and which of
//     those it's vital to) is computed once per region, not recomputed on
//     every fixed-point iteration.
//   - "Vitality" and "borders" per region are stored as uint64_t bitmasks
//     over chain ids, so the iterative removal step (the only part that
//     actually repeats) is just a handful of bitwise ops per region per
//     round, instead of re-walking each region's neighbours from scratch.
// ============================================================================

template <int M, int N>
Board<M, N> bensonRegionFast(const Board<M, N> &b) {
    constexpr int CELLS = M * N;
    static_assert(CELLS <= 64, "bensonRegionFast uses uint64_t chain bitmasks; board too large");

    auto idx = [](int r, int c) { return r * N + c; };

    std::array<int8_t, CELLS> chainId; chainId.fill(-1);
    std::array<int8_t, CELLS> regionId; regionId.fill(-1);
    std::array<int, CELLS> stack; // reused manual DFS stack, no heap allocation

    int numChains = 0;
    for (int r = 0; r < M; r++) {
        for (int c = 0; c < N; c++) {
            if (b[{r, c}] != 1 || chainId[idx(r, c)] != -1) continue;
            int sp = 0;
            stack[sp++] = idx(r, c);
            chainId[idx(r, c)] = (int8_t)numChains;
            while (sp) {
                int cur = stack[--sp];
                int cr = cur / N, cc = cur % N;
                if (cr + 1 < M && b[{cr + 1, cc}] == 1 && chainId[idx(cr + 1, cc)] == -1) { chainId[idx(cr + 1, cc)] = (int8_t)numChains; stack[sp++] = idx(cr + 1, cc); }
                if (cr - 1 >= 0 && b[{cr - 1, cc}] == 1 && chainId[idx(cr - 1, cc)] == -1) { chainId[idx(cr - 1, cc)] = (int8_t)numChains; stack[sp++] = idx(cr - 1, cc); }
                if (cc + 1 < N && b[{cr, cc + 1}] == 1 && chainId[idx(cr, cc + 1)] == -1) { chainId[idx(cr, cc + 1)] = (int8_t)numChains; stack[sp++] = idx(cr, cc + 1); }
                if (cc - 1 >= 0 && b[{cr, cc - 1}] == 1 && chainId[idx(cr, cc - 1)] == -1) { chainId[idx(cr, cc - 1)] = (int8_t)numChains; stack[sp++] = idx(cr, cc - 1); }
            }
            numChains++;
        }
    }

    int numRegions = 0;
    for (int r = 0; r < M; r++) {
        for (int c = 0; c < N; c++) {
            if (b[{r, c}] != 0 || regionId[idx(r, c)] != -1) continue;
            int sp = 0;
            stack[sp++] = idx(r, c);
            regionId[idx(r, c)] = (int8_t)numRegions;
            while (sp) {
                int cur = stack[--sp];
                int cr = cur / N, cc = cur % N;
                if (cr + 1 < M && b[{cr + 1, cc}] == 0 && regionId[idx(cr + 1, cc)] == -1) { regionId[idx(cr + 1, cc)] = (int8_t)numRegions; stack[sp++] = idx(cr + 1, cc); }
                if (cr - 1 >= 0 && b[{cr - 1, cc}] == 0 && regionId[idx(cr - 1, cc)] == -1) { regionId[idx(cr - 1, cc)] = (int8_t)numRegions; stack[sp++] = idx(cr - 1, cc); }
                if (cc + 1 < N && b[{cr, cc + 1}] == 0 && regionId[idx(cr, cc + 1)] == -1) { regionId[idx(cr, cc + 1)] = (int8_t)numRegions; stack[sp++] = idx(cr, cc + 1); }
                if (cc - 1 >= 0 && b[{cr, cc - 1}] == 0 && regionId[idx(cr, cc - 1)] == -1) { regionId[idx(cr, cc - 1)] = (int8_t)numRegions; stack[sp++] = idx(cr, cc - 1); }
            }
            numRegions++;
        }
    }

    // Per region: which chains it's vital to (every point touches that chain), and which
    // chains it touches at all (needed to detect "borders a dead chain" later). Computed
    // once, directly from the static board -- these facts never change across the fixed-
    // point iterations below, only which chains are still considered alive does.
    std::array<uint64_t, CELLS> vitalMask{}, touchesMask{};
    std::array<int, CELLS> touchCount{};

    for (int rid = 0; rid < numRegions; rid++) {
        int size = 0;
        for (int i = 0; i < numChains; i++) touchCount[i] = 0;
        for (int r = 0; r < M; r++) {
            for (int c = 0; c < N; c++) {
                if (regionId[idx(r, c)] != rid) continue;
                size++;
                int local[4], localCount = 0;
                auto addNeighbor = [&](int rr, int cc) {
                    if (b[{rr, cc}] != 1) return;
                    int cid = chainId[idx(rr, cc)];
                    for (int k = 0; k < localCount; k++) if (local[k] == cid) return;
                    local[localCount++] = cid;
                };
                if (r + 1 < M) addNeighbor(r + 1, c);
                if (r - 1 >= 0) addNeighbor(r - 1, c);
                if (c + 1 < N) addNeighbor(r, c + 1);
                if (c - 1 >= 0) addNeighbor(r, c - 1);
                for (int k = 0; k < localCount; k++) {
                    touchCount[local[k]]++;
                    touchesMask[rid] |= (1ULL << local[k]);
                }
            }
        }
        for (int cid = 0; cid < numChains; cid++)
            if (touchCount[cid] == size) vitalMask[rid] |= (1ULL << cid);
    }

    // Iterative removal, now just bitwise arithmetic: a region counts toward chain cid's
    // vital-region tally iff it's vital to cid AND doesn't border any currently-dead chain.
    uint64_t aliveMask = (numChains == 0) ? 0ULL : ((numChains >= 64) ? ~0ULL : ((1ULL << numChains) - 1));
    bool changed = true;
    while (changed) {
        changed = false;
        std::array<int, CELLS> vitalCount{};
        for (int rid = 0; rid < numRegions; rid++) {
            if ((touchesMask[rid] & ~aliveMask) != 0) continue; // borders a dead chain
            uint64_t v = vitalMask[rid] & aliveMask;
            while (v) {
                int cid = __builtin_ctzll(v);
                vitalCount[cid]++;
                v &= v - 1;
            }
        }
        for (int cid = 0; cid < numChains; cid++) {
            if ((aliveMask & (1ULL << cid)) && vitalCount[cid] < 2) {
                aliveMask &= ~(1ULL << cid);
                changed = true;
            }
        }
    }

    Board<M, N> result{};
    for (int r = 0; r < M; r++) {
        for (int c = 0; c < N; c++) {
            if (b[{r, c}] == 1) {
                if (aliveMask & (1ULL << chainId[idx(r, c)])) result[{r, c}] = 1;
            } else {
                int rid = regionId[idx(r, c)];
                if ((vitalMask[rid] & aliveMask) != 0 && (touchesMask[rid] & ~aliveMask) == 0)
                    result[{r, c}] = 1;
            }
        }
    }
    return result;
}