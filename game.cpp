#include "stdio.h"
#include <array>
#include <vector>

using s8  = char;
using u8  = unsigned char;
using u32 = unsigned int;
using u64 = unsigned long long int;

struct int2 {
    int m;
    int n;
    bool operator==(const int2&) const = default;
};
static constexpr int2 NO_KO = {-1, -1};
enum struct PlayResult { VALID = 2, INVALID = 3, WIN = 1, DRAW = 0, LOSS = -1};

template <int M = 2, int N = M>
struct Board : std::array<std::array<u8, N>, M> {
    using Base = std::array<std::array<u8, N>, M>;
    using Base::operator[];
    u8 &operator[](int2 idx) { return Base::operator[](idx.m)[idx.n]; }
    const u8 &operator[](int2 idx) const { return Base::operator[](idx.m)[idx.n]; }
};

template <int M = 2, int N = M, float komi = 0.5f, bool UseHist = true>
struct Game {
    Board<M, N> b{};
    int player = 1;
    int pass   = 0;
    int2 koP   = NO_KO;
    std::vector<Game<M, N, komi, false>> hist{};

    auto this_histless() const { return Game<M, N, komi, false>{.b = b, .player = player, .pass = pass, .koP = koP}; }

    static inline std::vector<int2> neighbors(int2 p) {
        std::vector<int2> n{};
        if (p.m + 1 < M) n.push_back({p.m + 1, p.n});
        if (p.m - 1 >= 0) n.push_back({p.m - 1, p.n});
        if (p.n + 1 < N) n.push_back({p.m, p.n + 1});
        if (p.n - 1 >= 0) n.push_back({p.m, p.n - 1});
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

    PlayResult score() const {
        float value = 0;
        int2 p = {0, 0};
        for (p.m = 0; p.m < M; p.m++) {
            for (p.n = 0; p.n < N; p.n++) {
                if (b[p] == 1) value++;
                if (b[p] == 2) value--;
                if (b[p] == 0) {
                    int reaches1 = reaches(p, 1);
                    int reaches2 = reaches(p, 2);
                    if (reaches1 && !reaches2) value++;
                    if (reaches2 && !reaches1) value--;
                }
            }
        }

        printf("rawScore %.3f\n", value); // TODO: Debug statement.

        value += komi;

        return (value > 0 ? PlayResult::WIN : PlayResult::LOSS);
    }

    // Play move for current player with optional ko check. Invalid move does not alter Game.
    // TODO: Game end results give no guarantees about game condition.
    PlayResult play(int2 p, int checkKo = 1) {
        auto orig_histless = this_histless();

        if (p.m < 0 || p.m >= M || p.n < 0 || p.n >= N) { // Any out-of-board play is pass.
            player = 3 - player;
            pass += 1;
            koP = NO_KO;
        } else if (b[p] || (p == koP)) { // Disallow play on stone or ko spot.
            return PlayResult::INVALID;
        } else {
            auto origBoard = b;
            b[p]    = player;
            for (auto np : neighbors(p)) {
                if (b[np] == 3 - player && !reaches(np, 0)) capture(np);
            }
            if (!reaches(p, 0)) {
                b[p] = 0;
                return PlayResult::INVALID; // No suicide
            }
            player = 3 - player;
            pass   = 0;
            koP = NO_KO;

            if (checkKo) { // Recognize ko (naive): empty space when played WOULD give board repetition.
                for (auto np : neighbors(p)) {
                    if (b[np] == 0) {
                        auto gameCopy = this_histless();
                        gameCopy.play(np, 0); // Do not check ko to avoid recursion.
                        if (gameCopy.b == orig_histless.b) koP = np;
                        break;
                    }
                }
            }
        }

        for (auto &h : hist) { // Draw superko
            if (b == h.b && player == h.player && pass == h.pass && koP == h.koP) {
                return PlayResult::DRAW;
            }
        }

        if (UseHist) hist.push_back(orig_histless);

        if (pass == 2) return score(); // 2-pass game end

        return PlayResult::VALID;
    }

    void printCur() const {
        for (int m = 0; m < M; m++) {
            for (int n = 0; n < N; n++) printf("%d ", b[m][n]);
            printf("\n");
        }
        printf("player %d pass %d ko %d pos %d %d\n", player, pass, koP != NO_KO, koP.m, koP.n);
    }

    void print() const {
        for (auto &h : hist) h.print();
        printCur();
    }
};

int main() {
    Game<6> game{};

    for (auto p : std::vector<int2>{{0, 3}, {0, 4}, {1, 4}, {1, 5}, {0, 5}, {0, 4}, {-1, 4}, {-1, 4}}) {
        printf("got res %d:\n", static_cast<int>(game.play(p)));
        game.printCur();
    }

    return 0;
}
