#pragma once
#include "core.hpp"

// ============================================================================
// RefGameMarkov: the reference definition of the game, written to be read.
//
// State = (board, koP, player). Stones, captures, no suicide, simple ko, area
// scoring (stones + empty regions touching only one colour), fractional komi
// (no ties). Repeating a position is a draw (that is for the solvers: the game
// itself has no history).
//
// Pass:
//   - ko active:                    pass clears the ko and hands over the move;
//   - no ko, passer ahead on score: pass hands over the move;
//   - no ko, passer behind:         the game ends, scored as it stands.
// So the game ends when the player to move is behind, there is no ko, and they
// pass -- in particular when they have no other move. The ahead player's pass
// is a genuine waiting move (seki, positions where every stone move hurts).
//
// Ko: a stone on x sets koP = c iff it captured exactly one stone, on c, and x
// is a lone stone whose only liberty is c (so the immediate recapture would
// restore the previous board).
//
// raw() reports RawState's pass = koPassed = 0.
// ============================================================================
template <int M_ = 2, int N_ = M_, float Komi_ = 0.5f>
struct RefGameMarkov {
    static constexpr int M      = M_;
    static constexpr int N      = N_;
    static constexpr float Komi = Komi_;
    static_assert(Komi != (float)(int)Komi, "RefGameMarkov needs fractional komi (no ties)");

    Board<M, N> b{};
    int player = 1;
    int2 koP   = NO_KO;

    RawState<M, N> raw() const { return RawState<M, N>{b, koP, player, 0, 0}; }

    static RefGameMarkov fromRaw(const RawState<M, N> &s) { return RefGameMarkov{s.board, s.player, s.koP}; }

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
        bool ends    = false; // a pass with no ko by the player who is behind

        if (p.m < 0 || p.m >= M || p.n < 0 || p.n >= N) {
            ends   = koP == NO_KO && !moverAhead();
            player = 3 - player;
            koP    = NO_KO;
        } else if (b[p] || p == koP) {
            return curLoss; // occupied or ko point, game unperturbed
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
