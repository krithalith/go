#include "ref_game.hpp"

int main() {
    RefGame<6> game{};

    for (auto p :
         std::vector<int2>{{0, 3}, {0, 4}, {1, 4}, {1, 5}, {0, 5}, {0, 4}, {-1, 4}, {-1, 4}, {1, 1}, {2, 5}, {0, 4}}) {
        printf("got res %d:\n", static_cast<int>(game.play(p)));
        game.printCur();
    }

    return 0;
}