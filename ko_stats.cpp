// Usage: g++ -std=c++20 -O3 -march=native -fopenmp -DRM=4 -DRN=4 ko_stats.cpp -o ko_stats && ./ko_stats
//
// Enumerates all 3^(M*N) MxN boards and tallies:
//   - legal boards (every chain has a liberty),
//   - a 2D histogram H[X][Y] of legal boards with X possible ko points for black to move and Y
//     for white to move,
//   - the number of (board, player, koP) states: per board, 2 players without a ko plus X + Y.
//
// Ko point k for the player T to move (O = the opponent, who just captured), by shape alone
// (the same rule as RefGame's ko detection and RefUnGame::koPointOk without Benson):
//   - k is empty and every neighbour of k is an O stone;
//   - some neighbour y of k is a lone O stone (no O neighbours) whose only liberty is k
//     (y is the capturing stone; it captured the single T stone on k);
//   - the previous board (y empty, T on k) is legal: every other O chain next to k has a
//     liberty besides k. (The T stone on k had liberty y; everything else is unchanged.)
//     In particular y is the ONLY neighbour of k whose chain has no liberty besides k.
// Standalone: no project headers. No Benson (pure shape).
#include <cstdio>
#include <cstdint>
#include <vector>
#include <chrono>

#ifndef RM
#define RM 3
#endif
#ifndef RN
#define RN 3
#endif

constexpr int M = RM, N = RN, C = M * N;
static_assert(C <= 32, "board masks are 32-bit");
using Mask = uint32_t;
using u64  = unsigned long long;

constexpr Mask FULL = C == 32 ? ~0u : ((1u << C) - 1);
constexpr Mask colMask(int col) {
    Mask m = 0;
    for (int r = 0; r < M; r++) m |= 1u << (r * N + col);
    return m;
}
constexpr Mask NOT_LEFT  = FULL & ~colMask(0);     // cells that have a left neighbour
constexpr Mask NOT_RIGHT = FULL & ~colMask(N - 1); // cells that have a right neighbour

// All cells orthogonally adjacent to some cell of s.
static inline Mask nbr(Mask s) {
    return ((s << N) | (s >> N) | ((s & NOT_RIGHT) << 1) | ((s & NOT_LEFT) >> 1)) & FULL;
}

// Stones of `stones` whose chain touches `libs`.
static inline Mask withLiberty(Mask stones, Mask libs) {
    Mask a = stones & nbr(libs), prev = 0;
    while (a != prev) { prev = a; a |= stones & nbr(a); }
    return a;
}

// Number of ko points for the player to move, whose opponent (the capturer) has stones `o`.
static inline int koPoints(Mask o, Mask empty) {
    int cnt = 0;
    // Candidate k: empty with all neighbours opponent stones.
    for (Mask cand = empty; cand; cand &= cand - 1) {
        int k    = __builtin_ctz(cand);
        Mask kb  = 1u << k, nk = nbr(kb);
        if ((nk & ~o) != 0) continue;
        // Neighbours whose chain has no liberty besides k. The capturer y must be one of them (its
        // only liberty is k); every other one would have had no liberty at all in the previous
        // board (T on k), so y must be the only one. And y must be a lone stone.
        Mask dead = nk & ~withLiberty(o, empty & ~kb);
        if (dead == 0 || (dead & (dead - 1)) != 0) continue;
        if ((nbr(dead) & o) != 0) continue;
        cnt++;
    }
    return cnt;
}

int main() {
    printf("ko_stats %dx%d (%d cells, 3^%d boards)\n", M, N, C, C);
    auto t0 = std::chrono::steady_clock::now();

    std::vector<u64> H((C + 1) * (C + 1), 0);
    u64 legal = 0;

#pragma omp parallel
    {
        std::vector<u64> h((C + 1) * (C + 1), 0);
        u64 lg = 0;
#pragma omp for schedule(dynamic, 64)
        for (long long bl = 0; bl <= (long long)FULL; bl++) {
            Mask b = (Mask)bl, comp = FULL & ~b;
            // All white subsets of the complement (including empty).
            Mask w = comp;
            while (true) {
                Mask e = FULL & ~(b | w);
                if (withLiberty(b, e) == b && withLiberty(w, e) == w) {
                    lg++;
                    int x = koPoints(w, e); // black to move: white just captured
                    int y = koPoints(b, e); // white to move: black just captured
                    h[x * (C + 1) + y]++;
                }
                if (w == 0) break;
                w = (w - 1) & comp;
            }
        }
#pragma omp critical
        {
            legal += lg;
            for (size_t i = 0; i < h.size(); i++) H[i] += h[i];
        }
    }

    // Range actually used.
    int maxX = 0, maxY = 0;
    for (int x = 0; x <= C; x++)
        for (int y = 0; y <= C; y++)
            if (H[x * (C + 1) + y]) { if (x > maxX) maxX = x; if (y > maxY) maxY = y; }

    std::vector<u64> hx(maxX + 1, 0), hy(maxY + 1, 0);
    u64 koB = 0, koW = 0;
    for (int x = 0; x <= maxX; x++)
        for (int y = 0; y <= maxY; y++) {
            u64 v = H[x * (C + 1) + y];
            hx[x] += v;
            hy[y] += v;
            koB += v * x;
            koW += v * y;
        }

    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printf("time %.1fs\n\n", secs);
    printf("legal boards: %llu\n\n", legal);

    printf("H[X][Y] (rows X = ko points for black to move, cols Y = for white to move):\n");
    printf("%6s", "X\\Y");
    for (int y = 0; y <= maxY; y++) printf(" %14d", y);
    printf("\n");
    for (int x = 0; x <= maxX; x++) {
        printf("%6d", x);
        for (int y = 0; y <= maxY; y++) printf(" %14llu", H[x * (C + 1) + y]);
        printf("\n");
    }

    printf("\nH[X] (summed over Y):");
    for (int x = 0; x <= maxX; x++) printf(" %llu", hx[x]);
    printf("\nH[Y] (summed over X):");
    for (int y = 0; y <= maxY; y++) printf(" %llu", hy[y]);
    bool sym = hx == hy;
    for (int x = 0; x <= maxX && sym; x++)
        for (int y = 0; y <= maxY; y++)
            if (H[x * (C + 1) + y] != H[y * (C + 1) + x]) sym = false;
    printf("\n2D histogram symmetric (colour swap): %s\n\n", sym ? "yes" : "NO");

    printf("ko states, black to move: %llu\n", koB);
    printf("ko states, white to move: %llu\n", koW);
    printf("(board, player, koP) states: 2 * %llu + %llu + %llu = %llu\n", legal, koB, koW, 2 * legal + koB + koW);

    return 0;
}