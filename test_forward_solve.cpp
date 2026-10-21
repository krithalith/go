#include "ref_retro_dense.hpp"
#include "forward_solve.hpp"
#include "job_solve.hpp"
#include "contract_bound.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>

// ---------------------------------------------------------------------------
// ForwardSolve vs DenseRetro. From random domain states, solve for both
// provers and compare with the dense solution; every result the search
// stores and every adjudication is checked too (verify hook).
//   plain:   the plain game;
//   Benson:  Benson adjudication plus Benson pruning (forward_solve.hpp). Half
//            of the start positions have stones inside the other side's
//            Benson area, the case a plain move ban gets wrong.
//   contract: Benson plus the contract tables (contract_bound.hpp), M-2 rows (at least 1) in tier 0,
//            and on a non-square board also the cut across the columns, N-2 columns in tier 0.
// ---------------------------------------------------------------------------

static int g_pass = 0, g_fail = 0;
static void check(const char *what, bool ok) {
    printf("  CHECK %-84s [%s]\n", what, ok ? "PASS" : "FAIL");
    if (ok) g_pass++; else g_fail++;
}

template <int M, int N, float K>
static void run(int positions) {
    using D  = DenseRetro<M, N, K>;
    using F  = ForwardSolve<M, N, K>;
    using St = typename F::St;
    using BT = BensonMask<M, N>;
    constexpr int C = M * N;
    printf("%dx%d komi %.1f\n", M, N, K);
    D d;
    d.verbose = false;
    d.solve();
    auto truth = [&](const St &s) {
        PlayResult r = d.resultOf(s);
        return r == WIN ? 1 : r == LOSS ? -1 : 0;
    };

    // Start positions: legal boards, random player, no ko; half with stones inside an area.
    std::vector<St> starts;
    u64 seed = 7;
    int inside = 0;
    while ((int)starts.size() < positions) {
        u32 b = 0, w = 0;
        for (int i = 0; i < C; i++) {
            u64 r = mix64(seed++) % 8; // fuller boards than uniform
            if (r < 3) b |= 1u << i;
            else if (r < 6) w |= 1u << i;
        }
        if (!D::legal(b, w)) continue;
        bool in = (b & BT::area(w)) || (w & BT::area(b));
        if (!in && inside * 2 < (int)starts.size()) continue;
        inside += in;
        starts.push_back(St{b, w, -1, 1 + (int)(mix64(seed++) & 1)});
    }

    static ContractBound<M, N, std::max(1, M - 2), K> cb;
    static ContractBound<M, N, std::max(1, N - 2), K, true> cbCols; // non-square: also the other cut
    cb.init(nullptr, false);
    if (M != N) cbCols.init(nullptr, false);

    // mode: 0 plain, 1 Benson (one df-pn search); 2 / 3 the same on the job tree, 1 thread;
    // 4 / 5 on the job tree, 2 threads. Tiny jobs, so the tree is used. 6: contract (one search).
    for (int mode = 0; mode < 7; mode++) {
        F f;
        f.verbose = false;
        f.resizeTable(20);
        f.nodeLimit = 2000000;
        f.verify    = truth;
        if (mode & 1 || mode == 6) {
            f.bensonPrune = true;
            f.adjudicate  = [](const St &, auto ab, auto aw) { return BT::template decide<K>(ab, aw); };
        }
        if (mode == 6)
            f.adjudicate = [](const St &s, auto ab, auto aw) {
                int a = BT::template decide<K>(ab, aw);
                if (!a && M != N) a = cbCols.decide(s);
                return a ? a : cb.decide(s);
            };
        u64 wrong = 0, stopped = 0, checked = 0, violations = 0, cleaned = 0, banned = 0;
        for (const St &s : starts)
            for (int p = 1; p <= 2; p++) {
                int r;
                if (mode < 2) r = f.solve(s, p);
                else {
                    JobSolve<M, N, K> js(f);
                    js.threads = mode < 4 ? 1 : 2, js.jobNodes = 64, js.verbose = false;
                    r = js.solve(s, p);
                }
                checked += f.stats.verified, violations += f.stats.violations;
                cleaned += f.stats.cleaned, banned += f.stats.banned;
                if (r < 0) { stopped++; continue; }
                bool want = truth(s) == (p == 1 ? 1 : -1);
                wrong += (r == 1) != want;
            }
        char what[220];
        static const char *names[] = {"plain", "Benson", "plain, job tree", "Benson, job tree", "plain, job tree x2",
                                      "Benson, job tree x2", "Benson + contract"};
        snprintf(what, sizeof what, "%s: %zu positions (%d with stones in an area) x 2 provers, %llu wrong, "
                 "%llu stopped; %llu checks, %llu bad; %llu banned, %llu cleaned",
                 names[mode], starts.size(), inside, wrong, stopped, checked, violations, banned, cleaned);
        check(what, wrong == 0 && stopped == 0 && violations == 0);
    }
}

// Shared table entries are loaded and stored whole (one aligned 16-byte access each): writers
// (half of the hardware threads) keep overwriting one entry with two different values while readers check that they only
// ever see one value or the other, never a mix.
static void tornEntries(double seconds) {
    using F = ForwardSolve<3, 3, 0.5f>;
    using E = F::Entry;
    alignas(64) static E slot;
    const E a{0x0123456789abcdefULL, 0x11111111u, 0x22222222u}, b{0xfedcba9876543210ULL, 0x33333333u, 0x44444444u};
    F::Table::save(slot, a);
    std::atomic<bool> done{false};
    std::atomic<unsigned long long> reads{0}, torn{0};
    auto same = [](const E &x, const E &y) { return x.key == y.key && x.pn == y.pn && x.dn == y.dn; };
    std::vector<std::thread> th;
    const int half = std::max(1u, std::thread::hardware_concurrency() / 2); // all cores: half write, half read
    for (int w = 0; w < half; w++)
        th.emplace_back([&, w] {
            for (unsigned long long i = 0; !done; i++) F::Table::save(slot, (i + w) & 1 ? a : b);
        });
    for (int r = 0; r < half; r++)
        th.emplace_back([&] {
            unsigned long long n = 0, bad = 0;
            while (!done) {
                E e = F::Table::load(slot);
                n++, bad += !same(e, a) && !same(e, b);
            }
            reads += n, torn += bad;
        });
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
    done = true;
    for (auto &t : th) t.join();
    char what[220];
    snprintf(what, sizeof what, "table entries under %d writers and %d readers: %llu reads, %llu torn", half, half, reads.load(),
             torn.load());
    check(what, torn == 0 && reads > 0);
}

int main() {
    printf("ForwardSolve vs DenseRetro\n");
    tornEntries(3.0);
    run<3, 3, 0.5f>(300);
    run<3, 4, 0.5f>(300);
    run<3, 4, 2.5f>(300);
    run<4, 4, 0.5f>(200);
    run<4, 4, 3.5f>(200);
    printf("\nSUMMARY: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
