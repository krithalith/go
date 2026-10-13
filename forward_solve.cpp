// Forward proof search (df-pn) with switchable adjudication.
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=5 -DRN=5 -DKOMI=2.5f forward_solve.cpp -o fsolve
//   ./fsolve -S 1,2 -b -w -r /data/go/auto
// The game is the plain one (RefGameMarkov); Benson and the wall tables are optional
// adjudications, i.e. optimizations of the search, checked like everything else with -r / -V.
// Options:
//   -S MOVES  start from the position after these moves (row,col from 0, or pass; black first)
//   -p P      prover: 1 = black (default), 2 = white, 0 = black first and white if black fails
//   -b        adjudicate with Benson: a side whose Benson area alone beats the rest wins
//             (benson_table.hpp; a 2^C table, 128 MB for 5x5)
//   -B        Benson pruning (implies -b): no moves inside a Benson area, the opponent's stones
//             inside the mover's area removed after every move (see forward_solve.hpp)
//   -w        adjudicate with the region + wall table on every side that fits, both colours
//   -W FILE   read that table from a wall_table -d dump instead of solving it at start (square boards)
//   -o        adjudicate with the OVERHANGING wall table: a region one row deeper, only one wall
//             row on the board (see wall_bound.hpp). Solved at start: minutes for a 4x5 region.
//   -O FILE   read that table from a dump (wall_table built with -DRM=<rows+1> -DRN=<cols>, -d FILE)
//   -a        with -w: add the region player's Benson area inside the wall rows to the bound
//   -l        lazy: ask the table when a position is first entered, not for every new child
//   -t BITS   table of 2^BITS entries, 16 bytes each (default 24)
//   -e EPS    threshold growth (default 0.25)
//   -n NODES  stop after about this many nodes
//   -r FILE   check every proof, disproof and adjudication against a dense solution
//             (test_ref_retro_dense_run -d; "dir/auto" as there)
//   -V        solve the board densely first and check against that (small boards)
#include "ref_retro_dense.hpp"
#include "forward_solve.hpp"
#include "wall_bound.hpp"
#include <pthread.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifndef RM
#define RM 5
#endif
#ifndef RN
#define RN 5
#endif
#ifndef KOMI
#define KOMI 0.5f
#endif

using F  = ForwardSolve<RM, RN, KOMI>;
using D  = DenseRetro<RM, RN, KOMI>;
using St = F::St;

struct Job {
    F *f;
    St start;
    int prover, result;
};
static void *runJob(void *p) {
    Job *j    = (Job *)p;
    j->result = j->f->solve(j->start, j->prover);
    return nullptr;
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    std::vector<int> startMoves;
    std::string startText = "the empty board", readPath;
    int prover = 1, ttBits = 24;
    bool over = false;
    const char *overFile = nullptr;
    bool benson = false, prune = false, wall = false, bonus = false, dense = false, lazy = false;
    const char *wallFile = nullptr;
    double eps           = 0.25;
    unsigned long long limit = ~0ULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-S") && i + 1 < argc) {
            startText = std::string("the position after ") + argv[++i];
            for (char *tok = strtok(argv[i], " ;"); tok; tok = strtok(nullptr, " ;")) {
                int r, c;
                if (!strcmp(tok, "pass")) startMoves.push_back(-1);
                else if (sscanf(tok, "%d,%d", &r, &c) == 2 && r >= 0 && r < RM && c >= 0 && c < RN) startMoves.push_back(r * RN + c);
                else { fprintf(stderr, "-S: bad move '%s'\n", tok); return 2; }
            }
        } else if (!strcmp(argv[i], "-p") && i + 1 < argc) prover = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-b")) benson = true;
        else if (!strcmp(argv[i], "-B")) benson = prune = true;
        else if (!strcmp(argv[i], "-w")) wall = true;
        else if (!strcmp(argv[i], "-W") && i + 1 < argc) wall = true, wallFile = argv[++i];
        else if (!strcmp(argv[i], "-a")) bonus = true;
        else if (!strcmp(argv[i], "-o")) over = true;
        else if (!strcmp(argv[i], "-O") && i + 1 < argc) over = true, overFile = argv[++i];
        else if (!strcmp(argv[i], "-l")) lazy = true;
        else if (!strcmp(argv[i], "-V")) dense = true;
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) ttBits = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-e") && i + 1 < argc) eps = atof(argv[++i]);
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) limit = strtoull(argv[++i], nullptr, 10);
        else if (!strcmp(argv[i], "-r") && i + 1 < argc) readPath = argv[++i];
        else { fprintf(stderr, "unknown option %s (see the top of the source)\n", argv[i]); return 2; }
    }
    printf("Forward solve %dx%d komi %.1f, from %s\n", RM, RN, KOMI, startText.c_str());
    if (benson || bonus) BensonTable<RM, RN>::table();

    // Start position.
    St start{0, 0, -1, 1};
    for (int want : startMoves) {
        bool ok = false;
        St next;
        F::Fast::moves(start, [&](int mv, PlayResult r, const St &c) {
            if (mv != want) return true;
            ok = r == OTHER, next = c;
            return false;
        });
        if (!ok) { fprintf(stderr, "-S: illegal move, or the game ends\n"); return 2; }
        start = next;
    }

    // Dense solution to check against.
    D d;
    d.verbose = false;
    bool haveTruth = false;
    if (!readPath.empty()) {
        std::string name = D::autoDumpName();
        if (readPath.size() >= 5 && readPath.compare(readPath.size() - 5, 5, "/auto") == 0) readPath = readPath.substr(0, readPath.size() - 4) + name;
        else if (readPath.back() == '/') readPath += name;
        if (!d.loadValues(readPath.c_str())) return 1;
        printf("  checking against %s\n", readPath.c_str());
        haveTruth = true;
    } else if (dense) {
        d.solve();
        printf("  checking against a dense solve\n");
        haveTruth = true;
    }

    // Wall tables: one for the sides of length RN, and on a non-square board one for the others.
    WallBound<RM, RN, RM, RN, KOMI> wbA;
    WallBound<RN, RM, RM, RN, KOMI> wbB;
    WallBound<RM + 1, RN, RM, RN, KOMI> wbC; // overhanging
    WallBound<RN + 1, RM, RM, RN, KOMI> wbD;
    bool useA = false, useB = false, useC = false, useD = false;
    if (wall) {
        if (RM >= 3 && !(useA = wbA.init(wallFile))) return 1;
        if (RM != RN && RN >= 3) useB = wbB.init(nullptr);
    }
    if (over) {
        if (!(useC = wbC.init(overFile))) return 1;
        if (RM != RN) useD = wbD.init(nullptr);
    }

    F f;
    f.resizeTable(ttBits);
    f.eps       = eps;
    f.nodeLimit = limit;
    f.lazy      = lazy;
    f.bensonPrune = prune;
    if (haveTruth)
        f.verify = [&](const St &s) {
            PlayResult r = d.resultOf(s);
            return r == WIN ? 1 : r == LOSS ? -1 : 0;
        };
    const bool adjudicate = benson || wall || over;
    if (adjudicate)
        f.adjudicate = [&](const St &s) { // Benson (cheap) first, then the deepest regions first
            int a = benson ? BensonTable<RM, RN>::decide<KOMI>(s.b, s.w) : 0;
            if (!a && useC) a = wbC.decide(s, bonus);
            if (!a && useD) a = wbD.decide(s, bonus);
            if (!a && useA) a = wbA.decide(s, bonus);
            if (!a && useB) a = wbB.decide(s, bonus);
            return a;
        };
    std::string adj = benson ? (prune ? "Benson (with pruning)" : "Benson") : "";
    if (wall || over) {
        adj += adj.empty() ? "" : " + ";
        adj += wall && over ? "wall tables (plain and overhanging)" : over ? "overhanging wall table" : "wall table";
        if (bonus) adj += " with the Benson area in the wall rows";
    }
    printf("  adjudication: %s | table 2^%d entries (%.1f GB), eps %.2f\n", adj.empty() ? "none" : adj.c_str(), ttBits,
           16.0 * ((size_t)1 << ttBits) / 1e9, eps);
    if (haveTruth) {
        int t = f.verify(start);
        printf("  the solution says: %s\n", t > 0 ? "black wins" : t < 0 ? "white wins" : "draw");
    }

    for (int p : prover ? std::vector<int>{prover} : std::vector<int>{1, 2}) {
        Job job{&f, start, p, 0};
        pthread_attr_t attr; // the recursion is as deep as the longest line: give it a big stack
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, (size_t)4 << 30);
        pthread_t th;
        if (pthread_create(&th, &attr, runJob, &job)) { perror("pthread_create"); return 1; }
        pthread_join(th, nullptr);
        auto &s = f.stats;
        const char *who = p == 1 ? "black" : "white";
        printf("\n%s as prover: %s\n", who,
               job.result == 1 ? "PROVEN, it wins" : job.result == 0 ? "DISPROVEN, it does not win" : "stopped at the node limit");
        printf("  nodes expanded      %llu  (%.0f per second, %.1fs)\n", s.nodes, s.nodes / std::max(s.seconds, 1e-9), s.seconds);
        printf("  children generated  %llu, of which %llu repeated the line; %llu symmetric twins dropped\n", s.children, s.repetitions, s.twins);
        if (prune) printf("  Benson pruning      %llu moves skipped, %llu children cleaned\n", s.banned, s.cleaned);
        if (adjudicate) printf("  adjudicated         %llu of %llu positions asked (%.2f%%)\n", s.adjudicated, s.adjCalls, 100.0 * s.adjudicated / std::max(1ULL, s.adjCalls));
        printf("  final results       %llu proofs, %llu disproofs; %llu disproofs held only on the line\n", s.proofs, s.disproofs, s.lineDisproofs);
        printf("  table               %llu entries used, %llu unresolved evicted, %llu not stored, %llu final results lost\n", s.entries, s.evicted, s.dropped, s.finalsLost);
        printf("  deepest line        %d\n", s.maxDepth);
        if (haveTruth) printf("  checked             %llu results, %llu violations %s\n", s.verified + s.violations, s.violations, s.violations ? "*** ERROR ***" : "(OK)");
        if (job.result == 1) break;
    }
}
