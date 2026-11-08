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
// kept up to date move by move). Keys are exact: 64 bits up to 36 points,
// 128 above (quotiented into the same 16-byte entries, see slot()), so two
// positions never share an entry. An entry holds (pn, dn) of a searched
// position; a final one (proof or final disproof) holds the work it took
// (nodes expanded) instead of INF. A new entry is always stored; a full bucket
// of four gives up an unresolved entry if it has one, else its cheapest final.
// Adjudicated positions are not stored (asking the hook again is cheap, and
// they would fill the table). Any lost entry only costs time.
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
// Proof ranks and proof records (for certificates, certificate.hpp). Every
// proof gets a rank: one more than the least rank of the proven children
// (prover to move) or the greatest (opponent to move), where a child that ends
// the game or is adjudicated has rank 0 and a child proven in the table has the
// rank its entry holds. With `proofs` set, every proof is also written out as
// a record (key, rank). A position proven again (after the table lost it) gets
// a record of its own, maybe with another rank. Every rank a table entry holds
// is a record's, so every record is backed by children each with a record of
// lower rank (or settled): taking for every key its LEAST recorded rank keeps
// that true, and the records are a proof of every key in them, without cycles.
// (The table alone is not: proofs found again after losses can lean on each
// other in a cycle.) The certificate is the part the start needs.
//
// Hooks. adjudicate(state) may decide a position without search (+1 black
// wins, -1 white wins, 0 unknown); it is asked once per new child. verify
// (state), if set, returns the true result (+1 / 0 / -1) and every final
// result and every adjudication is checked against it.
// ============================================================================
#include "fast_markov.hpp"
#include "huge_pages.hpp"
#include <bit>
#include <atomic>
#include <immintrin.h>
#ifndef __AVX__
#error "forward_solve.hpp needs AVX (whole 16-byte table entries); build with -march=native"
#endif
#include <functional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <vector>

template <int M_, int N_, float Komi_>
struct ForwardSolve {
    static constexpr int M = M_, N = N_, C = M * N;
    using Fast = FastMarkov<M, N, Komi_>;
    using St   = typename Fast::St;
    using Mask = typename Fast::Mask;
    using u64  = unsigned long long;
    using u32  = uint32_t;
    // Keys (keyOf) are below 2 (C + 1) 3^C + 1: KEYBITS bits, a u64 up to 36 points, else 128 bits.
    static constexpr int keyBits() {
        unsigned __int128 v = 2 * (C + 1);
        for (int i = 0; i < C; i++) v *= 3;
        v += 1;
        int b = 0;
        while (b < 128 && (v >> b) != 0) b++;
        return b;
    }
    static constexpr int KEYBITS = keyBits();
    static_assert(C <= 64 && KEYBITS <= 120, "ForwardSolve: board too large for the keys");
#ifndef FS_WIDE_KEYS
#define FS_WIDE_KEYS 0 // 1: 128-bit quotiented keys even where 64 bits would do (tests)
#endif
    static constexpr bool WIDE = KEYBITS > 64 || FS_WIDE_KEYS;
    using Key = std::conditional_t<WIDE, unsigned __int128, u64>;
    struct KeyHash {
        size_t operator()(Key k) const { return (size_t)mix((u64)k ^ mix((u64)(k >> 32 >> 32))); }
    };
    static constexpr u32 INF  = 1u << 30;
    static constexpr int CLEAN = 1 << 30; // a disproof that leans on no line position
    static constexpr u64 BIG   = 1u << 20; // sums above this are replaced by the weak sum
    static constexpr u32 PROVEN = 1u << 31; // a proven table entry: pn = PROVEN | rank
    static constexpr u32 NORANK = PROVEN - 1; // a proof whose rank is not known (never expected)

    // -------------------------------
    //         CANONICAL KEYS
    // -------------------------------
    static constexpr int NSYM = M == N ? 8 : 4;
    // Codes: the board of every symmetric image g in base 3, t[g] = sum over the stones of
    // colour (1 black, 2 white) * 3^img(g, cell). Kept up to date move by move (mid() gets its
    // node's codes from the parent): a move changes a cell or a few, so a child's codes are its
    // parent's plus a few table terms per image.
    struct Codes {
        Key t[NSYM];
    };
    struct Syms {
        int img[8][C]; // img[g][cell]
        Key p3[C][8];  // 3^img[g][cell]
        Syms() {
            for (int g = 0; g < 8; g++)
                for (int i = 0; i < C; i++) {
                    int r = i / N, c = i % N;
                    if (g & 1) r = M - 1 - r;
                    if (g & 2) c = N - 1 - c;
                    if ((g & 4) && M == N) std::swap(r, c);
                    img[g][i] = r * N + c;
                    Key p = 1;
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
            const Key sg = to.b >> i & 1 ? (Key)1 : (Key)0 - 1;
            for (int g = 0; g < NSYM; g++) c.t[g] += sg * sy.p3[i][g];
        }
        for (Mask d = from.w ^ to.w; d; d &= d - 1) {
            int i = std::countr_zero(d);
            const Key sg = to.w >> i & 1 ? (Key)2 : (Key)0 - 2;
            for (int g = 0; g < NSYM; g++) c.t[g] += sg * sy.p3[i][g];
        }
        return c;
    }
    static Codes codesOf(const St &s) { return codesFrom(Codes{}, St{}, s); }
    // Key of a state, the same for all its symmetric images. Never 0. Mixed radix, exact:
    // ((t * (C + 1) + ko + 1) * 2 + player - 1) + 1 with t the smallest code (ties: the smallest
    // ko image), so below 2 (C + 1) 3^C + 1: KEYBITS bits.
    static Key keyOf(const St &s, const Codes &c) {
        const Syms &sy = syms();
        Key t = c.t[0];
        int ko = s.ko;
        for (int g = 1; g < NSYM; g++) {
            int k = s.ko < 0 ? -1 : sy.img[g][s.ko];
            if (c.t[g] < t || (c.t[g] == t && k < ko)) t = c.t[g], ko = k;
        }
        return (t * (C + 1) + (Key)(ko + 1)) * 2 + (Key)(s.player - 1) + 1;
    }

    // -------------------------------
    //             TABLE
    // -------------------------------
    // An entry: unresolved (pn, dn), both > 0 and below INF; or final, with the work it took (nodes
    // expanded, at least 1) in the field that would otherwise hold INF: disproven (work, 0), proven
    // (PROVEN | rank, work) with the proof's rank (see the top of the file).
    // Entries are read and written whole, with one aligned 16-byte access each (atomic on x86 with
    // AVX; test_forward_solve.cpp checks it), so threads can share a table without locks: a reader
    // sees one whole entry or another, never a mix. A lost update only costs time.
    struct alignas(16) Entry {
        u64 key = 0; // the tag of the position's key (slot()); 0 = empty
        u32 pn = 1, dn = 1;
    };
    // Buckets of PROBE entries, one cache line each: a lookup touches one line.
    static constexpr int PROBE = 4;
    struct alignas(64) Bucket {
        Entry e[PROBE];
    };
    static_assert(sizeof(Bucket) == 64);
    struct Table {
        BigVec<Bucket> b; // huge pages asked for (huge_pages.hpp)
        u64 mask = 0; // bucket index mask
        int bits = 0; // log2 of the number of buckets
        void resize(int log2Entries) {
            bits = log2Entries - 2;
            if (WIDE && KEYBITS - bits > 63) { // the tag must fit 63 bits (slot())
                bits = KEYBITS - 63;
                fprintf(stderr, "ForwardSolve: %d-bit keys need a table of at least 2^%d entries; using that\n", KEYBITS, bits + 2);
            }
            b.assign((size_t)1 << bits, Bucket{});
            mask = ((u64)1 << bits) - 1;
        }
        void clear() { b.fill(Bucket{}); }
        // One vmovdqa each way, in asm: from intrinsics the compiler may (and does) split the copy
        // into two 8-byte moves, which another thread can see half done.
        static Entry load(const Entry &e) {
            __m128i v;
            asm volatile("vmovdqa %1, %0" : "=x"(v) : "m"(e));
            const u64 hi = (u64)_mm_extract_epi64(v, 1);
            return Entry{(u64)_mm_cvtsi128_si64(v), (u32)hi, (u32)(hi >> 32)};
        }
        static void save(Entry &e, const Entry &x) {
            const __m128i v = _mm_set_epi64x((long long)((u64)x.pn | (u64)x.dn << 32), (long long)x.key);
            asm volatile("vmovdqa %1, %0" : "=m"(e) : "x"(v));
        }
    };
    Table own;          // the table, unless several searchers share one
    Table *tt = &own;
    void resizeTable(int log2Entries) { tt->resize(log2Entries); }
    static u64 mix(u64 x) {
        x ^= x >> 33, x *= 0xff51afd7ed558ccdULL, x ^= x >> 33, x *= 0xc4ceb9fe1a85ec53ULL, x ^= x >> 33;
        return x;
    }
    // Where a key is stored: its bucket, and the tag kept in the entry. Keys of 64 bits are their
    // own tag. Wider keys are first scrambled by a bijection of the KEYBITS-bit numbers (xor-shifts
    // and odd multipliers, mod 2^KEYBITS); the low `bits` bits pick the bucket and the rest, plus 1
    // (never 0, which marks an empty entry), is the tag. Bucket and tag give back the scrambled key,
    // hence the key: a tag match is an exact match, as with 64-bit keys.
    static Key scramble(Key x) {
        const Key mask = KEYBITS >= 128 ? ~(Key)0 : ((Key)1 << KEYBITS) - 1;
        const Key k1 = (((Key)0x9E3779B97F4A7C15ULL << 32 << 32) | (Key)0xD1B54A32D192ED03ULL) & mask;
        const Key k2 = (((Key)0xC2B2AE3D27D4EB4FULL << 32 << 32) | (Key)0x94D049BB133111EBULL) & mask;
        constexpr int S = KEYBITS / 2;
        x ^= x >> S, x = (x * k1) & mask; // k1, k2 are odd
        x ^= x >> S, x = (x * k2) & mask;
        x ^= x >> S;
        return x;
    }
    u64 slot(Key key, u64 &tag) const {
        if constexpr (!WIDE) {
            tag = (u64)key;
            return mix((u64)key) & tt->mask;
        } else {
            const Key x = scramble(key);
            tag = (u64)(x >> tt->bits) + 1;
            return (u64)x & tt->mask;
        }
    }
    // (pn, dn) of a stored position, finals as (0, INF) / (INF, 0); a proof's rank into *rank.
    bool find(Key key, u32 &pn, u32 &dn, u32 *rank = nullptr) const {
        u64 tag;
        const Bucket &b = tt->b[slot(key, tag)];
        for (int i = 0; i < PROBE; i++) {
            const Entry e = Table::load(b.e[i]);
            if (e.key != tag) continue;
            if (e.dn == 0) pn = INF, dn = 0;
            else if (e.pn & PROVEN) {
                pn = 0, dn = INF;
                if (rank) *rank = e.pn & ~PROVEN;
            } else pn = e.pn, dn = e.dn;
            return true;
        }
        return false;
    }
    // A new entry is always stored (it belongs to the search in progress). A full bucket gives up
    // an unresolved entry if it has one (the smallest pn + dn), else the final that took the least
    // work. (Weighing pn + dn against work instead lost far more finals and searched more.)
    static bool isFinal(const Entry &e) { return e.dn == 0 || (e.pn & PROVEN); }
    static u64 worth(const Entry &e) {
        return e.dn == 0 ? (1ULL << 40) + e.pn : (e.pn & PROVEN) ? (1ULL << 40) + e.dn : (u64)e.pn + e.dn;
    }
    // A proof (pn = 0) with its rank, a disproof (dn = 0) or unresolved numbers.
    void store(Key key, u32 pn, u32 dn, u64 work = 0, u32 proofRank = NORANK) {
        const u32 w = (u32)std::clamp<u64>(work, 1, ~0u);
        u64 tag;
        Bucket &b = tt->b[slot(key, tag)];
        const Entry ne{tag, pn == 0 ? PROVEN | std::min(proofRank, NORANK) : dn == 0 ? w : pn, pn == 0 ? w : dn == 0 ? 0 : dn};
        int victim = -1;
        Entry ve{};
        for (int i = 0; i < PROBE; i++) {
            const Entry e = Table::load(b.e[i]);
            if (e.key == tag || e.key == 0) {
                if (e.key == 0) stats.entries++;
                Table::save(b.e[i], ne);
                return;
            }
            if (victim < 0 || worth(e) < worth(ve)) victim = i, ve = e;
        }
        isFinal(ve) ? stats.finalsLost++ : stats.evicted++;
        Table::save(b.e[victim], ne);
    }

    // -------------------------------
    //         PROOF RECORDS
    // -------------------------------
    // (key, rank) of every proof, appended to a file shared by the threads (each buffers its own).
    struct __attribute__((packed)) ProofRec {
        Key key;
        u32 rank;
    };
    struct ProofFile {
        FILE *f = nullptr;
        std::mutex mu;
        u64 count = 0;
        bool failed = false;
        void write(const std::vector<ProofRec> &v) {
            std::lock_guard<std::mutex> g(mu);
            if (fwrite(v.data(), sizeof(ProofRec), v.size(), f) != v.size()) failed = true;
            count += v.size();
        }
    };
    ProofFile *proofs = nullptr;
    std::vector<ProofRec> proofBuf;
    void record(Key key, u32 rank) {
        if (!proofs || rank >= NORANK) return;
        proofBuf.push_back({key, rank});
        if (proofBuf.size() >= (1u << 16)) flushProofs();
    }
    void flushProofs() {
        if (proofs && !proofBuf.empty()) proofs->write(proofBuf);
        proofBuf.clear();
    }
    // The rank of a proof from its children's, kid(i) = (pn, rank) of child i: NORANK if a child
    // it needs has none.
    template <class G>
    static u32 rankOfProof(bool orNode, int n, G kid) {
        u32 best = NORANK, worst = 0;
        for (int i = 0; i < n; i++) {
            const auto [pn, r] = kid(i);
            if (orNode) {
                if (pn == 0 && r < best) best = r;
            } else {
                if (r >= NORANK) return NORANK;
                worst = std::max(worst, r);
            }
        }
        const u32 r = orNode ? best : worst;
        return r >= NORANK ? NORANK : r + 1;
    }

    // -------------------------------
    //             SEARCH
    // -------------------------------
    struct Stats {
        u64 nodes = 0;        // positions expanded (calls of mid)
        u64 children = 0;     // children generated
        u64 adjudicated = 0;  // children decided by the hook
        u64 adjCalls = 0;
        u64 repetitions = 0;  // children that were on the line
        u64 twins = 0;        // children dropped as symmetric images of a sibling
        u64 lineDisproofs = 0; // disproofs that could not be stored
        u64 proofs = 0, disproofs = 0; // final results of searched positions
        u64 entries = 0, evicted = 0, finalsLost = 0;
        u64 unranked = 0; // proofs without a rank (a child without one; never expected)
        u64 verified = 0, violations = 0;
        int maxDepth = 0;
        double seconds = 0;
    } stats;

    int prover        = 1;
    static constexpr double eps = 0.25; // threshold growth
    u64 nodeLimit     = ~0ULL;
    bool aborted      = false;
    const std::atomic<bool> *stop = nullptr; // set by another thread: stop as soon as possible
    bool verbose      = true;
    std::function<int(const St &)> adjudicate; // +1 black wins, -1 white wins, 0 unknown
    std::function<int(const St &)> verify;     // true result: +1 / 0 / -1
    std::unordered_map<Key, int, KeyHash> line; // key -> depth of the positions on the current line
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
                printf("%s", Fast::text(s).c_str());
                printf("      %s to move\n", s.player == 1 ? "black" : "white");
            }
        }
    }

    struct Kid {
        St s;
        Key key;
        u32 pn, dn;
        int lean; // for a disproven child: CLEAN, or the depth it leans on
        int rank; // move order, see the top of the file
        int mv;   // -1 = pass, else the cell
        u32 proofRank; // proven: its rank in the proof log (0: an end or adjudicated), or NORANK
    };
    // Progress: the children of the first VIEWS nodes of the current line, as they stand (a
    // frame's children are updated whenever one of them returns).
    static constexpr int VIEWS = 4;
    struct View {
        const Kid *kids = nullptr;
        int n = 0;
        bool orNode = false;
    } views[VIEWS];
    int pathMv[VIEWS] = {}; // the move played at each of those depths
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
        u32 proofRank = NORANK;
    };
    // Sums stop at INF - 1: INF itself must only come from a real proof or disproof.
    static u32 sat(u64 x) { return x >= INF ? INF - 1 : (u32)x; }

    // A node's numbers from its children's (the rules at the top of the file; also the job tree's,
    // job_solve.hpp), kid(i) = (pn, dn, lean) of child i: pn, dn, the line depth a disproof leans
    // on, the child to descend into (the least minimised number, the first of equals) and the
    // runner-up's number.
    struct Numbers {
        u32 pn, dn;
        int lean, best;
        u32 second;
    };
    template <class K>
    static Numbers numbers(bool orNode, int n, K kid) {
        u64 sum = 0;
        u32 mn = INF, second = INF, mx = 0;
        int best = -1, lean = CLEAN, leanBest = -1, open = 0;
        bool settledKid = false; // a summed number at INF: this node is settled anyway
        for (int i = 0; i < n; i++) {
            const auto [kp, kd, kl] = kid(i);
            const u32 a = orNode ? kp : kd; // minimised
            const u32 b = orNode ? kd : kp; // summed
            sum += b;
            if (b >= INF) settledKid = true;
            else if (b > 0) mx = std::max(mx, b), open++;
            if (a < mn) second = mn, mn = a, best = i;
            else if (a < second) second = a;
            if (orNode) { // disproven only if every move is: leans on the shallowest
                if (kd == 0) lean = std::min(lean, kl);
            } else if (kd == 0 && kl > leanBest) leanBest = kl; // one suffices: the cleanest
        }
        if (sum > BIG && !settledKid) sum = (u64)mx + open - 1; // explosion: the weak sum
        if (!orNode) lean = leanBest < 0 ? CLEAN : leanBest;
        return {orNode ? mn : sat(sum), orNode ? sat(sum) : mn, lean, best, second};
    }
    // The thresholds of the child descended into, (kPn, kDn), under a node with numbers (pn, dn) and
    // thresholds (thPn, thDn), in place: the minimised number up to the runner-up's `second` times
    // 1 + eps (INF: none), the summed one by as much as the node may still grow.
    static void childThresholds(bool orNode, u32 pn, u32 dn, u32 &thPn, u32 &thDn, u32 kPn, u32 kDn, u32 second) {
        const u32 lim = second >= INF ? INF : sat(std::max<u64>((u64)second + 1, (u64)(second * (1.0 + eps)) + 1));
        if (orNode) thPn = std::min(thPn, lim), thDn = thDn >= INF ? INF : sat((u64)thDn - dn + kDn);
        else thDn = std::min(thDn, lim), thPn = thPn >= INF ? INF : sat((u64)thPn - pn + kPn);
    }

    // Ask the hook about a position that is not in the table. Returns true if it is decided. The
    // result is not stored: asking again is cheaper than the table space it would take.
    bool adjudicated(const St &c, u32 &pn, u32 &dn) {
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
        return true;
    }

    // The children of s (whose key is already on the line), in move order: each with its numbers
    // from the game's end, a repetition of the line (a draw), the table, the hook or (1, 1).
    // Symmetric twins of an earlier child are dropped. Returns how many.
    // The table buckets of all children are fetched together before any is read (their cache misses
    // overlap instead of coming one after another); the results do not change.
    void prefetchKey(Key key) const {
        u64 tag;
        __builtin_prefetch(&tt->b[slot(key, tag)], 0, 1);
    }
    int genKids(const St &s, const Codes &codes, Kid *kids) {
        int n = 0, np = 0;
        int pending[C + 2]; // children still to look up in the table (and to ask the hook about)
        Fast::moves(s, [&](int mv, PlayResult r, const St &c) {
            Kid &k = kids[n++];
            k.s    = c, k.key = 0, k.lean = CLEAN, k.rank = moveRank[mv + 1], k.mv = mv, k.proofRank = NORANK;
            stats.children++;
            if (r != OTHER) { // the move ends the game
                bool win = (r == WIN) == (prover == 1);
                k.pn = win ? 0 : INF, k.dn = win ? INF : 0;
                if (win) k.proofRank = 0;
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
            prefetchKey(k.key);
            pending[np++] = n - 1;
            return true;
        });
        for (int t = 0; t < np; t++) {
            Kid &k = kids[pending[t]];
            if (find(k.key, k.pn, k.dn, &k.proofRank)) continue;
            k.pn = k.dn = 1;
            if (adjudicate && adjudicated(k.s, k.pn, k.dn) && k.pn == 0) k.proofRank = 0;
        }
        for (int i = 1; i < n; i++) // into move order (insertion sort, at most C + 1 children)
            for (int j = i; j > 0 && kids[j].rank < kids[j - 1].rank; j--) std::swap(kids[j], kids[j - 1]);
        return n;
    }

    Res mid(const St &s, const Codes &codes, Key key, u32 thPn, u32 thDn, int depth) {
        const u64 nodes0 = stats.nodes++; // work of this node: stats.nodes - nodes0
        if (depth > stats.maxDepth) stats.maxDepth = depth;
        if (stats.nodes >= nodeLimit || (stop && stop->load(std::memory_order_relaxed))) aborted = true;
        if (verbose && (stats.nodes & 0xFFFFF) == 0) {
            double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            if (t - lastPrint > 30) {
                lastPrint = t;
                printf("    %llu nodes, %llu table entries, %llu proofs, %llu disproofs, depth %d [%.0fs]\n", stats.nodes,
                       stats.entries, stats.proofs, stats.disproofs, depth, t);
                for (int d = 0; d < VIEWS && views[d].n; d++) printView(views[d], d);
            }
        }
        const bool orNode = s.player == prover;
        Kid kids[C + 1];
        line[key] = depth;
        const int n = genKids(s, codes, kids);
        if (depth < VIEWS) views[depth] = View{kids, n, orNode};
        Res res;
        while (true) {
            // This node's numbers, the best child and the runner-up.
            const Numbers nu = numbers(orNode, n, [&](int i) { return std::tuple<u32, u32, int>{kids[i].pn, kids[i].dn, kids[i].lean}; });
            const u32 pn = nu.pn, dn = nu.dn;
            const int lean = nu.lean;
            if (pn == 0) { // proven
                const u32 pr = rankOfProof(orNode, n, [&](int i) { return std::pair<u32, u32>{kids[i].pn, kids[i].proofRank}; });
                if (pr >= NORANK) stats.unranked++;
                record(key, pr);
                store(key, 0, INF, stats.nodes - nodes0, pr);
                stats.proofs++;
                check(s, true, "proof");
                res = {0, INF, CLEAN, pr};
                break;
            }
            if (dn == 0) { // disproven: final only if it leans on nothing above this node
                if (lean >= depth) {
                    store(key, INF, 0, stats.nodes - nodes0);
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
            Kid &k  = kids[nu.best];
            u32 cPn = thPn, cDn = thDn;
            childThresholds(orNode, pn, dn, cPn, cDn, k.pn, k.dn, nu.second);
            if (depth < VIEWS) pathMv[depth] = k.mv;
            Res r  = mid(k.s, codesFrom(codes, s, k.s), k.key, cPn, cDn, depth + 1);
            k.pn = r.pn, k.dn = r.dn, k.lean = r.lean, k.proofRank = r.proofRank;
        }
        line.erase(key);
        if (depth < VIEWS) views[depth].n = 0;
        return res;
    }

    // One progress line for a node: its numbers and its moves, counted as settled for the prover
    // ("wins" at the prover's turn, "answered" at the opponent's), settled against it
    // ("refuted" / "refuting"), untouched (still 1/1) and open, with the open ones most likely
    // to settle the node first.
    void printView(const View &v, int depth) const {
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
        std::string at = depth ? "after" : "root";
        for (int d = 0; d < depth; d++) at += std::string(" ") + name(pathMv[d]);
        printf("      %s: %s to move, pn %u dn %u | %d %s: %d %s, %d %s, %zu open, %d untouched", at.c_str(),
               mover == 1 ? "black" : "white", pn, dn, v.n, v.orNode ? "moves" : "replies",
               proven, v.orNode ? "win" : "answered", disproven, v.orNode ? "refuted" : "refuting", open.size(), fresh);
        for (size_t i = 0; i < open.size() && i < 4; i++)
            printf("%s%s %u/%u", i ? ", " : " | open: ", name(open[i]->mv), open[i]->pn, open[i]->dn);
        printf("\n");
    }

    // Settings and the table from another searcher (for the threads of job_solve.hpp).
    void configureFrom(const ForwardSolve &o) {
        prover = o.prover;
        adjudicate = o.adjudicate, verify = o.verify, tt = o.tt, proofs = o.proofs;
    }
    // One job: search s, the position at depth path.size() of a line through the positions with
    // these keys, for at most `budget` nodes, until its numbers pass the thresholds (but at
    // least budget / 10 nodes), or until stopped. Returns its numbers as mid() does;
    // the work is the growth of stats.nodes. The table is not cleared.
    Res job(const St &s, const Codes &codes, Key key, const std::vector<Key> &path, u64 budget,
            u32 thPn = INF, u32 thDn = INF) {
        line.clear();
        for (size_t i = 0; i < path.size(); i++) line[path[i]] = (int)i;
        const u64 n0 = stats.nodes;
        nodeLimit = n0 + budget, aborted = false;
        Res r = mid(s, codes, key, thPn, thDn, (int)path.size());
        // At least a tenth of the budget, whatever the thresholds: a job that is over its thresholds
        // at once would otherwise cost a round trip through the job tree for a node or two.
        if (r.pn && r.dn && !aborted && stats.nodes - n0 < budget / 10) {
            nodeLimit = n0 + budget / 10;
            r = mid(s, codes, key, INF, INF, (int)path.size());
        }
        line.clear();
        flushProofs();
        return r;
    }

    // 1 = the prover wins, 0 = it does not (the opponent wins or draws), -1 = stopped at the node limit.
    int solve(const St &start, int proverColour) {
        prover  = proverColour;
        stats   = Stats{};
        aborted = false;
        line.clear();
        if (tt->b.empty()) tt->resize(22);
        else tt->clear();
        t0        = std::chrono::steady_clock::now();
        lastPrint = 0;
        for (View &v : views) v.n = 0;
        Codes codes = codesOf(start);
        Res r       = mid(start, codes, keyOf(start, codes), INF, INF, 0);
        flushProofs();
        stats.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (r.pn == 0) return 1;
        if (r.dn == 0) return 0;
        return -1;
    }
};
