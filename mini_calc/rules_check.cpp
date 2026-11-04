// Theorem R of proofs.md on random graphs, against exact solutions of four ending rules:
//   G3     the game ends after three consecutive passes; the score decides
//   G2     a pass under a ko ban lifts the ban and does not count; two counted passes end it
//   GM     the Markov rule: a pass by the player who is behind and not ko-banned ends the game
//          and loses; any other pass hands over the turn and clears the ban
//   naive  GM without the ko exception: a pass by the player who is behind always loses
// From random positions (random playouts, so with ko bans), every komi, both players to move:
// G3, G2 and GM must agree on who wins (a draw is neither); naive is expected to differ
// sometimes, and the first few differences are printed as graph_go files.
//   g++ -std=c++20 -O3 -march=native rules_check.cpp -o rules_check && ./rules_check SEED COUNT
#define GRAPH_GO_NO_MAIN
#include "graph_go.cpp"
#include <random>

enum Rule { G3, G2, GM, NAIVE };

struct RState {
    u64 b, w;
    int8_t p, ko, c; // c: consecutive (counted) passes just made
    bool operator==(const RState &o) const { return b == o.b && w == o.w && p == o.p && ko == o.ko && c == o.c; }
};
struct RH {
    size_t operator()(const RState &s) const {
        u64 h = s.b * 0x9E3779B97F4A7C15ULL ^ (s.w + 0x632BE59BD9B4E019ULL) * 0xC2B2AE3D27D4EB4FULL;
        return (size_t)(h ^ (h >> 29) ^ ((u64)((s.p * 64 + s.ko + 1) * 4 + s.c) << 7));
    }
};

// One rule's game graph from a root: edges to states, and passes that end the game.
struct RGame {
    Rule rule;
    Game stones; // stone moves (graph_go's rules)
    std::vector<RState> st;
    std::unordered_map<RState, int, RH> id;
    std::vector<std::vector<int>> kids;
    std::vector<int> passTo; // -1: the pass ends the game (outcome decided by the rule and the score)
    std::vector<int> margin;
    size_t cap = 300000;
    int get(const RState &s, std::vector<int> &todo) {
        auto it = id.find(s);
        if (it != id.end()) return it->second;
        int i = (int)st.size();
        id[s] = i, st.push_back(s), todo.push_back(i);
        return i;
    }
    // A pass ends the game? (For GM / NAIVE this depends on the komi: resolved in wins().)
    void build(RState root) {
        std::vector<int> todo;
        get(root, todo);
        for (size_t q = 0; q < todo.size(); q++) {
            if (st.size() > cap) return;
            const int i = todo[q];
            const RState s = st[i];
            std::vector<int> k;
            for (int x = 0; x < n; x++) {
                St t;
                if (stones.play(St{s.b, s.w, s.p, s.ko}, x, t)) k.push_back(get(RState{t.b, t.w, t.p, t.ko, 0}, todo));
            }
            int pt;
            const int8_t q2 = (int8_t)(1 - s.p);
            switch (rule) {
            case G3: pt = s.c == 2 ? -1 : get(RState{s.b, s.w, q2, -1, (int8_t)(s.c + 1)}, todo); break;
            case G2:
                if (s.ko >= 0) pt = get(RState{s.b, s.w, q2, -1, s.c}, todo); // lifts the ban, does not count
                else pt = s.c == 1 ? -1 : get(RState{s.b, s.w, q2, -1, 1}, todo);
                break;
            default: pt = get(RState{s.b, s.w, q2, -1, 0}, todo); break; // GM / NAIVE: whether it ends depends on komi
            }
            if ((int)kids.size() <= i) kids.resize(i + 1), passTo.resize(i + 1);
            kids[i] = k, passTo[i] = pt;
        }
        kids.resize(st.size()), passTo.resize(st.size());
        margin.resize(st.size());
        for (size_t i = 0; i < st.size(); i++) margin[i] = stones.area(st[i].b, st[i].w);
    }
    // Does `who` (0 black, 1 white) force a finite win from every state? (least fixpoint)
    std::vector<char> wins(int who, double k) const {
        const size_t S = st.size();
        std::vector<char> w(S, 0);
        // Outcome of a pass that ends the game at state i: +1 `who` wins, -1 loses, 0 not ending.
        auto passEnd = [&](size_t i) -> int {
            const RState &s = st[i];
            const bool blackAhead = margin[i] > k, whoAhead = who == 0 ? blackAhead : !blackAhead;
            const bool moverBehind = s.p == 0 ? !blackAhead : blackAhead;
            switch (rule) {
            case G3:
            case G2: return passTo[i] < 0 ? (whoAhead ? 1 : -1) : 0;
            case GM: return moverBehind && s.ko < 0 ? (s.p == who ? -1 : 1) : 0;
            default: return moverBehind ? (s.p == who ? -1 : 1) : 0;
            }
        };
        for (bool ch = true; ch;) {
            ch = false;
            for (size_t i = 0; i < S; i++) {
                if (w[i]) continue;
                const int pe = passEnd(i);
                bool v;
                if (st[i].p == who) {
                    v = pe == 1 || (pe == 0 && w[passTo[i]]);
                    for (int c : kids[i]) v = v || w[c];
                } else {
                    v = pe == 1 || (pe == 0 && w[passTo[i]]);
                    for (int c : kids[i]) v = v && w[c];
                }
                if (v) w[i] = 1, ch = true;
            }
        }
        return w;
    }
};

int main(int argc, char **argv) {
    const u64 seed0 = argc > 1 ? strtoull(argv[1], nullptr, 10) : 1, count = argc > 2 ? strtoull(argv[2], nullptr, 10) : 300;
    u64 tested = 0, bad = 0, naiveDiff = 0, kos = 0;
    for (u64 sd = seed0; sd < seed0 + count; sd++) {
        std::mt19937_64 rng(sd);
        auto rnd = [&](int m) { return (int)(rng() % (u64)m); };
        n = 5 + rnd(4);
        names.clear();
        for (int i = 0; i < n; i++) names.push_back("p" + std::to_string(i));
        adj.assign(n, 0);
        auto edge = [&](int a, int c) { if (a != c) adj[a] |= 1ULL << c, adj[c] |= 1ULL << a; };
        for (int i = 1; i < n; i++) edge(i, rnd(i));
        for (int extra = rnd(n); extra > 0; extra--) edge(rnd(n), rnd(n));
        FULLM = (1ULL << n) - 1;
        Game g0;
        St r{0, 0, 0, -1};
        for (int steps = rnd(2 * n); steps > 0; steps--) {
            std::vector<St> next;
            for (int x = 0; x < n; x++) {
                St t;
                if (g0.play(r, x, t)) next.push_back(t);
            }
            if (next.empty() || rnd(8) == 0) r = St{r.b, r.w, (int8_t)(1 - r.p), -1};
            else r = next[rnd((int)next.size())];
            if (r.ko >= 0 && rnd(2)) break; // often stop right after a ko capture
        }
        RGame gm[4];
        bool ok = true;
        for (int v = 0; v < 4; v++) {
            gm[v].rule = (Rule)v;
            gm[v].build(RState{r.b, r.w, r.p, r.ko, 0});
            ok = ok && gm[v].st.size() <= gm[v].cap;
        }
        if (!ok) continue;
        tested++;
        kos += r.ko >= 0;
        for (int kk = -n - 1; kk <= n; kk++) {
            const double komi = kk + 0.5;
            char res[4];
            for (int v = 0; v < 4; v++) res[v] = gm[v].wins(0, komi)[0] ? 'B' : gm[v].wins(1, komi)[0] ? 'W' : '-';
            if (res[G3] != res[GM] || res[G2] != res[GM]) {
                bad++;
                printf("*** seed %llu komi %.1f: G3 %c, G2 %c, GM %c\n", (unsigned long long)sd, komi, res[G3], res[G2], res[GM]);
            }
            if (res[NAIVE] != res[GM]) {
                naiveDiff++;
                static int shown = 0;
                if (res[GM] != '-' && res[NAIVE] != '-' && n <= 6 && shown++ < 3) { // decisive both ways, small
                    printf("# naive rule differs: seed %llu, komi %.1f: GM %c, naive %c, %s to move%s\n", (unsigned long long)sd, komi,
                           res[GM], res[NAIVE], r.p ? "white" : "black", r.ko >= 0 ? " (ko-banned)" : "");
                    for (int i = 0; i < n; i++)
                        printf("n %s %c\n", names[i].c_str(), (r.b >> i & 1) ? 'X' : (r.w >> i & 1) ? 'O' : '.');
                    for (int i = 0; i < n; i++)
                        for (int j = i + 1; j < n; j++)
                            if (adj[i] >> j & 1) printf("e %s %s\n", names[i].c_str(), names[j].c_str());
                    printf("p %c\nk %.1f\n# ko point: %s\n\n", r.p ? 'W' : 'B', komi, r.ko >= 0 ? names[r.ko].c_str() : "none");
                }
            }
        }
        if (tested % 200 == 0)
            fprintf(stderr, "seed %llu: %llu positions (%llu with a ko ban), %llu disagreements, naive differs %llu times\n",
                    (unsigned long long)sd, (unsigned long long)tested, (unsigned long long)kos, (unsigned long long)bad,
                    (unsigned long long)naiveDiff);
    }
    printf("done: %llu positions (%llu with a ko ban), G3 / G2 / GM disagreements: %llu; naive rule differs from GM: %llu\n",
           (unsigned long long)tested, (unsigned long long)kos, (unsigned long long)bad, (unsigned long long)naiveDiff);
    return bad ? 1 : 0;
}
