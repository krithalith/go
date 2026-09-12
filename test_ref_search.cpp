#include "ref_game.hpp"
#include "ref_search.hpp"

template <typename GameType>
PlayResult qr(GameType &game) {
    static constexpr int M = GameType::M;
    static constexpr int N = GameType::N;
    static constexpr float Komi = GameType::Komi;
    if constexpr (Komi > N * M) return LOSS;
    if constexpr (Komi < -N * M) return WIN;
    if constexpr (N == 2 && M == 2) {
        auto & b = game.b;
        if (b[0][0] == b[1][1] && b[0][1] == b[1][0]) {
            float value = 0;
            if (b[0][0] == 1 || b[0][1] == 1) value = 4;
            if (b[0][0] == 2 || b[0][1] == 2) value = -4;
            if (value) {
                if (value - Komi > 0) return WIN;
                if (value - Komi < 0) return LOSS;
            }
        }
    }
    if constexpr (M == 2 && N == 3) {
        auto &b = game.b;

        float value = 0;

        int emptyWings = 0;
        if (b[0][0] == 0) emptyWings++;
        if (b[1][0] == 0) emptyWings++;
        if (b[0][2] == 0) emptyWings++;
        if (b[1][2] == 0) emptyWings++;

        // Black or white "pillar" life.
        if (b[0][1] == 1 && b[1][1] == 1 && emptyWings >= 2) value = 6;
        if (b[0][1] == 2 && b[1][1] == 2 && emptyWings >= 2) value = -6;

        // Extend emptyWings to all empty cnt.
        if (b[0][1] == 0) emptyWings++;
        if (b[1][1] == 0) emptyWings++;

        // Black or white "diagonal" life.
        if (b[0][0] == 1 && b[1][1] == 1 && b[0][2] == 1 && emptyWings >= 2) value = 6;
        if (b[1][0] == 1 && b[0][1] == 1 && b[1][2] == 1 && emptyWings >= 2) value = 6;
        if (b[0][0] == 2 && b[1][1] == 2 && b[0][2] == 2 && emptyWings >= 2) value = -6;
        if (b[1][0] == 2 && b[0][1] == 2 && b[1][2] == 2 && emptyWings >= 2) value = -6;

        if (value) {
            if (value - Komi > 0) return WIN;
            if (value - Komi < 0) return LOSS;
        }
    }
    if constexpr (M == 3 && N == 3) {
        auto &b = game.b;

        float value = 0;

        // Vertical pillar life
        {
            int emptyWings = 0;
            if (b[0][0] == 0) emptyWings++;
            if (b[1][0] == 0) emptyWings++;
            if (b[2][0] == 0) emptyWings++;
            if (b[0][2] == 0) emptyWings++;
            if (b[1][2] == 0) emptyWings++;
            if (b[2][2] == 0) emptyWings++;

            if (b[0][1] == 1 && b[1][1] == 1 && b[2][1] == 1 && emptyWings >= 2) value = 9;
            if (b[0][1] == 2 && b[1][1] == 2 && b[2][1] == 2 && emptyWings >= 2) value = -9;
        }

        // Horizontal pillar life
        {
            int emptyWings = 0;
            if (b[0][0] == 0) emptyWings++;
            if (b[0][1] == 0) emptyWings++;
            if (b[0][2] == 0) emptyWings++;
            if (b[2][0] == 0) emptyWings++;
            if (b[2][1] == 0) emptyWings++;
            if (b[2][2] == 0) emptyWings++;

            if (b[1][0] == 1 && b[1][1] == 1 && b[1][2] == 1 && emptyWings >= 2) value = 9;
            if (b[1][0] == 2 && b[1][1] == 2 && b[1][2] == 2 && emptyWings >= 2) value = -9;
        }

        // Pon life
        {
            int emptyWings = 0;
            if (b[0][0] == 0) emptyWings++;
            if (b[0][2] == 0) emptyWings++;
            if (b[1][1] == 0) emptyWings++;
            if (b[2][0] == 0) emptyWings++;
            if (b[2][2] == 0) emptyWings++;

            if (b[1][0] == 1 && b[1][2] == 1 && b[0][1] == 1 && b[2][1] == 1 && emptyWings >= 2) value = 9;
            if (b[1][0] == 2 && b[1][2] == 2 && b[0][1] == 2 && b[2][1] == 2 && emptyWings >= 2) value = -9;
        }

        // Anti-Pon life
        {
            int emptyWings = 0;
            if (b[0][1] == 0) emptyWings++;
            if (b[1][0] == 0) emptyWings++;
            if (b[1][2] == 0) emptyWings++;
            if (b[2][1] == 0) emptyWings++;

            if (b[0][0] == 1 && b[0][2] == 1 && b[1][1] == 1 && b[2][0] == 1 && b[2][2] == 1 && emptyWings >= 2)
                value = 9;
            if (b[0][0] == 2 && b[0][2] == 2 && b[1][1] == 2 && b[2][0] == 2 && b[2][2] == 2 && emptyWings >= 2)
                value = -9;
        }

        if (value) {
            if (value - Komi > 0) return WIN;
            if (value - Komi < 0) return LOSS;
        }
    }
    return OTHER;
}

int main() {
    printf("3x3 superko curLoss:        ");
    {using GT = RefGame<3, 3, 8.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull(11);} // 15 (150623) -qr> 11 (5006)
    printf("3x3 superko curLoss 3-pass: ");
    {using GT = RefGame<3, 3, 8.5f, 3, OTHER>; RefSearch<GT>(qr<GT>).searchFull(11);} // 16 (1031479272) -qr> 11 (9394217)
    printf("3x3 superko draw:           ");
    {using GT = RefGame<3, 3, 8.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull(11);} // 11 (5006)
    printf("3x3 superko draw 3-pass:    ");
    {using GT = RefGame<3, 3, 8.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(11);} // 11 (9394371)
    printf("2x3 superko curLoss:        ");
    {using GT = RefGame<2, 3, -0.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull(21);} // 23 (106925) -qr> 21 (30634)
    // {using GT = RefGame<2, 3, 0.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull(20);} // 22 (106925) -qr> 20 (30634)
    printf("2x3 superko curLoss 3-pass: ");
    {using GT = RefGame<2, 3, -0.5f, 3, OTHER>; RefSearch<GT>(qr<GT>).searchFull(21);} // 24 (73454676)
    // printf("2x3 superko DRAW:\n");
    // {using GT = RefGame<2, 3, -0.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull(35);} // 35+?
    // printf("2x2 superko curLoss:\n");
    // {using GT = RefGame<2, 2, -4.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, -3.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, -2.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, -1.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, -0.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, 0.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, 1.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, 2.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, 3.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, 4.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // printf("2x2 superko BLACK:\n");
    // {using GT = RefGame<2, 2, -4.5f, 2, WIN>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, -3.5f, 2, WIN>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, -2.5f, 2, WIN>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, -1.5f, 2, WIN>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, -0.5f, 2, WIN>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, 0.5f, 2, WIN>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, 1.5f, 2, WIN>; RefSearch<GT>(qr<GT>).searchFull(35);}
    // {using GT = RefGame<2, 2, 2.5f, 2, WIN>; RefSearch<GT>(qr<GT>).searchFull(35);}
    // {using GT = RefGame<2, 2, 3.5f, 2, WIN>; RefSearch<GT>(qr<GT>).searchFull(35);}
    // {using GT = RefGame<2, 2, 4.5f, 2, WIN>; RefSearch<GT>(qr<GT>).searchFull();}
    // printf("2x2 superko WHITE:\n");
    // {using GT = RefGame<2, 2, -4.5f, 2, LOSS>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, -3.5f, 2, LOSS>; RefSearch<GT>(qr<GT>).searchFull(35);}
    // {using GT = RefGame<2, 2, -2.5f, 2, LOSS>; RefSearch<GT>(qr<GT>).searchFull(35);}
    // {using GT = RefGame<2, 2, -1.5f, 2, LOSS>; RefSearch<GT>(qr<GT>).searchFull(35);}
    // {using GT = RefGame<2, 2, -0.5f, 2, LOSS>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, 0.5f, 2, LOSS>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, 1.5f, 2, LOSS>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, 2.5f, 2, LOSS>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, 3.5f, 2, LOSS>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, 4.5f, 2, LOSS>; RefSearch<GT>(qr<GT>).searchFull();}
    // printf("2x2 superko draw:\n");
    // {using GT = RefGame<2, 2, -4.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<2, 2, -3.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55);}
    // {using GT = RefGame<2, 2, -2.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55);}
    // {using GT = RefGame<2, 2, -1.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55);}
    // {using GT = RefGame<2, 2, -0.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55);}
    // {using GT = RefGame<2, 2, 0.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55);}
    // {using GT = RefGame<2, 2, 1.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55);}
    // {using GT = RefGame<2, 2, 2.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55);}
    // {using GT = RefGame<2, 2, 3.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55);}
    // {using GT = RefGame<2, 2, 4.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // printf("1x3 superko draw :\n");
    // {using GT = RefGame<1, 3, -3.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 3, -2.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 3, -1.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 3, -0.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 3, 0.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 3, 1.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 3, 2.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 3, 3.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // printf("1x4 superko draw:\n");
    // {using GT = RefGame<1, 4, -4.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 4, -3.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 4, -2.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 4, -1.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 4, -0.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 4, 0.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 4, 1.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 4, 2.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 4, 3.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 4, 4.5f, 2, DRAW>; RefSearch<GT>(qr<GT>).searchFull();}
    // printf("1x5 superko curLoss:\n");
    // {using GT = RefGame<1, 5, -5.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 5, -4.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 5, -3.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 5, -2.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 5, -1.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 5, -0.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 5, 0.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 5, 1.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 5, 2.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 5, 3.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 5, 4.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
    // {using GT = RefGame<1, 5, 5.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull();}
}