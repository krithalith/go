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
// The search is depth first: mid() stays in a node while pn < thPn and
// dn < thDn, always descending into the best child (smallest pn at OR,
// smallest dn at AND) with thresholds that say when that child stops being the
// best choice (second best * (1 + eps)) or the node itself must return.
//
// Table. Positions are stored modulo the board symmetries: key = canonical
// board in base 3, ko point, player. An entry holds (pn, dn). Proofs and final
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
// Hooks. adjudicate(state) may decide a position without search (+1 black
// wins, -1 white wins, 0 unknown); it is asked once per new child. verify
// (state), if set, returns the true result (+1 / 0 / -1) and every final
// result and every adjudication is checked against it.
// ============================================================================
#include "fast_markov.hpp"
#include <functional>
#include <unordered_map>

template <int M_, int N_, float Komi_>
struct ForwardSolve {
    static constexpr int M = M_, N = N_, C = M * N;
    using Fast = FastMarkov<M, N, Komi_>;
    using St   = typename Fast::St;
    using Mask = typename Fast::Mask;
    using u64  = unsigned long long;
    using u32  = uint32_t;
    static constexpr u32 INF  = 1u << 30;
    static constexpr int CLEAN = 1 << 30; // a disproof that leans on no line position

    // -------------------------------
    //         CANONICAL KEYS
    // -------------------------------
    static constexpr int NSYM = M == N ? 8 : 4;
    struct Syms {
        int img[8][C];           // img[g][cell]
        u32 tab[8][4][256];      // mask image by bytes
        unsigned char tern[32][32]; // five cells -> base 3 (1 = black, 2 = white)
        Syms() {
            for (int g = 0; g < 8; g++)
                for (int i = 0; i < C; i++) {
                    int r = i / N, c = i % N;
                    if (g & 1) r = M - 1 - r;
                    if (g & 2) c = N - 1 - c;
                    if ((g & 4) && M == N) std::swap(r, c);
                    img[g][i] = r * N + c;
                }
            for (int g = 0; g < 8; g++)
                for (int byte = 0; byte < 4; byte++)
                    for (int v = 0; v < 256; v++) {
                        u32 out = 0;
                        for (int bit = 0; bit < 8; bit++)
                            if ((v >> bit & 1) && byte * 8 + bit < C) out |= 1u << img[g][byte * 8 + bit];
                        tab[g][byte][v] = out;
                    }
            for (int b = 0; b < 32; b++)
                for (int w = 0; w < 32; w++) {
                    int v = 0, p = 1;
                    for (int i = 0; i < 5; i++, p *= 3) v += p * ((b >> i & 1) ? 1 : (w >> i & 1) ? 2 : 0);
                    tern[b][w] = (unsigned char)v;
                }
        }
        u32 apply(int g, u32 m) const { return tab[g][0][m & 255] | tab[g][1][(m >> 8) & 255] | tab[g][2][(m >> 16) & 255] | tab[g][3][m >> 24]; }
    };
    static const Syms &syms() {
        static const Syms s;
        return s;
    }
    // Key of a state, the same for all its symmetric images. Never 0.
    static u64 keyOf(const St &s) {
        const Syms &sy = syms();
        u64 best = ~0ULL;
        int ko   = -1;
        for (int g = 0; g < NSYM; g++) {
            u64 bw = (u64)sy.apply(g, s.b) << 32 | sy.apply(g, s.w);
            int k  = s.ko < 0 ? -1 : sy.img[g][s.ko];
            if (bw < best) best = bw, ko = k;
            else if (bw == best && k < ko) ko = k;
        }
        u32 b = (u32)(best >> 32), w = (u32)best;
        u64 t = 0;
        for (int ch = (C + 4) / 5 - 1; ch >= 0; ch--) t = t * 243 + sy.tern[(b >> (5 * ch)) & 31][(w >> (5 * ch)) & 31];
        return ((t << 6) | (u64)((ko + 1) << 1) | (u64)(s.player - 1)) + 1;
    }

    // -------------------------------
    //             TABLE
    // -------------------------------
    struct Entry {
        u64 key = 0;
        u32 pn = 1, dn = 1;
    };
    std::vector<Entry> table;
    u64 mask = 0;
    static constexpr int PROBE = 4;
    void resizeTable(int log2Entries) {
        table.assign((size_t)1 << log2Entries, Entry{});
        mask = ((u64)1 << log2Entries) - 1;
    }
    static u64 mix(u64 x) {
        x ^= x >> 33, x *= 0xff51afd7ed558ccdULL, x ^= x >> 33, x *= 0xc4ceb9fe1a85ec53ULL, x ^= x >> 33;
        return x;
    }
    const Entry *find(u64 key) const {
        u64 h = mix(key);
        for (int i = 0; i < PROBE; i++) {
            const Entry &e = table[(h + i) & mask];
            if (e.key == key) return &e;
        }
        return nullptr;
    }
    static bool isFinal(const Entry &e) { return e.pn == 0 || e.dn == 0; }
    void store(u64 key, u32 pn, u32 dn) {
        u64 h = mix(key);
        Entry *victim = nullptr;
        for (int i = 0; i < PROBE; i++) {
            Entry &e = table[(h + i) & mask];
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
    std::function<int(const St &)> adjudicate; // +1 black wins, -1 white wins, 0 unknown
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
    };
    struct Res {
        u32 pn, dn;
        int lean;
    };
    static u32 sat(u64 x) { return x >= INF ? INF : (u32)x; }

    // Ask the hook about a position that is not in the table. Returns true and stores the result if
    // it is decided.
    bool adjudicated(const St &c, u64 key, u32 &pn, u32 &dn) {
        stats.adjCalls++;
        int a = adjudicate(c);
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

    Res mid(const St &s, u64 key, u32 thPn, u32 thDn, int depth) {
        if (lazy && adjudicate && !find(key)) { // first visit
            u32 pn, dn;
            stats.visits++;
            if (adjudicated(s, key, pn, dn)) return {pn, dn, CLEAN};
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
            }
        }
        const bool orNode = s.player == prover;
        Kid kids[C + 1];
        int n = 0;
        line[key] = depth;
        Fast::moves(s, [&](int, PlayResult r, const St &c) {
            Kid &k = kids[n++];
            k.s    = c, k.key = 0, k.lean = CLEAN;
            stats.children++;
            if (!r.isOther()) { // the move ends the game
                bool win = r.isWin() == (prover == 1);
                k.pn = win ? 0 : INF, k.dn = win ? INF : 0;
                return true;
            }
            k.key   = keyOf(c);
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
            if (adjudicate && !lazy) adjudicated(c, k.key, k.pn, k.dn);
            return true;
        });

        Res res;
        while (true) {
            // This node's numbers, the best child and the runner-up.
            u64 sum = 0;
            u32 mn = INF, second = INF;
            int best = -1, lean = CLEAN, leanBest = -1;
            for (int i = 0; i < n; i++) {
                u32 a = orNode ? kids[i].pn : kids[i].dn; // minimised
                u32 b = orNode ? kids[i].dn : kids[i].pn; // summed
                sum += b;
                if (a < mn) second = mn, mn = a, best = i;
                else if (a < second) second = a;
                if (orNode) { // disproven only if every move is: leans on the shallowest
                    if (kids[i].dn == 0) lean = std::min(lean, kids[i].lean);
                } else if (kids[i].dn == 0 && kids[i].lean > leanBest) leanBest = kids[i].lean; // one suffices: the cleanest
            }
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
            u32 lim  = sat(std::max<u64>((u64)second + 1, (u64)(second * (1.0 + eps)) + 1));
            u32 cPn, cDn;
            if (orNode) {
                cPn = std::min(thPn, lim);
                cDn = thDn >= INF ? INF : sat((u64)thDn - dn + k.dn);
            } else {
                cDn = std::min(thDn, lim);
                cPn = thPn >= INF ? INF : sat((u64)thPn - pn + k.pn);
            }
            Res r  = mid(k.s, k.key, cPn, cDn, depth + 1);
            k.pn = r.pn, k.dn = r.dn, k.lean = r.lean;
        }
        line.erase(key);
        return res;
    }

    // 1 = the prover wins, 0 = it does not (the opponent wins or draws), -1 = stopped at the node limit.
    int solve(const St &start, int proverColour) {
        prover  = proverColour;
        stats   = Stats{};
        aborted = false;
        line.clear();
        if (table.empty()) resizeTable(22);
        else std::fill(table.begin(), table.end(), Entry{});
        t0        = std::chrono::steady_clock::now();
        lastPrint = 0;
        Res r     = mid(start, keyOf(start), INF, INF, 0);
        stats.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (r.pn == 0) return 1;
        if (r.dn == 0) return 0;
        return -1;
    }
};
