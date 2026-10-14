#pragma once
// ============================================================================
// ForwardSolve: df-pn proof search on FastMarkov (RefGameMarkov's rules).
//
// Question: "does the PROVER win from this position?" (a forced win; a drawn
// position, i.e. one the opponent can keep repeating, is a NO).
//
// Numbers. pn / dn of a node = the fewest unresolved leaves that must turn out
// YES / NO to settle it. Proven (0, INF), disproven (INF, 0), new leaf (1, 1).
//   prover to move (OR):    pn = min over moves, dn = sum over moves
//   opponent to move (AND): pn = sum,            dn = min
// A sum counts a position again for every path to it, and through cycles a
// node's numbers feed back into themselves, so sums can explode. Once a sum
// passes BIG it is replaced by the weak sum of WPNS (Ueda et al. 2008): the
// largest term plus one for every other unresolved child. Below BIG nothing
// changes. Sums also stop at INF - 1: INF means proven / disproven only.
// The search is depth first: mid() stays in a node while pn < thPn and
// dn < thDn, always descending into the best child (smallest pn at OR,
// smallest dn at AND) with thresholds that say when that child stops being the
// best choice (second best * (1 + eps)) or the node itself must return.
//
// Table. Positions are stored modulo the board symmetries: key = canonical
// board in base 3, ko point, player (keyOf; the base-3 code of every image is
// kept up to date move by move). An entry holds (pn, dn). Proofs and final
// disproofs are never replaced by unresolved entries. A lost unresolved entry
// only costs time.
//
// Repetition. A move to a position on the current line is a NO for the prover
// (repetition is a draw). Such a NO depends on the line, so every disproof
// carries the depth of the shallowest line position it leans on:
//   - a disproof that leans on nothing above the node itself is final and is
//     stored (a cycle that closes inside the node's own subtree is a real
//     draw: the opponent can stay in it for ever);
//   - any other disproof is only remembered by the caller, in its frame, for
//     as long as that frame lives (the line up to it is unchanged), and is
//     never stored.
// Proofs never lean on a repetition, so every proof is final.
//
// Benson pruning (bensonPrune, optional). No move inside either side's Benson
// area, and after every stone move the opponent's stones inside the mover's
// area are removed at once (they are dead and could otherwise never be
// captured, so they would count for the opponent at the end -- the flaw of a
// plain move ban). Only the mover's area can change: a pass changes nothing,
// and the opponent's area depends only on the opponent's stones. A ko point
// is never inside a Benson area, and no stone next to the ko stone is ever
// removed, so the ko survives the cleanup. This is a different game graph
// from FastMarkov's (it has no un-moves), assumed to have the same values;
// verify checks exactly that.
//
// Benson areas (bensonAreas, or bensonPrune) are computed once per position
// and passed down: a child keeps the opponent's area of its parent (the side
// that did not move never changes its area) and computes only the mover's. The
// adjudication hook gets both.
//
// Move order. All new children start at (1, 1), and ties go to the first
// child, so the order decides the first try at every node and every later
// tie. Children are tried centre to edge, pass last: higher lines first
// (distance to the nearest edge), within a line nearer the centre first
// (taxicab), then by cell index. A hunch more than a measurement: on 4x4 and
// 4x5 it was worth 0 to 10% over plain index order, and single searches
// scatter either way. The expectation is that it pays off more on larger
// boards; it costs nothing.
//
// Symmetry. Children with the same canonical key (moves that are images of
// each other under a symmetry of the position) are one child: only the first
// is kept. Otherwise they would share one table entry but each count in the
// sums, and the ones not searched would hold stale numbers.
//
// Hooks. adjudicate(state) may decide a position without search (+1 black
// wins, -1 white wins, 0 unknown); it is asked once per new child. verify
// (state), if set, returns the true result (+1 / 0 / -1) and every final
// result and every adjudication is checked against it.
// ============================================================================
#include "fast_markov.hpp"
#include "benson_mask.hpp"
#include <bit>
#include <functional>
#include <unordered_map>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

template <int M_, int N_, float Komi_>
struct ForwardSolve {
    static constexpr int M = M_, N = N_, C = M * N;
    using Fast = FastMarkov<M, N, Komi_>;
    using St   = typename Fast::St;
    using Mask = typename Fast::Mask;
    using u64  = unsigned long long;
    using u32  = uint32_t;
    using Benson = BensonMask<M, N>;
    static constexpr u32 INF  = 1u << 30;
    static constexpr int CLEAN = 1 << 30; // a disproof that leans on no line position
    static constexpr u64 BIG   = 1u << 20; // sums above this are replaced by the weak sum

    // -------------------------------
    //         CANONICAL KEYS
    // -------------------------------
    static constexpr int NSYM = M == N ? 8 : 4;
    // Codes: the board of every symmetric image g in base 3, t[g] = sum over the stones of
    // colour (1 black, 2 white) * 3^img(g, cell). Kept up to date move by move (mid() gets its
    // node's codes from the parent): a move changes a cell or a few, so a child's codes are its
    // parent's plus a few table terms per image.
    struct Codes {
        u64 t[NSYM];
    };
    struct Syms {
        int img[8][C]; // img[g][cell]
        u64 p3[C][8];  // 3^img[g][cell]
        Syms() {
            for (int g = 0; g < 8; g++)
                for (int i = 0; i < C; i++) {
                    int r = i / N, c = i % N;
                    if (g & 1) r = M - 1 - r;
                    if (g & 2) c = N - 1 - c;
                    if ((g & 4) && M == N) std::swap(r, c);
                    img[g][i] = r * N + c;
                    u64 p = 1;
                    for (int j = 0; j < img[g][i]; j++) p *= 3;
                    p3[i][g] = p;
                }
        }
    };
    static const Syms &syms() {
        static const Syms s;
        return s;
    }
    // Codes of `to`, from those of `from` (any two boards; the arithmetic wraps, the result is exact).
    static Codes codesFrom(const Codes &cf, const St &from, const St &to) {
        const Syms &sy = syms();
        Codes c = cf;
        for (Mask d = from.b ^ to.b; d; d &= d - 1) {
            int i = std::countr_zero(d);
            u64 sg = to.b >> i & 1 ? 1 : -1ULL;
            for (int g = 0; g < NSYM; g++) c.t[g] += sg * sy.p3[i][g];
        }
        for (Mask d = from.w ^ to.w; d; d &= d - 1) {
            int i = std::countr_zero(d);
            u64 sg = to.w >> i & 1 ? 2 : -2ULL;
            for (int g = 0; g < NSYM; g++) c.t[g] += sg * sy.p3[i][g];
        }
        return c;
    }
    static Codes codesOf(const St &s) { return codesFrom(Codes{}, St{}, s); }
    // Key of a state, the same for all its symmetric images. Never 0. Mixed radix, exact:
    // ((t * (C + 1) + ko + 1) * 2 + player - 1) + 1 with t the smallest code (ties: the smallest
    // ko image), so at most 2 (C + 1) 3^C, which fits 64 bits up to 36 points.
    static constexpr bool keyFits() {
        unsigned __int128 v = 2 * (C + 1);
        for (int i = 0; i < C; i++) v *= 3;
        return v < ((unsigned __int128)1 << 64);
    }
    static_assert(keyFits(), "ForwardSolve: position keys need 2 (C + 1) 3^C < 2^64, up to 36 points");
    static u64 keyOf(const St &s, const Codes &c) {
        const Syms &sy = syms();
        u64 t = c.t[0];
        int ko = s.ko;
        for (int g = 1; g < NSYM; g++) {
            int k = s.ko < 0 ? -1 : sy.img[g][s.ko];
            if (c.t[g] < t || (c.t[g] == t && k < ko)) t = c.t[g], ko = k;
        }
        return (t * (C + 1) + (u64)(ko + 1)) * 2 + (u64)(s.player - 1) + 1;
    }

    // -------------------------------
    //             TABLE
    // -------------------------------
    struct Entry {
        u64 key = 0;
        u32 pn = 1, dn = 1;
    };
    // Buckets of PROBE entries, one cache line each: a lookup touches one line.
    static constexpr int PROBE = 4;
    struct alignas(64) Bucket {
        Entry e[PROBE];
    };
    static_assert(sizeof(Bucket) == 64);
    std::vector<Bucket> table;
    u64 mask = 0; // bucket index mask
    void resizeTable(int log2Entries) {
        table.assign((size_t)1 << (log2Entries - 2), Bucket{});
        mask = ((u64)1 << (log2Entries - 2)) - 1;
    }
    static u64 mix(u64 x) {
        x ^= x >> 33, x *= 0xff51afd7ed558ccdULL, x ^= x >> 33, x *= 0xc4ceb9fe1a85ec53ULL, x ^= x >> 33;
        return x;
    }
    const Entry *find(u64 key) const {
        const Bucket &b = table[mix(key) & mask];
        for (int i = 0; i < PROBE; i++) {
            const Entry &e = b.e[i];
            if (e.key == key) return &e;
        }
        return nullptr;
    }
    static bool isFinal(const Entry &e) { return e.pn == 0 || e.dn == 0; }
    void store(u64 key, u32 pn, u32 dn) {
        Bucket &b = table[mix(key) & mask];
        Entry *victim = nullptr;
        for (int i = 0; i < PROBE; i++) {
            Entry &e = b.e[i];
            if (e.key == key || e.key == 0) {
                if (e.key == 0) stats.entries++;
                e = Entry{key, pn, dn};
                return;
            }
            // Prefer to overwrite an unresolved entry, the one that stands for the least work.
            if (!isFinal(e) && (!victim || isFinal(*victim) || e.pn + e.dn < victim->pn + victim->dn)) victim = &e;
            else if (!victim) victim = &e;
        }
        bool final = pn == 0 || dn == 0;
        if (isFinal(*victim) && !final) { stats.dropped++; return; } // keep the proofs
        if (isFinal(*victim)) stats.finalsLost++;
        else stats.evicted++;
        *victim = Entry{key, pn, dn};
    }

    // -------------------------------
    //             SEARCH
    // -------------------------------
    struct Stats {
        u64 nodes = 0;        // positions expanded (calls of mid)
        u64 children = 0;     // children generated
        u64 adjudicated = 0;  // children decided by the hook
        u64 adjCalls = 0;
        u64 visits = 0;       // lazy mode: first visits, where the hook is asked
        u64 repetitions = 0;  // children that were on the line
        u64 twins = 0;        // children dropped as symmetric images of a sibling
        u64 banned = 0;       // Benson pruning: moves skipped inside a Benson area
        u64 cleaned = 0;      // ... children whose dead stones were removed
        u64 lineDisproofs = 0; // disproofs that could not be stored
        u64 proofs = 0, disproofs = 0; // final results stored
        u64 entries = 0, evicted = 0, dropped = 0, finalsLost = 0;
        u64 verified = 0, violations = 0;
        int maxDepth = 0;
        double seconds = 0;
    } stats;

    int prover        = 1;
    double eps        = 0.25;
    u64 nodeLimit     = ~0ULL;
    bool aborted      = false;
    bool verbose      = true;
    // lazy: ask the adjudication hook when a position is first entered instead of for every new
    // child. Far fewer (expensive) questions, but a decided child costs a visit to find out.
    bool lazy         = false;
    bool bensonPrune  = false; // see the top of the file
    std::function<int(const St &, Mask areaB, Mask areaW)> adjudicate; // +1 black wins, -1 white wins, 0 unknown
    bool bensonAreas = false; // compute both sides' Benson areas for every position (for the hook)
    std::function<int(const St &)> verify;     // true result: +1 / 0 / -1
    std::unordered_map<u64, int> line;         // key -> depth of the positions on the current line
    std::chrono::steady_clock::time_point t0;
    double lastPrint = 0;

    void check(const St &s, bool proven, const char *what) {
        if (!verify) return;
        stats.verified++;
        int truth       = verify(s);
        bool proverWins = truth == (prover == 1 ? 1 : -1);
        if (proven != proverWins) {
            if (stats.violations++ < 5) {
                printf("  *** %s says %s, the solution says %s:\n", what, proven ? "prover wins" : "prover does not win",
                       truth > 0 ? "black wins" : truth < 0 ? "white wins" : "draw");
                for (int i = 0; i < C; i++)
                    printf("%s%c%s", i % N ? " " : "      ", (s.b >> i & 1) ? 'X' : (s.w >> i & 1) ? 'O' : i == s.ko ? '*' : '.',
                           i % N == N - 1 ? "\n" : "");
                printf("      %s to move\n", s.player == 1 ? "black" : "white");
            }
        }
    }

    struct Kid {
        St s;
        u64 key;
        u32 pn, dn;
        int lean; // for a disproven child: CLEAN, or the depth it leans on
        int rank; // move order, see the top of the file
        int mv;   // -1 = pass, else the cell
        Mask areaB, areaW; // Benson areas (if computed)
    };
    // Progress: the children of the root and of the root move being searched, as they stand.
    struct View {
        const Kid *kids = nullptr;
        int n = 0, mv = -2; // mv: the move leading here (-2 at the root)
        bool orNode = false;
    } views[2];
    int rootMove = -2;
    // Rank of every move, indexed by mv + 1 (0 = pass).
    static inline const std::array<int, C + 1> moveRank = [] {
        std::array<int, C + 1> rank{};
        int idx[C];
        for (int i = 0; i < C; i++) idx[i] = i;
        auto line   = [](int i) { int r = i / N, c = i % N; return std::min(std::min(r, M - 1 - r), std::min(c, N - 1 - c)); };
        auto centre = [](int i) { int r = i / N, c = i % N; return std::abs(2 * r - (M - 1)) + std::abs(2 * c - (N - 1)); };
        std::stable_sort(idx, idx + C, [&](int a, int b) { return line(a) != line(b) ? line(a) > line(b) : centre(a) < centre(b); });
        for (int j = 0; j < C; j++) rank[idx[j] + 1] = j;
        rank[0] = C; // pass last
        return rank;
    }();
    struct Res {
        u32 pn, dn;
        int lean;
    };
    // Sums stop at INF - 1: INF itself must only come from a real proof or disproof.
    static u32 sat(u64 x) { return x >= INF ? INF - 1 : (u32)x; }

    // Ask the hook about a position that is not in the table. Returns true and stores the result if
    // it is decided.
    bool adjudicated(const St &c, Mask areaB, Mask areaW, u64 key, u32 &pn, u32 &dn) {
        stats.adjCalls++;
        int a = adjudicate(c, areaB, areaW);
        if (!a) return false;
        bool win = a == (prover == 1 ? 1 : -1);
        stats.adjudicated++;
        if (verify) { // an adjudication names the winner: check exactly that
            int truth = verify(c);
            if (truth == a) stats.verified++;
            else check(c, !(truth == (prover == 1 ? 1 : -1)), "adjudication");
        }
        pn = win ? 0 : INF, dn = win ? INF : 0;
        store(key, pn, dn);
        win ? stats.proofs++ : stats.disproofs++;
        return true;
    }

    Res mid(const St &s, const Codes &codes, Mask areaB, Mask areaW, u64 key, u32 thPn, u32 thDn, int depth) {
        if (lazy && adjudicate && !find(key)) { // first visit
            u32 pn, dn;
            stats.visits++;
            if (adjudicated(s, areaB, areaW, key, pn, dn)) return {pn, dn, CLEAN};
        }
        stats.nodes++;
        if (depth > stats.maxDepth) stats.maxDepth = depth;
        if ((stats.nodes & 0xFFFFF) == 0) {
            if (stats.nodes >= nodeLimit) aborted = true;
            double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            if (verbose && t - lastPrint > 30) {
                lastPrint = t;
                printf("    %llu nodes, %llu table entries, %llu proofs, %llu disproofs, depth %d [%.0fs]\n", stats.nodes,
                       stats.entries, stats.proofs, stats.disproofs, depth, t);
                for (const View &v : views)
                    if (v.n) printView(v);
            }
        }
        const bool orNode = s.player == prover;
        Kid kids[C + 1];
        int n = 0;
        line[key] = depth;
        const Mask ban = bensonPrune ? areaB | areaW : 0;
        Fast::moves(s, [&](int mv, PlayResult r, const St &c0) {
            if (mv >= 0 && (ban >> mv & 1)) { stats.banned++; return true; }
            St c = c0;
            Mask cb = areaB, cw = areaW; // a pass changes nothing; the opponent's area never changes
            if (bensonAreas && mv >= 0) {
                const bool blackMoved = c.player == 2;
                Mask a = Benson::area(blackMoved ? c.b : c.w);
                (blackMoved ? cb : cw) = a;
                if (bensonPrune) { // the opponent's stones inside the mover's area are dead: remove them
                    Mask &opp = blackMoved ? c.w : c.b;
                    if (opp & a) opp &= ~a, stats.cleaned++;
                }
            }
            Kid &k = kids[n++];
            k.s    = c, k.key = 0, k.lean = CLEAN, k.rank = moveRank[mv + 1], k.mv = mv, k.areaB = cb, k.areaW = cw;
            stats.children++;
            if (r != OTHER) { // the move ends the game
                bool win = (r == WIN) == (prover == 1);
                k.pn = win ? 0 : INF, k.dn = win ? INF : 0;
                return true;
            }
            k.key = keyOf(c, codesFrom(codes, s, c));
            for (int i = 0; i + 1 < n; i++)
                if (kids[i].key == k.key) { n--, stats.twins++; return true; } // a symmetric twin: keep one
            auto it = line.find(k.key);
            if (it != line.end()) { // repetition: a draw, so not a win
                stats.repetitions++;
                k.pn = INF, k.dn = 0, k.lean = it->second;
                return true;
            }
            if (const Entry *e = find(k.key)) {
                k.pn = e->pn, k.dn = e->dn;
                return true;
            }
            k.pn = k.dn = 1;
            if (adjudicate && !lazy) adjudicated(c, cb, cw, k.key, k.pn, k.dn);
            return true;
        });

        for (int i = 1; i < n; i++) // into move order (insertion sort, at most C + 1 children)
            for (int j = i; j > 0 && kids[j].rank < kids[j - 1].rank; j--) std::swap(kids[j], kids[j - 1]);
        if (depth < 2) views[depth] = View{kids, n, depth ? rootMove : -2, orNode};
        Res res;
        while (true) {
            // This node's numbers, the best child and the runner-up.
            u64 sum = 0;
            u32 mn = INF, second = INF, mx = 0;
            int best = -1, lean = CLEAN, leanBest = -1, open = 0;
            bool settledKid = false; // a summed number at INF: this node is settled anyway
            for (int i = 0; i < n; i++) {
                u32 a = orNode ? kids[i].pn : kids[i].dn; // minimised
                u32 b = orNode ? kids[i].dn : kids[i].pn; // summed
                sum += b;
                if (b >= INF) settledKid = true;
                else if (b > 0) mx = std::max(mx, b), open++;
                if (a < mn) second = mn, mn = a, best = i;
                else if (a < second) second = a;
                if (orNode) { // disproven only if every move is: leans on the shallowest
                    if (kids[i].dn == 0) lean = std::min(lean, kids[i].lean);
                } else if (kids[i].dn == 0 && kids[i].lean > leanBest) leanBest = kids[i].lean; // one suffices: the cleanest
            }
            if (sum > BIG && !settledKid) sum = (u64)mx + open - 1; // explosion: the weak sum
            u32 pn = orNode ? mn : sat(sum), dn = orNode ? sat(sum) : mn;
            if (!orNode) lean = leanBest < 0 ? CLEAN : leanBest;
            if (pn == 0) { // proven
                store(key, 0, INF);
                stats.proofs++;
                check(s, true, "proof");
                res = {0, INF, CLEAN};
                break;
            }
            if (dn == 0) { // disproven: final only if it leans on nothing above this node
                if (lean >= depth) {
                    store(key, INF, 0);
                    stats.disproofs++;
                    check(s, false, "disproof");
                    res = {INF, 0, CLEAN};
                } else {
                    stats.lineDisproofs++;
                    res = {INF, 0, lean};
                }
                break;
            }
            if (pn >= thPn || dn >= thDn || aborted) {
                store(key, pn, dn);
                res = {pn, dn, CLEAN};
                break;
            }
            // Thresholds for the best child.
            Kid &k   = kids[best];
            u32 lim  = second >= INF ? INF : sat(std::max<u64>((u64)second + 1, (u64)(second * (1.0 + eps)) + 1));
            u32 cPn, cDn;
            if (orNode) {
                cPn = std::min(thPn, lim);
                cDn = thDn >= INF ? INF : sat((u64)thDn - dn + k.dn);
            } else {
                cDn = std::min(thDn, lim);
                cPn = thPn >= INF ? INF : sat((u64)thPn - pn + k.pn);
            }
            if (depth == 0) rootMove = k.mv;
            Res r  = mid(k.s, codesFrom(codes, s, k.s), k.areaB, k.areaW, k.key, cPn, cDn, depth + 1);
            k.pn = r.pn, k.dn = r.dn, k.lean = r.lean;
        }
        line.erase(key);
        if (depth < 2) views[depth].n = 0;
        return res;
    }

    // One progress line for a node: its numbers and its moves, counted as settled for the prover
    // ("wins" at the prover's turn, "answered" at the opponent's), settled against it
    // ("refuted" / "refuting"), untouched (still 1/1) and open, with the open ones most likely
    // to settle the node first.
    void printView(const View &v) const {
        auto name = [](int mv) {
            static char buf[4][16];
            static int i = 0;
            char *b = buf[i++ & 3];
            if (mv < 0) snprintf(b, 16, "pass");
            else snprintf(b, 16, "%d,%d", mv / N, mv % N);
            return b;
        };
        int proven = 0, disproven = 0, fresh = 0;
        u64 sum = 0;
        u32 mn = INF;
        std::vector<const Kid *> open;
        for (int i = 0; i < v.n; i++) {
            const Kid &k = v.kids[i];
            u32 a = v.orNode ? k.pn : k.dn, b = v.orNode ? k.dn : k.pn;
            mn = std::min(mn, a), sum += b;
            if (k.pn == 0) { proven++; continue; }
            if (k.dn == 0) { disproven++; continue; }
            if (k.pn == 1 && k.dn == 1) fresh++;
            else open.push_back(&k);
        }
        std::sort(open.begin(), open.end(), [&](const Kid *x, const Kid *y) {
            return (v.orNode ? x->pn : x->dn) < (v.orNode ? y->pn : y->dn);
        });
        const int mover = v.orNode ? prover : 3 - prover;
        u32 pn = v.orNode ? mn : sat(sum), dn = v.orNode ? sat(sum) : mn;
        // At the prover's turn a proven move wins and a disproven one is refuted; at the
        // opponent's turn a proven reply is answered and a disproven one refutes.
        printf("      %s%s: %s to move, pn %u dn %u | %d %s: %d %s, %d %s, %zu open, %d untouched", v.mv == -2 ? "root" : "after ",
               v.mv == -2 ? "" : name(v.mv), mover == 1 ? "black" : "white", pn, dn, v.n, v.orNode ? "moves" : "replies",
               proven, v.orNode ? "win" : "answered", disproven, v.orNode ? "refuted" : "refuting", open.size(), fresh);
        for (size_t i = 0; i < open.size() && i < 4; i++)
            printf("%s%s %u/%u", i ? ", " : " | open: ", name(open[i]->mv), open[i]->pn, open[i]->dn);
        printf("\n");
    }

    // Benson pruning at the start position: remove both sides' stones inside the other's area.
    static St cleanBoth(St s) {
        Mask db = s.b & Benson::area(s.w), dw = s.w & Benson::area(s.b);
        s.b &= ~db, s.w &= ~dw;
        return s;
    }

    // 1 = the prover wins, 0 = it does not (the opponent wins or draws), -1 = stopped at the node limit.
    int solve(const St &start, int proverColour) {
        prover  = proverColour;
        stats   = Stats{};
        aborted = false;
        line.clear();
        if (table.empty()) resizeTable(22);
        else std::fill(table.begin(), table.end(), Bucket{});
        t0        = std::chrono::steady_clock::now();
        lastPrint = 0;
        views[0].n = views[1].n = 0;
        bensonAreas = bensonAreas || bensonPrune;
        St root     = bensonPrune ? cleanBoth(start) : start;
        Mask rootB  = bensonAreas ? Benson::area(root.b) : 0, rootW = bensonAreas ? Benson::area(root.w) : 0;
        Codes codes = codesOf(root);
        Res r       = mid(root, codes, rootB, rootW, keyOf(root, codes), INF, INF, 0);
        stats.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (r.pn == 0) return 1;
        if (r.dn == 0) return 0;
        return -1;
    }
};
