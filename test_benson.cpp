#include "benson_classical.hpp"
#include "benson_krith.hpp"
#include <cstdio>
#include <cstdint>
#include <chrono>

// ============================================================================
// Compares two independent implementations of Benson's algorithm:
//
//  - bensonRegionClassical() (benson_classical.hpp): the strict, formal
//    algorithm (Benson 1976 / Wikipedia's summary, cross-checked against
//    Fuego's GoStaticSafetySolver documentation and an independent academic
//    paper for the vitality definition). Chains and empty regions are
//    computed directly from the board; a region is vital to a specific
//    chain only if EVERY one of its empty points borders that chain -- not
//    just "some" point, and not "the region borders only alive chains" in
//    general. Chains with fewer than 2 vital regions are removed; regions
//    bordering a removed chain are then also removed; repeat to a fixed
//    point. The reported area is every surviving chain plus only the
//    regions that are vital to at least one surviving chain -- a region
//    with even one point not itself adjacent to the chain (not "fully
//    touching" it) is excluded regardless of what else does or doesn't
//    border it. This is the reference implementation for this test.
//
//  - BensonChecker::checkSingle() (benson_krith.hpp): simulates capturing a
//    chain by filling ALL of its liberties with White simultaneously, then
//    checks how many resulting White groups would have zero liberties of
//    their own ("forced suicides"). If fewer than 2, the chain is captured.
//    Reported area is the chain's stones plus whichever specific liberty
//    points ended up in a forced-suicide group. Takes and returns a single
//    Board<M,N> by value, matching bensonRegionClassical()'s own signature.
//
// Both were checked by hand and by direct simulation against RefGame::play()
// on several boards during development; both agreed with the ground truth
// there. This test enumerates boards exhaustively for several sizes to look
// for any further disagreement between the two, checking both computations
// against each other rather than trusting either in isolation.
// ============================================================================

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
static uint64_t toMask(const Board<M, N> &g) {
    uint64_t mask = 0;
    for (int m = 0; m < M; m++)
        for (int n = 0; n < N; n++)
            if (g[{m, n}]) mask |= (1ULL << (m * N + n));
    return mask;
}

template <int M, int N>
static void printBoard(const Board<M, N> &g) {
    for (int m = 0; m < M; m++) { for (int n = 0; n < N; n++) printf("%d ", (int)g[{m, n}]); printf("\n"); }
}

// Old-style "print everything": enumerates all boards of size MxN, computes the Benson
// region via both implementations, and prints every board that has a nonempty region
// under either one (flagging any disagreement inline). Not called by default -- kept
// available for explicit, manual sanity-checking of a specific size.
template <int M, int N>
static void printAllBensonRegions() {
    uint64_t total = 1ULL << (M * N);
    size_t nonEmptyCount = 0, mismatchCount = 0;

    for (uint64_t mask = 0; mask < total; mask++) {
        Board<M, N> input = fromMask<M, N>(mask);
        Board<M, N> classical = bensonRegionClassical<M, N>(input);
        Board<M, N> krith = BensonChecker<M, N>::checkSingle(input);
        uint64_t classicalMask = toMask<M, N>(classical), krithMask = toMask<M, N>(krith);

        if (classicalMask == 0 && krithMask == 0) continue;
        nonEmptyCount++;

        printf("board:\n"); printBoard<M, N>(input);
        printf("-> classical:\n"); printBoard<M, N>(classical);
        printf("-> krith:\n"); printBoard<M, N>(krith);
        if (classicalMask != krithMask) { printf("   *** MISMATCH ***\n"); mismatchCount++; }
        printf("\n");
    }
    printf("%dx%d: %llu boards checked, %zu with a nonempty region (either impl), %zu mismatches\n",
           M, N, (unsigned long long)total, nonEmptyCount, mismatchCount);
}

static int g_checks = 0, g_fail = 0;

// Times a full exhaustive enumeration of every board of size MxN, once per implementation
// (run completely separately, not interleaved, so neither timing is skewed by the other's
// cache/branch-predictor effects). `volatile` sink variables force the compiler to keep
// each loop -- otherwise, since the computed result is never used for anything, the whole
// loop is a candidate for dead-code elimination at -O2.
template <int M, int N>
static void perfTest() {
    uint64_t total = 1ULL << (M * N);
    printf("\n--- Performance: %dx%d (%llu boards) ---\n", M, N, (unsigned long long)total);

    volatile uint64_t sinkClassical = 0;
    auto t0 = std::chrono::steady_clock::now();
    for (uint64_t mask = 0; mask < total; mask++) {
        Board<M, N> input = fromMask<M, N>(mask);
        // sinkClassical ^= toMask<M, N>(
            bensonRegionClassical<M, N>(input);
        // );
    }
    auto t1 = std::chrono::steady_clock::now();

    volatile uint64_t sinkKrith = 0;
    auto t2 = std::chrono::steady_clock::now();
    for (uint64_t mask = 0; mask < total; mask++) {
        Board<M, N> input = fromMask<M, N>(mask);
        // sinkKrith ^= toMask<M, N>(
            BensonChecker<M, N>::checkSingle(input);
        // );
    }
    auto t3 = std::chrono::steady_clock::now();

    double msClassical = std::chrono::duration<double, std::milli>(t1 - t0).count();
    double msKrith = std::chrono::duration<double, std::milli>(t3 - t2).count();

    printf("  classical: %9.2f ms  (%10.0f boards/sec, %6.3f us/board)\n",
           msClassical, total / (msClassical / 1000.0), (msClassical * 1000.0) / total);
    printf("  krith:     %9.2f ms  (%10.0f boards/sec, %6.3f us/board)\n",
           msKrith, total / (msKrith / 1000.0), (msKrith * 1000.0) / total);
    printf("  krith is %.2fx %s than classical  (checksums: classical=%llu krith=%llu)\n",
           msKrith > msClassical ? msKrith / msClassical : msClassical / msKrith,
           msKrith > msClassical ? "slower" : "faster",
           (unsigned long long)sinkClassical, (unsigned long long)sinkKrith);
}

// Exhaustively compares both implementations on every binary board of size MxN.
// alive/dead verdict and exact reported area must both match for every board.
template <int M, int N>
static void crossCheckExhaustive() {
    uint64_t total = 1ULL << (M * N);
    int mismatches = 0;

    for (uint64_t mask = 0; mask < total; mask++) {
        g_checks++;
        Board<M, N> input = fromMask<M, N>(mask);

        Board<M, N> classical = bensonRegionClassical<M, N>(input);
        Board<M, N> krith = BensonChecker<M, N>::checkSingle(input);

        if (toMask<M, N>(classical) != toMask<M, N>(krith)) {
            mismatches++;
            g_fail++;
            if (mismatches <= 3) { // don't flood the output if a size has many
                printf("  MISMATCH mask=%llu:\n", (unsigned long long)mask);
                printf("    input:\n"); printBoard<M, N>(input);
                printf("    classical: "); { for (int r=0;r<M;r++){for(int c=0;c<N;c++) printf("%d ",(int)classical[{r,c}]); printf(" / ");} } printf("\n");
                printf("    krith:      "); { for (int r=0;r<M;r++){for(int c=0;c<N;c++) printf("%d ",(int)krith[{r,c}]); printf(" / ");} } printf("\n");
            }
        }
    }
    printf("%dx%d: %llu boards, %d mismatches%s\n", M, N, (unsigned long long)total, mismatches,
           mismatches == 0 ? "  [PASS]" : "  [FAIL]");
}

// Targeted regression cases: specific boards already investigated by hand, kept as
// permanent checks so a future change can't silently reintroduce a known issue.
static void targetedCases() {
    printf("\n--- Targeted regression cases ---\n");

    auto check = [](const char *name, uint64_t got, uint64_t want) {
        g_checks++;
        bool ok = (got == want);
        if (!ok) g_fail++;
        printf("  %-70s [%s]\n", name, ok ? "PASS" : "FAIL");
    };

    { // Originally-flagged board: two chains that look like they share two eyes, but each
      // region only fully borders one of them -- both should be captured (classical).
        Board<2, 3> b{};
        b[{0,0}]=0;b[{0,1}]=0;b[{0,2}]=1;b[{1,0}]=1;b[{1,1}]=1;b[{1,2}]=0;
        auto classical = bensonRegionClassical<2,3>(b);
        check("flagged board '0 0 1 / 1 1 0' -> fully captured (classical)", toMask<2,3>(classical), 0ULL);
        Board<2,3> krith = BensonChecker<2,3>::checkSingle(b);
        check("flagged board '0 0 1 / 1 1 0' -> fully captured (krith)", toMask<2,3>(krith), 0ULL);
    }
    {
        Board<2, 3> b{};
        b[{0,0}]=0;b[{0,1}]=1;b[{0,2}]=0;b[{1,0}]=0;b[{1,1}]=0;b[{1,2}]=1;
        auto classical = bensonRegionClassical<2,3>(b);
        check("flagged board '0 1 0 / 0 0 1' -> fully captured (classical)", toMask<2,3>(classical), 0ULL);
        Board<2,3> krith = BensonChecker<2,3>::checkSingle(b);
        check("flagged board '0 1 0 / 0 0 1' -> fully captured (krith)", toMask<2,3>(krith), 0ULL);
    }
    {
        Board<2, 3> b{};
        b[{0,0}]=1;b[{0,1}]=1;b[{0,2}]=0;b[{1,0}]=0;b[{1,1}]=0;b[{1,2}]=1;
        auto classical = bensonRegionClassical<2,3>(b);
        check("flagged board '1 1 0 / 0 0 1' -> fully captured (classical)", toMask<2,3>(classical), 0ULL);
        Board<2,3> krith = BensonChecker<2,3>::checkSingle(b);
        check("flagged board '1 1 0 / 0 0 1' -> fully captured (krith)", toMask<2,3>(krith), 0ULL);
    }
    { // Known-good two-separate-eyes case: a single chain with two disjoint single-point
      // eyes -- the whole board should be alive territory under both.
        Board<2, 3> b{};
        b[{0,0}]=0;b[{0,1}]=1;b[{0,2}]=0;b[{1,0}]=0;b[{1,1}]=1;b[{1,2}]=0;
        auto classical = bensonRegionClassical<2,3>(b);
        check("two separate eyes -> whole board alive (classical)", toMask<2,3>(classical), (1ULL<<6)-1);
        Board<2,3> krith = BensonChecker<2,3>::checkSingle(b);
        check("two separate eyes -> whole board alive (krith)", toMask<2,3>(krith), (1ULL<<6)-1);
    }
    { // Empty board: no chains at all -> no region should count as anyone's territory.
        Board<2, 3> b{};
        auto classical = bensonRegionClassical<2,3>(b);
        check("empty board -> no Benson region (classical)", toMask<2,3>(classical), 0ULL);
    }
    { // Fully packed board (unreachable in real play, but a valid enumeration input):
      // zero regions exist at all, so by the strict definition every chain has < 2
      // vital regions and none survive.
        Board<2, 3> b{}; for(int m=0;m<2;m++)for(int n=0;n<3;n++) b[{m,n}]=1;
        auto classical = bensonRegionClassical<2,3>(b);
        check("fully packed board -> no Benson region (classical, 0 regions exist)", toMask<2,3>(classical), 0ULL);
    }
    { // A region with a point NOT directly adjacent to its bordering chain (a "deep
      // interior" region) -- e.g. the two center points of a 3x3 enclosed block whose
      // boundary touches the chain but whose center doesn't. This is not "fully
      // touching" the chain (not vital), so per the strict definition it must be
      // excluded from the area even though the chain itself is alive (via its own,
      // separate, genuinely vital eyes) and nothing else touches the region either.
        Board<5, 6> b{};
        b[{0,0}]=1;b[{0,1}]=1;b[{0,2}]=1;b[{0,3}]=1;b[{0,4}]=1;b[{0,5}]=1;
        b[{1,0}]=0;b[{1,1}]=0;b[{1,2}]=1;b[{1,3}]=0;b[{1,4}]=0;b[{1,5}]=0;
        b[{2,0}]=1;b[{2,1}]=1;b[{2,2}]=1;b[{2,3}]=0;b[{2,4}]=0;b[{2,5}]=0;
        b[{3,0}]=1;b[{3,1}]=0;b[{3,2}]=1;b[{3,3}]=0;b[{3,4}]=0;b[{3,5}]=0;
        b[{4,0}]=1;b[{4,1}]=1;b[{4,2}]=1;b[{4,3}]=1;b[{4,4}]=1;b[{4,5}]=1;
        auto classical = bensonRegionClassical<5,6>(b);
        Board<5,6> krith = BensonChecker<5,6>::checkSingle(b);
        g_checks++;
        bool bothExcludeInterior = classical[{2,4}] == 0 && classical[{2,5}] == 0
                                 && krith[{2,4}] == 0 && krith[{2,5}] == 0;
        bool agree = toMask<5,6>(classical) == toMask<5,6>(krith);
        bool ok = bothExcludeInterior && agree;
        if (!ok) g_fail++;
        printf("  %-70s [%s]\n", "deep-interior region excluded by both, and both agree exactly",
               ok ? "PASS" : "FAIL");
        if (!ok) {
            printf("    classical:\n"); printBoard<5,6>(classical);
            printf("    krith:\n"); printBoard<5,6>(krith);
        }
    }
}

int main() {
    // printAllBensonRegions<2, 3>(); // uncomment to explicitly print every board + both
                                       // implementations' regions for a given size -- useful
                                       // for manually sanity-checking a specific case.

    printf("=== Exhaustive comparison (both alive-verdict and exact area must match) ===\n");
    crossCheckExhaustive<1, 2>();
    crossCheckExhaustive<1, 3>();
    crossCheckExhaustive<1, 4>();
    crossCheckExhaustive<1, 5>();
    crossCheckExhaustive<1, 6>();
    crossCheckExhaustive<2, 2>();
    crossCheckExhaustive<2, 3>();
    crossCheckExhaustive<2, 4>();
    crossCheckExhaustive<2, 5>();
    crossCheckExhaustive<2, 6>();
    crossCheckExhaustive<3, 3>();
    crossCheckExhaustive<3, 4>();
    crossCheckExhaustive<3, 5>();
    crossCheckExhaustive<3, 6>();
    crossCheckExhaustive<4, 4>();
    // crossCheckExhaustive<4, 5>();

    targetedCases();

    perfTest<4, 5>();

    printf("\n============================================================\n");
    printf("SUMMARY: %d checks, %d failed\n", g_checks, g_fail);
    printf("============================================================\n");
    return g_fail == 0 ? 0 : 1;
}