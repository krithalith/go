// Forward proof search (df-pn) with switchable adjudication.
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=5 -DRN=5 -DKOMI=2.5f forward_solve.cpp -o fsolve
//   ./fsolve -S 1,2 -b -w -r /data/go/auto
// The game is the plain one (RefGameMarkov); Benson and the wall tables are optional
// adjudications, i.e. optimizations of the search, checked like everything else with -r / -V.
// Options:
//   -S MOVES  start from the position after these moves (row,col from 0, or pass; black first)
//   -p P      prover: 1 = black (default), 2 = white, 0 = black first and white if black fails
//   -b        adjudicate with Benson: a side whose Benson area alone beats the rest wins
//             (benson_mask.hpp)
//   -B        Benson pruning (implies -b): no moves inside a Benson area, the opponent's stones
//             inside the mover's area removed after every move (see forward_solve.hpp)
//   Wall tables (wall_bound.hpp), on every side they fit, both colours. Four kinds can fit an
//   RM x RN board: TMxTN = RMxRN and RNxRM (plain), (RM+1)xRN and (RN+1)xRM (overhanging: a
//   region one row deeper, only one wall row on the board).
//   -T FILE   use the table in this wall_table -d dump (built with -DRM=TM -DRN=TN); it goes to
//             whichever of the four kinds its size is. Repeatable.
//   -w        also solve the plain tables at start, if their region has at most 20 points
//   -o        also solve the overhanging tables at start, likewise (minutes for a 4x5 region)
//   -a        add the region player's Benson area inside the wall rows to the bounds
//   -l        lazy: ask the table when a position is first entered, not for every new child
//   -t BITS   table of 2^BITS entries, 16 bytes each (default 24)
//   -e EPS    threshold growth (default 0.25)
//   -n NODES  stop after about this many nodes (single search only)
//   -j THREADS  search with the job tree (job_solve.hpp) on this many threads (1 = the job tree
//             on one thread); without -j, one plain df-pn search
//   -J NODES  with -j: nodes per job (default 100000)
//   -r FILE   check every proof, disproof and adjudication against a dense solution
//             (test_ref_retro_dense_run -d; "dir/auto" as there)
//   -V        solve the board densely first and check against that (small boards)
//   -r and -V need the dense solver: boards up to 30 points.
#include "ref_retro_dense.hpp"
#include "forward_solve.hpp"
#include "job_solve.hpp"
#include "wall_bound.hpp"
#include <pthread.h>
#include <type_traits>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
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
using St = F::St;
using Mask = F::Mask;

// The dense solution (-r: load, -V: solve), as +1 black wins, -1 white wins, 0 draw. The dense
// solver goes up to 30 points.
template <int M, int N>
static std::function<int(const St &)> denseTruth(std::string readPath, bool solve) {
    if constexpr (M * N > 30) {
        (void)readPath, (void)solve;
        fprintf(stderr, "-r / -V: the dense solver goes up to 30 points\n");
        exit(2);
    } else {
        using D = DenseRetro<M, N, KOMI>;
        auto d     = std::make_shared<D>();
        d->verbose = false;
        if (!readPath.empty()) {
            std::string name = D::autoDumpName();
            if (readPath.size() >= 5 && readPath.compare(readPath.size() - 5, 5, "/auto") == 0) readPath = readPath.substr(0, readPath.size() - 4) + name;
            else if (readPath.back() == '/') readPath += name;
            auto t0 = std::chrono::steady_clock::now();
            printf("  dense solution: loading %s ...\n", readPath.c_str());
            if (!d->loadValues(readPath.c_str())) exit(1);
            printf("  checking against %s [%.1fs]\n", readPath.c_str(),
                   std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        } else {
            d->solve();
            printf("  checking against a dense solve\n");
        }
        return [d](const St &s) {
            PlayResult r = d->resultOf(s);
            return r == WIN ? 1 : r == LOSS ? -1 : 0;
        };
    }
}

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
    int prover = 1, ttBits = 24, threads = 0;
    unsigned long long jobNodes = 100000;
    bool over = false;
    bool benson = false, prune = false, wall = false, bonus = false, dense = false, lazy = false;
    std::vector<const char *> tableFiles;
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
        else if (!strcmp(argv[i], "-T") && i + 1 < argc) tableFiles.push_back(argv[++i]);
        else if (!strcmp(argv[i], "-a")) bonus = true;
        else if (!strcmp(argv[i], "-o")) over = true;
        else if (!strcmp(argv[i], "-l")) lazy = true;
        else if (!strcmp(argv[i], "-V")) dense = true;
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) ttBits = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-e") && i + 1 < argc) eps = atof(argv[++i]);
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) limit = strtoull(argv[++i], nullptr, 10);
        else if (!strcmp(argv[i], "-j") && i + 1 < argc) threads = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-J") && i + 1 < argc) jobNodes = strtoull(argv[++i], nullptr, 10);
        else if (!strcmp(argv[i], "-r") && i + 1 < argc) readPath = argv[++i];
        else { fprintf(stderr, "unknown option %s (see the top of the source)\n", argv[i]); return 2; }
    }
    printf("Forward solve %dx%d komi %.1f, from %s\n", RM, RN, KOMI, startText.c_str());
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
    std::function<int(const St &)> truth;
    if (!readPath.empty() || dense) truth = denseTruth<RM, RN>(readPath, dense);
    const bool haveTruth = (bool)truth;

    // Wall tables: one for the sides of length RN, and on a non-square board one for the others.
    WallBound<RM, RN, RM, RN, KOMI> wbA;
    WallBound<RN, RM, RM, RN, KOMI> wbB;
    WallBound<RM + 1, RN, RM, RN, KOMI> wbC; // overhanging
    WallBound<RN + 1, RM, RM, RN, KOMI> wbD;
    bool useA = false, useB = false, useC = false, useD = false;
    // Dumps first: each to the kind its header names.
    for (const char *file : tableFiles) {
        struct { char magic[8]; u32 m, n; } h{};
        FILE *fp = fopen(file, "rb");
        if (!fp) { perror(file); return 1; }
        bool got = fread(&h, sizeof h, 1, fp) == 1;
        fclose(fp);
        int tm = got ? (int)h.m : 0, tn = got ? (int)h.n : 0;
        bool ok = false;
        if (tm == RM && tn == RN && RM >= 3) ok = useA = wbA.init(file);
        else if (tm == RN && tn == RM && RM != RN && RN >= 3) ok = useB = wbB.init(file);
        else if (tm == RM + 1 && tn == RN) ok = useC = wbC.init(file);
        else if (tm == RN + 1 && tn == RM && RM != RN) ok = useD = wbD.init(file);
        else fprintf(stderr, "%s: a %dx%d table does not fit a %dx%d board\n", file, tm, tn, RM, RN);
        if (!ok) return 1;
    }
    // Then the small ones asked for with -w / -o that no dump supplied.
    auto solveSmall = [](auto &wb, bool &use, const char *what) {
        using W = std::remove_reference_t<decltype(wb)>;
        if (use) return;
        if (W::Tbl::RC > 20) {
            printf("  (%s %dx%d table not solved at start: a %d-point region; give a dump with -T)\n", what,
                   W::Tbl::M, W::Tbl::N, W::Tbl::RC);
            return;
        }
        use = wb.init(nullptr);
    };
    if (wall) {
        if (RM >= 3) solveSmall(wbA, useA, "plain");
        if (RM != RN && RN >= 3) solveSmall(wbB, useB, "plain");
    }
    if (over) {
        solveSmall(wbC, useC, "overhanging");
        if (RM != RN) solveSmall(wbD, useD, "overhanging");
    }
    const bool tables = useA || useB || useC || useD;

    F f;
    f.resizeTable(ttBits);
    f.eps       = eps;
    f.nodeLimit = limit;
    f.lazy      = lazy;
    f.bensonPrune = prune;
    if (haveTruth) f.verify = truth;
    const bool adjudicate = benson || tables;
    if (adjudicate)
        f.adjudicate = [&](const St &s, Mask ab, Mask aw) { // Benson (cheap) first, then the deepest regions first
            int a = benson ? BensonMask<RM, RN>::decide<KOMI>(ab, aw) : 0;
            if (!bonus) ab = aw = 0;
            if (!a && useC) a = wbC.decide(s, ab, aw);
            if (!a && useD) a = wbD.decide(s, ab, aw);
            if (!a && useA) a = wbA.decide(s, ab, aw);
            if (!a && useB) a = wbB.decide(s, ab, aw);
            return a;
        };
    f.bensonAreas = benson || bonus;
    std::string adj = benson ? (prune ? "Benson (with pruning)" : "Benson") : "";
    if (tables) {
        adj += adj.empty() ? "" : " + ";
        adj += (useA || useB) && (useC || useD) ? "wall tables (plain and overhanging)" : (useC || useD) ? "overhanging wall table" : "wall table";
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
        unsigned long long jobsRun = 0, expanded = 0;
        if (threads > 0) {
            JobSolve<RM, RN, KOMI> js(f);
            js.threads = threads, js.jobNodes = jobNodes;
            job.result = js.solve(start, p);
            jobsRun = js.jobsRun, expanded = js.expanded;
        } else {
            pthread_attr_t attr; // the recursion is as deep as the longest line: give it a big stack
            pthread_attr_init(&attr);
            pthread_attr_setstacksize(&attr, (size_t)4 << 30);
            pthread_t th;
            if (pthread_create(&th, &attr, runJob, &job)) { perror("pthread_create"); return 1; }
            pthread_join(th, nullptr);
        }
        auto &s = f.stats;
        const char *who = p == 1 ? "black" : "white";
        printf("\n%s as prover: %s\n", who,
               job.result == 1 ? "PROVEN, it wins" : job.result == 0 ? "DISPROVEN, it does not win" : "stopped at the node limit");
        printf("  nodes expanded      %llu  (%.0f per second, %.1fs)\n", s.nodes, s.nodes / std::max(s.seconds, 1e-9), s.seconds);
        printf("  children generated  %llu, of which %llu repeated the line; %llu symmetric twins dropped\n", s.children, s.repetitions, s.twins);
        if (prune) printf("  Benson pruning      %llu moves skipped, %llu children cleaned\n", s.banned, s.cleaned);
        if (adjudicate) printf("  adjudicated         %llu of %llu positions asked (%.2f%%)\n", s.adjudicated, s.adjCalls, 100.0 * s.adjudicated / std::max(1ULL, s.adjCalls));
        printf("  final results       %llu proofs, %llu disproofs searched; %llu disproofs held only on the line\n", s.proofs, s.disproofs, s.lineDisproofs);
        printf("  table               %llu entries used; replaced %llu unresolved, %llu final\n", s.entries, s.evicted, s.finalsLost);
        printf("  deepest line        %d\n", s.maxDepth);
        if (threads > 0)
            printf("  job tree            %llu jobs of at most %llu nodes on %d threads, %llu nodes expanded\n", jobsRun, jobNodes, threads, expanded);
        if (haveTruth) printf("  checked             %llu results, %llu violations %s\n", s.verified + s.violations, s.violations, s.violations ? "*** ERROR ***" : "(OK)");
        if (job.result == 1) break;
    }
}
