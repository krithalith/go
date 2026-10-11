// Timing benchmark for a DenseRetro solve, WITHOUT building the index (so it runs for 5x5).
//
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=5 -DRN=5 -DKOMI=0.5f bench_dense.cpp -o bench && ./bench [GB]
//   (add -DREF_USE_BENSON=false for the no-Benson game)
//
// GB (default 16) sizes the buffers for the memory tests; use something close to what the real
// solve would allocate (5x5: ~90) if you have the RAM, since TLB behaviour depends on it.
//
// What it measures, on runs of consecutive states in the solver's own visiting order (canonical
// legal boards x player x {NO_KO, canonical shape ko points}), started at random points:
//   A. FastMarkov::moves() alone      -- the forward game logic
//   A'. FastMarkov::unmoves() alone   -- the backward game logic
//   B. init work per state            -- moves() + canonicalizing and deduplicating each child
//                                        (everything initCode() does except the index lookups)
//   C. propagation work per state     -- unmoves() + canonicalizing and deduplicating each predecessor
//                                        (everything propagate() does except the lookups)
//   D. index lookup (memory only)     -- a dependent chain of random accesses shaped like
//                                        boardIndex() + a read-modify-write of the value word:
//                                        offset table -> rank directory + bitmap line -> value word
//   E. sequential streaming           -- the per-level scan over the value array and bitmap
// each single-threaded and with all OpenMP threads, and extrapolates:
//   init      = states x (B + children x D)
//   propagate = states x (C + predecessors x D)   (every non-draw state is propagated once)
//   per level = (value array + board bitmap) / streaming bandwidth
#include "ref_retro_dense.hpp"
#include <omp.h>
#include <sys/mman.h>

#ifndef RM
#define RM 5
#endif
#ifndef RN
#define RN 5
#endif
#ifndef KOMI
#define KOMI 0.5f
#endif

using D        = DenseRetro<RM, RN, KOMI>;
using Mask     = D::Mask;
using RawS     = RawState<RM, RN>;
constexpr int C = RM * RN;

static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// Big zeroed buffer, transparent huge pages if available, first-touched in parallel.
static u64 *bigAlloc(size_t words) {
    size_t bytes = words * 8;
    void *p      = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) { fprintf(stderr, "mmap of %.1f GB failed\n", bytes / 1e9); exit(1); }
    madvise(p, bytes, MADV_HUGEPAGE);
    u64 *w = (u64 *)p;
#pragma omp parallel for schedule(static)
    for (size_t i = 0; i < words; i += 512) w[i] = i; // touch every 4 KB page
    return w;
}

// Samples states the way the solver visits them: runs of RUN consecutive states in walk (index)
// order, each starting at a uniformly random raw slot. Consecutive states share most of their
// board, which makes them noticeably cheaper than isolated random ones (warm caches and branch
// predictors), so isolated samples would overestimate. The solver's own order is exactly this:
// canonical black mask, then white masks in pext order, legal canonical boards only, and per board
// player 1, player 2, then its canonical ko states.
constexpr size_t RUN = 256;
static std::vector<RawS> sample(const D &d, size_t n, u64 seed) {
    size_t runs = (n + RUN - 1) / RUN;
    std::vector<RawS> out(runs * RUN);
#pragma omp parallel
    {
        u64 s = seed * 0x9e3779b97f4a7c15ULL + omp_get_thread_num() * 7919;
#pragma omp for schedule(dynamic, 1)
        for (size_t r = 0; r < runs; r++) {
            size_t k = r * RUN, end = k + RUN;
            while (k < end) {
                // Random raw slot: a uniform random ternary board, moved to its canonical black mask.
                Mask b = 0, w = 0;
                for (int c = 0; c < C; c++) {
                    u64 t = mix64(s++) % 3;
                    if (t == 1) b |= 1u << c;
                    if (t == 2) w |= 1u << c;
                }
                int gBest = 0;
                for (int g = 1; g < D::NSYM; g++)
                    if (d.syms[g].apply(b) < d.syms[gBest].apply(b)) gBest = g;
                Mask cb = d.syms[gBest].apply(b), comp = D::FULL & ~cb;
                u64 i = dense_detail::pext32(d.syms[gBest].apply(w), comp), len = 1ULL << __builtin_popcount(comp);
                int gs[D::NSYM], ng = 0;
                for (int g = 1; g < D::NSYM; g++)
                    if (d.syms[g].apply(cb) == cb) gs[ng++] = g;
                // Walk forward within this black mask.
                for (; i < len && k < end; i++) {
                    Mask cw = dense_detail::pdep32((u32)i, comp);
                    bool ok = true;
                    for (int t = 0; t < ng && ok; t++) ok = d.syms[gs[t]].apply(cw) >= cw;
                    if (!ok || !D::legal(cb, cw)) continue;
                    u32 stab = d.stabOf(cb, cw);
                    for (int p = 1; p <= 2 && k < end; p++) out[k++] = d.rawOf(cb, cw, p, -1);
                    for (int p = 1; p <= 2; p++)
                        for (Mask km = d.koReps(cb, cw, p, stab); km && k < end; km &= km - 1)
                            out[k++] = d.rawOf(cb, cw, p, __builtin_ctz(km));
                }
            }
        }
    }
    return out;
}

using Fast = D::Fast;
using St   = D::St;

// Canonical key: everything indexOfSt() computes before touching the index.
static u64 canonKey(const D &d, const St &s) {
    auto c = d.canon(s.b, s.w);
    int ko = s.ko < 0 ? -1 : d.koRep(d.syms[c.g].img[s.ko], c.stab);
    return ((u64)c.b << 32 | c.w) ^ mix64((u64)(ko + 2) * 4 + s.player);
}

// Moves / un-moves only: count them.
static int movesOnly(const St &s, u64 &sink) {
    int n = 0;
    Fast::moves(s, [&](int, PlayResult r, const St &c) { n += r.isOther(); sink += c.b; return true; });
    return n;
}
static int unmovesOnly(const St &s, u64 &sink) {
    int n = 0;
    Fast::unmoves(s, [&](const St &p, int) { n++; sink += p.w; });
    return n;
}
// Children of s as initCode() finds them: number of distinct canonical non-ending children.
static int childWork(const D &d, const St &s, u64 &sink) {
    u64 kids[C + 1];
    int n = 0;
    Fast::moves(s, [&](int, PlayResult r, const St &c) {
        if (!r.isOther()) return (s.player == 1) != r.isWin(); // initCode() stops at a winning ending
        u64 k    = canonKey(d, c);
        bool dup = false;
        for (int j = 0; j < n && !dup; j++) dup = kids[j] == k;
        if (!dup) kids[n++] = k;
        return true;
    });
    sink += n ? kids[0] : 0;
    return n;
}
static int predWork(const D &d, const St &s, u64 &sink) {
    u64 ps[512];
    int n = 0;
    Fast::unmoves(s, [&](const St &p, int) { if (n < 512) ps[n++] = canonKey(d, p); });
    std::sort(ps, ps + n);
    n = (int)(std::unique(ps, ps + n) - ps);
    sink += n ? ps[0] : 0;
    return n;
}

// Run f over the samples with `threads` threads; returns ns per sample (wall) and the average of f.
template <class F>
static std::pair<double, double> timeIt(const std::vector<St> &ss, int threads, F f) {
    u64 total = 0, sink = 0;
    double t0 = now();
#pragma omp parallel for num_threads(threads) schedule(dynamic, RUN) reduction(+ : total, sink)
    for (size_t i = 0; i < ss.size(); i++) {
        u64 sk = 0;
        total += f(ss[i], sk);
        sink += sk;
    }
    double dt = now() - t0;
    if (sink == 42) printf(" ");
    return {dt / ss.size() * 1e9, (double)total / ss.size()};
}

int main(int argc, char **argv) {
    double gb   = argc > 1 ? atof(argv[1]) : 16;
    int threads = omp_get_max_threads();
    printf("bench_dense %dx%d komi %.1f, Benson %d, %d threads, %.0f GB memory tests\n", RM, RN, KOMI, (int)USE_BENSON,
           threads, gb);

    D d;
    d.makeSyms();
    double tb = now();
    Fast::bensonTable();
    if (USE_BENSON) printf("Benson table (2^%d entries, %.0f MB) built in %.1fs\n", C, (1ULL << C) * 4 / 1e6, now() - tb);

    // Domain sizes (from ko_stats.cpp) and the raw slot count of the board bitmap.
    double states = 0, boards = 0;
    if (RM * RN == 16 && RM == 4) { states = 6360880; boards = 3047783; }
    if (RM == 4 && RN == 5) { states = 965066020; boards = 460114319; }
    if (RM == 5 && RN == 5) { states = 109192773470.0; boards = 51790408755.0; }
    double slots = 0;
    for (u64 bl = 0; bl <= D::FULL; bl++) {
        Mask b  = (Mask)bl;
        bool ok = true;
        for (int g = 1; g < D::NSYM && ok; g++) ok = d.syms[g].apply(b) >= b;
        if (ok) slots += (double)(1ULL << (C - __builtin_popcount(b)));
    }

    // ---- CPU work -----------------------------------------------------------------------------
    size_t n1 = 20000, nT = 20000 * (size_t)threads;
    auto r1 = sample(d, n1, 1), rT = sample(d, nT, 2);
    std::vector<St> s1, sT;
    for (auto &r : r1) s1.push_back(Fast::fromRaw(r));
    for (auto &r : rT) sT.push_back(Fast::fromRaw(r));
    printf("\nsampled %zu + %zu domain states\n", n1, nT);

    auto A1 = timeIt(s1, 1, [&](const St &s, u64 &k) { return movesOnly(s, k); });
    auto AT = timeIt(sT, threads, [&](const St &s, u64 &k) { return movesOnly(s, k); });
    auto U1 = timeIt(s1, 1, [&](const St &s, u64 &k) { return unmovesOnly(s, k); });
    auto UT = timeIt(sT, threads, [&](const St &s, u64 &k) { return unmovesOnly(s, k); });
    auto B1 = timeIt(s1, 1, [&](const St &s, u64 &k) { return childWork(d, s, k); });
    auto BT = timeIt(sT, threads, [&](const St &s, u64 &k) { return childWork(d, s, k); });
    auto C1 = timeIt(s1, 1, [&](const St &s, u64 &k) { return predWork(d, s, k); });
    auto CT = timeIt(sT, threads, [&](const St &s, u64 &k) { return predWork(d, s, k); });

    printf("\n%-44s %12s %12s %10s\n", "per state (wall ns)", "1 thread", "all threads", "speedup");
    auto row = [&](const char *what, std::pair<double, double> a, std::pair<double, double> b) {
        printf("%-44s %12.0f %12.1f %9.1fx\n", what, a.first, b.first, a.first / b.first);
    };
    row("A. moves() only", A1, AT);
    row("A'. unmoves() only", U1, UT);
    row("B. init: moves + canonicalize + dedupe", B1, BT);
    row("C. propagate: unmoves + canonicalize + dedupe", C1, CT);
    printf("per state: %.2f non-ending moves, %.2f un-moves; %.2f distinct canonical children, %.2f predecessors\n",
           AT.second, UT.second, BT.second, CT.second);

    // ---- Index build ---------------------------------------------------------------------------
    // Both passes enumerate every raw slot of every canonical black mask (legality, canonical
    // check, ko count). Time that on black masks drawn like raw slots (from uniform ternary boards).
    double buildNsPerSlot = 0;
    {
        size_t nMasks = 16 * (size_t)threads;
        std::vector<Mask> ms(nMasks);
        u64 sd = 777;
        for (auto &m : ms) {
            Mask b = 0;
            for (int c = 0; c < C; c++)
                if (mix64(sd++) % 3 == 1) b |= 1u << c;
            Mask best = b;
            for (int g = 1; g < D::NSYM; g++) best = std::min(best, d.syms[g].apply(b));
            m = best;
        }
        double tS = now(), sl = 0;
        u64 sink = 0;
#pragma omp parallel for schedule(dynamic, 1) reduction(+ : sl, sink)
        for (size_t i = 0; i < nMasks; i++) {
            sl += (double)(1ULL << (C - __builtin_popcount(ms[i])));
            d.enumMask(ms[i], [&](u64, Mask w, u32 stab) { sink += d.koCount(ms[i], w, stab); });
        }
        buildNsPerSlot = (now() - tS) / sl * 1e9;
        if (sink == 42) printf(" ");
        printf("\nindex build: %.2f ns per raw slot (all threads)\n", buildNsPerSlot);
    }

    // ---- Memory -------------------------------------------------------------------------------
    // Buffers: offset table (2^C words, as in DenseRetro), "index" (bitmap + directory) and
    // "values", splitting GB 1:3 like the real ~14 GB : ~68 GB.
    size_t offW = (size_t)1 << C, idxW = (size_t)(gb * 0.25e9 / 8), valW = (size_t)(gb * 0.75e9 / 8);
    idxW = std::max<size_t>(idxW, 1 << 20);
    valW = std::max<size_t>(valW, 1 << 20);
    double t0 = now();
    u64 *off = bigAlloc(offW), *idx = bigAlloc(idxW), *val = bigAlloc(valW);
    printf("\nallocated %.1f GB in %.1fs\n", (offW + idxW + valW) * 8 / 1e9, now() - t0);

    // D. One lookup = off[h] -> idx line (directory entry and bitmap word) -> value word RMW.
    auto lookups = [&](int th, size_t n) {
        double t = now();
        u64 sink = 0;
#pragma omp parallel num_threads(th) reduction(+ : sink)
        {
            u64 s = 12345 + 1000003ULL * omp_get_thread_num();
#pragma omp for schedule(static)
            for (size_t i = 0; i < n; i++) {
                u64 h   = mix64(s++);
                u64 a   = off[h & (offW - 1)];
                u64 p   = (a + (h >> 20)) % (idxW - 8);
                u64 dir = idx[p & ~7ULL], word = idx[p | 1];
                u64 v   = (dir + word + h) % valW;
                __atomic_fetch_xor(&val[v], h, __ATOMIC_RELAXED);
                sink += a;
            }
        }
        if (sink == 42) printf(" ");
        return (now() - t) / n * 1e9;
    };
    double D1 = lookups(1, 2000000), DT = lookups(threads, 20000000ULL * threads / 8);

    // E. Streaming read of the value buffer.
    auto stream = [&](int th) {
        double t = now();
        u64 sink = 0;
#pragma omp parallel for num_threads(th) reduction(+ : sink) schedule(static)
        for (size_t i = 0; i < valW; i++) sink += val[i];
        if (sink == 42) printf(" ");
        return valW * 8 / (now() - t) / 1e9;
    };
    double E1 = stream(1), ET = stream(threads);

    printf("\n%-44s %12s %12s %10s\n", "memory", "1 thread", "all threads", "speedup");
    printf("%-44s %12.1f %12.2f %9.1fx\n", "D. index lookup + value RMW (ns, wall)", D1, DT, D1 / DT);
    printf("%-44s %12.1f %12.1f %9.1fx\n", "E. streaming read (GB/s)", E1, ET, ET / E1);

    // ---- Extrapolation ------------------------------------------------------------------------
    if (states == 0) { printf("\n(no domain size on record for %dx%d, no extrapolation)\n", RM, RN); return 0; }
    double valBytes = states * D::BITS / 8, bmBytes = slots / 8 * 1.125, koBytes = boards / 8 * 1.2;
    double initT1 = states * (B1.first + BT.second * D1) * 1e-9, initT = states * (BT.first + BT.second * DT) * 1e-9;
    double propT1 = states * (C1.first + CT.second * D1) * 1e-9, propT = states * (CT.first + CT.second * DT) * 1e-9;
    double levelT = (valBytes + bmBytes) / (ET * 1e9);
    printf("\n==== extrapolation for %dx%d: %.0f states, %.0f boards, %.3g raw slots ====\n", RM, RN, states, boards,
           slots);
    printf("memory: values %.1f GB (%d bits/state), board bitmap %.1f GB, ko tiers ~%.1f GB, offsets %.2f GB"
           " -> ~%.0f GB\n",
           valBytes / 1e9, D::BITS, bmBytes / 1e9, koBytes / 1e9, offW * 8 / 1e9,
           (valBytes + bmBytes + koBytes + offW * 8) / 1e9);
    auto hms = [](double s) {
        static char buf[4][32];
        static int k = 0;
        char *b = buf[k++ & 3];
        snprintf(b, 32, "%dh%02dm%02ds", (int)(s / 3600), (int)(s / 60) % 60, (int)s % 60);
        return b;
    };
    printf("%-28s %14s %14s\n", "", "1 thread", "all threads");
    printf("%-28s %14s %14s\n", "init (children + lookups)", hms(initT1), hms(initT));
    printf("%-28s %14s %14s\n", "propagation (all levels)", hms(propT1), hms(propT));
    printf("%-28s %14s %14s\n", "scan per level", hms(levelT * ET / E1), hms(levelT));
    printf("%-28s %14s %14s\n", "total, +100 level scans", hms(initT1 + propT1 + 100 * levelT * ET / E1),
           hms(initT + propT + 100 * levelT));
    printf("%-28s %14s %14s\n", "index build (2 passes)", "", hms(2 * slots * buildNsPerSlot * 1e-9));
}