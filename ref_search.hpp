#pragma once
#include "core.hpp"
#include <unordered_set>

template <typename GameType>
struct RefSearch {
    static constexpr int M = GameType::M;
    static constexpr int N = GameType::N;

    struct RawState {
        Board<M, N> board;
        int2 koP;
        int player;
        int pass;

        bool operator==(const RawState &) const = default;
    };

    struct RawStateHash { // std::unordered_set is raw ass.
        std::size_t operator()(const RawState &s) const noexcept {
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

    std::unordered_set<RawState, RawStateHash> knownWin{};
    std::unordered_set<RawState, RawStateHash> knownLoss{};
    std::unordered_set<RawState, RawStateHash> knownDraw{};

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
    static RawState flipRowsS(const RawState &s) {
        return RawState{flipRowsB(s.board), flipRowsKo(s.koP), s.player, s.pass};
    }
    static RawState flipColsS(const RawState &s) {
        return RawState{flipColsB(s.board), flipColsKo(s.koP), s.player, s.pass};
    }
    static RawState transposeS(const RawState &s) {
        return RawState{transposeB(s.board), transposeKo(s.koP), s.player, s.pass};
    }

    // TODO: Use more symmetry: player+color and player flip
    PlayResult symmetricCacheCheck(const RawState &s) const {
        auto tryState = [&](const RawState &v) -> PlayResult {
            if (knownWin.contains(v)) return WIN;
            if (knownLoss.contains(v)) return LOSS;
            if (knownDraw.contains(v)) return DRAW;
            return OTHER;
        };

        if (auto r = tryState(s); !r.isOther()) return r;
        RawState fr = flipRowsS(s);
        if (auto r = tryState(fr); !r.isOther()) return r;
        RawState fc = flipColsS(s);
        if (auto r = tryState(fc); !r.isOther()) return r;
        RawState frfc = flipColsS(fr); // flipRows then flipCols == 180-degree rotation
        if (auto r = tryState(frfc); !r.isOther()) return r;

        if constexpr (M == N) {
            RawState tp = transposeS(s);
            if (auto r = tryState(tp); !r.isOther()) return r;
            RawState tpfr = flipRowsS(tp);
            if (auto r = tryState(tpfr); !r.isOther()) return r;
            RawState tpfc = flipColsS(tp);
            if (auto r = tryState(tpfc); !r.isOther()) return r;
            RawState tpfrfc = flipColsS(tpfr);
            if (auto r = tryState(tpfrfc); !r.isOther()) return r;
        }

        return OTHER;
    }

    // TODO: Earlier note: It seems like 3-pass with optional 2-pass adjudication without extra state does still allow
    // free eviction history-less caching as long as only pass=0 is cached. This might mean that eviction is not free or
    // that caching as a whole does not quite work for pass != 0.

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
                if (auto r = symmetricCacheCheck({newGame.b, newGame.koP, newGame.player, newGame.pass}); !r.isOther())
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
            symmetricCacheCheck({game.b, game.koP, game.player, game.pass}) == OTHER) {
            auto histlessGame = game;
            histlessGame.hist.clear();
            search(histlessGame, 1); // Histless result, if found, will be cached.
        }

        return bestRes;
    }
};
