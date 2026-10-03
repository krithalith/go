// Region + white wall table for every komi at once (see wall_table.hpp).
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=5 -DRN=5 wall_table.cpp -o wall_table && ./wall_table
// Options:
//   -u    also solve the upper table (black does not lose) and print the lower / upper gap
//   -f    also solve the lower table with plain full sweeps and compare (checks the dirty marking)
//   -q LIST   also solve a coarse lower table in 4 bits per state with these komi thresholds
//             (comma separated, at most 15, e.g. -q -24.5,-8.5,-0.5,0.5,2.5,4.5) and compare it
//             with the exact one rounded down
//   -d FILE   dump the table solved last (the coarse one with -q, else the exact lower table)
#include "wall_table.hpp"
#include <cstring>

#ifndef RM
#define RM 5
#endif
#ifndef RN
#define RN 5
#endif

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    bool upper = false, full = false;
    std::vector<float> coarse;
    const char *dumpPath = nullptr;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-u")) upper = true;
        else if (!strcmp(argv[i], "-f")) full = true;
        else if (!strcmp(argv[i], "-d") && i + 1 < argc) dumpPath = argv[++i];
        else if (!strcmp(argv[i], "-q") && i + 1 < argc) {
            for (char *t = strtok(argv[++i], ","); t; t = strtok(nullptr, ",")) coarse.push_back((float)atof(t));
            std::sort(coarse.begin(), coarse.end());
        }
        else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    using T = WallTable<RM, RN>;
    printf("WallTable %dx%d: %dx%d region above a white wall, white to move, modulo mirror\n", RM, RN, RM - 2, RN);
    T lo;
    lo.buildIndex();
    printf("lower table (black's guaranteed margin):\n");
    lo.solve(true, true);
    auto h = lo.histogram();
    printf("  margin : states\n");
    for (int v = 0; v <= lo.top; v++)
        if (h[v]) printf("  %+4d : %llu (%.3f%%)\n", v - T::C, h[v], 100.0 * h[v] / lo.nStates);
    if (full) {
        T ref;
        ref.verbose = false;
        ref.buildIndex();
        ref.verbose = true;
        printf("lower table by full sweeps:\n");
        ref.solve(true, false);
        unsigned long long diff = 0;
        for (unsigned long long i = 0; i < lo.nStates; i++) diff += lo.get(i) != ref.get(i);
        printf("  dirty-bit result vs full sweeps: %llu values differ %s\n", diff, diff ? "*** MISMATCH ***" : "(OK)");
    }
    if (upper) {
        T hi;
        hi.verbose = false;
        hi.buildIndex();
        hi.verbose = true;
        printf("upper table (the margin black cannot be kept below):\n");
        hi.solve(false, true);
        unsigned long long gap = 0, bad = 0;
        for (unsigned long long i = 0; i < lo.nStates; i++) gap += hi.get(i) > lo.get(i), bad += hi.get(i) < lo.get(i);
        printf("  states with upper > lower (drawn for some komi): %llu (%.3f%%); upper < lower: %llu %s\n", gap,
               100.0 * gap / lo.nStates, bad, bad ? "*** ERROR ***" : "(OK)");
    }
    bool dumped = false;
    if (!coarse.empty()) {
        WallTable<RM, RN, 4> q;
        q.verbose = false;
        q.buildIndex();
        q.verbose    = true;
        q.thresholds = coarse;
        printf("coarse lower table, 4 bits per state, %zu thresholds:\n", coarse.size());
        q.solve(true, true);
        unsigned long long diff = 0;
        for (unsigned long long i = 0; i < lo.nStates; i++) diff += q.get(i) != q.level(lo.get(i) - T::C);
        printf("  coarse table vs exact table rounded down: %llu values differ %s\n", diff, diff ? "*** MISMATCH ***" : "(OK)");
        auto hq = q.histogram();
        for (int v = 0; v <= q.top; v++)
            printf("  level %2d (%s%.1f) : %llu\n", v, v ? "margin > " : "margin < ", coarse[v ? v - 1 : 0], hq[v]);
        if (dumpPath) dumped = q.dump(dumpPath);
    } else if (dumpPath) dumped = lo.dump(dumpPath);
    if (dumped) printf("dumped to %s\n", dumpPath);
}
