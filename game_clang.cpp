#include "stdio.h"
#include <array>
#include <vector>

using s8  = char;
using u8  = unsigned char;
using u32 = unsigned int;
using u64 = unsigned long long int;
typedef int int2 __attribute__((ext_vector_type(2)));
static constexpr int2 NO_KO = {-1, -1};
inline constexpr int eqPos(int2 p, int2 q) { return (p.x == q.x && p.y == q.y); }

template <int M = 2, int N = M>
struct Board : std::array<std::array<u8, N>, M> {
    using Base = std::array<std::array<u8, N>, M>;
    using Base::operator[];
    u8 &operator[](int2 idx) { return Base::operator[](idx.x)[idx.y]; }
    const u8 &operator[](int2 idx) const { return Base::operator[](idx.x)[idx.y]; }
};

template <int M = 2, int N = M>
struct RawGame {
    Board<M, N> b{};
    int player = 1;
    int pass   = 0;
    int2 koP   = NO_KO;

    static inline std::vector<int2> neighbors(int2 p) {
        std::vector<int2> n{};
        if (p.x + 1 < M) n.push_back(int2{p.x + 1, p.y});
        if (p.x - 1 >= 0) n.push_back(int2{p.x - 1, p.y});
        if (p.y + 1 < N) n.push_back(int2{p.x, p.y + 1});
        if (p.y - 1 >= 0) n.push_back(int2{p.x, p.y - 1});
        return n;
    }

    int reaches(int2 p, int tarC) const {
        Board<M, N> visited{};
        visited[p] = 1;
        std::vector<int2> extent{p};
        int frontier = 0;

        if (b[p] == tarC) return 1;

        while (1) {
            int curSize = extent.size();
            if (frontier == curSize) return 0;
            for (int i = frontier; i < curSize; i++) {
                for (auto np : neighbors(extent[i])) {
                    if (b[np] == tarC) return 1;
                    if (b[np] == b[p] && !visited[np]) {
                        visited[np] = 1;
                        extent.push_back(np);
                    }
                }
            }
            frontier = curSize;
        }
    }

    void capture(int2 p) {
        std::vector<int2> extent{p};
        int frontier = 0;
        auto curC = b[p];
        b[p] = 0;

        while (1) {
            int curSize = extent.size();
            if (frontier == curSize) break;
            for (int i = frontier; i < curSize; i++) {
                for (auto np : neighbors(extent[i])) {
                    if (b[np] == curC) {
                        b[np] = 0;
                        extent.push_back(np);
                    }
                }
            }
            frontier = curSize;
        }
    }

    // Play move for current player with optional ko check. Invalid move does not alter RawGame and returns 1.
    int play(int2 p, int checkKo = 1) {
        if (p.x < 0 || p.x >= M || p.y < 0 || p.y >= N) { // Any out-of-board play is pass.
            player = 3 - player;
            pass += 1;
            koP = NO_KO;
        } else if (b[p] || eqPos(p, koP)) { // Disallow play on stone or ko spot.
            return 1;
        } else {
            auto origBoard = b;
            b[p]    = player;
            for (auto np : neighbors(p)) {
                if (b[np] == 3 - player && !reaches(np, 0)) { capture(np); }
            }
            if (!reaches(p, 0)) {
                b[p] = 0;
                return 1; // No suicide
            }
            player = 3 - player;
            pass   = 0;
            koP = NO_KO;

            // Recognize ko (naive): empty space when played WOULD give board repetition.
            if (checkKo) {
                for (auto np : neighbors(p)) {
                    if (b[np] == 0) {
                        auto rawGameCopy = *this;
                        rawGameCopy.play(np, 0); // Do not check ko to avoid recursion.
                        if (rawGameCopy.b == origBoard) koP = np;
                        break;
                    }
                }
            }
        }

        return 0;
    }

    void print() const {
        for (int m = 0; m < M; m++) {
            for (int n = 0; n < N; n++) { printf("%d ", b[m][n]); };
            printf("\n");
        }
        printf("player %d pass %d ko %d pos %d %d\n", player, pass, !eqPos(koP, NO_KO), koP.x, koP.y);
    }
};

template <int M = 2, int N = M>
struct Game {
    RawGame<M, N> rg{};
    std::vector<RawGame<M, N>> hist{};

    // TODO: No guarantees about state after bad play.
    int play(int2 p) {
        hist.push_back(rg);
        return rg.play(p);
    }

    void printCur() const { rg.print(); }

    void print() const {
        for (auto &state : hist) {
            state.print();
        }
        printCur();
    }
};

int main() {
    Game<6> game{};
    
    game.play({0, 3});
    game.play({1, 3});
    game.play({-1, 0});
    game.play({0, 2});
    game.play({0, 4});
    game.play({1, 4});
    game.play({-1, 0});
    game.play({0, 5});

    game.play({0, 4});
    game.play({-1, 4});
    printf("got res %d\n", game.play({0, 3}));
    game.play({-1, 4});
    game.play({2, 5});
    game.play({1, 5});
    printf("got res %d\n", game.play({2, 5}));

    game.print();
    return 0;
}
