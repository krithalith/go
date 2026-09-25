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

using u8  = unsigned char;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = unsigned long long int;
struct int2 {
    int m, n;
    bool operator==(const int2 &) const = default;
};
static constexpr int2 NO_KO = {-1, -1};                      // TODO: unscope vars...
inline constexpr int2 PASS  = {-1, -1};                      // Any off-board move is a pass.

// Benson: moves inside either colour's Benson region are illegal, and a position where either
// side's Benson area decides the game is adjudicated. Override with -DREF_USE_BENSON=false.
#ifndef REF_USE_BENSON
#define REF_USE_BENSON true
#endif
inline constexpr bool USE_BENSON = REF_USE_BENSON;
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

// ============================================================================
// RawState: the complete Markov state of the histless game (NPass = 3), i.e.
// everything RefGame::play() depends on apart from history.
//   koPassed: only ever set on a pass == 1 state whose pass was made while a
//   ko ban was active; decides whether a 2nd consecutive pass ends the game.
// ============================================================================
template <int M, int N>
struct RawState {
    Board<M, N> board{};
    int2 koP     = NO_KO;
    int player   = 1;
    int pass     = 0;
    int koPassed = 0;

    bool operator==(const RawState &) const = default;
};

// Packed 64-bit key. Layout (LSB first): 2 bits per cell, row-major | player-1 (1) | pass (2) |
// koP (5; 0 = NO_KO, else 1 + m*N + n) | koPassed (1).
template <int M, int N>
struct RawKey {
    static constexpr int CELLS    = M * N;
    static constexpr int P_SHIFT  = 2 * CELLS;
    static constexpr int PS_SHIFT = P_SHIFT + 1;
    static constexpr int KO_SHIFT = P_SHIFT + 3;
    static constexpr int KB_SHIFT = P_SHIFT + 8;
    static constexpr u64 BOARD_MASK = (2 * CELLS >= 64) ? ~0ULL : ((1ULL << (2 * CELLS)) - 1);
    static_assert(2 * CELLS + 9 <= 64, "RawKey: board too large for a 64-bit key");

    static u64 packBoard(const Board<M, N> &b) {
        u64 k = 0;
        for (int m = 0; m < M; m++)
            for (int n = 0; n < N; n++) k |= (u64)b[m][n] << (2 * (m * N + n));
        return k;
    }
    static u64 pack(const RawState<M, N> &s) {
        u64 ko = (s.koP == NO_KO) ? 0 : (u64)(1 + s.koP.m * N + s.koP.n);
        return packBoard(s.board) | (u64)(s.player - 1) << P_SHIFT | (u64)s.pass << PS_SHIFT | ko << KO_SHIFT |
               (u64)(s.koPassed & 1) << KB_SHIFT;
    }
    static RawState<M, N> unpack(u64 k) {
        RawState<M, N> s{};
        for (int m = 0; m < M; m++)
            for (int n = 0; n < N; n++) s.board[m][n] = (u8)((k >> (2 * (m * N + n))) & 3);
        s.player   = 1 + (int)((k >> P_SHIFT) & 1);
        s.pass     = (int)((k >> PS_SHIFT) & 3);
        int ko     = (int)((k >> KO_SHIFT) & 31);
        s.koP      = ko == 0 ? NO_KO : int2{(ko - 1) / N, (ko - 1) % N};
        s.koPassed = (int)((k >> KB_SHIFT) & 1);
        return s;
    }
    static int player(u64 k) { return 1 + (int)((k >> P_SHIFT) & 1); }
};

inline u64 mix64(u64 x) { // splitmix64 finalizer
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

struct KeyHash {
    size_t operator()(u64 k) const noexcept { return (size_t)mix64(k); }
};

template <int M, int N>
struct RawStateHash {
    size_t operator()(const RawState<M, N> &s) const noexcept { return (size_t)mix64(RawKey<M, N>::pack(s)); }
};