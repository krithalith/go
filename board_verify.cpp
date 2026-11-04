// Checks a full-board table (a board_values -d dump) without trusting how it was solved: it is the
// least fixpoint of the game's one-ply rule, i.e. every value is black's guaranteed margin by a
// FORCED FINITE line of play, for every komi.
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=4 -DRN=4 board_verify.cpp -o board_verify
//   ./board_verify board-4x4.bin
//
// What is used from the production code: wall_table.hpp's state INDEX (which slot a state is in)
// and the dump reader, nothing else. The game is played with FastMarkov's moves (checked against
// RefGameMarkov by test_fast_markov), and the area score and the pass rules are this file's own.
// No un-moves, no dirty bits.
//
// The values. A white-to-move state s holds a level: black's guaranteed margin + C (0 .. 2C; level
// v = black wins at every komi below v - C). With S = the area margin of the board as it stands,
//   W(s) = min( white's pass:  max(S, B(same board)) without a ko ban, B(same board) with one,
//               white's stone moves: B(child) )
//   B(t) = max( black's pass:  min(S, W(same board)) without a ko ban, W(same board) with one,
//               black's stone moves: W(child) )
// (a pass by the player behind, with no ko ban, ends the game; any other pass passes the turn and
// clears the ko). The table claims to be the LEAST solution of W = that rule.
//
// The check, in two parts:
//   1. Build up from the bottom. Every state starts at level 0. Sweep: every state below its claim
//      is set to min(rule(current values), claim), in place, until a sweep changes nothing.
//      Starting from the bottom, the values never pass the least solution (the rule is monotone),
//      so if every state reaches its claim, no claim is too high: every claimed win is forced
//      and finite. A state left short of its claim is a claim too high (e.g. a "win" held up only
//      by a cycle of positions).
//   2. Fixpoint. One sweep over every state: rule(claims) == claim. Then the claims are a
//      solution, hence at least the least one: no claim is too low.
// Together: the claims ARE the least solution. Why part 1 is fast: a state is done the moment it
// reaches its claim and is never looked at again, and states whose claim is the bottom are done
// from the start.
#include "fast_markov.hpp"
#include "wall_table.hpp"
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <vector>

using T    = BoardTable<RM, RN>;
using G    = FastMarkov<RM, RN, 0.5f>; // the komi plays no part: passes are this file's own
using St   = G::St;
using u64  = unsigned long long;
constexpr int C = RM * RN, TOP = 2 * C;

static T table;                 // the claims, and the index
static std::vector<u64> cur;    // the values being built up, packed as the dump: T::PER per word
static double secs0;
static double secs() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() - secs0; }

static int getCur(u64 i) { return (int)(__atomic_load_n(&cur[i / T::PER], __ATOMIC_RELAXED) >> (T::BITS * (i % T::PER)) & T::VMASK); }
static void raiseCur(u64 i, int v) { // cur[i] = max(cur[i], v)
    u64 *wd = &cur[i / T::PER], sh = T::BITS * (i % T::PER), old = __atomic_load_n(wd, __ATOMIC_RELAXED);
    while ((int)(old >> sh & T::VMASK) < v && !__atomic_compare_exchange_n(wd, &old, (old & ~(T::VMASK << sh)) | ((u64)v << sh), true,
                                                                            __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
}
// The slot of a white-to-move state (the production index: canonical orientation, ko tiers).
static u64 slot(u64 b, u64 w, int ko) {
    const u64 i = table.index((uint32_t)b, (uint32_t)w, ko);
    if (i >= table.nStates) { fprintf(stderr, "*** index out of range: b %llx w %llx ko %d\n", b, w, ko); exit(1); }
    return i;
}
// Area margin + C (stones, plus empty regions that touch one colour only).
static int levelOfBoard(u64 b, u64 w) {
    const u64 e = G::FULL & ~(b | w);
    return std::popcount(b) - std::popcount(w) + std::popcount(G::fill(e, G::nbr(b))) - std::popcount(G::fill(e, G::nbr(w))) + C;
}

// Black to move on (b, w), ko ban ko, with values val(slot): B as above; stops once it reaches cut.
template <class V>
static int B(u64 b, u64 w, int ko, int cut, V &&val) {
    int best = val(slot(b, w, -1)); // black passes
    if (ko < 0) best = std::min(best, levelOfBoard(b, w));
    if (best >= cut) return best;
    G::moves(St{b, w, ko, 1}, [&](int mv, PlayResult, const St &c) {
        if (mv >= 0) best = std::max(best, val(slot(c.b, c.w, c.ko)));
        return best < cut;
    });
    return best;
}
// White to move on (b, w), ko ban ko: W as above, but returns `floor` as soon as W <= floor is
// certain (callers need only to know that, or W exactly when it is above floor).
template <class V>
static int W(u64 b, u64 w, int ko, int floor, V &&val) {
    int v = B(b, w, -1, TOP + 1, val); // white passes
    if (ko < 0) v = std::max(v, levelOfBoard(b, w));
    if (v <= floor) return floor;
    G::moves(St{b, w, ko, 2}, [&](int mv, PlayResult, const St &c) {
        if (mv >= 0) v = std::min(v, B(c.b, c.w, c.ko, v, val));
        return v > floor;
    });
    return std::max(v, floor);
}
// Every white-to-move state, in parallel: f(b, w, ko, slot).
template <class F>
static void allStates(F &&f) {
    table.walk([&](uint32_t b, uint32_t w, u64 bi, T::Sym st) {
        f((u64)b, (u64)w, -1, bi);
        for (uint32_t km = T::koPointsWhite(b, w, st); km; km &= km - 1) {
            const int ko = __builtin_ctz(km);
            f((u64)b, (u64)w, ko, table.index(b, w, ko));
        }
    });
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc != 2) { fprintf(stderr, "usage: %s board-%dx%d.bin   (a board_values -d dump)\n", argv[0], RM, RN); return 2; }
    secs0 = secs();
    table.verbose = false;
    if (!table.loadDense(argv[1])) return 1;
    if (table.top != TOP) { fprintf(stderr, "%s: not an exact table (%d levels, want %d)\n", argv[1], table.top, TOP); return 1; }
    printf("%dx%d: %s, %llu white-to-move states [%.0fs]\n", RM, RN, argv[1], (u64)table.nStates, secs());
    auto claim = [](u64 i) { return table.get(i); };

    // 1. Build up from the bottom, capped at the claims.
    cur.assign(table.nStates / T::PER + 1, 0);
    std::atomic<u64> below{0};
    allStates([&](u64, u64, int, u64 i) { if (claim(i) > 0) below++; });
    printf("  part 1, from the bottom: %llu states above the bottom to reach\n", (u64)below.load());
    for (int sweep = 1;; sweep++) {
        std::atomic<u64> changed{0}, evaluated{0};
        allStates([&](u64 b, u64 w, int ko, u64 i) {
            const int c = claim(i), now = getCur(i);
            if (now >= c) return; // done
            evaluated++;
            const int v = std::min(W(b, w, ko, now, getCur), c);
            if (v > now) raiseCur(i, v), changed++;
        });
        std::atomic<u64> left{0};
        allStates([&](u64, u64, int, u64 i) { if (getCur(i) < claim(i)) left++; });
        printf("    sweep %d: %llu evaluated, %llu raised, %llu still below their claim [%.0fs]\n", sweep, (u64)evaluated.load(),
               (u64)changed.load(), (u64)left.load(), secs());
        if (!changed) {
            if (left) printf("  *** %llu claims are never reached: too high (not forced) ***\n", (u64)left.load());
            else printf("  every claim reached from the bottom: no claim is too high\n");
            below = left.load();
            break;
        }
    }

    // 2. Fixpoint: the rule applied to the claims gives the claims.
    std::atomic<u64> low{0}, bad{0};
    allStates([&](u64 b, u64 w, int ko, u64 i) {
        const int c = claim(i), v = W(b, w, ko, c - 1, claim); // exact when >= c; c - 1 means below c
        if (v != c) {
            (v > c ? low : bad)++;
            if (low + bad <= 5)
                printf("    *** b %llx w %llx ko %d: claim %d, the rule gives %s%d\n", b, w, ko, c, v < c ? "at most " : "", v);
        }
    });
    printf("  part 2, fixpoint: %llu claims too low, %llu not a fixpoint otherwise [%.0fs]\n", (u64)low.load(), (u64)bad.load(), secs());

    // The values this check stands behind: black's margin from the empty board, black to move (L),
    // and white's (U, by the colour swap: black's level on the empty board with white to move).
    const int L = B(0, 0, -1, TOP + 1, claim) - C, U = -(claim(slot(0, 0, -1)) - C);
    const bool ok = below == 0 && low == 0 && bad == 0;
    printf("%s: L %+d, U %+d   %s\n", ok ? "VERIFIED" : "*** FAILED ***", L, U,
           ok ? "(the table is the least solution: every value is forced in finitely many moves)" : "");
    return ok ? 0 : 1;
}
