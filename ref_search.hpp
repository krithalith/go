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

    int nodeCnt = 0;
    int maxDepth = 0;
    bool recordWin = 0;
    bool recordLoss = 0;
    bool recordDraw = 0;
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

    PlayResult searchFull(int maxDepth_ = 20, bool recordWin_ = 0, bool recordLoss_ = 0, bool recordDraw_ = 0) {
        maxDepth = maxDepth_;
        recordWin = recordWin_;
        recordLoss = recordLoss_;
        recordDraw = recordDraw_;
        auto res = search(GameType{});
        printf("%d nodes -> %d\n", nodeCnt, res);
        return res;
    }

    PlayResult search(const GameType game, PlayResult alpha = LOSS, PlayResult beta = WIN, int histlessSearch = 0) {
        if (++nodeCnt % 1000000 == 0) printf("%d\n", nodeCnt);
        auto bestRes  = game.player == 1 ? LOSS : WIN;
        bool anyOther = 0;

        for (auto p : moveOrder) {
            int len = game.hist.size();
            // {
            //     if (len < 3) printf("depth %d move %d %d\n", len, p.m, p.n);
            // }
            auto newGame = game;
            auto res     = newGame.play(p);
            if (res == OTHER) { // Play must be valid to invoke hash table, invalid play may lead to nonsense state.
                if (knownWin.contains({newGame.b, newGame.koP, newGame.player, newGame.pass})) res = WIN;
                if (knownLoss.contains({newGame.b, newGame.koP, newGame.player, newGame.pass})) res = LOSS;
                if (knownDraw.contains({newGame.b, newGame.koP, newGame.player, newGame.pass})) res = DRAW;
            }
            if (res == OTHER && quickResolver) {
                res = quickResolver(newGame);
            }
            if (res == OTHER && len + 1 < maxDepth) {
                res = search(newGame, LOSS, WIN, histlessSearch); // TODO: hack: no alpha beta
            }
            if (res != OTHER) {
                if (game.player == 1) {
                    if (res > bestRes) bestRes = res;
                    if (bestRes >= beta) break;
                    if (res > alpha) alpha = res;
                } else {
                    if (res < bestRes) bestRes = res;
                    if (bestRes <= alpha) break;
                    if (res < beta) beta = res;
                }
                if (alpha >= beta) break;
            } else {
                anyOther = 1;
            }
        }

        if (anyOther) {
            if (game.player == 1 && bestRes < beta) return OTHER; // Unable to resolve node.
            if (game.player == 2 && bestRes > alpha) return OTHER; // Unable to resolve node.
        }

        // Result must be stored *now*, since game is a known valid state.
        if (bestRes == WIN && recordWin) knownWin.insert({game.b, game.koP, game.player, game.pass});
        if (bestRes == LOSS && recordLoss) knownLoss.insert({game.b, game.koP, game.player, game.pass});

        // If the best result is an unknown draw, we need to know if this is due to current history. Perform another search of
        // this exact node but with a hist-cleared game. I think this needs to be tagged histlessSearch to avoid insane recursion.
        // if (alpha == DRAW && beta == DRAW && recordDraw && !histlessSearch && !knownDraw.contains({game.b, game.koP, game.player, game.pass})) {
        //     auto histlessGame = game;
        //     histlessGame.hist.clear();
        //     auto histlessRes = search(histlessGame, LOSS, WIN, 1);
        //     if (histlessRes == DRAW) knownDraw.insert({game.b, game.koP, game.player, game.pass});
        // }

        return bestRes;
    }
};
