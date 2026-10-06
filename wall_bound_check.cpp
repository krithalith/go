// Exhaustive check of the wall-table bounds against a dense solution for one komi: for every
// state of the board (every k-th board with -k), whenever a table claims a winner the solution
// must agree. Also reports how many states each kind of table decides.
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=5 -DRN=5 -DKOMI=2.5f wall_bound_check.cpp -o wbc
//   ./wbc -B -r /data/go/auto [-O overhang-table-dump] [-k 20]
// Without -r it solves the board densely first (small boards). -a adds the Benson bonus (needs
// a build with Benson).
#include "ref_retro_dense.hpp"
#include "wall_bound.hpp"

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
    using D  = DenseRetro<RM, RN, KOMI>;
    using St = D::St;
    std::string readPath;
    const char *overFile = nullptr;
    bool anyBenson = false, bonus = false;
    long long stride = 1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-r") && i + 1 < argc) readPath = argv[++i];
        else if (!strcmp(argv[i], "-O") && i + 1 < argc) overFile = argv[++i];
        else if (!strcmp(argv[i], "-k") && i + 1 < argc) stride = atoll(argv[++i]);
        else if (!strcmp(argv[i], "-B")) anyBenson = true;
        else if (!strcmp(argv[i], "-a")) bonus = true;
        else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    printf("wall bound check %dx%d komi %.1f (Benson %d)%s\n", RM, RN, KOMI, (int)USE_BENSON, bonus && USE_BENSON ? ", with the Benson bonus" : "");
    if constexpr (USE_BENSON) D::Fast::bensonTable();
    D d;
    d.verbose = false;
    if (!readPath.empty()) {
        std::string name = D::autoDumpName();
        if (readPath.size() >= 5 && readPath.compare(readPath.size() - 5, 5, "/auto") == 0) readPath = readPath.substr(0, readPath.size() - 4) + name;
        else if (readPath.back() == '/') readPath += name;
        if (anyBenson) {
            char mine[16], other[16];
            snprintf(mine, sizeof mine, "-benson%d-", (int)USE_BENSON);
            snprintf(other, sizeof other, "-benson%d-", (int)!USE_BENSON);
            FILE *fp  = fopen(readPath.c_str(), "rb");
            size_t at = readPath.rfind(mine);
            if (fp) fclose(fp);
            else if (at != std::string::npos) readPath.replace(at, strlen(mine), other);
        }
        if (!d.loadValues(readPath.c_str(), anyBenson)) return 1;
        printf("  loaded %s\n", readPath.c_str());
    } else d.solve();

    WallBound<RM, RN, RM, RN, KOMI> wbA;
    WallBound<RN, RM, RM, RN, KOMI> wbB;
    WallBound<RM + 1, RN, RM, RN, KOMI> wbC;
    WallBound<RN + 1, RM, RM, RN, KOMI> wbD;
    bool useA = RM >= 3 && wbA.init(nullptr), useB = RM != RN && RN >= 3 && wbB.init(nullptr);
    bool useC = wbC.init(overFile), useD = RM != RN && wbD.init(nullptr);

    // a = states, b = decided by a plain table, c = wrong; d = decided by an overhanging table,
    // e = wrong; f = decided by either.
    int shown = 0;
    auto tot = d.walkParallel([&](D::Mask b, D::Mask w, u64 bi, const u64 *koIdx, int nk, D::Acc &acc) {
        if (bi % (u64)stride) return;
        auto one = [&](int player, int ko, u64 idx) {
            St s{b, w, ko, player};
            int c = d.get(idx), truth = D::pending(c) ? 0 : ((player == 1) == D::isWin(c)) ? 1 : -1;
            int plain = useA ? wbA.decide(s, bonus) : 0;
            if (!plain && useB) plain = wbB.decide(s, bonus);
            int over = useC ? wbC.decide(s, bonus) : 0;
            if (!over && useD) over = wbD.decide(s, bonus);
            acc.a++;
            acc.b += plain != 0, acc.c += plain != 0 && plain != truth;
            acc.d += over != 0, acc.e += over != 0 && over != truth;
            acc.f += plain != 0 || over != 0;
            if ((plain && plain != truth) || (over && over != truth)) {
#pragma omp critical
                if (shown++ < 5) {
                    printf("  violation: plain table says %d, overhanging says %d, the solution %d (+1 black wins, -1 white wins, 0 %s)\n",
                           plain, over, truth, "draw / undecided");
                    for (int i = 0; i < RM * RN; i++)
                        printf("%s%c%s", i % RN ? " " : "      ", (b >> i & 1) ? 'X' : (w >> i & 1) ? 'O' : i == ko ? '*' : '.', i % RN == RN - 1 ? "\n" : "");
                    printf("      %s to move\n", player == 1 ? "black" : "white");
                }
            }
        };
        one(1, -1, 2 * bi);
        one(2, -1, 2 * bi + 1);
        if (nk) {
            int pl[2 * RM * RN], cell[2 * RM * RN];
            d.koList(b, w, d.stabOf(b, w), pl, cell, nk);
            for (int j = 0; j < nk; j++) one(pl[j], cell[j], koIdx[j]);
        }
    }, d.nStates > 100000000 ? "check" : nullptr);
    printf("  states checked: %llu%s\n", (unsigned long long)tot.a, stride > 1 ? " (a sample)" : "");
    printf("  plain wall tables:       decide %llu (%.3f%%), violations %llu %s\n", (unsigned long long)tot.b, 100.0 * tot.b / tot.a,
           (unsigned long long)tot.c, tot.c ? "*** ERROR ***" : "(OK)");
    printf("  overhanging wall tables: decide %llu (%.3f%%), violations %llu %s\n", (unsigned long long)tot.d, 100.0 * tot.d / tot.a,
           (unsigned long long)tot.e, tot.e ? "*** ERROR ***" : "(OK)");
    printf("  either:                  decide %llu (%.3f%%)\n", (unsigned long long)tot.f, 100.0 * tot.f / tot.a);
    return tot.c || tot.e;
}
