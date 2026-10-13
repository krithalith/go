#include "ref_retro_dense.hpp"
#include "forward_solve.hpp"
#include <cstdio>
#include <vector>

// ---------------------------------------------------------------------------
// ForwardSolve vs DenseRetro. From random domain states, solve for both
// provers and compare with the dense solution; every result the search
// stores and every adjudication is checked too (verify hook).
//   plain:   the plain game;
//   Benson:  Benson adjudication plus Benson pruning (forward_solve.hpp). Half
//            of the start positions have stones inside the other side's
//            Benson area, the case a plain move ban gets wrong.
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

    for (int mode = 0; mode < 2; mode++) {
        F f;
        f.verbose = false;
        f.resizeTable(20);
        f.nodeLimit = 2000000;
        f.verify    = truth;
        if (mode) {
            f.bensonPrune = true;
            f.adjudicate  = [](const St &, auto ab, auto aw) { return BT::template decide<K>(ab, aw); };
        }
        u64 wrong = 0, stopped = 0, checked = 0, violations = 0, cleaned = 0, banned = 0;
        for (const St &s : starts)
            for (int p = 1; p <= 2; p++) {
                int r = f.solve(s, p);
                checked += f.stats.verified, violations += f.stats.violations;
                cleaned += f.stats.cleaned, banned += f.stats.banned;
                if (r < 0) { stopped++; continue; }
                bool want = truth(s) == (p == 1 ? 1 : -1);
                wrong += (r == 1) != want;
            }
        char what[220];
        snprintf(what, sizeof what, "%s: %zu positions (%d with stones in an area) x 2 provers, %llu wrong, "
                 "%llu stopped; %llu checks, %llu bad; %llu banned, %llu cleaned",
                 mode ? "Benson" : "plain ", starts.size(), inside, wrong, stopped, checked, violations, banned, cleaned);
        check(what, wrong == 0 && stopped == 0 && violations == 0);
    }
}

int main() {
    printf("ForwardSolve vs DenseRetro\n");
    run<3, 3, 0.5f>(300);
    run<3, 4, 0.5f>(300);
    run<3, 4, 2.5f>(300);
    run<4, 4, 0.5f>(200);
    run<4, 4, 3.5f>(200);
    printf("\nSUMMARY: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
