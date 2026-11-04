// Contract-cut validator on a DenseRetro dump: every state of the board, every verdict the given
// contract cuts would give, against the exact result.
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=5 -DRN=5 -DKOMI=0.5f contract_validate.cpp -o cvalid
//   ./cvalid -r /data/go/auto -c r3 -c r4      (or -V: solve the board here, small boards)
//   -c rK   the cut across the rows, K rows in tier 0 (on a square board with the transposed cut)
//   -c cK   the cut across the columns (non-square boards), K columns in tier 0
//   -e K    print up to K wrong verdicts (default 5)
//   -f N    check only one board in N (default 1 = all)
// The cut's tables are solved here, in memory (contract tables with white as ko master).
// Build with the dump's komi. A wrong verdict is a contract cut saying "black wins" (or "white
// wins") where the exact result is anything else.
#include "ref_retro_dense.hpp"
#include "contract_bound.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#ifndef RM
#define RM 4
#endif
#ifndef RN
#define RN 4
#endif
#ifndef KOMI
#define KOMI 0.5f
#endif
using D  = DenseRetro<RM, RN, KOMI>;
using St = D::St;

struct Cut {
    std::string name;
    std::function<int(const St &)> decide;
    std::atomic<unsigned long long> asked{0}, decided{0}, wrong{0};
};
template <bool COLS, int... k>
static bool addCut(int ra, std::vector<std::unique_ptr<Cut>> &cuts, std::integer_sequence<int, k...>) {
    constexpr int Dp = COLS ? RN : RM, W = COLS ? RM : RN;
    bool found = false;
    auto one   = [&]<int RA>() {
        if (RA != ra) return;
        if constexpr (RA * W <= 30 && (Dp - RA) * W <= 30 && W >= 3) {
            found    = true;
            auto *cb = new ContractBound<RM, RN, RA, KOMI, COLS>;
            auto t0  = std::chrono::steady_clock::now();
            cb->solve();
            auto c  = std::make_unique<Cut>();
            c->name = "contract " + cb->name();
            c->decide = [cb](const St &s) {
                typename ContractBound<RM, RN, RA, KOMI, COLS>::St x{s.b, s.w, s.ko, s.player};
                return cb->decide(x);
            };
            printf("  %s: tables solved [%.1fs]\n", c->name.c_str(), std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
            cuts.push_back(std::move(c));
        }
    };
    (one.template operator()<k + 1>(), ...);
    if (!found) fprintf(stderr, "-c: no such cut (depth %d) for this board\n", ra);
    return found;
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    std::string path;
    bool solveHere = false;
    int maxEx      = 5;
    unsigned long long every = 1;
    std::vector<std::pair<char, int>> spec;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-r") && i + 1 < argc) {
            std::string s = argv[++i], name = D::autoDumpName();
            if (s == "auto") s = name;
            else if (s.size() >= 5 && s.compare(s.size() - 5, 5, "/auto") == 0) s = s.substr(0, s.size() - 4) + name;
            else if (!s.empty() && s.back() == '/') s += name;
            path = s;
        } else if (!strcmp(argv[i], "-V")) solveHere = true;
        else if (!strcmp(argv[i], "-e") && i + 1 < argc) maxEx = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-f") && i + 1 < argc) every = std::max(1ULL, strtoull(argv[++i], nullptr, 10));
        else if (!strcmp(argv[i], "-c") && i + 1 < argc) {
            char c = argv[++i][0];
            if ((c != 'r' && c != 'c') || (c == 'c' && RM == RN)) { fprintf(stderr, "-c: rK, or cK on a non-square board\n"); return 2; }
            spec.push_back({c, atoi(argv[i] + 1)});
        } else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    if ((path.empty() && !solveHere) || spec.empty()) { fprintf(stderr, "need -r FILE or -V, and at least one -c\n"); return 2; }
    printf("Contract-cut validation %dx%d komi %.1f\n", RM, RN, KOMI);
    std::vector<std::unique_ptr<Cut>> cuts;
    for (auto [c, k] : spec) {
        bool ok = c == 'r' ? addCut<false>(k, cuts, std::make_integer_sequence<int, RM - 1>{})
                           : addCut<true>(k, cuts, std::make_integer_sequence<int, RN - 1>{});
        if (!ok) return 1;
    }
    static D d;
    d.verbose = false;
    auto t0   = std::chrono::steady_clock::now();
    if (solveHere) d.solve();
    else if (!d.loadValues(path.c_str())) return 1;
    printf("  %llu states [%.0fs]\n", (unsigned long long)d.nStates,
           std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());

    std::mutex lock;
    int shown = 0;
    const long long nm = (long long)d.canonBlack.size();
#pragma omp parallel for schedule(dynamic, 64)
    for (long long mi = 0; mi < nm; mi++)
        d.walkMask((size_t)mi, [&](D::Mask b, D::Mask w, unsigned long long bi, const unsigned long long *koIdx, int nk) {
            if (every > 1 && mix64(bi) % every) return;
            auto one = [&](int player, int ko, unsigned long long idx) {
                const int c     = d.get(idx);
                const int truth = D::pending(c) ? 0 : ((player == 1) == D::isWin(c) ? 1 : -1); // +1 black wins
                const St s{b, w, ko, player};
                for (auto &cut : cuts) {
                    cut->asked++;
                    const int a = cut->decide(s);
                    if (!a) continue;
                    cut->decided++;
                    if (a == truth) continue;
                    cut->wrong++;
                    std::lock_guard<std::mutex> g(lock);
                    if (shown++ >= maxEx) continue;
                    printf("  *** %s says %s, the solution %s, %s to move%s:\n", cut->name.c_str(), a > 0 ? "black wins" : "white wins",
                           truth > 0 ? "black wins" : truth < 0 ? "white wins" : "draw", player == 1 ? "black" : "white",
                           ko >= 0 ? " (ko point *)" : "");
                    for (int r = 0; r < RM; r++) {
                        printf("     ");
                        for (int q = 0; q < RN; q++) {
                            int p = r * RN + q;
                            printf(" %c", (b >> p & 1) ? 'X' : (w >> p & 1) ? 'O' : p == ko ? '*' : '.');
                        }
                        printf("\n");
                    }
                }
            };
            one(1, -1, 2 * bi);
            one(2, -1, 2 * bi + 1);
            if (nk) {
                int pl[2 * D::C], cell[2 * D::C];
                d.koList(b, w, d.stabOf(b, w), pl, cell, nk);
                for (int j = 0; j < nk; j++) one(pl[j], cell[j], koIdx[j]);
            }
        });
    bool bad = false;
    for (auto &cut : cuts) {
        printf("  %s: %llu states, %llu decided, %llu wrong %s\n", cut->name.c_str(), cut->asked.load(), cut->decided.load(), cut->wrong.load(),
               cut->wrong ? "*** ERROR ***" : "(OK)");
        bad |= cut->wrong > 0;
    }
    return bad ? 1 : 0;
}
