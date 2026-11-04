#pragma once
// Win / loss / draw at one komi of any state, from a full-board table (BoardTable, wall_table.hpp:
// every komi at once; a board_values -d dump, checked by board_verify, or solved here). Boards up
// to 25 points.
//   black wins s at komi K   <=>  black's guaranteed margin in s exceeds K
//   white wins s at komi K   <=>  black wins the colour-swapped state at -K
// (swapped: colours and player to move exchanged; proofs.md Section 1.4). Neither: a draw (play
// goes on for ever).
#include "wall_table.hpp"
#include <cstdio>
#include <memory>

template <int M, int N>
struct BoardTruth {
    using T   = BoardTable<M, N>;
    using u64 = unsigned long long;
    static constexpr int C = M * N;
    std::unique_ptr<T> t = std::make_unique<T>();

    bool load(const char *path) { // a board_values -d dump
        t->verbose = false;
        if (!t->loadDense(path)) return false;
        if (t->top != 2 * C) { fprintf(stderr, "%s: not an exact table\n", path); return false; }
        return true;
    }
    void solve() {
        t->verbose = false;
        t->solve(true, true);
    }
    // Black's guaranteed margin, black to move / white to move on (b, w), ko ban ko.
    int marginB(u64 b, u64 w, int ko) const { return t->blackToMove(b, w, ko) - C; }
    int marginW(u64 b, u64 w, int ko) const { return t->W(b, w, ko) - C; }
    // +1 black wins, -1 white wins, 0 draw, at komi k.
    int result(u64 b, u64 w, int ko, int player, float k) const {
        if (player == 1) return marginB(b, w, ko) > k ? 1 : marginW(w, b, ko) > -k ? -1 : 0;
        return marginW(b, w, ko) > k ? 1 : marginB(w, b, ko) > -k ? -1 : 0;
    }
};
