// Theorem 1 of proofs.md (the immortal painting lemma) on random graphs, against exact solutions:
// for a real position r and any set S of points, black's result in r is at least black's result
// in the painted game G_S from the overlay pi_S(r). Also runs the UNPAINTED version (immortal
// stones on S, cut-off chains removed, no painting), which is known to fail sometimes.
//   g++ -std=c++20 -O3 -march=native paint_check.cpp -o paint_check && ./paint_check SEED COUNT
#define GRAPH_GO_NO_MAIN
#include "graph_go.cpp"
#include <random>

static int threshold(const Game &g, int lo, int hi) { // largest komi index i (komi i + 0.5) black wins, lo - 1 if none
    if (!g.wins(0, lo + 0.5)[0]) return lo - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) >> 1;
        if (g.wins(0, mid + 0.5)[0]) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

// Is kappa still a ko point for the player to move on board (b, w) with immortal stones imm?
static bool koShape(const Game &g, u64 b, u64 w, int p, int kappa) {
    const u64 K = 1ULL << kappa, e = FULLM & ~(b | w);
    if (!(e & K)) return false;
    const u64 cap = p == 0 ? w : b, mine = p == 0 ? b : w; // the capturer's stones are the opponent's
    if (adj[kappa] & ~cap) return false;                    // every neighbour is a capturer stone
    const u64 dead = cap & ~g.alive(cap, e & ~K, (g.IB | g.IW) & cap);
    if (__builtin_popcountll(dead) != 1) return false;
    (void)mine;
    return !(nbr(dead) & cap); // a lone stone
}

int main(int argc, char **argv) {
    const u64 seed0 = argc > 1 ? strtoull(argv[1], nullptr, 10) : 1, count = argc > 2 ? strtoull(argv[2], nullptr, 10) : 1000;
    u64 tested = 0, bad = 0, unpaintedBad = 0, tight = 0, noG2Bad = 0, noG3Bad = 0;
    for (u64 sd = seed0; sd < seed0 + count; sd++) {
        std::mt19937_64 rng(sd);
        auto rnd = [&](int m) { return (int)(rng() % (u64)m); };
        n = 7 + rnd(5);
        names.clear();
        for (int i = 0; i < n; i++) names.push_back("p" + std::to_string(i));
        adj.assign(n, 0);
        auto edge = [&](int a, int c) { if (a != c) adj[a] |= 1ULL << c, adj[c] |= 1ULL << a; };
        for (int i = 1; i < n; i++) edge(i, rnd(i)); // connected
        for (int extra = rnd(n); extra > 0; extra--) edge(rnd(n), rnd(n));
        FULLM = (1ULL << n) - 1;
        // A real position: a random playout from the empty board.
        Game rules;
        St r{0, 0, 0, -1};
        for (int steps = rnd(2 * n); steps > 0; steps--) {
            std::vector<St> next;
            for (int x = 0; x < n; x++) {
                St t;
                if (rules.play(r, x, t)) next.push_back(t);
            }
            if (next.empty() || rnd(8) == 0) r = St{r.b, r.w, (int8_t)(1 - r.p), -1}; // a pass
            else r = next[rnd((int)next.size())];
        }
        static const bool bias = getenv("BIAS") != nullptr; // S next to black stones, where cutting matters
        const u64 S = [&]() -> u64 {
            const u64 pool = bias ? (nbr(r.b) | r.b) : FULLM;
            if (!pool) return 1ULL << rnd(n);
            u64 m = 0;
            for (int k = 1 + rnd(3); k > 0; k--) {
                int x;
                do x = rnd(n); while (!(pool >> x & 1));
                m |= 1ULL << x;
            }
            return m;
        }();
        // The overlay: S white and immortal, black chains left without a liberty painted white
        // (painted game) or removed (unpainted); the ko kept if it is still a ko.
        auto overlay = [&](bool paintIt, Game &g) {
            St t = r;
            t.w |= S, t.b &= ~S;
            const u64 e = FULLM & ~(t.b | t.w), cut = t.b & ~g.alive(t.b, e, 0);
            t.b &= ~cut;
            if (paintIt) t.w |= cut;
            t.ko = (r.ko >= 0 && koShape(g, t.b, t.w, t.p, r.ko)) ? r.ko : -1;
            return t;
        };
        Game real, pg, ug, n2, n3; // n2: painted without (G2), n3: without (G3)
        pg.IW = ug.IW = n2.IW = n3.IW = S, pg.paint = n2.paint = n3.paint = true, n2.noG2 = n3.noG3 = true;
        real.cap = pg.cap = ug.cap = n2.cap = n3.cap = 200000;
        real.build(r);
        if (real.st.size() > real.cap) continue;
        pg.build(overlay(true, pg));
        if (pg.st.size() > pg.cap) continue;
        ug.build(overlay(false, ug));
        if (ug.st.size() > ug.cap) continue;
        n2.build(overlay(true, n2)), n3.build(overlay(true, n3));
        if (n2.st.size() > n2.cap || n3.st.size() > n3.cap) continue;
        tested++;
        const int lo = -n - 1, hi = n;
        const int rb = threshold(real, lo, hi), pb = threshold(pg, lo, hi), ub = threshold(ug, lo, hi);
        const int b2 = threshold(n2, lo, hi), b3 = threshold(n3, lo, hi);
        if (b2 > rb && noG2Bad++ < 3) printf("    seed %llu: without (G2) the bound fails: %.1f above the real %.1f\n", (unsigned long long)sd, b2 + 0.5, rb + 0.5);
        if (b3 > rb && noG3Bad++ < 3) printf("    seed %llu: without (G3) the bound fails: %.1f above the real %.1f\n", (unsigned long long)sd, b3 + 0.5, rb + 0.5);
        if (pb == rb) tight++;
        if (pb > rb) {
            bad++;
            printf("*** seed %llu: painted bound %.1f above the real result %.1f\n", (unsigned long long)sd, pb + 0.5, rb + 0.5);
        }
        if (ub > rb) {
            unpaintedBad++;
            if (unpaintedBad <= 5)
                printf("    seed %llu: the UNPAINTED bound fails: %.1f above the real %.1f (painted %.1f)\n", (unsigned long long)sd, ub + 0.5,
                       rb + 0.5, pb + 0.5);
        }
        if (tested % 500 == 0)
            fprintf(stderr, "seed %llu: %llu tested, %llu painted violations, %llu unpainted violations, painted exact in %llu\n",
                    (unsigned long long)sd, (unsigned long long)tested, (unsigned long long)bad, (unsigned long long)unpaintedBad,
                    (unsigned long long)tight);
    }
    printf("done: %llu positions, painted bound violated %llu times; unpainted %llu, without (G2) %llu, without (G3) %llu; painted bound exact in %llu\n",
           (unsigned long long)tested, (unsigned long long)bad, (unsigned long long)unpaintedBad, (unsigned long long)noG2Bad,
           (unsigned long long)noG3Bad, (unsigned long long)tight);
    return bad ? 1 : 0;
}
