// Test only (not part of the checker; g++ ... -DRM -DRN -DKOMI test_cert_verify.cpp, then
// ./a.out SAMPLES TABLE_DIR...): every bound of cert_verify.cpp against the full-board truth.
// Samples states of the RM x RN board; whenever a bound says the prover's color wins at KOMI,
// the full-board table must agree. Also counts how often each bound decides.
#define main cert_verify_main
#include "cert_verify.cpp"
#undef main
#include "board_truth.hpp"
#include <random>
int main(int argc, char **argv) {
    buildKeys();
    std::vector<std::string> paths(argv + 2, argv + argc);
    const long samples = atol(argv[1]);
    if (!loadTables(paths)) return 1;
    placePlain(), placeSplits(), placeContracts();
    printf("placements: %zu plain, %zu split, %zu contract\n", plains.size(), splits.size(), contracts.size());
    BoardTruth<RM, RN> truth;
    truth.solve();
    std::mt19937_64 rng(12345);
    long n = 0, nDec[3][3] = {}, bad = 0;
    while (n < samples) {
        u64 b = 0, w = 0;
        const int fill = rng() % (C + 1);
        for (int i = 0; i < C; i++) {
            if ((int)(rng() % C) >= fill) continue;
            (rng() & 1 ? b : w) |= 1ULL << i;
        }
        if (!Game::legal(b, w)) continue;
        const int player = 1 + rng() % 2;
        int ko = -1;
        const u64 kp = Game::koPoints(St{b, w, -1, player});
        if (kp && rng() % 2) {
            const int k = rng() % std::popcount(kp);
            u64 m = kp;
            for (int j = 0; j < k; j++) m &= m - 1;
            ko = std::countr_zero(m);
        }
        const St s{b, w, ko, player};
        n++;
        for (int p = 1; p <= 2; p++) {
            prover = p;
            const float target = p == 1 ? KOMI : -KOMI;
            const bool d[3] = {plainWins(s, p, target),
                               std::any_of(splits.begin(), splits.end(), [&](const Cut &k) { return cutWins(k, s, p, target, false); }),
                               std::any_of(contracts.begin(), contracts.end(), [&](const Cut &k) { return cutWins(k, s, p, target, true); })};
            const int r = truth.result(b, w, ko, player, KOMI);
            for (int t = 0; t < 3; t++)
                if (d[t]) {
                    nDec[p][t]++;
                    if (r != (p == 1 ? 1 : -1) && bad++ < 10) printf("*** bound %d says %s wins, truth %d:\n%s", t, p == 1 ? "black" : "white", r, Game::text(s).c_str());
                }
        }
    }
    printf("komi %.1f, %ld states: decided black/white: plain %ld/%ld, split %ld/%ld, contract %ld/%ld; %ld wrong\n", KOMI, n,
           nDec[1][0], nDec[2][0], nDec[1][1], nDec[2][1], nDec[1][2], nDec[2][2], bad);
    return bad ? 1 : 0;
}