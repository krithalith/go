#include "board_truth.hpp"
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
// ForwardSolve vs the full-board table (BoardTruth: BoardTable, whose dumps table_verify checks).
// From random domain states, solve for both provers and compare with the table; every result the
// search stores and every adjudication is checked too (verify hook).
//   plain:   the plain game, one search and on the job tree (1 and 2 threads);
//   contract: the contract tables (contract_bound.hpp), M-2 rows (at least 1) in tier 0, and on a
//            non-square board also the cut across the columns, N-2 columns in tier 0.
// ---------------------------------------------------------------------------

static int g_pass = 0, g_fail = 0;
static void check(const char *what, bool ok) {
    printf("  CHECK %-84s [%s]\n", what, ok ? "PASS" : "FAIL");
    if (ok) g_pass++; else g_fail++;
}

template <int M, int N, float K>
static void run(int positions) {
    using F  = ForwardSolve<M, N, K>;
    using St = typename F::St;
    constexpr int C = M * N;
    printf("%dx%d komi %.1f\n", M, N, K);
    static BoardTruth<M, N> d; // one per board, every komi
    static bool solved = false;
    if (!solved) d.solve(), solved = true;
    auto truth = [&](const St &s) { return d.result(s.b, s.w, s.ko, s.player, K); };

    // Start positions: legal boards, random player, no ko.
    std::vector<St> starts;
    u64 seed = 7;
    while ((int)starts.size() < positions) {
        u32 b = 0, w = 0;
        for (int i = 0; i < C; i++) {
            u64 r = mix64(seed++) % 8; // fuller boards than uniform
            if (r < 3) b |= 1u << i;
            else if (r < 6) w |= 1u << i;
        }
        if (!F::Fast::legal(b, w)) continue;
        starts.push_back(St{b, w, -1, 1 + (int)(mix64(seed++) & 1)});
    }

    static ContractBound<M, N, std::max(1, M - 2), K> cb;
    static ContractBound<M, N, std::max(1, N - 2), K, true> cbCols; // non-square: also the other cut
    cb.solve();
    if (M != N) cbCols.solve();

    // mode: 0 plain (one df-pn search), 1 / 2 the same on the job tree, 1 and 2 threads (tiny jobs,
    // so the tree is used); 3 with the contract cuts, 4 the same on the job tree, 2 threads.
    for (int mode = 0; mode < 5; mode++) {
        F f;
        f.verbose = false;
        f.resizeTable(20);
        f.nodeLimit = 2000000;
        f.verify    = truth;
        if (mode >= 3)
            f.adjudicate = [](const St &s) {
                int a = M != N ? cbCols.decide(s) : 0;
                return a ? a : cb.decide(s);
            };
        u64 wrong = 0, stopped = 0, checked = 0, violations = 0;
        for (const St &s : starts)
            for (int p = 1; p <= 2; p++) {
                int r;
                if (mode == 0 || mode == 3) r = f.solve(s, p);
                else {
                    JobSolve<M, N, K> js(f);
                    js.threads = mode == 1 ? 1 : 2, js.jobNodes = 64, js.verbose = false;
                    r = js.solve(s, p);
                }
                checked += f.stats.verified, violations += f.stats.violations;
                if (r < 0) { stopped++; continue; }
                bool want = truth(s) == (p == 1 ? 1 : -1);
                wrong += (r == 1) != want;
            }
        char what[220];
        static const char *names[] = {"plain", "plain, job tree", "plain, job tree x2", "contract", "contract, job tree x2"};
        snprintf(what, sizeof what, "%s: %zu positions x 2 provers, %llu wrong, %llu stopped; %llu checks, %llu bad", names[mode],
                 starts.size(), wrong, stopped, checked, violations);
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
    printf("ForwardSolve vs the full-board table\n");
    tornEntries(3.0);
    run<3, 3, 0.5f>(300);
    run<3, 4, 0.5f>(300);
    run<3, 4, 2.5f>(300);
    run<4, 4, 0.5f>(200);
    run<4, 4, 3.5f>(200);
    printf("\nSUMMARY: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
