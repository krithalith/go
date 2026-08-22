#include "stdio.h"
#include <array>

using s8  = char;
using u8  = unsigned char;
using u32 = unsigned int;
using u64 = unsigned long long int;

// std::array<std::array<u8, N>, M>

template <int M = 2, int N = M>
struct Board {
    static constexpr int BYTECNT = (M * N + 3) / 4;
    std::array<u8, BYTECNT> data{};

    int get(int m, int n) const {
        if (m < 0 || m >= M) return -1;
        if (n < 0 || n >= N) return -1;
        int inx   = m * N + n;
        u8 byte   = data[inx / 4];
        int shift = (inx % 4) * 2;
        return ((byte & (0b11 << shift)) >> shift);
    }

    int set(int m, int n, int v) {
        if (m < 0 || m >= M) return -1;
        if (n < 0 || n >= N) return -1;
        if (v < 0 || v >= 4) return -1;
        int inx   = m * N + n;
        u8 &byte  = data[inx / 4];
        int shift = (inx % 4) * 2;
        byte &= ~(0b11 << shift);
        byte |= (v << shift);
        return 0;
    }

    void print() const {
        for (int m = 0; m < M; m++) {
            for (int n = 0; n < N; n++) { printf("%d ", get(m, n)); }
            printf("\n");
        }
    }
};

template <int M = 2, int N = M>
struct Game {
    std::array<std::array<u8, N>, M> b{};
    int p       = 1;
    int passCnt = 0;
    int ko      = 0;
    int koPosM  = 0;
    int koPosN  = 0;

    void print() const {
        for (int m = 0; m < M; m++) {
            for (int n = 0; n < N; n++) { printf("%d ", b[m][n]); };
            printf("\n");
        }
        printf("p %d passCnt %d ko %d pos %d %d\n", p, passCnt, ko, koPosM, koPosN);
    }
};

int main() {
    printf("ok\n");

    printf("%lu %lu %lu\n", sizeof(Board<>), sizeof(Board<3>), sizeof(Board<6, 4>));

    Board<6, 4> b{};
    b.set(0, 0, 3);
    b.set(2, 3, 1);
    b.set(1, 3, 2);
    b.set(1, 3, 1);
    b.print();

    Game<6>{}.print();
    return 0;
}
