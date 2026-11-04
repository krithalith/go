// The hole game: can the opponent live in a hole? H is a set of points (a polyomino), every point
// around it an immortal stone of P. O moves first inside H, P answers inside H; either may pass;
// two passes in a row end it. P wins if no O stone is left in H at the end; anything else
// (O stones left, or play going on forever) counts for O. Rules inside H as RefGameMarkov:
// captures, no suicide, simple ko.
//   g++ -std=c++20 -O3 -march=native -fopenmp hole_game.cpp -o hole && ./hole MAXSIZE   (-DQMODE=1: property Q)
//   -> for every hole shape up to MAXSIZE points (up to symmetry): can O live?
//   -DQMODE=2: the threat count. tau = the most O stones in a row (P passing each time) after which
//   P, to move, still keeps H clean: tau = 1 means O's first move in H is already a threat P must answer.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <vector>
typedef uint32_t u32;
typedef uint64_t u64;
#ifndef QMODE
#define QMODE 0
#endif

struct Hole {
    int n;
    std::vector<u32> adj;    // neighbours inside H
    std::vector<int> border; // has a neighbour outside H (an immortal P stone)
    u32 fill(u32 set, u32 seed) const {
        u32 a = set & seed, prev = 0;
        while (a != prev) {
            prev = a;
            for (u32 t = a; t; t &= t - 1) a |= set & adj[__builtin_ctz(t)];
        }
        return a;
    }
    u32 nbr(u32 s) const {
        u32 m = 0;
        for (u32 t = s; t; t &= t - 1) m |= adj[__builtin_ctz(t)];
        return m;
    }
    u32 borderMask() const {
        u32 m = 0;
        for (int i = 0; i < n; i++) m |= (u32)border[i] << i;
        return m;
    }
    // P to move = 0, O = 1. Returns false if illegal.
    bool play(u32 P, u32 O, int who, int ko, int x, u32 &P2, u32 &O2, int &ko2) const {
        const u32 X = 1u << x, full = (1u << n) - 1;
        if (((P | O) & X) || x == ko) return false;
        u32 own = (who == 0 ? P : O) | X, opp = who == 0 ? O : P;
        u32 e = full & ~(own | opp);
        // a chain lives if it has a liberty; P's chains also if they touch the border (immortal)
        auto alive = [&](u32 s, bool isP) { return fill(s, nbr(e) | (isP ? borderMask() : 0)); };
        u32 dead = opp & ~alive(opp, who == 1);
        opp &= ~dead, e |= dead;
        if (!(alive(own, who == 0) & X)) return false;
        ko2 = -1;
        if (__builtin_popcount(dead) == 1 && !(adj[x] & own) && __builtin_popcount(adj[x] & e) == 1 && !(who == 0 && border[x])) ko2 = __builtin_ctz(dead);
        P2 = who == 0 ? own : opp, O2 = who == 0 ? opp : own;
        return true;
    }
    // The stronger property a simple proof needs: P, only ever answering O's moves inside H, can keep
    // H such that after every answer one P move removes every O stone in it (Q). O may stop at any
    // moment and may ignore ko bans (ko threats from elsewhere). Safety game, greatest fixpoint.
    bool qHolds() const {
        u64 nb = 1;
        for (int i = 0; i < n; i++) nb *= 3;
        std::vector<u32> Pm(nb), Om(nb);
        std::vector<uint8_t> ok(nb), good(nb);
        std::vector<u64> pow3(n + 1, 1);
        for (int i = 1; i <= n; i++) pow3[i] = pow3[i - 1] * 3;
        auto code = [&](u32 P, u32 O) {
            u64 c = 0;
            for (int i = 0; i < n; i++) c += pow3[i] * ((P >> i & 1) ? 1 : (O >> i & 1) ? 2 : 0);
            return c;
        };
        for (u64 b = 0; b < nb; b++) {
            u32 P = 0, O = 0;
            u64 v = b;
            for (int i = 0; i < n; i++, v /= 3) P |= (u32)(v % 3 == 1) << i, O |= (u32)(v % 3 == 2) << i;
            Pm[b] = P, Om[b] = O;
            u32 e = ((1u << n) - 1) & ~(P | O);
            ok[b] = fill(P, nbr(e) | borderMask()) == P && fill(O, nbr(e)) == O;
            // Q: no O stones, or one P move captures them all
            bool q = O == 0;
            for (int x = 0; x < n && !q && ok[b]; x++) {
                u32 P2, O2;
                int ko2;
                q = play(P, O, 0, -1, x, P2, O2, ko2) && O2 == 0;
            }
            good[b] = ok[b] && q;
        }
        for (bool changed = true; changed;) { // drop states from which O can force Q to fail
            changed = false;
            for (u64 b = 0; b < nb; b++) {
                if (!good[b]) continue;
                bool fine = true;
                for (int x = 0; x < n && fine; x++) { // O's move (O ignores ko: komaster)
                    u32 P2, O2;
                    int ko2;
                    if (!play(Pm[b], Om[b], 1, -1, x, P2, O2, ko2)) continue;
                    bool answered = false; // P answers inside H
                    for (int y = 0; y < n && !answered; y++) {
                        u32 P3, O3;
                        int ko3;
                        if (play(P2, O2, 0, ko2, y, P3, O3, ko3)) answered = good[code(P3, O3)];
                    }
                    fine = answered;
                }
                if (!fine) good[b] = 0, changed = true;
            }
        }
        return good[0];
    }
    // Can O live, with O to move on the empty hole? (tau: see the top)
    bool oLives(int *tau = nullptr, int maxTau = 0) const {
        const u64 B = 1;
        u64 nb = 1;
        for (int i = 0; i < n; i++) nb *= 3;
        // state: board (base 3: 0 empty, 1 P, 2 O), ko (n+1), who (2), passed (2)
        auto sid = [&](u64 b, int ko, int who, int passed) { return ((b * (n + 1) + ko + 1) * 2 + who) * 2 + passed; };
        const u64 S = nb * (n + 1) * 4;
        std::vector<uint8_t> pwin(S, 0); // P wins (least fixpoint)
        std::vector<u32> Pm(nb), Om(nb);
        std::vector<uint8_t> ok(nb);
        for (u64 b = 0; b < nb; b++) {
            u32 P = 0, O = 0;
            u64 v = b;
            for (int i = 0; i < n; i++, v /= 3) P |= (u32)(v % 3 == 1) << i, O |= (u32)(v % 3 == 2) << i;
            Pm[b] = P, Om[b] = O;
            u32 e = ((1u << n) - 1) & ~(P | O);
            ok[b] = fill(P, nbr(e) | borderMask()) == P && fill(O, nbr(e)) == O;
        }
        std::vector<u64> pow3(n + 1, 1);
        for (int i = 1; i <= n; i++) pow3[i] = pow3[i - 1] * 3;
        auto code = [&](u32 P, u32 O) {
            u64 c = 0;
            for (int i = 0; i < n; i++) c += pow3[i] * ((P >> i & 1) ? 1 : (O >> i & 1) ? 2 : 0);
            return c;
        };
        for (bool changed = true; changed;) {
            changed = false;
            for (u64 b = 0; b < nb; b++) {
                if (!ok[b]) continue;
                for (int ko = -1; ko < n; ko++) {
                    if (ko >= 0 && ((Pm[b] | Om[b]) >> ko & 1)) continue;
                    for (int who = 0; who < 2; who++)
                        for (int passed = 0; passed < 2; passed++) {
                            const u64 s = sid(b, ko, who, passed);
                            if (pwin[s]) continue;
                            // pass: ends the game if the other passed just before
                            bool passGood = passed ? Om[b] == 0 : pwin[sid(b, -1, 1 - who, 1)];
                            bool w        = passGood;
                            for (int x = 0; x < n; x++) {
                                if (who == 0 && w) break;
                                if (who == 1 && !w) break;
                                u32 P2, O2;
                                int ko2;
                                if (!play(Pm[b], Om[b], who, ko, x, P2, O2, ko2)) continue;
                                bool c = pwin[sid(code(P2, O2), ko2, 1 - who, 0)];
                                if (who == 0) w = w || c;
                                else w = w && c;
                            }
                            if (w) pwin[s] = 1, changed = true;
                        }
                }
            }
        }
        (void)B;
        if (tau) { // fewest O-only stones (P to move) from which O lives, minus one
            *tau = maxTau;
            for (u64 b = 0; b < nb; b++)
                if (ok[b] && !Pm[b] && Om[b] && !pwin[sid(b, -1, 0, 0)]) *tau = std::min(*tau, __builtin_popcount(Om[b]) - 1);
        }
        return !pwin[sid(0, -1, 1, 0)];
    }
};

int main(int argc, char **argv) {
    const int MAX = argc > 1 ? atoi(argv[1]) : 8;
    // Fixed polyominoes up to MAX cells, deduplicated up to the 8 symmetries.
    typedef std::vector<std::pair<int, int>> Shape;
    auto norm = [](Shape s) {
        int mr = 1e9, mc = 1e9;
        for (auto [r, c] : s) mr = std::min(mr, r), mc = std::min(mc, c);
        for (auto &[r, c] : s) r -= mr, c -= mc;
        std::sort(s.begin(), s.end());
        return s;
    };
    auto canon = [&](const Shape &s) {
        Shape best;
        for (int g = 0; g < 8; g++) {
            Shape t;
            for (auto [r, c] : s) {
                int a = r, b = c;
                if (g & 1) a = -a;
                if (g & 2) b = -b;
                if (g & 4) std::swap(a, b);
                t.push_back({a, b});
            }
            t = norm(t);
            if (best.empty() || t < best) best = t;
        }
        return best;
    };
    std::set<Shape> level{{{0, 0}}};
    for (int size = 1; size <= MAX; size++) {
        int lives = 0, total = 0, tauHist[8] = {};
        Shape example;
        std::vector<Shape> shapes(level.begin(), level.end());
#pragma omp parallel for schedule(dynamic, 1) reduction(+ : lives, total, tauHist[:8])
        for (size_t si = 0; si < shapes.size(); si++) {
            const Shape &s = shapes[si];
            Hole h;
            h.n = size;
            h.adj.assign(size, 0), h.border.assign(size, 0);
            for (int i = 0; i < size; i++) {
                int cnt = 0;
                for (int j = 0; j < size; j++) {
                    int d = abs(s[i].first - s[j].first) + abs(s[i].second - s[j].second);
                    if (d == 1) h.adj[i] |= 1u << j, cnt++;
                }
                h.border[i] = cnt < 4;
            }
            total++;
            int tau = 0;
            bool bad = QMODE == 1 ? !h.qHolds() : QMODE == 2 ? (h.oLives(&tau, 7), tauHist[tau]++, tau <= 1) : h.oLives();
            if (bad) {
#pragma omp critical(example)
                if (example.empty()) example = s;
                lives++;
            }
        }
        printf("size %2d: %5d shapes, %s in %d", size, total, QMODE == 1 ? "Q fails" : QMODE == 2 ? "a first O move is a threat" : "the opponent lives", lives);
        if (QMODE == 2) {
            printf(" [tau:");
            for (int t = 0; t < 8; t++)
                if (tauHist[t]) printf(" %d%s x%d", t, t == 7 ? "+" : "", tauHist[t]);
            printf("]");
        }
        if (lives) {
            printf("; e.g.");
            for (auto [r, c] : example) printf(" (%d,%d)", r, c);
        }
        printf("\n");
        fflush(stdout);
        if (size == MAX) break;
        std::set<Shape> next;
        for (const Shape &s : level)
            for (auto [r, c] : s)
                for (auto [dr, dc] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
                    Shape t = s;
                    std::pair<int, int> q{r + dr, c + dc};
                    if (std::find(t.begin(), t.end(), q) != t.end()) continue;
                    t.push_back(q);
                    next.insert(canon(t));
                }
        level.swap(next);
    }
}
