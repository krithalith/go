// Wall-bound validator on a DenseRetro dump.
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=5 -DRN=5 -DKOMI=0.5f -DREF_USE_BENSON=0 wall_validate.cpp -o wallv
//   ./wallv -r /data/go/auto [-f N] [-e K] [-o FILE]
//   (build with the same KOMI and REF_USE_BENSON as the dump; -r takes "auto" / "dir/auto" / "dir/")
//
// THE IDEA BEING TESTED. Split the board into a REGION (the first M-2 rows) and a 2-row strip.
// Put an unconditionally alive opponent WALL in the strip: row M-2 full, row M-1 full except
// the two corners (two one-point eyes; nobody has a sensible move in the strip). Claim: for
// "us", the wall is the worst thing the strip can contain, so
//       value(any position X)  >=  value(X's region + opponent wall)        (for us)
// with the same player to move. If so, a table of wall positions indexed by region content
// gives sound lower bounds for arbitrary positions -- here on 5x5 with a 3x5 region, the same
// construction as a 4x6 region on 6x6.
//
// WHAT IT DOES, for the one komi of the dump:
//   1. Builds the table: for every region content (3^(region cells)), both wall colours, both
//      players to move and every ko point valid in that wall position, the dump's value.
//      (A region content can be illegal against the wall -- one of our chains has no liberty
//      left -- then there is no bound for it.)
//   2. Walks every state X of the dump. For each side of the board (4 on a square, the 2 row
//      sides otherwise) and each colour as "us", takes X's rows on that side, looks up
//      "those rows + opponent wall" and checks that X is at least as good for us. Violations
//      are counted by kind and a few are printed.
//      Ko: X's ko point carries over if it lies in the region and is a valid ko there with the
//      wall; otherwise the wall position is taken without ko (counted as "ko dropped").
//   3. Reports how often the bound alone decides X (the wall position is already a win for us).
//   4. VARIANT, reported separately and not part of the claim: where the region is illegal
//      against the wall (some of our chains have no liberty left), remove those chains and look
//      up what remains (the ko carries over if still valid there). This is NOT guaranteed to be a bound -- fewer of our own
//      stones can occasionally be better for us -- so its violations are the interesting part.
//
// Komi: with us = White against a black wall the dump's komi applies directly; us = Black
// against a white wall at komi k is, by colour symmetry, us = White at komi -k. So each dump
// tests +k and -k at once, and negative-komi dumps are not needed.
//
// Options:
//   -f N     check only one board in N (default 1 = all)
//   -e K     print up to K violations (default 5)
//   -o FILE  also write the table (one byte per entry, see writeTable()) ; "auto" names it
#include "ref_retro_dense.hpp"
#include <cstring>

#ifndef RM
#define RM 5
#endif
#ifndef RN
#define RN 5
#endif
#ifndef KOMI
#define KOMI 0.5f
#endif

using D    = DenseRetro<RM, RN, KOMI>;
using St   = D::St;
using Fast = D::Fast;
using Mask = D::Mask;
constexpr int M = RM, N = RN, C = M * N;
constexpr int RC = (M - 2) * N; // region cells
static_assert(M >= 3 && RC <= 16, "wall_validate: region must fit 16 cells");

constexpr Mask REGION = (1u << RC) - 1;
constexpr Mask WALL   = (((1u << N) - 1) << ((M - 2) * N)) | ((((1u << N) - 1) & ~1u & ~(1u << (N - 1))) << ((M - 1) * N));
constexpr int NSIDE   = M == N ? 4 : 2;
// Symmetry (flipRows = 1, flipCols = 2, transpose = 4) that brings each side's rows to the top.
constexpr int SIDE_G[4] = {0, 1, 4, 6};
static const char *SIDE_NAME[4] = {"top", "bottom", "left", "right"};

constexpr int8_t NA = 2; // no bound: region illegal against the wall, or ko not valid there

struct Table {
    size_t nTern = 1;
    std::vector<u32> tern;        // region mask -> sum of 3^i over its bits
    std::vector<int8_t> v[2];     // [wall colour - 1]: +1 black wins, 0 draw, -1 white wins, NA
    size_t idx(size_t t, int player, int ko) const { return (t * 2 + (player - 1)) * (RC + 1) + (ko + 1); }
};

static int absValue(const D &d, const St &s) { // +1 black wins, 0 draw, -1 white wins
    int c = d.get(d.indexOfSt(s));
    if (D::pending(c)) return 0;
    return (s.player == 1) == D::isWin(c) ? 1 : -1;
}

static Table buildTable(const D &d) {
    Table t;
    for (int i = 0; i < RC; i++) t.nTern *= 3;
    t.tern.assign((size_t)1 << RC, 0);
    for (u32 m = 0; m < (1u << RC); m++) {
        u32 s = 0, p = 1;
        for (int i = 0; i < RC; i++, p *= 3)
            if (m >> i & 1) s += p;
        t.tern[m] = s;
    }
    for (int wc = 0; wc < 2; wc++) t.v[wc].assign(t.nTern * 2 * (RC + 1), NA);
    DENSE_PRAGMA(omp parallel for schedule(dynamic, 4096))
    for (long long code = 0; code < (long long)t.nTern; code++) {
        Mask rb = 0, rw = 0;
        long long x = code;
        for (int i = 0; i < RC; i++, x /= 3) {
            if (x % 3 == 1) rb |= 1u << i;
            if (x % 3 == 2) rw |= 1u << i;
        }
        for (int wc = 1; wc <= 2; wc++) {
            Mask b = rb | (wc == 1 ? WALL : 0), w = rw | (wc == 2 ? WALL : 0);
            if (!D::legal(b, w)) continue;
            for (int p = 1; p <= 2; p++) {
                St s{b, w, -1, p};
                t.v[wc - 1][t.idx(code, p, -1)] = (int8_t)absValue(d, s);
                for (Mask k = Fast::koPoints(s) & REGION; k; k &= k - 1) {
                    int ko = __builtin_ctz(k);
                    t.v[wc - 1][t.idx(code, p, ko)] = (int8_t)absValue(d, St{b, w, ko, p});
                }
            }
        }
    }
    return t;
}

// One byte per entry: 0 draw, 1 black wins, 2 white wins, 255 no bound. Order: wall colour
// (black wall first), then region content in base 3 (cell i = digit i: 0 empty, 1 black,
// 2 white), player to move (black first), ko slot (0 = none, else 1 + region cell).
static bool writeTable(const Table &t, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); return false; }
    fprintf(f, "WALLTABLE1 %d %d region %d komi %g benson %d entries %zu\n", M, N, RC, (double)KOMI, (int)USE_BENSON,
            t.v[0].size() * 2);
    for (int wc = 0; wc < 2; wc++) {
        std::vector<u8> out(t.v[wc].size());
        for (size_t i = 0; i < out.size(); i++) {
            int8_t x = t.v[wc][i];
            out[i]   = x == NA ? 255 : x == 0 ? 0 : x > 0 ? 1 : 2;
        }
        fwrite(out.data(), 1, out.size(), f);
    }
    fclose(f);
    return true;
}

struct Example {
    St x;
    int side, wallColour, vx, vwall, koWall;
    bool reduced = false; // the variant: our liberty-less chains removed before the lookup
};

// Region content with the wall of colour wc in place, our (the other colour's) liberty-less
// chains removed. Input and output are the region's black / white masks.
static void removeDead(Mask &rb, Mask &rw, int wc) {
    Mask &us  = wc == 1 ? rw : rb;
    Mask opp  = (wc == 1 ? rb : rw) | WALL;
    Mask empty = D::FULL & ~(us | opp);
    us = D::withLiberty(us, empty);
}

struct Stats {
    // [us colour - 1]
    u64 pairs[2] = {}, noBound[2] = {}, koDropped[2] = {}, fired[2] = {};
    u64 violWinDraw[2] = {}, violWinLoss[2] = {}, violDrawLoss[2] = {};
    u64 states = 0, usWins[2] = {}, anyFired[2] = {}, usNotLose[2] = {}, anyNotLose[2] = {};
    // The variant (dead chains removed).
    u64 redPairs[2] = {}, redFired[2] = {}, redWinDraw[2] = {}, redWinLoss[2] = {}, redDrawLoss[2] = {};
    void add(const Stats &o) {
        for (int c = 0; c < 2; c++) {
            redPairs[c] += o.redPairs[c], redFired[c] += o.redFired[c];
            redWinDraw[c] += o.redWinDraw[c], redWinLoss[c] += o.redWinLoss[c], redDrawLoss[c] += o.redDrawLoss[c];
            pairs[c] += o.pairs[c], noBound[c] += o.noBound[c], koDropped[c] += o.koDropped[c], fired[c] += o.fired[c];
            violWinDraw[c] += o.violWinDraw[c], violWinLoss[c] += o.violWinLoss[c], violDrawLoss[c] += o.violDrawLoss[c];
            usWins[c] += o.usWins[c], anyFired[c] += o.anyFired[c];
            usNotLose[c] += o.usNotLose[c], anyNotLose[c] += o.anyNotLose[c];
        }
        states += o.states;
    }
};

static std::vector<std::string> boardLines(const St &s, const std::string &title) {
    std::vector<std::string> l{title};
    for (int r = 0; r < M; r++) {
        std::string row;
        for (int c = 0; c < N; c++) {
            int i = r * N + c;
            row += (s.b >> i & 1) ? " X" : (s.w >> i & 1) ? " O" : i == s.ko ? " k" : " .";
        }
        l.push_back(row);
    }
    return l;
}
static const char *vname(int v) { return v > 0 ? "black wins" : v < 0 ? "white wins" : "draw"; }

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    auto resolve = [](const char *p, const std::string &name) {
        std::string s = p;
        if (s == "auto") return name;
        if (s.size() >= 5 && s.compare(s.size() - 5, 5, "/auto") == 0) return s.substr(0, s.size() - 4) + name;
        if (!s.empty() && s.back() == '/') return s + name;
        return s;
    };
    char tname[128];
    snprintf(tname, sizeof tname, "walltable-%dx%d-region%dx%d-komi%g-benson%d.bin", M, N, M - 2, N, (double)KOMI,
             (int)USE_BENSON);
    std::string path, outPath;
    u64 every = 1;
    int maxExamples = 5;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-r") && i + 1 < argc) path = resolve(argv[++i], D::autoDumpName());
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) outPath = resolve(argv[++i], tname);
        else if (!strcmp(argv[i], "-f") && i + 1 < argc) every = strtoull(argv[++i], nullptr, 10);
        else if (!strcmp(argv[i], "-e") && i + 1 < argc) maxExamples = atoi(argv[++i]);
        else { fprintf(stderr, "unknown option %s (see the comment at the top of the source)\n", argv[i]); return 2; }
    }
    if (path.empty()) { fprintf(stderr, "need -r FILE (a dump made with test_ref_retro_dense_run -d)\n"); return 2; }
    if (every < 1) every = 1;

    printf("Wall-bound validation %dx%d komi %.1f (Benson %d): region %dx%d, %d sides, dump %s\n", M, N, KOMI,
           (int)USE_BENSON, M - 2, N, NSIDE, path.c_str());
    D d;
    d.verbose = false;
    auto t0   = std::chrono::steady_clock::now();
    auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    if (!d.loadValues(path.c_str())) return 1;
    printf("loaded %llu states [%.0fs], root %s\n", (unsigned long long)d.nStates, secs(), D::name(d.rootValue()));

    Table t = buildTable(d);
    {
        u64 legal[2] = {}, entries[2] = {}, val[2][3] = {};
        for (int wc = 0; wc < 2; wc++)
            for (size_t code = 0; code < t.nTern; code++) {
                legal[wc] += t.v[wc][t.idx(code, 1, -1)] != NA;
                for (int p = 1; p <= 2; p++)
                    for (int ko = -1; ko < RC; ko++) {
                        int8_t x = t.v[wc][t.idx(code, p, ko)];
                        if (x != NA) entries[wc]++, val[wc][x + 1]++;
                    }
            }
        printf("table: %zu region contents [%.0fs]\n", t.nTern, secs());
        for (int wc = 0; wc < 2; wc++)
            printf("  %s wall (us = %s): %llu legal contents, %llu entries: black wins %llu, draw %llu, white wins %llu\n",
                   wc == 0 ? "black" : "white", wc == 0 ? "white" : "black", (unsigned long long)legal[wc],
                   (unsigned long long)entries[wc], (unsigned long long)val[wc][2], (unsigned long long)val[wc][1],
                   (unsigned long long)val[wc][0]);
    }
    if (!outPath.empty() && writeTable(t, outPath.c_str())) printf("table written to %s\n", outPath.c_str());

    // Walk every state.
    Stats total;
    std::vector<Example> examples, redExamples;
    const long long nm = (long long)d.canonBlack.size();
    DENSE_PRAGMA(omp parallel)
    {
        Stats st;
        std::vector<Example> ex, rex;
        DENSE_PRAGMA(omp for schedule(dynamic, 64) nowait)
        for (long long mi = 0; mi < nm; mi++) {
            d.walkMask((size_t)mi, [&](Mask b, Mask w, u64 bi, const u64 *koIdx, int nk) {
                if (every > 1 && mix64(bi) % every) return;
                size_t tern[4], red[4][2]; // red: content with our dead chains removed, where illegal
                for (int j = 0; j < NSIDE; j++) {
                    const auto &sy = d.syms[SIDE_G[j]];
                    Mask rb = sy.apply(b) & REGION, rw = sy.apply(w) & REGION;
                    tern[j] = t.tern[rb] + 2 * (size_t)t.tern[rw];
                    for (int wc = 1; wc <= 2; wc++) {
                        if (t.v[wc - 1][t.idx(tern[j], 1, -1)] != NA) continue; // legal against the wall
                        Mask qb = rb, qw = rw;
                        removeDead(qb, qw, wc);
                        red[j][wc - 1] = t.tern[qb] + 2 * (size_t)t.tern[qw];
                    }
                }
                auto one = [&](int player, int ko, u64 idx) {
                    int c  = d.get(idx);
                    int vx = D::pending(c) ? 0 : ((player == 1) == D::isWin(c) ? 1 : -1);
                    st.states++;
                    bool anyF[2] = {false, false}, anyN[2] = {false, false};
                    for (int j = 0; j < NSIDE; j++) {
                        int kk = ko < 0 ? -1 : d.syms[SIDE_G[j]].img[ko];
                        if (kk >= RC) kk = -1; // ko point outside the region
                        for (int wc = 1; wc <= 2; wc++) {
                            int us = 3 - wc, u = us - 1, kUse = kk;
                            int8_t e = t.v[wc - 1][t.idx(tern[j], player, kUse)];
                            if (e == NA && kUse >= 0) { kUse = -1; e = t.v[wc - 1][t.idx(tern[j], player, -1)]; }
                            if (e == NA) {
                                st.noBound[u]++;
                                // Variant: our dead chains removed. The ko carries over if it is
                                // still a valid ko in what remains (as in the main check).
                                int kr   = kk;
                                int8_t r = t.v[wc - 1][t.idx(red[j][wc - 1], player, kr)];
                                if (r == NA && kr >= 0) { kr = -1; r = t.v[wc - 1][t.idx(red[j][wc - 1], player, -1)]; }
                                if (r == NA) continue; // cannot happen: what remains is legal
                                st.redPairs[u]++;
                                int usX = us == 1 ? vx : -vx, usWall = us == 1 ? r : -r;
                                st.redFired[u] += usWall > 0;
                                if (usX < usWall) {
                                    (usWall > 0 ? (usX == 0 ? st.redWinDraw[u] : st.redWinLoss[u]) : st.redDrawLoss[u])++;
                                    if ((int)rex.size() < maxExamples)
                                        rex.push_back({St{b, w, ko, player}, j, wc, vx, r, kr, true});
                                }
                                continue;
                            }
                            if (ko >= 0 && kUse < 0) st.koDropped[u]++;
                            st.pairs[u]++;
                            int usX = us == 1 ? vx : -vx, usWall = us == 1 ? e : -e;
                            if (usWall > 0) { st.fired[u]++; anyF[u] = true; }
                            if (usWall >= 0) anyN[u] = true;
                            if (usX < usWall) {
                                (usWall > 0 ? (usX == 0 ? st.violWinDraw[u] : st.violWinLoss[u]) : st.violDrawLoss[u])++;
                                if ((int)ex.size() < maxExamples) ex.push_back({St{b, w, ko, player}, j, wc, vx, e, kUse, false});
                            }
                        }
                    }
                    for (int u = 0; u < 2; u++) {
                        int usX = u == 0 ? vx : -vx;
                        st.usWins[u] += usX > 0, st.anyFired[u] += anyF[u];
                        st.usNotLose[u] += usX >= 0, st.anyNotLose[u] += anyN[u];
                    }
                };
                one(1, -1, 2 * bi);
                one(2, -1, 2 * bi + 1);
                if (nk) {
                    int pl[2 * C], cell[2 * C];
                    d.koList(b, w, d.stabOf(b, w), pl, cell, nk);
                    for (int j = 0; j < nk; j++) one(pl[j], cell[j], koIdx[j]);
                }
            });
        }
        DENSE_PRAGMA(omp critical)
        {
            total.add(st);
            for (auto &e : ex)
                if ((int)examples.size() < maxExamples) examples.push_back(e);
            for (auto &e : rex)
                if ((int)redExamples.size() < maxExamples) redExamples.push_back(e);
        }
    }

    printf("\nchecked %llu states%s [%.0fs]\n", (unsigned long long)total.states, every > 1 ? " (sampled)" : "", secs());
    u64 allViol = 0;
    for (int u = 0; u < 2; u++) {
        u64 viol = total.violWinDraw[u] + total.violWinLoss[u] + total.violDrawLoss[u];
        allViol += viol;
        printf("\nus = %s against a %s wall (komi %.1f counts %s us):\n", u == 0 ? "black" : "white",
               u == 0 ? "white" : "black", KOMI, u == 0 ? "against" : "for");
        printf("  (state, side) pairs with a bound: %llu   (no bound: %llu, ko dropped: %llu)\n",
               (unsigned long long)total.pairs[u], (unsigned long long)total.noBound[u],
               (unsigned long long)total.koDropped[u]);
        printf("  VIOLATIONS: %llu  = wall says win but X is a draw %llu, wall says win but X is a loss %llu,"
               " wall says draw but X is a loss %llu\n",
               (unsigned long long)viol, (unsigned long long)total.violWinDraw[u], (unsigned long long)total.violWinLoss[u],
               (unsigned long long)total.violDrawLoss[u]);
        printf("  bound decides (wall position already a win): %llu pairs; states decided by some side: %llu of %llu"
               " states we win (%.3f%%)\n",
               (unsigned long long)total.fired[u], (unsigned long long)total.anyFired[u],
               (unsigned long long)total.usWins[u], total.usWins[u] ? 100.0 * total.anyFired[u] / total.usWins[u] : 0.0);
        printf("  bound shows at least a draw on some side: %llu of %llu states we don't lose (%.3f%%)\n",
               (unsigned long long)total.anyNotLose[u], (unsigned long long)total.usNotLose[u],
               total.usNotLose[u] ? 100.0 * total.anyNotLose[u] / total.usNotLose[u] : 0.0);
    }
    auto show = [&](const std::vector<Example> &list, const char *what) {
        for (size_t i = 0; i < list.size(); i++) {
            const Example &e = list[i];
            const auto &sy   = d.syms[SIDE_G[e.side]];
            St g{sy.apply(e.x.b), sy.apply(e.x.w), e.x.ko < 0 ? -1 : sy.img[e.x.ko], e.x.player};
            Mask rb = g.b & REGION, rw = g.w & REGION;
            if (e.reduced) removeDead(rb, rw, e.wallColour);
            St wl{rb | (e.wallColour == 1 ? WALL : 0), rw | (e.wallColour == 2 ? WALL : 0), e.koWall, e.x.player};
            printf("\n%s %zu: us = %s, %s side, %s to move\n", what, i + 1, e.wallColour == 1 ? "white" : "black",
                   SIDE_NAME[e.side], e.x.player == 1 ? "black" : "white");
            D::printSideBySide({boardLines(e.x, std::string("X: ") + vname(e.vx)),
                                boardLines(g, "X, side on top"),
                                boardLines(wl, std::string(e.reduced ? "wall, dead removed: " : "with wall: ") + vname(e.vwall))},
                               3);
        }
    };
    show(examples, "violation");

    // The variant.
    u64 redViol = 0;
    printf("\nVARIANT (not part of the claim): region illegal against the wall -> remove our liberty-less chains,"
           " then look up\n");
    for (int u = 0; u < 2; u++) {
        u64 v = total.redWinDraw[u] + total.redWinLoss[u] + total.redDrawLoss[u];
        redViol += v;
        printf("  us = %s: %llu pairs, would decide %llu; violations %llu = says win but X is a draw %llu, says win but"
               " X is a loss %llu, says draw but X is a loss %llu\n",
               u == 0 ? "black" : "white", (unsigned long long)total.redPairs[u], (unsigned long long)total.redFired[u],
               (unsigned long long)v, (unsigned long long)total.redWinDraw[u], (unsigned long long)total.redWinLoss[u],
               (unsigned long long)total.redDrawLoss[u]);
    }
    printf("  -> %s\n", redViol ? "the variant is NOT a sound bound (examples follow)" : "no violations for this komi");
    show(redExamples, "variant violation");

    printf("\n%s: %llu violations\n", allViol ? "CLAIM FAILS" : "claim holds for this komi", (unsigned long long)allViol);
    return allViol ? 1 : 0;
}