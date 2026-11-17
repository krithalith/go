// Region + white wall table for every komi at once (see wall_table.hpp). The one generator of the
// tables forward_solve reads (-T). table_verify.cpp checks a dump on its own (least fixpoint).
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=5 -DRN=5 wall_table.cpp -o wall_table && ./wall_table -d t.bin
// RM x RN is the table board: the region is its first RM - 2 rows, then the wall row and an empty row.
// Contract tables (contract_bound.hpp): -DCCOL=k -DCTIER=0 or 2, the contract stone in column k
// (k < ceil(RN / 2)); a cut needs both tiers for every such k (make_contract_tables.sh).
// -DWALLKOMASTER=1: a plain table with white as ko master (as contract tables are), for the
// two-strip cuts of split_bound.hpp; still a valid plain table.
// Options:
//   -d FILE   dump the table, in the packed form (wall_table.hpp) forward_solve reads
//   -r FILE   read the table from a dump instead of solving it (for the printout, or -f)
//   -f        also solve the table with plain full sweeps and compare (checks the dirty marking;
//             holds a second table, so for small boards)
// 6 bits per state (black's margin + the region's size; regions of up to 31 points).
// 6x6 needs about 107 GB while solving: values 66, index 31, dirty bits 10 (freed before the dump,
// which packs the table next to the dense one; the packed table is what forward_solve holds).
#include "wall_table.hpp"
#include <cstring>
#include <cstdio>
#include <cstdlib>

#ifndef RM
#define RM 5
#endif
#ifndef RN
#define RN 5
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
    bool full = false;
    const char *dumpPath = nullptr, *readPath = nullptr;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-f")) full = true;
        else if (!strcmp(argv[i], "-d") && i + 1 < argc) dumpPath = argv[++i];
        else if (!strcmp(argv[i], "-r") && i + 1 < argc) readPath = argv[++i];
        else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    using T = WallTable<RM, RN, CCOL, CTIER, (CCOL >= 0 ? -1 : WALLKOMASTER)>;
    printf("WallTable %dx%d: %dx%d region above a white wall, white to move%s", RM, RN, RM - 2, RN,
           T::NG == 2 ? ", modulo mirror" : "");
    if (CCOL < 0 && T::KOMASTER) printf("; white is ko master");
    if (CCOL >= 0)
        printf("; contract stone in column %d, tier %d (%s)", CCOL, CTIER,
               CTIER == 0 ? "on the region's last row, its capture is the bottom" : "in the wall, its liberty below it");
    printf("\n");
    T lo;
    lo.buildIndex();
    printf("black's guaranteed margin:\n");
    if (readPath) {
        if (!lo.load(readPath)) return 1;
        lo.unpack();
        printf("  loaded %s\n", readPath);
    } else lo.solve();
    // Dump before anything else, so a long solve is safe on disk.
    bool dumpFailed = false;
    if (dumpPath) {
        if (lo.dump(dumpPath)) printf("dumped to %s (%.1f MB packed)\n", dumpPath, lo.packedBytes() / 1e6);
        else dumpFailed = true, printf("*** the dump to %s FAILED ***\n", dumpPath);
    }
    if (dumpPath && lo.havePacked()) {
        unsigned long long bad = lo.checkPacked();
        printf("  packed table vs the solved one, every state: %llu differ %s\n", bad, bad ? "*** MISMATCH ***" : "(OK)");
        if (bad) return 1;
    }
    auto h = lo.histogram();
    unsigned long long alive = lo.nStates - h[0];
    printf("  white-to-move states by black's guaranteed margin (in the region):\n");
    for (int v = 0; v <= T::TOP; v++)
        if (h[v])
            printf("  %+4d : %14llu  %8.4f%%  %8.4f%% of the states with life\n", T::regionMargin(v), h[v], 100.0 * h[v] / lo.nStates,
                   v ? 100.0 * h[v] / alive : 0.0);
    printf("  black gets nothing in %.4f%% of the states\n", 100.0 * h[0] / lo.nStates);
    if (full) {
        T ref;
        ref.verbose = false;
        ref.buildIndex();
        ref.verbose = true;
        printf("the same by full sweeps:\n");
        ref.solve(false);
        unsigned long long diff = 0;
        for (unsigned long long i = 0; i < lo.nStates; i++) diff += lo.get(i) != ref.get(i);
        printf("  dirty-bit result vs full sweeps: %llu values differ %s\n", diff, diff ? "*** MISMATCH ***" : "(OK)");
    }
    return dumpFailed ? 1 : 0;
}
