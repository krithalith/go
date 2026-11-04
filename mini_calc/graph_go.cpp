// Markov Go on an arbitrary graph, solved exactly from a given position (every reachable state),
// for counterexample hunting. Rules: RefGameMarkov's (captures, no suicide, basic ko, area
// scoring, a pass by the player who is behind and not ko-banned ends the game and loses), plus
// immortal stones (a chain containing one is never captured) and an optional Benson-pruned game.
//
//   g++ -std=c++20 -O3 -march=native -fopenmp graph_go.cpp -o graph_go
//   ./graph_go FILE [-i NODE [-p]] [-B] [-s]  -i: an extra immortal WHITE stone on NODE (the lemma's s')
//                                        -p: with -i, the painted game (G2, G3) instead
//                                        -B: also solve the Benson-pruned game (forward_solve -B)
//                                        -s: suicide allowed (multi-stone only), in every game
// FILE:  "n NAME C"  a node, C = . empty, X black, O white, x immortal black, o immortal white
//        "e A B"     an edge
//        "p B|W"     the player to move (default W)
//        "k K"       only this komi (default: every half-integer komi)
//        "ko NAME"   the player to move is ko-banned from NAME
// Prints, per komi, who wins (B / W / - draw) in each game asked for.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>
typedef uint64_t u64;

static int n = 0;
static std::vector<u64> adj;
static std::vector<std::string> names;
static u64 FULLM = 0;
static u64 nbr(u64 s) {
    u64 m = 0;
    for (u64 t = s; t; t &= t - 1) m |= adj[__builtin_ctzll(t)];
    return m;
}
static u64 fill(u64 set, u64 seed) {
    u64 a = set & seed, prev = ~0ULL;
    while (a != prev) prev = a, a |= set & nbr(a);
    return a;
}

struct St {
    u64 b, w;
    int8_t p, ko; // p: 0 black, 1 white to move
    bool operator==(const St &o) const { return b == o.b && w == o.w && p == o.p && ko == o.ko; }
};
struct H {
    size_t operator()(const St &s) const {
        u64 h = s.b * 0x9E3779B97F4A7C15ULL ^ (s.w + 0x632BE59BD9B4E019ULL) * 0xC2B2AE3D27D4EB4FULL;
        return (size_t)(h ^ (h >> 29) ^ ((u64)(s.p * 64 + s.ko + 1) << 7));
    }
};

struct Game {
    u64 IB = 0, IW = 0;
    bool benson = false;
    bool paint = false;   // the painting rules of the immortal painting lemma, at the immortal WHITE stones IW:
                          // (G2) black chains white captures next to IW's group turn white; (G3) a black
                          // capture next to that group gives white no ko ban
    bool noG2 = false, noG3 = false; // with paint: switch one rule off (tests only)
    bool suicide = false; // allow suicide: a move that leaves its own chain without liberties removes that chain
                          // (a single-stone suicide, which leaves the board unchanged, stays illegal)
    std::vector<St> st;
    std::unordered_map<St, int, H> id;
    std::vector<std::vector<int>> kids; // stone moves
    std::vector<int> passTo;            // -1: a pass here ends the game only if behind (resolved per komi)
    std::vector<int> margin;            // area: black - white

    u64 alive(u64 own, u64 empty, u64 imm) const { return fill(own, nbr(empty) | imm); }
    int area(u64 b, u64 w) const {
        u64 e = FULLM & ~(b | w);
        int s = __builtin_popcountll(b) - __builtin_popcountll(w);
        for (u64 left = e; left;) {
            u64 r = fill(e, left & -left);
            left &= ~r;
            bool tb = nbr(r) & b, tw = nbr(r) & w;
            s += (tb && !tw ? 1 : tw && !tb ? -1 : 0) * __builtin_popcountll(r);
        }
        return s;
    }
    // Benson area of stones S (other points count as empty): alive chains + vital regions.
    u64 bensonArea(u64 S) const {
        std::vector<u64> ch, rg;
        for (u64 r = S; r; r &= ~ch.back()) ch.push_back(fill(S, r & -r));
        u64 E = FULLM & ~S;
        for (u64 r = E; r; r &= ~rg.back()) rg.push_back(fill(E, r & -r));
        const int nc = (int)ch.size(), nr = (int)rg.size();
        if (!nc) return 0;
        std::vector<u64> touches(nr, 0), vital(nr, 0);
        const u64 oppImm = (IB | IW) & ~S; // an opponent's immortal stone in a region can fill it: never vital
        for (int r = 0; r < nr; r++)
            for (int c = 0; c < nc; c++) {
                u64 nb = nbr(ch[c]);
                if (nb & rg[r]) touches[r] |= 1ULL << c;
                if (!(rg[r] & ~nb) && !(rg[r] & oppImm)) vital[r] |= 1ULL << c;
            }
        u64 alv = nc == 64 ? ~0ULL : (1ULL << nc) - 1;
        for (bool ch2 = true; ch2;) {
            ch2 = false;
            std::vector<int> cnt(nc, 0);
            for (int r = 0; r < nr; r++) {
                if (touches[r] & ~alv) continue;
                for (u64 v = vital[r] & alv; v; v &= v - 1) cnt[__builtin_ctzll(v)]++;
            }
            for (int c = 0; c < nc; c++)
                if ((alv >> c & 1) && cnt[c] < 2) alv &= ~(1ULL << c), ch2 = true;
        }
        u64 out = 0;
        for (int c = 0; c < nc; c++)
            if (alv >> c & 1) out |= ch[c];
        for (int r = 0; r < nr; r++)
            if ((vital[r] & alv) && !(touches[r] & ~alv)) out |= rg[r];
        return out;
    }
    bool play(const St &s, int x, St &t) const {
        u64 X = 1ULL << x;
        if (((s.b | s.w) & X) || x == s.ko) return false;
        if (benson && ((bensonArea(s.b) | bensonArea(s.w)) & X)) return false;
        u64 own = (s.p == 0 ? s.b : s.w) | X, opp = s.p == 0 ? s.w : s.b;
        u64 imm = IB | IW, e = FULLM & ~(own | opp);
        u64 dead = opp & ~alive(opp, e, imm & opp);
        opp &= ~dead, e |= dead;
        if (!(alive(own, e, imm & own) & X)) {
            const u64 ch = fill(own, X); // no captures happened (a capture gives X a liberty)
            if (!suicide || ch == X) return false;
            own &= ~ch;
        }
        if (paint && !noG2 && s.p == 1 && dead) { // (G2)
            const u64 grp = fill(own, IW);
            for (u64 left = dead; left;) {
                const u64 y = fill(left, left & -left);
                left &= ~y;
                if (nbr(y) & grp) own |= y, e &= ~y, dead &= ~y;
            }
        }
        int ko2 = -1;
        if (__builtin_popcountll(dead) == 1 && !(adj[x] & own) && __builtin_popcountll(adj[x] & e) == 1) ko2 = __builtin_ctzll(dead);
        if (paint && !noG3 && s.p == 0 && ko2 >= 0 && (adj[x] & fill(opp, IW))) ko2 = -1; // (G3)
        if (benson) { // the opponent's stones inside the mover's area are removed
            u64 a = bensonArea(own);
            if (opp & a) opp &= ~a, ko2 = -1;
        }
        t.b = s.p == 0 ? own : opp, t.w = s.p == 0 ? opp : own, t.p = 1 - s.p, t.ko = (int8_t)ko2;
        return true;
    }
    int get(const St &s, std::vector<int> &todo) {
        auto it = id.find(s);
        if (it != id.end()) return it->second;
        int i = (int)st.size();
        id[s] = i, st.push_back(s), todo.push_back(i);
        return i;
    }
    size_t cap = (size_t)-1; // stop building beyond this many states (the caller checks st.size())
    void build(St root) {
        if (benson) { // clean the start: both sides' dead stones inside the other's area
            u64 db = root.b & bensonArea(root.w), dw = root.w & bensonArea(root.b);
            root.b &= ~db, root.w &= ~dw;
        }
        std::vector<int> todo;
        get(root, todo);
        for (size_t q = 0; q < todo.size(); q++) {
            if (st.size() > cap) return;
            int i = todo[q];
            St s = st[i];
            std::vector<int> k;
            for (int x = 0; x < n; x++) {
                St t;
                if (play(s, x, t)) k.push_back(get(t, todo));
            }
            St ps{s.b, s.w, (int8_t)(1 - s.p), -1};
            int pt = get(ps, todo);
            if ((int)kids.size() <= i) kids.resize(i + 1), passTo.resize(i + 1);
            kids[i] = k, passTo[i] = pt;
        }
        kids.resize(st.size()), passTo.resize(st.size());
        margin.resize(st.size());
        for (size_t i = 0; i < st.size(); i++) margin[i] = area(st[i].b, st[i].w);
    }
    // Predecessors (stone moves and non-ending passes alike), for the retrograde solve.
    mutable std::vector<int> predStart, pred;
    void buildPred() const {
        const size_t S = st.size();
        predStart.assign(S + 1, 0);
        for (size_t i = 0; i < S; i++) {
            for (int c : kids[i]) predStart[c + 1]++;
            predStart[passTo[i] + 1]++;
        }
        for (size_t i = 0; i < S; i++) predStart[i + 1] += predStart[i];
        pred.assign(predStart[S], 0);
        std::vector<int> at(predStart.begin(), predStart.end() - 1);
        for (size_t i = 0; i < S; i++) {
            for (int c : kids[i]) pred[at[c]++] = (int)i;
            pred[at[passTo[i]]++] = (int)i;
        }
    }
    // The same winning set as wins(), by a counter-based retrograde solve (linear time).
    std::vector<char> winsFast(int who, double k) const {
        const size_t S = st.size();
        if (predStart.size() != S + 1) buildPred();
        std::vector<char> w(S, 0);
        std::vector<int> left(S), q;
        auto passEnds = [&](size_t i) {
            const bool blackAhead = margin[i] > k;
            const bool moverBehind = st[i].p == 0 ? !blackAhead : blackAhead;
            return moverBehind && st[i].ko < 0;
        };
        for (size_t i = 0; i < S; i++) {
            left[i] = (int)kids[i].size() + (passEnds(i) ? 0 : 1);
            if (st[i].p != who && left[i] == 0) w[i] = 1, q.push_back((int)i); // the opponent can only pass, and loses
        }
        for (size_t h = 0; h < q.size(); h++) {
            const int c = q[h];
            for (int t = predStart[c]; t < predStart[c + 1]; t++) {
                const int i = pred[t];
                if (w[i]) continue;
                // the edge i -> c: a pass edge only counts when that pass does not end the game
                const bool isPass = passTo[i] == c && std::find(kids[i].begin(), kids[i].end(), c) == kids[i].end();
                if (isPass && passEnds(i)) continue;
                if (st[i].p == who) w[i] = 1, q.push_back(i);
                else if (--left[i] == 0) w[i] = 1, q.push_back(i);
            }
        }
        return w;
    }
    // Winning set of `who` (0 black, 1 white) at komi k (least fixpoint).
    std::vector<char> wins(int who, double k, std::vector<int> *rank = nullptr) const {
        if (!rank && !getenv("GRAPH_GO_SLOW")) return winsFast(who, k);
        const size_t S = st.size();
        std::vector<char> w(S, 0);
        if (rank) rank->assign(S, -1);
        int round = 0;
        for (bool ch = true; ch; round++) {
            ch = false;
            for (size_t i = 0; i < S; i++) {
                if (w[i]) continue;
                const St &s = st[i];
                const bool blackAhead = margin[i] > k;
                const bool moverBehind = s.p == 0 ? !blackAhead : blackAhead;
                bool v;
                if (s.p == who) { // the winner-to-be moves: some option wins
                    v = false;
                    // pass: loses if behind and not banned; else continues
                    if (!(moverBehind && s.ko < 0)) v = w[passTo[i]];
                    for (int c : kids[i])
                        if (!v && w[c]) v = true;
                } else { // the other side moves: all options win for `who`
                    v = true;
                    if (moverBehind && s.ko < 0) v = true; // its pass ends the game: `who` wins
                    else v = w[passTo[i]];
                    for (int c : kids[i])
                        if (v && !w[c]) v = false;
                }
                if (v) w[i] = 1, ch = true, rank ? (void)((*rank)[i] = round) : (void)0;
            }
        }
        return w;
    }
};

static std::string mv(const Game &g, int from, int to) {
    const St &a = g.st[from], &b = g.st[to];
    u64 added = (a.p == 0 ? b.b & ~a.b : b.w & ~a.w);
    if (!added && a.b == b.b && a.w == b.w) return "pass";
    return added ? names[__builtin_ctzll(added)] : std::string("?");
}
static std::string board(const Game &g, int i) {
    std::string out;
    for (int x = 0; x < n; x++) {
        const St &s = g.st[i];
        char c = (s.b >> x & 1) ? ((g.IB >> x & 1) ? 'x' : 'X') : (s.w >> x & 1) ? ((g.IW >> x & 1) ? 'o' : 'O') : (x == s.ko ? '*' : '.');
        out += names[x] + "=" + c + " ";
    }
    return out;
}
// A winning line: the winner takes its fastest win, the loser its slowest loss.
static void pv(const Game &g, int who, double k, int maxLen = 40) {
    std::vector<int> rank;
    auto w = g.wins(who, k, &rank);
    if (!w[0]) { printf("    (%s does not win)\n", who ? "white" : "black"); return; }
    int i = 0;
    std::string line;
    for (int step = 0; step < maxLen; step++) {
        const St &s = g.st[i];
        const bool blackAhead = g.margin[i] > k, moverBehind = s.p == 0 ? !blackAhead : blackAhead;
        std::vector<int> opts = g.kids[i];
        bool passEnds = moverBehind && s.ko < 0;
        int best = -1, bestR = 0;
        bool winnerMoves = s.p == who;
        if (winnerMoves) {
            for (int c : opts)
                if (w[c] && (best < 0 || rank[c] < bestR)) best = c, bestR = rank[c];
            if (!passEnds && w[g.passTo[i]] && (best < 0 || rank[g.passTo[i]] < bestR)) best = g.passTo[i], bestR = rank[best];
        } else {
            best = passEnds ? -1 : g.passTo[i], bestR = passEnds ? -1 : rank[best];
            for (int c : opts)
                if (rank[c] > bestR) best = c, bestR = rank[c];
            if (best < 0) { line += std::string(s.p ? " W" : " B") + ":pass(ends)"; break; }
        }
        if (best < 0) break;
        line += std::string(s.p ? " W:" : " B:") + mv(g, i, best);
        i = best;
    }
    printf("   %s\n", line.c_str());
}

#ifndef GRAPH_GO_NO_MAIN
int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s FILE [-i NODE] [-B]\n", argv[0]); return 2; }
    FILE *f = fopen(argv[1], "r");
    if (!f) { perror(argv[1]); return 1; }
    std::map<std::string, int> ix;
    std::vector<char> col;
    std::vector<std::pair<std::string, std::string>> edges;
    int toMove = 1;
    std::string koName; // "ko NAME": the player to move is ko-banned from NAME
    bool oneKomi = false;
    double komiOnly = 0;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char a[128], b[128], c[16];
        if (line[0] == '#' || line[0] == '\n') continue;
        if (sscanf(line, "n %127s %15s", a, c) == 2) { ix[a] = n++, names.push_back(a), col.push_back(c[0]); }
        else if (sscanf(line, "e %127s %127s", a, b) == 2) edges.push_back({a, b});
        else if (sscanf(line, "p %15s", c) == 1) toMove = c[0] == 'B' ? 0 : 1;
        else if (sscanf(line, "ko %127s", a) == 1) koName = a;
        else if (sscanf(line, "k %lf", &komiOnly) == 1) oneKomi = true;
    }
    fclose(f);
    if (n > 64) { fprintf(stderr, "at most 64 nodes\n"); return 1; }
    adj.assign(n, 0);
    for (auto &[a, b] : edges) {
        if (!ix.count(a) || !ix.count(b)) { fprintf(stderr, "edge %s-%s: unknown node\n", a.c_str(), b.c_str()); return 1; }
        adj[ix[a]] |= 1ULL << ix[b], adj[ix[b]] |= 1ULL << ix[a];
    }
    FULLM = n == 64 ? ~0ULL : (1ULL << n) - 1;
    St root{0, 0, (int8_t)toMove, -1};
    if (!koName.empty()) {
        if (!ix.count(koName)) { fprintf(stderr, "ko %s: unknown node\n", koName.c_str()); return 1; }
        root.ko = (int8_t)ix[koName];
    }
    u64 IB = 0, IW = 0;
    for (int i = 0; i < n; i++) {
        if (col[i] == 'X' || col[i] == 'x') root.b |= 1ULL << i;
        if (col[i] == 'O' || col[i] == 'o') root.w |= 1ULL << i;
        if (col[i] == 'x') IB |= 1ULL << i;
        if (col[i] == 'o') IW |= 1ULL << i;
    }
    std::string extra;
    bool doBenson = false, suicideRule = false, paintRule = false;
    double pvKomi = 1e9;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "-i") && i + 1 < argc) extra = argv[++i];
        else if (!strcmp(argv[i], "-B")) doBenson = true;
        else if (!strcmp(argv[i], "-s")) suicideRule = true;
        else if (!strcmp(argv[i], "-p")) paintRule = true;
        else if (!strcmp(argv[i], "-v") && i + 1 < argc) pvKomi = atof(argv[++i]);
    }
    struct Run { std::string name; Game g; };
    std::vector<Run> runs;
    {
        Run r{"real", {}};
        r.g.IB = IB, r.g.IW = IW;
        runs.push_back(r);
    }
    if (!extra.empty()) {
        if (!ix.count(extra)) { fprintf(stderr, "-i %s: unknown node\n", extra.c_str()); return 1; }
        Run r{(paintRule ? "+painted " : "+immortal ") + extra, {}};
        r.g.IB = IB, r.g.IW = IW | 1ULL << ix[extra], r.g.paint = paintRule;
        runs.push_back(r);
    }
    if (doBenson) {
        Run r{"Benson-pruned", {}};
        r.g.IB = IB, r.g.IW = IW, r.g.benson = true;
        runs.push_back(r);
    }
    for (auto &r : runs) {
        r.g.suicide = suicideRule;
        St s = root;
        if (r.name[0] == '+') { // the extra immortal stone: replaces whatever is there; dead black chains go
            int x = ix[extra];
            s.b &= ~(1ULL << x), s.w |= 1ULL << x;
            u64 e   = FULLM & ~(s.b | s.w);
            u64 dead = s.b & ~r.g.alive(s.b, e, r.g.IB);
            if (dead) printf("  note: the immortal stone cuts off %d black stones (%s)\n", __builtin_popcountll(dead), r.g.paint ? "painted" : "removed");
            s.b &= ~dead;
            if (r.g.paint) s.w |= dead;
            if (s.ko >= 0 && ((s.b | s.w) >> s.ko & 1)) s.ko = -1;
        }
        r.g.build(s);
        printf("%-16s %zu states\n", r.name.c_str(), r.g.st.size());
    }
    if (pvKomi < 1e8) {
        for (auto &r : runs) {
            printf("%s at komi %.1f, start: %s\n", r.name.c_str(), pvKomi, board(r.g, 0).c_str());
            printf("  black's line:\n"), pv(r.g, 0, pvKomi);
            printf("  white's line:\n"), pv(r.g, 1, pvKomi);
        }
        return 0;
    }
    std::vector<double> komis;
    if (oneKomi) komis.push_back(komiOnly);
    else
        for (int k = -n; k <= n; k++) komis.push_back(k + 0.5);
    printf("komi  ");
    for (auto &r : runs) printf(" %16s", r.name.c_str());
    printf("\n");
    for (double k : komis) {
        std::string line2;
        bool interesting = false;
        std::vector<char> res;
        for (auto &r : runs) {
            auto wb = r.g.wins(0, k), ww = r.g.wins(1, k);
            char c = wb[0] ? 'B' : ww[0] ? 'W' : '-';
            res.push_back(c);
        }
        for (size_t j = 1; j < res.size(); j++) interesting |= res[j] != res[0];
        printf("%5.1f ", k);
        for (char c : res) printf(" %16c", c);
        printf("%s\n", interesting ? "   <-- differs" : "");
    }
}
#endif
