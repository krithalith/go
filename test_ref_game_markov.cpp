#include "ref_game.hpp"
#include "ref_game_markov.hpp"
#include <chrono>
#include <deque>

// ---------------------------------------------------------------------------
// RefGameMarkov tests. Self-contained: carries its own tiny retrograde solver
// instead of using RefRetro / RefRetroMarkov.
//  1. Pass semantics on small hand-made positions.
//  2. One-ply agreement: from every reachable RefGame state with pass 0, every
//     stone move gives the same result, board, koP and player in
//     RefGameMarkov (explicit ko shape == RefGame's recapture simulation).
//  3. Value equivalence with RefGame<M,N,K,3,DRAW> (histless, koPassed bit,
//     superko = DRAW via the Markov fixpoint): both games solved exhaustively,
//     compared at the root and at EVERY reachable RefGame state, mapped to the
//     Markov state it is claimed to behave like:
//           pass 0 (b, ko, p)             -> Markov (b, ko, p)
//           pass 1, koPassed              -> Markov (b, NO_KO, p)
//           pass 1 / pass 2, mover ahead  -> WIN for the mover (passing ends it)
//           pass 1 / pass 2, mover behind -> Markov (b, NO_KO, p)
//     (The Markov solve is seeded with all mapped states, so each is solved.)
// Build default (Benson on) and with -DREF_USE_BENSON=false.
// ---------------------------------------------------------------------------

static int g_pass = 0, g_fail = 0;
static void check(const char *what, bool ok) {
    printf("  CHECK %-78s [%s]\n", what, ok ? "PASS" : "FAIL");
    if (ok) g_pass++; else g_fail++;
}

enum Val : int8_t { V_LOSS = -1, V_DRAW = 0, V_WIN = 1 }; // from the mover's perspective
static const char *vs(Val v) { return v == V_WIN ? "W" : v == V_LOSS ? "L" : "D"; }

// Minimal retrograde solver over play()/raw()/fromRaw(), from any list of seed states.
template <class G>
struct Solver {
    static constexpr int M = G::M, N = G::N, C = M * N;
    using Key = RawKey<M, N>;
    std::unordered_map<u64, u32, KeyHash> index;
    std::vector<u64> keys;
    std::vector<Val> val;

    void build(const std::vector<RawState<M, N>> &seeds) {
        std::vector<std::vector<u32>> preds;
        std::vector<int> cnt;
        std::vector<char> winNow;
        auto add = [&](u64 k) {
            auto [it, isNew] = index.try_emplace(k, (u32)keys.size());
            if (isNew) { keys.push_back(k); preds.emplace_back(); cnt.push_back(0); winNow.push_back(0); }
            return it->second;
        };
        for (auto &s : seeds) add(Key::pack(s));
        for (size_t i = 0; i < keys.size(); i++) {
            G g = G::fromRaw(Key::unpack(keys[i]));
            for (int mv = 0; mv <= C; mv++) {
                G c          = g;
                PlayResult r = c.play(mv == C ? PASS : int2{mv / N, mv % N});
                if (c.player == g.player) continue; // illegal: play() returns before switching
                if (r.isOther()) {
                    preds[add(Key::pack(c.raw()))].push_back((u32)i);
                    cnt[i]++;
                } else {
                    if (r.isDraw()) { fprintf(stderr, "unexpected draw result\n"); exit(2); }
                    if ((g.player == 1) == r.isWin()) winNow[i] = 1;
                }
            }
        }
        val.assign(keys.size(), V_DRAW);
        std::deque<u32> q;
        for (u32 i = 0; i < keys.size(); i++) {
            if (winNow[i]) { val[i] = V_WIN; q.push_back(i); }
            else if (cnt[i] == 0) { val[i] = V_LOSS; q.push_back(i); }
        }
        while (!q.empty()) {
            u32 j = q.front();
            q.pop_front();
            for (u32 i : preds[j]) {
                if (val[i] != V_DRAW || winNow[i]) continue;
                if (val[j] == V_LOSS) { val[i] = V_WIN; q.push_back(i); }
                else if (--cnt[i] == 0) { val[i] = V_LOSS; q.push_back(i); }
            }
        }
        // Whatever is still V_DRAW is a genuine draw (neither side can force an end).
    }
    Val at(const RawState<M, N> &s) const { return val[index.at(Key::pack(s))]; }
};

template <int M, int N, float K>
static void equiv() {
    using RG  = RefGame<M, N, K, 3, DRAW, false>;
    using MG  = RefGameMarkov<M, N, K>;
    using Key = RawKey<M, N>;
    auto t0   = std::chrono::steady_clock::now();

    Solver<RG> rs;
    rs.build({RawState<M, N>{}});

    // One-ply agreement on stone moves, and the Markov seeds / expectations.
    size_t plyBad = 0;
    std::vector<RawState<M, N>> mseeds{RawState<M, N>{}};
    std::vector<std::pair<u32, int>> mapped; // (RefGame index, 0 = compare to Markov, 1 = expect WIN)
    for (u32 i = 0; i < rs.keys.size(); i++) {
        auto s = Key::unpack(rs.keys[i]);
        if (s.pass == 0) {
            RG r0 = RG::fromRaw(s);
            MG m0 = MG::fromRaw(s);
            for (int mv = 0; mv < M * N; mv++) {
                RG r = r0;
                MG m = m0;
                PlayResult a = r.play({mv / N, mv % N}), b = m.play({mv / N, mv % N});
                if (a != b || r.player != m.player || (a.isOther() && (r.b != m.b || r.koP != m.koP))) plyBad++;
            }
        }
        RawState<M, N> t{s.board, s.pass ? NO_KO : s.koP, s.player, 0, 0};
        if (s.pass > 0 && !s.koPassed && MG::fromRaw(t).moverAhead()) { mapped.push_back({i, 1}); continue; }
        mseeds.push_back(t);
        mapped.push_back({i, 0});
    }
    Solver<MG> ms;
    ms.build(mseeds);
    Solver<MG> mroot;
    mroot.build({RawState<M, N>{}});

    size_t bad = 0;
    for (auto [i, kind] : mapped) {
        auto s   = Key::unpack(rs.keys[i]);
        Val want = rs.val[i];
        Val got  = kind ? V_WIN : ms.at(RawState<M, N>{s.board, s.pass ? NO_KO : s.koP, s.player, 0, 0});
        if (got != want && bad++ < 3) {
            printf("  .. mismatch RefGame %s Markov %s:\n", vs(want), vs(got));
            RG::fromRaw(s).printCur();
        }
    }
    Val r0 = rs.at(RawState<M, N>{}), m0 = mroot.at(RawState<M, N>{});
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    char what[200];
    snprintf(what, sizeof(what), "%dx%d komi %4.1f: root RefGame %s / Markov %s, one-ply mismatches %zu", M, N, K,
             vs(r0), vs(m0), plyBad);
    check(what, r0 == m0 && plyBad == 0);
    snprintf(what, sizeof(what), "%dx%d komi %4.1f: %zu RefGame vs %zu Markov states (%zu from root), %zu bad [%.1fs]",
             M, N, K, rs.keys.size(), ms.keys.size(), mroot.keys.size(), bad, secs);
    check(what, bad == 0);
}

// ---------------------------------------------------------------------------
// Hand-made pass semantics.
// ---------------------------------------------------------------------------
static void unit() {
    printf("Pass semantics\n");
    {   // Empty 1x3, komi 0.5: black (to move) is behind (0 - 0.5). Pass ends, white wins.
        RefGameMarkov<1, 3, 0.5f> g{};
        check("behind player's pass with no ko ends the game (scored)", g.play(PASS) == LOSS);
    }
    {   // 1x5 with a black stone on (0,1): black ahead (5 - 0.5) but not Benson-alive (the
        // 3-point region isn't vital), so no adjudication. Black's pass hands over; white's ends.
        RefGameMarkov<1, 5, 0.5f> g{};
        g.b[0][1] = 1;
        g.player  = 1;
        auto r    = g.play(PASS);
        check("ahead player's pass with no ko hands over the move", r.isOther() && g.player == 2);
        check("  ... then the (behind) opponent's pass ends it, ahead side wins", g.play(PASS) == WIN);
    }
    {   // 2x4: black captures one stone and the capturing stone is alone in atari -> ko.
        Board<2, 4> b{};
        //  . B W .
        //  B W . W
        b[0][1] = 1; b[0][2] = 2; b[1][0] = 1; b[1][1] = 2; b[1][3] = 2;
        RefGame<2, 4, 0.5f, 3, DRAW, false> r{};
        r.b = b;
        RefGameMarkov<2, 4, 0.5f> m{};
        m.b = b;
        // Black (1,2) captures W(1,1); B(1,2) is then alone with (1,1) as its only liberty.
        r.play({1, 2});
        m.play({1, 2});
        check("ko shape: koP equals RefGame's recapture-simulation koP", r.koP == m.koP);
        bool koSet = m.koP != NO_KO;
        auto rr    = m.play(PASS); // white passes under ko: clears ko, black to move, no end
        check("pass under ko clears the ko and continues", koSet && rr.isOther() && m.koP == NO_KO && m.player == 1);
    }
    // Exhaustive ko agreement is checked in equiv() (every stone move from every pass-0 state).
}

int main() {
    printf("RefGameMarkov, USE_BENSON = %d\n", (int)USE_BENSON);
    unit();
    printf("\nEquivalence with RefGame (NPass 3, superko DRAW)\n");
    equiv<1, 2, 0.5f>();
    equiv<1, 3, 0.5f>();
    equiv<1, 3, 1.5f>();
    equiv<1, 4, 0.5f>();
    equiv<1, 4, 2.5f>();
    equiv<1, 5, 0.5f>();
    equiv<1, 5, 1.5f>();
    equiv<1, 5, 3.5f>();
    equiv<1, 6, 0.5f>();
    equiv<1, 6, 2.5f>();
    equiv<1, 7, 0.5f>();
    equiv<1, 7, 1.5f>();
    equiv<2, 2, 0.5f>();
    equiv<2, 2, 1.5f>();
    equiv<2, 3, 0.5f>();
    equiv<2, 3, 1.5f>();
    equiv<2, 3, 2.5f>();
    equiv<2, 3, 3.5f>();
    equiv<2, 4, 0.5f>();
    equiv<2, 4, 1.5f>();
    equiv<2, 4, 2.5f>();
    equiv<2, 4, 7.5f>();
    equiv<3, 3, 0.5f>();
    equiv<3, 3, 2.5f>();
    equiv<3, 3, 8.5f>();
    equiv<3, 3, 9.5f>();
    equiv<3, 4, 0.5f>();
    equiv<3, 4, 2.5f>();
    equiv<3, 4, 4.5f>();
    printf("\nSUMMARY: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}