#pragma once
#include "core.hpp"
#include "ref_game_markov.hpp"
#include "ref_ungame_markov.hpp"
#include "fast_markov.hpp"
#include <atomic>
#if defined(__BMI2__)
#include <immintrin.h>
#endif
#ifdef _OPENMP
#include <omp.h>
#define DENSE_PRAGMA(x) _Pragma(#x)
#else
#define DENSE_PRAGMA(x)
#endif

// ============================================================================
// DenseRetro: retrograde solver for RefGameMarkov over the WHOLE domain
// (every legal board x player x {NO_KO, shape ko points}, see
// ref_ungame_markov.hpp) modulo board symmetry, with a dense state index and
// a few bits per state. Built to scale to 5x5 (~109B states) in ~90 GB.
// Benson (USE_BENSON) uses FastMarkov's 2^C table.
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
    using UnGame   = RefUnGameMarkov<M, N, Komi>;
    using RawState = ::RawState<M, N>;
    using BitRank  = dense_detail::BitRank;
    using Fast     = FastMarkov<M, N, Komi>; // move / un-move generation (tested against Game / UnGame)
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
        u64 a = 0, b = 0;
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
        return RawState{toBoard(b, w), ko < 0 ? NO_KO : int2{ko / N, ko % N}, player, 0, 0};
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
            if (!r.isOther()) {
                if ((s.player == 1) == r.isWin()) { win = true; return false; }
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
        u64 ps[256];
        int n = 0;
        std::vector<u64> big;
        Fast::unmoves(s, [&](const St &p, int) {
            u64 k = indexOfSt(p);
            if (n < 256) ps[n++] = k;
            else big.push_back(k);
        });
        if (!big.empty()) { big.insert(big.end(), ps, ps + n); } // rare: very many predecessors
        u64 *beg = big.empty() ? ps : big.data(), *end = big.empty() ? ps + n : big.data() + big.size();
        std::sort(beg, end);
        end = std::unique(beg, end);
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
        if constexpr (USE_BENSON) {
            Fast::bensonTable();
            if (verbose) { printf("  Benson table [%.1fs]\n", secs()); fflush(stdout); }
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
            printf("  solve done: %d levels | mover-WIN %llu  DRAW %llu  mover-LOSS %llu | root %s (dist %d) [%.1fs]\n",
                   levels, (unsigned long long)c[2], (unsigned long long)c[1], (unsigned long long)c[0],
                   name(rootValue()), rootDist, secs());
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
    static const char *name(PlayResult r) { return r.isWin() ? "WIN" : r.isLoss() ? "LOSS" : "DRAW"; }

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
};