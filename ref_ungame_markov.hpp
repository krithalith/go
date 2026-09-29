#pragma once
#include "core.hpp"
#include "benson_fast.hpp"

// ============================================================================
// RefUnGameMarkov: the inverse of RefGameMarkov::play(). Depends only on
// core.hpp and benson_fast.hpp; nothing here calls play().
//
// DOMAIN. Every (board, player, koP) with a legal board (every chain has a
// liberty) and koP either NO_KO or a SHAPE ko point for the player to move
// (shapeKoOk below; the same set ko_stats.cpp counts). No reachability or
// history conditions at all: play() maps domain states to domain states, and
//   unmoves(s) == { (p, move) : p in domain, p.play(move) == OTHER and gives s }
// exactly, for every s in the domain. This is what a dense retrograde solver
// over the whole domain needs. (States nobody can reach just have no, or
// only unreachable, predecessors.)
//
// Forward rules being inverted (q = player who moves, p = 3 - q):
//   Pass: koP cleared, player switches. Ends the game (not an edge) iff the
//     board is Benson-adjudicated, or there was no ko and q was behind.
//   Stone at x: illegal on a stone, on koP, or (USE_BENSON) inside either
//     Benson region of the previous board. Captures every adjacent p chain
//     left without liberties; suicide is illegal. Sets koP = c iff exactly one
//     stone was captured, on c, and x is a lone stone whose only liberty is c.
//   Benson (after either move): the mover's region is recomputed from the new
//     board, the other colour's is the previous state's (recomputed from its
//     board by fromRaw); black is checked first. An adjudicated move ends the
//     game and is not an edge.
//
// Un-moves of s = (b, koP, p), q = 3 - p:
//   Pass (koP must be NO_KO): from (b, NO_KO, q) if q is ahead on b, and from
//     (b, k, q) for every shape ko point k of q on b.
//   Stone: remove a q stone x and restore any subset of the empty regions
//     next to x that border only q stones (a captured chain leaves exactly
//     such a region). The previous board must be legal. The restoration that
//     forms a ko shape happens iff s.koP names it. Previous koP: NO_KO or any
//     shape ko point of q on the previous board except x.
//   Plus the Benson conditions above, evaluated exactly as play() does.
// ============================================================================
template <int M_, int N_, float Komi_>
struct RefUnGameMarkov {
    static constexpr int M      = M_;
    static constexpr int N      = N_;
    static constexpr int C      = M * N;
    static constexpr float Komi = Komi_;
    using B                     = Board<M, N>;
    using RawState              = ::RawState<M, N>;

    static_assert(Komi != (float)(int)Komi, "RefUnGameMarkov assumes fractional komi");

    struct UnMove {
        RawState prev; // pass = koPassed = 0 always
        int2 move;     // PASS for a pass
    };

    // -------------------------------
    //          BOARD HELPERS
    // -------------------------------

    static u8 at(const B &b, int i) { return b[i / N][i % N]; }
    static void put(B &b, int i, u8 v) { b[i / N][i % N] = v; }
    static int2 pt(int i) { return int2{i / N, i % N}; }
    static int id(int2 p) { return p.m * N + p.n; }
    static RawState state(const B &b, int ko, int player) { return RawState{b, ko < 0 ? NO_KO : pt(ko), player, 0, 0}; }

    static int nbrs(int i, int out[4]) {
        int m = i / N, n = i % N, c = 0;
        if (m + 1 < M) out[c++] = (m + 1) * N + n;
        if (m - 1 >= 0) out[c++] = (m - 1) * N + n;
        if (n + 1 < N) out[c++] = m * N + n + 1;
        if (n - 1 >= 0) out[c++] = m * N + n - 1;
        return c;
    }

    // Does the chain through `start` have a liberty other than `notLib`?
    static bool chainHasLiberty(const B &b, int start, int notLib = -1) {
        int col = at(b, start), stack[C], sp = 0;
        std::array<u8, C> seen{};
        stack[sp++] = start;
        seen[start] = 1;
        while (sp) {
            int c = stack[--sp], nb[4], k = nbrs(c, nb);
            for (int j = 0; j < k; j++) {
                int v = at(b, nb[j]);
                if (v == 0 && nb[j] != notLib) return true;
                if (v == col && !seen[nb[j]]) { seen[nb[j]] = 1; stack[sp++] = nb[j]; }
            }
        }
        return false;
    }

    static bool legalBoard(const B &b) {
        for (int i = 0; i < C; i++)
            if (at(b, i) && !chainHasLiberty(b, i)) return false;
        return true;
    }

    // Shape ko point: k empty, all neighbours are opponent (q = 3 - toMove) stones, and exactly one
    // neighbour chain has no liberty besides k -- a lone stone (the capturer). Every other q chain
    // next to k has another liberty, so the previous board (capturer's point empty, toMove on k)
    // was legal.
    static bool shapeKoOk(const B &b, int toMove, int k) {
        if (at(b, k) != 0) return false;
        int q = 3 - toMove, nb[4], cnt = nbrs(k, nb), dead = -1, deadCnt = 0;
        for (int j = 0; j < cnt; j++) {
            if (at(b, nb[j]) != q) return false;
            if (!chainHasLiberty(b, nb[j], k)) { dead = nb[j]; deadCnt++; }
        }
        if (deadCnt != 1) return false;
        int nb2[4], c2 = nbrs(dead, nb2);
        for (int j = 0; j < c2; j++)
            if (at(b, nb2[j]) == q) return false; // capturer must be a lone stone
        return true;
    }
    static std::vector<int> shapeKoPoints(const B &b, int toMove) {
        std::vector<int> r;
        for (int k = 0; k < C; k++)
            if (shapeKoOk(b, toMove, k)) r.push_back(k);
        return r;
    }

    // -------------------------------
    //          BENSON / SCORE
    // -------------------------------

    struct BensonInfo {
        B black{}, white{};
        int blackCnt = 0, whiteCnt = 0;
    };
    static BensonInfo benson(const B &b) {
        BensonInfo bi{};
        if constexpr (USE_BENSON) {
            bi.black    = bensonRegionFast(b.binGet(1));
            bi.white    = bensonRegionFast(b.binGet(2));
            bi.blackCnt = bi.black.countColor(1);
            bi.whiteCnt = bi.white.countColor(1);
        }
        return bi;
    }
    // play()'s check after a move: black first, then white.
    static bool adjudicates(int blackCnt, int whiteCnt) {
        if constexpr (!USE_BENSON) return false;
        return blackCnt > Komi + (C - blackCnt) || whiteCnt + Komi > (C - whiteCnt);
    }
    static bool inBenson(const BensonInfo &bi, int x) {
        if constexpr (!USE_BENSON) return false;
        return bi.black[x / N][x % N] || bi.white[x / N][x % N];
    }

    // Area score minus komi > 0, i.e. black ahead (same as RefGameMarkov::score()).
    static bool blackAhead(const B &b) {
        float value = 0;
        std::array<int8_t, C> reg{};
        reg.fill(-1);
        std::vector<std::pair<bool, bool>> touch;
        for (int i = 0; i < C; i++) {
            int v = at(b, i);
            if (v == 1) value++;
            else if (v == 2) value--;
            else {
                if (reg[i] < 0) {
                    int r = (int)touch.size(), stack[C], sp = 0;
                    bool tb = false, tw = false;
                    touch.push_back({false, false});
                    stack[sp++] = i;
                    reg[i]      = (int8_t)r;
                    while (sp) {
                        int c = stack[--sp], nb[4], k = nbrs(c, nb);
                        for (int j = 0; j < k; j++) {
                            int w = at(b, nb[j]);
                            if (w == 1) tb = true;
                            else if (w == 2) tw = true;
                            else if (reg[nb[j]] < 0) { reg[nb[j]] = (int8_t)r; stack[sp++] = nb[j]; }
                        }
                    }
                    touch[r] = {tb, tw};
                }
                value += (touch[reg[i]].first ? 1 : 0) - (touch[reg[i]].second ? 1 : 0);
            }
        }
        return value - Komi > 0;
    }

    // -------------------------------
    //         CAPTURE REGIONS
    // -------------------------------

    // Empty regions next to x that border only q stones: the candidates for chains q's stone on x
    // captured.
    static std::vector<std::vector<int>> captureRegions(const B &b, int x, int q) {
        std::vector<std::vector<int>> res;
        std::array<u8, C> seen{};
        int nb[4], k = nbrs(x, nb);
        for (int j = 0; j < k; j++) {
            int y = nb[j];
            if (at(b, y) != 0 || seen[y]) continue;
            std::vector<int> cells{y};
            seen[y] = 1;
            bool ok = true;
            for (size_t h = 0; h < cells.size(); h++) {
                int nb2[4], k2 = nbrs(cells[h], nb2);
                for (int t = 0; t < k2; t++) {
                    int z = nb2[t], v = at(b, z);
                    if (v == 3 - q) ok = false;
                    else if (v == 0 && !seen[z]) { seen[z] = 1; cells.push_back(z); }
                }
            }
            if (ok) res.push_back(std::move(cells));
        }
        return res;
    }

    // -------------------------------
    //             UN-MOVES
    // -------------------------------

    // s must be in the domain.
    static std::vector<UnMove> unmoves(const RawState &s) {
        std::vector<UnMove> res;
        const B &b    = s.board;
        const int p   = s.player, q = 3 - p; // q made the last move
        const int sKo = s.koP == NO_KO ? -1 : id(s.koP);
        BensonInfo bi = benson(b);

        // Pass by q: board unchanged, so every Benson region is the one of b.
        if (sKo < 0 && !adjudicates(bi.blackCnt, bi.whiteCnt)) {
            if ((q == 1) == blackAhead(b)) res.push_back({state(b, -1, q), PASS});
            for (int k : shapeKoPoints(b, q)) res.push_back({state(b, k, q), PASS});
        }

        // Stone by q on x.
        for (int x = 0; x < C; x++) {
            if (at(b, x) != q) continue;
            auto regs = captureRegions(b, x, q);
            for (int mask = 0; mask < (1 << regs.size()); mask++) {
                // Ko shape of this capture: exactly one single-cell region c, x lone with only liberty c.
                int ko = -1;
                if (__builtin_popcount(mask) == 1) {
                    const auto &r = regs[__builtin_ctz(mask)];
                    if (r.size() == 1) {
                        int nb[4], k = nbrs(x, nb), libs = 0, same = 0;
                        for (int j = 0; j < k; j++) { libs += at(b, nb[j]) == 0; same += at(b, nb[j]) == q; }
                        if (libs == 1 && same == 0) ko = r[0];
                    }
                }
                if (ko != sKo) continue;

                B pb = b;
                put(pb, x, 0);
                for (size_t j = 0; j < regs.size(); j++)
                    if (mask & (1 << j))
                        for (int c : regs[j]) put(pb, c, (u8)p);
                if (!legalBoard(pb)) continue;
                if constexpr (USE_BENSON) {
                    BensonInfo pi = benson(pb);
                    if (inBenson(pi, x)) continue; // the move was illegal
                    // After q's move: q's count from b, p's carried over from pb.
                    int bc = q == 1 ? bi.blackCnt : pi.blackCnt;
                    int wc = q == 2 ? bi.whiteCnt : pi.whiteCnt;
                    if (adjudicates(bc, wc)) continue; // the move ended the game
                }
                res.push_back({state(pb, -1, q), pt(x)});
                for (int k : shapeKoPoints(pb, q))
                    if (k != x) res.push_back({state(pb, k, q), pt(x)});
            }
        }
        return res;
    }
};
