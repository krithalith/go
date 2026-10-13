#pragma once
// ============================================================================
// WallBound: lower bounds on a player's margin in a FULL-BOARD position from a
// region + wall table (wall_table.hpp).
//
// For a side of the board and a colour ("the region player"): keep the stones
// in the region, replace the two rows along that side by the OPPONENT's
// immortal wall, drop the region player's chains that are left without a
// liberty, keep the ko point only if it is still a ko there, and look the
// result up. The table margin is then a lower bound on what the region player
// can force in the real position:
//
//     real margin (region player's area - opponent's area)  >=  table margin
//
// (checked exhaustively against full solutions on small boards with
// wall_validate / wall_table_check; not proven). The table stores the
// wall-owner-to-move states; when the region player is to move the value is one
// ply of maximum over it.
//
// Optional Benson bonus: every point of the region player's unconditionally
// alive area that lies in the two wall rows is counted for the opponent by the
// table but belongs to the region player for good, so it adds 2 to the bound.
//
// A table for a TM x TN board (region (TM-2) x TN) fits the sides of an M x N
// board whose length is TN: bottom and top if TM == M and TN == N, left and
// right if TM == N and TN == M; all four on a square board.
//
// OVERHANGING wall: a table one row deeper (TM == M + 1, or N + 1 for the left
// and right sides) is placed with only the wall's first row on the board; its
// second row, with the eyes, hangs off the edge. The region then covers all
// but one row of the board. The opponent gets an immortal row where in reality
// it could at best have an ordinary one, so the bound should hold all the more;
// the TN points of the row that does not exist are given back:
//     real margin  >=  table margin + TN
// ============================================================================
#include "fast_markov.hpp"
#include "wall_table.hpp"
#include "benson_mask.hpp"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <vector>

template <int TM, int TN, int M, int N, float Komi>
struct WallBound {
    using Tbl  = WallTable<TM, TN>;
    using Fast = FastMarkov<M, N, Komi>;
    using St   = typename Fast::St;
    using Mask = typename Fast::Mask;
    static constexpr int C = M * N;

    Tbl tbl;
    struct Placement {
        int cellOf[Tbl::RC]; // table region cell -> board cell
        int regionOf[C];     // board cell -> table region cell, -1 in the wall rows
        Mask wallArea = 0;   // board cells under the wall
        int extra = 0;       // points of wall rows that are off the board
        const char *name = "";
    };
    std::vector<Placement> places;

    // Solve the table (seconds for regions up to 3x6) or read it from a wall_table -d dump.
    bool init(const char *file = nullptr, bool verbose = true) {
        tbl.verbose = false;
        auto t0   = std::chrono::steady_clock::now();
        auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
        if (file) {
            if (verbose) printf("  wall table %dx%d: building the index ...\n", TM, TN);
            tbl.buildIndex();
            if (verbose) printf("  wall table %dx%d: index done [%.1fs], reading %s ...\n", TM, TN, secs(), file);
            if (!tbl.load(file)) return false;
        } else {
            if (verbose) printf("  wall table %dx%d: solving ...\n", TM, TN);
            tbl.solve(true, true);
        }
        if (verbose) printf("  wall table %dx%d: ready [%.1fs]\n", TM, TN, secs());
        if (tbl.thresholds.size() != (size_t)(Tbl::MAXMARGIN + Tbl::C)) {
            fprintf(stderr, "WallBound: the table must hold exact margins\n");
            return false;
        }
        auto add = [&](const char *name, int over, auto &&map) {
            Placement p;
            p.name  = name;
            p.extra = over * TN;
            for (int i = 0; i < C; i++) p.regionOf[i] = -1;
            for (int t = 0; t < Tbl::RC; t++) {
                int cell          = map(t / TN, t % TN);
                p.cellOf[t]       = cell;
                p.regionOf[cell] = t;
            }
            for (int i = 0; i < C; i++)
                if (p.regionOf[i] < 0) p.wallArea |= (Mask)1 << i;
            places.push_back(p);
        };
        if ((TM == M || TM == M + 1) && TN == N) {
            add("bottom", TM - M, [](int r, int c) { return r * N + c; });
            add("top", TM - M, [](int r, int c) { return (M - 1 - r) * N + c; });
        }
        if ((TM == N || TM == N + 1) && TN == M) {
            add("right", TM - N, [](int r, int c) { return c * N + r; });
            add("left", TM - N, [](int r, int c) { return c * N + (N - 1 - r); });
        }
        if (verbose)
            printf("  wall table %dx%d (%dx%d region%s): %llu states, %zu placements on the %dx%d board\n", TM, TN, TM - 2, TN,
                   !places.empty() && places[0].extra ? ", overhanging" : "", tbl.nStates, places.size(), M, N);
        return !places.empty();
    }

    // The best lower bound on colour's margin over all placements. safe: colour's Benson area for
    // the bonus (0 for none).
    int bound(const St &s, int colour, Mask safe) const {
        const Mask mine = colour == 1 ? s.b : s.w, theirs = colour == 1 ? s.w : s.b;
        int best = -C;
        for (const Placement &p : places) {
            unsigned long long tb = 0, tw = 0;
            for (int t = 0; t < Tbl::RC; t++) {
                int cell = p.cellOf[t];
                if (mine >> cell & 1) tb |= 1ULL << t;
                else if (theirs >> cell & 1) tw |= 1ULL << t;
            }
            unsigned long long twf = tw | Tbl::WALL, e = Tbl::FULL & ~(tb | twf);
            tb = Tbl::withLiberty(tb, e); // chains that lived off the wall rows are gone
            e  = Tbl::FULL & ~(tb | twf);
            int ko = -1;
            if (s.ko >= 0 && p.regionOf[s.ko] >= 0) {
                int t = p.regionOf[s.ko];
                // Still a ko for the side to move? (Its capturer's stones are the other side's.)
                unsigned long long km = s.player == colour ? Tbl::koMask(twf, e) : Tbl::koMask(tb, e);
                if (km >> t & 1) ko = t;
            }
            int lvl = s.player == colour ? tbl.blackToMove(tb, twf, ko) : tbl.W(tb, twf, ko);
            int m   = lvl - Tbl::C + p.extra;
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
