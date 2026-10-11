#pragma once
#include "core.hpp"
#include "benson_fast.hpp"

// ============================================================================
// FastMarkov: bitmask implementation of RefGameMarkov's moves and of their
// inverse, the un-moves, for the solvers. RefGameMarkov stays the readable
// definition; test_fast_markov.cpp checks moves() against it and unmoves() as
// the exact inverse of the moves.
//
// Domain: every legal board (each chain has a liberty) x player to move x
// {no ko, each shape ko point}. A shape ko point k for the player to move: k is
// empty, all its neighbours are the opponent's stones, and exactly one
// neighbouring chain has no liberty but k, and that chain is a lone stone.
//
// A state is (b, w, ko, player): black / white stone masks (bit m*N + n),
// ko = cell index or -1, player to move 1 = black, 2 = white.
//
// Benson: bensonRegionFast() depends only on one colour's stones, so it is
// tabulated once for every stone mask (2^C entries of 32 bits, 128 MB for
// 5x5, built in parallel on first use if compiled with OpenMP). Region and
// count lookups are then one memory access each.
// ============================================================================
template <int M_, int N_, float Komi_>
struct FastMarkov {
    static constexpr int M      = M_;
    static constexpr int N      = N_;
    static constexpr int C      = M * N;
    static constexpr float Komi = Komi_;
    static_assert(C <= 30, "FastMarkov: 32-bit masks");
    static_assert(Komi != (float)(int)Komi, "FastMarkov assumes fractional komi");
    using Mask = u32;

    static constexpr Mask FULL = (1u << C) - 1;
    static constexpr Mask colMask(int col) {
        Mask m = 0;
        for (int r = 0; r < M; r++) m |= 1u << (r * N + col);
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
    static bool legal(Mask b, Mask w) {
        Mask e = FULL & ~(b | w);
        return withLiberty(b, e) == b && withLiberty(w, e) == w;
    }
    // Shape ko points for the player to move; o = the opponent's (capturer's) stones.
    static Mask koMask(Mask o, Mask empty) {
        Mask res = 0;
        for (Mask cand = empty; cand; cand &= cand - 1) {
            Mask kb = cand & -cand, nk = nbr(kb);
            if ((nk & ~o) != 0) continue;
            Mask dead = nk & ~withLiberty(o, empty & ~kb);
            if (dead == 0 || (dead & (dead - 1)) != 0) continue;
            if ((nbr(dead) & o) != 0) continue;
            res |= kb;
        }
        return res;
    }
    static Mask koPoints(const St &s) {
        Mask e = FULL & ~(s.b | s.w);
        return koMask(s.player == 1 ? s.w : s.b, e);
    }

    // Area score minus komi > 0: stones, plus each empty region +1 per cell if it touches black
    // and -1 if it touches white.
    static bool blackAhead(Mask b, Mask w) {
        Mask e = FULL & ~(b | w);
        int v  = __builtin_popcount(b) - __builtin_popcount(w) + __builtin_popcount(fill(e, nbr(b))) -
                __builtin_popcount(fill(e, nbr(w)));
        return v - Komi > 0;
    }

    // -------------------------------
    //             BENSON
    // -------------------------------

    static const std::vector<Mask> &bensonTable() {
        static const std::vector<Mask> table = [] {
            std::vector<Mask> t;
            if constexpr (USE_BENSON) {
                t.resize((size_t)FULL + 1);
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic, 4096)
#endif
                for (long long m = 0; m <= (long long)FULL; m++) {
                    Board<M, N> bd{};
                    for (int i = 0; i < C; i++) bd[i / N][i % N] = (m >> i) & 1;
                    Board<M, N> r = bensonRegionFast(bd);
                    Mask out      = 0;
                    for (int i = 0; i < C; i++)
                        if (r[i / N][i % N]) out |= 1u << i;
                    t[m] = out;
                }
            }
            return t;
        }();
        return table;
    }
    static Mask benson(Mask stones) {
        if constexpr (!USE_BENSON) return 0;
        return bensonTable()[stones];
    }
    // play()'s check after a move: black first, then white. Returns 1 / -1 (black wins / loses) or 0.
    static int adjudicate(int bc, int wc) {
        if constexpr (!USE_BENSON) return 0;
        if (bc > Komi + (C - bc)) return 1;
        if (wc + Komi > (C - wc)) return -1;
        return 0;
    }

    // -------------------------------
    //         FORWARD (PLAY)
    // -------------------------------

    // Every move from s: f(mv, result, child). mv = -1 for pass, else the cell. result is OTHER
    // (child valid), WIN / LOSS (absolute; the game ended). Illegal moves are skipped. f returns
    // false to stop early.
    template <class F>
    static void moves(const St &s, F &&f) {
        const int P = s.player, Q = 3 - P;
        const Mask own = P == 1 ? s.b : s.w, opp = P == 1 ? s.w : s.b, e = FULL & ~(s.b | s.w);
        [[maybe_unused]] Mask bb = 0, bw = 0;
        [[maybe_unused]] int bc = 0, wc = 0;
        if constexpr (USE_BENSON) {
            bb = benson(s.b), bw = benson(s.w);
            bc = __builtin_popcount(bb), wc = __builtin_popcount(bw);
        }

        // Pass: Benson adjudication first (board unchanged), then it ends iff no ko and the passer
        // is behind.
        {
            St c{s.b, s.w, -1, Q};
            int adj = adjudicate(bc, wc);
            if (adj) {
                if (!f(-1, adj > 0 ? WIN : LOSS, c)) return;
            } else if (s.ko < 0 && (P == 1) != blackAhead(s.b, s.w)) {
                if (!f(-1, blackAhead(s.b, s.w) ? WIN : LOSS, c)) return;
            } else {
                if (!f(-1, OTHER, c)) return;
            }
        }

        Mask cand = e;
        if (s.ko >= 0) cand &= ~(1u << s.ko);
        if constexpr (USE_BENSON) cand &= ~(bb | bw);
        for (; cand; cand &= cand - 1) {
            Mask x = cand & -cand, own2 = own | x, e2 = e & ~x;
            Mask dead = opp & ~withLiberty(opp, e2);
            Mask opp2 = opp & ~dead, e3 = e2 | dead;
            if ((withLiberty(own2, e3) & x) == 0) continue; // suicide
            int ko = -1;
            if (__builtin_popcount(dead) == 1 && (nbr(x) & own) == 0 && __builtin_popcount(nbr(x) & e3) == 1)
                ko = __builtin_ctz(dead);
            St c = P == 1 ? St{own2, opp2, ko, Q} : St{opp2, own2, ko, Q};
            PlayResult r = OTHER;
            if constexpr (USE_BENSON) {
                // Mover's region from the new board, the opponent's carried over from s.
                int nb = P == 1 ? __builtin_popcount(benson(own2)) : bc;
                int nw = P == 2 ? __builtin_popcount(benson(own2)) : wc;
                int adj = adjudicate(nb, nw);
                if (adj) r = adj > 0 ? WIN : LOSS;
            }
            if (!f(__builtin_ctz(x), r, c)) return;
        }
    }

    // -------------------------------
    //        BACKWARD (UN-MOVES)
    // -------------------------------

    // Every (prev, mv) with prev in the domain and prev --mv--> s a non-ending move: f(prev, mv).
    template <class F>
    static void unmoves(const St &s, F &&f) {
        const int P = s.player, Q = 3 - P; // Q made the last move
        const Mask qs = Q == 1 ? s.b : s.w, ps = Q == 1 ? s.w : s.b, e = FULL & ~(s.b | s.w);
        [[maybe_unused]] int bc = 0, wc = 0, qc = 0;
        if constexpr (USE_BENSON) {
            bc = __builtin_popcount(benson(s.b)), wc = __builtin_popcount(benson(s.w));
            qc = Q == 1 ? bc : wc;
        }

        // Pass by Q (board unchanged).
        if (s.ko < 0 && !adjudicate(bc, wc)) {
            if ((Q == 1) == blackAhead(s.b, s.w)) f(St{s.b, s.w, -1, Q}, -1);
            for (Mask k = koMask(ps, e); k; k &= k - 1) f(St{s.b, s.w, __builtin_ctz(k), Q}, -1);
        }

        // Stone by Q on x.
        for (Mask xs = qs; xs; xs &= xs - 1) {
            Mask x = xs & -xs, nx = nbr(x);
            // Empty regions next to x bordering only Q stones.
            Mask regs[4];
            int nr = 0;
            for (Mask t = nx & e; t; t &= t - 1) {
                Mask r = fill(e, t & -t);
                bool dup = false;
                for (int j = 0; j < nr && !dup; j++) dup = regs[j] == r;
                if (dup || (nbr(r) & ps)) continue;
                regs[nr++] = r;
            }
            bool loneAtari = (nx & qs) == 0 && __builtin_popcount(nx & e) == 1;
            for (int mask = 0; mask < (1 << nr); mask++) {
                Mask restored = 0;
                for (int j = 0; j < nr; j++)
                    if (mask >> j & 1) restored |= regs[j];
                int ko = (loneAtari && __builtin_popcount(restored) == 1) ? __builtin_ctz(restored) : -1;
                if (ko != s.ko) continue;
                Mask pq = qs & ~x, pp = ps | restored;
                if (!legal(pp, pq)) continue;
                if constexpr (USE_BENSON) {
                    Mask rp = benson(pp), rq = benson(pq);
                    if ((rp | rq) & x) continue; // the move was illegal
                    int pc = __builtin_popcount(rp);
                    if (adjudicate(Q == 1 ? qc : pc, Q == 2 ? qc : pc)) continue; // the move ended the game
                }
                Mask pb = Q == 1 ? pq : pp, pw = Q == 1 ? pp : pq;
                int xi  = __builtin_ctz(x);
                f(St{pb, pw, -1, Q}, xi);
                Mask pe = FULL & ~(pb | pw);
                for (Mask k = koMask(pp, pe) & ~x; k; k &= k - 1) f(St{pb, pw, __builtin_ctz(k), Q}, xi);
            }
        }
    }

    // -------------------------------
    //           CONVERSION
    // -------------------------------

    static St fromRaw(const RawState<M, N> &s) {
        St t;
        for (int i = 0; i < C; i++) {
            int v = s.board[i / N][i % N];
            if (v == 1) t.b |= 1u << i;
            if (v == 2) t.w |= 1u << i;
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
