#pragma once
#include "stdio.h"
#include <limits.h>
#include <array>
#include <vector>
#include <functional>
#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <cstdint>
#include <cstdlib>

using u8 = unsigned char;
using u64 = unsigned long long int;
struct int2 {
    int m, n;
    bool operator==(const int2 &) const = default;
};
static constexpr int2 NO_KO = {-1, -1};                      // TODO: unscope vars...
//enum PlayResult { OTHER = 2, WIN = 1, DRAW = 0, LOSS = -1 }; // TODO: Add notion of unperturbed game.

enum class PlayResultKind { OTHER = 2, WIN = 1, DRAW = 0, LOSS = -1 };

class PlayResult {
public:
    PlayResultKind kind;
    int depth;

    constexpr PlayResult() : kind(PlayResultKind::OTHER), depth(0) {}
    constexpr PlayResult(PlayResultKind kind, int depth = 0) : kind(kind), depth(depth) {}

    constexpr bool isWin()   const { return kind == PlayResultKind::WIN; }
    constexpr bool isDraw()  const { return kind == PlayResultKind::DRAW; }
    constexpr bool isLoss()  const { return kind == PlayResultKind::LOSS; }
    constexpr bool isOther() const { return kind == PlayResultKind::OTHER; }

    constexpr bool operator==(const PlayResult& o) const {
        return kind == o.kind && depth == o.depth;
    }
    constexpr bool operator!=(const PlayResult& o) const { return !(*this == o); }

    static constexpr PlayResult max(const PlayResult& a, const PlayResult& b) {
        if (a.isOther() && b.isOther()) return shallower(a, b);
        if (a.isOther()) return b.isWin() ? b : a;
        if (b.isOther()) return a.isWin() ? a : b;
        if (a.kind != b.kind) return rank(a.kind) > rank(b.kind) ? a : b;
        return shallower(a, b);
    }

    static constexpr PlayResult min(const PlayResult& a, const PlayResult& b) {
        if (a.isOther() && b.isOther()) return shallower(a, b);
        if (a.isOther()) return b.isLoss() ? b : a;
        if (b.isOther()) return a.isLoss() ? a : b;
        if (a.kind != b.kind) return rank(a.kind) < rank(b.kind) ? a : b;
        return shallower(a, b);
    }

    void unDeepen() {
        if (depth > 0) depth--;
    }

private:
    static constexpr int rank(PlayResultKind k) { return static_cast<int>(k); }
    static constexpr PlayResult shallower(const PlayResult& a, const PlayResult& b) {
        return (a.depth <= b.depth) ? a : b;
    }
};

inline constexpr PlayResult OTHER{PlayResultKind::OTHER, 0};
inline constexpr PlayResult WIN{PlayResultKind::WIN, 0};
inline constexpr PlayResult WIN_DEEP{PlayResultKind::WIN, INT_MAX};
inline constexpr PlayResult DRAW{PlayResultKind::DRAW, 0};
inline constexpr PlayResult LOSS{PlayResultKind::LOSS, 0};
inline constexpr PlayResult LOSS_DEEP{PlayResultKind::LOSS, INT_MAX};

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
