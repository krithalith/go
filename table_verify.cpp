// Checks a table without trusting how it was solved or how it is stored: a full board (a
// board_values -d dump, -DBOARD) or a wall table (a wall_table -d dump: plain, ko master or
// contract, built with the same -D options). It proves the table is the least fixpoint of the
// game's one-ply rule: every value is black's guaranteed margin by a FORCED FINITE line of play,
// for every komi.
//   g++ -std=c++20 -O3 -march=native -fopenmp -DBOARD -DRM=4 -DRN=4 table_verify.cpp -o tv && ./tv board-4x4.bin
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=6 -DRN=6 table_verify.cpp -o tv && ./tv wall-6x6-painted.bin
//   (wall tables: also -DWALLKOMASTER=1, or -DCCOL=k -DCTIER=0/2, exactly as the table was made)
//
// What is used from the production code: the dump reader and the table as an ORACLE, a value and a
// storage position for every white-to-move state (WallTable::position, valueAt), nothing else.
// The game is FastMarkov's moves and area score (checked against RefGameMarkov by
// test_fast_markov), on the board the table plays (for a wall table: the region and the wall row,
// the wall S and the tier-2 contract stone C immortal, the painted game). The geometry, the
// states, their symmetries, the pass rules and the region's score are this file's own. No
// un-moves, no dirty bits, no index.
//
// The values. A white-to-move state s holds a level: black's margin in the region + RC (0 .. 2 RC;
// level v = black wins at every komi below v - RC). With S = the region's area margin as the board
// stands (+ RC),
//   W(s) = min( white's pass:  max(S, B(same board)) without a ko ban, B(same board) with one,
//               white's stone moves: B(child), or 0 if it captures the tier-0 contract stone )
//   B(t) = max( black's pass:  min(S, W(same board)) without a ko ban, W(same board) with one,
//               black's stone moves: W(child) )
// (a pass by the player behind, with no ko ban, ends the game; any other pass passes the turn and
// clears the ko). Ko master tables (contract tables, -DWALLKOMASTER=1): white is never ko-banned, so
// a white-to-move state with a ban on white is the same position as the board without it:
// W(ban) = W(no ban). (Why these tables play that game: proofs.md Section 3.1.)
// The table claims to be the LEAST solution of the rule above (W and B together).
//
// The check, in three parts:
//   0. The oracle. Every legal white-to-move state (every board, every ko point) has a position in
//      range, the same as its symmetric images', and the classes of states and the stored values
//      match one to one (each position belongs to exactly one class). So every answer the rule
//      reads is checked below, and no two different states share a value.
//   1. Build up from the bottom. Every state starts at level 0. Sweep: every state below its claim
//      is set to min(rule(current values), claim), in place, until a sweep changes nothing.
//      Starting from the bottom, the values never pass the least solution (the rule is monotone),
//      so if every state reaches its claim, no claim is too high: every claimed win is forced
//      and finite. A state left short of its claim is a claim too high (e.g. a "win" held up only
//      by a cycle of positions).
//   2. Fixpoint. One sweep over every state: rule(claims) == claim. Then the claims are a
//      solution, hence at least the least one: no claim is too low.
// Together: the claims ARE the least solution. Part 1 is fast because a state is done the moment
// it reaches its claim, and states whose claim is the bottom are done from the start.
#include "fast_markov.hpp"
#include "wall_table.hpp"
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <vector>

using u64 = unsigned long long;
using u32 = uint32_t;

#ifdef BOARD
// The full board: the region is the whole board, no wall.
using T = BoardTable<RM, RN>;
constexpr int GM = RM, RC = RM * RN;
constexpr u64 CBIT = 0, WALLM = 0;
constexpr bool KM = false;
constexpr int CTIER_ = 0;
#else
#ifndef CCOL
#define CCOL -1
#endif
#ifndef CTIER
#define CTIER 0
#endif
#ifndef WALLKOMASTER
#define WALLKOMASTER 0
#endif
// A wall table on an RM x RN board: the region is rows 0 .. RM-3, the wall row RM-2, the contract
// stone c in column CCOL (tier 0: on the region's last row, tier 2: in the wall row). The row
// behind the wall is never played: the game is played on the first RM-1 rows.
using T = WallTable<RM, RN, CCOL, CTIER, (CCOL >= 0 ? -1 : WALLKOMASTER)>;
constexpr int GM = RM - 1, RC = (RM - 2) * RN;
constexpr u64 CBIT  = CCOL < 0 ? 0 : 1ULL << ((CTIER == 0 ? RM - 3 : RM - 2) * RN + CCOL);
constexpr u64 WALLM = (((1ULL << RN) - 1) << ((RM - 2) * RN)) & ~CBIT;
constexpr bool KM   = CCOL >= 0 || WALLKOMASTER;
constexpr int CTIER_ = CTIER;
#endif
constexpr u64 BWALLM  = CTIER_ == 2 ? CBIT : 0; // black outside the region (tier 2: c)
constexpr u64 CFIXM   = CTIER_ == 0 ? CBIT : 0; // black in the region, always (tier 0: c)
constexpr u64 REGIONM = (1ULL << RC) - 1;
constexpr int TOP     = 2 * RC;
using G  = FastMarkov<GM, RN, 0.5f, WALLM, BWALLM>; // the komi plays no part: passes are this file's own
using St = G::St;
static_assert(T::RC == RC && T::TOP == TOP && T::KOMASTER == KM, "table_verify: not the table's geometry");

static T table;               // the claims (the oracle)
static std::vector<u64> cur;  // the values being built up, by position, 6 bits each
static double secs0;
static double secs() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() - secs0; }
constexpr int BITS = 6, PER = 64 / BITS;
constexpr u64 VMASK = (1ULL << BITS) - 1;
static_assert(TOP <= (int)VMASK, "table_verify: 6 bits per value");

// ---------------------------------------------------------------------------
// Symmetries: the reflections and rotations of the GM x RN board that keep the region, the wall
// and the contract stone where they are (they leave the game unchanged).
static int nSym = 0;
static int cellImg[8][64];
static u64 byteImg[8][8][256]; // the image of the stones in byte j of a mask, by byte
static void buildSyms() {
    for (int g = 0; g < 8; g++) {
        if (g >= 4 && GM != RN) break; // transposes: only a square game board maps onto itself
                                       // (the filter below drops them for wall tables)
        int img[64] = {}; // off the board: cell 0 (only in table entries that are never looked up)
        for (int r = 0; r < GM; r++)
            for (int c = 0; c < RN; c++) {
                int rr = r, cc = c;
                if (g & 1) cc = RN - 1 - cc;
                if (g & 2) rr = GM - 1 - rr;
                if (g & 4) std::swap(rr, cc);
                img[r * RN + c] = rr * RN + cc;
            }
        auto apply = [&](u64 m) {
            u64 o = 0;
            for (; m; m &= m - 1) o |= 1ULL << img[std::countr_zero(m)];
            return o;
        };
        if (apply(REGIONM) != REGIONM || apply(WALLM) != WALLM || apply(CBIT) != CBIT) continue;
        for (int i = 0; i < GM * RN; i++) cellImg[nSym][i] = img[i];
        for (int j = 0; j < 8; j++)
            for (int p = 0; p < 256; p++) byteImg[nSym][j][p] = apply((u64)p << (8 * j));
        nSym++;
    }
}
static u64 image(int g, u64 m) {
    u64 o = 0;
    for (int j = 0; j < 8 && m >> (8 * j); j++) o |= byteImg[g][j][m >> (8 * j) & 255];
    return o;
}
// The canonical member of a state's class: the smallest (black, white, ko) of its images.
static void canonical(u64 &b, u64 &w, int &ko) {
    u64 cb = b, cw = w;
    int ck = ko;
    for (int g = 1; g < nSym; g++) {
        const u64 gb = image(g, b), gw = image(g, w);
        const int gk = ko < 0 ? -1 : cellImg[g][ko];
        if (gb < cb || (gb == cb && (gw < cw || (gw == cw && gk < ck)))) cb = gb, cw = gw, ck = gk;
    }
    b = cb, w = cw, ko = ck;
}
static bool canonicalBlack(u64 b) {
    for (int g = 1; g < nSym; g++)
        if (image(g, b) < b) return false;
    return true;
}

// ---------------------------------------------------------------------------
// The states: f(b, w, ko) for every legal white-to-move state with black mask b (b and w: the
// whole board, wall included). onlyCanonical: one per class.
template <class F>
static void statesOf(u64 rb, bool onlyCanonical, F &&f) {
    if ((rb & CFIXM) != CFIXM) return;
    if (onlyCanonical && !canonicalBlack(rb)) return;
    const u64 comp = REGIONM & ~rb, b = rb | BWALLM;
    const u64 n = 1ULL << std::popcount(comp);
    for (u64 s = 0; s < n; s++) {
        const u64 w = _pdep_u64(s, comp) | WALLM;
        if (!G::legal(b, w)) continue;
        auto one = [&](int ko) {
            if (onlyCanonical) {
                u64 cb = b, cw = w;
                int ck = ko;
                canonical(cb, cw, ck);
                if (cb != b || cw != w || ck != ko) return;
            }
            f(b, w, ko);
        };
        one(-1);
        for (u64 km = G::koPoints(St{b, w, -1, 2}); km; km &= km - 1) one(std::countr_zero(km));
    }
}
template <class F>
static void allStates(bool onlyCanonical, F &&f) {
#pragma omp parallel for schedule(dynamic, 64)
    for (u64 rb = 0; rb < (1ULL << RC); rb++) statesOf(rb, onlyCanonical, f);
}

// ---------------------------------------------------------------------------
// The oracle and the built-up values.
static u64 pos(u64 b, u64 w, int ko) { return table.position((u32)(b & REGIONM), (u32)(w & REGIONM), ko); }
static int claim(u64 b, u64 w, int ko) {
    const u64 p = pos(b, w, ko);
    return p == T::NOWHERE ? 0 : table.valueAt(p);
}
static int getCur(u64 p) { return (int)(__atomic_load_n(&cur[p / PER], __ATOMIC_RELAXED) >> (BITS * (p % PER)) & VMASK); }
static void raiseCur(u64 p, int v) { // cur[p] = max(cur[p], v)
    u64 *wd = &cur[p / PER], sh = BITS * (p % PER), old = __atomic_load_n(wd, __ATOMIC_RELAXED);
    while ((int)(old >> sh & VMASK) < v && !__atomic_compare_exchange_n(wd, &old, (old & ~(VMASK << sh)) | ((u64)v << sh), true,
                                                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
}
static int current(u64 b, u64 w, int ko) {
    const u64 p = pos(b, w, ko);
    return p == T::NOWHERE ? 0 : getCur(p);
}

// ---------------------------------------------------------------------------
// The rule. The region's area margin + RC (the rest of the board is the wall and c).
static int levelOfBoard(u64 b, u64 w) { return G::score(b, w) - std::popcount(b & ~REGIONM) + std::popcount(w & ~REGIONM) + RC; }
// Black to move on (b, w), ko ban ko, with values val(b, w, ko) of white-to-move states: B as
// above; stops once it reaches cut.
template <class V>
static int B(u64 b, u64 w, int ko, int cut, V &&val) {
    int best = val(b, w, -1); // black passes
    if (ko < 0) best = std::min(best, levelOfBoard(b, w));
    if (best >= cut) return best;
    G::stones<1>(b, w, ko, [&](u64 b2, u64 w2, int ko2) {
        best = std::max(best, val(b2, w2, ko2));
        return best < cut;
    });
    return best;
}
// White to move on (b, w), ko ban ko: W as above, but returns `floor` as soon as W <= floor is
// certain (callers need only to know that, or W exactly when it is above floor).
template <class V>
static int W(u64 b, u64 w, int ko, int floor, V &&val) {
    if (KM && ko >= 0) return std::max(val(b, w, -1), floor); // ko master: the board without the ko
    int v = B(b, w, -1, TOP + 1, val); // white passes
    if (ko < 0) v = std::max(v, levelOfBoard(b, w));
    if (v <= floor) return floor;
    G::stones<2>(b, w, ko, [&](u64 b2, u64 w2, int ko2) {
        if ((b2 & CFIXM) != CFIXM) v = 0; // white captured the tier-0 contract stone: the bottom
        else v = std::min(v, B(b2, w2, ko2, v, val));
        return v > floor;
    });
    return std::max(v, floor);
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc != 2) { fprintf(stderr, "usage: %s TABLE.bin\n", argv[0]); return 2; }
    secs0 = secs();
    buildSyms();
    table.verbose = false;
#ifdef BOARD
    if (!table.loadDense(argv[1])) return 1;
    printf("%dx%d board: %s, %d symmetries [%.0fs]\n", RM, RN, argv[1], nSym, secs());
#else
    if (!table.load(argv[1])) return 1;
    printf("%dx%d wall table (%dx%d region%s%s): %s, %d symmetries [%.0fs]\n", RM, RN, RM - 2, RN, KM ? ", white ko master" : "",
           CCOL < 0 ? "" : CTIER == 0 ? ", contract stone tier 0" : ", contract stone tier 2", argv[1], nSym, secs());
#endif
    const u64 nPos = table.positions();
    bool ok = true;

    // 0. The oracle.
    {
        std::vector<u64> hit(nPos / 64 + 1, 0);
        std::atomic<u64> states{0}, classes{0}, outOfRange{0}, splitClass{0}, shared{0};
        allStates(false, [&](u64 b, u64 w, int ko) {
            states++;
            const u64 p = pos(b, w, ko);
            if (p != T::NOWHERE && p >= nPos) { if (outOfRange++ < 5) printf("    *** b %llx w %llx ko %d: position out of range\n", b, w, ko); return; }
            u64 cb = b, cw = w;
            int ck = ko;
            canonical(cb, cw, ck);
            if (cb != b || cw != w || ck != ko) { // not canonical: the same position as its class's member
                if (pos(cb, cw, ck) != p && splitClass++ < 5) printf("    *** b %llx w %llx ko %d: not where its symmetric image is\n", b, w, ko);
                return;
            }
            classes++;
            if (p == T::NOWHERE) return;
            const u64 bit = 1ULL << (p & 63);
            if (__atomic_fetch_or(&hit[p / 64], bit, __ATOMIC_RELAXED) & bit)
                if (shared++ < 5) printf("    *** b %llx w %llx ko %d: its position belongs to another state too\n", b, w, ko);
        });
        u64 used = 0;
        for (u64 x : hit) used += std::popcount(x);
        const bool good = !outOfRange && !splitClass && !shared && used == nPos;
        printf("  part 0, the oracle: %llu legal states, %llu classes, %llu stored values: %llu out of range, %llu apart from their "
               "images, %llu shared, %llu stored values belong to no state [%.0fs] %s\n",
               (u64)states, (u64)classes, nPos, (u64)outOfRange, (u64)splitClass, (u64)shared, nPos - used, secs(), good ? "(OK)" : "***");
        ok = ok && good;
    }

    // 1. Build up from the bottom, capped at the claims.
    cur.assign(nPos / PER + 1, 0);
    std::vector<char> pending(1ULL << RC, 1); // black masks with a state below its claim
    u64 left = 0;
    for (int sweep = 1;; sweep++) {
        std::atomic<u64> changed{0}, evaluated{0}, below{0};
#pragma omp parallel for schedule(dynamic, 64)
        for (u64 rb = 0; rb < (1ULL << RC); rb++) {
            if (!pending[rb]) continue;
            bool any = false;
            statesOf(rb, true, [&](u64 b, u64 w, int ko) {
                const u64 p = pos(b, w, ko);
                if (p == T::NOWHERE) return; // the bottom: done from the start
                const int c = table.valueAt(p), now = getCur(p);
                if (now >= c) return; // done
                evaluated++;
                const int v = std::min(W(b, w, ko, now, current), c);
                if (v > now) raiseCur(p, v), changed++;
                if (v < c) any = true, below++;
            });
            pending[rb] = any;
        }
        printf("    sweep %d: %llu evaluated, %llu raised, %llu still below their claim [%.0fs]\n", sweep, (u64)evaluated, (u64)changed,
               (u64)below, secs());
        if (!changed) { left = below; break; }
    }
    printf("  part 1, from the bottom: %s\n", left ? "*** claims never reached: too high (not forced) ***"
                                                   : "every claim reached: no claim is too high (OK)");
    ok = ok && !left;

    // 2. Fixpoint: the rule applied to the claims gives the claims.
    std::atomic<u64> low{0}, bad{0};
    allStates(true, [&](u64 b, u64 w, int ko) {
        const int c = claim(b, w, ko), v = W(b, w, ko, c - 1, claim); // exact when >= c; c - 1 means below c
        if (v != c) {
            (v > c ? low : bad)++;
            if (low + bad <= 5) printf("    *** b %llx w %llx ko %d: claim %d, the rule gives %s%d\n", b, w, ko, c, v < c ? "at most " : "", v);
        }
    });
    printf("  part 2, fixpoint: %llu claims too low, %llu not a fixpoint otherwise [%.0fs] %s\n", (u64)low, (u64)bad, secs(),
           low || bad ? "***" : "(OK)");
    ok = ok && !low && !bad;

#ifdef BOARD
    // The values this check stands behind: black's margin from the empty board, black to move (L),
    // and white's (U, by the colour swap: black's level on the empty board with white to move).
    const int L = B(0, 0, -1, TOP + 1, claim) - RC, U = -(claim(0, 0, -1) - RC);
    printf("%s: L %+d, U %+d   %s\n", ok ? "VERIFIED" : "*** FAILED ***", L, U,
           ok ? "(the table is the least solution: every value is forced in finitely many moves)" : "");
#else
    printf("%s   %s\n", ok ? "VERIFIED" : "*** FAILED ***",
           ok ? "(the table is the least solution of its game: every value is forced in finitely many moves)" : "");
#endif
    return ok ? 0 : 1;
}