#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

using u8  = unsigned char;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = unsigned long long int;
struct int2 {
    int m, n;
    bool operator==(const int2 &) const = default;
};
inline constexpr int2 NO_KO = {-1, -1}; // no ko point
inline constexpr int2 PASS  = {-1, -1}; // any off-board move is a pass

// Result of a move (or a value): the game goes on (OTHER), or black wins (WIN), white wins
// (LOSS), or it is a draw (DRAW). Absolute, never from the mover's side.
enum PlayResult { LOSS = -1, DRAW = 0, WIN = 1, OTHER = 2 };

// Board[m][n] (also Board[int2]): 0 empty, 1 black, 2 white.
template <int M = 2, int N = M>
struct Board : std::array<std::array<u8, N>, M> {
    using Base = std::array<std::array<u8, N>, M>;
    using Base::operator[];
    u8 &operator[](int2 idx) { return Base::operator[](idx.m)[idx.n]; }
    const u8 &operator[](int2 idx) const { return Base::operator[](idx.m)[idx.n]; }
};

// The state of the game (RefGameMarkov): board, ko point, player to move.
template <int M, int N>
struct RawState {
    Board<M, N> board{};
    int2 koP   = NO_KO;
    int player = 1;

    bool operator==(const RawState &) const = default;
};

// Packed 64-bit key. Layout (LSB first): 2 bits per cell, row-major | player - 1 (1) |
// koP (5; 0 = NO_KO, else 1 + m*N + n).
template <int M, int N>
struct RawKey {
    static constexpr int CELLS    = M * N;
    static constexpr int P_SHIFT  = 2 * CELLS;
    static constexpr int KO_SHIFT = P_SHIFT + 1;
    static constexpr u64 BOARD_MASK = (2 * CELLS >= 64) ? ~0ULL : ((1ULL << (2 * CELLS)) - 1);
    static_assert(2 * CELLS + 6 <= 64, "RawKey: board too large for a 64-bit key");

    static u64 pack(const RawState<M, N> &s) {
        u64 k = 0;
        for (int m = 0; m < M; m++)
            for (int n = 0; n < N; n++) k |= (u64)s.board[m][n] << (2 * (m * N + n));
        u64 ko = (s.koP == NO_KO) ? 0 : (u64)(1 + s.koP.m * N + s.koP.n);
        return k | (u64)(s.player - 1) << P_SHIFT | ko << KO_SHIFT;
    }
    static RawState<M, N> unpack(u64 k) {
        RawState<M, N> s{};
        for (int m = 0; m < M; m++)
            for (int n = 0; n < N; n++) s.board[m][n] = (u8)((k >> (2 * (m * N + n))) & 3);
        s.player = 1 + (int)((k >> P_SHIFT) & 1);
        int ko   = (int)((k >> KO_SHIFT) & 31);
        s.koP    = ko == 0 ? NO_KO : int2{(ko - 1) / N, (ko - 1) % N};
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

struct KeyHash { // for unordered containers of RawKey keys
    size_t operator()(u64 k) const noexcept { return (size_t)mix64(k); }
};
