// A line of play through two certificates (certificate.hpp) of the same start: a black proof at
// komi KOMIB and a white proof at komi KOMIW (KOMIB < KOMIW, e.g. 3.5 and 4.5 on 6x6). Black's
// moves come from black's proof, white's from white's. Every position on the line is won by black
// at KOMIB and by white at KOMIW, so neither side ever lets the value leave the bracket between
// the two: optimal play as far as the two komis can tell. The line ends where one proof ends: a
// position decided by an adjudicator, or the end of the game. No tables are needed (the certificates
// hold the adjudicated positions the provers move into).
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=6 -DRN=6 -DKOMIB=3.5f -DKOMIW=4.5f certificate_line.cpp -o cline
//   ./cline BLACK.cert WHITE.cert [-S MOVES] [-long] [-boards]
// -S       the start the certificates were made from (as forward_solve -S)
// -long    at each move take the proof's child with the HIGHEST rank below the position's (the line
//          stays in the proofs as long as it can); default: the lowest (the fastest way to a
//          decided position). Ties: the first in move-generator order.
// -boards  print the board after every move
#include "certificate.hpp"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifndef KOMIB
#define KOMIB 3.5f
#endif
#ifndef KOMIW
#define KOMIW 4.5f
#endif
using CB = Certificate<RM, RN, KOMIB>;
using CW = Certificate<RM, RN, KOMIW>;
using St = CB::St; // (CW::St has the same fields)
constexpr int C = RM * RN;

static CW::St toW(const St &s) { return CW::St{s.b, s.w, s.ko, s.player}; }
static std::string moveName(int mv) { return mv < 0 ? "pass" : std::to_string(mv / RN) + "," + std::to_string(mv % RN); }
static void board(const St &s) {
    for (int c = 0; c < C; c++)
        printf("%s%c%s", c % RN ? " " : "      ", (s.b >> c & 1) ? 'X' : (s.w >> c & 1) ? 'O' : c == s.ko ? '*' : '.', c % RN == RN - 1 ? "\n" : "");
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc < 3) { fprintf(stderr, "usage: %s BLACK.cert WHITE.cert [-S MOVES] [-long] [-boards]\n", argv[0]); return 2; }
    CB black;
    CW white;
    if (!black.read(argv[1]) || !white.read(argv[2])) return 1;
    if (black.prover != 1 || white.prover != 2) { fprintf(stderr, "the first certificate must be black's, the second white's\n"); return 2; }
    bool longest = false, boards = false;
    std::vector<int> startMoves;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "-long")) longest = true;
        else if (!strcmp(argv[i], "-boards")) boards = true;
        else if (!strcmp(argv[i], "-S") && i + 1 < argc) {
            for (char *tok = strtok(argv[++i], " ;"); tok; tok = strtok(nullptr, " ;")) {
                int r, c;
                if (!strcmp(tok, "pass")) startMoves.push_back(-1);
                else if (sscanf(tok, "%d,%d", &r, &c) == 2 && r >= 0 && r < RM && c >= 0 && c < RN) startMoves.push_back(r * RN + c);
                else { fprintf(stderr, "-S: bad move '%s'\n", tok); return 2; }
            }
        } else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    St s{0, 0, -1, 1};
    for (int want : startMoves) {
        bool ok = false;
        CB::Fast::moves(s, [&](int mv, PlayResult r, const St &c) {
            if (mv == want) ok = r == OTHER, s = c;
            return mv != want;
        });
        if (!ok) { fprintf(stderr, "-S: illegal move, or the game ends\n"); return 2; }
    }
    if (CB::keyOf(s) != black.root || CW::keyOf(toW(s)) != white.root) { fprintf(stderr, "the certificates are not for this start (-S)\n"); return 2; }
    printf("%dx%d: black's proof at komi %.1f (%zu entries), white's at komi %.1f (%zu entries)\n", RM, RN, black.komi,
           black.entries.size(), white.komi, white.entries.size());

    // The mover's child to play: in the mover's proof, settled below the position's rank.
    std::vector<int> line;
    std::string how;
    for (int ply = 0;; ply++) {
        const int mover = s.player;
        const long rk   = mover == 1 ? black.rankOf(CB::keyOf(s)) : white.rankOf(CW::keyOf(toW(s)));
        if (rk < 0) { // not in the mover's proof: it is decided for the mover there by an adjudicator
            how = std::string("decided for ") + (mover == 1 ? "black" : "white") + " by adjudication (" + (mover == 1 ? "black" : "white") +
                  "'s proof)";
            break;
        }
        if (rk == 0) {
            how = std::string("decided for ") + (mover == 1 ? "black" : "white") + " by adjudication";
            break;
        }
        int bestMv = -2;
        long best  = -1;
        St next{};
        PlayResult nextR = OTHER;
        auto consider = [&](int mv, PlayResult r, const St &c) {
            long v;
            if (r != OTHER) v = (r == WIN) == (mover == 1) ? 0 : -1;
            else v = mover == 1 ? black.rankOf(CB::keyOf(c)) : white.rankOf(CW::keyOf(toW(c)));
            if (v < 0 || v >= rk) return true;
            if (best < 0 || (longest ? v > best : v < best)) best = v, bestMv = mv, next = c, nextR = r;
            return true;
        };
        // The pass decides by the mover's komi, so each side's moves come from its own build.
        if (mover == 1) CB::Fast::moves(s, consider);
        else CW::Fast::moves(toW(s), [&](int mv, PlayResult r, const CW::St &c) { return consider(mv, r, St{c.b, c.w, c.ko, c.player}); });
        if (bestMv == -2) { how = "*** no move of the proof here: the certificate is not valid"; break; }
        line.push_back(bestMv);
        printf("  %3d. %s %-5s (rank %ld -> %ld)\n", ply + 1, mover == 1 ? "black" : "white", moveName(bestMv).c_str(), rk, best);
        s = next;
        if (boards) board(s);
        if (nextR != OTHER) {
            how = std::string("the game ends, ") + (nextR == WIN ? "black wins" : "white wins");
            break;
        }
        if (best == 0) {
            how = std::string("decided for ") + (mover == 1 ? "black" : "white") + " by adjudication (" + (mover == 1 ? "black" : "white") +
                  "'s proof)";
            break;
        }
    }
    printf("  line: ");
    for (int mv : line) printf("%s ", moveName(mv).c_str());
    printf("\n  end: %s, %s to move:\n", how.c_str(), s.player == 1 ? "black" : "white");
    board(s);
    return 0;
}
