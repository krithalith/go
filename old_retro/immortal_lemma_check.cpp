// The immortal-stone solver without immortal stones, against DenseRetro (the project's solver).
#include "ref_retro_dense.hpp"
#define NO_MAIN
#include "immortal_lemma.cpp"
template <int MM, int NN, float K>
void check() {
    M = MM, N = NN, C = M * N; FULL = (1u << C) - 1;
    u32 colL = 0, colR = 0;
    for (int r = 0; r < M; r++) colL |= 1u << (r * N), colR |= 1u << (r * N + N - 1);
    NOT_LEFT = FULL & ~colL, NOT_RIGHT = FULL & ~colR;
    Game g; g.boards(); g.build(); auto r = g.solve(K);
    static DenseRetro<MM, NN, K> d; d.verbose = false; d.solve();
    using St = typename DenseRetro<MM, NN, K>::St;
    u64 n = 0, bad = 0;
    for (u64 s = 0; s < g.states(); s++) {
        u32 bi = g.stBoard[s];
        St st{g.bb[bi], g.ww[bi], g.stKo[s], g.stP[s] + 1};
        PlayResult pr = d.resultOf(st);
        int t = pr == WIN ? 2 : pr == LOSS ? 0 : 1;
        n++, bad += t != r[s];
    }
    printf("%dx%d komi %.1f: %llu states compared, %llu differ\n", MM, NN, K, (unsigned long long)n, (unsigned long long)bad);
}
int main() { check<3, 3, 0.5f>(); check<3, 3, 4.5f>(); check<3, 4, 0.5f>(); check<3, 4, 2.5f>(); check<2, 5, 1.5f>(); }
