// Region + white wall table for every komi at once (see wall_table.hpp). The one generator of the
// tables forward_solve reads (-T).
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=5 -DRN=5 wall_table.cpp -o wall_table && ./wall_table -d t.bin
// RM x RN is the table board: the region is its first RM - 2 rows, then the wall row and an empty row.
// Contract tables (contract_bound.hpp): -DCCOL=k -DCTIER=0 or 2, the contract stone in column k
// (k < ceil(RN / 2)); a cut needs both tiers for every such k (make_contract_tables.sh). They are
// solved and dumped like the plain ones (-d, -r, -f); the other options are for plain tables.
// -DWALLKOMASTER=1: a plain table with white as ko master (as contract tables are), for the
// two-strip cuts of split_bound.hpp; still a valid plain table.
// Options:
//   -u    also solve the upper table (black does not lose) and print the lower / upper gap
//   -f    also solve the lower table with plain full sweeps and compare (checks the dirty marking)
//   -q LIST   also solve a coarse lower table in 4 bits per state with these komi thresholds
//             (comma separated, at most 15, e.g. -q -24.5,-8.5,-0.5,0.5,2.5,4.5) and compare it
//             with the exact one rounded down
//   -d FILE   dump the table solved last (the coarse one with -q, else the exact lower table), in
//             the packed form (wall_table.hpp) forward_solve reads
//   -r FILE   read the exact lower table from a dump instead of solving it
//   -o FILE   compare the lower table, state by state, with a dump in the old dense format
//             ("WALLTAB1", before the packed tables; same state order), read in pieces
//   -R FILE   read the lower table from a dump in the old dense format instead of solving it
//             (with -d: convert it to the packed form; holds the dense table and its index)
//   -L        life depth instead of margins: for every state the round (number of white moves at
//             best play) in which black's life is established, exactly; prints the states per
//             round and examples of the deepest rounds. -d dumps the rounds,
//             -e K sets the examples per round (default 12), -f compares with plain full rounds.
//   -P FILE   pass depth: read a solved table (margins or -L rounds) from FILE and compute, for
//             every living state, the number of white stones at best play until black can pass
//             and still live. Same output and options as -L. This is the depth of the life and
//             death problem proper, without the played-out captures that follow.
// The exact table uses 6 bits per state (-DBITS=8 if a board ever has more than 63 margins).
// 6x6 needs about 107 GB while solving: values 66, index 31, dirty bits 10 (freed before the dump,
// which packs the table next to the dense one; the packed table is what forward_solve holds). -u,
// -f and -q each hold a second table, so they are for small boards.
#include "wall_table.hpp"
#include <cstring>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifndef RM
#define RM 5
#endif
#ifndef RN
#define RN 5
#endif
#ifndef BITS
#define BITS 6
#endif
#ifndef CCOL
#define CCOL -1
#endif
#ifndef CTIER
#define CTIER 0
#endif
#ifndef WALLKOMASTER
#define WALLKOMASTER 0
#endif

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    bool upper = false, full = false, life = false;
    int examples = 12;
    std::vector<float> coarse;
    const char *dumpPath = nullptr, *readPath = nullptr, *passPath = nullptr, *oldPath = nullptr, *oldRead = nullptr;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-u")) upper = true;
        else if (!strcmp(argv[i], "-f")) full = true;
        else if (!strcmp(argv[i], "-L")) life = true;
        else if (!strcmp(argv[i], "-P") && i + 1 < argc) passPath = argv[++i], life = true;
        else if (!strcmp(argv[i], "-e") && i + 1 < argc) examples = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-d") && i + 1 < argc) dumpPath = argv[++i];
        else if (!strcmp(argv[i], "-r") && i + 1 < argc) readPath = argv[++i];
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) oldPath = argv[++i];
        else if (!strcmp(argv[i], "-R") && i + 1 < argc) oldRead = argv[++i];
        else if (!strcmp(argv[i], "-q") && i + 1 < argc) {
            for (char *t = strtok(argv[++i], ","); t; t = strtok(nullptr, ",")) coarse.push_back((float)atof(t));
            std::sort(coarse.begin(), coarse.end());
        }
        else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    using T = WallTable<RM, RN, BITS, CCOL, CTIER, WALLPAINT, (CCOL >= 0 ? -1 : WALLKOMASTER)>;
    if (CCOL >= 0 && (upper || life || !coarse.empty())) { fprintf(stderr, "-u, -L, -P and -q are for plain tables\n"); return 2; }
    printf("WallTable %dx%d: %dx%d region above a white wall, white to move%s", RM, RN, RM - 2, RN,
           T::NG == 2 ? ", modulo mirror" : "");
    if (CCOL < 0 && T::KOMASTER) printf("; white is ko master");
    if (CCOL >= 0)
        printf("; contract stone in column %d, tier %d (%s)", CCOL, CTIER,
               CTIER == 0 ? "on the region's last row, its capture is the bottom" : "in the wall, its liberty below it");
    printf("\n");
    T lo;
    lo.buildIndex();
    if (life) {
        if (passPath) {
            printf("pass depth (white stones until black can pass and live):\n");
            if (!lo.load(passPath)) return 1;
            lo.unpack();
            printf("  loaded %s\n", passPath);
        } else printf("life depth (round in which black's life is established):\n");
        lo.solveLifeDepth(true, examples, passPath != nullptr);
        if (passPath)
            printf("  living states left without a depth: %llu %s\n", lo.passUnassigned, lo.passUnassigned ? "*** ERROR ***" : "(OK)");
        if (dumpPath && lo.dump(dumpPath)) printf("dumped to %s (%.1f MB packed)\n", dumpPath, lo.packedBytes() / 1e6);
    if (dumpPath && lo.havePacked()) {
        unsigned long long bad = lo.checkPacked();
        printf("  packed table vs the solved one, every state: %llu differ %s\n", bad, bad ? "*** MISMATCH ***" : "(OK)");
        if (bad) return 1;
    }
        unsigned long long alive = 0;
        for (size_t r = 1; r < lo.lifeRounds.size(); r++) alive += lo.lifeRounds[r];
        printf("  %s (%llu of %llu states, %.4f%%, are alive)\n", passPath ? "depth : states" : "round : states coming alive", alive,
               lo.nStates, 100.0 * alive / lo.nStates);
        for (size_t r = 1; r < lo.lifeRounds.size(); r++) printf("  %5zu : %llu\n", r, lo.lifeRounds[r]);
        int last = (int)lo.lifeRounds.size() - 1;
        printf("deepest %s (white to move; X black, O white, * ko point):\n", passPath ? "problems" : "lives");
        for (auto &e : lo.lifeExamples) {
            if (e.round < last - 2) continue;
            std::string bs, ws;
            for (int i = 0; i < T::RC; i++) {
                std::string c = std::string(1, (char)('a' + i % RN)) + std::to_string(RM - i / RN) + " ";
                if (e.b >> i & 1) bs += c;
                if (e.w >> i & 1) ws += c;
            }
            printf("  %s %d:   -p \"%s\" -w \"%s\"\n", passPath ? "depth" : "round", e.round, bs.c_str(), ws.c_str());
            unsigned long long wf = (unsigned long long)e.w | T::WALL;
            for (int i = 0; i < T::C; i++)
                printf("%s%c%s", i % RN ? " " : "    ", ((unsigned long long)e.b >> i & 1) ? 'X' : (wf >> i & 1) ? 'O' : i == e.ko ? '*' : '.',
                       i % RN == RN - 1 ? "\n" : "");
        }
        if (full) {
            T ref;
            ref.verbose = false;
            ref.buildIndex();
            if (passPath && !ref.load(passPath)) return 1;
            if (passPath) ref.unpack();
            ref.solveLifeDepth(false, 0, passPath != nullptr);
            unsigned long long diff = 0;
            for (unsigned long long i = 0; i < lo.nStates; i++) diff += lo.get(i) != ref.get(i);
            printf("  dirty-bit rounds vs full rounds: %llu values differ %s\n", diff, diff ? "*** MISMATCH ***" : "(OK)");
            T m;
            m.verbose = false;
            m.buildIndex();
            m.solve(true, true);
            diff = 0;
            for (unsigned long long i = 0; i < lo.nStates; i++) diff += (lo.get(i) > 0) != (m.get(i) > 0);
            printf("  alive states vs the margin table: %llu differ %s\n", diff, diff ? "*** MISMATCH ***" : "(OK)");
            if (passPath) { // never deeper than the full life depth
                m.solveLifeDepth(true, 0);
                diff = 0;
                for (unsigned long long i = 0; i < lo.nStates; i++) diff += lo.get(i) > m.get(i);
                printf("  pass depth above the life depth: %llu states %s\n", diff, diff ? "*** ERROR ***" : "(OK)");
            }
        }
        return 0;
    }
    printf("lower table (black's guaranteed margin):\n");
    if (readPath) {
        if (!lo.load(readPath)) return 1;
        lo.unpack();
        printf("  loaded %s\n", readPath);
    } else if (oldRead) { // the old dense format: 64-byte header, thresholds, value words in state order
        FILE *f = fopen(oldRead, "rb");
        if (!f) { perror(oldRead); return 1; }
        struct { char magic[8]; uint32_t m, n, bits, nt; unsigned long long nb, ns, nk, pad[2]; } oh;
        bool ok = fread(&oh, sizeof oh, 1, f) == 1 && !memcmp(oh.magic, "WALLTAB1", 8) && oh.m == RM && oh.n == RN &&
                  oh.bits == BITS && oh.nb == lo.nBoards && oh.ns == lo.nStates && oh.nk == lo.nKo && oh.pad[0] == T::CONTRACT_TAG &&
                  oh.nt <= T::VMASK;
        if (ok) {
            lo.thresholds.resize(oh.nt), lo.top = (int)oh.nt, lo.val.resize(lo.nStates / T::PER + 1);
            ok = fread(lo.thresholds.data(), sizeof(float), oh.nt, f) == oh.nt &&
                 fread(lo.val.data(), 8, lo.val.size(), f) == lo.val.size();
        }
        fclose(f);
        if (!ok) { fprintf(stderr, "%s: not an old dump of this table, or truncated\n", oldRead); return 1; }
        if (oh.nt == (uint32_t)(T::MAXMARGIN - T::MINMARGIN)) lo.setExactThresholds(); // old labels counted the wall too
        printf("  loaded %s (old dense format)\n", oldRead);
    } else lo.solve(true, true);
    // Dump before anything else, so a long solve is safe on disk.
    bool dumped = false;
    bool dumpFailed = false;
    if (dumpPath && coarse.empty()) {
        if ((dumped = lo.dump(dumpPath))) printf("dumped to %s (%.1f MB packed)\n", dumpPath, lo.packedBytes() / 1e6);
        else dumpFailed = true, printf("*** the dump to %s FAILED ***\n", dumpPath);
    }
    if (dumpPath && lo.havePacked()) {
        unsigned long long bad = lo.checkPacked();
        printf("  packed table vs the solved one, every state: %llu differ %s\n", bad, bad ? "*** MISMATCH ***" : "(OK)");
        if (bad) return 1;
    }
    if (oldPath) { // the old dense dump: 64-byte header, thresholds, value words in state order
        FILE *f = fopen(oldPath, "rb");
        if (!f) { perror(oldPath); return 1; }
        struct { char magic[8]; uint32_t m, n, bits, nt; unsigned long long nb, ns, nk, pad[2]; } oh;
        bool ok = fread(&oh, sizeof oh, 1, f) == 1 && !memcmp(oh.magic, "WALLTAB1", 8) && oh.m == RM && oh.n == RN &&
                  oh.bits == BITS && oh.nb == lo.nBoards && oh.ns == lo.nStates && oh.nk == lo.nKo && oh.pad[0] == T::CONTRACT_TAG &&
                  oh.nt == lo.thresholds.size();
        std::vector<float> th(oh.nt);
        ok = ok && fread(th.data(), sizeof(float), oh.nt, f) == oh.nt &&
             (th == lo.thresholds || oh.nt == (uint32_t)(T::MAXMARGIN - T::MINMARGIN)); // exact: the labels may be old ones
        if (!ok) { fprintf(stderr, "%s: not an old dump of this table (size, states, thresholds)\n", oldPath); return 1; }
        unsigned long long differ = 0, done = 0;
        std::vector<unsigned long long> buf(1 << 22);
        while (done < lo.nStates) {
            size_t got = fread(buf.data(), 8, buf.size(), f);
            if (!got) break;
            for (size_t k = 0; k < got * T::PER && done < lo.nStates; k++, done++)
                differ += (int)(buf[k / T::PER] >> (BITS * (k % T::PER)) & T::VMASK) != lo.get(done);
        }
        fclose(f);
        printf("  old dump %s vs this table: %llu of %llu states compared, %llu differ %s\n", oldPath, done, lo.nStates, differ,
               differ || done != lo.nStates ? "*** MISMATCH ***" : "(OK)");
        if (differ || done != lo.nStates) return 1;
    }
    auto h = lo.histogram();
    unsigned long long alive = lo.nStates - h[0];
    printf("  white-to-move states by black's guaranteed margin (in the region):\n");
    for (int v = 0; v <= lo.top; v++)
        if (h[v])
            printf("  %+4d : %14llu  %8.4f%%  %8.4f%% of the states with life\n", v + T::MINMARGIN, h[v], 100.0 * h[v] / lo.nStates,
                   v ? 100.0 * h[v] / alive : 0.0);
    printf("  black gets nothing in %.4f%% of the states\n", 100.0 * h[0] / lo.nStates);
    if (full) {
        T ref;
        ref.verbose = false;
        ref.buildIndex();
        ref.verbose = true;
        printf("lower table by full sweeps:\n");
        ref.solve(true, false);
        unsigned long long diff = 0;
        for (unsigned long long i = 0; i < lo.nStates; i++) diff += lo.get(i) != ref.get(i);
        printf("  dirty-bit result vs full sweeps: %llu values differ %s\n", diff, diff ? "*** MISMATCH ***" : "(OK)");
    }
    if (upper) {
        T hi;
        hi.verbose = false;
        hi.buildIndex();
        hi.verbose = true;
        printf("upper table (the margin black cannot be kept below):\n");
        hi.solve(false, true);
        unsigned long long gap = 0, bad = 0;
        for (unsigned long long i = 0; i < lo.nStates; i++) gap += hi.get(i) > lo.get(i), bad += hi.get(i) < lo.get(i);
        printf("  states with upper > lower (drawn for some komi): %llu (%.3f%%); upper < lower: %llu %s\n", gap,
               100.0 * gap / lo.nStates, bad, bad ? "*** ERROR ***" : "(OK)");
    }
    if (!coarse.empty()) {
        WallTable<RM, RN, 4> q;
        q.verbose = false;
        q.buildIndex();
        q.verbose    = true;
        q.thresholds = coarse;
        printf("coarse lower table, 4 bits per state, %zu thresholds:\n", coarse.size());
        q.solve(true, true);
        unsigned long long diff = 0;
        for (unsigned long long i = 0; i < lo.nStates; i++) diff += q.get(i) != q.level(lo.get(i) + T::MINMARGIN);
        printf("  coarse table vs exact table rounded down: %llu values differ %s\n", diff, diff ? "*** MISMATCH ***" : "(OK)");
        auto hq = q.histogram();
        for (int v = 0; v <= q.top; v++)
            printf("  level %2d (%s%.1f) : %llu\n", v, v ? "margin > " : "margin < ", coarse[v ? v - 1 : 0], hq[v]);
        if (dumpPath) dumped = q.dump(dumpPath);
        if (dumped) printf("dumped to %s\n", dumpPath);
    }
    return dumpFailed ? 1 : 0;
}
