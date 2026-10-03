// Usage: g++ -std=c++20 -O3 -march=native -fopenmp -DRM=6 -DRN=6 wall_stats.cpp -o wall_stats && ./wall_stats
//
// Counts the states of the "region + wall" subgame on an MxN board: the last two rows hold a
// fixed, unconditionally alive BLACK wall (row M-2 full, row M-1 full except the two corners,
// which are its eyes), and only the (M-2)xN region above it varies. Like ko_stats.cpp:
//   - legal boards (every chain has a liberty, with the wall stones in place),
//   - histogram H[X][Y]: boards with X ko points for black to move and Y for white to move,
//   - (board, player, koP) states = 2 * boards + ko states,
//   - all of it also modulo symmetry. Only the left-right mirror survives the wall
//     (boards that happen to look symmetric in another way are not merged).
// Ko points are by shape, with the wall stones counted as ordinary black stones (see
// ko_stats.cpp for the rule); they always lie in the region.
// With a white wall the numbers are the same with the two colours exchanged.
//
// Check: -DRM=5 -DRN=5 must give 9174461 legal boards and 18879916 states (the table sizes
// wall_validate.cpp reports for the 3x5 region on 5x5).
#include <cstdio>
#include <cstdint>
#include <vector>
#include <array>
#include <chrono>

#ifndef RM
#define RM 6
#endif
#ifndef RN
#define RN 6
#endif

constexpr int M = RM, N = RN, C = M * N, RC = (M - 2) * N;
static_assert(M >= 3 && C <= 64 && RC <= 30, "wall_stats: board must fit 64 bits, region 30");
using B64 = uint64_t;
using u64 = unsigned long long;
using Reg = uint32_t; // region mask

constexpr B64 FULL = C == 64 ? ~0ULL : ((1ULL << C) - 1);
constexpr B64 colMask(int col) {
    B64 m = 0;
    for (int r = 0; r < M; r++) m |= 1ULL << (r * N + col);
    return m;
}
constexpr B64 NOT_LEFT  = FULL & ~colMask(0);
constexpr B64 NOT_RIGHT = FULL & ~colMask(N - 1);
constexpr B64 REGION    = (1ULL << RC) - 1;
constexpr B64 ROWBITS   = (1ULL << N) - 1;
constexpr B64 WALL      = (ROWBITS << ((M - 2) * N)) | ((ROWBITS & ~1ULL & ~(1ULL << (N - 1))) << ((M - 1) * N));
constexpr B64 EYES      = FULL & ~REGION & ~WALL;

static inline B64 nbr(B64 s) { return ((s << N) | (s >> N) | ((s & NOT_RIGHT) << 1) | ((s & NOT_LEFT) >> 1)) & FULL; }
static inline B64 withLiberty(B64 stones, B64 libs) {
    B64 a = stones & nbr(libs), prev = 0;
    while (a != prev) { prev = a; a |= stones & nbr(a); }
    return a;
}
// Shape ko points for the player to move; o = the opponent's (capturer's) stones.
static inline B64 koMask(B64 o, B64 empty) {
    B64 res = 0;
    for (B64 cand = empty & REGION; cand; cand &= cand - 1) {
        B64 kb = cand & -cand, nk = nbr(kb);
        if ((nk & ~o) != 0) continue;
        B64 dead = nk & ~withLiberty(o, empty & ~kb);
        if (dead == 0 || (dead & (dead - 1)) != 0) continue;
        if ((nbr(dead) & o) != 0) continue;
        res |= kb;
    }
    return res;
}

// Left-right mirror of a region mask, by byte tables.
static std::array<std::array<Reg, 256>, 4> flipTbl;
static Reg fixedCells = 0;
static void makeFlip() {
    for (int byte = 0; byte < 4; byte++)
        for (int v = 0; v < 256; v++) {
            Reg out = 0;
            for (int bit = 0; bit < 8; bit++) {
                int c = byte * 8 + bit;
                if ((v >> bit & 1) && c < RC) out |= 1u << ((c / N) * N + (N - 1 - c % N));
            }
            flipTbl[byte][v] = out;
        }
    for (int c = 0; c < RC; c++)
        if (c % N == N - 1 - c % N) fixedCells |= 1u << c;
}
static inline Reg flip(Reg s) {
    return flipTbl[0][s & 255] | flipTbl[1][(s >> 8) & 255] | flipTbl[2][(s >> 16) & 255] | flipTbl[3][s >> 24];
}

int main() {
    printf("wall_stats %dx%d: %dx%d region (3^%d contents) above a black wall, mirror symmetry only\n", M, N, M - 2, N,
           RC);
    auto t0 = std::chrono::steady_clock::now();
    makeFlip();
    constexpr int W = RC + 1;
    std::vector<u64> H(W * W, 0), HU(W * W, 0);
    u64 legal = 0, koB = 0, koW = 0, uBoards = 0, uKoB = 0, uKoW = 0;
    const long long nb = 1LL << RC;

#pragma omp parallel
    {
        std::vector<u64> h(W * W, 0), hu(W * W, 0);
        u64 lg = 0, kb = 0, kw = 0, ub = 0, ukb = 0, ukw = 0;
#pragma omp for schedule(dynamic, 64)
        for (long long bl = 0; bl < nb; bl++) {
            Reg b = (Reg)bl, fb = flip(b);
            if (fb < b) continue;       // not canonical
            bool bSym = fb == b;
            Reg comp  = (Reg)REGION & ~b;
            B64 black = (B64)b | WALL;
            Reg w     = comp;
            while (true) {
                bool sym = false, canon = true;
                if (bSym) {
                    Reg fw = flip(w);
                    if (fw < w) canon = false;
                    else sym = fw == w;
                }
                if (canon) {
                    B64 e = FULL & ~(black | w);
                    if (withLiberty(black, e) == black && withLiberty(w, e) == (B64)w) {
                        B64 kmB = koMask(w, e);     // black to move: white just captured
                        B64 kmW = koMask(black, e); // white to move: black just captured
                        int x = __builtin_popcountll(kmB), y = __builtin_popcountll(kmW);
                        u64 orbit = sym ? 1 : 2;
                        lg += orbit, kb += orbit * x, kw += orbit * y;
                        h[x * W + y] += orbit;
                        ub++;
                        hu[x * W + y]++;
                        // Ko points up to the board's own mirror symmetry (Burnside).
                        if (sym) {
                            ukb += (x + __builtin_popcountll(kmB & fixedCells)) / 2;
                            ukw += (y + __builtin_popcountll(kmW & fixedCells)) / 2;
                        } else ukb += x, ukw += y;
                    }
                }
                if (w == 0) break;
                w = (w - 1) & comp;
            }
        }
#pragma omp critical
        {
            legal += lg, koB += kb, koW += kw, uBoards += ub, uKoB += ukb, uKoW += ukw;
            for (int i = 0; i < W * W; i++) H[i] += h[i], HU[i] += hu[i];
        }
    }

    int maxX = 0, maxY = 0;
    for (int x = 0; x < W; x++)
        for (int y = 0; y < W; y++)
            if (H[x * W + y]) { if (x > maxX) maxX = x; if (y > maxY) maxY = y; }
    printf("time %.1fs\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());

    auto report = [&](const char *title, const std::vector<u64> &hist, u64 boards, u64 kB, u64 kW) {
        printf("\n==== %s ====\n", title);
        printf("legal boards: %llu\n\n", boards);
        printf("H[X][Y] (rows X = ko points for black to move, cols Y = for white to move):\n%6s", "X\\Y");
        for (int y = 0; y <= maxY; y++) printf(" %15d", y);
        printf("\n");
        for (int x = 0; x <= maxX; x++) {
            printf("%6d", x);
            for (int y = 0; y <= maxY; y++) printf(" %15llu", hist[x * W + y]);
            printf("\n");
        }
        printf("\nko states, black to move: %llu\n", kB);
        printf("ko states, white to move: %llu\n", kW);
        printf("(board, player, koP) states: 2 * %llu + %llu + %llu = %llu\n", boards, kB, kW, 2 * boards + kB + kW);
    };
    report("all region contents", H, legal, koB, koW);
    report("modulo the left-right mirror", HU, uBoards, uKoB, uKoW);

    // What a DenseRetro-style solve would need.
    u64 states = 2 * uBoards + uKoB + uKoW;
    double slots = 0.5 * 1.0; // raw slots = (3^RC + mirror-symmetric contents) / 2 ~ 3^RC / 2
    for (int i = 0; i < RC; i++) slots *= 3;
    printf("\ndense solver estimate: values %.1f GB at 5 bits/state, board bitmap ~%.1f GB, ko tiers ~%.1f GB\n",
           states * 5 / 8e9, slots / 8e9 * 1.125, uBoards / 8e9 * 1.2);
}
