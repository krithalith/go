#include "benson_mask.hpp"
#include "benson_fast.hpp"
#include <chrono>
#include <cstdio>
#include <vector>

// ---------------------------------------------------------------------------
// BensonMask (benson_mask.hpp) against bensonRegionFast (benson_fast.hpp).
//  1. area(S) equals the reference for every stone set S (all of them on small
//     boards, a random sample on 5x5 and 5x6).
//  2. Removing a chain that is not alive never changes the area (what the
//     forward search relies on to keep the area of the side that did not move).
//  3. Time per call, reference vs area(), on a 5x6 sample.
// ---------------------------------------------------------------------------

static int g_pass = 0, g_fail = 0;
static void check(const char *what, bool ok) {
    printf("  CHECK %-90s [%s]\n", what, ok ? "PASS" : "FAIL");
    if (ok) g_pass++; else g_fail++;
}

// The reference: bensonRegionFast on a board holding just these stones.
template <int M, int N>
static u32 reference(u32 S) {
    Board<M, N> bd{};
    for (int i = 0; i < M * N; i++) bd[i / N][i % N] = (S >> i) & 1;
    Board<M, N> r = bensonRegionFast(bd);
    u32 out = 0;
    for (int i = 0; i < M * N; i++)
        if (r[i / N][i % N]) out |= 1u << i;
    return out;
}

template <int M, int N>
static void run(u64 samples) {
    using BM = BensonMask<M, N>;
    constexpr int C = M * N;
    u64 sets = 0, bad = 0, nonEmpty = 0, removals = 0, removalBad = 0;
    auto one = [&](u32 S) {
        sets++;
        u32 A = BM::area(S);
        bad += A != reference<M, N>(S);
        nonEmpty += A != 0;
        for (u32 rest = S & ~A; rest;) { // every chain that is not alive
            u32 ch = BM::fill(S, rest & -rest);
            rest &= ~ch;
            removals++;
            removalBad += BM::area(S & ~ch) != A;
        }
    };
    if (!samples) {
        for (u64 S = 0; S < (1ULL << C); S++) one((u32)S);
    } else {
        u64 seed = 5;
        for (u64 k = 0; k < samples; k++) { // densities 0.3 .. 0.7: plenty of living shapes
            u32 S = 0;
            u64 p = 30 + mix64(seed++) % 41;
            for (int i = 0; i < C; i++)
                if (mix64(seed++) % 100 < p) S |= 1u << i;
            one(S);
        }
    }
    char what[220];
    snprintf(what, sizeof what, "%dx%d area() vs reference: %s%llu stone sets (%llu with an area), %llu differ", M, N,
             samples ? "sample of " : "all ", sets, nonEmpty, bad);
    check(what, bad == 0);
    snprintf(what, sizeof what, "%dx%d removing a chain that is not alive: %llu removals, %llu change the area", M, N,
             removals, removalBad);
    check(what, removalBad == 0);
}

template <int M, int N>
static void perf(u64 samples) {
    using BM = BensonMask<M, N>;
    constexpr int C = M * N;
    std::vector<u32> sets;
    u64 seed = 77;
    while (sets.size() < samples) {
        u32 S = 0;
        u64 p = 20 + mix64(seed++) % 41; // densities 0.2 .. 0.6
        for (int i = 0; i < C; i++)
            if (mix64(seed++) % 100 < p) S |= 1u << i;
        sets.push_back(S);
    }
    volatile u32 sink = 0;
    auto time = [&](const char *name, auto &&f) {
        auto t0 = std::chrono::steady_clock::now();
        u32 acc = 0;
        for (u32 S : sets) acc ^= f(S);
        double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / sets.size();
        sink = sink ^ acc;
        printf("    %-46s %8.1f ns per call\n", name, ns);
    };
    printf("%dx%d timing, %zu random stone sets:\n", M, N, sets.size());
    time("reference bensonRegionFast (Board)", [](u32 S) { return reference<M, N>(S); });
    time("BensonMask::area (bitmask)", [](u32 S) { return BM::area(S); });
}

int main() {
    printf("BensonMask vs bensonRegionFast\n");
    run<3, 3>(0);
    run<3, 4>(0);
    run<4, 4>(0);
    run<4, 5>(0);
    run<5, 5>(300000);
    run<5, 6>(300000);
    perf<5, 6>(2000000);
    printf("\nSUMMARY: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
