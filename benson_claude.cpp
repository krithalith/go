#include "ref_game.hpp"
#include <cstdio>
#include <cstdint>
#include <vector>

// ============================================================================
// Enumerates every binary (black/empty) board of a given size and computes,
// for each one, the Benson-alive region: the stones that are unconditionally
// alive plus the territory they unconditionally enclose. Built on top of
// RefGame's own play()/reaches() rather than reimplementing capture/liberty
// logic from scratch.
//
// METHOD
// ------
// Step 0 (normalize): a black chain with zero liberties cannot exist in any
// real, reachable position -- it would already have been captured. Without
// removing such a chain first, a fully-packed board (no empty cells at all)
// would trivially report itself as its own Benson region, simply because
// there is nowhere at all for White to even attempt a move. reaches(p, 0)
// already auto-captures a chain with no liberties as a documented side
// effect, so this step is just calling it on every black point once.
//
// Step 1 (aliveness): repeatedly play any LEGAL White move anywhere, in any
// order, until none remain. White stones are never captured in this
// one-sided process (only White ever moves, so only Black is ever subject
// to a capture check), so the set of eventually-legal White moves only ever
// grows as the fill proceeds -- never shrinks. That monotonicity guarantees
// the same final position regardless of move order. Ko is irrelevant here
// (Black never moves, so nothing is ever recaptured) and is skipped
// entirely via checkKo=0. Whichever Black stones remain when White is
// completely stuck are exactly the unconditionally alive ones.
//
// Step 2 (territory): NOT "empty points still empty on the post-fill
// board" -- a protected region with more than one point can be partially
// entered by White during the one-sided fill (an outer point can have
// another point of the SAME region as its own liberty) without ever
// threatening the stones it belongs to, even though under real alternating
// play Black would immediately recapture such an intrusion for free.
// Territory is instead computed on the ORIGINAL board: each maximal
// connected empty region counts in full if every black chain bordering it
// survived step 1.
// ============================================================================

// Removes any black chain that already has zero liberties on `g.b`, in place.
template <int M, int N>
static void normalize(RefGame<M, N> &g) {
    int2 p{0, 0};
    for (p.m = 0; p.m < M; p.m++)
        for (p.n = 0; p.n < N; p.n++)
            if (g.b[p] == 1) g.reaches(p, 0); // auto-captures the chain if it has no liberties
}

// Plays a legal White move at p if possible, reusing RefGame::play() for the actual
// capture/suicide logic. Backs up and restores g.b on failure, since play() can leave
// the board perturbed on an illegal (suicide) attempt.
template <int M, int N>
static bool tryWhiteMove(RefGame<M, N> &g, int2 p) {
    auto backup = g.b;
    g.player = 2;   // always White's turn: this is a one-sided fill, Black never moves
    g.koP = NO_KO;  // ko is meaningless with no responding side; neutralize it explicitly
    if (g.play(p, /*checkKo=*/0) == OTHER) return true;
    g.b = backup;
    return false;
}

template <int M, int N>
static Board<M, N> fillWithWhiteUntilStuck(Board<M, N> start) {
    RefGame<M, N> g{};
    g.b = start;
    bool changed = true;
    while (changed) {
        changed = false;
        int2 p{0, 0};
        for (p.m = 0; p.m < M; p.m++)
            for (p.n = 0; p.n < N; p.n++)
                if (g.b[p] == 0 && tryWhiteMove(g, p))
                    changed = true;
    }
    return g.b;
}

// The classical Benson region: surviving stones plus, on the ORIGINAL board, every
// maximal empty region bordering only surviving black chains. Relabels dead black
// stones to 2 so that reaches(p, 1) / reaches(p, 2) can be reused directly for "reaches
// a surviving chain" / "reaches a dead one" -- reaches() only auto-captures for tarC==0,
// so calling it with 1 or 2 here has no side effects.
template <int M, int N>
static Board<M, N> bensonRegion(const Board<M, N> &original, const Board<M, N> &filled) {
    Board<M, N> relabeled = original;
    int2 p{0, 0};
    for (p.m = 0; p.m < M; p.m++)
        for (p.n = 0; p.n < N; p.n++)
            if (relabeled[p] == 1 && filled[p] != 1) relabeled[p] = 2; // dead -> marker color

    RefGame<M, N> g{};
    g.b = relabeled;

    Board<M, N> region{};
    for (p.m = 0; p.m < M; p.m++) {
        for (p.n = 0; p.n < N; p.n++) {
            if (relabeled[p] == 1) { region[p] = 1; continue; }       // surviving stone
            if (relabeled[p] != 0) continue;                          // dead stone: not territory
            bool reachesAlive = g.reaches(p, 1);
            bool reachesDead = g.reaches(p, 2);
            if (reachesAlive && !reachesDead) region[p] = 1;
        }
    }
    return region;
}

template <int M, int N>
static uint64_t toMask(const Board<M, N> &g) {
    uint64_t mask = 0;
    for (int m = 0; m < M; m++)
        for (int n = 0; n < N; n++)
            if (g[{m, n}]) mask |= (1ULL << (m * N + n));
    return mask;
}

template <int M, int N>
static Board<M, N> fromMask(uint64_t mask) {
    Board<M, N> g{};
    int2 p{0, 0};
    for (p.m = 0; p.m < M; p.m++)
        for (p.n = 0; p.n < N; p.n++)
            if (mask & (1ULL << (p.m * N + p.n))) g[p] = 1;
    return g;
}

template <int M, int N>
static void printBoard(const Board<M, N> &g) {
    for (int m = 0; m < M; m++) {
        for (int n = 0; n < N; n++) printf("%d ", (int)g[{m, n}]);
        printf("\n");
    }
}

struct BensonPair {
    uint64_t board;  // input (1 = black, 0 = empty)
    uint64_t region; // Benson-alive stones + enclosed territory
};

// The free-standing function: takes only board dimensions (as template parameters,
// matching RefGame/Board's own convention). Enumerates all 2^(M*N) binary boards,
// computes the Benson region for each, prints every board with a nonempty one, and
// returns the full list of (board, region) pairs.
template <int M, int N>
std::vector<BensonPair> allBensonRegions(bool printResults = true) {
    std::vector<BensonPair> results;
    uint64_t total = 1ULL << (M * N);

    for (uint64_t mask = 0; mask < total; mask++) {
        RefGame<M, N> normalizer{};
        normalizer.b = fromMask<M, N>(mask);
        normalize(normalizer);
        Board<M, N> original = normalizer.b;

        Board<M, N> filled = fillWithWhiteUntilStuck<M, N>(original);
        Board<M, N> region = bensonRegion<M, N>(original, filled);
        uint64_t regionMask = toMask<M, N>(region);

        if (regionMask != 0) {
            results.push_back({mask, regionMask});
            if (printResults) {
                printf("board:\n"); 
                printBoard<M, N>(fromMask<M, N>(mask));
                printf("-> Benson region:\n"); printBoard<M, N>(region);
                printf("\n");
            }
        }
    }
    printf("Boards checked: %llu, boards with a nonempty Benson region: %zu\n",
           (unsigned long long)total, results.size());
    return results;
}

int main() {
    printf("=== 2x3 boards ===\n");
    allBensonRegions<2, 3>(true);
    return 0;
}
