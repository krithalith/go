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
//   -G K        K small certificates (seeds 1..K) by a depth-first proof search: real proofs, no
//               cycles, see smallCertificate(). Prints each size and min / mean / max. Single-threaded,
//               cost proportional to the search, so it also works for certificates of a tiny
//               fraction of 5x5.
//   -S MOVES    start -G from the position after these moves instead of the empty board, e.g.
//               -S 1,2 or -S "2,2 1,2 pass" (row,col from 0, black first). The winner there proves.
//   -H H        move order for -G: 0 random, 1 fewest opponent replies, 2 fewest new states (default).
//   -L DEPTH    give up lines longer than DEPTH plies in -G (default: no limit). Shorter lines mean a
//               smaller certificate, but if DEPTH is below the true distance to the end the search
//               fails exhaustively first (possibly very slowly) and restarts 25% deeper.
//   -n CAP      stop a -G search after CAP proven states (default 2000000000, about 16 GB of table).
//   -B          with -r: accept a dump made with the other Benson setting (the values of all states
//               are the same; with Benson the game just ends earlier). -r dir/auto then looks for
//               the other setting's file name if this one's does not exist.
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
    bool maps = true, anyBenson = false;
    int randomCerts = 0, smallCerts = 0, heuristic = 2;
    unsigned long long cap = 2000000000ULL, depthCap = 0;
    std::vector<int> startMoves;
    std::string startText;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-d") && i + 1 < argc) dumpPath = argv[++i];
        else if (!strcmp(argv[i], "-r") && i + 1 < argc) readPath = argv[++i];
        else if (!strcmp(argv[i], "-O")) maps = false;
        else if (!strcmp(argv[i], "-R") && i + 1 < argc) randomCerts = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-G") && i + 1 < argc) smallCerts = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-H") && i + 1 < argc) heuristic = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) cap = strtoull(argv[++i], nullptr, 10);
        else if (!strcmp(argv[i], "-B")) anyBenson = true;
        else if (!strcmp(argv[i], "-L") && i + 1 < argc) depthCap = strtoull(argv[++i], nullptr, 10);
        else if (!strcmp(argv[i], "-S") && i + 1 < argc) {
            startText = argv[++i];
            for (char *tok = strtok(argv[i], " ;"); tok; tok = strtok(nullptr, " ;")) {
                int r, c;
                if (!strcmp(tok, "pass")) startMoves.push_back(-1);
                else if (sscanf(tok, "%d,%d", &r, &c) == 2 && r >= 0 && r < RM && c >= 0 && c < RN)
                    startMoves.push_back(r * RN + c);
                else { fprintf(stderr, "-S: bad move '%s' (want row,col or pass)\n", tok); return 2; }
            }
        }
        else { fprintf(stderr, "unknown option %s (see the comment at the top of the source)\n", argv[i]); return 2; }
    }
    if (dumpPath) dumpStr = resolve(dumpPath), dumpPath = dumpStr.c_str();
    if (readPath) {
        readStr = resolve(readPath);
        if (anyBenson) { // fall back to the other setting's automatic name
            char mine[16], other[16];
            snprintf(mine, sizeof mine, "-benson%d-", (int)USE_BENSON);
            snprintf(other, sizeof other, "-benson%d-", (int)!USE_BENSON);
            FILE *f  = fopen(readStr.c_str(), "rb");
            size_t at = readStr.rfind(mine);
            if (f) fclose(f);
            else if (at != std::string::npos) readStr.replace(at, strlen(mine), other);
        }
        readPath = readStr.c_str();
    }
    printf("DenseRetro %dx%d komi %.1f (Benson %d)\n", RM, RN, KOMI, (int)USE_BENSON);
    D d;
    auto t0 = std::chrono::steady_clock::now();
    if (readPath) {
        if (!d.loadValues(readPath, anyBenson)) return 1;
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
    if (smallCerts > 0) {
        D::St start;
        if (!d.stateAfter(startMoves, start)) { fprintf(stderr, "-S: illegal move, or the game ends\n"); return 2; }
        printf("small certificates from %s%s, %s to move:\n", startMoves.empty() ? "the empty board" : "the position after ",
               startText.c_str(), start.player == 1 ? "black" : "white");
        u64 mn = ~0ULL, mx = 0;
        double sum = 0;
        int n = 0;
        for (int k = 1; k <= smallCerts; k++) {
            auto st = d.smallCertificate(start, heuristic, (u64)k, cap, nullptr, (size_t)depthCap);
            if (!st.ok) continue;
            mn = std::min(mn, st.states), mx = std::max(mx, st.states), sum += st.states, n++;
        }
        if (n)
            printf("small certificates (%d seeds): min %llu  mean %.0f  max %llu states (min = %.6f%% of %llu)\n\n", n,
                   (unsigned long long)mn, sum / n, (unsigned long long)mx, 100.0 * mn / d.nStates,
                   (unsigned long long)d.nStates);
    }
}
