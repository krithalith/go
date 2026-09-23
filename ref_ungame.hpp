#pragma once
#include "core.hpp"
#include "benson_fast.hpp"

// ============================================================================
// RefUnGame: the inverse of RefGame's move function, for the histless Markov
// game with NPass = 3, SuperKoRes = DRAW, fractional komi and optional Benson
// (UseBenson must match the game's USE_BENSON). Depends only on core.hpp and
// benson_fast.hpp; nothing here calls RefGame::play().
//
// A state is (board, koP, player, pass, koPassed) exactly as in RefGame.
//
//   unmoves(s)          every (previous state, move) that leads to the live
//                       state s with play() == OTHER
//   terminalUnmoves(b)  every (previous state, move, result) whose move ENDS
//                       the game on final board b (score after the last pass,
//                       or Benson adjudication)
//
// Forward rules being inverted (q = player who moves, p = 3 - q):
//   Pass: pass+1, koP cleared, koPassed = (pass was 0 && a ko point was set).
//     Ends the game at pass 3, or at pass 2 unless koPassed was set on the
//     pass-1 state it came from. So a live pass-1 state comes from pass 0, a
//     live pass-2 state only from (pass 1, koPassed 1).
//   Stone at x: captures every adjacent p chain left without liberties, then
//     sets koP = c exactly when it captured a single stone, at c, and x is a
//     lone stone whose only liberty is c (the "first empty neighbour"
//     recapture in RefGame reproduces the previous board in exactly that
//     case, whatever the neighbour order).
//   Benson: moves inside either colour's Benson region are illegal, and a
//     position where either side's Benson area already decides the game ends
//     the game, so it is never a live state (except the root itself).
//
// Un-move rules (no legality checks: if s is legal, so is every result):
//   Stone un-move: remove a stone x of the player NOT to move and restore any
//     subset of the empty regions next to x that border only that player's
//     stones (captured chains had no liberty but x, so they are exactly such
//     regions). A region is only restorable if the stones around it had a
//     liberty while it stood (capture shape, see captureShapeOk). The subset
//     that forms a ko shape is excluded unless s.koP names it; if s.koP is set
//     the un-move is forced: the lone capturing stone next to s.koP, with the
//     single captured stone restored.
//   Pass un-move: board unchanged, the passer is the player NOT to move.
//   The previous state's own pass/koP/koPassed is history, so every variant
//   that can exist is emitted (see variants()).
// ============================================================================
template <int M_, int N_, float Komi_, bool UseBenson_ = true>
struct RefUnGame {
    static constexpr int M          = M_;
    static constexpr int N          = N_;
    static constexpr int C          = M * N;
    static constexpr float Komi     = Komi_;
    static constexpr bool UseBenson = UseBenson_;
    static constexpr int2 PASS      = {-1, -1};
    using B                         = Board<M, N>;

    static_assert(Komi != (float)(int)Komi, "RefUnGame assumes fractional komi");

    struct RawState {
        B board{};
        int2 koP     = NO_KO;
        int player   = 1;
        int pass     = 0;
        int koPassed = 0;
        bool operator==(const RawState &) const = default;
    };
    struct UnMove {
        RawState prev;
        int2 move; // PASS for a pass
    };
    struct PreTerminal {
        RawState prev;
        int2 move;
        PlayResult result;
    };

    // -------------------------------
    //          BOARD HELPERS
    // -------------------------------

    static u8 at(const B &b, int i) { return b[i / N][i % N]; }
    static void put(B &b, int i, u8 v) { b[i / N][i % N] = v; }
    static int2 pt(int i) { return int2{i / N, i % N}; }
    static int id(int2 p) { return p.m * N + p.n; }

    static int nbrs(int i, int out[4]) {
        int m = i / N, n = i % N, c = 0;
        if (m + 1 < M) out[c++] = (m + 1) * N + n;
        if (m - 1 >= 0) out[c++] = (m - 1) * N + n;
        if (n + 1 < N) out[c++] = m * N + n + 1;
        if (n - 1 >= 0) out[c++] = m * N + n - 1;
        return c;
    }

    static bool hasStone(const B &b, int color) {
        for (int i = 0; i < C; i++)
            if (at(b, i) == color) return true;
        return false;
    }
    static bool isEmptyBoard(const B &b) { return !hasStone(b, 1) && !hasStone(b, 2); }
    static bool isRoot(const B &b, int toMove) { return toMove == 1 && isEmptyBoard(b); }

    // Does the chain through `start` have a liberty?
    static bool chainHasLiberty(const B &b, int start) {
        int col = at(b, start), stack[C], sp = 0;
        std::array<u8, C> seen{};
        stack[sp++]  = start;
        seen[start] = 1;
        while (sp) {
            int c = stack[--sp], nb[4], k = nbrs(c, nb);
            for (int j = 0; j < k; j++) {
                int v = at(b, nb[j]);
                if (v == 0) return true;
                if (v == col && !seen[nb[j]]) { seen[nb[j]] = 1; stack[sp++] = nb[j]; }
            }
        }
        return false;
    }

    // Stone at y has no same-colour neighbour and exactly one liberty, returned (else -1).
    static int loneSingleLiberty(const B &b, int y) {
        int col = at(b, y), nb[4], k = nbrs(y, nb), lib = -1, libs = 0;
        for (int j = 0; j < k; j++) {
            int v = at(b, nb[j]);
            if (v == col) return -1;
            if (v == 0) { lib = nb[j]; libs++; }
        }
        return libs == 1 ? lib : -1;
    }

    // -------------------------------
    //             BENSON
    // -------------------------------

    struct BensonInfo {
        B black{}, white{};
        int blackCnt = 0, whiteCnt = 0;
    };
    static BensonInfo benson(const B &b) {
        BensonInfo bi{};
        if constexpr (UseBenson) {
            bi.black    = bensonRegionFast(b.binGet(1));
            bi.white    = bensonRegionFast(b.binGet(2));
            bi.blackCnt = bi.black.countColor(1);
            bi.whiteCnt = bi.white.countColor(1);
        }
        return bi;
    }
    // Same thresholds as RefGame::play(); black is checked first.
    static PlayResult adjudication(const BensonInfo &bi) {
        if constexpr (!UseBenson) return OTHER;
        if (bi.blackCnt > Komi + (C - bi.blackCnt)) return WIN;
        if (bi.whiteCnt + Komi > (C - bi.whiteCnt)) return LOSS;
        return OTHER;
    }
    static bool adjudicated(const B &b) {
        if constexpr (!UseBenson) return false;
        return !adjudication(benson(b)).isOther();
    }
    static bool inBenson(const BensonInfo &bi, int x) {
        if constexpr (!UseBenson) return false;
        return bi.black[x / N][x % N] || bi.white[x / N][x % N];
    }

    // -------------------------------
    //              SCORE
    // -------------------------------

    // Same as RefGame::score(): stones, plus each empty point +1 if its region touches black and -1
    // if it touches white, minus komi.
    static PlayResult score(const B &b) {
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
        value -= Komi;
        return value > 0 ? WIN : LOSS;
    }

    // -------------------------------
    //        CAPTURE / KO SHAPE
    // -------------------------------

    // Empty regions next to x that border only `mover` stones: the candidates for chains that
    // mover's stone on x captured.
    static std::vector<std::vector<int>> captureRegions(const B &b, int x, int mover) {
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
                    if (v == 3 - mover) ok = false;
                    else if (v == 0 && !seen[z]) { seen[z] = 1; cells.push_back(z); }
                }
            }
            if (ok) res.push_back(std::move(cells));
        }
        return res;
    }

    // In the previous board pb (restored regions filled, x empty), every mover chain touching a
    // restored cell must have had a liberty -- otherwise that capture could not have been played.
    static bool captureShapeOk(const B &pb, const std::vector<int> &restored, int mover) {
        for (int c : restored) {
            int nb[4], k = nbrs(c, nb);
            for (int j = 0; j < k; j++)
                if (at(pb, nb[j]) == mover && !chainHasLiberty(pb, nb[j])) return false;
        }
        return true;
    }

    // Can (b, toMove, pass 0, koP = k) exist? The opponent just captured a single toMove stone on
    // k with a lone stone y whose only liberty is k; before that, y was empty and k was toMove.
    static bool koPointOk(const B &b, int toMove, int k) {
        if (at(b, k) != 0) return false;
        int mover = 3 - toMove, nb[4], cnt = nbrs(k, nb);
        for (int j = 0; j < cnt; j++)
            if (at(b, nb[j]) != mover) return false;
        for (int j = 0; j < cnt; j++) {
            int y = nb[j];
            if (loneSingleLiberty(b, y) != k) continue;
            B q = b;
            put(q, y, 0);
            put(q, k, (u8)toMove);
            if (!captureShapeOk(q, {k}, mover)) continue;
            if constexpr (UseBenson) {
                BensonInfo qi = benson(q);
                if (inBenson(qi, y) || !adjudication(qi).isOther()) continue;
            }
            return true;
        }
        return false;
    }
    static bool anyKoPoint(const B &b, int toMove) {
        for (int k = 0; k < C; k++)
            if (koPointOk(b, toMove, k)) return true;
        return false;
    }

    // Every live state on board pb with `toMove` to move that can have a history, excluding a ko
    // point on `notKo` (the move about to be undone can't have been played on the ko point).
    static void variants(const B &pb, int toMove, int notKo, int2 move, std::vector<UnMove> &out) {
        int other = 3 - toMove;
        bool adj  = adjudicated(pb);
        // pass 0, no ko: the previous mover left a stone (or this is the root)
        if (isRoot(pb, toMove) || (!adj && hasStone(pb, other))) out.push_back({{pb, NO_KO, toMove, 0, 0}, move});
        if (adj) return;
        // pass 0 with a ko point
        for (int k = 0; k < C; k++)
            if (k != notKo && koPointOk(pb, toMove, k)) out.push_back({{pb, pt(k), toMove, 0, 0}, move});
        // pass 1 after a plain pass by `other`: that pass came from (pb, other, pass 0, no ko)
        if (isRoot(pb, other) || hasStone(pb, toMove)) out.push_back({{pb, NO_KO, toMove, 1, 0}, move});
        // pass 1 after a ko-buffer pass by `other`
        if (anyKoPoint(pb, other)) out.push_back({{pb, NO_KO, toMove, 1, 1}, move});
        // pass 2 after a ko-buffer pass and a pass back
        if (anyKoPoint(pb, toMove)) out.push_back({{pb, NO_KO, toMove, 2, 0}, move});
    }

    // Undo `mover`'s stone on x, restoring exactly the regions in `mask`. Returns false if that
    // previous board is impossible (capture shape, Benson legality, previous board adjudicated).
    static bool undoStone(const B &b, int x, int mover, const std::vector<std::vector<int>> &regs, int mask, B &pb) {
        pb = b;
        put(pb, x, 0);
        std::vector<int> restored;
        for (size_t j = 0; j < regs.size(); j++)
            if (mask & (1 << j))
                for (int c : regs[j]) { put(pb, c, (u8)(3 - mover)); restored.push_back(c); }
        if (!captureShapeOk(pb, restored, mover)) return false;
        if constexpr (UseBenson) {
            BensonInfo pi = benson(pb);
            if (inBenson(pi, x)) return false;                                   // move was illegal
            if (!isRoot(pb, mover) && !adjudication(pi).isOther()) return false; // game had already ended
        }
        return true;
    }

    // mask restores exactly one single-cell region c, and x is a lone stone with only liberty c:
    // the forward move would have set koP = c.
    static int koOf(const B &b, int x, const std::vector<std::vector<int>> &regs, int mask) {
        if (__builtin_popcount(mask) != 1) return -1;
        const auto &r = regs[__builtin_ctz(mask)];
        if (r.size() != 1) return -1;
        return loneSingleLiberty(b, x) == r[0] ? r[0] : -1;
    }

    // -------------------------------
    //             UN-MOVES
    // -------------------------------

    static std::vector<UnMove> unmoves(const RawState &s) {
        std::vector<UnMove> res;
        const B &b = s.board;
        int q      = 3 - s.player; // made the last move

        if (s.pass > 0) {
            if (s.koP != NO_KO) return res;
            if (s.pass == 1 && !s.koPassed) res.push_back({{b, NO_KO, q, 0, 0}, PASS});
            if (s.pass == 1 && s.koPassed)
                for (int k = 0; k < C; k++)
                    if (koPointOk(b, q, k)) res.push_back({{b, pt(k), q, 0, 0}, PASS});
            if (s.pass == 2 && !s.koPassed) res.push_back({{b, NO_KO, q, 1, 1}, PASS});
            return res;
        }
        if (s.koPassed) return res;

        B pb;
        for (int x = 0; x < C; x++) {
            if (at(b, x) != q) continue;
            auto regs = captureRegions(b, x, q);
            for (int mask = 0; mask < (1 << regs.size()); mask++) {
                int ko = koOf(b, x, regs, mask);
                if (s.koP == NO_KO ? ko >= 0 : ko != id(s.koP)) continue; // ko must match exactly
                if (!undoStone(b, x, q, regs, mask, pb)) continue;
                variants(pb, q, x, pt(x), res);
            }
        }
        return res;
    }

    // Every move that ends the game on final board b (which must be a legal board).
    static std::vector<PreTerminal> terminalUnmoves(const B &b) {
        std::vector<PreTerminal> res;
        std::vector<UnMove> tmp;
        PlayResult adj = UseBenson ? adjudication(benson(b)) : OTHER;

        if (adj.isOther()) {
            // Score endings. 2nd pass from (pass 1, koPassed 0); 3rd pass from pass 2.
            PlayResult sc = score(b);
            for (int a = 1; a <= 2; a++) {
                if (isRoot(b, 3 - a) || hasStone(b, a)) res.push_back({{b, NO_KO, a, 1, 0}, PASS, sc});
                if (anyKoPoint(b, a)) res.push_back({{b, NO_KO, a, 2, 0}, PASS, sc});
            }
            return res;
        }

        // Benson endings: a stone move that makes the board adjudicated (any capture set; the ko
        // detection is irrelevant since the game ends).
        B pb;
        for (int q = 1; q <= 2; q++) {
            for (int x = 0; x < C; x++) {
                if (at(b, x) != q) continue;
                auto regs = captureRegions(b, x, q);
                for (int mask = 0; mask < (1 << regs.size()); mask++) {
                    if (!undoStone(b, x, q, regs, mask, pb)) continue;
                    tmp.clear();
                    variants(pb, q, x, pt(x), tmp);
                    for (auto &u : tmp) res.push_back({u.prev, u.move, adj});
                }
            }
        }
        // Degenerate: komi so large that even the empty board is decided; the root's pass ends it.
        if (isEmptyBoard(b)) res.push_back({{b, NO_KO, 1, 0, 0}, PASS, adj});
        return res;
    }
};