#pragma once
#include "core.hpp"

template <typename GameType>
struct RefSearch {
    static constexpr int M = GameType::M;
    static constexpr int N = GameType::N;
    static constexpr float Komi = GameType::Komi;

    // -------------------------------
    //             CACHE
    // -------------------------------

    // TODO: Hack: this ref search does not check the koPassed bit. Maybe ok maybe not.
    struct MyRawState {
        Board<M, N> board;
        int2 koP;
        int player;
        int pass;

        bool operator==(const MyRawState &) const = default;
    };

    struct MyRawStateHash { // std::unordered_set is raw ass.
        std::size_t operator()(const MyRawState &s) const noexcept {
            std::size_t h = 0;

            auto combine = [&h](std::size_t x) noexcept { h ^= x + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2); };

            for (const auto &row : s.board) {
                for (u8 cell : row) { combine(cell); }
            }

            combine(static_cast<std::size_t>(s.koP.m));
            combine(static_cast<std::size_t>(s.koP.n));
            combine(static_cast<std::size_t>(s.player));
            combine(static_cast<std::size_t>(s.pass));

            return h;
        }
    };

    std::unordered_set<MyRawState, MyRawStateHash> knownWin{};
    std::unordered_set<MyRawState, MyRawStateHash> knownLoss{};
    std::unordered_set<MyRawState, MyRawStateHash> knownDraw{};

    // -------------------------------
    //             SYMMETRY
    // -------------------------------

    static Board<M, N> flipRowsB(const Board<M, N> &b) {
        Board<M, N> out{};
        for (int m = 0; m < M; m++)
            for (int n = 0; n < N; n++) out[m][n] = b[M - 1 - m][n];
        return out;
    }
    static Board<M, N> flipColsB(const Board<M, N> &b) {
        Board<M, N> out{};
        for (int m = 0; m < M; m++)
            for (int n = 0; n < N; n++) out[m][n] = b[m][N - 1 - n];
        return out;
    }
    static Board<N, M> transposeB(const Board<M, N> &b) {
        Board<N, M> out{};
        for (int m = 0; m < M; m++)
            for (int n = 0; n < N; n++) out[n][m] = b[m][n];
        return out;
    }
    static int2 flipRowsKo(int2 p) { return (p == NO_KO) ? NO_KO : int2{M - 1 - p.m, p.n}; }
    static int2 flipColsKo(int2 p) { return (p == NO_KO) ? NO_KO : int2{p.m, N - 1 - p.n}; }
    static int2 transposeKo(int2 p) { return (p == NO_KO) ? NO_KO : int2{p.n, p.m}; }
    static MyRawState flipRowsS(const MyRawState &s) {
        return MyRawState{flipRowsB(s.board), flipRowsKo(s.koP), s.player, s.pass};
    }
    static MyRawState flipColsS(const MyRawState &s) {
        return MyRawState{flipColsB(s.board), flipColsKo(s.koP), s.player, s.pass};
    }
    static MyRawState transposeS(const MyRawState &s) {
        return MyRawState{transposeB(s.board), transposeKo(s.koP), s.player, s.pass};
    }

    PlayResult symmetricCacheCheck(const MyRawState &s) const {
        auto tryState = [&](const MyRawState &v) -> PlayResult {
            if (knownWin.contains(v)) return WIN;
            if (knownLoss.contains(v)) return LOSS;
            if (knownDraw.contains(v)) return DRAW;
            return OTHER;
        };

        if (auto r = tryState(s); !r.isOther()) return r;
        MyRawState fr = flipRowsS(s);
        if (auto r = tryState(fr); !r.isOther()) return r;
        MyRawState fc = flipColsS(s);
        if (auto r = tryState(fc); !r.isOther()) return r;
        MyRawState frfc = flipColsS(fr); // flipRows then flipCols == 180-degree rotation
        if (auto r = tryState(frfc); !r.isOther()) return r;

        if constexpr (M == N) {
            MyRawState tp = transposeS(s);
            if (auto r = tryState(tp); !r.isOther()) return r;
            MyRawState tpfr = flipRowsS(tp);
            if (auto r = tryState(tpfr); !r.isOther()) return r;
            MyRawState tpfc = flipColsS(tp);
            if (auto r = tryState(tpfc); !r.isOther()) return r;
            MyRawState tpfrfc = flipColsS(tpfr);
            if (auto r = tryState(tpfrfc); !r.isOther()) return r;
        }

        return OTHER;
    }

    // -----------------------------------------------------------------
    // Symmetry extensions: two further relations between cached
    // MyRawStates, beyond the board's own geometric symmetries above.
    // Player 1 is black, player 2 is white (matching RefGame/score()).
    //
    // CP-symmetry ("rules 1-4"): flip every stone's color AND swap
    // whose turn it is -- this is the same game with komi negated
    // (V(B,player,K) = flip(V(colorFlip(B), other(player), -K)),
    // exactly). Combined with komi-monotonicity (more komi is never
    // good for black) at a FIXED, non-negated komi, that identity
    // collapses to a one-directional implication whose direction
    // depends on the sign of komi:
    //     komi > 0:  cpFlip(s) cached WIN  => s is LOSS
    //     komi < 0:  cpFlip(s) cached LOSS => s is WIN
    // At komi == 0 the monotonicity gap vanishes (-0 == 0), so the
    // underlying identity is exact and BOTH directions hold at once.
    //
    // P-symmetry ("rules 5-6"): having the move is never a detriment
    // to black. This never flips WIN/LOSS, only which mover it's
    // asserted for:
    //     black to move: pFlip(s) cached WIN  => s is WIN
    //     white to move: pFlip(s) cached LOSS => s is LOSS
    //
    // Composing one CP-hop with one P-hop (order doesn't matter, they
    // commute) gives a pure color flip with no player change; that
    // 2-hop composite is only ever needed for the "harder" mover/komi
    // combination (e.g. white to move when komi > 0) -- the 4-state
    // orbit {s, cpFlip(s), pFlip(s), colorFlip(s)} has nothing further
    // to compose, so no path is ever more than 2 hops. See the
    // implication-graph derivation in the project notes: for a fixed
    // komi sign the 8 (player, board-or-its-colorFlip, WIN-or-LOSS)
    // assertions split into 2 disjoint diamonds, and this function is
    // exactly "walk backwards from `s` along whichever diamond edges
    // CPSymmetry/PSymmetry currently permit".
    //
    // Whether a given hop may actually be trusted for a given cache
    // (e.g. CP-symmetry is known to break once real superko repetition
    // is reachable under SuperKoRes==WIN/LOSS; P-symmetry's status for
    // koP == NO_KO vs. koP != NO_KO cache entries is still being
    // pinned down) is deliberately NOT decided here -- CPSymmetry and
    // PSymmetry are supplied by the caller per call, to be determined
    // once that validity work is done.
    // -----------------------------------------------------------------

    static Board<M, N> colorFlipB(const Board<M, N> &b) {
        Board<M, N> out{};
        for (int m = 0; m < M; m++)
            for (int n = 0; n < N; n++) out[m][n] = b[m][n] == 0 ? 0 : 3 - b[m][n];
        return out;
    }

    // koP is colorless and mover-agnostic (see rules_check.py's
    // "koP is colorless" comment from the earlier analysis): neither
    // transform below touches it.
    static MyRawState cpFlipS(const MyRawState &s) {
        return MyRawState{colorFlipB(s.board), s.koP, 3 - s.player, s.pass};
    }
    static MyRawState pFlipS(const MyRawState &s) {
        return MyRawState{s.board, s.koP, 3 - s.player, s.pass};
    }

    // Wraps symmetricCacheCheck with the two cross-implication rule
    // families above. `komi` is the actual komi of the game being
    // adjudicated (only its sign matters); CPSymmetry/PSymmetry gate
    // whether rules 1-4 / rules 5-6 respectively may be trusted for
    // this call. Passing both false makes this identical to plain
    // symmetricCacheCheck(s).
    PlayResult extendedCacheCheck(const MyRawState &s, bool PSymmetry = false) const { // TODO: Hack: PSim assumed
        if (auto r = symmetricCacheCheck(s); !r.isOther()) return r;

        // TODO: CP axiom, seems pretty obvious.
        constexpr bool CPSymmetry = GameType::SuperKoRes.isOther() || GameType::SuperKoRes.isDraw();

        // TODO: P axiom, tougher, might require NO_KO or 3-pass and pass=0.

        // Each candidate is run back through symmetricCacheCheck (not a
        // bare cache lookup), so this also picks up any geometric
        // symmetry of the transformed state for free: the geometric
        // group acts only on board layout, {cpFlip, pFlip} act only on
        // color/player, so the two commute and composing them this way
        // covers the full combined symmetry group in one pass.
        auto hit = [&](const MyRawState &v) { return symmetricCacheCheck(v); };

        MyRawState cp = cpFlipS(s);
        MyRawState p  = pFlipS(s);
        MyRawState c  = cpFlipS(p); // pure color flip, no player change; == pFlipS(cp)
        bool black  = (s.player == 1);

        if (Komi > 0) {
            if (black) {
                if (PSymmetry && hit(p).isWin()) return WIN;
                if (CPSymmetry && hit(cp).isWin()) return LOSS;
            } else {
                if (CPSymmetry && hit(cp).isWin()) return LOSS;
                if (PSymmetry && hit(p).isLoss()) return LOSS;
                if (CPSymmetry && PSymmetry && hit(c).isWin()) return LOSS; // 2-hop
            }
        } else if (Komi < 0) {
            if (black) {
                if (CPSymmetry && hit(cp).isLoss()) return WIN;
                if (PSymmetry && hit(p).isWin()) return WIN;
                if (CPSymmetry && PSymmetry && hit(c).isLoss()) return WIN; // 2-hop
            } else {
                if (CPSymmetry && hit(cp).isLoss()) return WIN;
                if (PSymmetry && hit(p).isLoss()) return LOSS;
            }
        } else { // komi == 0: the CP identity is exact, both directions hold, for both colors.
            if (CPSymmetry) {
                auto rc = hit(cp);
                if (rc.isWin()) return LOSS;
                if (rc.isLoss()) return WIN;
            }
            if (black) {
                if (PSymmetry && hit(p).isWin()) return WIN;
            } else {
                if (PSymmetry && hit(p).isLoss()) return LOSS;
            }
            // No 2-hop needed here: at komi == 0 every one of the 4
            // positions already gets a direct 1-hop CP rule in both
            // directions, so nothing is left for the composite hop to add.
        }

        return OTHER;
    }

    // TODO: Earlier note: It seems like 3-pass with optional 2-pass adjudication without extra state does still allow
    // free eviction history-less caching as long as only pass=0 is cached. This might mean that eviction is not free or
    // that caching as a whole does not quite work for pass != 0.

    // -------------------------------
    //             SEARCH
    // -------------------------------

    u64 nodeCnt = 0;
    int maxDepth = 0;
    bool recordWin = 0;
    bool recordLoss = 0;
    bool recordDraw = 0;
    bool doHistless = 0;
    std::array<int2, M * N + 1> moveOrder{};
    std::function<PlayResult(GameType &)> quickResolver = {};

    RefSearch(std::function<PlayResult(GameType &)> qr = {}) : quickResolver(qr) {
        moveOrder[0] = {-1, -1}; // PASS

        // Default order: positions by Euclidean distance from center.
        for (int i = 0; i < M * N; ++i) { moveOrder[i + 1] = {i / N, i % N}; }

        // Doubled and squared for easy compute but same ordering.
        auto distanceFromCenter = [](int2 p) {
            const int dx = 2 * p.m - (M - 1);
            const int dy = 2 * p.n - (N - 1);
            return dx * dx + dy * dy;
        };

        std::sort(moveOrder.begin() + 1, moveOrder.end(), [&](int2 a, int2 b) {
            const int da = distanceFromCenter(a);
            const int db = distanceFromCenter(b);
            if (da != db) return da < db;
            return a.m * N + a.n < b.m * N + b.n; // Deterministic tie-breaker: original row-major index.

        });
    }

    PlayResult searchFull(int maxDepth_ = 20, bool recordWin_ = 0, bool recordLoss_ = 0, bool recordDraw_ = 0,
                          bool doHistless_ = 0) {
        maxDepth   = maxDepth_;
        recordWin  = recordWin_;
        recordLoss = recordLoss_;
        recordDraw = recordWin_ && recordLoss_; // TODO: hack
        doHistless = recordWin_ && recordLoss_; // TODO: hack
        auto res   = search(GameType{});
        printf("%llu nodes -> %d %d\n", nodeCnt, (int)res.kind, res.depth);
        return res;
    }

    // TODO: No alpha beta cause poor caching.
    // TODO: Check efficiency for LOSS and WIN games
    PlayResult search(const GameType game, int histlessSearch = 0) {
        if (++nodeCnt % 1000000000 == 0) printf("%llu\n", nodeCnt);
        auto bestRes  = game.player == 1 ? LOSS_DEEP : WIN_DEEP;
        std::vector<GameType> newGames{};

        // Lookahead 1 before recursing. Not always better?
        for (auto p : moveOrder) {
            auto newGame = game;
            auto res     = newGame.play(p);

            // Play must be valid to invoke cache table, invalid play may lead to nonsense state.
            if (res.isOther() || res.depth > 0) { 
                if (auto r = extendedCacheCheck({newGame.b, newGame.koP, newGame.player, newGame.pass}); !r.isOther())
                    res = r;
            }
            if (res.isOther() && quickResolver) { res = quickResolver(newGame); }
            if (res.isOther() && game.hist.size() + 1 < maxDepth) {
                newGames.push_back(newGame); // Add to stack of unresolved games.
                continue; // MUST continue here, don't spoil bestRes with OTHER. // TODO: Can't this happen later??
                // res = search(newGame, histlessSearch);
            }
            if (game.player == 1) {
                bestRes = PlayResult::max(bestRes, res);
                if (bestRes == WIN) break; // Only depth 0 WIN breaks!
            } else {
                bestRes = PlayResult::min(bestRes, res);
                if (bestRes == LOSS) break; // Only depth 0 LOSS breaks!
            }
        }

        // Resolve unresolved games if necessary.
        if ((game.player == 1 && bestRes != WIN) || (game.player == 2 && bestRes != LOSS)) {
            for (auto newGame : newGames) {
                auto res = search(newGame, histlessSearch);
                if (game.player == 1) {
                    bestRes = PlayResult::max(bestRes, res);
                    if (bestRes == WIN) break; // Only depth 0 WIN breaks!
                } else {
                    bestRes = PlayResult::min(bestRes, res);
                    if (bestRes == LOSS) break; // Only depth 0 LOSS breaks!
                }
            }
        }

        bestRes.unDeepen(); // Undeepen the best result from children by one to find the best result for *us*.

        // Result must be stored *now*, since game is a known valid state.
        if (bestRes == WIN && recordWin) knownWin.insert({game.b, game.koP, game.player, game.pass});
        if (bestRes == LOSS && recordLoss) knownLoss.insert({game.b, game.koP, game.player, game.pass});

        // If the best result is a depth 0 draw, we can cache it!
        if (bestRes == DRAW && recordDraw) knownDraw.insert({game.b, game.koP, game.player, game.pass});

        // Perform another search of this exact node but with a hist-cleared game. I think this needs to be tagged
        // histlessSearch to avoid insane recursion. TODO: Check if something like this could work for superko != DRAW.
        if (bestRes.isDraw() && bestRes.depth > 0 && recordDraw && doHistless && !histlessSearch &&
            extendedCacheCheck({game.b, game.koP, game.player, game.pass}) == OTHER) {
            auto histlessGame = game;
            histlessGame.hist.clear();
            search(histlessGame, 1); // Histless result, if found, will be cached.
        }

        return bestRes;
    }
};
