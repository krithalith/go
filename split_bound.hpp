#pragma once
// ============================================================================
// SplitBound: lower bounds on a player's margin in a FULL-BOARD position from
// two PLAIN tables on the two strips of a cut (contract_bound.hpp without the
// contract stone).
//
// The board is cut into two strips, A (RA rows) and B (the other RB rows),
// across the rows (COLS = false: strips N columns wide) or across the columns
// (COLS = true: strips M rows long). Each strip is read by a plain painted
// ko-master table (wall_table -DWALLKOMASTER=1) of its own size: the strip as
// the region, the opponent's immortal wall where the other strip is. With
// region-only margins,
//     real margin  >=  A margin + B margin
// with the opponent to move; with the region player to move, the best of one
// stone in A or one stone in B (no pass). Proven in proofs.md (Theorem C and
// Corollary C, without the contract stone: Section 3.5). Ko master is needed:
// a white ko threat in one strip, answered there, returns the other strip to
// the same board without its ko.
//
// Unlike a contract cut, each strip must hold its own: black's chains get no
// help across the cut. In exchange the tables are plain ones, one per strip
// size (RA == RB: the same table twice).
// ============================================================================
#include "fast_markov.hpp"
#include "wall_table.hpp"
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

template <int M, int N, int RA, float Komi, bool COLS = false>
struct SplitBound {
    static constexpr int D = COLS ? N : M, W = COLS ? M : N, RB = D - RA, C = M * N;
    static_assert(RA >= 1 && RB >= 1, "SplitBound: both strips need a row");
    using Fast = FastMarkov<M, N, Komi>;
    using St   = typename Fast::St;
    using Mask = typename Fast::Mask;
    using u64  = unsigned long long;
    using TA   = WallTable<RA + 2, W, 6, -1, 0, WALLPAINT, 1>;
    using TB   = WallTable<RB + 2, W, 6, -1, 0, WALLPAINT, 1>;
    const TA *ta = nullptr; // the tables (owned by the plain-table adjudicators)
    const TB *tb = nullptr;

    // A frame: rows 0 .. RA-1 are A (row RA-1 next to B), rows RA .. D-1 are B (B's table region
    // row 0 is the board's far edge, its last row next to A), in some orientation.
    struct Frame {
        int cellA[RA * W], cellB[RB * W];
        int inA[C], inB[C];
    };
    std::vector<Frame> frames;

    SplitBound(const TA *a, const TB *b) : ta(a), tb(b) {
        for (int v = 0; v < (RA == RB ? 1 : 2); v++) // A on either side (the same frames if RA == RB)
            for (int t = 0; t < (M == N ? 2 : 1); t++) {
                auto cell = [&](int r, int c) {
                    int rr = v ? D - 1 - r : r;
                    return t != COLS ? c * N + rr : rr * N + c;
                };
                Frame f;
                std::fill(f.inA, f.inA + C, -1), std::fill(f.inB, f.inB + C, -1);
                for (int r = 0; r < RA; r++)
                    for (int c = 0; c < W; c++) f.cellA[r * W + c] = cell(r, c), f.inA[cell(r, c)] = r * W + c;
                for (int r = 0; r < RB; r++)
                    for (int c = 0; c < W; c++) f.cellB[r * W + c] = cell(D - 1 - r, c), f.inB[cell(D - 1 - r, c)] = r * W + c;
                frames.push_back(f);
            }
    }
    static std::string name() { // as the board sees it, rows x columns
        char buf[64];
        snprintf(buf, sizeof buf, "%dx%d + %dx%d", COLS ? W : RA, COLS ? RA : W, COLS ? W : RB, COLS ? RB : W);
        return buf;
    }
    size_t placements() const { return frames.size(); }

    // +1 = black wins, -1 = white wins, 0 = not decided.
    int decide(const St &s, std::string *why = nullptr) const {
        for (const Frame &f : frames) {
            u64 a[2] = {0, 0}, b[2] = {0, 0}; // black's and white's stones, table region bits
            for (int t = 0; t < RA * W; t++) a[0] |= (u64)(s.b >> f.cellA[t] & 1) << t, a[1] |= (u64)(s.w >> f.cellA[t] & 1) << t;
            for (int t = 0; t < RB * W; t++) b[0] |= (u64)(s.b >> f.cellB[t] & 1) << t, b[1] |= (u64)(s.w >> f.cellB[t] & 1) << t;
            if (exceeds(f, a, b, s, 1, Komi, why)) return 1;
            if (exceeds(f, a, b, s, 2, -Komi, why)) return -1;
        }
        return 0;
    }

private:
    // One table's view of a strip (as in contract_bound.hpp): the region player's stones as black,
    // the chains left without a liberty painted white, the opponent's stones plus the wall as
    // white, the ko only if it is still one there.
    template <class T>
    static void view(u64 mine, u64 theirs, const int *in, const St &s, int colour, u64 &bl, u64 &wh, int &ko) {
        bl = mine, wh = theirs | T::WALL;
        u64 e = T::FULL & ~(bl | wh);
        const u64 keep = T::withLiberty(bl, e);
        wh |= bl & ~keep;
        bl = keep;
        e  = T::FULL & ~(bl | wh);
        ko = -1;
        if (s.ko >= 0 && in[s.ko] >= 0) {
            const int t  = in[s.ko];
            const u64 km = s.player == colour ? T::koMask(wh, e) : T::koMask(bl, e);
            if (km >> t & 1) ko = t;
        }
    }
    bool exceeds(const Frame &f, const u64 *a, const u64 *b, const St &s, int colour, float target, std::string *why) const {
        const int me = colour - 1;
        u64 ab, aw, bb, bw;
        int koA, koB;
        view<TA>(a[me], a[1 - me], f.inA, s, colour, ab, aw, koA);
        view<TB>(b[me], b[1 - me], f.inB, s, colour, bb, bw, koB);
        auto note = [&](const char *what, int ma, int mb) {
            if (!why) return;
            char h[200];
            snprintf(h, sizeof h, "    split %s, frame %d, colour %d%s: A margin %d + B margin %d > %.1f\n", name().c_str(),
                     (int)(&f - &frames[0]), colour, what, ma, mb, target);
            *why += h;
        };
        if (s.player != colour) { // the opponent to move: both strips as they are
            const int ma = TA::regionMargin(ta->W(ab, aw, koA));
            if (ma + TB::RC <= target) return false;
            const int mb = TB::regionMargin(tb->W(bb, bw, koB));
            if (ma + mb > target) return note(" (opponent to move)", ma, mb), true;
            return false;
        }
        // The region player to move: one stone in A (then B has no ko) or one in B. No pass.
        bool yes     = false;
        const int b0 = TB::regionMargin(tb->W(bb, bw, -1));
        TA::stoneMoves(ab, aw, koA, [&](u64 b2, u64 w2, int ko2) {
            const int ma = TA::regionMargin(ta->W(b2, w2, ko2));
            if (ma + b0 > target) yes = true, note(" to move, a stone in A", ma, b0);
            return !yes;
        });
        if (yes) return true;
        const int a0 = TA::regionMargin(ta->W(ab, aw, -1));
        if (a0 + TB::RC <= target) return false;
        TB::stoneMoves(bb, bw, koB, [&](u64 b2, u64 w2, int ko2) {
            const int mb = TB::regionMargin(tb->W(b2, w2, ko2));
            if (a0 + mb > target) yes = true, note(" to move, a stone in B", a0, mb);
            return !yes;
        });
        return yes;
    }
};
