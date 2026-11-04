#include "ref_game_markov.hpp"
#include "fast_markov.hpp"
#include <chrono>
#include <algorithm>
#include <cstdio>
#include <tuple>
#include <vector>

// ---------------------------------------------------------------------------
// FastMarkov vs RefGameMarkov. For every domain state (all of them on small
// boards, a uniform random sample on 4x4 and up):
//   domain:   FastMarkov::legal and koPoints agree with the definitions below
//             (written out on RefGameMarkov boards);
//   forward:  for every move (pass + every cell), legality, result and the
//             child state agree with RefGameMarkov::play().
// ---------------------------------------------------------------------------

static int g_pass = 0, g_fail = 0;
static void check(const char *what, bool ok) {
    printf("  CHECK %-84s [%s]\n", what, ok ? "PASS" : "FAIL");
    if (ok) g_pass++; else g_fail++;
}

// Domain definitions.
template <int M, int N, float K>
struct Def {
    using G = RefGameMarkov<M, N, K>;
    // Every chain has a liberty.
    static bool legal(const Board<M, N> &b) {
        for (int m = 0; m < M; m++)
            for (int n = 0; n < N; n++) {
                G g{};
                g.b = b;
                if (b[m][n] && !g.reaches({m, n}, 0)) return false;
            }
        return true;
    }
    // k is a shape ko point for player p: k is empty, all its neighbours are the opponent's,
    // and exactly one neighbouring chain has no liberty but k, a lone stone.
    static bool ko(const Board<M, N> &b, int p, int2 k) {
        if (b[k]) return false;
        for (auto np : G::neighbors(k))
            if (b[np] != 3 - p) return false;
        G g{};
        g.b    = b;
        g.b[k] = (u8)p; // fill k: the chains left without a liberty are the ones whose only liberty was k
        int chains = 0, stones = 0;
        for (auto np : G::neighbors(k))
            if (g.b[np] == 3 - p && !g.reaches(np, 0, &stones)) chains++;
        return chains == 1 && stones == 1;
    }
};

template <int M, int N, float K>
static void run(u64 samples = 0) {
    using G   = RefGameMarkov<M, N, K>;
    using F   = FastMarkov<M, N, K>;
    using D   = Def<M, N, K>;
    using St  = typename F::St;
    using Key = RawKey<M, N>;
    constexpr int C = M * N;
    auto t0 = std::chrono::steady_clock::now();

    // Domain states: all (samples == 0) or a uniform random sample. Fast's legal / koPoints are
    // checked against the definitions on every board looked at.
    std::vector<St> dom;
    size_t boards = 0, domainBad = 0;
    auto addBoard = [&](const Board<M, N> &b, u64 pick) {
        boards++;
        St s0 = F::fromRaw(RawState<M, N>{b, NO_KO, 1});
        bool lg = D::legal(b);
        domainBad += lg != F::legal(s0.b, s0.w);
        if (!lg) return false;
        std::vector<St> st;
        for (int p = 1; p <= 2; p++) {
            St s     = s0;
            s.player = p;
            st.push_back(s);
            typename F::Mask km = 0;
            for (int k = 0; k < C; k++)
                if (D::ko(b, p, {k / N, k % N})) km |= 1u << k, s.ko = k, st.push_back(s);
            domainBad += km != F::koPoints(s);
        }
        if (!samples) dom.insert(dom.end(), st.begin(), st.end());
        else if (pick % (2 + 2 * C) < st.size()) dom.push_back(st[pick % (2 + 2 * C)]);
        return true;
    };
    if (!samples) {
        u64 total = 1;
        for (int i = 0; i < C; i++) total *= 3;
        for (u64 code = 0; code < total; code++) {
            Board<M, N> b{};
            u64 x = code;
            for (int i = 0; i < C; i++) { b[i / N][i % N] = (u8)(x % 3); x /= 3; }
            addBoard(b, 0);
        }
    } else {
        u64 s = 99;
        while (dom.size() < samples) {
            Board<M, N> b{};
            for (int i = 0; i < C; i++) b[i / N][i % N] = (u8)(mix64(s++) % 3);
            addBoard(b, mix64(s++));
        }
    }

    size_t fwdBad = 0, moves = 0;
    for (const St &s : dom) {
        G g = G::fromRaw(F::toRaw(s));
        // Forward.
        std::vector<std::tuple<int, int, u64>> fast, ref; // (mv, result kind, child key or 0)
        F::moves(s, [&](int mv, PlayResult r, const St &c) {
            fast.push_back({mv, (int)r, r == OTHER ? Key::pack(F::toRaw(c)) : 0});
            return true;
        });
        for (int mv = -1; mv < C; mv++) {
            G c          = g;
            PlayResult r = c.play(mv < 0 ? PASS : int2{mv / N, mv % N});
            if (c.player == g.player) continue; // illegal
            ref.push_back({mv, (int)r, r == OTHER ? Key::pack(c.raw()) : 0});
        }
        std::sort(fast.begin(), fast.end());
        std::sort(ref.begin(), ref.end());
        moves += ref.size();
        if (fast != ref && fwdBad++ < 3) {
            printf("  .. forward mismatch (fast %zu, ref %zu) for:\n", fast.size(), ref.size());
            g.printCur();
        }
    }
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    char what[220];
    snprintf(what, sizeof(what), "%dx%d komi %4.1f: %s%zu states, %zu moves -- %zu/%zu bad [%.1fs]", M, N, K,
             samples ? "sample of " : "all ", dom.size(), moves, domainBad, fwdBad, secs);
    check(what, domainBad == 0 && fwdBad == 0);
}

int main() {
    printf("FastMarkov vs RefGameMarkov\n");
    run<1, 2, 0.5f>();
    run<1, 5, 1.5f>();
    run<1, 6, 0.5f>();
    run<2, 2, 0.5f>();
    run<2, 2, 4.5f>();
    run<2, 3, 0.5f>();
    run<2, 4, 0.5f>();
    run<2, 5, 0.5f>();
    run<3, 3, 0.5f>();
    run<3, 3, 4.5f>();
    run<3, 3, 9.5f>();
    run<3, 4, 0.5f>();
    run<3, 4, 4.5f>();
    run<4, 4, 0.5f>(300000);
    run<4, 4, 3.5f>(300000);
    run<4, 5, 0.5f>(200000);
    run<5, 5, 0.5f>(200000);
    run<5, 5, 7.5f>(200000);
    run<5, 5, 24.5f>(100000);
    printf("\nSUMMARY: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
