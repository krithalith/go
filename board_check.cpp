// The full-board table (BoardTable, wall_table.hpp) against the WDL solver (DenseRetro), at every
// komi, for every state: white to move read from the table, black to move as the table's one-ply
// maximum, and white's results through the colour swap. For each komi k and state s:
//     DenseRetro says black wins s   <=>  black's level of s exceeds k's threshold
//     DenseRetro says white wins s   <=>  black's level of the swapped state exceeds -k's threshold
// (the swapped state: colours and player to move exchanged; komi negated).
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=3 -DRN=4 board_check.cpp -o board_check && ./board_check
// Also checks the packed table (the form a dump has) against the solved one.
#include "ref_retro_dense.hpp"
#include "wall_table.hpp"
#include <atomic>
#include <cstdio>
#include <utility>

using T = BoardTable<RM, RN>;
constexpr int C = RM * RN;
using u64 = unsigned long long;

static T table;
static unsigned long long checked = 0, bad = 0;

// Every white-to-move state of the table, f(b, w, ko).
template <class F>
static void allStates(F &&f) {
    table.walk([&](uint32_t b, uint32_t w, u64, T::Sym st) {
        f(b, w, -1);
        for (uint32_t km = T::koPointsWhite(b, w, st); km; km &= km - 1) f(b, w, __builtin_ctz(km));
    });
}

template <int J>
static void atKomi() {
    constexpr float K = (float)(J - C) + 0.5f; // the threshold of level index J (MINMARGIN = -C)
    using D = DenseRetro<RM, RN, K>;
    D d;
    d.verbose = false;
    d.solve();
    std::atomic<u64> n{0}, wrong{0};
    allStates([&](uint32_t b, uint32_t w, int ko) {
        const int lw = table.W(b, w, ko);          // black's level, white to move on (b, w)
        const int lb = table.blackToMove(w, b, ko); // black's level, black to move on the swap (w, b)
        // White to move on (b, w): black wins iff lw > J; white wins iff black wins the swap at -K,
        // whose threshold index is 2C - 1 - J.
        typename D::St s{b, w, ko, 2};
        const PlayResult r = d.resultOf(s);
        const PlayResult want = lw > J ? WIN : lb > 2 * C - 1 - J ? LOSS : DRAW;
        // Black to move on the swap (w, b): black wins iff lb > J; white wins iff lw > 2C - 1 - J.
        typename D::St t{w, b, ko, 1};
        const PlayResult r2 = d.resultOf(t);
        const PlayResult want2 = lb > J ? WIN : lw > 2 * C - 1 - J ? LOSS : DRAW;
        n += 2;
        const bool both = (lw > J && lb > 2 * C - 1 - J) || (lb > J && lw > 2 * C - 1 - J); // both sides "win": impossible
        if (r != want || r2 != want2 || both) {
            if (wrong++ < 5)
                printf("  *** komi %.1f, b %x w %x ko %d: table %d/%d, dense %d (white to move), %d (swap, black to move)\n", K, b, w,
                       ko, lw, lb, (int)r, (int)r2);
        }
    });
    checked += n, bad += wrong;
}

template <int... Js>
static void allKomi(std::integer_sequence<int, Js...>) {
    (atKomi<Js>(), ...);
}

int main() {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    table.verbose = false;
    table.solve(true, true);
    printf("%dx%d: %llu white-to-move states; L %+d, U %+d\n", RM, RN, (u64)table.nStates, T::regionMargin(table.blackToMove(0, 0, -1)),
           -T::regionMargin(table.W(0, 0, -1)));
    allKomi(std::make_integer_sequence<int, 2 * C>{}); // every threshold, -C + 0.5 .. C - 0.5
    printf("  solved table vs DenseRetro, %d komis: %llu results checked, %llu wrong %s\n", 2 * C, checked, bad, bad ? "*** FAIL ***" : "(OK)");
    table.usePacked();
    checked = bad = 0;
    allKomi(std::make_integer_sequence<int, 2 * C>{});
    printf("  packed table vs DenseRetro: %llu results checked, %llu wrong %s\n", checked, bad, bad ? "*** FAIL ***" : "(OK)");
    return bad ? 1 : 0;
}
