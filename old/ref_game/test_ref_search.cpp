#include "ref_game.hpp"
#include "ref_search.hpp"
#include "benson_fast.hpp"

template <typename GameType>
PlayResult qr(GameType &game) {
    // static constexpr int M = GameType::M;
    // static constexpr int N = GameType::N;
    // static constexpr float Komi = GameType::Komi;

    // // Benson only quickResolve.
    // if (1) {
    //     if constexpr (M == 3 && N == 4) { // TODO: Speculative
    //         // This hist fucker is evil when combined with forced histless adjudication in search!
    //         // if (game.hist.size() == 1 && game.b[1][1] != 1) return LOSS;
    //         if (game.bensonBlackCnt > 6) return WIN;
    //     }
    //     if constexpr (M == 4 && N == 4) { // TODO: Speculative
    //         // if (game.hist.size() == 1 && game.b[1][1] != 1) return LOSS;
    //         if (game.bensonBlackCnt > 8) return WIN;
    //     }
    //     return OTHER;
    // }

    // if constexpr (Komi > N * M) return LOSS;
    // if constexpr (Komi < -N * M) return WIN;

    // if constexpr (N == 2 && M == 2) {
    //     auto & b = game.b;
    //     if (b[0][0] == b[1][1] && b[0][1] == b[1][0]) {
    //         float value = 0;
    //         if (b[0][0] == 1 || b[0][1] == 1) value = 4;
    //         if (b[0][0] == 2 || b[0][1] == 2) value = -4;
    //         if (value) {
    //             if (value - Komi > 0) return WIN;
    //             if (value - Komi < 0) return LOSS;
    //         }
    //     }
    // }
    // if constexpr (M == 2 && N == 3) {
    //     auto &b = game.b;

    //     float value = 0;

    //     int emptyWings = 0;
    //     if (b[0][0] == 0) emptyWings++;
    //     if (b[1][0] == 0) emptyWings++;
    //     if (b[0][2] == 0) emptyWings++;
    //     if (b[1][2] == 0) emptyWings++;

    //     // Black or white "pillar" life.
    //     if (b[0][1] == 1 && b[1][1] == 1 && emptyWings >= 2) value = 6;
    //     if (b[0][1] == 2 && b[1][1] == 2 && emptyWings >= 2) value = -6;

    //     // Extend emptyWings to all empty cnt.
    //     if (b[0][1] == 0) emptyWings++;
    //     if (b[1][1] == 0) emptyWings++;

    //     // Black or white "diagonal" life.
    //     if (b[0][0] == 1 && b[1][1] == 1 && b[0][2] == 1 && emptyWings >= 2) value = 6;
    //     if (b[1][0] == 1 && b[0][1] == 1 && b[1][2] == 1 && emptyWings >= 2) value = 6;
    //     if (b[0][0] == 2 && b[1][1] == 2 && b[0][2] == 2 && emptyWings >= 2) value = -6;
    //     if (b[1][0] == 2 && b[0][1] == 2 && b[1][2] == 2 && emptyWings >= 2) value = -6;

    //     if (value) {
    //         if (value - Komi > 0) return WIN;
    //         if (value - Komi < 0) return LOSS;
    //     }
    // }
    // if constexpr (M == 3 && N == 3) {
    //     auto &b = game.b;

    //     float value = 0;

    //     // Vertical pillar life
    //     {
    //         int emptyWings = 0;
    //         if (b[0][0] == 0) emptyWings++;
    //         if (b[1][0] == 0) emptyWings++;
    //         if (b[2][0] == 0) emptyWings++;
    //         if (b[0][2] == 0) emptyWings++;
    //         if (b[1][2] == 0) emptyWings++;
    //         if (b[2][2] == 0) emptyWings++;

    //         if (b[0][1] == 1 && b[1][1] == 1 && b[2][1] == 1 && emptyWings >= 2) value = 9;
    //         if (b[0][1] == 2 && b[1][1] == 2 && b[2][1] == 2 && emptyWings >= 2) value = -9;
    //     }

    //     // Horizontal pillar life
    //     {
    //         int emptyWings = 0;
    //         if (b[0][0] == 0) emptyWings++;
    //         if (b[0][1] == 0) emptyWings++;
    //         if (b[0][2] == 0) emptyWings++;
    //         if (b[2][0] == 0) emptyWings++;
    //         if (b[2][1] == 0) emptyWings++;
    //         if (b[2][2] == 0) emptyWings++;

    //         if (b[1][0] == 1 && b[1][1] == 1 && b[1][2] == 1 && emptyWings >= 2) value = 9;
    //         if (b[1][0] == 2 && b[1][1] == 2 && b[1][2] == 2 && emptyWings >= 2) value = -9;
    //     }

    //     // Pon life
    //     {
    //         int emptyWings = 0;
    //         if (b[0][0] == 0) emptyWings++;
    //         if (b[0][2] == 0) emptyWings++;
    //         if (b[1][1] == 0) emptyWings++;
    //         if (b[2][0] == 0) emptyWings++;
    //         if (b[2][2] == 0) emptyWings++;

    //         if (b[1][0] == 1 && b[1][2] == 1 && b[0][1] == 1 && b[2][1] == 1 && emptyWings >= 2) value = 9;
    //         if (b[1][0] == 2 && b[1][2] == 2 && b[0][1] == 2 && b[2][1] == 2 && emptyWings >= 2) value = -9;
    //     }

    //     // Anti-Pon life
    //     {
    //         int emptyWings = 0;
    //         if (b[0][1] == 0) emptyWings++;
    //         if (b[1][0] == 0) emptyWings++;
    //         if (b[1][2] == 0) emptyWings++;
    //         if (b[2][1] == 0) emptyWings++;

    //         if (b[0][0] == 1 && b[0][2] == 1 && b[1][1] == 1 && b[2][0] == 1 && b[2][2] == 1 && emptyWings >= 2)
    //             value = 9;
    //         if (b[0][0] == 2 && b[0][2] == 2 && b[1][1] == 2 && b[2][0] == 2 && b[2][2] == 2 && emptyWings >= 2)
    //             value = -9;
    //     }

    //     if (value) {
    //         if (value - Komi > 0) return WIN;
    //         if (value - Komi < 0) return LOSS;
    //     }
    // }
    return OTHER;
}

int main() {
    // printf("3x4 superko curLoss:        ");
    // {using GT = RefGame<3, 4, 11.5f, 2, LOSS>; RefSearch<GT>(qr<GT>).searchFull(28);} // 23 Not enough, 10**8 nodes, LOSS or OTHER for big komi

    // {using GT = RefGame<3, 4, 3.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull(13);} // 13 enough

    printf("3x3 superko curLoss 3-pass: ");
    {using GT = RefGame<3, 3, 8.5f, 3, OTHER>; RefSearch<GT>(qr<GT>).searchFull(11);} // 16 (1031479272) -qr> 11 (9394217)
    printf("3x3 superko draw 3-pass:    ");
    {using GT = RefGame<3, 3, 8.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(11, 1, 1);} // 11 (9394371)
    printf("3x3 superko LOSS 3-pass:    ");
    {using GT = RefGame<3, 3, 8.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(11, 1, 0);} // 11 (9394371)


    printf("2x3 superko curLoss 3-pass: ");
    {using GT = RefGame<2, 3, -0.5f, 3, OTHER>; RefSearch<GT>(qr<GT>).searchFull(21);} 
    printf("2x3 superko draw 3-pass:    ");
    {using GT = RefGame<2, 3, -0.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(45, 1, 1);}
    printf("2x3 superko LOSS 3-pass:    ");
    {using GT = RefGame<2, 3, -0.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(20, 1, 0);}
    printf("2x3 superko WIN 3-pass:    ");
    {using GT = RefGame<2, 3, -0.5f, 3, WIN>; RefSearch<GT>(qr<GT>).searchFull(18, 0, 1);}

    printf("2x3 superko draw 3-pass gamut:    \n");
    {using GT = RefGame<2, 3, -6.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55, 1, 1);}
    {using GT = RefGame<2, 3, -5.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55, 1, 1);}
    {using GT = RefGame<2, 3, -4.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55, 1, 1);}
    {using GT = RefGame<2, 3, -3.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55, 1, 1);}
    {using GT = RefGame<2, 3, -2.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55, 1, 1);}
    {using GT = RefGame<2, 3, -1.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55, 1, 1);}
    {using GT = RefGame<2, 3, -0.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55, 1, 1);}
    {using GT = RefGame<2, 3, 0.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55, 1, 1);}
    {using GT = RefGame<2, 3, 1.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55, 1, 1);}
    {using GT = RefGame<2, 3, 2.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55, 1, 1);}
    {using GT = RefGame<2, 3, 3.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55, 1, 1);}
    {using GT = RefGame<2, 3, 4.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55, 1, 1);}
    {using GT = RefGame<2, 3, 5.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55, 1, 1);}
    {using GT = RefGame<2, 3, 6.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(55, 1, 1);}

    printf("4x4 superko draw 3-pass gamut:    \n");
    {using GT = RefGame<4, 4, 0.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(16, 1, 1);}
    // {using GT = RefGame<4, 4, 1.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(28, 1, 1);}
    // {using GT = RefGame<4, 4, 2.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(16, 1, 1);}
    // {using GT = RefGame<4, 4, 3.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(16, 1, 1);}
    // {using GT = RefGame<4, 4, 4.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(16, 1, 1);} 
    // {using GT = RefGame<4, 4, 5.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(16, 1, 1);}
    // {using GT = RefGame<4, 4, 6.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(16, 1, 1);}
    // {using GT = RefGame<4, 4, 7.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(16, 1, 1);}
    // {using GT = RefGame<4, 4, 8.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(16, 1, 1);}
    // {using GT = RefGame<4, 4, 9.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(16, 1, 1);}
    // {using GT = RefGame<4, 4, 10.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(16, 1, 1);}
    // {using GT = RefGame<4, 4, 11.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(16, 1, 1);} // 29 4053841685 nodes -> 0 0

    printf("3x4 superko draw 3-pass gamut:    \n");
    {using GT = RefGame<3, 4, -6.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(17, 1, 1);} // 17 1477377 nodes -> 1
    {using GT = RefGame<3, 4, -5.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(17, 1, 1);} // 17 1379894 nodes -> 1
    {using GT = RefGame<3, 4, -4.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(17, 1, 1);} // 17 1279484 nodes -> 1
    {using GT = RefGame<3, 4, -3.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(17, 1, 1);} // 17 597044 nodes -> 1
    {using GT = RefGame<3, 4, -2.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(17, 1, 1);} // 17 503663 nodes -> 1
    {using GT = RefGame<3, 4, -1.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(17, 1, 1);} // 17 325752 nodes -> 1
    {using GT = RefGame<3, 4, -0.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(16, 1, 1);} // 16 156377 nodes -> 1
    {using GT = RefGame<3, 4, 0.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 1);} // 390130 nodes -> 1
    {using GT = RefGame<3, 4, 1.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 1);} // 670833 nodes -> 1
    {using GT = RefGame<3, 4, 2.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 1);} // 1635333 nodes -> 1
    {using GT = RefGame<3, 4, 3.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 1);} // 2021947 nodes -> 1
    {using GT = RefGame<3, 4, 4.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(32, 1, 1);} // 46100484 nodes -> 0
    {using GT = RefGame<3, 4, 5.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(32, 1, 1);} // 144486981 nodes -> 0
    {using GT = RefGame<3, 4, 6.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(32, 1, 1);}
    {using GT = RefGame<3, 4, 7.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(32, 1, 1);}
    {using GT = RefGame<3, 4, 8.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(32, 1, 1);}
    {using GT = RefGame<3, 4, 9.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(32, 1, 1);}
    {using GT = RefGame<3, 4, 10.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(32, 1, 1);}
    {using GT = RefGame<3, 4, 11.5f, 3, DRAW>; RefSearch<GT>(qr<GT>).searchFull(32, 1, 1);} 

    printf("3x4 superko LOSS 3-pass gamut:    \n");
    // {using GT = RefGame<3, 4, -6.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);}
    // {using GT = RefGame<3, 4, -5.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);}
    // {using GT = RefGame<3, 4, -4.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);}
    // {using GT = RefGame<3, 4, -3.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);}
    // {using GT = RefGame<3, 4, -2.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);}
    // {using GT = RefGame<3, 4, -1.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);}
    // {using GT = RefGame<3, 4, -0.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);}
    // {using GT = RefGame<3, 4, 0.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);} // 3829112 nodes -> 1
    // {using GT = RefGame<3, 4, 1.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);} // 4792844 nodes -> 1
    // {using GT = RefGame<3, 4, 2.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);} // 7786280 nodes -> 1
    // {using GT = RefGame<3, 4, 3.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);} // 24949035 nodes -> 1
    // {using GT = RefGame<3, 4, 4.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);} // 568343848 nodes -> -1
    // {using GT = RefGame<3, 4, 5.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);}
    // {using GT = RefGame<3, 4, 6.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);}
    // {using GT = RefGame<3, 4, 7.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);}
    // {using GT = RefGame<3, 4, 8.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);}
    // {using GT = RefGame<3, 4, 9.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);}
    // {using GT = RefGame<3, 4, 10.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);}
    // {using GT = RefGame<3, 4, 11.5f, 3, LOSS>; RefSearch<GT>(qr<GT>).searchFull(24, 1, 0);}

    // printf("2x3 superko curLoss:        ");
    // {using GT = RefGame<2, 3, -0.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull(21);} // 23 (106925) -qr> 21 (30634)
    // {using GT = RefGame<2, 3, 0.5f, 2, OTHER>; RefSearch<GT>(qr<GT>).searchFull(20);} // 22 (106925) -qr> 20 (30634)
    // printf("2x3 superko curLoss 3-pass: ");
    // {using GT = RefGame<2, 3, -0.5f, 3, OTHER>; RefSearch<GT>(qr<GT>).searchFull(21);} // 24 (73454676)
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