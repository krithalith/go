// The immortal "bestowing" question on random graphs: make an existing white chain immortal
// (white to move, nothing else changes). Can that ever be bad for white? Exact solutions of both
// games, every komi via thresholds; prints every position where the bestowed game is worse for white.
//   g++ -std=c++20 -O3 -march=native bestow_check.cpp -o bestow_check && ./bestow_check SEED COUNT [MINN MAXN]
#define GRAPH_GO_NO_MAIN
#include "graph_go.cpp"
#include <random>

static int blackThr(const Game &g, int lo, int hi) { // largest komi index black wins (komi i + 0.5), lo-1 if none
    if (!g.wins(0, lo + 0.5)[0]) return lo - 1;
    while (lo < hi) { int mid = (lo + hi + 1) >> 1; if (g.wins(0, mid + 0.5)[0]) lo = mid; else hi = mid - 1; }
    return lo;
}
static int whiteThr(const Game &g, int lo, int hi) { // smallest komi index white wins, hi+1 if none
    if (!g.wins(1, hi + 0.5)[0]) return hi + 1;
    while (lo < hi) { int mid = (lo + hi) >> 1; if (g.wins(1, mid + 0.5)[0]) hi = mid; else lo = mid + 1; }
    return lo;
}

int main(int argc, char **argv) {
    const u64 seed0 = argc > 1 ? strtoull(argv[1], nullptr, 10) : 1, count = argc > 2 ? strtoull(argv[2], nullptr, 10) : 1000;
    const int minN = argc > 3 ? atoi(argv[3]) : 7, maxN = argc > 4 ? atoi(argv[4]) : 11;
    u64 tested = 0, worse = 0, strict = 0;
    for (u64 sd = seed0; sd < seed0 + count; sd++) {
        std::mt19937_64 rng(sd);
        auto rnd = [&](int m) { return (int)(rng() % (u64)m); };
        n = minN + rnd(maxN - minN + 1);
        names.clear();
        for (int i = 0; i < n; i++) names.push_back("p" + std::to_string(i));
        adj.assign(n, 0);
        auto edge = [&](int a, int c) { if (a != c) adj[a] |= 1ULL << c, adj[c] |= 1ULL << a; };
        for (int i = 1; i < n; i++) edge(i, rnd(i));
        for (int extra = rnd(n); extra > 0; extra--) edge(rnd(n), rnd(n));
        FULLM = (1ULL << n) - 1;
        Game rules;
        St r{0, 0, 0, -1};
        for (int steps = rnd(2 * n); steps > 0; steps--) {
            std::vector<St> next;
            for (int x = 0; x < n; x++) { St t; if (rules.play(r, x, t)) next.push_back(t); }
            if (next.empty() || rnd(8) == 0) r = St{r.b, r.w, (int8_t)(1 - r.p), -1};
            else r = next[rnd((int)next.size())];
        }
        r.p = 1; // white to move
        if (!r.w) continue;
        // a random white chain
        int pick;
        do pick = rnd(n); while (!(r.w >> pick & 1));
        const u64 chain = fill(r.w, 1ULL << pick);
        if (r.ko >= 0 && r.p == 1) { /* keep the ban: white is banned from r.ko in both games */ }
        Game real, best;
        best.IW = chain;
        real.cap = best.cap = 300000;
        real.build(r);
        if (real.st.size() > real.cap) continue;
        best.build(r);
        if (best.st.size() > best.cap) continue;
        tested++;
        const int lo = -n - 1, hi = n;
        const int rb = blackThr(real, lo, hi), bb = blackThr(best, lo, hi), rw = whiteThr(real, lo, hi), bw = whiteThr(best, lo, hi);
        // worse for white: black wins more komis, or white wins fewer
        if (bb > rb || bw > rw) {
            worse++;
            const bool st = bb >= rw || rb >= bw ? (bb >= rw) : false; // a strict flip: bestowed black wins where real white wins
            strict += st;
            printf("# %s seed %llu: black wins up to %.1f real, %.1f bestowed; white wins from %.1f real, %.1f bestowed; immortal chain:",
                   st ? "STRICT" : "worse", (unsigned long long)sd, rb + 0.5, bb + 0.5, rw + 0.5, bw + 0.5);
            for (int i = 0; i < n; i++) if (chain >> i & 1) printf(" %s", names[i].c_str());
            printf("\n");
            for (int i = 0; i < n; i++) printf("n %s %c\n", names[i].c_str(), (r.b >> i & 1) ? 'X' : (r.w >> i & 1) ? ((chain >> i & 1) ? 'o' : 'O') : '.');
            for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) if (adj[i] >> j & 1) printf("e %s %s\n", names[i].c_str(), names[j].c_str());
            printf("p W\n");
            if (r.ko >= 0) printf("ko %s\n", names[r.ko].c_str());
            printf("\n");
            fflush(stdout);
        }
        if (tested % 500 == 0)
            fprintf(stderr, "seed %llu: %llu tested, %llu worse for white (%llu strict)\n", (unsigned long long)sd,
                    (unsigned long long)tested, (unsigned long long)worse, (unsigned long long)strict);
    }
    fprintf(stderr, "done: %llu tested, %llu worse for white (%llu strict)\n", (unsigned long long)tested, (unsigned long long)worse,
            (unsigned long long)strict);
}
