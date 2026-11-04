#pragma once
#include "core.hpp"
#include "ref_game_markov.hpp"
#include "fast_markov.hpp"
#include <atomic>
#include <cstring>
#include <string>
#if defined(__BMI2__)
#include <immintrin.h>
#endif
#ifdef _OPENMP
#include <omp.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>
#define DENSE_PRAGMA(x) _Pragma(#x)
#else
#define DENSE_PRAGMA(x)
#endif

// ============================================================================
// DenseRetro: retrograde solver for RefGameMarkov over the WHOLE domain
// (every legal board x player x {NO_KO, shape ko points}, see
// FastMarkov::legal / koMask) modulo board symmetry, with a dense state index and
// a few bits per state. Built to scale to 5x5 (~109B states) in ~90 GB.
//
// THREADS. Compile with -fopenmp to run the index build, init and every level
// in parallel (without it, the same code runs sequentially). Work is split by
// canonical black mask; every mask knows its first board index and its first
// position in every ko tier (prefix sums from the first index pass), so any
// mask can be processed independently. Value words are updated with
// compare-and-swap, so exactly one thread sees a counter reach zero, and each
// level is still level-synchronous (states resolved during a level carry the
// other parity), so values and distances do not depend on the thread count.
//
// SYMMETRY. G = {flip rows, flip cols} (4) on rectangles, plus transpose (8)
// on squares. No colour swap (komi). A board is canonical iff
// (b, w) <= (g(b), g(w)) for all g (black mask first, then white). A ko point
// is canonical iff it is the smallest image of itself under the board's
// stabilizer (the g that fix the board).
//
// INDEX.
//   Raw board slot:  offset[b] + pext(w, ~b) over canonical black masks b.
//   Board bitmap:    1 bit per raw slot, "legal and canonical", with a rank
//                    directory -> board index in [0, B).
//   No-ko state:     2 * board + (player - 1).
//   Ko states:       tiered bitmaps. Tier t marks, over the members of tier
//                    t-1 (tier -1 = all boards), "board has more than t
//                    canonical ko states" (both players). The ko state with
//                    ordinal j on its board (player 1's canonical ko points
//                    ascending, then player 2's) is 2B + tierBase[j] +
//                    (its board's position among tier j's members).
//
// VALUES. BITS bits per state (5 up to 25 cells). Codes, from the MOVER's view:
//   0 .. K-1       pending, (code + 1) distinct canonical children unresolved
//                  (K = C + 1 bounds the number of moves)
//   K + 2*par      WIN, resolved and to be propagated at level parity par
//   K + 2*par + 1  LOSS, likewise
//   K + 4, K + 5   WIN, LOSS: finished
// Whatever is still pending at the fixpoint is a DRAW (superko = draw).
//
// SOLVE.
//   init:   every state generates its children (FastMarkov::moves, the bitmask
//           version of RefGameMarkov::play(), checked by test_fast_markov.cpp).
//           A game-ending move that wins for the mover -> WIN. Otherwise the
//           counter = number of DISTINCT canonical non-ending children, and a
//           counter of 0 -> LOSS. Both at parity 0 (distance-to-end 1).
//   level L (parity L % 2): one pass over all states. Each state resolved at
//           this parity lists its predecessors with FastMarkov::unmoves (the
//           canonical representative's un-moves reach every canonical parent:
//           p -> g(s) implies g^-1(p) -> s), canonicalizes and deduplicates
//           them, and resolves or decrements each pending one; newly
//           resolved states get the other parity. Then it is finished.
//           Stops when a level resolves nothing. Level-synchronous, so the
//           distance-to-end of a state resolved at level L is L + 2 (init: 1),
//           the same as RefRetro's FIFO distances.
// ============================================================================

// -------------------------------
//          BIT UTILITIES
// -------------------------------

namespace dense_detail {
inline u32 pext32(u32 v, u32 m) {
#if defined(__BMI2__)
    return _pext_u32(v, m);
#else
    u32 r = 0;
    for (u32 bb = 1; m; bb <<= 1, m &= m - 1)
        if (v & m & -m) r |= bb;
    return r;
#endif
}
inline u32 pdep32(u32 v, u32 m) {
#if defined(__BMI2__)
    return _pdep_u32(v, m);
#else
    u32 r = 0;
    for (u32 bb = 1; m; bb <<= 1, m &= m - 1)
        if (v & bb) r |= m & -m;
    return r;
#endif
}

// Append-only bit vector with O(1) rank (one cumulative count per 8 words).
struct BitRank {
    std::vector<u64> words{};
    std::vector<u64> dir{}; // set bits before each 512-bit block
    u64 n = 0, ones = 0;

    void push(bool v) {
        if ((n & 63) == 0) words.push_back(0);
        if (v) words.back() |= 1ULL << (n & 63);
        n++;
    }
    void resize(u64 bits) { words.assign((bits + 63) / 64, 0); n = bits; }
    void set(u64 i) { words[i >> 6] |= 1ULL << (i & 63); }
    void setAtomic(u64 i) { __atomic_fetch_or(&words[i >> 6], 1ULL << (i & 63), __ATOMIC_RELAXED); }
    bool get(u64 i) const { return words[i >> 6] >> (i & 63) & 1; }
    void finalize() {
        const long long nb = (long long)(words.size() + 7) / 8;
        dir.assign(nb + 2, 0);
        DENSE_PRAGMA(omp parallel for schedule(static))
        for (long long k = 0; k < nb; k++) {
            u64 c = 0;
            for (size_t w = k * 8; w < std::min(words.size(), (size_t)k * 8 + 8); w++) c += __builtin_popcountll(words[w]);
            dir[k + 1] = c;
        }
        for (long long k = 0; k < nb; k++) dir[k + 1] += dir[k];
        dir[nb + 1] = dir[nb];
        ones = dir[nb];
    }
    u64 rank(u64 i) const { // set bits in [0, i)
        u64 w = i >> 6, r = dir[w >> 3];
        for (u64 k = w & ~7ULL; k < w; k++) r += __builtin_popcountll(words[k]);
        if (i & 63) r += __builtin_popcountll(words[w] & ((1ULL << (i & 63)) - 1));
        return r;
    }
    size_t bytes() const { return (words.size() + dir.size()) * 8; }
};
} // namespace dense_detail

template <int M_, int N_, float Komi_>
struct DenseRetro {
    static constexpr int M      = M_;
    static constexpr int N      = N_;
    static constexpr int C      = M * N;
    static constexpr float Komi = Komi_;
    static_assert(C <= 30, "DenseRetro: masks are 32-bit and codes need C + 7 values");
    using Mask     = u32;
    using Game     = RefGameMarkov<M, N, Komi>;
    using RawState = ::RawState<M, N>;
    using BitRank  = dense_detail::BitRank;
    using Fast     = FastMarkov<M, N, Komi>; // move / un-move generation (tested in test_fast_markov.cpp)
    using St       = typename Fast::St;

    static constexpr Mask FULL = C == 32 ? ~0u : ((1u << C) - 1);

    // -------------------------------
    //          MASK GEOMETRY
    // -------------------------------

    static constexpr Mask colMask(int col) {
        Mask m = 0;
        for (int r = 0; r < M; r++) m |= 1u << (r * N + col);
        return m;
    }
    static constexpr Mask NOT_LEFT  = FULL & ~colMask(0);
    static constexpr Mask NOT_RIGHT = FULL & ~colMask(N - 1);

    static Mask nbr(Mask s) { return ((s << N) | (s >> N) | ((s & NOT_RIGHT) << 1) | ((s & NOT_LEFT) >> 1)) & FULL; }
    static Mask withLiberty(Mask stones, Mask libs) {
        Mask a = stones & nbr(libs), prev = 0;
        while (a != prev) { prev = a; a |= stones & nbr(a); }
        return a;
    }
    static bool legal(Mask b, Mask w) {
        Mask e = FULL & ~(b | w);
        return withLiberty(b, e) == b && withLiberty(w, e) == w;
    }
    // Shape ko points for the player to move; `o` = the opponent's (capturer's) stones.
    static Mask koMask(Mask o, Mask empty) {
        Mask res = 0;
        for (Mask cand = empty; cand; cand &= cand - 1) {
            Mask kb = cand & -cand, nk = nbr(kb);
            if ((nk & ~o) != 0) continue;
            Mask dead = nk & ~withLiberty(o, empty & ~kb);
            if (dead == 0 || (dead & (dead - 1)) != 0) continue;
            if ((nbr(dead) & o) != 0) continue;
            res |= kb;
        }
        return res;
    }

    static void toMasks(const Board<M, N> &bd, Mask &b, Mask &w) {
        b = w = 0;
        for (int i = 0; i < C; i++) {
            int v = bd[i / N][i % N];
            if (v == 1) b |= 1u << i;
            if (v == 2) w |= 1u << i;
        }
    }
    static Board<M, N> toBoard(Mask b, Mask w) {
        Board<M, N> bd{};
        for (int i = 0; i < C; i++) bd[i / N][i % N] = (b >> i & 1) ? 1 : (w >> i & 1) ? 2 : 0;
        return bd;
    }

    // -------------------------------
    //            SYMMETRY
    // -------------------------------

    static constexpr int NSYM = M == N ? 8 : 4; // g = (flipRows, flipCols, transpose); 0 = identity
    struct Sym {
        std::array<std::array<Mask, 256>, 4> tbl{};
        std::array<int8_t, 32> img{};
        Mask apply(Mask s) const {
            return tbl[0][s & 255] | tbl[1][(s >> 8) & 255] | tbl[2][(s >> 16) & 255] | tbl[3][s >> 24];
        }
    };
    std::array<Sym, NSYM> syms{};

    void makeSyms() {
        for (int g = 0; g < NSYM; g++) {
            bool fr = g & 1, fc = g & 2, tr = g & 4;
            for (int c = 0; c < C; c++) {
                int r = c / N, q = c % N;
                if (fr) r = M - 1 - r;
                if (fc) q = N - 1 - q;
                if (tr) std::swap(r, q);
                syms[g].img[c] = (int8_t)(r * N + q);
            }
            for (int byte = 0; byte < 4; byte++)
                for (int v = 0; v < 256; v++) {
                    Mask out = 0;
                    for (int bit = 0; bit < 8; bit++) {
                        int c = byte * 8 + bit;
                        if ((v >> bit & 1) && c < C) out |= 1u << syms[g].img[c];
                    }
                    syms[g].tbl[byte][v] = out;
                }
        }
    }

    // Canonical form of (b, w): the image under which (g(b), g(w)) is smallest. Also returns
    // which g was used and the canonical board's stabilizer as a bit set over g.
    struct Canon {
        Mask b, w;
        int g;
        u32 stab;
    };
    Canon canon(Mask b, Mask w) const {
        Canon best{b, w, 0, 1};
        for (int g = 1; g < NSYM; g++) {
            Mask gb = syms[g].apply(b), gw = syms[g].apply(w);
            if (gb < best.b || (gb == best.b && gw < best.w)) best = {gb, gw, g, 0};
        }
        best.stab = 0;
        for (int g = 0; g < NSYM; g++)
            if (syms[g].apply(best.b) == best.b && syms[g].apply(best.w) == best.w) best.stab |= 1u << g;
        return best;
    }
    // Smallest image of cell k under the stabilizer.
    int koRep(int k, u32 stab) const {
        int r = k;
        for (u32 s = stab; s; s &= s - 1) r = std::min(r, (int)syms[__builtin_ctz(s)].img[k]);
        return r;
    }
    // Canonical ko points of a canonical board for `player` to move, as a mask.
    Mask koReps(Mask b, Mask w, int player, u32 stab) const {
        Mask e = FULL & ~(b | w), km = koMask(player == 1 ? w : b, e), r = 0;
        for (Mask t = km; t; t &= t - 1) {
            int k = __builtin_ctz(t);
            if (koRep(k, stab) == k) r |= 1u << k;
        }
        return r;
    }
    u32 stabOf(Mask b, Mask w) const {
        u32 st = 0;
        for (int g = 0; g < NSYM; g++)
            if (syms[g].apply(b) == b && syms[g].apply(w) == w) st |= 1u << g;
        return st;
    }

    // -------------------------------
    //              INDEX
    // -------------------------------

    static constexpr int MAXT = 16; // max canonical ko states per board (5x5 has at most 7)

    std::vector<Mask> canonBlack{};                 // canonical black masks, ascending
    std::vector<u64> blackOffset{};                 // raw slot offset per black mask (canonical ones only)
    BitRank boards{};                               // raw slot -> legal & canonical
    std::vector<BitRank> tiers{};                   // ko tiers
    std::vector<u64> tierBase{};                    // ko states in tiers before t
    std::vector<u64> maskBoardStart{};              // first board index per canonical black mask
    std::vector<std::vector<u64>> maskTierStart{};  // [t][mask]: first position among tier t's members
    u64 nBoards = 0, nKo = 0, nStates = 0;

    u64 boardIndex(Mask b, Mask w) const {
        u64 slot = blackOffset[b] + dense_detail::pext32(w, FULL & ~b);
        return boards.rank(slot);
    }
    // Index of a canonical state; ko = -1 for none (else a canonical ko point).
    u64 indexCanonical(Mask b, Mask w, int player, int ko, u32 stab) const {
        u64 bi = boardIndex(b, w);
        if (ko < 0) return 2 * bi + (player - 1);
        Mask r1 = koReps(b, w, 1, stab);
        int j   = player == 1 ? __builtin_popcount(r1 & ((1u << ko) - 1))
                              : __builtin_popcount(r1) + __builtin_popcount(koReps(b, w, 2, stab) & ((1u << ko) - 1));
        u64 pos = bi;
        for (int t = 0; t <= j; t++) pos = tiers[t].rank(pos);
        return 2 * nBoards + tierBase[j] + pos;
    }
    // Index of any domain state (canonicalized first).
    u64 indexOf(const RawState &s) const {
        Mask b, w;
        toMasks(s.board, b, w);
        Canon c = canon(b, w);
        int ko  = s.koP == NO_KO ? -1 : koRep(syms[c.g].img[s.koP.m * N + s.koP.n], c.stab);
        return indexCanonical(c.b, c.w, s.player, ko, c.stab);
    }
    u64 indexOfSt(const St &s) const {
        Canon c = canon(s.b, s.w);
        int ko  = s.ko < 0 ? -1 : koRep(syms[c.g].img[s.ko], c.stab);
        return indexCanonical(c.b, c.w, s.player, ko, c.stab);
    }

    // Every legal canonical board with black mask b, in slot order: f(slotInMask, w, stab).
    template <class F>
    void enumMask(Mask b, F &&f) const {
        Mask comp = FULL & ~b;
        int gs[NSYM], ng = 0;
        for (int g = 1; g < NSYM; g++)
            if (syms[g].apply(b) == b) gs[ng++] = g;
        u64 len = 1ULL << __builtin_popcount(comp);
        for (u64 i = 0; i < len; i++) {
            Mask w     = dense_detail::pdep32((u32)i, comp);
            bool canon = true;
            u32 stab   = 1;
            for (int k = 0; k < ng && canon; k++) {
                Mask gw = syms[gs[k]].apply(w);
                if (gw < w) canon = false;
                else if (gw == w) stab |= 1u << gs[k];
            }
            if (canon && legal(b, w)) f(i, w, stab);
        }
    }
    int koCount(Mask b, Mask w, u32 stab) const {
        return __builtin_popcount(koReps(b, w, 1, stab)) + __builtin_popcount(koReps(b, w, 2, stab));
    }

    // Visit the boards of canonical black mask number mi in index order: f(b, w, boardIdx, koIdx[], nKo),
    // where koIdx[j] is the state index of the board's j-th canonical ko state.
    template <class F>
    void walkMask(size_t mi, F &&f) const {
        const Mask b = canonBlack[mi], comp = FULL & ~b;
        const u64 start = blackOffset[b], end = start + (1ULL << __builtin_popcount(comp));
        const int T     = (int)tiers.size();
        u64 bi = maskBoardStart[mi], pos[MAXT], koIdx[MAXT];
        for (int t = 0; t < T; t++) pos[t] = maskTierStart[t][mi];
        for (u64 wd = start >> 6; wd <= (end - 1) >> 6; wd++) {
            u64 bits = boards.words[wd];
            if (wd == start >> 6) bits &= ~0ULL << (start & 63);
            if (wd == (end - 1) >> 6 && (end & 63)) bits &= (1ULL << (end & 63)) - 1;
            for (; bits; bits &= bits - 1) {
                u64 slot = wd * 64 + __builtin_ctzll(bits);
                Mask w   = dense_detail::pdep32((u32)(slot - start), comp);
                int nk   = 0;
                u64 prev = bi; // the board's position in tier t-1 (tier -1 = all boards)
                for (int t = 0; t < T; t++) {
                    if (!tiers[t].get(prev)) break;
                    koIdx[nk++] = 2 * nBoards + tierBase[t] + pos[t];
                    prev        = pos[t]++;
                }
                f(b, w, bi, (const u64 *)koIdx, nk);
                bi++;
            }
        }
    }
    // All boards in index order, sequentially.
    template <class F>
    void walk(F &&f) const {
        for (size_t mi = 0; mi < canonBlack.size(); mi++) walkMask(mi, f);
    }
    // All boards, in parallel over black masks. f(b, w, boardIdx, koIdx, nk, acc) with a per-thread
    // accumulator; returns the sum of the accumulators.
    struct Acc {
        u64 a = 0, b = 0, c = 0, d = 0, e = 0, f = 0;
    };
    // With a label, prints progress every 10% (by boards).
    template <class F>
    Acc walkParallel(F &&f, const char *label = nullptr) const {
        Acc tot;
        const long long nm = (long long)canonBlack.size();
        std::atomic<u64> done{0};
        auto t0 = std::chrono::steady_clock::now();
        DENSE_PRAGMA(omp parallel)
        {
            Acc loc;
            DENSE_PRAGMA(omp for schedule(dynamic, 64) nowait)
            for (long long mi = 0; mi < nm; mi++) {
                walkMask((size_t)mi, [&](Mask b, Mask w, u64 bi, const u64 *koIdx, int nk) { f(b, w, bi, koIdx, nk, loc); });
                if (label) {
                    u64 n = maskBoardStart[mi + 1] - maskBoardStart[mi], after = done.fetch_add(n) + n;
                    if ((after - n) * 10 / nBoards != after * 10 / nBoards) {
                        double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                        printf("    %s: %3d%% [%.0fs]\n", label, (int)(after * 100 / nBoards), el);
                        fflush(stdout);
                    }
                }
            }
            DENSE_PRAGMA(omp critical)
            {
                tot.a += loc.a;
                tot.b += loc.b;
                tot.c += loc.c;
                tot.d += loc.d;
                tot.e += loc.e;
                tot.f += loc.f;
            }
        }
        return tot;
    }

    void buildIndex() {
        makeSyms();
        // Canonical black masks and raw slot offsets.
        blackOffset.assign((size_t)FULL + 1, ~0ULL);
        canonBlack.clear();
        u64 slots = 0;
        for (u64 bl = 0; bl <= FULL; bl++) {
            Mask b  = (Mask)bl;
            bool ok = true;
            for (int g = 1; g < NSYM && ok; g++) ok = syms[g].apply(b) >= b;
            if (!ok) continue;
            canonBlack.push_back(b);
            blackOffset[b] = slots;
            slots += 1ULL << (C - __builtin_popcount(b));
        }
        const long long nm = (long long)canonBlack.size();

        // Pass 1: board bits, and per mask the number of boards and of members of every ko tier.
        boards.resize(slots);
        std::vector<u32> cntB(nm, 0);
        std::vector<std::vector<u32>> cntT(MAXT, std::vector<u32>(nm, 0));
        int T = 0;
        DENSE_PRAGMA(omp parallel for schedule(dynamic, 64) reduction(max : T))
        for (long long mi = 0; mi < nm; mi++) {
            Mask b = canonBlack[mi];
            enumMask(b, [&](u64 i, Mask w, u32 stab) {
                boards.setAtomic(blackOffset[b] + i);
                cntB[mi]++;
                int cnt = koCount(b, w, stab);
                if (cnt > MAXT) { fprintf(stderr, "DenseRetro: more than %d ko states on a board\n", MAXT); std::abort(); }
                for (int t = 0; t < cnt; t++) cntT[t][mi]++;
                T = std::max(T, cnt);
            });
        }
        boards.finalize();
        nBoards = boards.ones;

        // Prefix sums: every mask's first board index and first position in every tier.
        maskBoardStart.assign(nm + 1, 0);
        for (long long mi = 0; mi < nm; mi++) maskBoardStart[mi + 1] = maskBoardStart[mi] + cntB[mi];
        maskTierStart.assign(T, std::vector<u64>(nm + 1, 0));
        for (int t = 0; t < T; t++)
            for (long long mi = 0; mi < nm; mi++) maskTierStart[t][mi + 1] = maskTierStart[t][mi] + cntT[t][mi];
        if (maskBoardStart[nm] != nBoards) { fprintf(stderr, "DenseRetro: board count mismatch\n"); std::abort(); }

        // Pass 2: tier t has one bit per member of tier t-1 (tier -1 = all boards).
        tiers.assign(T, BitRank{});
        for (int t = 0; t < T; t++) tiers[t].resize(t == 0 ? nBoards : maskTierStart[t - 1][nm]);
        DENSE_PRAGMA(omp parallel for schedule(dynamic, 64))
        for (long long mi = 0; mi < nm; mi++) {
            if (T == 0 || cntT[0][mi] == 0) continue;
            Mask b = canonBlack[mi];
            u64 bi = maskBoardStart[mi], pos[MAXT];
            for (int t = 0; t < T; t++) pos[t] = maskTierStart[t][mi];
            enumMask(b, [&](u64, Mask w, u32 stab) {
                int cnt  = koCount(b, w, stab);
                u64 prev = bi++;
                for (int t = 0; t < cnt; t++) {
                    tiers[t].setAtomic(prev);
                    prev = pos[t]++;
                }
            });
        }
        tierBase.assign(T + 1, 0);
        for (int t = 0; t < T; t++) {
            tiers[t].finalize();
            if (tiers[t].ones != maskTierStart[t][nm]) { fprintf(stderr, "DenseRetro: tier mismatch\n"); std::abort(); }
            tierBase[t + 1] = tierBase[t] + tiers[t].ones;
        }
        nKo     = tierBase[T];
        nStates = 2 * nBoards + nKo;
    }

    // -------------------------------
    //             VALUES
    // -------------------------------

    static constexpr int K    = C + 1;
    static constexpr int BITS = (K + 6 <= 32) ? 5 : (K + 6 <= 64) ? 6 : 7;
    static constexpr int PER  = 64 / BITS;
    static constexpr u64 CMASK = (1ULL << BITS) - 1;
    static constexpr int WIN_AT(int par) { return K + 2 * par; }
    static constexpr int LOSS_AT(int par) { return K + 2 * par + 1; }
    static constexpr int WIN_DONE = K + 4, LOSS_DONE = K + 5;

    // Value words are shared between threads: every access is atomic (relaxed; the barrier at the
    // end of each parallel pass orders the passes).
    std::vector<u64> codes{};
    int get(u64 i) const {
        return (int)(__atomic_load_n(&codes[i / PER], __ATOMIC_RELAXED) >> (BITS * (i % PER)) & CMASK);
    }
    // Replace code i by f(old) if f returns >= 0. Returns the old code.
    template <class F>
    int update(u64 i, F &&f) {
        u64 *wp = &codes[i / PER], old = __atomic_load_n(wp, __ATOMIC_RELAXED);
        int sh  = BITS * (i % PER);
        while (true) {
            int c  = (int)(old >> sh & CMASK);
            int nc = f(c);
            if (nc < 0) return c;
            u64 nw = (old & ~(CMASK << sh)) | ((u64)nc << sh);
            if (__atomic_compare_exchange_n(wp, &old, nw, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return c;
        }
    }
    void put(u64 i, int c) { update(i, [c](int) { return c; }); }
    static bool pending(int c) { return c < K; }
    static bool isWin(int c) { return c == WIN_AT(0) || c == WIN_AT(1) || c == WIN_DONE; }
    static bool isLoss(int c) { return c == LOSS_AT(0) || c == LOSS_AT(1) || c == LOSS_DONE; }

    // -------------------------------
    //              SOLVE
    // -------------------------------

    bool verbose = true;
    int levels = 0, rootDist = 0;
    u64 rootIdx = 0;

    RawState rawOf(Mask b, Mask w, int player, int ko) const {
        return RawState{toBoard(b, w), ko < 0 ? NO_KO : int2{ko / N, ko % N}, player};
    }

    // Ko states of a board in ordinal order: (player, cell).
    void koList(Mask b, Mask w, u32 stab, int *pl, int *cell, int nk) const {
        int n = 0;
        for (int p = 1; p <= 2; p++)
            for (Mask r = koReps(b, w, p, stab); r; r &= r - 1) { pl[n] = p; cell[n] = __builtin_ctz(r); n++; }
        if (n != nk) { fprintf(stderr, "DenseRetro: ko count mismatch\n"); std::abort(); }
    }

    int initCode(const St &s) const {
        u64 kids[C + 1];
        int n = 0;
        bool win = false;
        Fast::moves(s, [&](int, PlayResult r, const St &c) {
            if (r != OTHER) {
                if ((s.player == 1) == (r == WIN)) { win = true; return false; }
                return true;
            }
            u64 k    = indexOfSt(c);
            bool dup = false;
            for (int j = 0; j < n && !dup; j++) dup = kids[j] == k;
            if (!dup) kids[n++] = k;
            return true;
        });
        if (win) return WIN_AT(0);
        return n == 0 ? LOSS_AT(0) : n - 1;
    }
    int initCode(const RawState &s) const { return initCode(Fast::fromRaw(s)); }

    // Resolve / decrement the predecessors of a state resolved as `loss` (from its mover's view).
    u64 propagate(const St &s, bool loss, int nextPar) {
        thread_local std::vector<u64> ps; // reused: no allocation after warm-up
        ps.clear();
        Fast::unmoves(s, [&](const St &p, int) { ps.push_back(indexOfSt(p)); });
        std::sort(ps.begin(), ps.end());
        u64 *beg = ps.data(), *end = ps.data() + (std::unique(ps.begin(), ps.end()) - ps.begin());
        u64 resolved = 0;
        for (u64 *it = beg; it != end; ++it) {
            int old = update(*it, [&](int c) {
                if (!pending(c)) return -1;
                return loss ? WIN_AT(nextPar) : c == 0 ? LOSS_AT(nextPar) : c - 1;
            });
            resolved += pending(old) && (loss || old == 0);
        }
        return resolved;
    }

    void solve() {
        auto t0 = std::chrono::steady_clock::now();
        auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
        if (verbose) {
#ifdef _OPENMP
            printf("  threads: %d\n", omp_get_max_threads());
#else
            printf("  threads: 1 (compiled without OpenMP)\n");
#endif
        }
        buildIndex();
        if (verbose) {
            printf("  index: %llu boards, %llu ko states, %llu states, %zu ko tiers | %.1f MB index, %.1f MB values"
                   " (%d bits/state) [%.1fs]\n",
                   (unsigned long long)nBoards, (unsigned long long)nKo, (unsigned long long)nStates, tiers.size(),
                   indexBytes() / 1e6, (nStates + PER - 1) / PER * 8 / 1e6, BITS, secs());
            fflush(stdout);
        }
        codes.assign((nStates + PER - 1) / PER, 0);
        rootIdx = indexOf(RawState{});

        // Init.
        Acc init = walkParallel([&](Mask b, Mask w, u64 bi, const u64 *koIdx, int nk, Acc &acc) {
            for (int p = 1; p <= 2; p++) {
                int c = initCode(St{b, w, -1, p});
                put(2 * bi + p - 1, c);
                acc.a += !pending(c);
            }
            if (nk) {
                int pl[2 * C], cell[2 * C];
                koList(b, w, stabOf(b, w), pl, cell, nk);
                for (int j = 0; j < nk; j++) {
                    int c = initCode(St{b, w, cell[j], pl[j]});
                    put(koIdx[j], c);
                    acc.a += !pending(c);
                }
            }
        }, verbose && nStates > 100000000 ? "init" : nullptr);
        if (!pending(get(rootIdx))) rootDist = 1;
        if (verbose) { printf("  init: %llu resolved [%.1fs]\n", (unsigned long long)init.a, secs()); fflush(stdout); }

        // Levels.
        for (levels = 0;; levels++) {
            int par = levels & 1, nextPar = par ^ 1;
            // acc.a = processed, acc.b = resolved
            auto visit = [&](Mask b, Mask w, int player, int ko, u64 idx, Acc &acc) {
                int c = get(idx);
                if (c != WIN_AT(par) && c != LOSS_AT(par)) return;
                acc.a++;
                acc.b += propagate(St{b, w, ko, player}, c == LOSS_AT(par), nextPar);
                put(idx, c == WIN_AT(par) ? WIN_DONE : LOSS_DONE);
            };
            Acc lv = walkParallel([&](Mask b, Mask w, u64 bi, const u64 *koIdx, int nk, Acc &acc) {
                visit(b, w, 1, -1, 2 * bi, acc);
                visit(b, w, 2, -1, 2 * bi + 1, acc);
                if (nk) {
                    bool any = false;
                    for (int j = 0; j < nk && !any; j++) {
                        int c = get(koIdx[j]);
                        any   = c == WIN_AT(par) || c == LOSS_AT(par);
                    }
                    if (!any) return;
                    int pl[2 * C], cell[2 * C];
                    koList(b, w, stabOf(b, w), pl, cell, nk);
                    for (int j = 0; j < nk; j++) visit(b, w, pl[j], cell[j], koIdx[j], acc);
                }
            });
            u64 processed = lv.a, resolved = lv.b;
            if (!rootDist && !pending(get(rootIdx))) rootDist = levels + 2;
            if (verbose && (levels < 5 || levels % 10 == 0 || resolved == 0)) {
                printf("  level %d: %llu processed, %llu resolved [%.1fs]\n", levels, (unsigned long long)processed,
                       (unsigned long long)resolved, secs());
                fflush(stdout);
            }
            if (resolved == 0) break;
        }
        if (verbose) {
            auto c = counts();
            auto a = absCounts();
            printf("  solve done: %d levels | mover-WIN %llu  DRAW %llu  mover-LOSS %llu | root %s (dist %d) [%.1fs]\n",
                   levels, (unsigned long long)c[2], (unsigned long long)c[1], (unsigned long long)c[0],
                   name(rootValue()), rootDist, secs());
            printf("  by colour:  black wins %llu  draw %llu  white wins %llu\n", (unsigned long long)a[0],
                   (unsigned long long)a[1], (unsigned long long)a[2]);
        }
    }

    // -------------------------------
    //             QUERIES
    // -------------------------------

    size_t indexBytes() const {
        size_t s = boards.bytes() + blackOffset.size() * 8 + canonBlack.size() * 4 + maskBoardStart.size() * 8;
        for (auto &t : maskTierStart) s += t.size() * 8;
        for (auto &t : tiers) s += t.bytes();
        return s;
    }
    static const char *name(PlayResult r) { return r == WIN ? "WIN" : r == LOSS ? "LOSS" : "DRAW"; }

    // Absolute value (WIN = black wins) of any domain state.
    PlayResult value(const RawState &s) const {
        int c = get(indexOf(s));
        if (pending(c)) return DRAW;
        return (s.player == 1) == isWin(c) ? WIN : LOSS;
    }
    PlayResult rootValue() const { return value(RawState{}); }

    // {mover-LOSS, DRAW, mover-WIN} over all canonical states.
    std::array<u64, 3> counts() const {
        u64 l = 0, d = 0, w = 0;
        DENSE_PRAGMA(omp parallel for schedule(static) reduction(+ : l, d, w))
        for (long long i = 0; i < (long long)nStates; i++) {
            int c = get(i);
            if (pending(c)) d++;
            else if (isWin(c)) w++;
            else l++;
        }
        return {l, d, w};
    }

    // {black wins, draw, white wins} over all canonical states (the player to move of each state is
    // known from the walk).
    std::array<u64, 3> absCounts() const {
        Acc bw = walkParallel([&](Mask b, Mask w, u64 bi, const u64 *koIdx, int nk, Acc &acc) {
            auto add = [&](int player, u64 idx) {
                int c = get(idx);
                if (pending(c)) return;
                if ((player == 1) == isWin(c)) acc.a++; // black wins
                else acc.b++;                            // white wins
            };
            add(1, 2 * bi);
            add(2, 2 * bi + 1);
            if (nk) {
                int pl[2 * C], cell[2 * C];
                koList(b, w, stabOf(b, w), pl, cell, nk);
                for (int j = 0; j < nk; j++) add(pl[j], koIdx[j]);
            }
        });
        return {bw.a, nStates - bw.a - bw.b, bw.b};
    }

    // -------------------------------
    //         MOVE ANALYSIS
    // -------------------------------

    // Absolute result (WIN = black wins) of a state.
    PlayResult resultOf(const St &s) const {
        int c = get(indexOfSt(s));
        if (pending(c)) return DRAW;
        return (s.player == 1) == isWin(c) ? WIN : LOSS;
    }
    struct MoveInfo {
        int mv;          // -1 = pass, else cell
        PlayResult res;  // absolute
        bool terminal;   // the move ends the game
        St child;
    };
    std::vector<MoveInfo> moveInfo(const St &s) const {
        std::vector<MoveInfo> out;
        Fast::moves(s, [&](int mv, PlayResult r, const St &c) {
            out.push_back({mv, r == OTHER ? resultOf(c) : r, r != OTHER, c});
            return true;
        });
        return out;
    }
    // One board as rows of 4-character cells: X / O stones, '.' illegal, else the result of playing
    // there: B = black wins, W = white wins, D = draw.
    std::vector<std::string> moveMapLines(const St &s, const char *title) const {
        std::vector<std::string> cell(C);
        for (int i = 0; i < C; i++) cell[i] = (s.b >> i & 1) ? "  X " : (s.w >> i & 1) ? "  O " : "  . ";
        std::string pass = "illegal";
        auto fmt = [](const MoveInfo &m) { return std::string(1, m.res == WIN ? 'B' : m.res == LOSS ? 'W' : 'D') + "   "; };
        for (auto &m : moveInfo(s)) {
            if (m.mv < 0) pass = fmt(m) + (m.terminal ? " (ends)" : "");
            else cell[m.mv] = " " + fmt(m).substr(0, 3);
        }
        std::vector<std::string> lines;
        lines.push_back(title);
        for (int r = 0; r < M; r++) {
            std::string l;
            for (int c = 0; c < N; c++) l += cell[r * N + c];
            lines.push_back(l);
        }
        lines.push_back("pass: " + pass);
        return lines;
    }
    static void printSideBySide(const std::vector<std::vector<std::string>> &boards, int perRow) {
        size_t width = 0;
        for (auto &b : boards)
            for (auto &l : b) width = std::max(width, l.size());
        width += 3;
        for (size_t i = 0; i < boards.size(); i += perRow) {
            size_t rows = 0;
            for (size_t j = i; j < std::min(boards.size(), i + perRow); j++) rows = std::max(rows, boards[j].size());
            for (size_t r = 0; r < rows; r++) {
                std::string l;
                for (size_t j = i; j < std::min(boards.size(), i + perRow); j++) {
                    std::string t = r < boards[j].size() ? boards[j][r] : "";
                    t.resize(width, ' ');
                    l += t;
                }
                while (!l.empty() && l.back() == ' ') l.pop_back();
                printf("%s\n", l.c_str());
            }
            printf("\n");
        }
    }
    // Black's first moves from the empty board, and white's replies to every black first move.
    void printOpeningMaps(int perRow = 0) const {
        if (!perRow) perRow = std::max(1, 120 / (4 * N + 3));
        St root{0, 0, -1, 1};
        printf("Results after each first move (B = black wins, W = white wins, D = draw):\n\n");
        printSideBySide({moveMapLines(root, "black to move, empty board")}, 1);
        std::vector<std::vector<std::string>> replies;
        for (auto &m : moveInfo(root)) {
            if (m.terminal) continue;
            char t[64];
            if (m.mv < 0) snprintf(t, sizeof t, "white to move after B pass");
            else snprintf(t, sizeof t, "white to move after B %d,%d", m.mv / N, m.mv % N);
            replies.push_back(moveMapLines(m.child, t));
        }
        printf("White's replies:\n\n");
        printSideBySide(replies, perRow);
    }

    // -------------------------------
    //          DUMP / LOAD
    // -------------------------------

    // Binary dump of every state's value in state-index order (the order defined by this class:
    // boards by (canonical black mask, pext of white), no-ko states 2*board + player-1, then the
    // ko states tier by tier; indexOf() maps any state to its index). Layout:
    //   header (64 bytes): "DENSEV1\0", u32 M, u32 N, float komi, u32 benson, u64 nBoards,
    //                      u64 nStates, u64 nKo, 16 bytes zero
    //           (benson is always 0: the game has no Benson rule. Dumps from older builds with
    //           benson 1 are of a different game and are refused.)
    //   values: 2 bits per state, 4 per byte, state i in bits 2*(i%4).. of byte i/4:
    //           0 = draw, 1 = the player to move wins, 2 = the player to move loses.
    // Tag of the state order ("dense symmetric", version 1): canonical boards by (canonical black
    // mask, pext of white), 2 * board + player - 1 for no-ko states, then the ko tiers. Change it if
    // the index layout ever changes, so old dumps can't be read against a new order by accident.
    static constexpr const char *INDEX_TAG = "densesym1";
    // Default dump file name with every compile-time parameter in it, e.g.
    //   markov-5x5-komi0.5-benson0-densesym1-wdl2.bin
    // (wdl2 = 2 bits per state: draw / mover wins / mover loses; benson0 kept so that the names
    // match the dumps made before Benson left the game).
    static std::string autoDumpName() {
        char buf[128];
        snprintf(buf, sizeof buf, "markov-%dx%d-komi%g-benson0-%s-wdl2.bin", M, N, (double)Komi, INDEX_TAG);
        return buf;
    }

    struct DumpHeader {
        char magic[8] = {'D', 'E', 'N', 'S', 'E', 'V', '1', 0};
        u32 m = M, n = N;
        float komi = Komi;
        u32 benson = 0;
        u64 nBoards = 0, nStates = 0, nKo = 0;
        u64 pad[2] = {0, 0};
    };
    static_assert(sizeof(DumpHeader) == 64);

    bool dumpValues(const char *path) const {
        FILE *f = fopen(path, "wb");
        if (!f) { perror(path); return false; }
        DumpHeader h;
        h.nBoards = nBoards, h.nStates = nStates, h.nKo = nKo;
        fwrite(&h, sizeof h, 1, f);
        const u64 CH = 1ULL << 28; // states per chunk (64 MB out)
        std::vector<u8> buf(CH / 4);
        for (u64 s0 = 0; s0 < nStates; s0 += CH) {
            u64 n = std::min(CH, nStates - s0), nb = (n + 3) / 4;
            DENSE_PRAGMA(omp parallel for schedule(static))
            for (long long k = 0; k < (long long)nb; k++) {
                u8 byte = 0;
                for (int j = 0; j < 4; j++) {
                    u64 i = s0 + 4 * (u64)k + j;
                    if (i >= nStates) break;
                    int c = get(i);
                    byte |= (u8)((pending(c) ? 0 : isWin(c) ? 1 : 2) << (2 * j));
                }
                buf[k] = byte;
            }
            if (fwrite(buf.data(), 1, nb, f) != nb) { perror(path); fclose(f); return false; }
        }
        fclose(f);
        return true;
    }
    // Build the index and load a dump (instead of solve()).
    bool loadValues(const char *path) {
        buildIndex();
        FILE *f = fopen(path, "rb");
        if (!f) { perror(path); return false; }
        DumpHeader h, want;
        want.nBoards = nBoards, want.nStates = nStates, want.nKo = nKo;
        bool got = fread(&h, sizeof h, 1, f) == 1;
        if (!got || memcmp(&h, &want, sizeof h) != 0) {
            fprintf(stderr, "%s: header does not match this board / komi (or is an old benson1 dump)\n", path);
            fclose(f);
            return false;
        }
        codes.assign((nStates + PER - 1) / PER, 0);
        const u64 CH = 1ULL << 28;
        std::vector<u8> buf(CH / 4);
        for (u64 s0 = 0; s0 < nStates; s0 += CH) {
            u64 n = std::min(CH, nStates - s0), nb = (n + 3) / 4;
            if (fread(buf.data(), 1, nb, f) != nb) { fprintf(stderr, "%s: truncated\n", path); fclose(f); return false; }
            // Whole value words only per thread: chunk sizes are multiples of PER * 4 except the last.
            DENSE_PRAGMA(omp parallel for schedule(static))
            for (long long wd = (long long)(s0 / PER); wd < (long long)((s0 + n + PER - 1) / PER); wd++) {
                for (u64 i = std::max<u64>(wd * PER, s0); i < std::min<u64>((wd + 1) * PER, s0 + n); i++) {
                    int v = buf[(i - s0) / 4] >> (2 * ((i - s0) % 4)) & 3;
                    int c = v == 0 ? 0 : v == 1 ? WIN_DONE : LOSS_DONE; // draw: any pending code
                    codes[wd] |= (u64)c << (BITS * (i % PER));
                }
            }
        }
        fclose(f);
        rootIdx  = indexOf(RawState{});
        rootDist = 0;
        return true;
    }

    // Build the index and keep a dump's values as they are, 2 bits per state (0 draw, 1 mover wins,
    // 2 mover loses): a quarter of loadValues()' memory, for reading only (resultOf2()).
    std::vector<u8> wdl2;
    bool loadWDL2(const char *path) {
        buildIndex();
        FILE *f = fopen(path, "rb");
        if (!f) { perror(path); return false; }
        DumpHeader h, want;
        want.nBoards = nBoards, want.nStates = nStates, want.nKo = nKo;
        bool ok = fread(&h, sizeof h, 1, f) == 1 && memcmp(&h, &want, sizeof h) == 0;
        if (!ok) fprintf(stderr, "%s: header does not match this board / komi\n", path);
        wdl2.assign((nStates + 3) / 4, 0);
        for (u64 i = 0; ok && i < wdl2.size(); i += 1u << 26) {
            const u64 k = std::min<u64>(wdl2.size() - i, 1u << 26);
            ok = fread(&wdl2[i], 1, k, f) == k;
            if (!ok) fprintf(stderr, "%s: truncated\n", path);
        }
        fclose(f);
        return ok;
    }
    PlayResult resultOf2(const St &s) const {
        const u64 i = indexOfSt(s);
        const int v = wdl2[i / 4] >> (2 * (i % 4)) & 3;
        if (v == 0) return DRAW;
        return (s.player == 1) == (v == 1) ? WIN : LOSS;
    }

    // -------------------------------
    //           CERTIFICATE
    // -------------------------------

    struct CertStats {
        int prover = 0;                 // 1 = black, 2 = white
        bool winMode = false;           // forced win vs non-loss (the root is a draw)
        u64 states = 0, proverNodes = 0, opponentNodes = 0, edges = 0, terminalEdges = 0;
        u64 violations = 0;             // must be 0
    };
    // Random certificate from the empty board: ONE move at every prover node, ALL legal moves at
    // opponent nodes (symmetric positions merged: states are canonical). The kept move is an
    // immediate winning ending if there is one, else a uniformly random winning move (non-losing
    // when the root is a draw and the prover only holds the draw). Not checked for cycles (a
    // cycle would be a superko draw, so the result is the size of a randomly extracted strategy,
    // not necessarily a proof). prover = 0: the winner, black if the root is a draw.
    CertStats certificate(int prover = 0, u64 seed = 1) {
        CertStats st;
        int rootC = get(rootIdx);
        if (!prover) prover = (!pending(rootC) && !isWin(rootC)) ? 2 : 1; // root: black to move
        st.prover  = prover;
        st.winMode = !pending(rootC) && (isWin(rootC) == (prover == 1));
        if (!st.winMode && !pending(rootC)) { printf("  certificate: the root is lost for the prover\n"); return st; }
        return randomCertificate(st, seed);
    }
    // The canonical representative of a state (the one the index stores).
    St canonSt(const St &s) const {
        Canon c = canon(s.b, s.w);
        int ko  = s.ko < 0 ? -1 : koRep(syms[c.g].img[s.ko], c.stab);
        return St{c.b, c.w, ko, s.player};
    }

    // Random certificate, in place: membership is marked in the value array itself with the
    // per-level codes that are unused after the solve (WIN_AT / LOSS_AT: 0 = in, not yet expanded,
    // 1 = expanded; draws are normalized to code 0 and marked 1 / 2), and expanded by repeated
    // parallel walks until a walk adds nothing. No extra memory, so it runs on 5x5. The random
    // choice at a prover node depends only on (seed, state index), so the result does not depend
    // on the thread count or the visiting order. Codes are restored afterwards.
    CertStats randomCertificate(CertStats st, u64 seed) {
        const int prover = st.prover;
        const bool win   = st.winMode;
        auto t0 = std::chrono::steady_clock::now();
        // Normalize draws (leftover counters) to code 0.
        DENSE_PRAGMA(omp parallel for schedule(static))
        for (long long i = 0; i < (long long)nStates; i++)
            if (pending(get(i)) && get(i) != 0) put(i, 0);
        auto marked     = [&](int c) { return c == WIN_AT(0) || c == LOSS_AT(0) || c == 1; }; // in, unexpanded
        auto addToCert  = [&](u64 i) {
            int old = update(i, [](int c) {
                return c == WIN_DONE ? WIN_AT(0) : c == LOSS_DONE ? LOSS_AT(0) : c == 0 ? 1 : -1;
            });
            return old == WIN_DONE || old == LOSS_DONE || old == 0;
        };
        auto setExpanded = [&](u64 i) {
            update(i, [](int c) { return c == WIN_AT(0) ? WIN_AT(1) : c == LOSS_AT(0) ? LOSS_AT(1) : c == 1 ? 2 : -1; });
        };
        auto proverWins = [&](int player, u64 i) { // +1 / 0 / -1 from the prover's view
            int c = get(i);
            if (pending(c)) return 0;
            return ((player == 1) == isWin(c)) == (prover == 1) ? 1 : -1;
        };
        addToCert(rootIdx);
        // Per-thread counters: a = states expanded, b = states newly added, c = edges, d = edges
        // ending the game, e = prover nodes, f = violations. (No shared atomics: 32 threads
        // incrementing one counter billions of times serialize on its cache line.)
        u64 states = 0, edges = 0, termEdges = 0, proverNodes = 0, violations = 0;
        int passes = 0;
        while (true) {
            passes++;
            Acc pass = walkParallel([&](Mask b, Mask w, u64 bi, const u64 *koIdx, int nk, Acc &acc) {
                auto expand = [&](int player, int ko, u64 idx) {
                    if (!marked(get(idx))) return;
                    setExpanded(idx);
                    acc.a++;
                    St s{b, w, ko, player};
                    if (player == prover) {
                        acc.e++;
                        bool termWin = false, found = false;
                        u64 bestI = 0, nCand = 0, h = mix64(seed * 0x9e3779b97f4a7c15ULL ^ mix64(idx));
                        Fast::moves(s, [&](int, PlayResult r, const St &c) {
                            if (r != OTHER) {
                                if ((r == WIN) == (prover == 1)) { termWin = true; return false; }
                                return true;
                            }
                            u64 ci = indexOfSt(c);
                            int pw = proverWins(c.player, ci);
                            if (win ? pw <= 0 : pw < 0) return true;
                            nCand++; // reservoir sampling: keep the k-th candidate with probability 1/k
                            if (mix64(h + nCand) % nCand == 0) found = true, bestI = ci;
                            return true;
                        });
                        acc.c++;
                        if (termWin) { acc.d++; return; }
                        if (!found) { acc.f++; return; }
                        acc.b += addToCert(bestI);
                    } else {
                        Fast::moves(s, [&](int, PlayResult r, const St &c) {
                            acc.c++;
                            if (r != OTHER) {
                                acc.d++;
                                if ((r == WIN) != (prover == 1)) acc.f++; // opponent ends it in its favour
                                return true;
                            }
                            u64 ci = indexOfSt(c);
                            if (proverWins(c.player, ci) < (win ? 1 : 0)) acc.f++;
                            acc.b += addToCert(ci);
                            return true;
                        });
                    }
                };
                expand(1, -1, 2 * bi);
                expand(2, -1, 2 * bi + 1);
                if (nk) {
                    bool any = false;
                    for (int j = 0; j < nk && !any; j++) any = marked(get(koIdx[j]));
                    if (!any) return;
                    int pl[2 * C], cell[2 * C];
                    koList(b, w, stabOf(b, w), pl, cell, nk);
                    for (int j = 0; j < nk; j++) expand(pl[j], cell[j], koIdx[j]);
                }
            });
            states += pass.a, edges += pass.c, termEdges += pass.d, proverNodes += pass.e, violations += pass.f;
            if (verbose && nStates > 100000000) {
                printf("    certificate walk %d: %llu expanded, %llu added, %llu states so far [%.0fs]\n", passes,
                       (unsigned long long)pass.a, (unsigned long long)pass.b, (unsigned long long)states,
                       std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
                fflush(stdout);
            }
            if (pass.a == 0) break; // nothing left to expand (states added late in a walk wait for the next one)
        }
        // Restore the plain values.
        DENSE_PRAGMA(omp parallel for schedule(static))
        for (long long i = 0; i < (long long)nStates; i++) {
            int c = get(i);
            if (c == WIN_AT(0) || c == WIN_AT(1)) put(i, WIN_DONE);
            else if (c == LOSS_AT(0) || c == LOSS_AT(1)) put(i, LOSS_DONE);
            else if (c == 1 || c == 2) put(i, 0);
        }
        st.states        = states;
        st.proverNodes   = proverNodes;
        st.opponentNodes = states - proverNodes;
        st.edges         = edges;
        st.terminalEdges = termEdges;
        st.violations    = violations;
        if (verbose)
            printf("  certificate (%s, %s, random moves seed %llu, not checked for cycles): %llu states (%.4f%% of %llu)"
                   " = %llu %s-to-move + %llu %s-to-move, %llu edges (%llu ending the game), violations %llu"
                   " [%d walks, %.1fs]\n",
                   prover == 1 ? "black" : "white", win ? "forced win" : "non-loss", (unsigned long long)seed,
                   (unsigned long long)st.states, 100.0 * st.states / nStates, (unsigned long long)nStates,
                   (unsigned long long)st.proverNodes, prover == 1 ? "B" : "W", (unsigned long long)st.opponentNodes,
                   prover == 1 ? "W" : "B", (unsigned long long)st.edges, (unsigned long long)st.terminalEdges,
                   (unsigned long long)st.violations, passes,
                   std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        return st;
    }

    // -------------------------------
    //       SMALL CERTIFICATE
    // -------------------------------

    // The state after a sequence of moves from the empty board (-1 = pass, else a cell).
    bool stateAfter(const std::vector<int> &mvs, St &out) const {
        St s{0, 0, -1, 1};
        for (int want : mvs) {
            bool ok = false;
            St next;
            Fast::moves(s, [&](int mv, PlayResult r, const St &c) {
                if (mv != want) return true;
                ok = r == OTHER, next = c;
                return false;
            });
            if (!ok) return false; // illegal, or the move ends the game
            s = next;
        }
        out = s;
        return true;
    }

    struct SmallCert {
        int prover = 0; // 1 = black, 2 = white
        // The certificate: one move at every prover node, all moves at opponent nodes.
        u64 states = 0, proverNodes = 0, opponentNodes = 0, edges = 0, terminalEdges = 0;
        // The search that found it: states proven on the way (the certificate is a subset),
        // dead ends (positions given up because every line ran into a repetition), deepest line.
        u64 searched = 0, deadEnds = 0, maxDepth = 0;
        bool ok = false, capped = false;
        int restarts    = 0; // with a depth limit: times it had to be raised
        size_t depthCap = 0; // the final limit
    };
    // Test hook for heuristic 3: distance to the end of every state (small boards only).
    std::vector<uint16_t> certDist;

    // A small certificate (a PROOF, free of cycles) for the winner of `start`: a depth-first proof
    // search guided by the values, so its cost is proportional to what it visits and not to the
    // state space. ONE move at every prover node, ALL moves at opponent nodes, symmetric positions
    // merged. A position already proven is never searched again, which is what keeps the result
    // small: later lines run into the earlier ones. At a prover node:
    //   - an immediate winning ending is taken,
    //   - else a move to an already proven position,
    //   - else the winning moves are tried in the order of `heuristic` until one is proven:
    //       0  random,
    //       1  fewest opponent replies,
    //       2  fewest new positions: 1 + the opponent's replies that are not proven yet,
    //       3  (test) smallest distance to the end, from certDist.
    //     Ties by a hash of (seed, state).
    // Positions on the current line count as failures (returning to one is a repetition, i.e. a
    // draw), so a move can fail here although it wins by value; then the next one is tried, and a
    // node whose moves all fail is given up and forgotten (it may be proven later on another
    // line). The value guarantees that the start itself cannot fail.
    // Marks live in the value array (WIN_AT / LOSS_AT (0) = on the current line, (1) = proven) and
    // are restored at the end; the kept move of every proven prover node is in a hash table
    // (8-16 bytes per node), from which the final certificate is read off from the start.
    // depthCap > 0: lines longer than that count as failures too, which keeps the proof shallow
    // (deep lines are what makes a certificate big). If the start cannot be proven that way, the
    // limit is raised by a quarter and the search goes on with everything proven so far.
    // Single-threaded. Stops when more than maxStates states have been proven.
    // out (optional): the certificate's states with the kept move of every prover node.
    struct CertNode {
        St s;
        int mv; // prover node: kept cell, -1 = pass, -2 = some move ends the game as a win; opponent node: -3
    };
    SmallCert smallCertificate(const St &start, int heuristic = 2, u64 seed = 1, u64 maxStates = 2000000000ULL,
                               std::vector<CertNode> *out = nullptr, size_t depthCap = 0) {
        SmallCert st;
        auto t0      = std::chrono::steady_clock::now();
        auto secs    = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
        u64 startIdx = indexOfSt(start);
        int sc       = get(startIdx);
        if (pending(sc)) {
            if (verbose) printf("  small certificate: the start position is a draw\n");
            return st;
        }
        const int prover = isWin(sc) ? start.player : 3 - start.player;
        st.prover        = prover;
        auto onLine     = [](int c) { return c == WIN_AT(0) || c == LOSS_AT(0); };
        auto proven     = [](int c) { return c == WIN_AT(1) || c == LOSS_AT(1); };
        auto setLine    = [&](u64 i) { update(i, [](int c) { return c == WIN_DONE ? WIN_AT(0) : c == LOSS_DONE ? LOSS_AT(0) : -1; }); };
        auto setProven  = [&](u64 i) { update(i, [](int c) { return isWin(c) ? WIN_AT(1) : isLoss(c) ? LOSS_AT(1) : -1; }); };
        auto clear      = [&](u64 i) { update(i, [](int c) { return isWin(c) ? WIN_DONE : isLoss(c) ? LOSS_DONE : -1; }); };
        auto proverWins = [&](int player, u64 i) {
            int c = get(i);
            return !pending(c) && ((player == prover) == isWin(c));
        };
        // Kept moves: open addressing, entry = (state index + 1) << 7 | (move + 2). Prover nodes
        // that win by an ending have no entry.
        std::vector<u64> tab(1 << 12, 0);
        u64 tabN = 0;
        auto slotOf = [&](u64 key) {
            u64 mask = tab.size() - 1, p = mix64(key) & mask;
            while (tab[p] && (tab[p] >> 7) != key) p = (p + 1) & mask;
            return p;
        };
        auto keep = [&](u64 idx, int mv) {
            if (2 * (tabN + 1) > tab.size()) {
                std::vector<u64> old(tab.size() * 2, 0);
                old.swap(tab);
                for (u64 e : old)
                    if (e) tab[slotOf(e >> 7)] = e;
            }
            tab[slotOf(idx + 1)] = ((idx + 1) << 7) | (u64)(mv + 2);
            tabN++;
        };
        struct Kid {
            St c;
            u64 ci, cost, tie;
            int mv;
        };
        struct Frame {
            St s;
            u64 idx;
            int n = 0, next = 0;
            Kid kids[C + 1];
        };
        std::vector<Frame> stk;
        u64 searched = 0, deadEnds = 0, maxDepth = 0;
        enum { NONE, PROVEN, FAILED, PUSHED };
        // Start on a state that is neither proven nor on the line.
        // (States are searched in their canonical orientation, so that a kept move means the same
        // cell whenever the state is met again.)
        auto enter = [&](const St &given, u64 idx) -> int {
            if (depthCap && stk.size() >= depthCap) return FAILED;
            Frame f;
            const St s = canonSt(given);
            f.s = s, f.idx = idx;
            if (s.player == prover) {
                bool done = false, term = false;
                int keepMv = 0;
                u64 h = mix64(seed * 0x9e3779b97f4a7c15ULL ^ mix64(idx));
                Fast::moves(s, [&](int mv, PlayResult r, const St &c) {
                    if (r != OTHER) {
                        if ((r == WIN) == (prover == 1)) done = term = true;
                        return !done;
                    }
                    u64 ci = indexOfSt(c);
                    if (!proverWins(c.player, ci)) return true;
                    int code = get(ci);
                    if (onLine(code)) return true;
                    if (proven(code)) { done = true, keepMv = mv; return false; }
                    u64 cost = heuristic == 2 ? 1 : heuristic == 3 ? certDist[ci] : 0;
                    bool hopeless = false;
                    if (heuristic == 1 || heuristic == 2)
                        Fast::moves(c, [&](int, PlayResult r2, const St &g) {
                            if (r2 != OTHER) return true;
                            int gc = heuristic == 2 ? get(indexOfSt(g)) : 0;
                            if (heuristic == 2 && onLine(gc)) { hopeless = true; return false; }
                            if (heuristic == 1 || !proven(gc)) cost++;
                            return true;
                        });
                    if (!hopeless) f.kids[f.n++] = Kid{c, ci, cost, mix64(h + (u64)(mv + 2)), mv};
                    return true;
                });
                if (done) {
                    setProven(idx), searched++;
                    if (!term) keep(idx, keepMv);
                    return PROVEN;
                }
                if (!f.n) return FAILED;
                for (int i = 1; i < f.n; i++) { // insertion sort by (cost, tie)
                    Kid k = f.kids[i];
                    int j = i;
                    for (; j > 0 && (f.kids[j - 1].cost != k.cost ? f.kids[j - 1].cost > k.cost : f.kids[j - 1].tie > k.tie); j--)
                        f.kids[j] = f.kids[j - 1];
                    f.kids[j] = k;
                }
            } else {
                bool bad = false;
                Fast::moves(s, [&](int mv, PlayResult r, const St &c) {
                    if (r != OTHER) return true;
                    u64 ci   = indexOfSt(c);
                    int code = get(ci);
                    if (onLine(code)) { bad = true; return false; }
                    if (!proven(code)) f.kids[f.n++] = Kid{c, ci, 0, 0, mv};
                    return true;
                });
                if (bad) return FAILED;
                if (!f.n) { setProven(idx), searched++; return PROVEN; }
            }
            setLine(idx);
            stk.push_back(f);
            maxDepth = std::max<u64>(maxDepth, stk.size());
            return PUSHED;
        };

        int last = enter(start, startIdx);
        bool rootOk = last == PROVEN;
        double lastPrint = 0;
        u64 steps = 0;
        auto search = [&] {
            while (!stk.empty()) {
                if ((++steps & 0xFFFFF) == 0) {
                    if (searched > maxStates) { st.capped = true; break; }
                    if (verbose && secs() - lastPrint > 30) {
                        lastPrint = secs();
                        printf("    small certificate: %llu states proven, %llu dead ends, depth %zu (max %llu) [%.0fs]\n",
                               (unsigned long long)searched, (unsigned long long)deadEnds, stk.size(),
                               (unsigned long long)maxDepth, secs());
                    }
                }
                Frame &f       = stk.back();
                bool isProver  = f.s.player == prover;
                bool succeeded = isProver ? last == PROVEN : (last != FAILED && f.next == f.n);
                bool failed    = isProver ? (last != PROVEN && f.next == f.n) : last == FAILED;
                if (succeeded || failed) {
                    if (succeeded) {
                        setProven(f.idx), searched++;
                        if (isProver) keep(f.idx, f.kids[f.next - 1].mv);
                    } else clear(f.idx), deadEnds++;
                    rootOk = succeeded;
                    stk.pop_back();
                    last = succeeded ? PROVEN : FAILED;
                    continue;
                }
                Kid kid = f.kids[f.next++]; // (f is dead after enter())
                if (proven(get(kid.ci))) { last = PROVEN; continue; }
                int r = enter(kid.c, kid.ci);
                if (r == FAILED) deadEnds++;
                last = r == PUSHED ? NONE : r;
            }
        };
        search();
        while (!rootOk && !st.capped && depthCap) { // too shallow: go deeper, keeping what is proven
            depthCap += depthCap / 4 + 1;
            st.restarts++;
            last   = enter(start, startIdx);
            rootOk = last == PROVEN;
            search();
        }
        double tSearch = secs();
        st.searched = searched, st.deadEnds = deadEnds, st.maxDepth = maxDepth;
        st.ok = rootOk && !st.capped;
        st.depthCap = depthCap;

        // Read the certificate off from the start: visited = back to the (0) mark.
        if (st.ok) {
            std::vector<St> todo{start};
            auto visit = [&](const St &c) {
                bool fresh = false;
                update(indexOfSt(c), [&](int code) {
                    fresh = code == WIN_AT(1) || code == LOSS_AT(1);
                    return code == WIN_AT(1) ? WIN_AT(0) : code == LOSS_AT(1) ? LOSS_AT(0) : -1;
                });
                if (fresh) todo.push_back(c);
            };
            update(startIdx, [](int c) { return c == WIN_AT(1) ? WIN_AT(0) : c == LOSS_AT(1) ? LOSS_AT(0) : -1; });
            while (!todo.empty()) {
                St s = canonSt(todo.back());
                todo.pop_back();
                st.states++;
                if (s.player == prover) {
                    st.proverNodes++, st.edges++;
                    u64 e = tab[slotOf(indexOfSt(s) + 1)];
                    if (out) out->push_back({s, e ? (int)(e & 127) - 2 : -2});
                    if (!e) { st.terminalEdges++; continue; }
                    int want = (int)(e & 127) - 2;
                    Fast::moves(s, [&](int mv, PlayResult, const St &c) {
                        if (mv != want) return true;
                        visit(c);
                        return false;
                    });
                } else {
                    if (out) out->push_back({s, -3});
                    Fast::moves(s, [&](int, PlayResult r, const St &c) {
                        st.edges++;
                        if (r != OTHER) st.terminalEdges++;
                        else visit(c);
                        return true;
                    });
                }
            }
            st.opponentNodes = st.states - st.proverNodes;
        }
        // Restore the plain values.
        DENSE_PRAGMA(omp parallel for schedule(static))
        for (long long i = 0; i < (long long)nStates; i++) {
            int c = get(i);
            if (c == WIN_AT(0) || c == WIN_AT(1)) put(i, WIN_DONE);
            else if (c == LOSS_AT(0) || c == LOSS_AT(1)) put(i, LOSS_DONE);
        }
        if (verbose) {
            static const char *hn[] = {"random", "fewest replies", "fewest new states", "shortest distance"};
            if (st.ok)
                printf("  small certificate (%s wins, %s, seed %llu): %llu states (%.6f%% of %llu) = %llu %s-to-move"
                       " + %llu %s-to-move, %llu edges (%llu ending the game)\n",
                       prover == 1 ? "black" : "white", hn[heuristic & 3], (unsigned long long)seed,
                       (unsigned long long)st.states, 100.0 * st.states / nStates, (unsigned long long)nStates,
                       (unsigned long long)st.proverNodes, prover == 1 ? "B" : "W",
                       (unsigned long long)st.opponentNodes, prover == 1 ? "W" : "B", (unsigned long long)st.edges,
                       (unsigned long long)st.terminalEdges);
            else
                printf("  small certificate (%s wins, %s, seed %llu): %s\n", prover == 1 ? "black" : "white",
                       hn[heuristic & 3], (unsigned long long)seed,
                       st.capped ? "stopped at the state limit" : "FAILED (should not happen)");
            printf("    search: %llu states proven, %llu dead ends, deepest line %llu", (unsigned long long)st.searched,
                   (unsigned long long)st.deadEnds, (unsigned long long)st.maxDepth);
            if (st.depthCap) printf(" (limit %zu, %d restarts)", st.depthCap, st.restarts);
            printf(" [%.1fs + %.1fs]\n", tSearch, secs() - tSearch);
        }
        return st;
    }
};
