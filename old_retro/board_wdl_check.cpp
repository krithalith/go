// A full-board table dump (board_values -d) against a WDL dump of the same board at one komi
// (test_ref_retro_dense_run -d), state by state, both players to move:
//     WDL: black wins s       <=>  the table: black's level of s exceeds the komi
//     WDL: white wins s       <=>  the table: black wins the swapped state at -komi
// (the swapped state: colours and player to move exchanged; Section 1.4 of proofs.md).
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=5 -DRN=5 -DKOMI=2.5f board_wdl_check.cpp -o bwc
//   ./bwc TABLE WDL [-k K]          (-k K: only every K-th black mask, a sample)
// Memory: both indexes and 2 bits per state from each dump (5x5: about 90 GB), not the full tables.
#include "ref_retro_dense.hpp"
#include "wall_table.hpp"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#ifndef KOMI
#define KOMI 0.5f
#endif
using T   = BoardTable<RM, RN>;
using D   = DenseRetro<RM, RN, KOMI>;
using u64 = unsigned long long;
constexpr int C = RM * RN;

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc < 3) { fprintf(stderr, "usage: %s TABLE WDL [-k K]\n", argv[0]); return 2; }
    const char *tablePath = argv[1], *wdlPath = argv[2];
    long long stride = 1;
    for (int i = 3; i < argc; i++)
        if (!strcmp(argv[i], "-k") && i + 1 < argc) stride = atoll(argv[++i]);
    auto t0   = std::chrono::steady_clock::now();
    auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    // Threshold indexes: thresholds are j - C + 0.5, j = 0 .. 2C - 1.
    const int JA = (int)std::lround(KOMI + C - 0.5f), JB = 2 * C - 1 - JA; // komi, -komi
    if (JA < 0 || JA >= 2 * C || std::fabs(KOMI - (JA - C + 0.5f)) > 1e-4f) { fprintf(stderr, "komi %.1f: not a threshold of a %dx%d table\n", KOMI, RM, RN); return 2; }

    // The table: its index, then from the dump only two bits per state: level > JA, level > JB.
    static T t;
    t.verbose = false;
    t.buildIndex();
    std::vector<u64> sA(t.nStates / 64 + 1, 0), sB(t.nStates / 64 + 1, 0);
    {
        FILE *f = fopen(tablePath, "rb");
        if (!f) { perror(tablePath); return 1; }
        T::DenseHeader h;
        bool ok = fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, "WALLDNS1", 8) && h.m == (unsigned)RM && h.n == (unsigned)RN &&
                  h.bits == (unsigned)T::BITS && h.nt == (unsigned)(2 * C) && h.nStates == t.nStates && h.tag == T::CONTRACT_TAG;
        std::vector<float> th(ok ? h.nt : 0);
        ok = ok && fread(th.data(), sizeof(float), th.size(), f) == th.size();
        std::vector<u64> buf(1u << 22);
        const u64 words = t.nStates / T::PER + 1;
        for (u64 w0 = 0; ok && w0 < words; w0 += buf.size()) {
            const u64 k = std::min<u64>(words - w0, buf.size());
            if (!(ok = fread(buf.data(), 8, k, f) == k)) break;
            for (u64 j = 0; j < k; j++)
                for (int q = 0; q < T::PER; q++) {
                    const u64 i = (w0 + j) * T::PER + q;
                    if (i >= t.nStates) break;
                    const int v = (int)(buf[j] >> (T::BITS * q) & T::VMASK);
                    if (v > JA) sA[i >> 6] |= 1ULL << (i & 63);
                    if (v > JB) sB[i >> 6] |= 1ULL << (i & 63);
                }
        }
        ok = ok && fgetc(f) == EOF;
        fclose(f);
        if (!ok) { fprintf(stderr, "%s: not a dense %dx%d board table dump (board_values -d), or truncated\n", tablePath, RM, RN); return 1; }
    }
    printf("%dx%d komi %.1f: table %s, %llu white-to-move states [%.0fs]\n", RM, RN, KOMI, tablePath, (u64)t.nStates, secs());
    D d;
    d.verbose = false;
    if (!d.loadWDL2(wdlPath)) return 1;
    printf("  WDL %s loaded [%.0fs]\n", wdlPath, secs());

    auto bit = [](const std::vector<u64> &s, u64 i) { return (s[i >> 6] >> (i & 63) & 1) != 0; };
    // Black to move on (b, w), ban ko: does black win at the komi (A) and at -komi (B)? One ply
    // over the white-to-move states, as WallTable::evalB.
    auto blackWins = [&](u64 b, u64 w, int ko, bool &a, bool &bb) {
        const u64 ip = t.index((uint32_t)b, (uint32_t)w, -1); // black passes
        a = bit(sA, ip), bb = bit(sB, ip);
        if (ko < 0) { // the pass ends the game if black is behind
            const int m = T::margin(b, w);
            a = a && m > KOMI, bb = bb && m > -KOMI;
        }
        T::stoneMoves(b, w, ko, [&](u64 b2, u64 w2, int ko2) {
            const u64 i = t.index((uint32_t)b2, (uint32_t)w2, ko2);
            a = a || bit(sA, i), bb = bb || bit(sB, i);
            return !(a && bb);
        });
    };
    std::atomic<u64> n{0}, bad{0};
    const long long nb = 1LL << T::RC;
#pragma omp parallel for schedule(dynamic, 64)
    for (long long bl = 0; bl < nb; bl++) {
        if (bl % stride) continue;
        u64 cnt = 0, wrong = 0;
        t.walkMask((uint32_t)bl, [&](uint32_t b, uint32_t w, u64, T::Sym st) {
            auto one = [&](int ko) {
                const u64 i = t.index(b, w, ko);
                const bool a = bit(sA, i), bb = bit(sB, i); // white to move on (b, w): black wins at komi / at -komi
                bool sa, sb;                                // black to move on the swap (w, b)
                blackWins(w, b, ko, sa, sb);
                // White to move on (b, w): black wins iff a; white wins iff black wins the swap at -komi.
                const PlayResult want = a ? WIN : sb ? LOSS : DRAW, got = d.resultOf2(D::St{b, w, ko, 2});
                // Black to move on (w, b): black wins iff sa; white wins iff black wins (b, w) at -komi.
                const PlayResult want2 = sa ? WIN : bb ? LOSS : DRAW, got2 = d.resultOf2(D::St{w, b, ko, 1});
                cnt += 2;
                if (got != want || got2 != want2 || (a && sb) || (sa && bb)) {
                    if (bad.load() + wrong < 10)
#pragma omp critical
                        printf("  *** b %x w %x ko %d: white to move: table %d, WDL %d; swap, black to move: table %d, WDL %d\n", b, w, ko,
                               (int)want, (int)got, (int)want2, (int)got2);
                    wrong++;
                }
            };
            one(-1);
            for (uint32_t km = T::koPointsWhite(b, w, st); km; km &= km - 1) one(__builtin_ctz(km));
        });
        n += cnt, bad += wrong;
    }
    printf("  %llu results compared%s, %llu differ %s [%.0fs]\n", n.load(), stride > 1 ? " (a sample)" : "", bad.load(),
           bad ? "*** MISMATCH ***" : "(OK)", secs());
    return bad ? 1 : 0;
}
