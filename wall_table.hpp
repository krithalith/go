#pragma once
// ============================================================================
// WallTable<M, N>: the "region + wall" subgame, solved for every komi at once.
//
// Board: MxN. The last two rows hold a fixed WHITE wall (row M-2 full, row M-1
// full except its two corners, the wall's eyes); only the (M-2)xN region above
// it is played in. Rules are RefGameMarkov's, with one
// restriction: white never fills an eye of the wall (black cannot: suicide).
//
// Stored: one value per WHITE-to-move state (region board, ko point or none),
// modulo the left-right mirror. The value is black's guaranteed margin
// (black area - white area, whole board) as a LEVEL: the number of komi
// thresholds it exceeds. With thresholds k_0 < k_1 < ... a level v means
// "black wins at every komi k_j with j < v". By default there is a threshold
// between every two integers, so the level is the exact margin + C.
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
#include <vector>
#include <immintrin.h>
#ifdef _OPENMP
#include <omp.h>
#include <utility>
#endif

template <int M_, int N_, int BITS_ = 6>
struct WallTable {
    using u64 = unsigned long long;
    using u32 = uint32_t;
    using u8  = uint8_t;
    static constexpr int M = M_, N = N_, C = M * N, RC = (M - 2) * N;
    static_assert(M >= 3 && N >= 3 && C <= 64 && RC <= 30, "WallTable: board must fit 64 bits, region 30");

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
    static constexpr u64 WALL = (ROWBITS << ((M - 2) * N)) | ((ROWBITS & ~1ULL & ~(1ULL << (N - 1))) << ((M - 1) * N));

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
    // Black's area minus white's area.
    static int margin(u64 b, u64 w) {
        u64 e = FULL & ~(b | w);
        return __builtin_popcountll(b) - __builtin_popcountll(w) + __builtin_popcountll(fill(e, nbr(b))) -
               __builtin_popcountll(fill(e, nbr(w)));
    }
    // The mover's stone moves (region only): f(own', opp', ko') returns false to stop.
    template <class F>
    static void stoneMoves(u64 own, u64 opp, int ko, F &&f) {
        u64 e = FULL & ~(own | opp), cand = e & REGION;
        if (ko >= 0) cand &= ~(1ULL << ko);
        for (; cand; cand &= cand - 1) {
            u64 x = cand & -cand, own2 = own | x, e2 = e & ~x;
            u64 dead = opp & ~withLiberty(opp, e2);
            u64 opp2 = opp & ~dead, e3 = e2 | dead;
            if ((withLiberty(own2, e3) & x) == 0) continue; // suicide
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
        for (u64 xs = qs & REGION; xs; xs &= xs - 1) {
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

    static u32 flip(u32 s) { // left-right mirror of a region mask
        static const auto tbl = [] {
            std::vector<u32> t(4 * 256);
            for (int byte = 0; byte < 4; byte++)
                for (int v = 0; v < 256; v++) {
                    u32 out = 0;
                    for (int bit = 0; bit < 8; bit++) {
                        int c = byte * 8 + bit;
                        if ((v >> bit & 1) && c < RC) out |= 1u << ((c / N) * N + (N - 1 - c % N));
                    }
                    t[byte * 256 + v] = out;
                }
            return t;
        }();
        return tbl[s & 255] | tbl[256 + ((s >> 8) & 255)] | tbl[512 + ((s >> 16) & 255)] | tbl[768 + (s >> 24)];
    }
    static int flipCell(int c) { return (c / N) * N + (N - 1 - c % N); }
    // Canonical form of (b, w, ko), region masks. Returns true if the board is its own mirror.
    static bool canon(u32 &b, u32 &w, int &ko) {
        u32 fb = flip(b);
        if (fb < b) { b = fb, w = flip(w); if (ko >= 0) ko = flipCell(ko); return false; }
        if (fb > b) return false;
        u32 fw = flip(w);
        if (fw < w) { w = fw; if (ko >= 0) ko = flipCell(ko); return false; }
        if (fw > w) return false;
        if (ko >= 0) ko = std::min(ko, flipCell(ko));
        return true;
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

    static bool canonBlack(u32 b) { return flip(b) >= b; }
    // White-to-move ko points of a board, one per symmetry class.
    static u32 koPointsWhite(u32 b, u32 w, bool sym) {
        u64 wf = (u64)w | WALL;
        u32 km = (u32)koMask(b, FULL & ~((u64)b | wf));
        if (sym)
            for (u32 t = km; t; t &= t - 1) {
                int c = __builtin_ctz(t);
                if (flipCell(c) < c) km &= ~(1u << c);
            }
        return km;
    }
    u64 boardIndex(u32 b, u32 w) const { return boards.rank(offset[b] + _pext_u32(w, (u32)REGION & ~b)); }
    // Index of the white-to-move state (any orientation).
    u64 index(u32 b, u32 w, int ko) const {
        bool sym = canon(b, w, ko);
        u64 bi   = boardIndex(b, w);
        if (ko < 0) return bi;
        u32 km = koPointsWhite(b, w, sym);
        int j  = __builtin_popcount(km & ((1u << ko) - 1));
        u64 p  = bi;
        for (int t = 0; t < j; t++) p = tier[t].rank(p);
        return nBoards + tierBase[j] + tier[j].rank(p);
    }

    // All canonical boards, in parallel over black masks: f(b, w, boardIndex, sym).
    template <class F>
    void walk(F &&f) const {
        const long long nb = 1LL << RC;
#pragma omp parallel for schedule(dynamic, 64)
        for (long long bl = 0; bl < nb; bl++) {
            u32 b = (u32)bl;
            if (!canonBlack(b)) continue;
            bool bSym = flip(b) == b;
            u32 comp  = (u32)REGION & ~b;
            u64 base = offset[b], cnt = 1ULL << __builtin_popcount(comp), bi = boards.rank(base);
            for (u64 s = 0; s < cnt; s++) {
                if (!boards.get(base + s)) continue;
                u32 w = _pdep_u32((u32)s, comp);
                f(b, w, bi, bSym && flip(w) == w);
                bi++;
            }
        }
    }

    void buildIndex() {
        auto t0   = std::chrono::steady_clock::now();
        auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
        const long long nb = 1LL << RC;
        offset.assign((size_t)nb + 1, 0);
        u64 slots = 0;
        for (long long b = 0; b < nb; b++) {
            offset[b] = slots;
            if (canonBlack((u32)b)) slots += 1ULL << __builtin_popcount((u32)REGION & ~(u32)b);
        }
        offset[nb] = slots;
        boards.resize(slots);
#pragma omp parallel for schedule(dynamic, 64)
        for (long long bl = 0; bl < nb; bl++) {
            u32 b = (u32)bl;
            if (!canonBlack(b)) continue;
            bool bSym = flip(b) == b;
            u32 comp  = (u32)REGION & ~b;
            u64 cnt   = 1ULL << __builtin_popcount(comp);
            for (u64 s = 0; s < cnt; s++) {
                u32 w = _pdep_u32((u32)s, comp);
                if (bSym && flip(w) < w) continue;
                if (legal(b, (u64)w | WALL)) boards.setAtomic(offset[b] + s);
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
            auto body = [&](u32 b, u32 w, u64 bi, bool sym) {
                int c = __builtin_popcount(koPointsWhite(b, w, sym));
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
                bool bSym = flip(b) == b;
                u32 comp  = (u32)REGION & ~b;
                u64 base = offset[b], cnt = 1ULL << __builtin_popcount(comp), bi = boards.rank(base);
                for (u64 s = 0; s < cnt; s++) {
                    if (!boards.get(base + s)) continue;
                    u32 w = _pdep_u32((u32)s, comp);
                    body(b, w, bi, bSym && flip(w) == w);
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

    // Default: a threshold between every two possible margins, level = margin + C. The margin
    // lies between -C (white owns everything) and MAXMARGIN (black owns the whole region).
    static constexpr int MAXMARGIN = 2 * RC - C;
    void setExactThresholds() {
        thresholds.clear();
        for (int m = -C; m < MAXMARGIN; m++) thresholds.push_back(m + 0.5f);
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
        if (thresholds.size() == (size_t)(MAXMARGIN + C)) { // exact table: outside the range of margins
            if (komi > MAXMARGIN) return false;
            if (komi < -C) return true;
        }
        fprintf(stderr, "WallTable: komi %.1f is not a threshold of this table\n", komi);
        std::abort();
    }

    int W(u64 b, u64 wf, int ko) const { return get(index((u32)b, (u32)(wf & REGION), ko)); }
    // Black to move: max over black's moves; stops once the value reaches `cut`.
    int evalB(u64 b, u64 wf, int ko, int cut, u64 &nLook) const {
        nLook++;
        int best = W(b, wf, -1); // pass
        if (ko < 0) best = std::min(best, level(margin(b, wf)));
        if (best >= cut) return best;
        stoneMoves(b, wf, ko, [&](u64 b2, u64 w2, int ko2) {
            nLook++;
            best = std::max(best, W(b2, w2, ko2));
            return best < cut;
        });
        return best;
    }
    int blackToMove(u64 b, u64 wf, int ko) const {
        u64 n = 0;
        return evalB(b, wf, ko, top + 1, n);
    }
    // White to move: min over white's moves. rising: stop as soon as the result cannot exceed cur.
    int evalW(u64 b, u64 wf, int ko, int cur, bool rising, u64 &nLook) const {
        int v = evalB(b, wf, -1, top + 1, nLook); // pass
        if (ko < 0) v = std::max(v, level(margin(b, wf)));
        if (rising ? v <= cur : v == 0) return rising ? cur : 0;
        stoneMoves(wf, b, ko, [&](u64 w2, u64 b2, int ko2) {
            v = std::min(v, evalB(b2, w2, ko2, v, nLook));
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
    }

    struct SolveStats {
        int sweeps = 0;
        u64 evaluated = 0, changed = 0, marks = 0, lookups = 0;
        double seconds = 0;
    };
    // rising = true: the lower table (from the bottom level up). false: the upper table.
    // useDirty = false: plain sweeps over all states until nothing changes (for comparison).
    // resume: keep the loaded values (an unfinished table from a checkpoint) and go on from there;
    // every state is evaluated again once. Any snapshot of a rising solve is a valid start.
    // checkpointPath / checkpointEvery: dump the values after every so many sweeps.
    const char *checkpointPath = nullptr;
    int checkpointEvery        = 0;
    SolveStats solve(bool rising = true, bool useDirty = true, bool resume = false) {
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
        if (!resume) val.assign(nStates / PER + 1, init);
        dirty.assign(nStates / 64 + 1, ~0ULL);
        SolveStats st;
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
                bool bSym = flip(b) == b;
                u32 comp  = (u32)REGION & ~b;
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
                        int cur = get(idx), v = evalW(b, wf, ko, cur, rising, lk);
                        if (v == cur) return;
                        put(idx, v);
                        ch++;
                        if (useDirty)
                            predecessors(b, wf, ko, [&](u64 sb, u64 sw, int sko) {
                                u64 i = index((u32)sb, (u32)(sw & REGION), sko);
                                __atomic_fetch_or(&dirty[i >> 6], 1ULL << (i & 63), __ATOMIC_RELAXED);
                                mk++;
                            });
                    };
                    one(-1, bi);
                    if (tier[0].get(bi)) {
                        bool sym = bSym && flip(w) == w;
                        for (u32 km = koPointsWhite(b, w, sym); km; km &= km - 1) {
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
            if (useDirty ? ev == 0 : ch == 0) break;
            if (checkpointPath && checkpointEvery > 0 && st.sweeps % checkpointEvery == 0) {
                bool ok = dump(checkpointPath);
                if (verbose) printf("  checkpoint %s %s [%.1fs]\n", checkpointPath, ok ? "written" : "FAILED", secs());
            }
        }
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
        thresholds.assign(1, -C + 0.5f);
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
                    int d = get(index((u32)b, (u32)(wf & REGION), ko));
                    if (d == round) sawNew = true;
                    return d > 0 && d < round;
                };
                auto aliveB = [&](u64 b, u64 wf, int ko) { // black to move
                    bool alive;
                    if (passDepth) // settled: the pass lives (by the finished table, whatever the round)
                        alive = get(index((u32)b, (u32)(wf & REGION), -1)) != 0 && (ko >= 0 || margin(b, wf) > -C);
                    else alive = aliveW(b, wf, -1) && (ko >= 0 || margin(b, wf) > -C);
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
                    bool bSym = flip(b) == b;
                    u32 comp  = (u32)REGION & ~b;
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
                            bool alive = passDepth || aliveB(b, wf, -1) || (ko < 0 && margin(b, wf) > -C);
                            if (alive)
                                stoneMoves(wf, b, ko, [&](u64 w2, u64 b2, int ko2) {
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
                                predecessors(b, wf, ko, [&](u64 sb, u64 sw, int sko) {
                                    u64 i = index((u32)sb, (u32)(sw & REGION), sko);
                                    __atomic_fetch_or(&dirty[i >> 6], 1ULL << (i & 63), __ATOMIC_RELAXED);
                                });
                        };
                        one(-1, bi);
                        if (tier[0].get(bi)) {
                            bool sym = bSym && flip(w) == w;
                            for (u32 km = koPointsWhite(b, w, sym); km; km &= km - 1) {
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
            if (checkpointPath && checkpointEvery > 0 && round % checkpointEvery == 0) dump(checkpointPath);
        }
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

    // Dump: 64-byte header ("WALLTAB1", u32 M, N, bits, thresholds, u64 nBoards, nStates, nKo, 16 bytes
    // zero), the thresholds as floats, then the packed value words. State order = index().
    bool dump(const char *path) const {
        FILE *f = fopen(path, "wb");
        if (!f) { perror(path); return false; }
        struct { char magic[8]; u32 m, n, bits, nt; u64 nb, ns, nk, pad[2]; } h = {
            {'W', 'A', 'L', 'L', 'T', 'A', 'B', '1'}, (u32)M, (u32)N, (u32)BITS, (u32)thresholds.size(), nBoards, nStates, nKo, {0, 0}};
        bool ok = fwrite(&h, sizeof h, 1, f) == 1 &&
                  fwrite(thresholds.data(), sizeof(float), thresholds.size(), f) == thresholds.size() &&
                  fwrite(val.data(), 8, val.size(), f) == val.size();
        if (!ok) perror(path);
        fclose(f);
        return ok;
    }
    // Build the index and read a dump (instead of solve()).
    bool load(const char *path) {
        if (!nStates) buildIndex();
        FILE *f = fopen(path, "rb");
        if (!f) { perror(path); return false; }
        struct { char magic[8]; u32 m, n, bits, nt; u64 nb, ns, nk, pad[2]; } h;
        bool ok = fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, "WALLTAB1", 8) && h.m == (u32)M && h.n == (u32)N &&
                  h.bits == (u32)BITS && h.nb == nBoards && h.ns == nStates && h.nk == nKo && h.nt <= VMASK;
        if (ok) {
            thresholds.resize(h.nt), val.resize(nStates / PER + 1), top = (int)h.nt;
            ok = fread(thresholds.data(), sizeof(float), h.nt, f) == h.nt && fread(val.data(), 8, val.size(), f) == val.size();
        }
        if (!ok) fprintf(stderr, "%s: not a table for this board / bit width, or truncated\n", path);
        fclose(f);
        return ok;
    }
};