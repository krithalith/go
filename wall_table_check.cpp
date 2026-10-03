// Checks the region + wall table against the full-board solution for one komi.
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=5 -DRN=5 -DKOMI=24.5f wall_table_check.cpp -o wtc
//   ./wtc -B -r /data/go/auto      (a dump made by test_ref_retro_dense_run -d; without -r it solves)
// Every wall position is a state of the full game, so its value there must match the table:
//   white wall:  black wins  <=>  lower margin > komi      black does not lose  <=>  upper margin > komi
//   black wall (colours and mover exchanged):
//                white wins  <=>  lower margin > -komi     white does not lose  <=>  upper margin > -komi
// for white-to-move table states (stored) and black-to-move ones (one ply). The only difference
// between the two games is that the table's wall owner never fills a wall eye; a mismatch means
// that filling an eye changes a value somewhere.
#include "ref_retro_dense.hpp"
#include "wall_table.hpp"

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
    using T = WallTable<RM, RN>;
    std::string path;
    bool anyBenson = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-r") && i + 1 < argc) path = argv[++i];
        else if (!strcmp(argv[i], "-B")) anyBenson = true;
        else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    printf("wall table check %dx%d komi %.1f\n", RM, RN, KOMI);
    T lo, hi;
    lo.verbose = hi.verbose = false;
    lo.solve(true), hi.solve(false);
    printf("  tables: %llu white-to-move states\n", lo.nStates);

    D d;
    d.verbose = false;
    if (!path.empty()) {
        std::string name = D::autoDumpName();
        if (path.size() >= 5 && path.compare(path.size() - 5, 5, "/auto") == 0) path = path.substr(0, path.size() - 4) + name;
        else if (path.back() == '/') path += name;
        if (anyBenson) {
            char mine[16], other[16];
            snprintf(mine, sizeof mine, "-benson%d-", (int)USE_BENSON);
            snprintf(other, sizeof other, "-benson%d-", (int)!USE_BENSON);
            FILE *f   = fopen(path.c_str(), "rb");
            size_t at = path.rfind(mine);
            if (f) fclose(f);
            else if (at != std::string::npos) path.replace(at, strlen(mine), other);
        }
        if (!d.loadValues(path.c_str(), anyBenson)) return 1;
        printf("  loaded %s\n", path.c_str());
    } else d.solve();

    // counts[wall colour][mover is the wall owner][kind]: 0 = states, 1 = lower mismatches, 2 = upper mismatches
    u64 cnt[2][2][3] = {};
    int shown = 0;
#pragma omp parallel
    {
        u64 loc[2][2][3] = {};
        const long long nb = 1LL << T::RC;
#pragma omp for schedule(dynamic, 64) nowait
        for (long long bl = 0; bl < nb; bl++) {
            u32 b = (u32)bl;
            if (!T::canonBlack(b)) continue;
            u32 comp = (u32)T::REGION & ~b;
            u64 base = lo.offset[b], n = 1ULL << __builtin_popcount(comp);
            for (u64 s = 0; s < n; s++) {
                if (!lo.boards.get(base + s)) continue;
                u32 w   = _pdep_u32((u32)s, comp);
                u64 wf  = (u64)w | T::WALL, e = T::FULL & ~((u64)b | wf);
                for (int ownerToMove = 0; ownerToMove < 2; ownerToMove++) {
                    // Table colours: white = wall owner. Its ko points when it is to move, else black's.
                    u64 kos = ownerToMove ? T::koMask(b, e) : T::koMask(wf, e);
                    for (int k = -1; k < T::C; k++) {
                        if (k >= 0 && !(kos >> k & 1)) continue;
                        int l = ownerToMove ? lo.W(b, wf, k) : lo.blackToMove(b, wf, k);
                        int h = ownerToMove ? hi.W(b, wf, k) : hi.blackToMove(b, wf, k);
                        for (int wallBlack = 0; wallBlack < 2; wallBlack++) {
                            float komi = wallBlack ? -KOMI : KOMI;
                            D::St st   = wallBlack ? D::St{(u32)wf, b, k, ownerToMove ? 1 : 2}
                                                   : D::St{b, (u32)wf, k, ownerToMove ? 2 : 1};
                            PlayResult r = d.resultOf(st);
                            // Region player wins / does not lose.
                            bool wins   = wallBlack ? r.isLoss() : r.isWin();
                            bool noLoss = wallBlack ? !r.isWin() : !r.isLoss();
                            bool badLo = wins != lo.exceeds(l, komi), badHi = noLoss != hi.exceeds(h, komi);
                            loc[wallBlack][ownerToMove][0]++;
                            loc[wallBlack][ownerToMove][1] += badLo;
                            loc[wallBlack][ownerToMove][2] += badHi;
                            if (badLo || badHi) {
#pragma omp critical
                                if (shown++ < 5) {
                                    printf("  mismatch (%s wall, %s to move, ko %d): full game %s, table margin lower %+d upper %+d\n",
                                           wallBlack ? "black" : "white", ownerToMove ? "wall owner" : "region player", k,
                                           D::name(r), l - T::C, h - T::C);
                                    for (int i = 0; i < T::C; i++)
                                        printf("%c%s", (b >> i & 1) ? (wallBlack ? 'O' : 'X') : (wf >> i & 1) ? (wallBlack ? 'X' : 'O') : '.',
                                               i % RN == RN - 1 ? "\n" : " ");
                                }
                            }
                        }
                    }
                }
            }
        }
#pragma omp critical
        for (int a = 0; a < 2; a++)
            for (int m = 0; m < 2; m++)
                for (int j = 0; j < 3; j++) cnt[a][m][j] += loc[a][m][j];
    }
    u64 bad = 0;
    for (int a = 0; a < 2; a++)
        for (int m = 0; m < 2; m++) {
            printf("  %s wall, %-13s to move: %llu states, %llu lower mismatches, %llu upper mismatches\n",
                   a ? "black" : "white", m ? "wall owner" : "region player", (unsigned long long)cnt[a][m][0],
                   (unsigned long long)cnt[a][m][1], (unsigned long long)cnt[a][m][2]);
            bad += cnt[a][m][1] + cnt[a][m][2];
        }
    printf("%s\n", bad ? "*** MISMATCHES ***" : "table agrees with the full game (canonical boards, all ko states)");
    return bad != 0;
}
