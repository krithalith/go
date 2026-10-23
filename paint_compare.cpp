// How much does painting cost? Solves a wall table both ways (plain, and PAINT: black chains white
// captures next to the wall group become part of the wall) and compares every state.
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=5 -DRN=5 paint_compare.cpp -o paintc && ./paintc
#include "wall_table.hpp"
#include <cstdio>
#include <map>

#ifndef RM
#define RM 5
#endif
#ifndef RN
#define RN 5
#endif

int main() {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    using P = WallTable<RM, RN, 6, -1, 0, 0>;
    using Q = WallTable<RM, RN, 6, -1, 0, 1>;
    static P plain;
    static Q painted;
    plain.verbose = painted.verbose = false;
    auto t0 = std::chrono::steady_clock::now();
    auto st = plain.solve(true, true);
    printf("%dx%d wall table (%dx%d region), %llu states\n", RM, RN, RM - 2, RN, (unsigned long long)plain.nStates);
    printf("  plain:   %d sweeps, %.2f evaluations per state [%.1fs]\n", st.sweeps, (double)st.evaluated / plain.nStates, st.seconds);
    auto sq = painted.solve(true, true);
    printf("  painted: %d sweeps, %.2f evaluations per state [%.1fs]\n", sq.sweeps, (double)sq.evaluated / painted.nStates, sq.seconds);
    // Check the painted table against plain full sweeps of itself (the dirty bits miss painted predecessors).
    static Q ref;
    ref.verbose = false;
    ref.solve(true, false);
    unsigned long long refDiff = 0;
    for (unsigned long long i = 0; i < painted.nStates; i++) refDiff += painted.get(i) != ref.get(i);
    printf("  painted, dirty sweeps vs full sweeps: %llu states differ %s\n", refDiff, refDiff ? "*** MISMATCH ***" : "(OK)");

    std::map<int, unsigned long long> hist; // plain - painted (margin points)
    unsigned long long n = plain.nStates;
    for (unsigned long long i = 0; i < n; i++) hist[plain.get(i) - painted.get(i)]++;
    printf("  plain minus painted, in margin points (both tables: black's guaranteed margin):\n");
    for (auto [d, c] : hist) printf("    %+3d: %12llu states (%.3f%%)\n", d, c, 100.0 * c / n);
    // At each komi: states black wins in the plain table but not in the painted one.
    printf("  black wins (white to move) at komi k, plain vs painted:\n");
    for (int k = 0; k < (int)plain.thresholds.size(); k++) {
        unsigned long long wp = 0, wq = 0;
        for (unsigned long long i = 0; i < n; i++) wp += plain.get(i) > k, wq += painted.get(i) > k;
        if (wp == 0 || wp == n) continue;
        const float komi = plain.thresholds[k] - P::OUTSIDE; // as a region-only komi
        printf("    region margin > %5.1f: plain %12llu, painted %12llu (%.3f%% lost)\n", komi, wp, wq, 100.0 * (wp - wq) / wp);
    }
    printf("  [%.1fs]\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
}
