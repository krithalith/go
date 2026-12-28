#pragma once
// ============================================================================
// Certificates: a proof that the PROVER wins from a start position, as a set of positions with
// ranks, written to a file after a search (forward_solve -C) and checked without it (-K).
//
// A certificate is a list of entries (key, rank), sorted by key. Its claim: the prover wins every
// position in it, within `rank` plies until the game ends or an adjudicator decides. The
// conditions, checked for every entry s (children: every legal move, the pass included):
//   rank 0:                     an adjudicator says the prover wins s;
//   rank >= 1, prover to move:  some child is settled for the prover with a rank below s's rank;
//   rank >= 1, opponent to move: every child is;
// where a child is settled with rank 0 if the move ends the game as a prover win or an
// adjudicator says the prover wins it, and with rank r if it is an entry of rank r. And the start
// position is an entry, or adjudicated for the prover. Rank-0 entries are the adjudicated
// positions the prover moves into: they are not needed for the proof, but with them the prover's
// moves can be read off the certificate alone (certificate_line.cpp needs no tables). By induction on the rank every entry is a
// forced finite win (a cycle cannot satisfy the conditions: the ranks fall along every line). No
// tree structure and no WDL values: every entry means "the prover wins here".
//
// Keys (ForwardSolve::keyOf): the canonical board in base 3 (black 1, white 2, cell = row * N +
// col; the smallest code over the board's symmetries, ties broken by the smallest image of the ko
// point), then key = ((code * (C + 1) + (ko + 1)) * 2 + (player - 1)) + 1, ko = -1 for none,
// player 1 = black. Exact and invertible (stateOfKey below). In the file always 16 bytes.
//
// File (little-endian): 56-byte header {"GOCERT1\0", u32 rows, cols, prover (1 black, 2 white),
// name length; float komi; u32 0; u64 entries, start key low, start key high}, then the name
// (the adjudicators the search used, as text), then the entries: 16-byte key, u32 rank (20 bytes).
// ============================================================================
#include "forward_solve.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>
#include <parallel/algorithm>
#include <sys/mman.h>
#include <vector>

template <int M, int N, float Komi>
struct Certificate {
    using F    = ForwardSolve<M, N, Komi>;
    using St   = typename F::St;
    using Key  = typename F::Key;
    using Fast = typename F::Fast;
    using u64  = unsigned long long;
    using u32  = uint32_t;
    static constexpr int C = M * N;
    // The adjudication: +1 black wins, -1 white wins, 0 unknown; `who` (if given) gets its name.
    using Adjudicate = std::function<int(const St &, std::string *who)>;

    struct Header {
        char magic[8] = {'G', 'O', 'C', 'E', 'R', 'T', '1', 0};
        u32 m = M, n = N, prover = 1, nameLen = 0;
        float komi = Komi;
        u32 zero = 0;
        u64 count = 0, rootLo = 0, rootHi = 0;
    };
    static_assert(sizeof(Header) == 56);
    struct __attribute__((packed)) Rec {
        u64 lo, hi;
        u32 rank;
    };
    static_assert(sizeof(Rec) == 20);

    int prover = 1;
    float komi = Komi; // as read
    Key root   = 0;
    std::string name;
    std::vector<std::pair<Key, u32>> entries; // sorted by key

    static u64 lo(Key k) { return (u64)k; }
    static u64 hi(Key k) {
        if constexpr (sizeof(Key) > 8) return (u64)(k >> 64);
        else return 0;
    }
    static Key join(u64 l, u64 h) {
        if constexpr (sizeof(Key) > 8) return (Key)l | (Key)h << 64;
        else return h ? 0 : (Key)l; // a key above 64 bits cannot belong to this board
    }
    static Key keyOf(const St &s) { return F::keyOf(s, F::codesOf(s)); }
    // The position of a key (in its canonical orientation).
    static St stateOfKey(Key key) {
        Key x = key - 1;
        St s;
        s.player = (int)(x % 2) + 1, x /= 2;
        s.ko     = (int)(x % (C + 1)) - 1, x /= C + 1;
        s.b = s.w = 0;
        for (int i = 0; i < C; i++, x /= 3) {
            const int d = (int)(x % 3);
            if (d == 1) s.b |= (typename F::Mask)1 << i;
            if (d == 2) s.w |= (typename F::Mask)1 << i;
        }
        return s;
    }
    long rankOf(Key k) const { // -1 if not an entry
        auto it = std::lower_bound(entries.begin(), entries.end(), std::make_pair(k, 0u));
        return it != entries.end() && it->first == k ? (long)it->second : -1;
    }

    bool write(const char *path) const {
        FILE *f = fopen(path, "wb");
        if (!f) { perror(path); return false; }
        Header h;
        h.prover = (u32)prover, h.nameLen = (u32)name.size(), h.count = entries.size(), h.rootLo = lo(root), h.rootHi = hi(root);
        bool ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(name.data(), 1, name.size(), f) == name.size();
        std::vector<Rec> buf;
        for (size_t i = 0; ok && i < entries.size();) {
            buf.clear();
            for (; i < entries.size() && buf.size() < (1u << 20); i++) buf.push_back({lo(entries[i].first), hi(entries[i].first), entries[i].second});
            ok = fwrite(buf.data(), sizeof(Rec), buf.size(), f) == buf.size();
        }
        if (!ok) perror(path);
        return fclose(f) == 0 && ok;
    }
    bool read(const char *path, bool anyKomi = false) {
        FILE *f = fopen(path, "rb");
        if (!f) { perror(path); return false; }
        Header h, want;
        bool ok = fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, want.magic, 8) && h.m == (u32)M && h.n == (u32)N &&
                  (anyKomi || h.komi == Komi) && (h.prover == 1 || h.prover == 2);
        if (!ok) fprintf(stderr, "%s: not a certificate for %dx%d komi %.1f\n", path, M, N, Komi);
        if (ok) {
            komi = h.komi;
            prover = (int)h.prover, root = join(h.rootLo, h.rootHi);
            name.resize(h.nameLen);
            ok = fread(name.data(), 1, h.nameLen, f) == h.nameLen;
            entries.clear(), entries.reserve(h.count);
            std::vector<Rec> buf(1u << 20);
            for (u64 i = 0; ok && i < h.count;) {
                const u64 k = std::min<u64>(h.count - i, buf.size());
                if (!(ok = fread(buf.data(), sizeof(Rec), k, f) == k)) break;
                for (u64 j = 0; j < k; j++) { const u32 rk = buf[j].rank; entries.push_back({join(buf[j].lo, buf[j].hi), rk}); }
                i += k;
            }
            ok = ok && fgetc(f) == EOF;
            if (!ok) fprintf(stderr, "%s: truncated\n", path);
        }
        fclose(f);
        for (size_t i = 1; ok && i < entries.size(); i++)
            if (!(entries[i - 1].first < entries[i].first)) ok = false, fprintf(stderr, "%s: entries not sorted by key\n", path);
        return ok;
    }

    // -------------------------------
    //           EXTRACTION
    // -------------------------------
    // From the proof records of a finished search (ForwardSolve::proofs, see forward_solve.hpp),
    // every key with its least recorded rank: a walk from the start. At a prover node one child,
    // settled with the least rank (a winning end, an adjudicated win, an entry already made, a
    // recorded position); at an opponent node every child. Every recorded position is backed by
    // settled or recorded children of lower rank, so the walk only goes down in rank: no cycles,
    // no search.
    struct Ranks { // key -> least recorded rank, sorted by key
        // The records as they are on disk (12 bytes, 20 with 128-bit keys), sorted in place: the
        // memory needed is the size of the file.
        using Rec = typename F::ProofRec;
        std::vector<Rec> v;
        // Reads a records file; false if it cannot be read.
        bool load(const char *path) {
            FILE *f = fopen(path, "rb");
            if (!f) { perror(path); return false; }
            fseek(f, 0, SEEK_END);
            const long bytes = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (bytes < 0 || bytes % sizeof(Rec)) { fprintf(stderr, "%s: not a proof records file\n", path); fclose(f); return false; }
            v.resize(bytes / sizeof(Rec));
            bool ok = true;
            for (size_t i = 0; ok && i < v.size(); i += 1 << 20) {
                const size_t n = std::min<size_t>(1 << 20, v.size() - i);
                ok = fread(&v[i], sizeof(Rec), n, f) == n;
            }
            fclose(f);
            if (!ok) { fprintf(stderr, "%s: could not be read\n", path); return false; }
            // In place (a quicksort, no second copy): the least rank of a key first, then one per key.
            auto less = [](const Rec &a, const Rec &b) { return a.key < b.key || (a.key == b.key && a.rank < b.rank); };
            if (!std::is_sorted(v.begin(), v.end(), less)) // dedup_records output is sorted already
                __gnu_parallel::sort(v.begin(), v.end(), less, __gnu_parallel::balanced_quicksort_tag());
            v.erase(std::unique(v.begin(), v.end(), [](const Rec &a, const Rec &b) { return a.key == b.key; }), v.end());
            // unique() keeps the whole buffer allocated (a key is often recorded twice): give the
            // pages past the end back to the system, without a copy.
            const uintptr_t page = 4096, end = (uintptr_t)(v.data() + v.size()), cap = (uintptr_t)(v.data() + v.capacity());
            const uintptr_t from = (end + page - 1) & ~(page - 1), to = cap & ~(page - 1);
            if (to > from) madvise((void *)from, to - from, MADV_DONTNEED);
            return true;
        }
        size_t find(Key k) const { // the index of k, or NONE
            auto it = std::lower_bound(v.begin(), v.end(), k, [](const Rec &r, Key key) { return r.key < key; });
            return it != v.end() && it->key == k ? (size_t)(it - v.begin()) : NONE;
        }
        static constexpr size_t NONE = ~(size_t)0;
        u32 get(Key k) const {
            const size_t i = find(k);
            return i != NONE ? v[i].rank : F::NORANK;
        }
        size_t size() const { return v.size(); }
    };
    struct Builder {
        const Ranks &log;
        Adjudicate adj;
        int prover;
        // The entries made: a bit per record (an entry's rank is its recorded rank), and the
        // adjudicated moves (rank 0, not walked) in a small map.
        std::vector<u64> doneBits;
        u64 nDone = 0;
        std::unordered_map<Key, u32, typename F::KeyHash> adjudicated;
        bool isDone(size_t i) const { return doneBits[i >> 6] >> (i & 63) & 1; }
        void setDone(size_t i) {
            if (!isDone(i)) doneBits[i >> 6] |= 1ULL << (i & 63), nDone++;
        }
        u64 nodes = 0;
        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        double lastPrint = 0;

        Builder(const Ranks &l, Adjudicate a, int p) : log(l), adj(std::move(a)), prover(p), doneBits((l.size() + 63) / 64) {}
        bool proverWins(int a) const { return a == (prover == 1 ? 1 : -1); }
        bool endWins(PlayResult r) const { return (r == WIN) == (prover == 1); }

        // A child as it stands: its rank (-1: not settled for the prover) and whether it is a logged
        // position still to walk (else an end, an adjudication or an entry already made).
        long peek(const St &c, PlayResult r, Key &k, bool &walk) {
            walk = false;
            if (r != OTHER) return endWins(r) ? 0 : -1;
            k              = keyOf(c);
            const size_t i = log.find(k);
            if (i != Ranks::NONE && isDone(i)) return log.v[i].rank;
            if (adjudicated.count(k)) return 0;
            if (int a = adj(c, nullptr)) return proverWins(a) ? 0 : -1;
            if (i == Ranks::NONE) return -1;
            walk = true;
            return log.v[i].rank;
        }
        // Make s (key k, logged with rank rk) an entry, and what backs it. False if the log does
        // not back it (a bug: never expected).
        bool node(const St &s, Key k, u32 rk) {
            if (++nodes % 4096 == 0) progress();
            struct K {
                St c;
                PlayResult r;
            };
            K kids[C + 2];
            int n = 0;
            Fast::moves(s, [&](int, PlayResult r, const St &c) { kids[n++] = {c, r}; return true; });
            if (s.player != prover) { // every reply, below rk
                for (int i = 0; i < n; i++) {
                    Key ck = 0;
                    bool walk;
                    const long v = peek(kids[i].c, kids[i].r, ck, walk);
                    if (v < 0 || v >= (long)rk || (walk && !node(kids[i].c, ck, (u32)v))) return fail(s, rk);
                }
            } else { // the least child
                long best = -1;
                int bi = -1;
                Key bk = 0;
                bool bwalk = false;
                for (int i = 0; i < n && best != 0; i++) {
                    Key ck = 0;
                    bool walk;
                    const long v = peek(kids[i].c, kids[i].r, ck, walk);
                    if (v >= 0 && (best < 0 || v < best)) best = v, bi = i, bk = ck, bwalk = walk;
                }
                if (best < 0 || best >= (long)rk) return fail(s, rk);
                if (bwalk) {
                    if (!node(kids[bi].c, bk, (u32)best)) return false;
                } else if (best == 0 && kids[bi].r == OTHER)
                    adjudicated.emplace(bk, 0); // the move (adjudicated), for certificate_line
            }
            setDone(log.find(k)); // k is a record, with rank rk
            return true;
        }
        bool fail(const St &s, u32 rk) {
            printf("  *** certificate: the proof records do not back this position (rank %u), %s to move:\n", rk,
                   s.player == 1 ? "black" : "white");
            printf("%s", Fast::text(s).c_str());
            return false;
        }
        void progress() {
            const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            if (t - lastPrint < 30) return;
            lastPrint = t;
            printf("    certificate: %llu entries [%.0fs]\n", (unsigned long long)(nDone + adjudicated.size()), t);
        }
    };
    // Returns false if the records do not hold the start (they must, after a proof).
    // The walk from the start; r: the start's rank (0 if adjudicated).
    bool walk(Builder &b, const Ranks &log, const St &start, Adjudicate &adj, u32 &r) {
        r = 0;
        if (int a = adj(start, nullptr)) return b.proverWins(a);
        r = log.get(root);
        if (r >= F::NORANK) printf("  *** certificate: the start is not in the proof records\n");
        return r < F::NORANK && b.node(start, root, r);
    }
    // As extract() and write(), without holding the entries in memory: from the walk's marks
    // straight to the file (the records are sorted by key; the adjudicated moves are merged in).
    bool extractTo(const Ranks &log, const St &start, int proverColour, Adjudicate adj, std::string adjName, const char *path) {
        prover = proverColour, root = keyOf(start), name = std::move(adjName);
        Builder b(log, adj, prover);
        u32 r;
        if (!walk(b, log, start, adj, r)) return false;
        std::vector<std::pair<Key, u32>> extra(b.adjudicated.begin(), b.adjudicated.end());
        std::sort(extra.begin(), extra.end());
        FILE *f = fopen(path, "wb");
        if (!f) { perror(path); return false; }
        Header h;
        h.prover = (u32)prover, h.nameLen = (u32)name.size(), h.count = b.nDone + extra.size(), h.rootLo = lo(root), h.rootHi = hi(root);
        bool ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(name.data(), 1, name.size(), f) == name.size();
        std::vector<Rec> buf;
        buf.reserve(1u << 20);
        size_t i = 0, j = 0;
        auto flush = [&] { ok = ok && fwrite(buf.data(), sizeof(Rec), buf.size(), f) == buf.size(), buf.clear(); };
        while (ok) {
            while (i < log.size() && !b.isDone(i)) i++;
            const bool fromLog = i < log.size() && (j == extra.size() || log.v[i].key < extra[j].first);
            if (!fromLog && j == extra.size()) break;
            const Key k  = fromLog ? log.v[i].key : extra[j].first;
            const u32 rk = fromLog ? log.v[i].rank : extra[j].second;
            fromLog ? i++ : j++;
            buf.push_back({lo(k), hi(k), rk});
            if (buf.size() == buf.capacity()) flush();
        }
        flush();
        if (!ok) perror(path);
        ok = fclose(f) == 0 && ok;
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - b.t0).count();
        printf("  certificate         %llu entries, start rank %u, from the records of %zu positions [%.0fs]\n", (unsigned long long)h.count, r,
               log.size(), t);
        return ok;
    }
    bool extract(const Ranks &log, const St &start, int proverColour, Adjudicate adj, std::string adjName) {
        prover = proverColour, root = keyOf(start), name = std::move(adjName);
        Builder b(log, adj, prover);
        u32 r;
        const bool ok = walk(b, log, start, adj, r);
        // The records are sorted by key, so the walked entries come out sorted; the adjudicated
        // moves are merged in.
        entries.clear();
        entries.reserve(b.nDone + b.adjudicated.size());
        for (size_t i = 0; i < log.size(); i++)
            if (b.isDone(i)) entries.emplace_back(log.v[i].key, log.v[i].rank);
        const size_t walked = entries.size();
        entries.insert(entries.end(), b.adjudicated.begin(), b.adjudicated.end());
        std::sort(entries.begin() + walked, entries.end());
        std::inplace_merge(entries.begin(), entries.begin() + walked, entries.end());
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - b.t0).count();
        printf("  certificate         %zu entries, start rank %u, from the records of %zu positions [%.0fs]\n", entries.size(), r,
               log.size(), t);
        return ok;
    }

    // -------------------------------
    //             CHECK
    // -------------------------------
    // Every entry, and the start. Uses only the move generator (FastMarkov), the keys and the
    // adjudication; the search plays no part. Returns the number of failures.
    u64 check(const Adjudicate &adj, const St &start, bool verbose = true) const {
        auto t0       = std::chrono::steady_clock::now();
        const int win = prover == 1 ? 1 : -1;
        // A child's settled rank: 0 (a winning end or adjudication), an entry's rank, or -1.
        auto val = [&](const St &c, PlayResult r) -> long {
            if (r != OTHER) return (r == WIN) == (prover == 1) ? 0 : -1;
            const long rk = rankOf(keyOf(c));
            if (rk >= 0) return rk;
            return adj(c, nullptr) == win ? 0 : -1;
        };
        std::atomic<u64> bad{0}, done{0};
        const long long n = (long long)entries.size();
#pragma omp parallel for schedule(dynamic, 1024)
        for (long long i = 0; i < n; i++) {
            const Key key  = entries[i].first;
            const long rk  = entries[i].second;
            const St s     = stateOfKey(key);
            bool ok        = keyOf(s) == key; // a canonical position
            const bool orN = s.player == prover;
            bool any       = rk == 0;
            if (rk == 0) ok = ok && adj(s, nullptr) == win; // an adjudicated position
            else if (ok)
                Fast::moves(s, [&](int, PlayResult r, const St &c) {
                    const long v    = val(c, r);
                    const bool good = v >= 0 && v < rk;
                    if (orN) any = any || good;
                    else ok = ok && good;
                    return orN ? !any : ok;
                });
            if (orN || rk == 0) ok = ok && any;
            if (!ok && bad++ < 10) {
#pragma omp critical
                {
                    printf("  *** entry %lld (rank %ld) fails: %s to move\n%s", i, rk, s.player == 1 ? "black" : "white",
                           Fast::text(s).c_str());
                }
            }
            const u64 d = ++done;
            if (verbose && d % (1u << 24) == 0)
#pragma omp critical
                printf("    checked %llu of %lld entries [%.0fs]\n", d, n, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        }
        // The start.
        const Key sk = keyOf(start);
        if (sk != root) bad++, printf("  *** the certificate is for another start position\n");
        else if (rankOf(sk) < 0 && adj(start, nullptr) != win) bad++, printf("  *** the start is neither an entry nor adjudicated\n");
        return bad;
    }
};
