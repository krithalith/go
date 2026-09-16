#pragma once
#include "stdio.h"
#include <array>
#include <vector>
#include <functional>
#include <algorithm>
#include <cstdint>
#include <chrono>

using u8 = unsigned char;
using u64 = unsigned long long int;
struct int2 {
    int m, n;
    bool operator==(const int2 &) const = default;
};
static constexpr int2 NO_KO = {-1, -1};                      // TODO: unscope vars...
enum PlayResult { OTHER = 2, WIN = 1, DRAW = 0, LOSS = -1 }; // TODO: Add notion of unperturbed game.

template <int M = 2, int N = M>
struct Board : std::array<std::array<u8, N>, M> {
    using Base = std::array<std::array<u8, N>, M>;
    using Base::operator[];
    u8 &operator[](int2 idx) { return Base::operator[](idx.m)[idx.n]; }
    const u8 &operator[](int2 idx) const { return Base::operator[](idx.m)[idx.n]; }

    Board<M, N> binGet(int color) const {
        Board<M, N> bin;
        for (int m = 0; m < M; m++) {
            for (int n = 0; n < N; n++) {
                bin[m][n] = Base::operator[](m)[n] == color ? 1 : 0;
            }
        }
        return bin;
    }

    void binSet(const Board<M, N> &bin, int color) {
        for (int m = 0; m < M; m++) {
            for (int n = 0; n < N; n++) {
                if (bin[m][n]) Base::operator[](m)[n] = color;
            }
        }
    }

    int countColor(int color) const {
        int cnt = 0;
        for (int m = 0; m < M; m++) {
            for (int n = 0; n < N; n++) {
                if (Base::operator[](m)[n] == color) cnt++;
            }
        }
        return cnt;
    }
};
