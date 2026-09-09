#pragma once
#include "core.hpp"

template <typename GameType>
struct RefSearch {
    int nodeCnt = 0;
    using MoveOrder = std::array<int2, GameType::M * GameType::N + 1>;
    MoveOrder moveOrder{};

    RefSearch(MoveOrder *mop = NULL) {
        if (mop) {
            moveOrder = *mop;
        } else {
            for (int i = -1; i < GameType::M * GameType::N ; i++) {
                moveOrder[i + 1] = {i / GameType::N, i % GameType::N}; // Default: PASS then all moves
            }
        }
    }

    PlayResult searchFull() {
        auto res = search(GameType{});
        printf("%d nodes -> %d\n", nodeCnt, res);
        return res;
    }

    PlayResult search(GameType game) {
        if (++nodeCnt % 1000000000 == 0) printf("%d\n", nodeCnt);
        auto bestRes = game.player == 1 ? LOSS : WIN;

        for (auto p : moveOrder) {
            auto newGame = game;
            auto res     = newGame.play(p);
            if (res == OTHER) res = search(newGame); // No result: recurse
            if (game.player == 1) {
                if (res > bestRes) bestRes = res;
                if (bestRes == WIN) return bestRes;
            } else {
                if (res < bestRes) bestRes = res;
                if (bestRes == LOSS) return bestRes;
            }
        }

        return bestRes;
    }
};
