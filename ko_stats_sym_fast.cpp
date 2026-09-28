// Usage: g++ -std=c++20 -O3 -march=native -fopenmp -DRM=4 -DRN=4 ko_stats.cpp -o ko_stats && ./ko_stats
//
// Enumerates all 3^(M*N) MxN boards and tallies:
//   - legal boards (every chain has a liberty),
//   - a 2D histogram H[X][Y] of legal boards with X possible ko points for black to move and Y
//     for white to move,
//   - the number of (board, player, koP) states: per board, 2 players without a ko plus X + Y,
//   - all of the above modulo the board symmetries (see SYMMETRY below).
//
// Ko point k for the player T to move (O = the opponent, who just captured), by shape alone
// (the same rule as RefGame's ko detection and RefUnGame::koPointOk without Benson):
//   - k is empty and every neighbour of k is an O stone;
//   - some neighbour y of k is a lone O stone (no O neighbours) whose only liberty is k
//     (y is the capturing stone; it captured the single T stone on k);
//   - the previous board (y empty, T on k) is legal: every other O chain next to k has a
//     liberty besides k. (The T stone on k had liberty y; everything else is unchanged.)
//     In particular y is the ONLY neighbour of k whose chain has no liberty besides k.
//
// SYMMETRY. The group G: flip rows, flip columns, and (square boards only) transpose; |G| = 4
// on rectangles, 8 on squares. No colour swap (komi is asymmetric).
// Only canonical boards are visited: (b, w) is canonical iff (b, w) <= (g(b), g(w)) for every
// g, comparing the black mask first. So
//   - a black mask b with g(b) < b for some g is skipped outright (~7/8 of them on squares),
//     before any legality check;
//   - for the (rare) g with g(b) == b, the white mask also needs w <= g(w).
// A canonical board stands for its orbit of |G| / |Stab(b, w)| boards, which gives the plain
// counts. Ko: the ko-point set is mapped onto itself by the board's stabilizer, and unique
// (board, player, koP) states on this board are the ko points up to Stab(b, w), counted with
// Burnside over the stabilizer: (1/|Stab|) * sum over g in Stab of #(ko points g leaves in place).
// Total work ~ 1/|G| of the full enumeration.
//
// Standalone: no project headers. No Benson (pure shape).
#include <cstdio>
#include <cstdint>
#include <vector>
#include <array>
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

// Ko points for the player to move, whose opponent (the capturer) has stones `o`.
static inline Mask koMask(Mask o, Mask empty) {
    Mask res = 0;
    // Candidate k: empty with all neighbours opponent stones.
    for (Mask cand = empty; cand; cand &= cand - 1) {
        int k   = __builtin_ctz(cand);
        Mask kb = 1u << k, nk = nbr(kb);
        if ((nk & ~o) != 0) continue;
        // Neighbours whose chain has no liberty besides k. The capturer y must be one of them (its
        // only liberty is k); every other one would have had no liberty at all in the previous
        // board (T on k), so y must be the only one. And y must be a lone stone.
        Mask dead = nk & ~withLiberty(o, empty & ~kb);
        if (dead == 0 || (dead & (dead - 1)) != 0) continue;
        if ((nbr(dead) & o) != 0) continue;
        res |= kb;
    }
    return res;
}

// -------------------------------
//           SYMMETRY
// -------------------------------

constexpr int NSYM = M == N ? 8 : 4; // g = (flipRows, flipCols, transpose); index 0 = identity

struct Sym {
    std::array<std::array<Mask, 256>, 4> tbl{}; // per byte of the mask: image bits
    Mask fixedCells = 0;                        // cells with g(c) == c
    Mask apply(Mask s) const {
        return tbl[0][s & 255] | tbl[1][(s >> 8) & 255] | tbl[2][(s >> 16) & 255] | tbl[3][s >> 24];
    }
};

static std::array<Sym, NSYM> makeSyms() {
    std::array<Sym, NSYM> syms{};
    for (int g = 0; g < NSYM; g++) {
        bool fr = g & 1, fc = g & 2, tr = g & 4;
        int img[32];
        for (int c = 0; c < C; c++) {
            int r = c / N, q = c % N;
            if (fr) r = M - 1 - r;
            if (fc) q = N - 1 - q;
            if (tr) std::swap(r, q); // square only
            img[c] = r * N + q;
            if (img[c] == c) syms[g].fixedCells |= 1u << c;
        }
        for (int byte = 0; byte < 4; byte++)
            for (int v = 0; v < 256; v++) {
                Mask out = 0;
                for (int bit = 0; bit < 8; bit++) {
                    int c = byte * 8 + bit;
                    if ((v >> bit & 1) && c < C) out |= 1u << img[c];
                }
                syms[g].tbl[byte][v] = out;
            }
    }
    return syms;
}

// -------------------------------
//             MAIN
// -------------------------------

int main() {
    printf("ko_stats %dx%d (%d cells, 3^%d boards, %d symmetries)\n", M, N, C, C, NSYM);
    auto t0         = std::chrono::steady_clock::now();
    const auto syms = makeSyms();
    constexpr int W = C + 1;

    std::vector<u64> H(W * W, 0);  // histogram of all legal boards
    std::vector<u64> HU(W * W, 0); // histogram of legal boards modulo symmetry
    u64 legal = 0, koB = 0, koW = 0;       // all boards / ko states
    u64 uBoards = 0, uKoB = 0, uKoW = 0;   // modulo symmetry
    bool divisible = true;                 // per-board Burnside sums divisible by |Stab|

#pragma omp parallel
    {
        std::vector<u64> h(W * W, 0), hu(W * W, 0);
        u64 lg = 0, kb = 0, kw = 0, ub = 0, ukb = 0, ukw = 0;
        bool div = true;
        int gs[NSYM];
#pragma omp for schedule(dynamic, 64)
        for (long long bl = 0; bl <= (long long)FULL; bl++) {
            Mask b = (Mask)bl, comp = FULL & ~b;
            // Canonical boards only: (b, w) <= (g(b), g(w)) for all g, black mask first.
            // Some g maps b lower -> no board with these black stones is canonical.
            // gs = the non-identity symmetries fixing b; only those constrain w.
            int ng    = 0;
            bool skip = false;
            for (int g = 1; g < NSYM && !skip; g++) {
                Mask gb = syms[g].apply(b);
                if (gb < b) skip = true;
                else if (gb == b) gs[ng++] = g;
            }
            if (skip) continue;
            // All white subsets of the complement (including empty).
            Mask w = comp;
            while (true) {
                // Canonical in w too, and collect the board's stabilizer (identity + gs fixing w).
                int stab[NSYM], ns = 0;
                bool canon = true;
                for (int i = 0; i < ng && canon; i++) {
                    Mask gw = syms[gs[i]].apply(w);
                    if (gw < w) canon = false;
                    else if (gw == w) stab[ns++] = gs[i];
                }
                Mask e = FULL & ~(b | w);
                if (canon && withLiberty(b, e) == b && withLiberty(w, e) == w) {
                    Mask kmB = koMask(w, e); // black to move: white just captured
                    Mask kmW = koMask(b, e); // white to move: black just captured
                    int x = __builtin_popcount(kmB), y = __builtin_popcount(kmW);
                    u64 orbit = NSYM / (ns + 1); // boards in this symmetry class
                    lg += orbit;
                    kb += orbit * x;
                    kw += orbit * y;
                    h[x * W + y] += orbit;
                    ub++;
                    hu[x * W + y]++;
                    // Ko points up to the board's own symmetries (Burnside over the stabilizer).
                    u64 sb = x, sw = y;
                    for (int i = 0; i < ns; i++) {
                        sb += __builtin_popcount(kmB & syms[stab[i]].fixedCells);
                        sw += __builtin_popcount(kmW & syms[stab[i]].fixedCells);
                    }
                    div &= sb % (ns + 1) == 0 && sw % (ns + 1) == 0;
                    ukb += sb / (ns + 1);
                    ukw += sw / (ns + 1);
                }
                if (w == 0) break;
                w = (w - 1) & comp;
            }
        }
#pragma omp critical
        {
            legal += lg; koB += kb; koW += kw;
            uBoards += ub; uKoB += ukb; uKoW += ukw;
            divisible &= div;
            for (int i = 0; i < W * W; i++) { H[i] += h[i]; HU[i] += hu[i]; }
        }
    }

    int maxX = 0, maxY = 0;
    for (int x = 0; x < W; x++)
        for (int y = 0; y < W; y++)
            if (H[x * W + y]) { if (x > maxX) maxX = x; if (y > maxY) maxY = y; }

    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printf("time %.1fs\n", secs);

    auto report = [&](const char *title, const std::vector<u64> &hist, u64 boards, u64 kB, u64 kW) {
        printf("\n==== %s ====\n", title);
        printf("legal boards: %llu\n\n", boards);
        printf("H[X][Y] (rows X = ko points for black to move, cols Y = for white to move):\n");
        printf("%6s", "X\\Y");
        for (int y = 0; y <= maxY; y++) printf(" %14d", y);
        printf("\n");
        for (int x = 0; x <= maxX; x++) {
            printf("%6d", x);
            for (int y = 0; y <= maxY; y++) printf(" %14llu", hist[x * W + y]);
            printf("\n");
        }
        std::vector<u64> hx(maxX + 1, 0), hy(maxY + 1, 0);
        for (int x = 0; x <= maxX; x++)
            for (int y = 0; y <= maxY; y++) { hx[x] += hist[x * W + y]; hy[y] += hist[x * W + y]; }
        printf("\nH[X] (summed over Y):");
        for (auto v : hx) printf(" %llu", v);
        printf("\nH[Y] (summed over X):");
        for (auto v : hy) printf(" %llu", v);
        bool sym = hx == hy;
        for (int x = 0; x <= maxX && sym; x++)
            for (int y = 0; y <= maxY; y++)
                if (hist[x * W + y] != hist[y * W + x]) sym = false;
        printf("\n2D histogram symmetric (colour swap): %s\n\n", sym ? "yes" : "NO");
        printf("ko states, black to move: %llu\n", kB);
        printf("ko states, white to move: %llu\n", kW);
        printf("(board, player, koP) states: 2 * %llu + %llu + %llu = %llu\n", boards, kB, kW, 2 * boards + kB + kW);
    };

    report("all boards", H, legal, koB, koW);
    char title[80];
    snprintf(title, sizeof(title), "modulo symmetry (%d-fold)", NSYM);
    report(title, HU, uBoards, uKoB, uKoW);
    printf("Stabilizer Burnside sums divisible: %s\n", divisible ? "yes" : "NO (bug!)");
    return divisible ? 0 : 1;
}