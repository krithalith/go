// Draw analysis on a DenseRetro dump.
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=5 -DRN=5 -DKOMI=0.5f dense_draws.cpp -o draws
//   ./draws -r /data/go/auto [options]            (build with the same -DREF_USE_BENSON as the dump)
// Options:
//   -r FILE   the dump (required; "auto" / "dir/auto" / "dir/" as in test_ref_retro_dense_run.cpp)
//   -p P      draw lines from drawn positions within P plies of the empty board (default 2)
//   -l K      show at most K opening draw lines (default 6)
//   -c        census: draw states by stone count / ko / mover ahead
//   -s K      cycle statistics over K random draw states (default 0 = off)
//   -e K      print K of those sampled cycles as examples (default 3)
//   -n NODES  search cap per line, in positions (default 2000000)
//   -x SEED   seed for the random draw states (default 1)
#include "dense_draws.hpp"
#include <cstring>

#ifndef RM
#define RM 5
#endif
#ifndef RN
#define RN 5
#endif
#ifndef KOMI
#define KOMI 0.5f
#endif

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    using D = DenseRetro<RM, RN, KOMI>;
    auto resolve = [](const char *p) {
        std::string s = p, name = D::autoDumpName();
        if (s == "auto") return name;
        if (s.size() >= 5 && s.compare(s.size() - 5, 5, "/auto") == 0) return s.substr(0, s.size() - 4) + name;
        if (!s.empty() && s.back() == '/') return s + name;
        return s;
    };
    std::string path;
    int plies = 2, lines = 6, samples = 0, examples = 3;
    bool census = false;
    size_t cap = 2000000;
    u64 seed = 1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-r") && i + 1 < argc) path = resolve(argv[++i]);
        else if (!strcmp(argv[i], "-p") && i + 1 < argc) plies = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-l") && i + 1 < argc) lines = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-c")) census = true;
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) samples = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-e") && i + 1 < argc) examples = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) cap = strtoull(argv[++i], nullptr, 10);
        else if (!strcmp(argv[i], "-x") && i + 1 < argc) seed = strtoull(argv[++i], nullptr, 10);
        else { fprintf(stderr, "unknown option %s (see the comment at the top of the source)\n", argv[i]); return 2; }
    }
    if (path.empty()) { fprintf(stderr, "need -r FILE (a dump made with test_ref_retro_dense_run -d)\n"); return 2; }

    printf("Draw analysis %dx%d komi %.1f (Benson %d), dump %s\n", RM, RN, KOMI, (int)USE_BENSON, path.c_str());
    D d;
    d.verbose = false;
    auto t0   = std::chrono::steady_clock::now();
    if (!d.loadValues(path.c_str())) return 1;
    auto a = d.absCounts();
    printf("loaded %llu states [%.0fs]: black wins %llu  draw %llu  white wins %llu | root %s\n\n",
           (unsigned long long)d.nStates, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(),
           (unsigned long long)a[0], (unsigned long long)a[1], (unsigned long long)a[2], D::name(d.rootValue()));

    DenseDraws<D> dd(d);
    if (census) dd.census();

    // Principal draw lines from the opening.
    auto ops = dd.drawOpenings(plies);
    printf("Drawn positions within %d plies of the empty board: %zu (one per symmetry class)\n", plies, ops.size());
    for (auto &o : ops) {
        printf("  ");
        if (o.moves.empty()) printf("(empty board)");
        for (size_t i = 0; i < o.moves.size(); i++)
            printf("%s%c %s", i ? ", " : "", i % 2 ? 'W' : 'B', dd.moveName(o.moves[i]).c_str());
        printf("\n");
    }
    printf("\n");
    for (int i = 0; i < (int)ops.size() && i < lines; i++) {
        std::string title = "Draw line after";
        if (ops[i].moves.empty()) title = "Draw line from the empty board";
        for (size_t j = 0; j < ops[i].moves.size(); j++)
            title += std::string(j ? "," : "") + " " + (j % 2 ? "W " : "B ") + dd.moveName(ops[i].moves[j]);
        title += ":";
        dd.printLasso(dd.findLasso(ops[i].s, cap), title.c_str());
    }

    if (samples > 0) dd.sampleCycles((size_t)samples, seed, cap, examples);
}
