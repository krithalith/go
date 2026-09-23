#include "ref_game.hpp"
#include "ref_ungame.hpp"

// ---------------------------------------------------------------------------
// RefUnGame vs RefGame, exhaustively.
//
// Forward: BFS over the histless RefGame (NPass=3, superko DRAW) from the
// empty board, keeping the actual game objects (so Benson boards evolve
// exactly as in forward play). Records every live state, every edge
// (previous state, move) into each live state, and every game-ending move
// (previous state, move, result) grouped by final board. Illegal moves (the
// mover's own curLoss) are not edges.
//
// Backward: for every live state s, RefUnGame::unmoves(s) must equal the
// forward edge set into s. For every legal board b, terminalUnmoves(b) must
// equal the forward set of game-ending moves onto b. Exact set equality, so
// this checks completeness AND that the un-move never invents an unreachable
// predecessor.
//
// Build default (Benson on) and with -DREF_USE_BENSON=false.
// ---------------------------------------------------------------------------

static int g_pass = 0, g_fail = 0;
static void check(const char *what, bool ok) {
    printf("  CHECK %-70s [%s]\n", what, ok ? "PASS" : "FAIL");
    if (ok) g_pass++; else g_fail++;
}

template <int M, int N>
static u64 packState(const Board<M, N> &b, int2 koP, int player, int pass, int koPassed) {
    constexpr int C = M * N;
    u64 k = 0;
    for (int i = 0; i < C; i++) k |= (u64)b[i / N][i % N] << (2 * i);
    u64 ko = koP == NO_KO ? 0 : (u64)(1 + koP.m * N + koP.n);
    return k | (u64)(player - 1) << (2 * C) | (u64)pass << (2 * C + 1) | ko << (2 * C + 3) |
           (u64)koPassed << (2 * C + 8);
}
template <int M, int N>
static u64 packBoard(const Board<M, N> &b) {
    u64 k = 0;
    for (int i = 0; i < M * N; i++) k |= (u64)b[i / N][i % N] << (2 * i);
    return k;
}

template <int M, int N>
static bool legalBoard(const Board<M, N> &b) {
    constexpr int C = M * N;
    for (int i = 0; i < C; i++) {
        int col = b[i / N][i % N];
        if (!col) continue;
        std::vector<int> st{i};
        std::vector<char> seen(C, 0);
        seen[i]  = 1;
        bool lib = false;
        while (!st.empty() && !lib) {
            int c = st.back(), m = c / N, n = c % N;
            st.pop_back();
            int nb[4][2] = {{m + 1, n}, {m - 1, n}, {m, n + 1}, {m, n - 1}};
            for (auto &q : nb) {
                if (q[0] < 0 || q[0] >= M || q[1] < 0 || q[1] >= N) continue;
                int j = q[0] * N + q[1], v = b[q[0]][q[1]];
                if (v == 0) { lib = true; break; }
                if (v == col && !seen[j]) { seen[j] = 1; st.push_back(j); }
            }
        }
        if (!lib) return false;
    }
    return true;
}

template <int M, int N, float K>
static void run() {
    using G  = RefGame<M, N, K, 3, DRAW, false>;
    using UG = RefUnGame<M, N, K, USE_BENSON>;
    constexpr int C = M * N;
    auto t0 = std::chrono::steady_clock::now();

    // (prevKey, moveIdx) edges; moveIdx = C for pass. Terminal adds the result kind.
    using Edge = std::pair<u64, int>;
    using Term = std::tuple<u64, int, int>;
    std::unordered_map<u64, uint32_t> index;
    std::vector<G> games;
    std::vector<std::vector<Edge>> into;
    std::map<u64, std::vector<Term>> terms;

    auto keyOf = [](const G &g) { return packState<M, N>(g.b, g.koP, g.player, g.pass, g.koPassed); };
    games.push_back(G{});
    index[keyOf(games[0])] = 0;
    into.emplace_back();
    size_t edges = 0, termCnt = 0;
    for (size_t i = 0; i < games.size(); i++) {
        G g    = games[i];
        u64 pk = keyOf(g);
        for (int mv = 0; mv <= C; mv++) {
            G c          = g;
            PlayResult r = c.play(mv == C ? int2{-1, -1} : int2{mv / N, mv % N});
            if (r.isOther()) {
                auto [it, isNew] = index.try_emplace(keyOf(c), (uint32_t)games.size());
                if (isNew) { games.push_back(c); into.emplace_back(); }
                into[it->second].push_back({pk, mv});
                edges++;
            } else {
                // Every illegal case in play() (occupied, ko point, Benson region, suicide) returns
                // before the player switches; a game-ending move always switches.
                if (c.player == g.player) continue;
                terms[packBoard<M, N>(c.b)].push_back({pk, mv, (int)r.kind});
                termCnt++;
            }
        }
    }

    // Live states: unmoves(s) == forward edges into s.
    size_t stateBad = 0;
    for (size_t i = 0; i < games.size(); i++) {
        const G &g = games[i];
        typename UG::RawState s{g.b, g.koP, g.player, g.pass, g.koPassed};
        std::vector<Edge> got;
        for (auto &u : UG::unmoves(s))
            got.push_back({packState<M, N>(u.prev.board, u.prev.koP, u.prev.player, u.prev.pass, u.prev.koPassed),
                           u.move == UG::PASS ? C : u.move.m * N + u.move.n});
        std::vector<Edge> want = into[i];
        std::sort(got.begin(), got.end());
        std::sort(want.begin(), want.end());
        if (got != want) {
            if (stateBad++ < 3) {
                printf("  .. un-move mismatch (got %zu, want %zu) for state:\n", got.size(), want.size());
                g.printCur();
            }
        }
    }

    // Every legal board: terminalUnmoves(b) == forward game-ending moves onto b.
    size_t boardBad = 0, legalBoards = 0;
    u64 total = 1;
    for (int i = 0; i < C; i++) total *= 3;
    for (u64 code = 0; code < total; code++) {
        Board<M, N> b{};
        u64 x = code;
        for (int i = 0; i < C; i++) { b[i / N][i % N] = (u8)(x % 3); x /= 3; }
        if (!legalBoard(b)) continue;
        legalBoards++;
        std::vector<Term> got;
        for (auto &t : UG::terminalUnmoves(b))
            got.push_back({packState<M, N>(t.prev.board, t.prev.koP, t.prev.player, t.prev.pass, t.prev.koPassed),
                           t.move == UG::PASS ? C : t.move.m * N + t.move.n, (int)t.result.kind});
        auto it                = terms.find(packBoard<M, N>(b));
        std::vector<Term> want = it == terms.end() ? std::vector<Term>{} : it->second;
        std::sort(got.begin(), got.end());
        std::sort(want.begin(), want.end());
        if (got != want) {
            if (boardBad++ < 3) {
                printf("  .. terminal mismatch (got %zu, want %zu) for final board:\n", got.size(), want.size());
                G tmp{};
                tmp.b = b;
                tmp.printCur();
            }
        }
    }

    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    char what[160];
    snprintf(what, sizeof(what), "%dx%d komi %4.1f: %zu states, %zu edges -- un-moves exact (%zu bad)", M, N, K,
             games.size(), edges, stateBad);
    check(what, stateBad == 0);
    snprintf(what, sizeof(what), "%dx%d komi %4.1f: %zu legal boards, %zu terminals -- exact (%zu bad) [%.1fs]", M, N,
             K, legalBoards, termCnt, boardBad, secs);
    check(what, boardBad == 0);
}

int main() {
    printf("RefUnGame vs RefGame, USE_BENSON = %d\n", (int)USE_BENSON);
    run<1, 2, 0.5f>();
    run<1, 3, 0.5f>();
    run<1, 4, 0.5f>();
    run<1, 5, 1.5f>();
    run<2, 2, 0.5f>();
    run<2, 2, 4.5f>();
    run<2, 3, 0.5f>();
    run<2, 3, 2.5f>();
    run<2, 4, 0.5f>();
    run<3, 3, 0.5f>();
    run<3, 3, 4.5f>();
    run<3, 3, 9.5f>();
    run<3, 4, 0.5f>();
    printf("\nSUMMARY: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}