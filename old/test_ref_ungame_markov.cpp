#include "ref_game_markov.hpp"
#include "ref_ungame_markov.hpp"
#include <chrono>

// ---------------------------------------------------------------------------
// RefUnGameMarkov vs RefGameMarkov, exhaustively over the WHOLE domain (every
// legal board x player x {NO_KO, shape ko points}), not just what is reachable
// from the empty board:
//   - closure: every forward edge from a domain state lands in the domain;
//   - exactness: for every domain state s, unmoves(s) == the set of forward
//     edges (prev, move) into s.
// Build default (Benson on) and with -DREF_USE_BENSON=false.
// ---------------------------------------------------------------------------

static int g_pass = 0, g_fail = 0;
static void check(const char *what, bool ok) {
    printf("  CHECK %-84s [%s]\n", what, ok ? "PASS" : "FAIL");
    if (ok) g_pass++; else g_fail++;
}

template <int M, int N, float K>
static void run() {
    using G   = RefGameMarkov<M, N, K>;
    using UG  = RefUnGameMarkov<M, N, K>;
    using Key = RawKey<M, N>;
    constexpr int C = M * N;
    auto t0 = std::chrono::steady_clock::now();

    // Domain.
    std::vector<u64> dom;
    std::unordered_map<u64, u32, KeyHash> index;
    u64 total = 1;
    for (int i = 0; i < C; i++) total *= 3;
    for (u64 code = 0; code < total; code++) {
        Board<M, N> b{};
        u64 x = code;
        for (int i = 0; i < C; i++) { b[i / N][i % N] = (u8)(x % 3); x /= 3; }
        if (!UG::legalBoard(b)) continue;
        for (int p = 1; p <= 2; p++) {
            dom.push_back(Key::pack(UG::state(b, -1, p)));
            for (int k : UG::shapeKoPoints(b, p)) dom.push_back(Key::pack(UG::state(b, k, p)));
        }
    }
    for (u32 i = 0; i < dom.size(); i++) index[dom[i]] = i;

    // Forward edges into each state; moveIdx = C for pass.
    using Edge = std::pair<u64, int>;
    std::vector<std::vector<Edge>> into(dom.size());
    size_t edges = 0, escapes = 0;
    for (u32 i = 0; i < dom.size(); i++) {
        G g = G::fromRaw(Key::unpack(dom[i]));
        for (int mv = 0; mv <= C; mv++) {
            G c          = g;
            PlayResult r = c.play(mv == C ? PASS : int2{mv / N, mv % N});
            if (!r.isOther()) continue; // illegal or game over
            auto it = index.find(Key::pack(c.raw()));
            if (it == index.end()) { escapes++; continue; }
            into[it->second].push_back({dom[i], mv});
            edges++;
        }
    }

    size_t bad = 0, got = 0;
    for (u32 i = 0; i < dom.size(); i++) {
        std::vector<Edge> g;
        for (auto &u : UG::unmoves(Key::unpack(dom[i])))
            g.push_back({Key::pack(u.prev), u.move == PASS ? C : UG::id(u.move)});
        got += g.size();
        auto &w = into[i];
        std::sort(g.begin(), g.end());
        std::sort(w.begin(), w.end());
        if (g != w && bad++ < 3) {
            printf("  .. mismatch (got %zu, want %zu) for:\n", g.size(), w.size());
            G::fromRaw(Key::unpack(dom[i])).printCur();
        }
    }
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    char what[200];
    snprintf(what, sizeof(what), "%dx%d komi %4.1f: %zu domain states, %zu edges, closed (%zu escapes)", M, N, K,
             dom.size(), edges, escapes);
    check(what, escapes == 0);
    snprintf(what, sizeof(what), "%dx%d komi %4.1f: un-moves exact (%zu generated, %zu bad) [%.1fs]", M, N, K, got,
             bad, secs);
    check(what, bad == 0);
}

int main() {
    printf("RefUnGameMarkov vs RefGameMarkov, USE_BENSON = %d\n", (int)USE_BENSON);
    run<1, 2, 0.5f>();
    run<1, 3, 0.5f>();
    run<1, 4, 0.5f>();
    run<1, 5, 1.5f>();
    run<1, 6, 0.5f>();
    run<2, 2, 0.5f>();
    run<2, 2, 4.5f>();
    run<2, 3, 0.5f>();
    run<2, 3, 2.5f>();
    run<2, 4, 0.5f>();
    run<2, 5, 0.5f>();
    run<3, 3, 0.5f>();
    run<3, 3, 4.5f>();
    run<3, 3, 9.5f>();
    run<3, 4, 0.5f>();
    run<3, 4, 4.5f>();
    printf("\nSUMMARY: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
