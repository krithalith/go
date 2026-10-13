#include "ref_retro_dense.hpp"
#include "ref_retro_markov.hpp"
#include "benson_mask.hpp"
#include <unordered_set>
#include <unordered_map>
#include <unistd.h>
#include <cstdio>
#include <vector>

// ---------------------------------------------------------------------------
// DenseRetro tests.
//  1. Index: every domain state (all legal boards x player x {NO_KO, shape ko
//     points}) maps into [0, nStates), symmetric images map to the same index,
//     and the indices hit are exactly [0, nStates) -- a bijection between
//     symmetry classes and indices. nStates is also compared with the unique
//     state counts from ko_stats.cpp.
//  2. Values: every state RefRetroMarkov reaches from the empty board has the
//     same value in DenseRetro, and the root distances agree.
//  3. Colour counts add up; dump / load round trip is exact.
//  4. Random certificate: no violations, the value array is unchanged
//     afterwards, and the size does not depend on the thread count.
//  5. Small certificate (depth-first proof search), checked with RefGameMarkov:
//     the kept move of every prover node and every opponent move stay inside
//     the certificate or end the game as a prover win, the certificate is
//     free of cycles (provable from the endings upwards), values unchanged.
//  6. Benson adjudication (benson_mask.hpp, used by the forward search), in
//     the same pass as 1: on every domain state where one side's Benson area
//     alone beats the rest, that side wins (whoever is to move, any ko).
// -DDENSE_TEST_4X4 adds 4x4.
// ---------------------------------------------------------------------------

static int g_pass = 0, g_fail = 0;
static void check(const char *what, bool ok) {
    printf("  CHECK %-84s [%s]\n", what, ok ? "PASS" : "FAIL");
    if (ok) g_pass++; else g_fail++;
}

template <int M, int N, float K>
static void run(u64 koStatsUnique) {
    using D   = DenseRetro<M, N, K>;
    using R   = RefRetroMarkov<M, N, K>;
    using Key = RawKey<M, N>;
    constexpr int C = M * N;
    printf("%dx%d komi %.1f\n", M, N, K);

    D d;
    d.verbose = false;
    d.solve();

    // 1. Index bijection over the whole domain (skipped when the domain is too big to list).
    if (C <= 12) {
        std::vector<char> hit(d.nStates, 0);
        u64 total = 1, domain = 0, outOfRange = 0, symBad = 0, bensonDecided = 0, bensonBad = 0;
        for (int i = 0; i < C; i++) total *= 3;
        for (u64 code = 0; code < total; code++) {
            Board<M, N> b{};
            u64 x = code;
            for (int i = 0; i < C; i++) { b[i / N][i % N] = (u8)(x % 3); x /= 3; }
            typename D::Mask bm, wm;
            D::toMasks(b, bm, wm);
            if (!D::legal(bm, wm)) continue;
            for (int p = 1; p <= 2; p++) {
                std::vector<int> kos{-1};
                for (auto k = D::koMask(p == 1 ? wm : bm, D::FULL & ~(bm | wm)); k; k &= k - 1) kos.push_back(__builtin_ctz(k));
                for (int k : kos) {
                    domain++;
                    auto s = d.rawOf(bm, wm, p, k);
                    u64 i  = d.indexOf(s);
                    if (i >= d.nStates) { outOfRange++; continue; }
                    hit[i] = 1;
                    // 6. Benson adjudication against the solution.
                    if (int a = BensonMask<M, N>::template decide<K>(BensonMask<M, N>::area(bm), BensonMask<M, N>::area(wm))) {
                        bensonDecided++;
                        PlayResult r = d.resultOf(typename D::St{bm, wm, k, p});
                        bensonBad += !(a > 0 ? r == WIN : r == LOSS);
                    }
                    // Every symmetric image lands on the same index.
                    for (int g = 1; g < D::NSYM; g++) {
                        auto &sy = d.syms[g];
                        int gk   = k < 0 ? -1 : sy.img[k];
                        auto t   = d.rawOf(sy.apply(bm), sy.apply(wm), p, gk);
                        if (d.indexOf(t) != i) symBad++;
                    }
                }
            }
        }
        u64 hits = 0;
        for (char h : hit) hits += h;
        char what[200];
        snprintf(what, sizeof(what), "index: %llu domain states -> %llu indices, all hit %llu, out of range %llu, "
                 "symmetry mismatches %llu", (unsigned long long)domain, (unsigned long long)d.nStates,
                 (unsigned long long)hits, (unsigned long long)outOfRange, (unsigned long long)symBad);
        check(what, hits == d.nStates && outOfRange == 0 && symBad == 0);
        snprintf(what, sizeof(what), "Benson adjudication: decides %llu of %llu domain states, %llu against the solution",
                 (unsigned long long)bensonDecided, (unsigned long long)domain, (unsigned long long)bensonBad);
        check(what, bensonBad == 0);
    }
    {
        char what[200];
        snprintf(what, sizeof(what), "state count %llu == ko_stats unique count %llu", (unsigned long long)d.nStates,
                 (unsigned long long)koStatsUnique);
        check(what, d.nStates == koStatsUnique);
    }

    // 2. Values vs RefRetroMarkov.
    R r;
    r.verbose = false;
    r.run();
    u64 bad = 0;
    for (u64 k : r.keys) {
        auto s = Key::unpack(k);
        PlayResult want = r.lookup(s), got = d.value(s);
        if (want != got && bad++ < 3) {
            printf("  .. mismatch RefRetroMarkov %s dense %s:\n", D::name(want), D::name(got));
            RefGameMarkov<M, N, K>::fromRaw(s).printCur();
        }
    }
    char what[200];
    snprintf(what, sizeof(what), "values: %zu reachable states compared, %llu bad | root %s dist %d vs %s dist %d",
             r.keys.size(), (unsigned long long)bad, D::name(d.rootValue()), d.rootDist, D::name(r.rootValue()),
             r.rootDistance());
    check(what, bad == 0 && d.rootValue() == r.rootValue() && d.rootDist == r.rootDistance());

    // 3. Absolute counts add up; dump / load round trip.
    auto a = d.absCounts();
    auto mc = d.counts();
    char path[] = "/tmp/dense_test_XXXXXX";
    int fd      = mkstemp(path);
    if (fd >= 0) close(fd);
    D e;
    e.verbose = false;
    bool ok   = d.dumpValues(path) && e.loadValues(path);
    u64 diff  = 0;
    for (u64 i = 0; ok && i < d.nStates; i++) {
        int x = d.get(i), y = e.get(i);
        diff += D::pending(x) != D::pending(y) || (!D::pending(x) && D::isWin(x) != D::isWin(y));
    }
    remove(path);
    snprintf(what, sizeof(what), "dump/load round trip: %llu values differ; black %llu + draw %llu + white %llu == %llu",
             (unsigned long long)diff, (unsigned long long)a[0], (unsigned long long)a[1], (unsigned long long)a[2],
             (unsigned long long)d.nStates);
    check(what, ok && diff == 0 && a[0] + a[1] + a[2] == d.nStates && a[1] == mc[1]);

    // 4. Random certificate (in place): no violations, values restored exactly, and the same size
    //    whatever the thread count.
    std::vector<int> before(d.nStates);
    for (u64 i = 0; i < d.nStates; i++) before[i] = D::pending(d.get(i)) ? 0 : D::isWin(d.get(i)) ? 1 : 2;
    auto r1 = d.certificate(0, 7);
#ifdef _OPENMP
    int th = omp_get_max_threads();
    omp_set_num_threads(1);
    auto r2 = d.certificate(0, 7);
    omp_set_num_threads(th);
#else
    auto r2 = r1;
#endif
    u64 changed = 0;
    for (u64 i = 0; i < d.nStates; i++) changed += before[i] != (D::pending(d.get(i)) ? 0 : D::isWin(d.get(i)) ? 1 : 2);
    snprintf(what, sizeof(what), "random certificate: %llu states (1 thread: %llu), %llu violations, %llu values changed",
             (unsigned long long)r1.states, (unsigned long long)r2.states, (unsigned long long)r1.violations,
             (unsigned long long)changed);
    check(what, r1.violations == 0 && r1.states == r2.states && r1.edges == r2.edges && changed == 0 &&
                    (r1.winMode || d.rootValue() == DRAW));

    // 5. Small certificate from the empty board (from the first decided position after one move
    //    when the empty board is a draw), for every move order and with a depth limit.
    using F = FastMarkov<M, N, K>;
    using G = RefGameMarkov<M, N, K>;
    typename D::St start{0, 0, -1, 1};
    bool haveStart = d.rootValue() != DRAW;
    for (int mv = -1; mv < C && !haveStart; mv++)
        if (d.stateAfter({mv}, start)) haveStart = !D::pending(d.get(d.indexOfSt(start)));
    for (int h = 0; h <= 3 && haveStart; h++) { // 3: order 2 with a depth limit that has to be raised
        std::vector<typename D::CertNode> nodes;
        auto sc = d.smallCertificate(start, h == 3 ? 2 : h, 5, ~0ULL, &nodes, h == 3 ? 2 : 0);
        std::unordered_map<u64, size_t> pos; // state index -> node
        for (size_t i = 0; i < nodes.size(); i++) pos[d.indexOfSt(nodes[i].s)] = i;
        // Per node: the nodes it rests on; open = a move leaves the certificate or loses.
        u64 open = 0, wrongSide = 0;
        std::vector<std::vector<size_t>> need(nodes.size());
        for (size_t i = 0; i < nodes.size(); i++) {
            G g          = G::fromRaw(F::toRaw(nodes[i].s));
            bool prover  = g.player == sc.prover, endsWon = false;
            wrongSide   += prover != (nodes[i].mv != -3);
            for (int mv = -1; mv < C; mv++) {
                if (prover && nodes[i].mv != -2 && mv != nodes[i].mv) continue;
                G c          = g;
                PlayResult r = c.play(mv < 0 ? PASS : int2{mv / N, mv % N});
                if (c.player == g.player) { open += prover && nodes[i].mv != -2; continue; } // illegal
                if (r != OTHER) {
                    bool won = (r == WIN) == (sc.prover == 1);
                    if (prover) endsWon |= won;
                    else open += !won;
                    continue;
                }
                if (prover && nodes[i].mv == -2) continue;
                auto it = pos.find(d.indexOf(c.raw()));
                if (it == pos.end()) open++;
                else need[i].push_back(it->second);
            }
            if (prover && nodes[i].mv == -2) open += !endsWon;
        }
        std::vector<char> proved(nodes.size(), 0);
        u64 nProved = 0;
        for (bool again = true; again;) {
            again = false;
            for (size_t i = nodes.size(); i-- > 0;) {
                if (proved[i]) continue;
                bool all = true;
                for (size_t j : need[i]) all = all && proved[j];
                if (all) proved[i] = 1, nProved++, again = true;
            }
        }
        changed = 0;
        for (u64 i = 0; i < d.nStates; i++) changed += before[i] != (D::pending(d.get(i)) ? 0 : D::isWin(d.get(i)) ? 1 : 2);
        snprintf(what, sizeof(what), "small certificate (order %d%s): %llu states, %llu open moves, %llu on a cycle, "
                 "%llu values changed", h == 3 ? 2 : h, h == 3 ? ", depth limit" : "", (unsigned long long)sc.states, (unsigned long long)open,
                 (unsigned long long)(nodes.size() - nProved), (unsigned long long)changed);
        check(what, sc.ok && nodes.size() == sc.states && pos.size() == nodes.size() && open == 0 && wrongSide == 0 &&
                        nProved == nodes.size() && changed == 0 && sc.states <= sc.searched);
    }
    printf("    (%d levels, %llu canonical states)\n", d.levels, (unsigned long long)d.nStates);
}

int main() {
    printf("DenseRetro vs RefRetroMarkov\n");
    // Unique (board, player, koP) state counts from ko_stats.cpp.
    run<1, 5, 0.5f>(144);
    run<1, 5, 1.5f>(144);
    run<2, 2, 0.5f>(26);
    run<2, 3, 0.5f>(296);
    run<2, 3, 2.5f>(296);
    run<2, 5, 0.5f>(18464);
    run<2, 5, 3.5f>(18464);
    run<3, 3, 0.5f>(3744);
    run<3, 3, 4.5f>(3744);
    run<3, 3, 9.5f>(3744);
    run<3, 4, 0.5f>(169292);
    run<3, 4, 2.5f>(169292);
    run<3, 4, 4.5f>(169292);
#ifdef DENSE_TEST_4X4 // ~20 min, mostly RefRetroMarkov (46.5M reachable states)
    run<4, 4, 0.5f>(6360880);
#endif
    printf("\nSUMMARY: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
