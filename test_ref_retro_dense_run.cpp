// Usage: g++ -std=c++20 -O3 -march=native -DRM=4 -DRN=4 -DKOMI=0.5f test_ref_retro_dense_run.cpp -o out && ./out
//        add -DREF_USE_BENSON=false to solve without Benson.
#include "ref_retro_dense.hpp"

#ifndef RM
#define RM 3
#endif
#ifndef RN
#define RN 3
#endif
#ifndef KOMI
#define KOMI 0.5f
#endif

int main() {
    printf("DenseRetro %dx%d komi %.1f (Benson %d)\n", RM, RN, KOMI, (int)USE_BENSON);
    DenseRetro<RM, RN, KOMI> d;
    d.solve();
    printf("root: %s, distance to end %d\n", d.name(d.rootValue()), d.rootDist);
}
