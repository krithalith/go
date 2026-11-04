#pragma once
#include "core.hpp"
#include "benson_fast.hpp"

// TODO: Add superko variants.
template <int M_ = 2, int N_ = M_, float Komi_ = 0.5f, int NPass = 3, PlayResult SuperKoRes_ = DRAW, bool UseHist = true>
struct RefGame {
    static constexpr int M      = M_;
    static constexpr int N      = N_;
    static constexpr float Komi = Komi_;
    static constexpr PlayResult SuperKoRes = SuperKoRes_;
    Board<M, N> b{}, bensonBlack{}, bensonWhite{};
    int player = 1;
    int pass   = 0;
    int2 koP   = NO_KO;
    // NPass==3 only: true iff this is a pass==1 state whose pass was made while a ko ban was
    // active. Decides whether a 2nd consecutive pass ends the game (bit false) or not (bit true).
    // Replaces the old hist.back().koP lookup, so the rule no longer depends on history and a
    // histless game (or a hist-cleared re-search) plays the exact same game. Always false when
    // pass != 1.
    int koPassed = 0;
    std::vector<RefGame<M, N, Komi, NPass, SuperKoRes, false>> hist{};
    int bensonBlackCnt = 0;
    int bensonWhiteCnt = 0;

    auto this_histless() const {
        return RefGame<M, N, Komi, NPass, SuperKoRes, false>{
            .b = b, .player = player, .pass = pass, .koP = koP, .koPassed = koPassed};
    }

    RawState<M, N> raw() const { return RawState<M, N>{b, koP, player, pass, koPassed}; }

    // Game in state s with an empty history. Benson regions depend only on the board (each colour's
    // is computed from that colour's stones alone and is stable under the opponent's moves), so
    // recomputing both reproduces what forward play would carry at this point.
    static RefGame fromRaw(const RawState<M, N> &s) {
        RefGame g{};
        g.b        = s.board;
        g.player   = s.player;
        g.pass     = s.pass;
        g.koP      = s.koP;
        g.koPassed = s.koPassed;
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

    int reaches(int2 p, int tarC) { // Check if point reaches color. Auto-captures if color 0 is not reached!
        Board<M, N> visited{};
        visited[p] = 1;
        std::vector<int2> extent{p};
        int frontier = 0;
        auto curC    = b[p];

        if (curC == tarC) return 1;

        while (1) {
            int curSize = extent.size();
            if (frontier == curSize) break;
            for (int i = frontier; i < curSize; i++) {
                for (auto np : neighbors(extent[i])) {
                    if (b[np] == tarC) return 1;
                    if (b[np] == curC && !visited[np]) {
                        visited[np] = 1;
                        extent.push_back(np);
                    }
                }
            }
            frontier = curSize;
        }

        if (tarC == 0)
            for (auto np : extent) b[np] = 0; // Auto-capture when no libs.

        return 0;
    }

    // Scoring never depends on history -- it's a pure function of the
    // current board -- so it always returns depth 0 (the WIN/DRAW/LOSS
    // globals it returns already carry depth 0 by construction).
    PlayResult score() {
        float value = 0;
        int2 p      = {0, 0};
        for (p.m = 0; p.m < M; p.m++) {
            for (p.n = 0; p.n < N; p.n++) {
                if (b[p] == 1) value++;
                if (b[p] == 2) value--;
                if (b[p] == 0) value += reaches(p, 1) - reaches(p, 2); // TODO: inefficient.
            }
        }

        value -= Komi; // Komi is for white so counts negative for black!
        if (value == 0) return DRAW;
        return (value > 0 ? WIN : LOSS);
    }

    // Play move for current player with optional ko check.
    // TODO: Add notion of unperturbed game.
    // TODO: History only extended for valid moves with no result (OTHER).
    PlayResult play(int2 p, int checkKo = 1) {
        auto orig_histless = this_histless();
        auto curLoss       = player == 1 ? LOSS : WIN;

        if (p.m < 0 || p.m >= M || p.n < 0 || p.n >= N) { // Any out-of-board play is pass.
            koPassed = (pass == 0 && koP != NO_KO); // Only a streak-starting pass can set it.
            player = 3 - player;
            pass += 1;
            koP = NO_KO;
        } else if (b[p] || (p == koP)) {
            return curLoss; // Disallow play on stone or ko spot, game unperturbed.
        } else if (USE_BENSON && (bensonWhite[p] || bensonBlack[p])) {
            return curLoss; // Disallow play in benson region.
        } else {
            b[p] = player;
            for (auto np : neighbors(p))
                if (b[np] == 3 - player) reaches(np, 0); // Capture opponent chains.
            if (!reaches(p, 0)) return curLoss;          // Ban suicide, game may be perturbed!

            player   = 3 - player;
            pass     = 0;
            koP      = NO_KO;
            koPassed = 0;

            if (checkKo) { // Recognize ko (naive): empty space when played WOULD give board repetition.
                for (auto np : neighbors(p)) {
                    if (b[np] == 0) {
                        auto gameCopy = this_histless();
                        gameCopy.play(np, 0); // Do not check ko to avoid recursion.
                        if (gameCopy.b == orig_histless.b) koP = np;
                        break;
                    }
                }
            }
        }

        // Detect superko and adjudicate. Walk hist from the most recently
        // pushed entry backwards (rbegin -> rend), not front-to-back: the
        // most recent entry is the shallowest possible match, so it must
        // get the shallowest depth. Depth is 1-based and counts array
        // positions back from the end, NOT plies -- an immediate
        // repetition against hist.back() (the last recorded state) is
        // depth 1, never depth 0. Depth 0 is reserved for a result that
        // holds unconditionally, with no history dependence at all (e.g.
        // score()'s result, or the curLoss returned above for an
        // ordinary illegal move); a history-matched result always
        // depends on exactly how far back that match was found, so it
        // can never legitimately claim depth 0.
        for (auto it = hist.rbegin(); it != hist.rend(); ++it) {
            auto &h = *it;
            if (b == h.b && player == h.player && pass == h.pass && koP == h.koP && koPassed == h.koPassed) {
                int depth       = static_cast<int>(it - hist.rbegin()) + 1;
                auto resultKind = SuperKoRes.isOther() ? curLoss.kind : SuperKoRes.kind;
                return PlayResult(resultKind, depth);
            }
        }

        if (pass == NPass) return score(); // N-pass game end.
        // 2-pass game end for 3-pass game when no ko reason: the pass==1 state we just passed
        // from records whether its own pass was made under a ko ban.
        if (NPass == 3 && pass == 2 && !orig_histless.koPassed) return score();

        // Now try benson evaluation.
        if constexpr (USE_BENSON) {
            if (player == 1) { // white just played
                auto binWhite  = b.binGet(2);
                bensonWhite    = bensonRegionFast(binWhite);
                bensonWhiteCnt = bensonWhite.countColor(1);
            } else { // Black just played
                auto binBlack  = b.binGet(1);
                bensonBlack    = bensonRegionFast(binBlack);
                bensonBlackCnt = bensonBlack.countColor(1);
            }
            if (bensonBlackCnt > Komi + (M * N - bensonBlackCnt)) return WIN;
            if (bensonWhiteCnt + Komi > (M * N - bensonWhiteCnt)) return LOSS;
            // TODO: Hack: Speculative results for specific boards.
            // if (M == 3 && N == 4 && bensonBlackCnt > 6) return WIN;
            // if (M == 4 && N == 4 && bensonBlackCnt > 8) return WIN;
        }

        if (UseHist) hist.push_back(orig_histless);

        return OTHER;
    }

    void printCur() const {
        for (int m = 0; m < M; m++) {
            for (int n = 0; n < N; n++) printf("%d ", b[m][n]);
            printf("\n");
        }
        printf("player %d pass %d ko %d pos %d %d koPassed %d\n", player, pass, koP != NO_KO, koP.m, koP.n,
               koPassed);
    }

    void print() const {
        for (auto &h : hist) h.print();
        printCur();
    }
};