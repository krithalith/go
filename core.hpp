#pragma once
#include "stdio.h"
#include <array>
#include <vector>
#include <functional>
#include <algorithm>

using u8 = unsigned char;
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
};
