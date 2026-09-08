#include "stdio.h"
#include <array>
#include <vector>

using s8  = char;
using u8  = unsigned char;
using u32 = unsigned int;
using u64 = unsigned long long int;

template <int M = 2, int N = M>
using Board = std::array<std::array<u8, N>, M>;

template <int M = 2, int N = M>
struct RawGame {
    Board<M, N> b{};
    int player  = 1;
    int pass    = 0;
    int ko      = 0;
    int koM     = 0;
    int koN     = 0;

    int reaches(int m, int n, int tarC) const {
        Board<M, N> visited{};
        visited[m][n] = 1;
        std::vector<std::array<int, 2>> extent{{m, n}};
        int frontier = 0;
        const int curC = b[m][n];

        if (curC == tarC) return 1;

        while (1) {
            int curSize = extent.size();
            if (frontier == curSize) return 0;
            for (int i = frontier; i < curSize; i++) {
                auto cp = extent[i];
                for (auto np : std::vector<std::array<int, 2>>{
                         {cp[0] + 1, cp[1]}, {cp[0] - 1, cp[1]}, {cp[0], cp[1] + 1}, {cp[0], cp[1] - 1}}) {
                    if (np[0] >= 0 && np[0] < M && np[1] >= 0 && np[1] < N) {
                        if (b[np[0]][np[1]] == tarC) return 1;
                        if (b[np[0]][np[1]] == curC && !visited[np[0]][np[1]]) {
                            visited[np[0]][np[1]] = 1;
                            extent.push_back(np);
                        }
                    }
                }
            }
            frontier = curSize;
        }
    }

    void capture(int m, int n) {
        std::vector<std::array<int, 2>> extent{{m, n}};
        int frontier = 0;
        const int curC = b[m][n];
        b[m][n] = 0;

        while (1) {
            int curSize = extent.size();
            if (frontier == curSize) break;
            for (int i = frontier; i < curSize; i++) {
                auto cp = extent[i];
                for (auto np : std::vector<std::array<int, 2>>{
                         {cp[0] + 1, cp[1]}, {cp[0] - 1, cp[1]}, {cp[0], cp[1] + 1}, {cp[0], cp[1] - 1}}) {
                    if (np[0] >= 0 && np[0] < M && np[1] >= 0 && np[1] < N) {
                        if (b[np[0]][np[1]] == curC) {
                            b[np[0]][np[1]] = 0;
                            extent.push_back(np);
                        }
                    }
                }
            }
            frontier = curSize;
        }
    }

    // Play move for current player with optional ko check. Invalid move does not alter RawGame and returns 1.
    int play(int m, int n, int checkKo = 1) {
        if (m < 0 || m >= M || n < 0 || n >= N) { // Any out-of-board play is pass.
            player = 3 - player;
            pass += 1;
            ko  = 0;
            koM = 0;
            koN = 0;
        } else if (b[m][n] || (ko && koM == m && koN == n)) { // Disallow play on stone or ko spot.
            return 1;
        } else {
            auto origBoard        = b;
            b[m][n]               = player;
            std::array<int, 2> cp = {m, n};
            for (auto np : std::vector<std::array<int, 2>>{
                     {cp[0] + 1, cp[1]}, {cp[0] - 1, cp[1]}, {cp[0], cp[1] + 1}, {cp[0], cp[1] - 1}}) {
                if (np[0] >= 0 && np[0] < M && np[1] >= 0 && np[1] < N) {
                    if (b[np[0]][np[1]] == 3 - player && !reaches(np[0], np[1], 0)) { capture(np[0], np[1]); }
                }
            }
            if (!reaches(m, n, 0)) {
                b[m][n] = 0;
                return 1; // No suicide
            }
            player = 3 - player;
            pass   = 0;
            ko     = 0;
            koM    = 0;
            koN    = 0;

            // Recognize ko (naive): empty space when played WOULD give board repetition.
            if (checkKo) {
                for (auto np : std::vector<std::array<int, 2>>{
                         {cp[0] + 1, cp[1]}, {cp[0] - 1, cp[1]}, {cp[0], cp[1] + 1}, {cp[0], cp[1] - 1}}) {
                    if (b[np[0]][np[1]] == 0) {
                        auto rawGameCopy = *this;
                        rawGameCopy.play(np[0], np[1], 0); // Do not check ko to avoid recursion.
                        if (rawGameCopy.b == origBoard) {
                            ko  = 1;
                            koM = np[0];
                            koN = np[1];
                        }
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
        printf("player %d pass %d ko %d pos %d %d\n", player, pass, ko, koM, koN);
    }
};

template <int M = 2, int N = M>
struct Game {
    RawGame<M, N> rg{};
    std::vector<RawGame<M, N>> hist{};

    // TODO: No guarantees about state after bad play.
    int play(int m, int n) {
        hist.push_back(rg);
        return rg.play(m, n);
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
    
    game.play(0, 3);
    game.play(1, 3);
    game.play(-1, 0);
    game.play(0, 2);
    game.play(0, 4);
    game.play(1, 4);
    game.play(-1, 0);
    game.play(0, 5);

    game.play(0, 4);
    game.play(-1, 4);
    printf("got res %d\n", game.play(0, 3));
    game.play(-1, 4);
    game.play(2, 5);
    game.play(1, 5);
    printf("got res %d\n", game.play(2, 5));

    game.print();
    return 0;
}
