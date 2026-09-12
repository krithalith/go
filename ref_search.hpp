#pragma once
#include "core.hpp"

template <typename GameType>
struct RefSearch {
    static constexpr int M = GameType::M;
    static constexpr int N = GameType::N;

    int nodeCnt = 0;
    int maxDepth = 0;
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

    PlayResult searchFull(int maxDepth_ = 20) {
        maxDepth = maxDepth_;
        auto res = search(GameType{});
        printf("%d nodes -> %d\n", nodeCnt, res);
        return res;
    }

    PlayResult search(GameType game) {
        if (++nodeCnt % 1000000000 == 0) printf("%d\n", nodeCnt);
        auto bestRes = game.player == 1 ? LOSS : WIN;
        bool anyOther = 0;

        for (auto p : moveOrder) {
            int len = game.hist.size();
            // {
            //     if (len < 3) printf("depth %d move %d %d\n", len, p.m, p.n);
            // }
            auto newGame = game;
            auto res     = newGame.play(p);
            if (res == OTHER && quickResolver) {
                res = quickResolver(newGame);
            }
            if (res == OTHER && len + 1 < maxDepth) {
                res = search(newGame); // No result: recurse
            } 
            if (res != OTHER) {
                if (game.player == 1) {
                    if (res > bestRes) bestRes = res;
                    if (bestRes == WIN) return bestRes;
                } else {
                    if (res < bestRes) bestRes = res;
                    if (bestRes == LOSS) return bestRes;
                }
            } else {
                anyOther = 1;
            }
        }

        if (anyOther) return OTHER;

        return bestRes;
    }
};
