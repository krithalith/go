// DenseRetro driver.
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=4 -DRN=5 -DKOMI=0.5f test_ref_retro_dense_run.cpp -o out
//   ./out [options]         (add -DREF_USE_BENSON=false for the no-Benson game)
// Options:
//   -d FILE     after solving, dump every state's value to FILE (2 bits per state, see dumpValues()).
//               A last path component "auto" (or a path ending in '/') is replaced by a name with all
//               parameters, e.g. -d /data/go/auto -> /data/go/markov-5x5-komi0.5-benson1-densesym1-wdl2.bin
//   -r FILE     don't solve: build the index and read the values from a dump made with -d
//               (same "auto" rule, so -r /data/go/auto finds the file -d /data/go/auto wrote).
//   -R K        K random certificates from the empty board (seeds 1..K): one random winning move
//               for the winner, every move for the loser; not checked for cycles. Prints each size
//               and min / mean / max. For a drawn root, one set per side (non-losing moves).
//   -O          skip the opening move maps.
#include "ref_retro_dense.hpp"
#include <cstring>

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
    // Line-buffered stdout, so progress shows up at once even when piped (e.g. into tee).
    setvbuf(stdout, nullptr, _IOLBF, 0);
    using D = DenseRetro<RM, RN, KOMI>;
    const char *dumpPath = nullptr, *readPath = nullptr;
    // "auto", "dir/auto" or "dir/" -> the automatic name (in that directory).
    auto resolve = [](const char *p) {
        std::string s = p, name = D::autoDumpName();
        if (s == "auto") return name;
        if (s.size() >= 5 && s.compare(s.size() - 5, 5, "/auto") == 0) return s.substr(0, s.size() - 4) + name;
        if (!s.empty() && s.back() == '/') return s + name;
        return s;
    };
    std::string dumpStr, readStr;
    bool maps = true;
    int randomCerts = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-d") && i + 1 < argc) dumpPath = argv[++i];
        else if (!strcmp(argv[i], "-r") && i + 1 < argc) readPath = argv[++i];
        else if (!strcmp(argv[i], "-O")) maps = false;
        else if (!strcmp(argv[i], "-R") && i + 1 < argc) randomCerts = atoi(argv[++i]);
        else { fprintf(stderr, "unknown option %s (see the comment at the top of the source)\n", argv[i]); return 2; }
    }
    if (dumpPath) dumpStr = resolve(dumpPath), dumpPath = dumpStr.c_str();
    if (readPath) readStr = resolve(readPath), readPath = readStr.c_str();
    printf("DenseRetro %dx%d komi %.1f (Benson %d)\n", RM, RN, KOMI, (int)USE_BENSON);
    D d;
    auto t0 = std::chrono::steady_clock::now();
    if (readPath) {
        if (!d.loadValues(readPath)) return 1;
        auto a = d.absCounts();
        printf("  loaded %s: %llu states [%.1fs] | black wins %llu  draw %llu  white wins %llu\n", readPath,
               (unsigned long long)d.nStates,
               std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), (unsigned long long)a[0],
               (unsigned long long)a[1], (unsigned long long)a[2]);
    } else {
        d.solve();
    }
    printf("root: %s", d.name(d.rootValue()));
    if (d.rootDist) printf(", distance to end %d", d.rootDist);
    printf("\n\n");
    if (dumpPath) {
        auto t1 = std::chrono::steady_clock::now();
        if (!d.dumpValues(dumpPath)) return 1;
        printf("dumped %llu values to %s (%.1f GB) [%.1fs]\n\n", (unsigned long long)d.nStates, dumpPath,
               (64 + (d.nStates + 3) / 4) / 1e9,
               std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count());
    }
    if (maps) d.printOpeningMaps();
    if (randomCerts > 0) {
        for (int side : d.rootValue().isDraw() ? std::vector<int>{1, 2} : std::vector<int>{0}) {
            u64 mn = ~0ULL, mx = 0;
            double sum = 0;
            int prover = 0;
            for (int k = 1; k <= randomCerts; k++) {
                auto t1 = std::chrono::steady_clock::now();
                auto st = d.certificate(side, (u64)k);
                prover  = st.prover;
                mn = std::min(mn, st.states), mx = std::max(mx, st.states), sum += st.states;
                printf("    (seed %d, %.1fs)\n", k, std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count());
            }
            printf("random certificates for %s (%d seeds): min %llu  mean %.0f  max %llu states (%.4f%% of %llu)\n\n",
                   prover == 1 ? "black" : "white", randomCerts, (unsigned long long)mn, sum / randomCerts,
                   (unsigned long long)mx, 100.0 * sum / randomCerts / d.nStates, (unsigned long long)d.nStates);
        }
    }
}