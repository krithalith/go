#include "ref_game_markov.hpp"
#include "ref_ungame_markov.hpp"
#include "fast_markov.hpp"
#include <chrono>

// ---------------------------------------------------------------------------
// FastMarkov vs the references (RefGameMarkov, RefUnGameMarkov).
// For every domain state (all of them on small boards, a uniform random sample
// on 4x4 and 5x5):
//   forward:  for every move (pass + every cell), legality, result and the
//             child state agree with RefGameMarkov::play();
//   backward: the set of (prev, move) agrees with RefUnGameMarkov::unmoves().
// Build default (Benson on) and with -DREF_USE_BENSON=false.
// ---------------------------------------------------------------------------

static int g_pass = 0, g_fail = 0;
static void check(const char *what, bool ok) {
    printf("  CHECK %-84s [%s]\n", what, ok ? "PASS" : "FAIL");
    if (ok) g_pass++; else g_fail++;
}

template <int M, int N, float K>
static void run(u64 samples = 0) {
    using G   = RefGameMarkov<M, N, K>;
    using UG  = RefUnGameMarkov<M, N, K>;
    using F   = FastMarkov<M, N, K>;
    using Key = RawKey<M, N>;
    constexpr int C = M * N;
    auto t0 = std::chrono::steady_clock::now();
    F::bensonTable();

    // Domain states: all (samples == 0) or a uniform random sample.
    std::vector<RawState<M, N>> dom;
    auto addBoard = [&](const Board<M, N> &b, u64 pick) {
        std::vector<RawState<M, N>> st;
        for (int p = 1; p <= 2; p++) {
            st.push_back(UG::state(b, -1, p));
            for (int k : UG::shapeKoPoints(b, p)) st.push_back(UG::state(b, k, p));
        }
        if (!samples) dom.insert(dom.end(), st.begin(), st.end());
        else if (pick % (2 + 2 * C) < st.size()) dom.push_back(st[pick % (2 + 2 * C)]);
    };
    if (!samples) {
        u64 total = 1;
        for (int i = 0; i < C; i++) total *= 3;
        for (u64 code = 0; code < total; code++) {
            Board<M, N> b{};
            u64 x = code;
            for (int i = 0; i < C; i++) { b[i / N][i % N] = (u8)(x % 3); x /= 3; }
            if (UG::legalBoard(b)) addBoard(b, 0);
        }
    } else {
        u64 s = 99;
        while (dom.size() < samples) {
            Board<M, N> b{};
            for (int i = 0; i < C; i++) b[i / N][i % N] = (u8)(mix64(s++) % 3);
            if (UG::legalBoard(b)) addBoard(b, mix64(s++));
        }
    }

    size_t fwdBad = 0, bwdBad = 0, moves = 0, unmoves = 0;
    for (auto &s : dom) {
        typename F::St fs = F::fromRaw(s);
        // Forward.
        std::vector<std::tuple<int, int, u64>> fast, ref; // (mv, result kind, child key or 0)
        F::moves(fs, [&](int mv, PlayResult r, const typename F::St &c) {
            fast.push_back({mv, (int)r.kind, r.isOther() ? Key::pack(F::toRaw(c)) : 0});
            return true;
        });
        G g = G::fromRaw(s);
        for (int mv = -1; mv < C; mv++) {
            G c          = g;
            PlayResult r = c.play(mv < 0 ? PASS : int2{mv / N, mv % N});
            if (c.player == g.player) continue; // illegal
            ref.push_back({mv, (int)r.kind, r.isOther() ? Key::pack(c.raw()) : 0});
        }
        std::sort(fast.begin(), fast.end());
        std::sort(ref.begin(), ref.end());
        moves += ref.size();
        if (fast != ref && fwdBad++ < 3) {
            printf("  .. forward mismatch (fast %zu, ref %zu) for:\n", fast.size(), ref.size());
            g.printCur();
        }
        // Backward.
        std::vector<std::pair<u64, int>> fu, ru;
        F::unmoves(fs, [&](const typename F::St &p, int mv) { fu.push_back({Key::pack(F::toRaw(p)), mv}); });
        for (auto &u : UG::unmoves(s)) ru.push_back({Key::pack(u.prev), u.move == PASS ? -1 : UG::id(u.move)});
        std::sort(fu.begin(), fu.end());
        std::sort(ru.begin(), ru.end());
        unmoves += ru.size();
        if (fu != ru && bwdBad++ < 3) {
            printf("  .. un-move mismatch (fast %zu, ref %zu) for:\n", fu.size(), ru.size());
            g.printCur();
        }
    }
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    char what[200];
    snprintf(what, sizeof(what), "%dx%d komi %4.1f: %s%zu states, %zu legal moves, %zu un-moves -- %zu / %zu bad [%.1fs]",
             M, N, K, samples ? "sample of " : "all ", dom.size(), moves, unmoves, fwdBad, bwdBad, secs);
    check(what, fwdBad == 0 && bwdBad == 0);
}

int main() {
    printf("FastMarkov vs RefGameMarkov / RefUnGameMarkov, USE_BENSON = %d\n", (int)USE_BENSON);
    run<1, 2, 0.5f>();
    run<1, 5, 1.5f>();
    run<1, 6, 0.5f>();
    run<2, 2, 0.5f>();
    run<2, 2, 4.5f>();
    run<2, 3, 0.5f>();
    run<2, 4, 0.5f>();
    run<2, 5, 0.5f>();
    run<3, 3, 0.5f>();
    run<3, 3, 4.5f>();
    run<3, 3, 9.5f>();
    run<3, 4, 0.5f>();
    run<3, 4, 4.5f>();
    run<4, 4, 0.5f>(300000);
    run<4, 4, 3.5f>(300000);
    run<4, 5, 0.5f>(200000);
    run<5, 5, 0.5f>(200000);
    run<5, 5, 7.5f>(200000);
    run<5, 5, 24.5f>(100000);
    printf("\nSUMMARY: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
