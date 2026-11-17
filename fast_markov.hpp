#pragma once
#include "core.hpp"
#include <bit>
#include <string>

// ============================================================================
// FastMarkov: bitmask implementation of the game for everything that plays it (the search, the
// table engine, table_verify): RefGameMarkov's game, plain (S = C = 0, the default) or painted
// (G_S, with the immortal painting white stones S and the immortal black stones C as compile-time
// masks). test_fast_markov.cpp checks it against RefGameMarkov with the same S and C, move by move,
// and the overlay. The table engine plays it on its board without the empty last row, S = the
// wall, C = the tier-2 contract stone (old/test_engine_moves.cpp: the same moves as the engine's
// former wall with an empty row behind it, on every state of 16 kinds of table). No un-moves.
//
// Domain: S's points white, C's black; every chain has a liberty except immortal ones (a white
// chain meeting S, a black chain meeting C); x player to move x {no ko, each shape ko point}.
// A state is (b, w, ko, player): black / white stone masks (bit m*N + n, S and C included),
// ko = cell index or -1, player to move 1 = black, 2 = white.
// ============================================================================
template <int M_, int N_, float Komi_, unsigned long long S_ = 0, unsigned long long C_ = 0>
struct FastMarkov {
    static constexpr int M      = M_;
    static constexpr int N      = N_;
    static constexpr int C      = M * N;
    static constexpr float Komi = Komi_;
    static_assert(C <= 64, "FastMarkov: 64-bit masks");
    static_assert(Komi != (float)(int)Komi, "FastMarkov assumes fractional komi");
    using Mask = u64;

    static constexpr Mask FULL = C == 64 ? ~0ULL : (1ULL << C) - 1;
    static constexpr Mask S    = S_; // immortal white, paints
    static constexpr Mask CB   = C_; // immortal black
    static_assert((S & ~FULL) == 0 && (CB & ~FULL) == 0 && (S & CB) == 0, "S and C: disjoint points of the board");
    static constexpr Mask colMask(int col) {
        Mask m = 0;
        for (int r = 0; r < M; r++) m |= 1ULL << (r * N + col);
        return m;
    }
    static constexpr Mask NOT_LEFT  = FULL & ~colMask(0);
    static constexpr Mask NOT_RIGHT = FULL & ~colMask(N - 1);

    struct St {
        Mask b = 0, w = 0;
        int ko = -1, player = 1;
        bool operator==(const St &) const = default;
    };

    // -------------------------------
    //           MASK BASICS
    // -------------------------------

    static Mask nbr(Mask s) { return ((s << N) | (s >> N) | ((s & NOT_RIGHT) << 1) | ((s & NOT_LEFT) >> 1)) & FULL; }
    // Cells of `set` connected (within set) to a cell of `seed`.
    static Mask fill(Mask set, Mask seed) {
        Mask a = set & seed, prev = 0;
        while (a != prev) { prev = a; a |= set & nbr(a); }
        return a;
    }
    // Stones of `stones` whose chain touches `libs`.
    static Mask withLiberty(Mask stones, Mask libs) { return fill(stones, nbr(libs)); }
    // The chains that are never captured (G1): white ones meeting S, black ones meeting C.
    static Mask immortalW(Mask w) { return fill(w, S); }
    static Mask immortalB(Mask b) { return fill(b, CB); }
    static bool legal(Mask b, Mask w) {
        Mask e = FULL & ~(b | w);
        return (w & S) == S && (b & CB) == CB && (withLiberty(b, e) | immortalB(b)) == b &&
               (withLiberty(w, e) | immortalW(w)) == w;
    }
    // Shape ko points for the player to move; o = the opponent's (capturer's) stones, oImm = its
    // immortal ones (never captured, so never a ko).
    static Mask koMask(Mask o, Mask oImm, Mask empty) {
        Mask res = 0;
        for (Mask cand = empty; cand; cand &= cand - 1) {
            Mask kb = cand & -cand, nk = nbr(kb);
            if ((nk & ~o) != 0) continue;
            Mask dead = nk & ~withLiberty(o, empty & ~kb) & ~oImm;
            if (dead == 0 || (dead & (dead - 1)) != 0) continue;
            if ((nbr(dead) & o) != 0) continue;
            res |= kb;
        }
        return res;
    }
    static Mask koPoints(const St &s) {
        Mask e = FULL & ~(s.b | s.w);
        return s.player == 1 ? koMask(s.w, immortalW(s.w), e) : koMask(s.b, immortalB(s.b), e);
    }

    // The area margin, black minus white, on the whole board: stones, plus each empty region +1
    // per cell if it touches black and -1 if it touches white.
    static int score(Mask b, Mask w) {
        const Mask e = FULL & ~(b | w);
        return std::popcount(b) - std::popcount(w) + std::popcount(fill(e, nbr(b))) - std::popcount(fill(e, nbr(w)));
    }
    static bool blackAhead(Mask b, Mask w) { return score(b, w) - Komi > 0; }

    // -------------------------------
    //         FORWARD (PLAY)
    // -------------------------------

    // Every stone move of player P on (b, w) with ko ban ko: f(b', w', ko') (true to go on). No
    // pass. Two shortcuts, same results: a move next to no opposing stone takes no liberty from any
    // chain; a move with an empty neighbour is no suicide.
    template <int P, class F>
    static void stones(Mask b, Mask w, int ko, F &&f) {
        const Mask own = P == 1 ? b : w, opp = P == 1 ? w : b, e = FULL & ~(b | w);
        const Mask oppImm = P == 1 ? immortalW(opp) : immortalB(opp); // (G1) never captured
        const Mask ownSeed = P == 1 ? CB : S;                           // (G1) a stone joining these lives
        const Mask dead0   = opp & ~withLiberty(opp, e) & ~oppImm;     // (none in a domain state)
        Mask cand = e;
        if (ko >= 0) cand &= ~(1ULL << ko);
        for (; cand; cand &= cand - 1) {
            Mask x = cand & -cand, own2 = own | x, e2 = e & ~x;
            Mask dead = (nbr(x) & opp) ? opp & ~withLiberty(opp, e2) & ~oppImm : dead0;
            // (G2) White paints the dead chains adjacent to I as it is right after the stone.
            Mask painted = 0;
            if (P == 2 && dead) {
                const Mask grp = fill(own2, S);
                for (Mask d = dead; d;) {
                    const Mask y = fill(d, d & -d);
                    d &= ~y;
                    if (nbr(y) & grp) painted |= y;
                }
            }
            Mask opp2 = opp & ~dead, e3 = e2 | (dead & ~painted);
            own2 |= painted;
            if (!(nbr(x) & e2) && (withLiberty(own2, e3) & x) == 0 && (fill(own2, ownSeed) & x) == 0) continue; // suicide
            // Ko: one stone captured and removed, the new stone alone with that point as its only
            // liberty; (G3) not when black's stone is adjacent to I.
            int k = -1;
            if (std::popcount(dead) == 1 && !painted && (nbr(x) & own) == 0 && std::popcount(nbr(x) & e3) == 1)
                k = std::countr_zero(dead);
            if (P == 1 && k >= 0 && (nbr(x) & immortalW(opp2))) k = -1;
            if (!(P == 1 ? f(own2, opp2, k) : f(opp2, own2, k))) return;
        }
    }

    // Every move from s: f(mv, result, child). mv = -1 for pass, else the cell. result is OTHER
    // (child valid), WIN / LOSS (absolute; the game ended). Illegal moves are skipped. f returns
    // false to stop early.
    template <class F>
    static void moves(const St &s, F &&f) {
        const int P = s.player, Q = 3 - P;
        // Pass: ends the game iff there is no ko and the passer is behind.
        {
            St c{s.b, s.w, -1, Q};
            bool ahead = blackAhead(s.b, s.w);
            PlayResult r = s.ko < 0 && (P == 1) != ahead ? (ahead ? WIN : LOSS) : OTHER;
            if (!f(-1, r, c)) return;
        }
        auto stone = [&](Mask b2, Mask w2, int k) { // the new stone: the one on a point empty in s
            return f(std::countr_zero((P == 1 ? b2 : w2) & ~(s.b | s.w)), OTHER, St{b2, w2, k, Q});
        };
        if (P == 1) stones<1>(s.b, s.w, s.ko, stone);
        else stones<2>(s.b, s.w, s.ko, stone);
    }

    // The overlay pi_S (RefGameMarkov::impose): S's points white, the black chains left
    // without a liberty painted white (except chains meeting C), the ko kept if it still passes
    // the shape test.
    static St overlay(const St &s) {
        St t{s.b & ~S, s.w | S, s.ko, s.player};
        const Mask e = FULL & ~(t.b | t.w), dead = t.b & ~withLiberty(t.b, e) & ~immortalB(t.b);
        t.b &= ~dead, t.w |= dead;
        if (t.ko >= 0 && !(koPoints(t) >> t.ko & 1)) t.ko = -1;
        return t;
    }

    // The board as text, a line per row after `indent`: X black, O white, * the ko point, . empty.
    static std::string text(const St &s, const char *indent = "      ") {
        std::string out;
        for (int i = 0; i < C; i++) {
            out += i % N ? " " : indent;
            out += (s.b >> i & 1) ? 'X' : (s.w >> i & 1) ? 'O' : i == s.ko ? '*' : '.';
            if (i % N == N - 1) out += '\n';
        }
        return out;
    }

    // -------------------------------
    //           CONVERSION
    // -------------------------------

    static St fromRaw(const RawState<M, N> &s) {
        St t;
        for (int i = 0; i < C; i++) {
            int v = s.board[i / N][i % N];
            if (v == 1) t.b |= 1ULL << i;
            if (v == 2) t.w |= 1ULL << i;
        }
        t.ko     = s.koP == NO_KO ? -1 : s.koP.m * N + s.koP.n;
        t.player = s.player;
        return t;
    }
    static RawState<M, N> toRaw(const St &s) {
        RawState<M, N> r{};
        for (int i = 0; i < C; i++) r.board[i / N][i % N] = (s.b >> i & 1) ? 1 : (s.w >> i & 1) ? 2 : 0;
        r.koP    = s.ko < 0 ? NO_KO : int2{s.ko / N, s.ko % N};
        r.player = s.player;
        return r;
    }
};
