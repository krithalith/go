// Opening results straight from a dense dump (test_ref_retro_dense_run -d), without the index:
// W / D / L for black's first moves, and for every first move (up to symmetry) white's replies.
//   g++ -std=c++20 -O3 -march=native -fopenmp dense_peek.cpp -o dense_peek
//   ./dense_peek markov-5x5-komi0.5-benson0-densesym1-wdl2.bin [-1]
//   -1   first moves only
// Standalone: board size and komi come from the dump header. Memory is a few MB; the time goes
// into counting the boards in front of the asked ones (every legal canonical board whose black
// mask is smaller), so it grows with how far into the order the opening is (5x5 centre: about
// 5e8 boards). Threads: OMP_NUM_THREADS.
//
// The state order is DenseRetro's (ref_retro_dense.hpp, "densesym1"): canonical black masks
// ascending (canonical = smallest image under the board's symmetries); within a mask the white
// masks in increasing order that are smallest under the symmetries fixing the black mask, and
// legal; board k without a ko is states 2k (black to move) and 2k + 1 (white to move). The
// openings here have no ko. Values: 2 bits per state, 0 draw, 1 mover wins, 2 mover loses.
// A pass is not listed: in the first two moves the passer is behind, so it ends the game.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <immintrin.h>
#include <map>
#include <vector>

typedef uint32_t u32;
typedef uint64_t u64;

static int M, N, C, NSYM;
static u32 FULL, NOT_LEFT, NOT_RIGHT;
static u32 symTbl[8][4][256];
static int img[8][32];

static u32 apply(int g, u32 s) {
    return symTbl[g][0][s & 255] | symTbl[g][1][s >> 8 & 255] | symTbl[g][2][s >> 16 & 255] | symTbl[g][3][s >> 24];
}
static void makeSyms() { // g = (flipRows, flipCols, transpose), as DenseRetro
    NSYM = M == N ? 8 : 4;
    for (int g = 0; g < NSYM; g++) {
        for (int c = 0; c < C; c++) {
            int r = c / N, q = c % N;
            if (g & 1) r = M - 1 - r;
            if (g & 2) q = N - 1 - q;
            if (g & 4) std::swap(r, q);
            img[g][c] = r * N + q;
        }
        for (int byte = 0; byte < 4; byte++)
            for (int v = 0; v < 256; v++) {
                u32 out = 0;
                for (int bit = 0; bit < 8; bit++)
                    if ((v >> bit & 1) && byte * 8 + bit < C) out |= 1u << img[g][byte * 8 + bit];
                symTbl[g][byte][v] = out;
            }
    }
}
static u32 nbr(u32 s) { return ((s << N) | (s >> N) | ((s & NOT_RIGHT) << 1) | ((s & NOT_LEFT) >> 1)) & FULL; }
static u32 withLiberty(u32 stones, u32 empty) { // the stones whose chain touches an empty point
    u32 a = stones & nbr(empty), prev = 0;
    while (a != prev) prev = a, a |= stones & nbr(a);
    return a;
}
static bool legal(u32 b, u32 w) {
    u32 e = FULL & ~(b | w);
    return withLiberty(b, e) == b && withLiberty(w, e) == w;
}
static bool canonMask(u32 b) {
    for (int g = 1; g < NSYM; g++)
        if (apply(g, b) < b) return false;
    return true;
}
// Legal canonical boards with black mask b and white slot below `upto` (slot = pext(w, ~b)).
static u64 countBoards(u32 b, u64 upto) {
    int gs[8], ng = 0;
    for (int g = 1; g < NSYM; g++)
        if (apply(g, b) == b) gs[ng++] = g;
    const u32 comp = FULL & ~b;
    u64 n = 0;
    for (u64 i = 0; i < upto; i++) {
        u32 w   = _pdep_u32((u32)i, comp);
        bool ok = true;
        for (int k = 0; k < ng && ok; k++) ok = apply(gs[k], w) >= w;
        n += ok && legal(b, w);
    }
    return n;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s DUMP [-1]\n", argv[0]); return 2; }
    const bool firstOnly = argc > 2 && !strcmp(argv[2], "-1");
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    struct {
        char magic[8];
        u32 m, n;
        float komi;
        u32 benson;
        u64 nBoards, nStates, nKo, pad[2];
    } h;
    if (fread(&h, sizeof h, 1, f) != 1 || memcmp(h.magic, "DENSEV1", 8) || h.m * h.n > 30 || h.benson) {
        fprintf(stderr, "%s: not a dense dump (DENSEV1, benson 0, at most 30 points)\n", argv[1]);
        return 1;
    }
    M = h.m, N = h.n, C = M * N;
    FULL = C == 32 ? ~0u : (1u << C) - 1;
    u32 colL = 0, colR = 0;
    for (int r = 0; r < M; r++) colL |= 1u << (r * N), colR |= 1u << (r * N + N - 1);
    NOT_LEFT = FULL & ~colL, NOT_RIGHT = FULL & ~colR;
    makeSyms();
    fseek(f, 0, SEEK_END);
    if ((u64)ftell(f) != 64 + (h.nStates + 3) / 4) { fprintf(stderr, "%s: size does not match the header\n", argv[1]); return 1; }
    printf("%s: %dx%d komi %.1f, %llu boards, %llu states\n", argv[1], M, N, h.komi, (unsigned long long)h.nBoards,
           (unsigned long long)h.nStates);

    // The asked positions: (b, w, player), canonicalized as DenseRetro does (smallest (g(b), g(w))).
    struct Q { u32 b, w; int player; };
    auto canon = [](Q q) {
        Q best = q;
        for (int g = 1; g < NSYM; g++) {
            u32 gb = apply(g, q.b), gw = apply(g, q.w);
            if (gb < best.b || (gb == best.b && gw < best.w)) best = {gb, gw, q.player};
        }
        return best;
    };
    std::vector<int> firsts; // first moves, one per symmetry class
    for (int c = 0; c < C; c++)
        if (canon({1u << c, 0, 2}).b == 1u << c) firsts.push_back(c);
    std::vector<Q> asked;
    for (int c = 0; c < C; c++) asked.push_back(canon({1u << c, 0, 2}));
    if (!firstOnly)
        for (int c : firsts)
            for (int d = 0; d < C; d++)
                if (d != c) asked.push_back(canon({1u << c, 1u << d, 1}));

    // Boards in front of each asked black mask: every canonical mask below it, whole.
    u32 top = 0;
    for (const Q &q : asked) top = std::max(top, q.b);
    std::vector<u32> masks;
    for (u32 b = 0; b < top; b++)
        if (canonMask(b)) masks.push_back(b);
    std::vector<u64> cnt(masks.size());
    printf("counting the boards of %zu black masks in front ...\n", masks.size());
    fflush(stdout);
#pragma omp parallel for schedule(dynamic, 1)
    for (long long i = 0; i < (long long)masks.size(); i++) cnt[i] = countBoards(masks[i], 1ULL << (C - __builtin_popcount(masks[i])));
    std::map<u32, u64> start; // canonical black mask -> its first board index
    u64 run = 0;
    for (size_t i = 0; i < masks.size(); i++) start[masks[i]] = run, run += cnt[i];
    start[top] = run;

    auto value = [&](Q q) { // 0 draw, 1 mover wins, 2 mover loses
        q = canon(q);
        u64 bi = start.at(q.b) + countBoards(q.b, _pext_u32(q.w, FULL & ~q.b));
        u64 si = 2 * bi + (q.player - 1);
        unsigned char byte;
        if (fseek(f, 64 + (long)(si / 4), SEEK_SET) || fread(&byte, 1, 1, f) != 1) { fprintf(stderr, "read failed\n"); exit(1); }
        return byte >> (2 * (si % 4)) & 3;
    };
    auto blackSees = [](int v, int mover) { // the result for black, as W / D / L
        if (v == 0) return 'D';
        return (v == 1) == (mover == 1) ? 'W' : 'L';
    };
    auto grid = [&](auto cellText) {
        for (int r = 0; r < M; r++) {
            printf("   ");
            for (int c = 0; c < N; c++) printf(" %c", cellText(r * N + c));
            printf("\n");
        }
    };
    printf("empty board, black to move: %c (for black)\n\n", blackSees(value({0, 0, 1}), 1));
    printf("black's first move (result for black):\n");
    grid([&](int c) { return blackSees(value({1u << c, 0, 2}), 2); });
    if (!firstOnly)
        for (int c : firsts) {
            printf("\nafter black %d,%d: white's replies (result for black; X = black's stone)\n", c / N, c % N);
            grid([&](int d) { return d == c ? 'X' : blackSees(value({1u << c, 1u << d, 1}), 1); });
        }
    fclose(f);
    return 0;
}
