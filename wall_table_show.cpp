// Viewer for a region + wall table dumped by wall_table -d.
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=6 -DRN=6 wall_table_show.cpp -o wall_show
//   ./wall_show -r walltable-6x6.bin -m -22,5 -n 6 -s
// Options:
//   -r FILE   the dump (required)
//   -m LIST   show examples of white-to-move states with these margins (comma separated)
//   -n K      examples per margin (default 6), spread over the table
//   -l        with each example, a line of best play for both sides (passes preferred on ties)
//   -s        the empty region and every placement of one or two black stones (no white): the
//             margin with white to move and with black to move
// Boards: X black, O white (the wall is the two bottom rows), . empty, * the ko point.
#include "wall_table.hpp"
#include <string>

#ifndef RM
#define RM 6
#endif
#ifndef RN
#define RN 6
#endif
#ifndef BITS
#define BITS 6
#endif

using T   = WallTable<RM, RN, BITS>;
using u64 = unsigned long long;
static T t;

static void printBoard(u64 b, u64 wf, int ko) {
    for (int i = 0; i < T::C; i++)
        printf("%s%c%s", i % RN ? " " : "    ", (b >> i & 1) ? 'X' : (wf >> i & 1) ? 'O' : i == ko ? '*' : '.',
               i % RN == RN - 1 ? "\n" : "");
}
static std::string cell(u64 before, u64 after) { // the stone that was added
    int c = __builtin_ctzll(after & ~before);
    return std::string(1, (char)('a' + c % RN)) + std::to_string(RM - c / RN);
}
// Best play from a state; player 2 = white. Passes are preferred when they keep the value.
static void printLine(u64 b, u64 wf, int ko, int player) {
    printf("    line:");
    for (int ply = 0; ply < 60; ply++) {
        int lvS = t.level(T::margin(b, wf));
        if (player == 2) {
            int v = t.W(b, wf, ko), bv = t.blackToMove(b, wf, -1), pv = ko < 0 ? std::max(lvS, bv) : bv;
            if (pv == v) {
                printf(" W pass");
                if (ko < 0 && lvS >= v) { printf(" (white is behind at every komi below %+d: over)", T::margin(b, wf)); break; }
                ko = -1, player = 1;
                continue;
            }
            bool found = false;
            T::stoneMoves(wf, b, ko, [&](u64 w2, u64 b2, int ko2) {
                if (t.blackToMove(b2, w2, ko2) != v) return true;
                printf(" W %s", cell(wf, w2).c_str());
                wf = w2, b = b2, ko = ko2, found = true;
                return false;
            });
            if (!found) { printf(" ?"); break; }
            player = 1;
        } else {
            int v = t.blackToMove(b, wf, ko), wv = t.W(b, wf, -1), pv = ko < 0 ? std::min(lvS, wv) : wv;
            if (pv == v) {
                printf(" B pass");
                ko = -1, player = 2;
                continue;
            }
            bool found = false;
            T::stoneMoves(b, wf, ko, [&](u64 b2, u64 w2, int ko2) {
                if (t.W(b2, w2, ko2) != v) return true;
                printf(" B %s", cell(b, b2).c_str());
                b = b2, wf = w2, ko = ko2, found = true;
                return false;
            });
            if (!found) { printf(" ?"); break; }
            player = 2;
        }
    }
    printf("\n    final position:\n");
    printBoard(b, wf, -1);
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    const char *path = nullptr;
    std::vector<int> margins;
    int perMargin = 6;
    bool lines = false, small = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-r") && i + 1 < argc) path = argv[++i];
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) perMargin = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-l")) lines = true;
        else if (!strcmp(argv[i], "-s")) small = true;
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) {
            for (char *tok = strtok(argv[++i], ","); tok; tok = strtok(nullptr, ",")) margins.push_back(atoi(tok));
        } else { fprintf(stderr, "unknown option %s (see the top of the source)\n", argv[i]); return 2; }
    }
    if (!path) { fprintf(stderr, "need -r FILE\n"); return 2; }
    if (!t.load(path)) return 1;
    printf("loaded %s: %dx%d, %llu white-to-move states\n\n", path, RM, RN, t.nStates);
    auto name = [&](int lvl) { return lvl - T::C; }; // exact tables: level = margin + C

    if (small) {
        u64 wf = T::WALL;
        printf("Few black stones, no white stones. Margin with white to move / black to move (bottom = %d):\n", -T::C);
        printf("  empty region: %+d / %+d\n", name(t.W(0, wf, -1)), name(t.blackToMove(0, wf, -1)));
        printf("  one black stone, by its position:\n");
        for (int c = 0; c < T::RC; c++)
            printf("%s%+4d/%+-4d%s", c % RN ? " " : "    ", name(t.W(1ULL << c, wf, -1)), name(t.blackToMove(1ULL << c, wf, -1)),
                   c % RN == RN - 1 ? "\n" : "");
        int shown = 0, alive = 0, total = 0;
        printf("  two black stones with a margin above the bottom for white to move:\n");
        for (int c = 0; c < T::RC; c++)
            for (int d = c + 1; d < T::RC; d++) {
                u64 b = 1ULL << c | 1ULL << d;
                if (T::flip((uint32_t)b) < (uint32_t)b) continue; // one of each mirror pair
                total++;
                int w = t.W(b, wf, -1), bl = t.blackToMove(b, wf, -1);
                if (w == 0) continue;
                alive++;
                if (shown++ < 40) {
                    printf("    white to move %+d, black to move %+d:\n", name(w), name(bl));
                    printBoard(b, wf, -1);
                }
            }
        printf("  %d of %d two-stone placements (up to mirror) are above the bottom with white to move\n", alive, total);
        // With black to move the stones are worth more: summarize.
        int hist[2 * T::C + 2] = {};
        for (int c = 0; c < T::RC; c++)
            for (int d = c + 1; d < T::RC; d++) {
                u64 b = 1ULL << c | 1ULL << d;
                if (T::flip((uint32_t)b) < (uint32_t)b) continue;
                hist[t.blackToMove(b, wf, -1)]++;
            }
        printf("  two black stones, black to move, margin : placements\n");
        for (int v = 0; v <= t.top; v++)
            if (hist[v]) printf("    %+4d : %d\n", name(v), hist[v]);
        printf("\n");
    }

    if (!margins.empty()) {
        struct Ex { u64 key; uint32_t b, w; int ko; };
        std::vector<std::vector<Ex>> best(margins.size());
        std::vector<u64> count(margins.size(), 0);
#pragma omp parallel
        {
            std::vector<std::vector<Ex>> loc(margins.size());
            std::vector<u64> cnt(margins.size(), 0);
            auto see = [&](uint32_t b, uint32_t w, int ko, u64 idx) {
                int m = name(t.get(idx));
                for (size_t j = 0; j < margins.size(); j++) {
                    if (margins[j] != m) continue;
                    cnt[j]++;
                    u64 key = idx * 0x9e3779b97f4a7c15ULL; // pseudo-random order: keep the smallest keys
                    key ^= key >> 29;
                    auto &v = loc[j];
                    if ((int)v.size() < perMargin) v.push_back({key, b, w, ko});
                    else {
                        size_t worst = 0;
                        for (size_t k = 1; k < v.size(); k++)
                            if (v[k].key > v[worst].key) worst = k;
                        if (key < v[worst].key) v[worst] = {key, b, w, ko};
                    }
                }
            };
            const long long nb = 1LL << T::RC;
#pragma omp for schedule(dynamic, 64) nowait
            for (long long bl = 0; bl < nb; bl++) {
                uint32_t b = (uint32_t)bl;
                if (!T::canonBlack(b)) continue;
                bool bSym     = T::flip(b) == b;
                uint32_t comp = (uint32_t)T::REGION & ~b;
                u64 base = t.offset[b], n = 1ULL << __builtin_popcount(comp), bi = t.boards.rank(base);
                for (u64 s = 0; s < n; s++) {
                    if (!t.boards.get(base + s)) continue;
                    uint32_t w = _pdep_u32((uint32_t)s, comp);
                    see(b, w, -1, bi);
                    if (t.tier[0].get(bi))
                        for (uint32_t km = T::koPointsWhite(b, w, bSym && T::flip(w) == w); km; km &= km - 1) {
                            int k = __builtin_ctz(km);
                            see(b, w, k, t.index(b, w, k));
                        }
                    bi++;
                }
            }
#pragma omp critical
            for (size_t j = 0; j < margins.size(); j++) {
                count[j] += cnt[j];
                best[j].insert(best[j].end(), loc[j].begin(), loc[j].end());
            }
        }
        for (size_t j = 0; j < margins.size(); j++) {
            std::sort(best[j].begin(), best[j].end(), [](const Ex &x, const Ex &y) { return x.key < y.key; });
            if ((int)best[j].size() > perMargin) best[j].resize(perMargin);
            printf("margin %+d: %llu white-to-move states. Examples (board margin now / with black to move):\n", margins[j],
                   count[j]);
            for (auto &e : best[j]) {
                u64 wf = (u64)e.w | T::WALL;
                printf("  white to move%s, board margin %+d, black to move would be %+d:\n", e.ko >= 0 ? " (ko at *)" : "",
                       T::margin(e.b, wf), name(t.blackToMove(e.b, wf, -1)));
                printBoard(e.b, wf, e.ko);
                if (lines) printLine(e.b, wf, e.ko, 2);
            }
            printf("\n");
        }
    }
}
