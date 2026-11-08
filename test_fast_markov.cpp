#include "ref_game_markov.hpp"
#include "fast_markov.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <tuple>
#include <vector>

// ---------------------------------------------------------------------------
// FastMarkov against RefGameMarkov, with the same S and C: the plain game (S = C = 0) and the
// painted game, for several layouts (a wall row; a wall row with the contract stone c in it,
// immortal black; a wall column; scattered points; c alone; none). On every domain state (all of
// them on small boards, a random sample on larger ones): Fast's legal() and koPoints() against
// the definitions, every move (pass and every point) against Ref's play(), and the overlay
// against Ref's impose() (on any board, any player, ko or none).
//   g++ -std=c++20 -O3 -march=native -fopenmp test_fast_markov.cpp -o tfm && ./tfm
// ---------------------------------------------------------------------------

static int g_pass = 0, g_fail = 0;
static void check(const char *what, bool ok) {
    printf("  CHECK %-90s [%s]\n", what, ok ? "PASS" : "FAIL");
    if (ok) g_pass++; else g_fail++;
}

// Masks of the layouts (bit m*N + n).
template <int M, int N>
struct Masks {
    static constexpr u64 bit(int m, int n) { return 1ULL << (m * N + n); }
    static constexpr u64 row(int m) {
        u64 r = 0;
        for (int n = 0; n < N; n++) r |= bit(m, n);
        return r;
    }
    static constexpr u64 col(int n) {
        u64 c = 0;
        for (int m = 0; m < M; m++) c |= bit(m, n);
        return c;
    }
};
template <int M, int N>
static Board<M, N> boardOf(u64 mask) {
    Board<M, N> b{};
    for (int i = 0; i < M * N; i++)
        if (mask >> i & 1) b[i / N][i % N] = 1;
    return b;
}

// Every board (code in base 3) or a random sample of `samples` boards: f(board).
template <int M, int N, class F>
static void boards(u64 samples, u64 seed, F &&f) {
    constexpr int C = M * N;
    if (!samples) {
        u64 total = 1;
        for (int i = 0; i < C; i++) total *= 3;
        for (u64 code = 0; code < total; code++) {
            Board<M, N> b{};
            u64 x = code;
            for (int i = 0; i < C; i++) b[i / N][i % N] = (u8)(x % 3), x /= 3;
            f(b);
        }
    } else
        for (u64 k = 0; k < samples; k++) {
            Board<M, N> b{};
            for (int i = 0; i < C; i++) b[i / N][i % N] = (u8)(mix64(seed++) % 3);
            f(b);
        }
}

// FastMarkov<S, C> against RefGameMarkov with the same S and C.
template <int M, int N, float K, u64 S, u64 Cm>
static void fastVsRef(const char *layout, u64 samples) {
    using P   = RefGameMarkov<M, N, K>;
    using F   = FastMarkov<M, N, K, S, Cm>;
    using St  = typename F::St;
    using Key = RawKey<M, N>;
    constexpr int C = M * N;
    auto t0 = std::chrono::steady_clock::now();
    const Board<M, N> SB = boardOf<M, N>(S), CB = boardOf<M, N>(Cm);
    u64 states = 0, moves = 0, domainBad = 0, moveBad = 0, overlays = 0, overlayBad = 0;
    boards<M, N>(samples, 12345 + S + 7 * Cm, [&](Board<M, N> b) {
        // The overlay, on any board (before S is put on it): every player, no ko or each shape ko.
        for (int p = 1; p <= 2; p++) {
            P g0 = P::fromRaw(RawState<M, N>{b, NO_KO, p}, SB, CB);
            std::vector<int2> kos{NO_KO};
            for (int k = 0; k < C; k++)
                if (g0.shapeKo(p, {k / N, k % N})) kos.push_back({k / N, k % N});
            for (int2 ko : kos) {
                P g = P::fromRaw(RawState<M, N>{b, ko, p}, SB, CB);
                g.impose();
                const St t = F::overlay(F::fromRaw(RawState<M, N>{b, ko, p}));
                overlays++;
                if (Key::pack(F::toRaw(t)) != Key::pack(g.raw()) && overlayBad++ < 3)
                    printf("  .. %s: overlay differs (ref below)\n", layout), g.printCur();
            }
        }
        // The domain: S white, C black, every chain not immortal has a liberty.
        for (int i = 0; i < C; i++) {
            if (S >> i & 1) b[i / N][i % N] = 2;
            if (Cm >> i & 1) b[i / N][i % N] = 1;
        }
        P def = P::fromRaw(RawState<M, N>{b, NO_KO, 1}, SB, CB);
        bool legal = true;
        for (int m = 0; m < M && legal; m++)
            for (int n = 0; n < N && legal; n++)
                if (b[m][n]) {
                    auto ch = def.chainOf({m, n});
                    legal = def.liberties(ch) > 0 || def.immortal(ch);
                }
        const St s0 = F::fromRaw(RawState<M, N>{b, NO_KO, 1});
        domainBad += legal != F::legal(s0.b, s0.w);
        if (!legal) return;
        for (int p = 1; p <= 2; p++) {
            u64 km = 0;
            def.player = p;
            for (int k = 0; k < C; k++)
                if (def.shapeKo(p, {k / N, k % N})) km |= 1ULL << k;
            St sp = s0;
            sp.player = p;
            domainBad += km != F::koPoints(sp);
            std::vector<int> kos{-1};
            for (u64 t = km; t; t &= t - 1) kos.push_back(__builtin_ctzll(t));
            for (int ko : kos) {
                St s = sp;
                s.ko = ko;
                states++;
                std::vector<std::tuple<int, int, u64>> fast, ref; // (move, result, child key or 0)
                F::moves(s, [&](int mv, PlayResult r, const St &c) {
                    fast.push_back({mv, (int)r, r == OTHER ? Key::pack(F::toRaw(c)) : 0});
                    return true;
                });
                for (int mv = -1; mv < C; mv++) {
                    P g = P::fromRaw(F::toRaw(s), SB, CB);
                    const PlayResult r = g.play(mv < 0 ? PASS : int2{mv / N, mv % N});
                    if (g.player == p) continue; // illegal
                    ref.push_back({mv, (int)r, r == OTHER ? Key::pack(g.raw()) : 0});
                }
                moves += ref.size();
                std::sort(fast.begin(), fast.end());
                std::sort(ref.begin(), ref.end());
                if (fast != ref && moveBad++ < 3) {
                    printf("  .. %s: moves differ (fast %zu, ref %zu) from:\n", layout, fast.size(), ref.size());
                    P::fromRaw(F::toRaw(s), SB, CB).printCur();
                }
            }
        }
    });
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    char what[240];
    snprintf(what, sizeof what, "%dx%d %-12s %s%llu states, %llu moves, %llu overlays: %llu/%llu/%llu bad [%.1fs]", M, N, layout,
             samples ? "sample: " : "all: ", states, moves, overlays, domainBad, moveBad, overlayBad, secs);
    check(what, domainBad == 0 && moveBad == 0 && overlayBad == 0);
}

// The layouts of one board.
template <int M, int N, float K>
static void layouts(u64 samples) {
    using L = Masks<M, N>;
    constexpr u64 wall = L::row(M - 1), c1 = L::bit(M - 1, 1), col = L::col(N - 1);
    constexpr u64 scat = L::bit(0, 0) | L::bit(M - 1, N - 1), mid = L::bit(M / 2, N / 2);
    fastVsRef<M, N, K, wall, 0>("wall row", samples);
    fastVsRef<M, N, K, wall & ~c1, c1>("wall row + c", samples);
    fastVsRef<M, N, K, col, 0>("wall column", samples);
    fastVsRef<M, N, K, scat, mid>("scattered", samples);
    fastVsRef<M, N, K, 0, mid>("c alone", samples);
    fastVsRef<M, N, K, 0, 0>("none", samples);
}

// The plain game only (boards too small or too narrow for the layouts, and more komis).
template <int M, int N, float K>
static void plain(u64 samples) {
    fastVsRef<M, N, K, 0, 0>("plain", samples);
}

int main() {
    printf("FastMarkov vs RefGameMarkov (plain and painted)\n");
    plain<1, 2, 0.5f>(0);
    plain<1, 5, 1.5f>(0);
    plain<1, 6, 0.5f>(0);
    plain<2, 2, 0.5f>(0);
    plain<2, 2, 4.5f>(0);
    plain<2, 5, 0.5f>(0);
    plain<3, 3, 9.5f>(0);
    plain<3, 4, 4.5f>(0);
    plain<4, 4, 3.5f>(300000);
    plain<5, 5, 7.5f>(200000);
    plain<5, 5, 24.5f>(100000);
    layouts<2, 3, 0.5f>(0);
    layouts<3, 3, 0.5f>(0);
    layouts<3, 3, 2.5f>(0);
    layouts<2, 4, 0.5f>(0);
    layouts<3, 4, 0.5f>(0);
    layouts<4, 4, 1.5f>(100000);
    layouts<4, 5, 0.5f>(100000);
    layouts<5, 5, 3.5f>(50000);
    printf("\nSUMMARY: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
