// Compare a plain and a painted wall table dump (wall_table -d, without / with -DWALLPAINT=1) of the
// same board, state by state, without unpacking: the margin distribution of each, how much black
// loses per state, and the black wins at every komi.
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=6 -DRN=6 table_diff.cpp -o tdiff
//   ./tdiff PLAIN.bin PAINTED.bin
// Margins are whole-table margins (black area - white area, the wall counted white), as in the
// wall_table log; "bottom" is black gets nothing.
#include "wall_table.hpp"
#include <algorithm>
#include <cstdio>

#ifndef RM
#define RM 6
#endif
#ifndef RN
#define RN 6
#endif

using P = WallTable<RM, RN, 6, -1, 0, 0>;
using Q = WallTable<RM, RN, 6, -1, 0, 1>;
static_assert(P::MINMARGIN == Q::MINMARGIN, "same board");
constexpr int L = 64; // levels (6 bits)

// Value of a non-ko slot: 0 (the bottom) when the board is not stored.
template <class T>
static int slotValue(const T &t, unsigned long long slot) {
    const unsigned long long wi = slot >> 6, pw = t.pres[wi >> 6], below = (1ULL << (wi & 63)) - 1;
    if (!(pw >> (wi & 63) & 1)) return 0;
    const unsigned long long r = t.presDir[wi >> 6] + __builtin_popcountll(pw & below), wd = t.words[r];
    if (!(wd >> (slot & 63) & 1)) return 0;
    unsigned long long i = t.wordBase[r / 8] + __builtin_popcountll(wd & ((1ULL << (slot & 63)) - 1));
    for (unsigned long long k = r & ~7ULL; k < r; k++) i += __builtin_popcountll(t.words[k]);
    return t.pget(t.pval, i);
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc != 3) { fprintf(stderr, "usage: %s PLAIN.bin PAINTED.bin\n", argv[0]); return 2; }
    static P p;
    static Q q;
    p.verbose = q.verbose = false;
    auto t0   = std::chrono::steady_clock::now();
    auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    printf("%dx%d tables (%dx%d region)\n", RM, RN, RM - 2, RN);
    if (!p.load(argv[1]) || !q.load(argv[2])) return 1;
    printf("  loaded %s (plain) and %s (painted) [%.0fs]\n", argv[1], argv[2], secs());

    // joint[a][b]: states with plain level a and painted level b (at least one above the bottom).
    static unsigned long long joint[L][L];
    const long long nb = 1LL << P::RC;
#pragma omp parallel
    {
        static thread_local unsigned long long loc[L][L];
        for (auto &row : loc) std::fill(row, row + L, 0ULL);
#pragma omp for schedule(dynamic, 256)
        for (long long bl = 0; bl < nb; bl++) {
            const unsigned b = (unsigned)bl;
            if (!P::canonBlack(b)) continue;
            const unsigned long long base = p.offset[b], cnt = 1ULL << __builtin_popcount((unsigned)P::REGION & ~b);
            for (unsigned long long s = 0; s < cnt; s++) {
                const int a = slotValue(p, base + s), c = slotValue(q, base + s);
                if (a | c) loc[a][c]++;
            }
        }
#pragma omp critical(tdiff)
        for (int a = 0; a < L; a++)
            for (int c = 0; c < L; c++) joint[a][c] += loc[a][c];
    }
    // Ko states: both key lists are sorted (slot << 5 | ko); walk them together.
    for (size_t i = 0, j = 0; i < p.koKey.size() || j < q.koKey.size();) {
        const unsigned long long ki = i < p.koKey.size() ? p.koKey[i] : ~0ULL, kj = j < q.koKey.size() ? q.koKey[j] : ~0ULL;
        int a = 0, c = 0;
        if (ki <= kj) a = p.pget(p.kval, i++);
        if (kj <= ki) c = q.pget(q.kval, j++);
        if (a | c) joint[a][c]++;
    }
    printf("  compared [%.0fs]\n", secs());

    const int M0 = P::MINMARGIN;
    unsigned long long histP[L] = {}, histQ[L] = {}, alive = 0;
    for (int a = 0; a < L; a++)
        for (int c = 0; c < L; c++) histP[a] += joint[a][c], histQ[c] += joint[a][c], alive += joint[a][c];
    const unsigned long long aliveP = alive - histP[0], aliveQ = alive - histQ[0];
    printf("\nstates with life: plain %llu, painted %llu (%.3f%% fewer)\n", aliveP, aliveQ, 100.0 * (aliveP - aliveQ) / aliveP);
    printf("\nblack's guaranteed margin       plain                 painted\n");
    for (int v = 1; v < L; v++)
        if (histP[v] || histQ[v])
            printf("  %+4d : %14llu %8.4f%%  %14llu %8.4f%%   (of the states with life)\n", v + M0, histP[v], 100.0 * histP[v] / aliveP,
                   histQ[v], 100.0 * histQ[v] / aliveP);

    printf("\nplain minus painted, over the states where plain has life (margin points; 'dead' = painted bottom):\n");
    unsigned long long dhist[L] = {}, dead = 0, better = 0;
    for (int a = 1; a < L; a++)
        for (int c = 0; c < L; c++) {
            if (!joint[a][c]) continue;
            if (c == 0) dead += joint[a][c];
            else if (c > a) better += joint[a][c];
            else dhist[a - c] += joint[a][c];
        }
    for (int d = 0; d < L; d++)
        if (dhist[d]) printf("  %+3d : %14llu (%.4f%%)\n", d, dhist[d], 100.0 * dhist[d] / aliveP);
    printf("  dead: %14llu (%.4f%%)\n", dead, 100.0 * dead / aliveP);
    unsigned long long revived = 0;
    for (int c = 1; c < L; c++) revived += joint[0][c];
    if (better || revived) printf("  *** painted above plain: %llu states, alive only when painted: %llu (unexpected) ***\n", better, revived);

    printf("\nblack's margin above k (whole-table margin, wall counted white; region margin = this - (%d)), plain vs painted:\n", P::OUTSIDE);
    for (int k = 1; k < L; k++) { // margin > k - 0.5 + M0  <=>  level >= k
        unsigned long long wp = 0, wq = 0;
        for (int a = k; a < L; a++) wp += histP[a];
        for (int c = k; c < L; c++) wq += histQ[c];
        if (!wp) break;
        printf("  k = %+6.1f: plain %14llu, painted %14llu (%.3f%% lost)\n", k + M0 - 0.5, wp, wq, 100.0 * (wp - wq) / wp);
    }
    printf("[%.0fs]\n", secs());
    return 0;
}
