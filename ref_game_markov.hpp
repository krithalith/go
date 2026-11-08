#pragma once
#include "core.hpp"
#include <cstdio>
#include <vector>

// ============================================================================
// RefGameMarkov: the reference definition of the game, written to be read: the plain game, and the
// PAINTED game G_S (proofs.md Section 2.1) when either of two fixed sets of points is non-empty:
//   S: immortal WHITE stones that paint;
//   C: immortal BLACK stones (the tier-2 contract stone; they never paint).
// The immortal group I = the white chains that meet S. With S and C empty (the default), the rules
// G1-G3 below never apply.
//
// The plain game. State = (board, koP, player). Stones, captures, no suicide, basic ko, area scoring
// (stones + empty regions touching only one colour), fractional komi (no ties).
// Pass:
//   - ko active:                    pass clears the ko and hands over the move;
//   - no ko, passer ahead on score: pass hands over the move;
//   - no ko, passer behind:         the game ends, scored as it stands.
// Ko: a stone on x sets koP = c iff it captured exactly one stone, on c, and x is a lone stone
// whose only liberty is c (so the immediate recapture would restore the previous board).
//
// The painted game's rules on top:
//   (G1) Immortality. The points of S hold white stones and the points of C black stones (nobody
//        plays on them: they are occupied). A chain that meets S (white) or C (black) is never
//        captured, and a stone that joins one is never suicide.
//   (G2) Painting. When a WHITE stone move captures black chains, every captured chain adjacent to
//        I -- as it stands right after the white stone is placed, before any capture -- turns
//        white (joins I) instead of being removed. (A chain adjacent to I only through another
//        chain painted by the same move is removed: painting looks at I before the move's
//        captures.)
//   (G3) No ko at I. A black capture whose stone is adjacent to I (after the move) gives white no
//        ko ban.
// Ko otherwise as in the plain game: a ban only when the move captured exactly one stone and
// removed it (a painted stone is never a ko point), and the new stone is alone with that point as
// its only liberty.
//
// The overlay pi_S (impose()): put S on any state, as at the start of an adjudication:
//   1. every point of S becomes white;
//   2. every black chain left without a liberty turns white (it lost its liberties to S, so it is
//      adjacent to I and joins it); chains meeting C are kept;
//   3. the ko ban stays if it still passes the shape test of Lemma K (shapeKo) for the player to
//      move, else there is none.
// Imposing S before a white move is what the adjudications use (Theorem 1 holds for any real
// state with white to move); the operation itself is defined for any state.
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
    Board<M, N> S{}, C{}; // 1 = in the set; S points hold white stones, C points black ones

    RawState<M, N> raw() const { return RawState<M, N>{b, koP, player}; }
    static RefGameMarkov fromRaw(const RawState<M, N> &s, const Board<M, N> &S = {}, const Board<M, N> &C = {}) {
        RefGameMarkov g;
        g.b = s.board, g.player = s.player, g.koP = s.koP, g.S = S, g.C = C;
        return g;
    }

    static std::vector<int2> neighbors(int2 p) {
        std::vector<int2> n{};
        if (p.m + 1 < M) n.push_back({p.m + 1, p.n});
        if (p.m - 1 >= 0) n.push_back({p.m - 1, p.n});
        if (p.n + 1 < N) n.push_back({p.m, p.n + 1});
        if (p.n - 1 >= 0) n.push_back({p.m, p.n - 1});
        return n;
    }
    // The chain (or empty area) through p: the connected points of p's colour.
    std::vector<int2> chainOf(int2 p) const {
        Board<M, N> seen{};
        seen[p] = 1;
        std::vector<int2> ch{p};
        for (size_t i = 0; i < ch.size(); i++)
            for (int2 q : neighbors(ch[i]))
                if (b[q] == b[p] && !seen[q]) seen[q] = 1, ch.push_back(q);
        return ch;
    }
    int liberties(const std::vector<int2> &ch) const {
        Board<M, N> seen{};
        int n = 0;
        for (int2 p : ch)
            for (int2 q : neighbors(p))
                if (b[q] == 0 && !seen[q]) seen[q] = 1, n++;
        return n;
    }
    // (G1): a white chain meeting S, or a black chain meeting C.
    bool immortal(const std::vector<int2> &ch) const {
        for (int2 p : ch)
            if ((b[p] == 2 && S[p]) || (b[p] == 1 && C[p])) return true;
        return false;
    }
    // The immortal group I: the points of the white chains that meet S.
    Board<M, N> immortalGroup() const {
        Board<M, N> I{};
        for (int m = 0; m < M; m++)
            for (int n = 0; n < N; n++)
                if (S[m][n] && b[m][n] == 2 && !I[m][n])
                    for (int2 q : chainOf({m, n})) I[q] = 1;
        return I;
    }
    bool adjacentTo(const std::vector<int2> &ch, const Board<M, N> &set) const {
        for (int2 p : ch)
            for (int2 q : neighbors(p))
                if (set[q]) return true;
        return false;
    }

    // Area score minus komi, on the whole board (S's stones count for white, C's for black).
    PlayResult score() const {
        int value = 0;
        for (int m = 0; m < M; m++)
            for (int n = 0; n < N; n++) {
                int2 p = {m, n};
                if (b[p] == 1) value++;
                if (b[p] == 2) value--;
                if (b[p] == 0) {
                    bool touchB = false, touchW = false;
                    for (int2 q : chainOf(p))
                        for (int2 r : neighbors(q)) touchB |= b[r] == 1, touchW |= b[r] == 2;
                    value += (int)touchB - (int)touchW;
                }
            }
        return value - Komi > 0 ? WIN : LOSS;
    }
    bool moverAhead() const { return (player == 1) == (score() == WIN); }

    // Lemma K's shape test: may player p be ko-banned at k? k is empty, every neighbour of k is an
    // opponent stone, and exactly one neighbouring chain would be captured by a p stone at k (no
    // liberty but k, and not immortal), a lone stone.
    bool shapeKo(int p, int2 k) const {
        if (b[k]) return false;
        for (int2 q : neighbors(k))
            if (b[q] != 3 - p) return false;
        RefGameMarkov g = *this;
        g.b[k] = (u8)p; // fill k: the chains left without a liberty had k as their only one
        int chains = 0, stones = 0;
        Board<M, N> seen{};
        for (int2 q : neighbors(k)) {
            if (seen[q]) continue;
            auto ch = g.chainOf(q);
            for (int2 x : ch) seen[x] = 1;
            if (g.liberties(ch) == 0 && !g.immortal(ch)) chains++, stones += (int)ch.size();
        }
        return chains == 1 && stones == 1;
    }

    // Play a move (any off-board point is a pass) for the player to move: OTHER if the game goes on, the result if it ended, the mover's loss for an illegal move
    // (the state is then left as it was).
    PlayResult play(int2 p) {
        const PlayResult curLoss = player == 1 ? LOSS : WIN;
        if (p.m < 0 || p.m >= M || p.n < 0 || p.n >= N) { // pass
            const bool ends = koP == NO_KO && !moverAhead();
            player = 3 - player, koP = NO_KO;
            return ends ? score() : OTHER;
        }
        if (b[p] || p == koP) return curLoss; // occupied (S and C points too) or ko-banned

        RefGameMarkov g = *this; // the move is made on a copy; kept if legal
        const int opp       = 3 - player;
        g.b[p]              = (u8)player;
        // The opponent chains next to p with no liberty left, except immortal ones (G1).
        std::vector<std::vector<int2>> dead;
        Board<M, N> seen{};
        for (int2 q : neighbors(p)) {
            if (g.b[q] != opp || seen[q]) continue;
            auto ch = g.chainOf(q);
            for (int2 x : ch) seen[x] = 1;
            if (g.liberties(ch) == 0 && !g.immortal(ch)) dead.push_back(ch);
        }
        // (G2): white paints the dead chains adjacent to I as it is now; the others are removed.
        const Board<M, N> I = g.immortalGroup();
        int deadStones = 0, removed = 0;
        int2 removedAt = NO_KO;
        for (auto &ch : dead) {
            const bool paint = player == 2 && g.adjacentTo(ch, I);
            deadStones += (int)ch.size();
            for (int2 x : ch) g.b[x] = paint ? 2 : 0;
            if (!paint) removed += (int)ch.size(), removedAt = ch[0];
        }
        // No suicide, unless the stone joined an immortal chain (G1).
        auto own = g.chainOf(p);
        if (g.liberties(own) == 0 && !g.immortal(own)) return curLoss;
        // Ko: exactly one stone captured and removed, the new stone alone with that point as its
        // only liberty; (G3) not when black's stone is adjacent to I.
        g.koP = NO_KO;
        if (deadStones == 1 && removed == 1) {
            int libs = 0, same = 0;
            for (int2 q : neighbors(p)) libs += g.b[q] == 0, same += g.b[q] == player;
            if (libs == 1 && same == 0) g.koP = removedAt;
        }
        if (player == 1 && g.koP != NO_KO && g.adjacentTo({p}, g.immortalGroup())) g.koP = NO_KO;
        g.player = opp;
        *this    = g;
        return OTHER;
    }

    // The overlay pi_S (see the top of the file).
    void impose() {
        for (int m = 0; m < M; m++)
            for (int n = 0; n < N; n++)
                if (S[m][n]) b[m][n] = 2;
        Board<M, N> seen{};
        std::vector<std::vector<int2>> paint;
        for (int m = 0; m < M; m++)
            for (int n = 0; n < N; n++) {
                if (b[m][n] != 1 || seen[m][n]) continue;
                auto ch = chainOf({m, n});
                for (int2 x : ch) seen[x] = 1;
                if (liberties(ch) == 0 && !immortal(ch)) paint.push_back(ch);
            }
        for (auto &ch : paint)
            for (int2 x : ch) b[x] = 2;
        if (koP != NO_KO && !shapeKo(player, koP)) koP = NO_KO;
    }

    void printCur() const {
        for (int m = 0; m < M; m++) {
            for (int n = 0; n < N; n++) printf("%c ", S[m][n] ? 'S' : C[m][n] ? 'C' : ".XO"[b[m][n]]);
            printf("\n");
        }
        printf("player %d ko %d pos %d %d\n", player, koP != NO_KO, koP.m, koP.n);
    }
};
