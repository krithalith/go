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
//   -p STONES black stones of a position to play out, e.g. -p "b4 e4" (columns a.., rows from the
//             bottom of the whole board, so the region is rows 3..)
//   -w STONES white stones of that position (besides the wall)
//   -b        black is to move in that position (default: white)
//   -v K      K random variations of best play from it (default 5): every move keeps the value;
//             white picks at random among its best moves, black passes when that keeps the value
//             and else picks at random among its best moves that do not repeat a position
//   -x SEED   seed for the variations (default 1)
//   -t        print the board after every move of a variation
//   -D        the dump is a life-depth table (wall_table -L -d): -p / -w then print principal
//             lines by depth. White plays the move that delays black's life longest, black the
//             move that lives fastest; ties at random (-x). A black move marked ! is the only
//             move that lives, (k/n) = k of black's n legal moves live. Each line also shows the
//             position after white's first move as a "black to play and live" problem.
//             With a pass-depth table (wall_table -P -d) the lines stop where black can first
//             pass and live, and the depth counts white's stones up to there.
// Boards: X black, O white (the wall is the two bottom rows), . empty, * the ko point.
#include "wall_table.hpp"
#include <string>
#include <array>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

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

static u64 rng(u64 &s) {
    s += 0x9e3779b97f4a7c15ULL;
    u64 z = s;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL, z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}
// One random variation of best play. Returns false if it did not finish.
static bool variation(u64 b, u64 wf, int ko, int player, u64 seed, bool trace) {
    struct Opt { u64 b, wf; int ko; std::string name; };
    std::vector<std::array<u64, 3>> seen; // (b, wf, ko * 2 + player)
    auto visited = [&](u64 nb, u64 nw, int nko, int pl) {
        for (auto &e : seen)
            if (e[0] == nb && e[1] == nw && e[2] == (u64)((nko + 1) * 2 + pl)) return true;
        return false;
    };
    const int start = player == 2 ? t.W(b, wf, ko) : t.blackToMove(b, wf, ko);
    printf("   ");
    for (int ply = 0; ply < 300; ply++) {
        seen.push_back({b, wf, (u64)((ko + 1) * 2 + player)});
        int lvS = t.level(T::margin(b, wf));
        std::vector<Opt> opts;
        bool passOk = false;
        if (player == 2) {
            int v = t.W(b, wf, ko), bv = t.blackToMove(b, wf, -1);
            passOk = (ko < 0 ? std::max(lvS, bv) : bv) == v;
            T::stoneMoves(wf, b, ko, [&](u64 w2, u64 b2, int ko2) {
                if (t.blackToMove(b2, w2, ko2) == v) opts.push_back({b2, w2, ko2, cell(wf, w2)});
                return true;
            });
            // White passes only when it has no stone move that is as good.
            if (opts.empty()) {
                if (!passOk) { printf(" ?\n"); return false; }
                printf(" W pass");
                if (ko < 0 && lvS >= v) {
                    printf("\n    over: margin %+d in the region (value of the start: %+d)\n", T::margin(b, wf), T::regionMargin(start));
                    printBoard(b, wf, -1);
                    return true;
                }
                ko = -1, player = 1;
                continue;
            }
            Opt &o = opts[rng(seed) % opts.size()];
            printf(" W %s", o.name.c_str());
            b = o.b, wf = o.wf, ko = o.ko, player = 1;
        } else {
            int v = t.blackToMove(b, wf, ko), wv = t.W(b, wf, -1);
            passOk = (ko < 0 ? std::min(lvS, wv) : wv) == v;
            if (passOk && !visited(b, wf, -1, 2)) {
                printf(" B pass");
                ko = -1, player = 2;
                continue;
            }
            T::stoneMoves(b, wf, ko, [&](u64 b2, u64 w2, int ko2) {
                if (t.W(b2, w2, ko2) == v && !visited(b2, w2, ko2, 2)) opts.push_back({b2, w2, ko2, cell(b, b2)});
                return true;
            });
            if (opts.empty()) { printf(" (black has no best move left that avoids a repetition)\n"); return false; }
            Opt &o = opts[rng(seed) % opts.size()];
            printf(" B %s", o.name.c_str());
            b = o.b, wf = o.wf, ko = o.ko, player = 2;
        }
        if (trace) {
            printf("\n");
            printBoard(b, wf, ko);
            printf("   ");
        }
    }
    printf(" (not finished after 300 moves)\n");
    return false;
}
// ---- life-depth tables: t.W() is the round in which black's life is established (0 = dead) ----
struct BlackOpt { u64 b, wf; int ko, round; std::string name; };
// Black's living options from a black-to-move position; nLegal = its legal moves including the pass.
static std::vector<BlackOpt> blackOptions(u64 b, u64 wf, int ko, int &nLegal) {
    std::vector<BlackOpt> v;
    nLegal = 1;
    int r = t.W(b, wf, -1);
    if (r > 0 && (ko >= 0 || T::margin(b, wf) > T::MINMARGIN)) v.push_back({b, wf, -1, r, "pass"});
    T::stoneMoves(b, wf, ko, [&](u64 b2, u64 w2, int ko2) {
        nLegal++;
        int r2 = t.W(b2, w2, ko2);
        if (r2 > 0) v.push_back({b2, w2, ko2, r2, cell(b, b2)});
        return true;
    });
    return v;
}
static bool passMode = false; // pass-depth table: a living pass ends the problem
static bool settled(const std::vector<BlackOpt> &opts) { return passMode && !opts.empty() && opts[0].name == "pass"; }
static int blackDepth(u64 b, u64 wf, int ko) { // the round black can reach at best; 0 = black dies (or is settled)
    int n, best = 0;
    auto opts = blackOptions(b, wf, ko, n);
    if (settled(opts)) return 0;
    for (auto &o : opts)
        if (!best || o.round < best) best = o.round;
    return best;
}
static void lifeLine(u64 b, u64 wf, int ko, int player, u64 seed) {
    bool problemShown = player == 1;
    if (player == 2 && t.W(b, wf, ko) == 0) { printf("    black is dead here with white to move\n"); return; }
    printf("   ");
    for (int ply = 0; ply < 200; ply++) {
        if (player == 2) {
            // White: the stone after which black needs longest; the pass only if there is no stone.
            struct WOpt { u64 b, wf; int ko, depth; std::string name; };
            std::vector<WOpt> opts;
            int worst = -1;
            T::stoneMoves(wf, b, ko, [&](u64 w2, u64 b2, int ko2) {
                int d = blackDepth(b2, w2, ko2);
                if (d > worst) worst = d, opts.clear();
                if (d == worst) opts.push_back({b2, w2, ko2, d, cell(wf, w2)});
                return true;
            });
            if (opts.empty()) {
                printf(" W pass: black lives\n");
                printBoard(b, wf, -1);
                return;
            }
            WOpt &o = opts[rng(seed) % opts.size()];
            printf(" W %s", o.name.c_str());
            b = o.b, wf = o.wf, ko = o.ko, player = 1;
            if (!problemShown) {
                problemShown = true;
                int n;
                auto bo = blackOptions(b, wf, ko, n);
                if (!settled(bo)) {
                    printf("\n    black to play and live (%zu of %d moves live, %d more white %s at best play):\n", bo.size(), n,
                           o.depth, passMode ? "stones until black can pass" : "moves");
                    printBoard(b, wf, ko);
                    printf("   ");
                }
            }
        } else {
            int n;
            auto bo = blackOptions(b, wf, ko, n);
            if (bo.empty()) { printf(" (black is dead)\n"); return; }
            if (settled(bo)) {
                printf(" B can pass: black lives\n");
                printBoard(b, wf, ko);
                return;
            }
            int best = bo[0].round;
            for (auto &o : bo) best = std::min(best, o.round);
            std::vector<BlackOpt> pick;
            for (auto &o : bo)
                if (o.round == best) pick.push_back(o);
            BlackOpt &o = pick[rng(seed) % pick.size()];
            if (bo.size() == 1) printf(" B %s!", o.name.c_str());
            else printf(" B %s(%zu/%d)", o.name.c_str(), bo.size(), n);
            b = o.b, wf = o.wf, ko = o.ko, player = 2;
        }
    }
    printf(" (not finished)\n");
}

static bool parseStones(const char *text, u64 &mask) {
    std::string s = text;
    for (char *tok = strtok(s.data(), " ,"); tok; tok = strtok(nullptr, " ,")) {
        int col = tok[0] - 'a', row = RM - atoi(tok + 1);
        if (col < 0 || col >= RN || row < 0 || row >= RM - 2) { fprintf(stderr, "bad stone '%s' (outside the region)\n", tok); return false; }
        mask |= 1ULL << (row * RN + col);
    }
    return true;
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    const char *path = nullptr;
    std::vector<int> margins;
    int perMargin = 6;
    bool lines = false, small = false, havePos = false, blackMoves = false, trace = false, lifeTable = false;
    u64 posB = 0, posW = 0, seed = 1;
    int nVar = 5;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-r") && i + 1 < argc) path = argv[++i];
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) perMargin = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-l")) lines = true;
        else if (!strcmp(argv[i], "-s")) small = true;
        else if (!strcmp(argv[i], "-b")) blackMoves = true;
        else if (!strcmp(argv[i], "-D")) lifeTable = true;
        else if (!strcmp(argv[i], "-t")) trace = true;
        else if (!strcmp(argv[i], "-v") && i + 1 < argc) nVar = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-x") && i + 1 < argc) seed = strtoull(argv[++i], nullptr, 10);
        else if (!strcmp(argv[i], "-p") && i + 1 < argc) { havePos = true; if (!parseStones(argv[++i], posB)) return 2; }
        else if (!strcmp(argv[i], "-w") && i + 1 < argc) { havePos = true; if (!parseStones(argv[++i], posW)) return 2; }
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) {
            for (char *tok = strtok(argv[++i], ","); tok; tok = strtok(nullptr, ",")) margins.push_back(atoi(tok));
        } else { fprintf(stderr, "unknown option %s (see the top of the source)\n", argv[i]); return 2; }
    }
    if (!path) { fprintf(stderr, "need -r FILE\n"); return 2; }
    if (!t.load(path)) return 1;
    t.unpack(); // the dense table and its index, for walking every state
    printf("loaded %s: %dx%d, %llu white-to-move states\n\n", path, RM, RN, t.nStates);
    auto name = [&](int lvl) { return T::regionMargin(lvl); }; // exact tables: level = region margin + RC

    if (lifeTable) {
        passMode = t.isPassDepth();
        if (t.thresholds.size() != 1 && !passMode) { fprintf(stderr, "-D: this dump is not a life-depth table\n"); return 2; }
        if (!havePos) { fprintf(stderr, "-D needs a position (-p, -w)\n"); return 2; }
        u64 wf = posW | T::WALL;
        if ((posB & posW) || !T::legal(posB, wf)) { fprintf(stderr, "-p / -w: not a legal position\n"); return 2; }
        int r = t.W(posB, wf, -1);
        if (passMode)
            printf("Position, %s to move. With white to move: %d white stones until black can pass%s; with black to move: %d.\n",
                   blackMoves ? "black" : "white", r, r ? "" : " (black is dead)", blackDepth(posB, wf, -1));
        else
            printf("Position, %s to move. With white to move black's life takes %d white moves%s; with black to move, %d more.\n",
                   blackMoves ? "black" : "white", r, r ? "" : " (black is dead)", blackDepth(posB, wf, -1));
        printBoard(posB, wf, -1);
        for (int k = 0; k < nVar; k++) {
            printf("  line %d:\n", k + 1);
            lifeLine(posB, wf, -1, blackMoves ? 1 : 2, seed * 1000003ULL + k);
        }
        return 0;
    }
    if (t.thresholds.size() == 1 || t.isPassDepth()) { fprintf(stderr, "this dump is a depth table: use -D\n"); return 2; }
    if (havePos) {
        u64 wf = posW | T::WALL;
        if ((posB & posW) || !T::legal(posB, wf)) { fprintf(stderr, "-p / -w: not a legal position\n"); return 2; }
        printf("Position, %s to move: margin %+d with white to move, %+d with black to move\n", blackMoves ? "black" : "white",
               name(t.W(posB, wf, -1)), name(t.blackToMove(posB, wf, -1)));
        printBoard(posB, wf, -1);
        int done = 0;
        for (int k = 0; k < nVar; k++) {
            printf("  variation %d:\n", k + 1);
            done += variation(posB, wf, -1, blackMoves ? 1 : 2, seed * 1000003ULL + k, trace);
        }
        printf("%d of %d variations finished\n\n", done, nVar);
    }

    if (small) {
        u64 wf = T::WALL;
        printf("Few black stones, no white stones. Margin with white to move / black to move (bottom = %d):\n", T::MINMARGIN);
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
                if (T::minImage((uint32_t)b) < (uint32_t)b) continue; // one of each symmetry class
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
                if (T::minImage((uint32_t)b) < (uint32_t)b) continue;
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
                const auto sb = T::stabB(b);
                uint32_t comp = (uint32_t)T::REGION & ~b;
                u64 base = t.offset[b], n = 1ULL << __builtin_popcount(comp), bi = t.boards.rank(base);
                for (u64 s = 0; s < n; s++) {
                    if (!t.boards.get(base + s)) continue;
                    uint32_t w = _pdep_u32((uint32_t)s, comp);
                    see(b, w, -1, bi);
                    if (t.tier[0].get(bi))
                        for (uint32_t km = T::koPointsWhite(b, w, T::stabW(w, sb)); km; km &= km - 1) {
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