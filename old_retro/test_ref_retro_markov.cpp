// Usage: g++ -std=c++20 -O3 -DRM=4 -DRN=4 -DKOMI=0.5f test_ref_retro_markov.cpp -o out && ./out [pvPlies]
#include "ref_retro_markov.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>

#ifndef RM
#define RM 3
#endif
#ifndef RN
#define RN 3
#endif
#ifndef KOMI
#define KOMI 0.5f
#endif

int main(int argc, char **argv) {
    using R = RefRetroMarkov<RM, RN, KOMI>;
    printf("RefRetroMarkov %dx%d komi %.1f\n", RM, RN, KOMI);
    auto t0 = std::chrono::steady_clock::now();
    R retro;
    retro.build();
    auto t1 = std::chrono::steady_clock::now();
    retro.solve();
    auto t2 = std::chrono::steady_clock::now();
    printf("build %.1fs, solve %.1fs\n", std::chrono::duration<double>(t1 - t0).count(),
           std::chrono::duration<double>(t2 - t1).count());
    retro.minimalRebuild(0, false);
    retro.minimalRebuild(0, true);
    if (retro.rootValue() == DRAW) { // draw: both sides hold a non-loss witness
        retro.minimalRebuild(2, false);
        retro.minimalRebuild(2, true);
    }
    if (argc > 1) {
        printf("\nPrincipal variation from the empty board:\n");
        retro.printLine(R::rootState(), atoi(argv[1]));
    }
}