#pragma once
#include "core.hpp"
#include "benson_fast.hpp"

// ============================================================================
// RefGameMarkov: the "hyper-Markovian" game. Same stones, captures, suicide
// ban, simple ko, area scoring, fractional komi and optional Benson (core.hpp
// USE_BENSON) as RefGame, but with no pass counter, no koPassed bit and no
// history. State = (board, koP, player); raw() reports pass = koPassed = 0.
//
// Pass rule (the only difference from RefGame, NPass = 3):
//   - ko active:                   pass clears the ko and hands over the move.
//   - no ko, passer ahead on score: pass hands over the move.
//   - no ko, passer behind:         the game ends, scored as it stands.
// So the game ends when the player to move is behind, there is no ko, and they
// pass -- in particular when they have no other move.
// With Benson, a pass checks adjudication FIRST (like every other move): an
// adjudicated board ends with the adjudicated result, not the plain score.
// (Adjudicated boards are never reached by play -- the move creating one ends
// the game -- but the ordering makes the game consistent on every state: with
// it, the Benson and no-Benson games give identical values everywhere.)
//
// Why this is the same game as RefGame (NPass = 3 with the koPassed bit), in
// value: a pass-1 state after a ko-buffer pass behaves exactly like a pass-0
// state with no ko (the opponent can't end it by passing back), and a pass-2
// state exactly like a pass-1 state (the next pass ends it). What's left is
// "pass 1 = the mover may end the game by passing". The mover there ends it
// iff that wins for them, i.e. iff the previous passer was behind -- so a
// behind player's pass is effectively the end, and an ahead player's pass just
// gives the opponent the move with ending off the table for them (ending would
// lose). That is the rule above, with no counter needed.
//
// The ahead player's pass can't be dropped ("pass only with ko" is a different
// game): it is a genuine waiting move in seki and other positions where every
// stone move hurts the player who is ahead.
//
// Ko rule (identical to RefGame's recapture-simulation rule, stated as shape):
// a stone on x sets koP = c iff it captured exactly one stone, on c, and x is
// a lone stone whose only liberty is c.
// ============================================================================
template <int M_ = 2, int N_ = M_, float Komi_ = 0.5f>
struct RefGameMarkov {
    static constexpr int M      = M_;
    static constexpr int N      = N_;
    static constexpr float Komi = Komi_;
    static_assert(Komi != (float)(int)Komi, "RefGameMarkov needs fractional komi (no ties)");

    Board<M, N> b{}, bensonBlack{}, bensonWhite{};
    int player         = 1;
    int2 koP           = NO_KO;
    int bensonBlackCnt = 0;
    int bensonWhiteCnt = 0;

    RawState<M, N> raw() const { return RawState<M, N>{b, koP, player, 0, 0}; }

    // Benson regions depend only on the board, so recompute both.
    static RefGameMarkov fromRaw(const RawState<M, N> &s) {
        RefGameMarkov g{};
        g.b      = s.board;
        g.player = s.player;
        g.koP    = s.koP;
        if constexpr (USE_BENSON) {
            g.bensonBlack    = bensonRegionFast(g.b.binGet(1));
            g.bensonWhite    = bensonRegionFast(g.b.binGet(2));
            g.bensonBlackCnt = g.bensonBlack.countColor(1);
            g.bensonWhiteCnt = g.bensonWhite.countColor(1);
        }
        return g;
    }

    static inline std::vector<int2> neighbors(int2 p) {
        std::vector<int2> n{};
        if (p.m + 1 < M) n.push_back({p.m + 1, p.n});
        if (p.m - 1 >= 0) n.push_back({p.m - 1, p.n});
        if (p.n + 1 < N) n.push_back({p.m, p.n + 1});
        if (p.n - 1 >= 0) n.push_back({p.m, p.n - 1});
        return n;
    }

    // Does the chain/region through p reach colour tarC? If tarC == 0 and it doesn't (a chain with
    // no liberties), the chain is captured. Returns the number of stones removed via `captured`.
    int reaches(int2 p, int tarC, int *captured = nullptr) {
        Board<M, N> visited{};
        visited[p] = 1;
        std::vector<int2> extent{p};
        auto curC = b[p];
        if (curC == tarC) return 1;
        for (size_t i = 0; i < extent.size(); i++) {
            for (auto np : neighbors(extent[i])) {
                if (b[np] == tarC) return 1;
                if (b[np] == curC && !visited[np]) {
                    visited[np] = 1;
                    extent.push_back(np);
                }
            }
        }
        if (tarC == 0) {
            for (auto np : extent) b[np] = 0;
            if (captured) *captured += (int)extent.size();
        }
        return 0;
    }

    // Area score minus komi: WIN if black is ahead, LOSS if white is (never DRAW: fractional komi).
    PlayResult score() const {
        RefGameMarkov g = *this;
        float value     = 0;
        for (int m = 0; m < M; m++)
            for (int n = 0; n < N; n++) {
                int2 p = {m, n};
                if (g.b[p] == 1) value++;
                if (g.b[p] == 2) value--;
                if (g.b[p] == 0) value += g.reaches(p, 1) - g.reaches(p, 2);
            }
        value -= Komi;
        return value > 0 ? WIN : LOSS;
    }

    // The player to move is ahead on the current board.
    bool moverAhead() const { return (player == 1) == score().isWin(); }

    // Play a move (any off-board point is a pass) for the player to move. Returns OTHER if the
    // game continues, the final result if it ended, or the mover's loss for an illegal move
    // (illegal moves return before the player switches; the game may be perturbed by a suicide).
    PlayResult play(int2 p) {
        auto curLoss = player == 1 ? LOSS : WIN;
        bool ends    = false; // a pass with no ko by the player who is behind (decided after Benson)

        if (p.m < 0 || p.m >= M || p.n < 0 || p.n >= N) {
            ends   = koP == NO_KO && !moverAhead();
            player = 3 - player;
            koP    = NO_KO;
        } else if (b[p] || p == koP) {
            return curLoss; // occupied or ko point, game unperturbed
        } else if (USE_BENSON && (bensonWhite[p] || bensonBlack[p])) {
            return curLoss; // inside a Benson region, game unperturbed
        } else {
            b[p]         = player;
            int captured = 0;
            int2 capAt   = NO_KO;
            for (auto np : neighbors(p))
                if (b[np] == 3 - player) {
                    int before = captured;
                    reaches(np, 0, &captured);
                    if (captured == before + 1) capAt = np;
                }
            if (!reaches(p, 0)) return curLoss; // suicide, game may be perturbed

            // Ko: exactly one stone captured, and the new stone is alone with that point as its
            // only liberty (so the immediate recapture would restore the previous board).
            koP = NO_KO;
            if (captured == 1) {
                int libs = 0, same = 0;
                for (auto np : neighbors(p)) {
                    libs += b[np] == 0;
                    same += b[np] == player;
                }
                if (libs == 1 && same == 0) koP = capAt;
            }
            player = 3 - player;
        }

        if constexpr (USE_BENSON) {
            if (player == 1) { // white just moved (or passed)
                bensonWhite    = bensonRegionFast(b.binGet(2));
                bensonWhiteCnt = bensonWhite.countColor(1);
            } else {
                bensonBlack    = bensonRegionFast(b.binGet(1));
                bensonBlackCnt = bensonBlack.countColor(1);
            }
            if (bensonBlackCnt > Komi + (M * N - bensonBlackCnt)) return WIN;
            if (bensonWhiteCnt + Komi > (M * N - bensonWhiteCnt)) return LOSS;
        }
        if (ends) return score();
        return OTHER;
    }

    void printCur() const {
        for (int m = 0; m < M; m++) {
            for (int n = 0; n < N; n++) printf("%d ", b[m][n]);
            printf("\n");
        }
        printf("player %d ko %d pos %d %d\n", player, koP != NO_KO, koP.m, koP.n);
    }
};
