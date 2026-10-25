#pragma once
// ============================================================================
// WallBound: lower bounds on a player's margin in a FULL-BOARD position from a
// region + wall table (wall_table.hpp).
//
// For a side of the board and a colour ("the region player"): keep the stones
// in the region, put the OPPONENT's immortal wall next to it (the rest of the
// board is "outside"), drop the region player's chains that are left without a
// liberty, keep the ko point only if it is still a ko there, and look the
// result up. The table's (region) margin, with every point outside the region
// counted for the opponent, is then a lower bound on what the region player
// can force in the real position:
//
//     real margin (region player's area - opponent's area)
//         >=  region margin in the table  -  (points outside the region)
//
// (checked exhaustively against full solutions on small boards with
// wall_validate / wall_bound_check). With PAINTED tables (-DWALLPAINT=1, see
// wall_table.hpp) the cut-off chains are painted white instead of dropped, and
// the bound is proven, see PROOF below. The table stores the
// wall-owner-to-move states; when the region player is to move the value is one
// ply of maximum over it.
//
// Optional Benson bonus: every point of the region player's unconditionally
// alive area that lies outside the region is counted for the opponent by the
// table but belongs to the region player for good, so it adds 2 to the bound.
//
// A table for a TM x TN board (region (TM-2) x TN) fits every side of an M x N
// board whose length is TN (bottom and top if TN == N, left and right if
// TN == M), with the region along that side and the wall next to it, as long as
// the region leaves at least one row of the board outside it: 3 <= TM <= D + 1,
// D the board's depth from that side (M for bottom and top).
//   - TM == D: the wall covers the rest of the board exactly.
//   - TM == D + 1 (OVERHANGING): only the wall's first row is on the board.
//   - TM < D: more rows lie beyond the wall; they are outside too.
// In every case (proofs.md, Theorem 1) the bound is the region's own margin
// minus every outside point.
// KM = 1: a ko-master plain table (wall_table -DWALLKOMASTER=1); the same bound holds, but
// forward_solve uses such tables only in two-strip cuts (split_bound.hpp).
//
// PROOF (painted tables). The wall group of a table state: the wall and every
// white stone connected to it. It is immortal and never shrinks. Write r for
// the real position and t for a table state, same player to move, and keep
//   (I1) a region point black in t is black in r; empty in t is empty in r;
//   (I2) a region point where r and t differ is white in t, in its wall group;
//   (I3) a ko ban in t on white is also one in r; a ko ban in r on black is
//        one in t too, or its point is not empty in t.
// The start: the overlay keeps the region's stones and paints the black chains
// without a region liberty (they touch the wall: their real liberties are
// outside), so (I1)-(I3) hold. Black plays the table's strategy:
//  - Score: each point of r is owned by the same side as in t or a better one
//    for black (I1, I2: empty areas that are black's in t touch black only and
//    are the same area in r), and the bound counts the outside as white.
//    So margin(r) >= margin(t) - |outside|, and a pass ends r only when it would end t, or
//    when black is ahead in r.
//  - Black's table moves: an empty point of t is empty in r; black's chain has
//    at least its table liberties; a white chain captured in t is not in the
//    wall group, so it is the same chain in r with the same liberties. r may
//    also capture stones on wall-group points (I2 allows it). A table ko ban
//    on white needs the capturing stone away from the wall group (second
//    PAINT rule), and then r has the same capture and the same ko.
//  - White's moves on empty points of t: legal in t (white's chain either has
//    its real liberties in t or touches the wall group, which is immortal).
//    t captures at least r's black stones (their table liberties are among the
//    real ones); a chain captured in t only has a real liberty outside or on a
//    wall-group point, so it touches the wall group and is painted (first
//    PAINT rule), which (I2) allows. Ko bans as in (I3).
//  - White's other moves (outside the region, on a wall-group point of t, a
//    pass): a white pass in t. Where that pass would end t (white behind, no
//    ko), black is ahead in r and passes back, to the same t.
// Termination: the table's least fixpoint gives black a rank that drops with
// every table move; between table moves the moves of the last kind turn one
// more point outside the region or on the wall group white each time. So r
// ends, at a margin at least the table's.
// ============================================================================
#include "fast_markov.hpp"
#include "wall_table.hpp"
#include "benson_mask.hpp"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <vector>

template <int TM, int TN, int M, int N, float Komi, int KM = 0>
struct WallBound {
    using Tbl  = WallTable<TM, TN, 6, -1, 0, WALLPAINT, KM>;
    using Fast = FastMarkov<M, N, Komi>;
    using St   = typename Fast::St;
    using Mask = typename Fast::Mask;
    static constexpr int C = M * N;

    Tbl tbl;
    struct Placement {
        int cellOf[Tbl::RC]; // table region cell -> board cell
        int regionOf[C];     // board cell -> table region cell, -1 outside the region
        Mask wallArea = 0;   // board cells under the wall
        int over = 0;        // TM - D: rows the table board has beyond the board's own (overhang > 0)
        bool rows = false;   // every table row is a run of consecutive board cells: copied by shifts
        int rowStart[Tbl::RC / TN];
        const char *name = "";
    };
    std::vector<Placement> places;

    // Read the table from a wall_table -d dump, or solve it here (small tables, tests).
    bool init(const char *file = nullptr, bool verbose = true) {
        tbl.verbose = false;
        auto t0   = std::chrono::steady_clock::now();
        auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
        if (file) {
            if (verbose) printf("  wall table %dx%d: reading %s ...\n", TM, TN, file);
            if (!tbl.load(file)) return false;
        } else {
            if (verbose) printf("  wall table %dx%d: solving ...\n", TM, TN);
            tbl.solve(true, true);
            tbl.usePacked();
        }
        if (verbose) printf("  wall table %dx%d: ready, %.1f MB [%.1fs]\n", TM, TN, tbl.packedBytes() / 1e6, secs());
        if (tbl.thresholds.size() != (size_t)(Tbl::MAXMARGIN - Tbl::MINMARGIN)) {
            fprintf(stderr, "WallBound: the table must hold exact margins\n");
            return false;
        }
        auto add = [&](const char *name, int over, auto &&map) {
            Placement p;
            p.name  = name;
            p.over  = over;
            for (int i = 0; i < C; i++) p.regionOf[i] = -1;
            for (int t = 0; t < Tbl::RC; t++) {
                int cell          = map(t / TN, t % TN);
                p.cellOf[t]       = cell;
                p.regionOf[cell] = t;
            }
            for (int i = 0; i < C; i++)
                if (p.regionOf[i] < 0) p.wallArea |= (Mask)1 << i;
            p.rows = true;
            for (int t = 0; t < Tbl::RC; t++) p.rows = p.rows && p.cellOf[t] == p.cellOf[t - t % TN] + t % TN;
            for (int r = 0; r < Tbl::RC / TN; r++) p.rowStart[r] = p.cellOf[r * TN];
            places.push_back(p);
        };
        if (TM >= 3 && TM <= M + 1 && TN == N) {
            add("bottom", TM - M, [](int r, int c) { return r * N + c; });
            add("top", TM - M, [](int r, int c) { return (M - 1 - r) * N + c; });
        }
        if (TM >= 3 && TM <= N + 1 && TN == M && M != N) {
            add("right", TM - N, [](int r, int c) { return c * N + r; });
            add("left", TM - N, [](int r, int c) { return c * N + (N - 1 - r); });
        }
        if (M == N && TN == N && TM >= 3 && TM <= N + 1) { // square: the other two sides too
            add("right", TM - N, [](int r, int c) { return c * N + r; });
            add("left", TM - N, [](int r, int c) { return c * N + (N - 1 - r); });
        }
        if (verbose)
            printf("  wall table %dx%d (%dx%d region%s%s): %llu boards above the bottom, %zu placements on the %dx%d board\n", TM, TN,
                   TM - 2, TN, !places.empty() && places[0].over > 0 ? ", overhanging" : !places.empty() && places[0].over < 0 ? ", rows beyond the wall" : "",
                   KM ? ", ko master" : "", tbl.nAlive, places.size(), M, N);
        return !places.empty();
    }

    // The best lower bound on colour's margin over all placements. safe: colour's Benson area for
    // the bonus (0 for none).
    int bound(const St &s, int colour, Mask safe) const {
        const Mask mine = colour == 1 ? s.b : s.w, theirs = colour == 1 ? s.w : s.b;
        int best = -C;
        for (const Placement &p : places) {
            unsigned long long tb = 0, tw = 0;
            if (p.rows) {
                constexpr unsigned long long ROW = (1ULL << TN) - 1;
                for (int r = 0; r < Tbl::RC / TN; r++)
                    tb |= ((unsigned long long)(mine >> p.rowStart[r]) & ROW) << (r * TN),
                    tw |= ((unsigned long long)(theirs >> p.rowStart[r]) & ROW) << (r * TN);
            } else
                for (int t = 0; t < Tbl::RC; t++) {
                    int cell = p.cellOf[t];
                    if (mine >> cell & 1) tb |= 1ULL << t;
                    else if (theirs >> cell & 1) tw |= 1ULL << t;
                }
            unsigned long long twf = tw | Tbl::WALL, e = Tbl::FULL & ~(tb | twf);
            const unsigned long long cut = tb & ~Tbl::withLiberty(tb, e); // chains that lived off the outside
            tb &= ~cut;
            if (Tbl::PAINT) twf |= cut; // painted tables: they become part of the wall (provable)
            e = Tbl::FULL & ~(tb | twf);
            int ko = -1;
            if (s.ko >= 0 && p.regionOf[s.ko] >= 0) {
                int t = p.regionOf[s.ko];
                // Still a ko for the side to move? (Its capturer's stones are the other side's.)
                unsigned long long km = s.player == colour ? Tbl::koMask(twf, e) : Tbl::koMask(tb, e);
                if (km >> t & 1) ko = t;
            }
            int lvl = s.player == colour ? tbl.blackToMove(tb, twf, ko) : tbl.W(tb, twf, ko);
            int m   = Tbl::regionMargin(lvl) - (C - Tbl::RC); // every point outside the region counted white
            if (safe) m += 2 * std::popcount(safe & p.wallArea);
            best = std::max(best, m);
        }
        return best;
    }
    // +1 = black wins, -1 = white wins, 0 = the table does not decide it. areaB / areaW: Benson areas
    // for the bonus (0 for none).
    int decide(const St &s, Mask areaB = 0, Mask areaW = 0) const {
        if (bound(s, 1, areaB) > Komi) return 1;
        if (bound(s, 2, areaW) > -Komi) return -1;
        return 0;
    }
};
