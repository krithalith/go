#pragma once
// ============================================================================
// WallTable<M, N>: the "region + wall" subgame, solved for every komi at once.
// The one table engine: with no frame (FR_ = 0, BoardTable at the end of the file)
// it solves the full board itself.
//
// Board: MxN. Only the (M-2)xN REGION (the first M-2 rows) is played in. Row
// M-2 is a fixed WHITE wall, row M-1 is empty: every wall stone has the empty
// point behind it as a liberty that nobody can take, so the wall is never
// captured. Rules are RefGameMarkov's, with stone moves in the region only.
// Contract stone c (CT >= 0): tier 0, a fixed black stone on the region's last
// row (losing it is the bottom level); tier 2, a black stone in the wall row,
// never captured for the same reason (its point behind it is L).
// The score is the REGION's only (black area - white area there).
// Full board (FR_ = 0): the region is the whole board, nothing else changes.
//
// Stored: one value per WHITE-to-move state (region board, ko point or none),
// modulo the table's symmetries (those of the board that keep the region, the
// wall and the contract stone: the left-right mirror for a wall table without
// an off-centre contract stone, all 4 or 8 for a full board). The value is black's guaranteed margin (in the
// region) as a LEVEL: the number of komi thresholds it exceeds. With
// thresholds k_0 < k_1 < ... a level v means "black wins at every komi k_j
// with j < v". By default there is a threshold between every two integers, so
// the level is the exact margin + RC.
//
// Why one run is enough: komi enters the rules only through the pass (a pass
// without ko by the player who is behind ends the game), and in terms of the
// guaranteed margin that is just
//     white passes (no ko):  max(S, B(same board))     S = margin on the board
//     black passes (no ko):  min(S, W(same board))
//     pass with a ko:        the value of the same board without the ko
// so W = min over white moves, B = max over black moves, a monotone operator.
// Iterating it upwards from the bottom level gives, for every threshold, the
// states black wins (repetition is not a win): the LOWER table. Iterating
// downwards from the top level gives the states black does not lose: the
// UPPER table. lower <= upper; between them the game is a draw by repetition.
// Rounding margins down to levels commutes with min and max, so the table can
// be solved directly in a coarse representation (few thresholds, few bits).
//
// Black-to-move values are not stored: B(state) is one ply of maximising over
// stored values (blackToMove()).
//
// Iteration: every state is evaluated two plies deep (white move, black
// reply). A dirty bit per state says "something it reads has changed"; when a
// value changes, the states two un-moves back are marked. A sweep evaluates
// the dirty states only, and the solve ends when a sweep finds none.
// ============================================================================
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <array>
#include <vector>
#include <immintrin.h>
#include "huge_pages.hpp"
#ifdef _OPENMP
#include <omp.h>
#include <utility>
#endif
#ifndef WALLPAINT
#define WALLPAINT 0
#endif

// PAINT: two pessimistic rules for black at the wall group (the wall and every white stone
// connected to it), which make the bound provable by copying black's table strategy into the real
// game (see wall_bound.hpp):
//   - a black chain that white captures next to the wall group leaves no empty points: they become
//     white stones of the wall group;
//   - a black stone next to the wall group that captures a single stone gives white no ko ban.
// KOM_: white is ko master (never ko-banned; a white-to-move ko state reads the same board without
// the ko). Always for contract tables (KOM_ = -1: the default, ko master iff CT >= 0); a plain table
// with KOM_ = 1 is what the two-strip cuts (split_bound.hpp) need, and is still a plain table.
// FR_: frame rows. 2 = a wall table (the wall row and the empty row behind it); 0 = the full board,
// no frame: the region is the whole board and the table is the game itself.
template <int M_, int N_, int BITS_ = 6, int CT_ = -1, int TIER_ = 0, int PAINT_ = WALLPAINT, int KOM_ = -1, int FR_ = 2>
struct WallTable {
    using u64 = unsigned long long;
    using u32 = uint32_t;
    using u8  = uint8_t;
    static constexpr int M = M_, N = N_, FR = FR_, C = M * N, RC = (M - FR) * N;
    static_assert(FR == 2 || FR == 0, "WallTable: 2 frame rows (wall table) or none (full board)");
    static_assert(FR == 0 || (M >= 3 && N >= 3), "WallTable: a wall table needs a region row and a 3-wide board");
    static_assert(FR == 2 || CT_ < 0, "WallTable: a full board has no contract stone");
    static_assert(M >= 1 && N >= 1 && C <= 64 && RC <= 30, "WallTable: board must fit 64 bits, region 30");
    // Contract stone (see the top of the file): column CT (-1: none), tier 0 or 2.
    static constexpr int CT = CT_, TIER = TIER_;
    static constexpr bool PAINT = PAINT_ != 0;
    static constexpr bool KOMASTER = KOM_ < 0 ? CT_ >= 0 : KOM_ != 0;
    static_assert(CT < N && (CT < 0 || TIER == 0 || TIER == 2), "WallTable: contract column / tier");
    static_assert(CT < 0 || KOMASTER, "WallTable: contract tables are ko master");

    static constexpr u64 FULL = C == 64 ? ~0ULL : ((1ULL << C) - 1);
    static constexpr u64 colMask(int col) {
        u64 m = 0;
        for (int r = 0; r < M; r++) m |= 1ULL << (r * N + col);
        return m;
    }
    static constexpr u64 NOT_LEFT  = FULL & ~colMask(0);
    static constexpr u64 NOT_RIGHT = FULL & ~colMask(N - 1);
    static constexpr u64 REGION    = (1ULL << RC) - 1;
    static constexpr u64 ROWBITS   = (1ULL << N) - 1;
    // The contract stone c (tier 0: on the region's last row; tier 2: in the wall row).
    static constexpr u64 CBIT = CT < 0 ? 0 : 1ULL << ((TIER == 0 ? M - 3 : M - 2) * N + CT);
    static constexpr u64 WALL = FR == 0 ? 0 : (ROWBITS << ((M - 2) * N)) & ~CBIT; // row M-2; row M-1 stays empty
    static constexpr u64 BWALL  = TIER == 2 ? CBIT : 0;       // black outside the region (tier 2: c)
    static constexpr u64 CFIX   = TIER == 0 ? CBIT : 0;       // black on a region cell, always (tier 0: c)

    // -------------------------------
    //             GAME
    // -------------------------------
    // Full-board masks: b = black stones (region only), w = white stones INCLUDING the wall.

    static u64 nbr(u64 s) { return ((s << N) | (s >> N) | ((s & NOT_RIGHT) << 1) | ((s & NOT_LEFT) >> 1)) & FULL; }
    static u64 fill(u64 set, u64 seed) {
        u64 a = set & seed, prev = 0;
        while (a != prev) { prev = a; a |= set & nbr(a); }
        return a;
    }
    static u64 withLiberty(u64 stones, u64 libs) { return fill(stones, nbr(libs)); }
    // PAINT: the black chains in `dead` next to white's wall group join it (and a ko on them is gone).
    static void paint(u64 &w, u64 dead, int &ko) {
        const u64 grp = fill(w, WALL);
        while (dead) {
            const u64 y = fill(dead, dead & -dead);
            dead &= ~y;
            if (!(nbr(y) & grp)) continue;
            w |= y;
            if (ko >= 0 && (y >> ko & 1)) ko = -1;
        }
    }
    static bool legal(u64 b, u64 w) {
        u64 e = FULL & ~(b | w);
        return withLiberty(b, e) == b && withLiberty(w, e) == w;
    }
    // Shape ko points for the player to move; o = the opponent's (capturer's) stones.
    static u64 koMask(u64 o, u64 empty) {
        u64 res = 0;
        for (u64 cand = empty & REGION; cand; cand &= cand - 1) {
            u64 kb = cand & -cand, nk = nbr(kb);
            if ((nk & ~o) != 0) continue;
            u64 dead = nk & ~withLiberty(o, empty & ~kb);
            if (dead == 0 || (dead & (dead - 1)) != 0) continue;
            if ((nbr(dead) & o) != 0) continue;
            res |= kb;
        }
        return res;
    }
    // Black's area minus white's area in the region. (An empty area of the region never reaches row
    // M-1: the wall row is between them.)
    static int margin(u64 b, u64 w) {
        u64 e = FULL & ~(b | w);
        return __builtin_popcountll(b & REGION) - __builtin_popcountll(w & REGION) +
               __builtin_popcountll(fill(e, nbr(b)) & REGION) - __builtin_popcountll(fill(e, nbr(w)) & REGION);
    }
    // The mover's stone moves (region only): f(own', opp', ko') returns false to stop.
    template <class F>
    static void stoneMoves(u64 own, u64 opp, int ko, F &&f) {
        u64 e = FULL & ~(own | opp), cand = e & REGION;
        if (ko >= 0) cand &= ~(1ULL << ko);
        const u64 dead0 = opp & ~withLiberty(opp, e); // (none in a real position)
        for (; cand; cand &= cand - 1) {
            u64 x = cand & -cand, own2 = own | x, e2 = e & ~x;
            // Two shortcuts, same results: a move next to no opposing stone takes no liberty from
            // any chain; a move with an empty neighbour is no suicide.
            u64 dead = (nbr(x) & opp) ? opp & ~withLiberty(opp, e2) : dead0;
            u64 opp2 = opp & ~dead, e3 = e2 | dead;
            if (!(nbr(x) & e2) && (withLiberty(own2, e3) & x) == 0) continue; // suicide
            int ko2 = -1;
            if (__builtin_popcountll(dead) == 1 && (nbr(x) & own) == 0 && __builtin_popcountll(nbr(x) & e3) == 1)
                ko2 = __builtin_ctzll(dead);
            if (!f(own2, opp2, ko2)) return;
        }
    }
    // Stone un-moves: s has stones qs (the side that just moved) and ps (the side to move) and ko
    // point `ko`. f(pq, pp, pko) for every previous state (Q to move, ko point pko or -1) from
    // which a Q stone in the region leads to s.
    template <class F>
    static void stoneUnmoves(u64 qs, u64 ps, int ko, F &&f) {
        u64 e = FULL & ~(qs | ps);
        for (u64 xs = qs & REGION & ~CFIX; xs; xs &= xs - 1) { // (c is never taken back)
            u64 x = xs & -xs, nx = nbr(x);
            u64 regs[4];
            int nr = 0;
            for (u64 t = nx & e; t; t &= t - 1) {
                u64 r    = fill(e, t & -t);
                bool dup = false;
                for (int j = 0; j < nr && !dup; j++) dup = regs[j] == r;
                if (dup || (nbr(r) & ps) || (r & ~REGION)) continue;
                regs[nr++] = r;
            }
            bool loneAtari = (nx & qs) == 0 && __builtin_popcountll(nx & e) == 1;
            for (int mask = 0; mask < (1 << nr); mask++) {
                u64 restored = 0;
                for (int j = 0; j < nr; j++)
                    if (mask >> j & 1) restored |= regs[j];
                int k = (loneAtari && __builtin_popcountll(restored) == 1) ? __builtin_ctzll(restored) : -1;
                if (k != ko) continue;
                u64 pq = qs & ~x, pp = ps | restored;
                if (!legal(pp, pq)) continue;
                f(pq, pp, -1);
                u64 pe = FULL & ~(pq | pp);
                for (u64 kk = koMask(pp, pe) & ~x; kk; kk &= kk - 1) f(pq, pp, __builtin_ctzll(kk));
            }
        }
    }

    // -------------------------------
    //           SYMMETRY
    // -------------------------------

    // The symmetries of the table: those of the M x N board (4, or 8 on a square) that map the
    // region, the wall and the contract stone onto themselves. A wall table keeps the left-right
    // mirror (none if the contract stone is off-centre); the full board keeps all of them.
    // Candidate g: bit 0 flips the columns, bit 1 the rows, bit 2 then transposes (square only).
    static constexpr int cellImage(int g, int i) {
        int r = i / N, c = i % N;
        if (g & 1) c = N - 1 - c;
        if (g & 2) r = M - 1 - r;
        if (g & 4) { const int t = r; r = c, c = t; }
        return r * N + c;
    }
    static constexpr u64 maskImage(int g, u64 s) {
        u64 o = 0;
        for (int i = 0; i < C; i++)
            if (s >> i & 1) o |= 1ULL << cellImage(g, i);
        return o;
    }
    static constexpr bool keeps(int g) {
        return maskImage(g, REGION) == REGION && maskImage(g, WALL) == WALL && maskImage(g, BWALL) == BWALL &&
               maskImage(g, CFIX) == CFIX;
    }
    static constexpr int NCAND = M == N ? 8 : 4;
    static constexpr int NG    = [] {
        int n = 0;
        for (int g = 0; g < NCAND; g++) n += keeps(g);
        return n;
    }();
    static constexpr std::array<int, NG> GROUP = [] { // GROUP[0] = 0, the identity
        std::array<int, NG> a{};
        int n = 0;
        for (int g = 0; g < NCAND; g++)
            if (keeps(g)) a[n++] = g;
        return a;
    }();
    static constexpr std::array<int8_t, NG * RC> CELL = [] { // CELL[k * RC + c]: element k on region cell c
        std::array<int8_t, NG * RC> a{};
        for (int k = 0; k < NG; k++)
            for (int c = 0; c < RC; c++) a[k * RC + c] = (int8_t)cellImage(GROUP[k], c);
        return a;
    }();
    static constexpr std::array<u32, NG * 1024> BYTES = [] { // element k on a region mask, byte by byte
        std::array<u32, NG * 1024> t{};
        for (int k = 0; k < NG; k++)
            for (int byte = 0; byte < 4; byte++)
                for (int v = 0; v < 256; v++) {
                    u32 out = 0;
                    for (int bit = 0; bit < 8; bit++) {
                        const int c = byte * 8 + bit;
                        if ((v >> bit & 1) && c < RC) out |= 1u << CELL[k * RC + c];
                    }
                    t[k * 1024 + byte * 256 + v] = out;
                }
        return t;
    }();
    static int cellOf(int k, int c) { return CELL[k * RC + c]; }
    static u32 apply(int k, u32 s) { // element k on a region mask
        const u32 *t = &BYTES[k * 1024];
        return t[s & 255] | t[256 + ((s >> 8) & 255)] | t[512 + ((s >> 16) & 255)] | t[768 + (s >> 24)];
    }
    // A set of group elements: bit k for GROUP[k]. Bit 0, the identity, is always in.
    using Sym = uint8_t;
    static Sym stabB(u32 b) { // the elements that fix b
        Sym st = 1;
        for (int k = 1; k < NG; k++)
            if (apply(k, b) == b) st |= (Sym)(1 << k);
        return st;
    }
    static Sym stabW(u32 w, Sym sb) { // those of sb that fix w too
        Sym st = 1;
        for (Sym t = sb & (Sym)~1u; t; t &= t - 1)
            if (apply(__builtin_ctz(t), w) == w) st |= (Sym)(t & -t);
        return st;
    }
    static u32 minImage(u32 b) {
        u32 m = b;
        for (int k = 1; k < NG; k++) m = std::min(m, apply(k, b));
        return m;
    }
    // Canonical form of (b, w, ko), region masks: the smallest image, black mask first, then white;
    // the ko point's smallest image under the elements that give that board.
    static void canon(u32 &b, u32 &w, int &ko) {
        if constexpr (NG == 1) return;
        u32 cb = b, cw = w;
        Sym at = 1;
        for (int k = 1; k < NG; k++) {
            const u32 gb = apply(k, b);
            if (gb > cb) continue;
            const u32 gw = apply(k, w);
            if (gb < cb || gw < cw) cb = gb, cw = gw, at = (Sym)(1 << k);
            else if (gw == cw) at |= (Sym)(1 << k);
        }
        if (ko >= 0) {
            int best = RC;
            for (Sym t = at; t; t &= t - 1) best = std::min(best, cellOf(__builtin_ctz(t), ko));
            ko = best;
        }
        b = cb, w = cw;
    }

    // -------------------------------
    //             INDEX
    // -------------------------------

    // Bitmap with rank (number of set bits before a position).
    struct RankBits {
        std::vector<u64> words, dir; // dir[k] = set bits before word 8k
        u64 n = 0, count = 0;
        void resize(u64 bits) { n = bits, words.assign((bits + 63) / 64 + 1, 0); }
        void setAtomic(u64 i) { __atomic_fetch_or(&words[i >> 6], 1ULL << (i & 63), __ATOMIC_RELAXED); }
        bool get(u64 i) const { return words[i >> 6] >> (i & 63) & 1; }
        void build() {
            dir.assign(words.size() / 8 + 2, 0);
            u64 c = 0;
            for (size_t k = 0; k < words.size(); k++) {
                if (k % 8 == 0) dir[k / 8] = c;
                c += __builtin_popcountll(words[k]);
            }
            count = c;
        }
        u64 rank(u64 i) const {
            u64 wd = i >> 6, r = dir[wd >> 3];
            for (u64 k = wd & ~7ULL; k < wd; k++) r += __builtin_popcountll(words[k]);
            return r + __builtin_popcountll(words[wd] & ((1ULL << (i & 63)) - 1));
        }
        size_t bytes() const { return (words.size() + dir.size()) * 8; }
    };

    std::vector<u64> offset;       // first slot of every canonical black mask (slot = offset + pext(w, ~b))
    RankBits boards;               // slot -> is a legal canonical board; rank = board index
    static constexpr int MAXT = 8; // max ko points per board
    RankBits tier[MAXT];           // tier[0] over boards: has a ko state; tier[t] over tier[t-1]'s members
    u64 tierBase[MAXT + 1] = {};
    int nTiers = 0;
    u64 nBoards = 0, nKo = 0, nStates = 0;
    bool verbose = true;

    static bool canonBlack(u32 b) {
        if ((b & CFIX) != CFIX) return false;
        for (int k = 1; k < NG; k++)
            if (apply(k, b) < b) return false;
        return true;
    }
    static bool canonWhite(u32 w, Sym sb) { // w is the smallest under the elements fixing b
        for (Sym t = sb & (Sym)~1u; t; t &= t - 1)
            if (apply(__builtin_ctz(t), w) < w) return false;
        return true;
    }
    // White-to-move ko points of a canonical board, one per class under st (the board's own
    // symmetries): the smallest of each.
    static u32 koPointsWhite(u32 b, u32 w, Sym st) {
        u64 wf = (u64)w | WALL;
        u32 km = (u32)koMask((u64)b | BWALL, FULL & ~((u64)b | BWALL | wf));
        if (st != 1)
            for (u32 t = km; t; t &= t - 1) {
                const int c = __builtin_ctz(t);
                for (Sym g = st & (Sym)~1u; g; g &= g - 1)
                    if (cellOf(__builtin_ctz(g), c) < c) { km &= ~(1u << c); break; }
            }
        return km;
    }
    u64 boardIndex(u32 b, u32 w) const { return boards.rank(offset[b] + _pext_u32(w, (u32)REGION & ~b)); }
    // Index of the white-to-move state (any orientation).
    u64 index(u32 b, u32 w, int ko) const {
        canon(b, w, ko);
        u64 bi = boardIndex(b, w);
        if (ko < 0) return bi;
        u32 km = koPointsWhite(b, w, stabW(w, stabB(b)));
        int j  = __builtin_popcount(km & ((1u << ko) - 1));
        u64 p  = bi;
        for (int t = 0; t < j; t++) p = tier[t].rank(p);
        return nBoards + tierBase[j] + tier[j].rank(p);
    }

    // The canonical boards of black mask b, in slot order: f(b, w, boardIndex, the board's symmetries).
    template <class F>
    void walkMask(u32 b, F &&f) const {
        if (!canonBlack(b)) return;
        const Sym sb = stabB(b);
        u32 comp  = (u32)REGION & ~b;
        u64 base = offset[b], cnt = 1ULL << __builtin_popcount(comp), bi = boards.rank(base);
        for (u64 s = 0; s < cnt; s++) {
            if (!boards.get(base + s)) continue;
            u32 w = _pdep_u32((u32)s, comp);
            f(b, w, bi, sb == 1 ? (Sym)1 : stabW(w, sb));
            bi++;
        }
    }
    // All canonical boards, in parallel over black masks.
    template <class F>
    void walk(F &&f) const {
#pragma omp parallel for schedule(dynamic, 64)
        for (long long bl = 0; bl < (1LL << RC); bl++) walkMask((u32)bl, f);
    }
    // The same inside a parallel region (this thread's share of the masks).
    template <class F>
    void walkSlice(F &&f) const {
#pragma omp for schedule(dynamic, 64) nowait
        for (long long bl = 0; bl < (1LL << RC); bl++) walkMask((u32)bl, f);
    }
    // The same with a counter per mask: f(b, w, boardIndex, symmetries, n) counts in n, kept in cnt[b].
    template <class F>
    void walkMasks(F &&f, std::vector<u64> &cnt) const {
#pragma omp parallel for schedule(dynamic, 64)
        for (long long bl = 0; bl < (1LL << RC); bl++) {
            u64 n = 0;
            walkMask((u32)bl, [&](u32 b, u32 w, u64 bi, Sym st) { f(b, w, bi, st, n); });
            cnt[bl] = n;
        }
    }

    // Slot of a canonical board: offset[b] + pext(w, the points without black stones).
    u64 buildOffsets() {
        const long long nb = 1LL << RC;
        offset.assign((size_t)nb + 1, 0);
        u64 slots = 0;
        for (long long b = 0; b < nb; b++) {
            offset[b] = slots;
            if (canonBlack((u32)b)) slots += 1ULL << __builtin_popcount((u32)REGION & ~(u32)b);
        }
        return offset[nb] = slots;
    }
    void buildIndex() {
        auto t0   = std::chrono::steady_clock::now();
        auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
        const long long nb = 1LL << RC;
        const u64 slots    = buildOffsets();
        boards.resize(slots);
#pragma omp parallel for schedule(dynamic, 64)
        for (long long bl = 0; bl < nb; bl++) {
            u32 b = (u32)bl;
            if (!canonBlack(b)) continue;
            const Sym sb = stabB(b);
            u32 comp     = (u32)REGION & ~b;
            u64 cnt      = 1ULL << __builtin_popcount(comp);
            for (u64 s = 0; s < cnt; s++) {
                u32 w = _pdep_u32((u32)s, comp);
                if (sb != 1 && !canonWhite(w, sb)) continue;
                if (legal((u64)b | BWALL, (u64)w | WALL)) boards.setAtomic(offset[b] + s);
            }
        }
        boards.build();
        nBoards = boards.count;
        if (verbose) printf("  index: %llu boards in %llu slots [%.1fs]\n", nBoards, slots, secs());

        // Ko tiers. Boards with two or more ko points are rare: keep them in a list.
        tier[0].resize(nBoards);
        std::vector<std::pair<u64, int>> multi;
        u64 ko = 0;
#pragma omp parallel
        {
            std::vector<std::pair<u64, int>> loc;
            u64 k = 0;
            auto body = [&](u32 b, u32 w, u64 bi, Sym st) {
                int c = __builtin_popcount(koPointsWhite(b, w, st));
                if (!c) return;
                k += c;
                tier[0].setAtomic(bi);
                if (c > 1) loc.push_back({bi, c});
            };
            // (walk() is a parallel loop itself: run its body here by hand.)
            const long long nbm = 1LL << RC;
#pragma omp for schedule(dynamic, 64) nowait
            for (long long bl = 0; bl < nbm; bl++) {
                u32 b = (u32)bl;
                if (!canonBlack(b)) continue;
                const Sym sb = stabB(b);
                u32 comp     = (u32)REGION & ~b;
                u64 base = offset[b], cnt = 1ULL << __builtin_popcount(comp), bi = boards.rank(base);
                for (u64 s = 0; s < cnt; s++) {
                    if (!boards.get(base + s)) continue;
                    u32 w = _pdep_u32((u32)s, comp);
                    body(b, w, bi, sb == 1 ? (Sym)1 : stabW(w, sb));
                    bi++;
                }
            }
#pragma omp critical
            {
                multi.insert(multi.end(), loc.begin(), loc.end());
                ko += k;
            }
        }
        std::sort(multi.begin(), multi.end());
        tier[0].build();
        nTiers = 1;
        for (int t = 1; t < MAXT; t++) {
            bool any = false;
            tier[t].resize(tier[t - 1].count);
            for (auto &[bi, c] : multi) {
                if (c <= t) continue;
                u64 p = bi;
                for (int u = 0; u < t; u++) p = tier[u].rank(p);
                tier[t].setAtomic(p);
                any = true;
            }
            if (!any) break;
            tier[t].build();
            nTiers = t + 1;
        }
        for (auto &[bi, c] : multi)
            if (c > MAXT) { fprintf(stderr, "WallTable: more than %d ko points on a board\n", MAXT); std::abort(); }
        tierBase[0] = 0;
        for (int t = 0; t < nTiers; t++) tierBase[t + 1] = tierBase[t] + tier[t].count;
        nKo     = ko;
        nStates = nBoards + nKo;
        if (tierBase[nTiers] != nKo) { fprintf(stderr, "WallTable: ko tier count mismatch\n"); std::abort(); }
        size_t ib = offset.size() * 8 + boards.bytes();
        for (int t = 0; t < nTiers; t++) ib += tier[t].bytes();
        if (verbose)
            printf("  index: %llu white-to-move states = %llu boards + %llu ko states (%d tiers), %.1f MB [%.1fs]\n",
                   nStates, nBoards, nKo, nTiers, ib / 1e6, secs());
    }

    // -------------------------------
    //            VALUES
    // -------------------------------

    std::vector<float> thresholds; // komi values, increasing; level = how many the margin exceeds
    int top = 0;                   // highest level = thresholds.size()
    // Levels, BITS per state, packed into 64-bit words (BITS = 4: sixteen levels, 15 thresholds).
    static constexpr int BITS = BITS_, PER = 64 / BITS;
    static constexpr u64 VMASK = (1ULL << BITS) - 1;
    static_assert(BITS >= 1 && BITS <= 8);
    std::vector<u64> val;
    int get(u64 i) const { return (int)(__atomic_load_n(&val[i / PER], __ATOMIC_RELAXED) >> (BITS * (i % PER)) & VMASK); }
    void put(u64 i, int v) { // other threads write other states of the same word
        u64 *wd = &val[i / PER], old = __atomic_load_n(wd, __ATOMIC_RELAXED), sh = BITS * (i % PER);
        while (!__atomic_compare_exchange_n(wd, &old, (old & ~(VMASK << sh)) | ((u64)v << sh), true, __ATOMIC_RELAXED,
                                            __ATOMIC_RELAXED)) {}
    }
    std::vector<u64> dirty;

    // Default: a threshold between every two possible margins, level = margin - MINMARGIN. The
    // margin lies between MINMARGIN = -RC (white owns the region) and MAXMARGIN = RC (black owns it).
    static constexpr int MINMARGIN = -RC, MAXMARGIN = RC;
    static constexpr int regionMargin(int lvl) { return lvl - RC; }
    void setExactThresholds() {
        thresholds.clear();
        for (int m = MINMARGIN; m < MAXMARGIN; m++) thresholds.push_back(m + 0.5f);
    }
    int level(int marginValue) const {
        int v = 0;
        while (v < (int)thresholds.size() && marginValue > thresholds[v]) v++;
        return v;
    }
    // "Black's margin exceeds komi", for a komi that is one of the thresholds.
    bool exceeds(int lvl, float komi) const {
        for (int j = 0; j < (int)thresholds.size(); j++)
            if (thresholds[j] == komi) return lvl > j;
        if (thresholds.size() == (size_t)(MAXMARGIN - MINMARGIN)) { // exact table: outside the range of margins
            if (komi > MAXMARGIN) return false;
            if (komi < MINMARGIN) return true;
        }
        fprintf(stderr, "WallTable: komi %.1f is not a threshold of this table\n", komi);
        std::abort();
    }

    // Memo (finished tables only, per thread): the values of recent lookups (kind 1) and of recent
    // black-to-move positions (kind 2, a one-ply maximum, about a dozen lookups). The same region
    // positions come back again and again in a search: siblings whose move lies outside the region,
    // transpositions. Direct-mapped, a few hundred KB; it only saves work, the values are the table's.
    struct Memo {
        u32 b = 0, w = 0;
        uint16_t id = 0;  // the table (objects of the same type: tests)
        int8_t ko = 0;
        uint8_t kind = 0; // 0 = empty
        int v = 0;
    };
    static_assert(sizeof(Memo) == 16);
#ifndef WALL_MEMO_BITS
#define WALL_MEMO_BITS 14
#endif
    static constexpr int MEMOBITS = WALL_MEMO_BITS; // 2^14 entries of 16 bytes: 256 KB, about L2
    static Memo *memoTable() {
        thread_local std::vector<Memo> m(1u << MEMOBITS);
        return m.data();
    }
    uint16_t memoId = 0; // set when the table becomes final (load, usePacked); 0 = no memo (values may still change)
    static uint16_t nextMemoId() {
        static std::atomic<unsigned> n{0};
        return (uint16_t)(++n % 65535 + 1);
    }
    u64 memoSlot(u32 b, u32 w, int ko, unsigned kind) const { // Fibonacci hashing
        const u64 h = ((u64)b << 32 | w) * 0x9E3779B97F4A7C15ULL ^ (u64)((ko + 2) | kind << 6 | (unsigned)memoId << 8) * 0xC2B2AE3D27D4EB4FULL;
        return h >> (64 - MEMOBITS);
    }
    template <class Fn>
    int memo(u32 b, u32 w, int ko, uint8_t kind, Fn &&compute) const {
        if (!memoId) return compute();
        Memo &e = memoTable()[memoSlot(b, w, ko, kind)];
        if (e.kind == kind && e.b == b && e.w == w && e.ko == ko && e.id == memoId) return e.v;
        const int v = compute();
        e.b = b, e.w = w, e.ko = (int8_t)ko, e.kind = kind, e.id = memoId, e.v = v;
        return v;
    }
    int W(u64 b, u64 wf, int ko) const {
        if (!packed) return get(index((u32)(b & REGION), (u32)(wf & REGION), ko));
        const u32 rb = (u32)(b & REGION), rw = (u32)(wf & REGION);
        return memo(rb, rw, ko, 1, [&] { return packedGet(rb, rw, ko); });
    }
    // Black to move: max over black's moves; stops once the value reaches `cut`.
    int evalB(u64 b, u64 wf, int ko, int cut, u64 &nLook) const {
        nLook++;
        int best = W(b, wf, -1); // pass
        if (ko < 0) best = std::min(best, level(margin(b, wf)));
        if (best >= cut) return best;
        stoneMoves(b, wf, ko, [&](u64 b2, u64 w2, int ko2) {
            nLook++;
            if (PAINT && ko2 >= 0 && (nbr(b2 & ~b) & fill(w2, WALL))) ko2 = -1;
            best = std::max(best, W(b2, w2, ko2));
            return best < cut;
        });
        return best;
    }
    // The largest W value of n region states, looked up in stages: each lookup is a chain of
    // dependent cache misses (offset, presX, blk, pval), so all the states take one step at a time,
    // each step prefetching what the next one reads; the misses of different states overlap. The
    // values are packedGet's exactly (and go through the memo like W's).
    int packedMax(int n, const u32 *bs, const u32 *ws, const int *kos) const {
        int best = 0, m = 0;
        u32 b[RC + 1], w[RC + 1];
        int ko[RC + 1], at[RC + 1];
        u64 x[RC + 1], y[RC + 1];
        Memo *mt = memoTable();
        Memo *me[RC + 1];
        for (int t = 0; t < n; t++) { // the memo first
            Memo &e = mt[memoSlot(bs[t], ws[t], kos[t], 1)];
            if (e.kind == 1 && e.b == bs[t] && e.w == ws[t] && e.ko == kos[t] && e.id == memoId) { best = std::max(best, e.v); continue; }
            me[m] = &e, at[m] = t, b[m] = bs[t], w[m] = ws[t], ko[m] = kos[t];
            canon(b[m], w[m], ko[m]);
            __builtin_prefetch(&offset[b[m]]);
            m++;
        }
        // x = the slot; then the presX pair (a ko state: its koDir bucket)
        for (int t = 0; t < m; t++) {
            x[t] = offset[b[t]] + _pext_u32(w[t], (u32)REGION & ~b[t]);
            if (ko[t] >= 0) {
                y[t] = (x[t] << 5 | (u64)ko[t]) >> koShift;
                if (y[t] + 1 < koDir.size()) __builtin_prefetch(&koDir[y[t]]);
            } else __builtin_prefetch(&presX[2 * (x[t] >> 12)]);
        }
        // y = the word's rank (or ~0: bottom); then its line. Ko states: looked up whole (rare).
        int v[RC + 1];
        for (int t = 0; t < m; t++) {
            v[t] = -1;
            if (ko[t] >= 0) { v[t] = koGet(x[t], ko[t]); continue; }
            const u64 wi = x[t] >> 6, j = wi >> 6, pw = presX[2 * j];
            if (!(pw >> (wi & 63) & 1)) { v[t] = 0; continue; }
            y[t] = presX[2 * j + 1] + __builtin_popcountll(pw & ((1ULL << (wi & 63)) - 1));
            __builtin_prefetch(&blk[8 * (y[t] / 7)]);
        }
        // the value's index; then its pval word
        for (int t = 0; t < m; t++) {
            if (v[t] >= 0) continue;
            const u64 r = y[t], *line = &blk[8 * (r / 7)], wd = line[1 + r % 7], slot = x[t];
            if (!(wd >> (slot & 63) & 1)) { v[t] = 0; continue; }
            u64 i = line[0] + __builtin_popcountll(wd & ((1ULL << (slot & 63)) - 1));
            for (u64 k = 0; k < r % 7; k++) i += __builtin_popcountll(line[1 + k]);
            y[t] = i;
            __builtin_prefetch(&pval[i / PER]);
        }
        for (int t = 0; t < m; t++) {
            if (v[t] < 0) v[t] = pget(pval, y[t]);
            const int u = at[t];
            Memo &e = *me[t];
            e.b = bs[u], e.w = ws[u], e.ko = (int8_t)kos[u], e.kind = 1, e.id = memoId, e.v = v[t];
            best = std::max(best, v[t]);
        }
        return best;
    }
    // The largest W after one of black's stone moves, -1 if black has none: no pass, and the ko
    // points as stoneMoves gives them (for the strip bounds, whose tables are ko master).
    int bestStone(u64 b, u64 wf, int ko) const {
        u32 bs[RC + 1], ws[RC + 1];
        int kos[RC + 1], k = 0;
        stoneMoves(b, wf, ko, [&](u64 b2, u64 w2, int ko2) {
            bs[k] = (u32)(b2 & REGION), ws[k] = (u32)(w2 & REGION), kos[k] = ko2, k++;
            return true;
        });
        if (!k) return -1;
        if (packed) return packedMax(k, bs, ws, kos);
        int best = 0;
        for (int t = 0; t < k; t++) best = std::max(best, W(bs[t], ws[t], kos[t]));
        return best;
    }
    int blackToMove(u64 b, u64 wf, int ko) const {
        auto compute = [&] {
            u64 n = 0;
            if (!packed) return evalB(b, wf, ko, top + 1, n);
            // evalB's value (no cut: every move), the lookups in stages
            int best = W(b, wf, -1); // pass
            if (ko < 0) best = std::min(best, level(margin(b, wf)));
            u32 bs[RC + 1], ws[RC + 1];
            int kos[RC + 1], k = 0;
            stoneMoves(b, wf, ko, [&](u64 b2, u64 w2, int ko2) {
                if (PAINT && ko2 >= 0 && (nbr(b2 & ~b) & fill(w2, WALL))) ko2 = -1;
                bs[k] = (u32)(b2 & REGION), ws[k] = (u32)(w2 & REGION), kos[k] = ko2, k++;
                return true;
            });
            return std::max(best, packedMax(k, bs, ws, kos));
        };
        if ((b & ~REGION) != 0 || (wf & ~REGION) != WALL) return compute(); // the memo knows region bits only
        return memo((u32)b, (u32)wf, ko, 2, compute);
    }
    // White to move: min over white's moves. rising: stop as soon as the result cannot exceed cur.
    // Contract tables (and KOMASTER plain ones): white is ko master. Under a ko white may play in the
    // other strip of the cut (a ko threat, which black answers there) and come back to the same
    // position without the ko, so a ko state is worth exactly the same board without it.
    int evalW(u64 b, u64 wf, int ko, int cur, bool rising, u64 &nLook) const {
        if (KOMASTER && ko >= 0) {
            nLook++;
            const int x = W(b, wf, -1);
            return rising ? std::max(x, cur) : std::min(x, cur);
        }
        int v = evalB(b, wf, -1, top + 1, nLook); // pass
        if (ko < 0) v = std::max(v, level(margin(b, wf)));
        if (rising ? v <= cur : v == 0) return rising ? cur : 0;
        stoneMoves(wf, b, ko, [&](u64 w2, u64 b2, int ko2) {
            if (PAINT && b2 != b) paint(w2, b & ~b2, ko2);
            if ((b2 & CFIX) != CFIX) v = 0; // white captured the contract stone (tier 0): the bottom
            else v = std::min(v, evalB(b2, w2, ko2, v, nLook));
            return rising ? v > cur : v > 0;
        });
        return rising ? std::max(v, cur) : std::min(v, cur);
    }
    // Mark every white-to-move state whose evaluation reads state (b, wf, ko).
    template <class Mark>
    static void predecessors(u64 b, u64 wf, int ko, Mark &&mark) {
        auto fromBlackState = [&](u64 pb, u64 pw, int pko) { // black to move here
            stoneUnmoves(pw, pb, pko, [&](u64 sw, u64 sb, int sko) { mark(sb, sw, sko); });
            if (pko < 0) { // white passed
                mark(pb, pw, -1);
                for (u64 k = koMask(pb, FULL & ~(pb | pw)); k; k &= k - 1) mark(pb, pw, __builtin_ctzll(k));
            }
        };
        stoneUnmoves(b, wf, ko, [&](u64 pb, u64 pw, int pko) { fromBlackState(pb, pw, pko); });
        if (ko < 0) { // black passed
            fromBlackState(b, wf, -1);
            for (u64 k = koMask(wf, FULL & ~(b | wf)); k; k &= k - 1) fromBlackState(b, wf, __builtin_ctzll(k));
        }
        if (KOMASTER && ko < 0) // ko master: the same board under a ko reads it (evalW)
            for (u64 k = koMask(b, FULL & ~(b | wf)); k; k &= k - 1) mark(b, wf, __builtin_ctzll(k));
    }

    struct SolveStats {
        int sweeps = 0;
        u64 evaluated = 0, changed = 0, marks = 0, lookups = 0;
        double seconds = 0;
    };
    // rising = true: the lower table (from the bottom level up). false: the upper table.
    // useDirty = false: plain sweeps over all states until nothing changes (for comparison).
    SolveStats solve(bool rising = true, bool useDirty = true) {
        if (thresholds.empty()) setExactThresholds();
        top = (int)thresholds.size();
        if (top > (int)VMASK) { fprintf(stderr, "WallTable: %d thresholds do not fit %d bits\n", top, BITS); std::abort(); }
        if (!nStates) buildIndex();
        if (verbose)
            printf("  memory: values %.1f GB (%d bits per state, %d per word), dirty bits %.1f GB\n",
                   (nStates / PER + 1) * 8 / 1e9, BITS, PER, (nStates / 64 + 1) * 8 / 1e9);
        auto t0   = std::chrono::steady_clock::now();
        auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
        u64 init = 0;
        for (int j = 0; j < PER; j++) init |= (u64)(rising ? 0 : top) << (BITS * j);
        val.assign(nStates / PER + 1, init);
        dirty.assign(nStates / 64 + 1, ~0ULL);
        SolveStats st;
        // PAINT: predecessors() does not know painted captures, so when the dirty sweeps run dry a
        // sweep over every state follows; the solve ends when such a full sweep changes nothing.
        bool fullSweep = true;
        while (true) {
            u64 ev = 0, ch = 0, mk = 0, lk = 0;
            const long long nb = 1LL << RC;
            std::atomic<u64> slotsDone{0};
            const u64 slotsAll = offset[nb], step = slotsAll / 20 + 1;
            const bool progress = verbose && nStates > 1000000000ULL;
#pragma omp parallel for schedule(dynamic, 64) reduction(+ : ev, ch, mk, lk)
            for (long long bl = 0; bl < nb; bl++) {
                u32 b = (u32)bl;
                if (!canonBlack(b)) continue;
                const Sym sb = stabB(b);
                u32 comp     = (u32)REGION & ~b;
                u64 base = offset[b], cnt = 1ULL << __builtin_popcount(comp), bi = boards.rank(base);
                for (u64 s = 0; s < cnt; s++) {
                    if (!boards.get(base + s)) continue;
                    u32 w  = _pdep_u32((u32)s, comp);
                    u64 wf = (u64)w | WALL;
                    auto one = [&](int ko, u64 idx) {
                        if (useDirty) {
                            u64 bit = 1ULL << (idx & 63);
                            if (!(__atomic_load_n(&dirty[idx >> 6], __ATOMIC_RELAXED) & bit)) return;
                            __atomic_fetch_and(&dirty[idx >> 6], ~bit, __ATOMIC_RELAXED);
                        }
                        ev++;
                        const u64 bf = (u64)b | BWALL;
                        int cur = get(idx), v = evalW(bf, wf, ko, cur, rising, lk);
                        if (v == cur) return;
                        put(idx, v);
                        ch++;
                        if (useDirty)
                            predecessors(bf, wf, ko, [&](u64 sb, u64 sw, int sko) {
                                u64 i = index((u32)(sb & REGION), (u32)(sw & REGION), sko);
                                __atomic_fetch_or(&dirty[i >> 6], 1ULL << (i & 63), __ATOMIC_RELAXED);
                                mk++;
                            });
                    };
                    one(-1, bi);
                    if (tier[0].get(bi)) {
                        const Sym st = sb == 1 ? (Sym)1 : stabW(w, sb);
                        for (u32 km = koPointsWhite(b, w, st); km; km &= km - 1) {
                            int k = __builtin_ctz(km);
                            one(k, index(b, w, k));
                        }
                    }
                    bi++;
                }
                if (progress) {
                    u64 before = slotsDone.fetch_add(cnt);
                    if (before / step != (before + cnt) / step)
#pragma omp critical(wallprogress)
                        printf("    sweep %d: %3.0f%% [%.0fs]\n", st.sweeps + 1, 100.0 * (before + cnt) / slotsAll, secs());
                }
            }
            st.sweeps++, st.evaluated += ev, st.changed += ch, st.marks += mk, st.lookups += lk;
            if (verbose)
                printf("  sweep %d: %llu evaluated (%.2f%%), %llu changed, %llu marks, %.1f lookups per evaluation [%.1fs]\n",
                       st.sweeps, ev, 100.0 * ev / nStates, ch, mk, ev ? (double)lk / ev : 0.0, secs());
            if (PAINT && useDirty) {
                if (fullSweep && ch == 0) break;
                fullSweep = ev == 0;
                if (fullSweep) std::fill(dirty.begin(), dirty.end(), ~0ULL);
                continue;
            }
            if (useDirty ? ev == 0 : ch == 0) break;
        }
        dirty.clear(), dirty.shrink_to_fit();
        st.seconds = secs();
        if (verbose)
            printf("  %s table done: %d sweeps, %llu evaluations (%.2f per state), %llu changes, %llu lookups [%.1fs]\n",
                   rising ? "lower" : "upper", st.sweeps, st.evaluated, (double)st.evaluated / nStates, st.changed,
                   st.lookups, st.seconds);
        return st;
    }
    // -------------------------------
    //          LIFE DEPTH
    // -------------------------------

    // "Black lives" (margin above the bottom) is a game of its own, so its depth can be computed
    // exactly: val becomes, per white-to-move state, the ROUND in which black's life is
    // established (0 = black gets nothing). Round 1: white has no legal stone and must pass with
    // black on the board. Round k: whatever white plays, black has a reply (or a pass) leading to a
    // state of a round below k. So a state of round k is alive within k white moves at best play
    // for both, and not sooner. Unlike solve(), a round only reads results of EARLIER rounds
    // (values written during the current round are ignored), which makes the rounds exact; a
    // state that ran into such a too-new value marks itself for the next round.
    struct LifeExample {
        int round;
        u32 b, w;
        int ko;
    };
    std::vector<u64> lifeRounds;          // states per round
    std::vector<LifeExample> lifeExamples; // a few states of every round
    // useDirty = false: every dead state is evaluated in every round (for comparison).
    //
    // passDepth = true: the distance to black's first safe pass instead. val must hold a solved
    // table (margins or life rounds: anything that is nonzero exactly for the living states).
    // A black-to-move position is SETTLED if black can pass and still live. The new value of a
    // living white-to-move state is the number of white stones, at best play, until black is
    // settled: 1 = after any white stone black can pass (or white has no stone); k = after some
    // white stone black is not settled and its best living stone leads to a state of value k-1.
    // So it counts the moves black really has to answer and stops where a life-and-death problem
    // would stop, without the played-out captures that follow. Dead states keep 0.
    static constexpr int UNSET = (int)VMASK; // living, not yet assigned (passDepth)
    static constexpr float PASS_TAG = 12345.0f;
    bool isPassDepth() const { return thresholds.size() == 2 && thresholds[1] == PASS_TAG; }
    u64 passUnassigned = 0; // must end up 0
    void solveLifeDepth(bool useDirty = true, int examplesPerRound = 12, bool passDepth = false) {
        if (!nStates) buildIndex();
        thresholds.assign(1, MINMARGIN + 0.5f);
        if (passDepth) thresholds.push_back(PASS_TAG);
        top = 1;
        if (verbose)
            printf("  memory: rounds %.1f GB (%d bits per state), dirty bits %.1f GB\n", (nStates / PER + 1) * 8 / 1e9, BITS,
                   (nStates / 64 + 1) * 8 / 1e9);
        auto t0   = std::chrono::steady_clock::now();
        auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
        if (passDepth) {
            if (val.size() != nStates / PER + 1) { fprintf(stderr, "WallTable: pass depth needs a loaded table\n"); std::abort(); }
#pragma omp parallel for schedule(static)
            for (long long wd = 0; wd < (long long)val.size(); wd++) // whole words: no races
                for (int j = 0; j < PER; j++)
                    if (val[wd] >> (BITS * j) & VMASK) val[wd] |= VMASK << (BITS * j);
        } else val.assign(nStates / PER + 1, 0);
        dirty.assign(nStates / 64 + 1, ~0ULL);
        lifeRounds.assign(1, 0);
        lifeExamples.clear();
        for (int round = 1;; round++) {
            if (round > (int)VMASK - (passDepth ? 1 : 0)) { fprintf(stderr, "WallTable: more than %d rounds, use more bits\n", (int)VMASK); std::abort(); }
            u64 ev = 0, ch = 0;
            const long long nb = 1LL << RC;
            std::atomic<u64> slotsDone{0};
            const u64 slotsAll = offset[nb], step = slotsAll / 20 + 1;
            const bool progress = verbose && nStates > 1000000000ULL;
#pragma omp parallel reduction(+ : ev, ch)
            {
                std::vector<LifeExample> loc;
                bool sawNew = false;
                // Alive by an earlier round? (A value of this round counts as not yet, and is noted.)
                auto aliveW = [&](u64 b, u64 wf, int ko) {
                    int d = get(index((u32)(b & REGION), (u32)(wf & REGION), ko));
                    if (d == round) sawNew = true;
                    return d > 0 && d < round;
                };
                auto aliveB = [&](u64 b, u64 wf, int ko) { // black to move
                    if ((b & CFIX) != CFIX) return false; // the contract stone was captured
                    bool alive;
                    if (passDepth) // settled: the pass lives (by the finished table, whatever the round)
                        alive = get(index((u32)(b & REGION), (u32)(wf & REGION), -1)) != 0 && (ko >= 0 || margin(b, wf) > MINMARGIN);
                    else alive = aliveW(b, wf, -1) && (ko >= 0 || margin(b, wf) > MINMARGIN);
                    if (!alive)
                        stoneMoves(b, wf, ko, [&](u64 b2, u64 w2, int ko2) {
                            alive = aliveW(b2, w2, ko2);
                            return !alive;
                        });
                    return alive;
                };
#pragma omp for schedule(dynamic, 64) nowait
                for (long long bl = 0; bl < nb; bl++) {
                    u32 b = (u32)bl;
                    if (!canonBlack(b)) continue;
                    const Sym sb = stabB(b);
                    u32 comp     = (u32)REGION & ~b;
                    u64 base = offset[b], cnt = 1ULL << __builtin_popcount(comp), bi = boards.rank(base);
                    for (u64 s = 0; s < cnt; s++) {
                        if (!boards.get(base + s)) continue;
                        u32 w  = _pdep_u32((u32)s, comp);
                        u64 wf = (u64)w | WALL;
                        auto one = [&](int ko, u64 idx) {
                            u64 bit = 1ULL << (idx & 63);
                            if (useDirty) {
                                if (!(__atomic_load_n(&dirty[idx >> 6], __ATOMIC_RELAXED) & bit)) return;
                                __atomic_fetch_and(&dirty[idx >> 6], ~bit, __ATOMIC_RELAXED);
                            }
                            if (passDepth ? get(idx) != UNSET : get(idx) != 0) return; // dead, or done already
                            ev++;
                            sawNew = false;
                            // White's pass, then every white stone: black must stay alive after each.
                            // (Pass depth: only white's stones count.)
                            const u64 bf = (u64)b | BWALL;
                            bool alive = passDepth || aliveB(bf, wf, -1) || (ko < 0 && margin(bf, wf) > MINMARGIN);
                            if (alive)
                                stoneMoves(wf, bf, ko, [&](u64 w2, u64 b2, int ko2) {
                                    alive = aliveB(b2, w2, ko2);
                                    return alive;
                                });
                            if (!alive) {
                                if (useDirty && sawNew) __atomic_fetch_or(&dirty[idx >> 6], bit, __ATOMIC_RELAXED);
                                return;
                            }
                            put(idx, round);
                            ch++;
                            if ((int)loc.size() < examplesPerRound) loc.push_back({round, b, w, ko});
                            if (useDirty)
                                predecessors(bf, wf, ko, [&](u64 sb, u64 sw, int sko) {
                                    u64 i = index((u32)(sb & REGION), (u32)(sw & REGION), sko);
                                    __atomic_fetch_or(&dirty[i >> 6], 1ULL << (i & 63), __ATOMIC_RELAXED);
                                });
                        };
                        one(-1, bi);
                        if (tier[0].get(bi)) {
                            const Sym st = sb == 1 ? (Sym)1 : stabW(w, sb);
                            for (u32 km = koPointsWhite(b, w, st); km; km &= km - 1) {
                                int k = __builtin_ctz(km);
                                one(k, index(b, w, k));
                            }
                        }
                        bi++;
                    }
                    if (progress) {
                        u64 before = slotsDone.fetch_add(cnt);
                        if (before / step != (before + cnt) / step)
#pragma omp critical(wallprogress)
                            printf("    round %d: %3.0f%% [%.0fs]\n", round, 100.0 * (before + cnt) / slotsAll, secs());
                    }
                }
#pragma omp critical(wallexamples)
                lifeExamples.insert(lifeExamples.end(), loc.begin(), loc.end());
            }
            lifeRounds.push_back(ch);
            if (verbose)
                printf("  round %d: %llu evaluated (%.2f%%), %llu states come alive [%.1fs]\n", round, ev, 100.0 * ev / nStates, ch,
                       secs());
            if (ch == 0) break;
        }
        dirty.clear(), dirty.shrink_to_fit();
        lifeRounds.pop_back(); // the empty last round
        passUnassigned = 0;
        if (passDepth) {
            u64 left = 0;
#pragma omp parallel for schedule(static) reduction(+ : left)
            for (long long i = 0; i < (long long)nStates; i++) left += get(i) == UNSET;
            passUnassigned = left;
        }
        // Keep a few examples per round, the same ones whatever the thread count.
        std::sort(lifeExamples.begin(), lifeExamples.end(), [](const LifeExample &x, const LifeExample &y) {
            return x.round != y.round ? x.round < y.round : x.b != y.b ? x.b < y.b : x.w != y.w ? x.w < y.w : x.ko < y.ko;
        });
        std::vector<LifeExample> kept;
        int run = 0;
        for (size_t i = 0; i < lifeExamples.size(); i++) {
            run = (i && lifeExamples[i].round == lifeExamples[i - 1].round) ? run + 1 : 0;
            if (run < examplesPerRound) kept.push_back(lifeExamples[i]);
        }
        lifeExamples.swap(kept);
    }

    std::vector<u64> histogram() const {
        std::vector<u64> h(top + 1, 0);
#pragma omp parallel
        {
            std::vector<u64> loc(top + 1, 0);
#pragma omp for schedule(static) nowait
            for (long long i = 0; i < (long long)nStates; i++) loc[get(i)]++;
#pragma omp critical
            for (int v = 0; v <= top; v++) h[v] += loc[v];
        }
        return h;
    }

    // -------------------------------
    //         PACKED TABLE
    // -------------------------------
    // The form the tables are dumped and used in. Level 0 (the bottom: black dead, or the contract
    // stone lost) is most states, and is not stored. In the dump (unchanged format):
    //   pres:  one bit per 64-slot word: has the word a board above the bottom;
    //   words: those words only, slot bits = board above the bottom;
    //   pval:  their levels, in slot order;
    //   koKey / kval: the ko states above the bottom, sorted by slot << 5 | ko point.
    // In memory, laid out for few cache misses per lookup:
    //   presX: for every pres word the pair (its bits, the number of words before it): 16 bytes;
    //   blk:   the words, 7 per 64-byte line after a base (the number of living boards before the
    //          line): blk[8 q] = base, blk[8 q + 1 + j] = word 7 q + j;
    //   koDir: koDir[k] = the first ko state with key >> koShift >= k (about 8 keys per bucket).
    // A lookup reads offset[b], one pair, one line and one pval word: four cache misses at most
    // (a ko state: offset[b], koDir, a line or two of koKey, kval). Nothing else is needed.
    bool packed = false;
    std::vector<u64> presX, pval, koKey, kval, koDir;
    BigArr blk;
    u64 nWords = 0, nAlive = 0;
    int koShift = 0;
    bool havePacked() const { return !presX.empty(); }
    u64 &wordRef(u64 r) { return blk[8 * (r / 7) + 1 + r % 7]; }
    u64 wordAt(u64 r) const { return blk[8 * (r / 7) + 1 + r % 7]; }
    static int pget(const std::vector<u64> &v, u64 i) { return (int)(v[i / PER] >> (BITS * (i % PER)) & VMASK); }
    static void pput(std::vector<u64> &v, u64 i, int x) { // threads write different states of a word
        __atomic_fetch_or(&v[i / PER], (u64)x << (BITS * (i % PER)), __ATOMIC_RELAXED);
    }
    // The ranks: presX's word counts, blk's bases, the ko directory; and huge pages for the arrays.
    void packedRanks() {
        u64 c = 0;
        for (size_t j = 0; j < presX.size() / 2; j++) presX[2 * j + 1] = c, c += __builtin_popcountll(presX[2 * j]);
        if (c != nWords) { fprintf(stderr, "WallTable: packed table inconsistent (%llu words, %llu expected)\n", c, nWords); std::abort(); }
        c = 0;
        for (u64 q = 0; 7 * q < nWords; q++) {
            blk[8 * q] = c;
            for (u64 j = 0; j < 7 && 7 * q + j < nWords; j++) c += __builtin_popcountll(blk[8 * q + 1 + j]);
        }
        koShift = 0;
        koDir.clear();
        if (!koKey.empty()) {
            const u64 want = koKey.size() / 8 + 1;
            while ((koKey.back() >> koShift) + 1 > want) koShift++;
            const u64 nb = (koKey.back() >> koShift) + 2;
            koDir.assign(nb + 1, 0);
            u64 i = 0;
            for (u64 k = 0; k <= nb; k++) {
                while (i < koKey.size() && (koKey[i] >> koShift) < k) i++;
                koDir[k] = i;
            }
        }
        for (auto *v : {&offset, &presX, &pval, &koKey, &kval, &koDir}) adviseHuge(v->data(), v->size() * 8);
    }
    int slotGet(u64 slot) const { // the level of a non-ko slot
        const u64 wi = slot >> 6, j = wi >> 6, pw = presX[2 * j];
        if (!(pw >> (wi & 63) & 1)) return 0;
        const u64 r = presX[2 * j + 1] + __builtin_popcountll(pw & ((1ULL << (wi & 63)) - 1));
        const u64 *line = &blk[8 * (r / 7)];
        const u64 wd = line[1 + r % 7];
        if (!(wd >> (slot & 63) & 1)) return 0;
        u64 i = line[0] + __builtin_popcountll(wd & ((1ULL << (slot & 63)) - 1));
        for (u64 k = 0; k < r % 7; k++) i += __builtin_popcountll(line[1 + k]);
        return pget(pval, i);
    }
    int koGet(u64 slot, int ko) const {
        const u64 key = slot << 5 | (u64)ko, k = key >> koShift;
        if (k + 1 >= koDir.size()) return 0;
        const auto lo = koKey.begin() + (long long)koDir[k], hi = koKey.begin() + (long long)koDir[k + 1];
        const auto it = std::lower_bound(lo, hi, key);
        return it != hi && *it == key ? pget(kval, (u64)(it - koKey.begin())) : 0;
    }
    int packedGet(u32 b, u32 w, int ko) const {
        canon(b, w, ko);
        const u64 slot = offset[b] + _pext_u32(w, (u32)REGION & ~b);
        return ko >= 0 ? koGet(slot, ko) : slotGet(slot);
    }
    // Dense values (after a solve) -> packed. Keeps the dense table.
    void pack() {
        const long long nb = 1LL << RC;
        const u64 n64      = offset[nb] / 64 + 1; // 64-slot words
        presX.assign(2 * (n64 / 64 + 1), 0);
        // Pass 1: which words have a living board; how many living boards each black mask has.
        std::vector<u64> alive(nb + 1, 0);
        walkMasks([&](u32 b, u32 w, u64 bi, Sym, u64 &n) {
            if (!get(bi)) return;
            const u64 slot = offset[b] + _pext_u32(w, (u32)REGION & ~b);
            __atomic_fetch_or(&presX[2 * (slot >> 12)], 1ULL << (slot >> 6 & 63), __ATOMIC_RELAXED);
            n++;
        }, alive);
        u64 run = 0;
        for (long long b = 0; b <= nb; b++) { u64 x = alive[b]; alive[b] = run, run += x; }
        nAlive = run;
        u64 nw = 0;
        for (size_t j = 0; j < presX.size() / 2; j++) presX[2 * j + 1] = nw, nw += __builtin_popcountll(presX[2 * j]);
        nWords = nw;
        blk.assign(8 * (nWords / 7 + 1));
        pval.assign(nAlive / PER + 1, 0);
        // Pass 2: the word bits and the values, in slot order (masks are in slot order).
        std::vector<u64> none(nb + 1, 0);
        walkMasks([&](u32 b, u32 w, u64 bi, Sym, u64 &n) {
            const int v = get(bi);
            if (!v) return;
            const u64 slot = offset[b] + _pext_u32(w, (u32)REGION & ~b), wi = slot >> 6;
            const u64 r = presX[2 * (wi >> 6) + 1] + __builtin_popcountll(presX[2 * (wi >> 6)] & ((1ULL << (wi & 63)) - 1));
            __atomic_fetch_or(&wordRef(r), 1ULL << (slot & 63), __ATOMIC_RELAXED);
            pput(pval, alive[b] + n++, v);
        }, none);
        // Ko states above the bottom: counted per mask, then written in key order (slot order, then
        // ko point), so no sorting.
        std::vector<u64> kos(nb + 1, 0);
        walkMasks([&](u32 b, u32 w, u64, Sym st, u64 &n) {
            for (u32 km = koPointsWhite(b, w, st); km; km &= km - 1) n += get(index(b, w, __builtin_ctz(km))) != 0;
        }, kos);
        run = 0;
        for (long long b = 0; b <= nb; b++) { u64 x = kos[b]; kos[b] = run, run += x; }
        koKey.assign(run, 0), kval.assign(run / PER + 1, 0);
        walkMasks([&](u32 b, u32 w, u64, Sym st, u64 &n) {
            const u64 slot = offset[b] + _pext_u32(w, (u32)REGION & ~b);
            for (u32 km = koPointsWhite(b, w, st); km; km &= km - 1) {
                const int k = __builtin_ctz(km), v = get(index(b, w, k));
                if (v) koKey[kos[b] + n] = slot << 5 | (u64)k, pput(kval, kos[b] + n, v), n++;
            }
        }, none);
        packedRanks();
    }
    // Every state looked up in the packed table, against the dense one: the number that differ.
    u64 checkPacked() const {
        std::atomic<u64> bad{0};
        walk([&](u32 b, u32 w, u64 bi, Sym st) {
            u64 x = 0;
            for (int g = 0; g < NG; g++) { // every orientation of the same states
                const u32 gb = apply(g, b), gw = apply(g, w);
                x += get(bi) != packedGet(gb, gw, -1);
                for (u32 km = koPointsWhite(b, w, st); km; km &= km - 1) {
                    const int k = __builtin_ctz(km);
                    x += get(index(b, w, k)) != packedGet(gb, gw, cellOf(g, k));
                }
            }
            if (x) bad += x;
        });
        return bad;
    }
    // After a solve in memory: pack, and look up in the packed table from now on (as from a dump).
    void usePacked() {
        pack();
        packed = true, memoId = nextMemoId();
        val.clear(), val.shrink_to_fit();
    }
    // Packed -> dense values and the full index (for the generator's own uses of a dumped table).
    void unpack() {
        if (!nStates || boards.words.empty()) buildIndex();
        val.assign(nStates / PER + 1, 0);
        walk([&](u32 b, u32 w, u64 bi, Sym st) {
            put(bi, packedGet(b, w, -1));
            for (u32 km = koPointsWhite(b, w, st); km; km &= km - 1) {
                const int k = __builtin_ctz(km);
                put(index(b, w, k), packedGet(b, w, k));
            }
        });
        packed = false, memoId = 0; // the values may change again: no memo
    }
    size_t packedBytes() const {
        return (presX.size() + blk.size() + pval.size() + koKey.size() + kval.size() + koDir.size() + offset.size()) * 8;
    }

    // Dump (packed): 64-byte header ("WALLPAK1", u32 M, N, bits, thresholds, u64 living boards,
    // living words, living ko states, the contract tag (0 without a contract stone)), the thresholds
    // as floats, then pres, words, pval, koKey, kval. The ranks are rebuilt on load.
    // Bit 16: painted; bit 17: a ko-master PLAIN table (contract tables are always ko master).
    static constexpr u64 CONTRACT_TAG = (CT < 0 ? 0 : (u64)(CT + 1) | (u64)(TIER + 1) << 8) | (u64)PAINT << 16 |
                                        (u64)(CT < 0 && KOMASTER) << 17 | (u64)(FR == 0) << 18;
    struct DumpHeader { char magic[8]; u32 m, n, bits, nt; u64 nAlive, nWords, nKoAlive, tag; };
    static_assert(sizeof(DumpHeader) == 56);
    // Dense dump (for full boards, where nearly every state is above the bottom and packing saves
    // nothing): 64-byte header ("WALLDNS1", u32 M, N, bits, thresholds, u64 states, tag, 0, 0), the
    // thresholds (floats), then the value words as in memory (PER levels of BITS bits per word, in
    // state order). The index is rebuilt on load (it depends only on the board and the layout).
    struct DenseHeader { char magic[8]; u32 m, n, bits, nt; u64 nStates, tag, pad[2]; };
    static_assert(sizeof(DenseHeader) == 56);
    bool dumpDense(const char *path) const {
        FILE *f = fopen(path, "wb");
        if (!f) { perror(path); return false; }
        DenseHeader h = {{'W', 'A', 'L', 'L', 'D', 'N', 'S', '1'}, (u32)M, (u32)N, (u32)BITS, (u32)thresholds.size(), nStates,
                         CONTRACT_TAG, {0, 0}};
        bool ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(thresholds.data(), sizeof(float), thresholds.size(), f) == thresholds.size();
        for (u64 i = 0; ok && i < val.size(); i += 1u << 24) { // 128 MB at a time
            const u64 k = std::min<u64>(val.size() - i, 1u << 24);
            ok = fwrite(&val[i], 8, k, f) == k;
        }
        if (!ok) perror(path);
        ok = fclose(f) == 0 && ok;
        return ok;
    }
    bool loadDense(const char *path) {
        if (!nStates) buildIndex();
        FILE *f = fopen(path, "rb");
        if (!f) { perror(path); return false; }
        DenseHeader h;
        bool ok = fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, "WALLDNS1", 8) && h.m == (u32)M && h.n == (u32)N &&
                  h.bits == (u32)BITS && h.nt <= VMASK && h.nStates == nStates && h.tag == CONTRACT_TAG;
        if (ok) {
            thresholds.resize(h.nt), top = (int)h.nt;
            ok = fread(thresholds.data(), sizeof(float), h.nt, f) == h.nt;
            val.assign(nStates / PER + 1, 0);
            for (u64 i = 0; ok && i < val.size(); i += 1u << 24) {
                const u64 k = std::min<u64>(val.size() - i, 1u << 24);
                ok = fread(&val[i], 8, k, f) == k;
            }
            ok = ok && fgetc(f) == EOF;
        }
        if (!ok) fprintf(stderr, "%s: not a dense dump of this table, or truncated\n", path);
        fclose(f);
        return ok;
    }
    bool dump(const char *path) {
        if (!packed && !havePacked()) pack();
        FILE *f = fopen(path, "wb");
        if (!f) { perror(path); return false; }
        DumpHeader h = {{'W', 'A', 'L', 'L', 'P', 'A', 'K', '1'}, (u32)M, (u32)N, (u32)BITS, (u32)thresholds.size(), nAlive,
                        nWords, koKey.size(), CONTRACT_TAG};
        auto put = [&](const std::vector<u64> &v) { return fwrite(v.data(), 8, v.size(), f) == v.size(); };
        // pres and words from the in-memory layout, in pieces
        auto putFrom = [&](u64 n, auto &&at) {
            std::vector<u64> buf;
            for (u64 i = 0; i < n;) {
                buf.clear();
                for (; i < n && buf.size() < (1u << 20); i++) buf.push_back(at(i));
                if (fwrite(buf.data(), 8, buf.size(), f) != buf.size()) return false;
            }
            return true;
        };
        bool ok = fwrite(&h, sizeof h, 1, f) == 1 &&
                  fwrite(thresholds.data(), sizeof(float), thresholds.size(), f) == thresholds.size() &&
                  putFrom(presX.size() / 2, [&](u64 j) { return presX[2 * j]; }) && putFrom(nWords, [&](u64 r) { return wordAt(r); }) &&
                  put(pval) && put(koKey) && put(kval);
        if (!ok) perror(path);
        fclose(f);
        return ok;
    }
    // Read a dump: the packed table, ready for lookups (W); unpack() for the dense one.
    bool load(const char *path) {
        FILE *f = fopen(path, "rb");
        if (!f) { perror(path); return false; }
        DumpHeader h;
        const u64 slots = buildOffsets();
        bool ok = fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, "WALLPAK1", 8) && h.m == (u32)M && h.n == (u32)N &&
                  h.bits == (u32)BITS && h.nt <= VMASK && h.tag == CONTRACT_TAG;
        auto get = [&](std::vector<u64> &v, u64 n) { v.resize(n); return fread(v.data(), 8, n, f) == n; };
        // pres and words into the in-memory layout, in pieces
        auto getInto = [&](u64 n, auto &&at) {
            std::vector<u64> buf(1u << 20);
            for (u64 i = 0; i < n;) {
                const u64 k = std::min<u64>(n - i, buf.size());
                if (fread(buf.data(), 8, k, f) != k) return false;
                for (u64 t = 0; t < k; t++, i++) at(i) = buf[t];
            }
            return true;
        };
        if (ok) {
            thresholds.resize(h.nt), top = (int)h.nt, nAlive = h.nAlive, nWords = h.nWords;
            const u64 nPres = (slots / 64 + 1) / 64 + 1;
            presX.assign(2 * nPres, 0), blk.assign(8 * (nWords / 7 + 1));
            ok = fread(thresholds.data(), sizeof(float), h.nt, f) == h.nt && getInto(nPres, [&](u64 j) -> u64 & { return presX[2 * j]; }) &&
                 getInto(nWords, [&](u64 r) -> u64 & { return wordRef(r); }) && get(pval, h.nAlive / PER + 1) && get(koKey, h.nKoAlive) &&
                 get(kval, h.nKoAlive / PER + 1);
            ok = ok && fgetc(f) == EOF;
        }
        // Dumps before 2026-10-25 counted the whole table board (the wall too) in the score, so their
        // labels are shifted by a constant; the levels are the same. Exact and depth tables get their
        // labels from the levels' meaning; a coarse table (-q) keeps the ones in the file.
        if (ok && h.nt == (u32)(MAXMARGIN - MINMARGIN)) setExactThresholds();
        if (ok && (h.nt == 1 || isPassDepth())) thresholds[0] = MINMARGIN + 0.5f; // life / pass depth: the bottom
        if (!ok) fprintf(stderr, "%s: not a packed table for this board / bit width / contract stone, or truncated\n", path);
        fclose(f);
        if (ok) packedRanks(), packed = true, memoId = nextMemoId();
        return ok;
    }
};

// The full board as a table: no frame, the region is the whole board, so the table is the game
// itself, solved for every komi at once (white-to-move states stored; black to move is one ply).
// By the colour swap (black <-> white, the player to move too, komi negated), white's guaranteed
// margin in a state is black's in the swapped state: so this one table gives both bounds.
template <int M, int N, int BITS = 6>
using BoardTable = WallTable<M, N, BITS, -1, 0, 0, 0, 0>;
