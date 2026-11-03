// A line of play through two certificates (certificate.hpp) of the same start: a black proof at
// komi KOMIB and a white proof at komi KOMIW (KOMIB < KOMIW, e.g. 3.5 and 4.5 on 6x6). Black's
// moves come from black's proof, white's from white's. Every position on the line is won by black
// at KOMIB and by white at KOMIW, so neither side ever lets the value leave the bracket between
// the two: optimal play as far as the two komis can tell.
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=6 -DRN=6 -DKOMIB=3.5f -DKOMIW=4.5f certificate_line.cpp -o cline
//   ./cline BLACK.cert WHITE.cert [-S MOVES] [-long] [-boards] [-T PATH]... [-maxply N]
// -S       the start the certificates were made from (as forward_solve -S)
// -long    at each move take the proof's child with the HIGHEST rank below the position's (the line
//          stays in the proofs as long as it can); default: the lowest (the fastest way to a
//          decided position). Ties: the first in move-generator order.
// -boards  print the board after every move
// -T PATH  the wall tables (as forward_solve -T; loaded once, asked at both komis). Without them the line
//          ends where a proof ends: at a position an adjudicator decided. With them it goes on to
//          the end of the game: where the mover's proof has no move, the mover plays a move whose
//          position its tables (at its komi) still decide as its win, or one back into its proof.
//          The pass first (if it is such a move), else the first in move order. Every such move
//          keeps the line inside the bracket, but the tables give no ranks, so nothing forces
//          progress: the line stops at a repeated position or after -maxply moves (default 1000).
// The end of the game: a move that ends the game at either komi. Within the bracket that is a pass
// by the player behind at the OTHER side's komi (at the true value v, KOMIB < v < KOMIW, each side
// is ahead at its own komi): it ends the other side's game, won by the other side.
#include "adjudicators.hpp"
#include "certificate.hpp"
#include <bit>
#include <cstdio>
#include <cstring>
#include <set>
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
using FB = CB::Fast;
constexpr int C = RM * RN;

static CW::St toW(const St &s) { return CW::St{s.b, s.w, s.ko, s.player}; }
static St fromW(const CW::St &s) { return St{s.b, s.w, s.ko, s.player}; }
static std::string moveName(int mv) { return mv < 0 ? "pass" : std::to_string(mv / RN) + "," + std::to_string(mv % RN); }
static void board(const St &s) {
    for (int c = 0; c < C; c++)
        printf("%s%c%s", c % RN ? " " : "      ", (s.b >> c & 1) ? 'X' : (s.w >> c & 1) ? 'O' : c == s.ko ? '*' : '.', c % RN == RN - 1 ? "\n" : "");
}
// Area margin (black minus white): stones, plus empty regions that touch one colour only.
static int margin(const St &s) {
    const auto e = FB::FULL & ~(s.b | s.w);
    return std::popcount(s.b) - std::popcount(s.w) + std::popcount(FB::fill(e, FB::nbr(s.b))) - std::popcount(FB::fill(e, FB::nbr(s.w)));
}
static std::string firstLine(const std::string &s) { return s.substr(0, s.find('\n')); }

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc < 3) {
        fprintf(stderr, "usage: %s BLACK.cert WHITE.cert [-S MOVES] [-long] [-boards] [-T PATH]... [-maxply N]\n", argv[0]);
        return 2;
    }
    CB black;
    CW white;
    if (!black.read(argv[1]) || !white.read(argv[2])) return 1;
    if (black.prover != 1 || white.prover != 2) { fprintf(stderr, "the first certificate must be black's, the second white's\n"); return 2; }
    bool longest = false, boards = false;
    int maxPly = 1000;
    std::vector<int> startMoves;
    std::vector<std::string> tablePaths;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "-long")) longest = true;
        else if (!strcmp(argv[i], "-boards")) boards = true;
        else if (!strcmp(argv[i], "-T") && i + 1 < argc) tablePaths.push_back(argv[++i]);
        else if (!strcmp(argv[i], "-maxply") && i + 1 < argc) maxPly = atoi(argv[++i]);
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
        FB::moves(s, [&](int mv, PlayResult r, const St &c) {
            if (mv == want) ok = r == OTHER, s = c;
            return mv != want;
        });
        if (!ok) { fprintf(stderr, "-S: illegal move, or the game ends\n"); return 2; }
    }
    if (CB::keyOf(s) != black.root || CW::keyOf(toW(s)) != white.root) { fprintf(stderr, "the certificates are not for this start (-S)\n"); return 2; }
    printf("%dx%d: black's proof at komi %.1f (%zu entries), white's at komi %.1f (%zu entries)\n", RM, RN, black.komi,
           black.entries.size(), white.komi, white.entries.size());

    // The tables: they hold every komi, so one copy, asked at black's komi for black's moves and at
    // white's for white's.
    TableAdjudicators<RM, RN, KOMIB> tab;
    const bool tables = !tablePaths.empty();
    if (tables) {
        if (!tab.load(tablePaths)) return 1;
        printf("  tables: %s\n", tab.names().empty() ? "none fit this board" : tab.names().c_str());
    }

    std::vector<int> line;
    std::set<CB::Key> seen{CB::keyOf(s)};
    std::string how;
    bool inTables = false; // once a proof has ended
    for (int ply = 0;; ply++) {
        if (ply >= maxPly) { how = "stopped after -maxply moves"; break; }
        const int mover = s.player;
        const char *who = mover == 1 ? "black" : "white";
        const long rk   = mover == 1 ? black.rankOf(CB::keyOf(s)) : white.rankOf(CW::keyOf(toW(s)));
        // Every move of the mover, at its komi: the move, how it ends (OTHER: it does not), the child.
        struct Kid {
            int mv;
            PlayResult r;
            St c;
        };
        std::vector<Kid> kids;
        if (mover == 1) FB::moves(s, [&](int mv, PlayResult r, const St &c) { kids.push_back({mv, r, c}); return true; });
        else CW::Fast::moves(toW(s), [&](int mv, PlayResult r, const CW::St &c) { kids.push_back({mv, r, fromW(c)}); return true; });
        auto childRank = [&](const Kid &k) -> long { // in the mover's proof: 0 = a winning end, -1 = not there
            if (k.r != OTHER) return (k.r == WIN) == (mover == 1) ? 0 : -1;
            return mover == 1 ? black.rankOf(CB::keyOf(k.c)) : white.rankOf(CW::keyOf(toW(k.c)));
        };
        int pick = -1;
        std::string note;
        if (rk > 0) { // the mover's proof: a child settled below the position's rank
            long best = -1;
            for (size_t i = 0; i < kids.size(); i++) {
                const long v = childRank(kids[i]);
                if (v < 0 || v >= rk) continue;
                if (best < 0 || (longest ? v > best : v < best)) best = v, pick = (int)i;
            }
            if (pick < 0) { how = "*** no move of the proof here: the certificate is not valid"; break; }
            note = "rank " + std::to_string(rk) + " -> " + std::to_string(best);
        } else { // the mover's proof ends here: an adjudicator decided this position for the mover
            if (!tables) {
                how = std::string("decided for ") + who + " by adjudication (" + who + "'s proof; -T plays on with the tables)";
                break;
            }
            if (!inTables) printf("  -- %s's proof ends here: on with the tables\n", who);
            inTables = true;
            // A winning end; else a child back in the proof (least rank); else the pass, else the
            // first move, whose position the tables decide as the mover's win.
            long bestRank = -1;
            int inProof = -1, byTable = -1;
            std::string tableWho;
            for (size_t i = 0; i < kids.size() && pick < 0; i++) {
                const Kid &k = kids[i];
                if (k.r != OTHER) {
                    if ((k.r == WIN) == (mover == 1)) pick = (int)i, note = "the game ends";
                    continue;
                }
                const long v = childRank(k);
                if (v > 0 && (bestRank < 0 || v < bestRank)) bestRank = v, inProof = (int)i;
                if (byTable < 0) {
                    std::string w;
                    const int a = tab.decideAt(k.c, mover == 1 ? KOMIB : KOMIW, &w);
                    if (a == (mover == 1 ? 1 : -1)) byTable = (int)i, tableWho = firstLine(w);
                }
            }
            if (pick < 0 && inProof >= 0) pick = inProof, note = "back in the proof, rank " + std::to_string(bestRank);
            else if (pick < 0 && byTable >= 0) pick = byTable, note = "table: " + tableWho;
            if (pick < 0) { how = std::string("*** no move that the tables decide as ") + who + "'s win"; break; }
        }
        const Kid k = kids[pick];
        line.push_back(k.mv);
        const int m = margin(k.c);
        printf("  %3d. %s %-5s (%s)  margin %+d\n", ply + 1, who, moveName(k.mv).c_str(), note.c_str(), m);
        // The same move at the other side's komi: only a pass can end the game, by the passer's
        // standing at that komi.
        PlayResult other = OTHER;
        if (k.mv < 0 && s.ko < 0) {
            const bool aheadOther = mover == 1 ? CW::Fast::blackAhead(s.b, s.w) : FB::blackAhead(s.b, s.w);
            if ((mover == 1) != aheadOther) other = aheadOther ? WIN : LOSS;
        }
        s = k.c;
        if (boards) board(s);
        if (k.r != OTHER) {
            char b[96];
            snprintf(b, sizeof b, "the game ends at komi %.1f, %s wins", mover == 1 ? KOMIB : KOMIW, k.r == WIN ? "black" : "white");
            how = b;
            break;
        }
        if (other != OTHER) {
            char b[160];
            snprintf(b, sizeof b, "%s passes behind at komi %.1f: the game ends there, %s wins (at komi %.1f %s is ahead)", who,
                     mover == 1 ? KOMIW : KOMIB, other == WIN ? "black" : "white", mover == 1 ? KOMIB : KOMIW, who);
            how = b;
            break;
        }
        if (!seen.insert(CB::keyOf(s)).second) { how = "the position repeats (the tables give no progress)"; break; }
        if (!tables && (mover == 1 ? black.rankOf(CB::keyOf(s)) : white.rankOf(CW::keyOf(toW(s)))) == 0) {
            how = std::string("decided for ") + who + " by adjudication (" + who + "'s proof)";
            break;
        }
    }
    printf("  line: ");
    for (int mv : line) printf("%s ", moveName(mv).c_str());
    printf("\n  end: %s; area margin %+d, %s to move:\n", how.c_str(), margin(s), s.player == 1 ? "black" : "white");
    board(s);
    return 0;
}
