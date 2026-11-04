// The immortal stone lemma, tested exhaustively on small boards.
//
// Game: RefGameMarkov's rules (ref_game_markov.hpp), plus a set of immortal stones: fixed stones of
// either colour that nobody plays on and that are never captured (a chain containing one never
// is). They count for their colour in the area score.
//
// Lemma (for player P): s' = s with an immortal P stone put on point x (empty, or replacing any
// stone), the opponent's chains left without liberties removed. Then P's result in s' is at least
// P's result in s (loss < draw < win), at every komi.
//   version A: a ko ban stays as it was (cleared if its point is gone);
//   version B: with P to move, P's ko ban is cleared too.
// The lemma claims it with P to move; we also count the opponent to move (a stronger claim).
//   g++ -std=c++20 -O3 -march=native -fopenmp immortal_lemma.cpp -o immortal_lemma && ./immortal_lemma M N
//   (3x5: 46 minutes on 2 cores, 2 GB; 4x4 and 3x6 need a big machine). old_retro/immortal_lemma_check.cpp
//   checks the solver without immortal stones against DenseRetro.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <tuple>
#include <unordered_map>
#include <vector>
typedef uint32_t u32;
#ifndef NO_MAIN
typedef uint64_t u64;
#endif

static int M, N, C;
static u32 FULL, NOT_LEFT, NOT_RIGHT;
static u32 nbr(u32 s) { return ((s << N) | (s >> N) | ((s & NOT_RIGHT) << 1) | ((s & NOT_LEFT) >> 1)) & FULL; }
static u32 fill(u32 set, u32 seed) { // the parts of set connected to seed
    u32 a = set & seed, prev = 0;
    while (a != prev) prev = a, a |= set & nbr(a);
    return a;
}
// Stones of `own` whose chain has a liberty or an immortal stone.
static u32 alive(u32 own, u32 empty, u32 imm) { return fill(own, nbr(empty) | imm); }

struct Game {
    u32 IB = 0, IW = 0; // immortal stones
    std::vector<u32> bb, ww;      // legal boards
    std::unordered_map<u64, u32> id;
    std::vector<int> score;       // area: black - white
    // States, compact: board bi has boardBase[bi] + p (p = 0, 1: no ko) and after them its ko states
    // (the ones some move produces, plus any asked for in build()).
    std::vector<u64> boardBase;
    std::vector<uint8_t> stP;     // player of a state
    std::vector<int8_t> stKo;     // ko point of a state, -1 none
    std::vector<u32> stBoard;
    std::vector<u64> start;       // CSR children (stone moves only) per state
    std::vector<u32> kids;

    u64 key(u32 b, u32 w) const { return (u64)b | (u64)w << 32; }
    // The state (board bi, player p, ko), or ~0 if there is no such state.
    u64 sid(u32 bi, int p, int ko) const {
        if (ko < 0) return boardBase[bi] + p;
        for (u64 s = boardBase[bi] + 2; s < boardBase[bi + 1]; s++)
            if (stP[s] == p && stKo[s] == ko) return s;
        return ~0ULL;
    }
    u64 states() const { return stP.size(); }
    int area(u32 b, u32 w) const {
        u32 e = FULL & ~(b | w);
        int s = __builtin_popcount(b) - __builtin_popcount(w);
        for (u32 left = e; left;) {
            u32 r = fill(e, left & -left);
            left &= ~r;
            bool tb = nbr(r) & b, tw = nbr(r) & w;
            s += (tb && !tw ? 1 : tw && !tb ? -1 : 0) * __builtin_popcount(r);
        }
        return s;
    }
    // A stone move: returns false if illegal; else the new board and ko point.
    bool play(u32 b, u32 w, int p, int ko, int x, u32 &b2, u32 &w2, int &ko2) const {
        u32 X = 1u << x;
        if (((b | w) & X) || x == ko) return false;
        u32 own = (p == 0 ? b : w) | X, opp = p == 0 ? w : b, imm = IB | IW;
        u32 e = FULL & ~(own | opp);
        u32 oppAlive = alive(opp, e, imm & opp);
        u32 dead     = opp & ~oppAlive;
        opp &= ~dead, e |= dead;
        if (!(alive(own, e, imm & own) & X)) return false; // suicide
        ko2 = -1;
        if (__builtin_popcount(dead) == 1 && !(nbr(X) & own) && __builtin_popcount(nbr(X) & e) == 1) ko2 = __builtin_ctz(dead);
        b2 = p == 0 ? own : opp, w2 = p == 0 ? opp : own;
        return true;
    }
    // Boards first (needed to name extra ko states), then build().
    void boards() {
        const u32 freeMask = FULL & ~(IB | IW);
        std::vector<int> freePts;
        for (int i = 0; i < C; i++)
            if (freeMask >> i & 1) freePts.push_back(i);
        const int n = (int)freePts.size();
        u64 total = 1;
        for (int i = 0; i < n; i++) total *= 3;
        for (u64 t = 0; t < total; t++) {
            u32 b = IB, w = IW;
            u64 v = t;
            for (int i = 0; i < n; i++, v /= 3) {
                if (v % 3 == 1) b |= 1u << freePts[i];
                if (v % 3 == 2) w |= 1u << freePts[i];
            }
            u32 e = FULL & ~(b | w);
            if (alive(b, e, IB) != b || alive(w, e, IW) != w) continue;
            id[key(b, w)] = (u32)bb.size();
            bb.push_back(b), ww.push_back(w), score.push_back(area(b, w));
        }
    }
    // extra: more ko states (board, player, ko) to have, beyond those moves produce.
    void build(std::vector<std::tuple<u32, int, int>> extra = {}) {
        const u32 NB = (u32)bb.size();
        // Ko states: every one some move produces (a move from a ko state produces what the same
        // move from the board without the ko does, so the no-ko states suffice).
        std::vector<std::vector<std::pair<uint8_t, int8_t>>> kos(NB);
#pragma omp parallel
        {
            std::vector<std::tuple<u32, int, int>> loc;
#pragma omp for schedule(dynamic, 1024) nowait
            for (long long bi = 0; bi < NB; bi++)
                for (int p = 0; p < 2; p++)
                    for (int x = 0; x < C; x++) {
                        u32 b2, w2;
                        int ko2;
                        if (play(bb[bi], ww[bi], p, -1, x, b2, w2, ko2) && ko2 >= 0) loc.push_back({id.at(key(b2, w2)), 1 - p, ko2});
                    }
#pragma omp critical(kos)
            for (auto [b, p, k] : loc) kos[b].push_back({(uint8_t)p, (int8_t)k});
        }
        for (auto [b, p, k] : extra) kos[b].push_back({(uint8_t)p, (int8_t)k});
        boardBase.assign(NB + 1, 0);
        u64 run = 0;
        for (u32 bi = 0; bi < NB; bi++) {
            auto &v = kos[bi];
            std::sort(v.begin(), v.end());
            v.erase(std::unique(v.begin(), v.end()), v.end());
            boardBase[bi] = run;
            run += 2 + v.size();
        }
        boardBase[NB] = run;
        stP.resize(run), stKo.resize(run), stBoard.resize(run);
        for (u32 bi = 0; bi < NB; bi++) {
            u64 s = boardBase[bi];
            stP[s] = 0, stKo[s] = -1, stP[s + 1] = 1, stKo[s + 1] = -1, stBoard[s] = stBoard[s + 1] = bi;
            for (size_t j = 0; j < kos[bi].size(); j++) stP[s + 2 + j] = kos[bi][j].first, stKo[s + 2 + j] = kos[bi][j].second, stBoard[s + 2 + j] = bi;
        }
        kos.clear(), kos.shrink_to_fit();
        // Children, two passes (count, then fill).
        std::vector<uint8_t> cnt(run);
#pragma omp parallel for schedule(dynamic, 4096)
        for (long long s = 0; s < (long long)run; s++) {
            int c = 0;
            for (int x = 0; x < C; x++) {
                u32 b2, w2;
                int ko2;
                c += play(bb[stBoard[s]], ww[stBoard[s]], stP[s], stKo[s], x, b2, w2, ko2);
            }
            cnt[s] = (uint8_t)c;
        }
        start.assign(run + 1, 0);
        for (u64 s = 0; s < run; s++) start[s + 1] = start[s] + cnt[s];
        cnt.clear(), cnt.shrink_to_fit();
        kids.resize(start[run]);
#pragma omp parallel for schedule(dynamic, 4096)
        for (long long s = 0; s < (long long)run; s++) {
            u64 j = start[s];
            for (int x = 0; x < C; x++) {
                u32 b2, w2;
                int ko2;
                if (!play(bb[stBoard[s]], ww[stBoard[s]], stP[s], stKo[s], x, b2, w2, ko2)) continue;
                kids[j++] = (u32)sid(id.at(key(b2, w2)), 1 - stP[s], ko2);
            }
        }
    }
    // Black's result at komi k for every state: 2 win, 1 draw, 0 loss (least fixpoints).
    std::vector<uint8_t> solve(float komi) const {
        const u64 S = states();
        std::vector<uint8_t> bw(S, 0), wwin(S, 0);
        for (int colour = 0; colour < 2; colour++) {
            std::vector<uint8_t> &win = colour == 0 ? bw : wwin; // colour 0: black forces a win
            for (bool changed = true; changed;) {
                changed = false;
#pragma omp parallel for schedule(dynamic, 4096) reduction(|| : changed)
                for (u64 s = 0; s < S; s++) {
                    if (win[s]) continue;
                    const u32 bi = stBoard[s];
                    const int p = stP[s], ko = stKo[s];
                    const bool blackAhead = score[bi] > komi;
                    // the pass
                    bool passWins; // the pass is good for `colour`
                    const u64 after = boardBase[bi] + (1 - p);
                    const bool moverAhead = p == 0 ? blackAhead : !blackAhead;
                    if (ko < 0 && !moverAhead) passWins = (colour == 0) == blackAhead; // the game ends
                    else passWins = win[after];
                    bool w;
                    if (p == colour) { // colour to move: one good option
                        w = passWins;
                        for (u64 j = start[s]; !w && j < start[s + 1]; j++) w = win[kids[j]];
                    } else { // the other to move: every option good
                        w = passWins;
                        for (u64 j = start[s]; w && j < start[s + 1]; j++) w = win[kids[j]];
                    }
                    if (w) win[s] = 1, changed = true;
                }
            }
        }
        std::vector<uint8_t> r(S, 1);
        for (u64 s = 0; s < S; s++) r[s] = bw[s] ? 2 : wwin[s] ? 0 : 1;
        return r;
    }
};

#ifndef NO_MAIN
int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s M N\n", argv[0]); return 2; }
    M = atoi(argv[1]), N = atoi(argv[2]), C = M * N;
    FULL = (1u << C) - 1;
    u32 colL = 0, colR = 0;
    for (int r = 0; r < M; r++) colL |= 1u << (r * N), colR |= 1u << (r * N + N - 1);
    NOT_LEFT = FULL & ~colL, NOT_RIGHT = FULL & ~colR;

    Game g0;
    g0.boards();
    g0.build();
    printf("%dx%d: %zu legal boards, %llu states, %zu child links; %d games with an immortal stone\n", M, N, g0.bb.size(),
           (unsigned long long)g0.states(), g0.kids.size(), 2 * C);
    fflush(stdout);
    std::vector<float> komis;
    for (float komi = -C + 0.5f; komi < C; komi += 1) komis.push_back(komi);
    std::vector<std::vector<uint8_t>> r0(komis.size());
    for (size_t i = 0; i < komis.size(); i++) r0[i] = g0.solve(komis[i]);

    // s' of a state s of g0, for the game with P's immortal stone on x: board, ko (version A).
    auto image = [&](const Game &g, u64 s, int x, int P, int &what, int &removed, u32 &bi2, int &ko2) {
        const u32 bi = g0.stBoard[s], X = 1u << x;
        u32 own = P == 0 ? g0.bb[bi] : g0.ww[bi], opp = P == 0 ? g0.ww[bi] : g0.bb[bi];
        what = (own & X) ? 1 : (opp & X) ? 2 : 0;
        own |= X, opp &= ~X;
        u32 e = FULL & ~(own | opp), dead = opp & ~alive(opp, e, 0);
        opp &= ~dead;
        removed = dead != 0;
        bi2 = g.id.at(g.key(P == 0 ? own : opp, P == 0 ? opp : own));
        const int ko = g0.stKo[s];
        ko2 = (ko >= 0 && ko != x) ? ko : -1;
    };
    // Counters: [version A/B][P to move / opponent to move][x was empty / P's / opponent's][removal]
    u64 tested[2][2][3][2] = {}, worse[2][2][3][2] = {};
    int shown = 0;
    for (int x = 0; x < C; x++)
        for (int P = 0; P < 2; P++) {
            Game g;
            (P == 0 ? g.IB : g.IW) = 1u << x;
            g.boards();
            std::vector<std::tuple<u32, int, int>> extra; // the ko states the images need
            for (u64 s = 0; s < g0.states(); s++)
                if (g0.stKo[s] >= 0) {
                    int what, removed, ko2;
                    u32 bi2;
                    image(g, s, x, P, what, removed, bi2, ko2);
                    if (ko2 >= 0) extra.push_back({bi2, g0.stP[s], ko2});
                }
            g.build(extra);
            for (size_t ki = 0; ki < komis.size(); ki++) {
                const float komi = komis[ki];
                const auto rx = g.solve(komi);
                const auto &R0 = r0[ki];
                for (u64 s = 0; s < g0.states(); s++) {
                    int what, removed, ko2;
                    u32 bi2;
                    image(g, s, x, P, what, removed, bi2, ko2);
                    const int p = g0.stP[s], ko = g0.stKo[s];
                    for (int ver = 0; ver < 2; ver++) {
                        const int k = (ver == 1 && p == P) ? -1 : ko2;
                        const u64 s2 = g.sid(bi2, p, k);
                        const int before = P == 0 ? R0[s] : 2 - R0[s], after = P == 0 ? rx[s2] : 2 - rx[s2];
                        const int tomove = p == P ? 0 : 1;
                        tested[ver][tomove][what][removed]++;
                        if (after < before) {
                            worse[ver][tomove][what][removed]++;
                            if (shown < 12) {
                                shown++;
                                const u32 bi = g0.stBoard[s];
                                printf("  counterexample (version %c, komi %.1f, %s's immortal stone on %d,%d, %s to move%s): %s -> %s\n",
                                       'A' + ver, komi, P == 0 ? "black" : "white", x / N, x % N, p == 0 ? "black" : "white",
                                       ko >= 0 ? ", ko" : "", before == 2 ? "win" : before == 1 ? "draw" : "loss",
                                       after == 2 ? "win" : after == 1 ? "draw" : "loss");
                                for (int r = 0; r < M; r++) {
                                    printf("     ");
                                    for (int c = 0; c < N; c++) {
                                        int q = r * N + c;
                                        printf(" %c", (g0.bb[bi] >> q & 1) ? 'X' : (g0.ww[bi] >> q & 1) ? 'O' : q == ko ? '*' : '.');
                                    }
                                    printf("\n");
                                }
                            }
                        }
                    }
                }
            }
            printf("  immortal %s stone on %d,%d done\n", P == 0 ? "black" : "white", x / N, x % N);
            fflush(stdout);
        }
    const char *whatName[3] = {"empty point", "own stone", "opponent's stone"};
    for (int ver = 0; ver < 2; ver++)
        for (int tm = 0; tm < 2; tm++) {
            printf("version %c, %s to move:\n", 'A' + ver, tm == 0 ? "the player" : "the opponent");
            for (int w = 0; w < 3; w++)
                for (int rm = 0; rm < 2; rm++)
                    if (tested[ver][tm][w][rm])
                        printf("  on an %s%s: %llu cases, %llu worse\n", whatName[w], rm ? ", opponent chains removed" : "",
                               (unsigned long long)tested[ver][tm][w][rm], (unsigned long long)worse[ver][tm][w][rm]);
        }
}
#endif
