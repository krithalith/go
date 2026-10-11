#include "ref_game_markov.hpp"
#include <chrono>
#include <deque>

// ---------------------------------------------------------------------------
// RefGameMarkov tests. Self-contained: carries its own tiny retrograde solver
// instead of using RefRetroMarkov.
//  1. Pass semantics and the ko shape on small hand-made positions.
//  2. The ko rule against its definition: from every state reachable from the
//     empty board, every stone move sets koP = c exactly when replaying the
//     captured point c at once (ko ban lifted) would restore the previous
//     board.
//  3. Regression: the value of the empty board and the number of states
//     reachable from it, for small boards and several komi. (The values were
//     first established by comparing with the original pass-counting game,
//     NPass 3 with superko = DRAW, state by state; they are the same with and
//     without Benson. The state counts differ: Benson ends some games earlier.)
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
static void expect(Val rootWant, size_t statesBenson, size_t statesPlain) {
    using G   = RefGameMarkov<M, N, K>;
    using Key = RawKey<M, N>;
    auto t0   = std::chrono::steady_clock::now();
    Solver<G> sv;
    sv.build({RawState<M, N>{}});

    // The ko rule against its definition (immediate recapture restores the previous board).
    size_t koBad = 0, kos = 0;
    for (u64 k : sv.keys) {
        G g = G::fromRaw(Key::unpack(k));
        for (int mv = 0; mv < M * N; mv++) {
            G c = g;
            if (!c.play({mv / N, mv % N}).isOther() || c.player == g.player) continue;
            int2 want = NO_KO;
            for (auto np : G::neighbors({mv / N, mv % N})) {
                if (c.b[np] != 0) continue;
                G r   = c;
                r.koP = NO_KO;
                if (r.play(np).isOther() && r.player != c.player && r.b == g.b) want = np;
            }
            kos += c.koP != NO_KO;
            if (c.koP != want && koBad++ < 3) {
                printf("  .. ko mismatch after a move on (%d,%d) from:\n", mv / N, mv % N);
                g.printCur();
            }
        }
    }
    Val root      = sv.at(RawState<M, N>{});
    size_t states = USE_BENSON ? statesBenson : statesPlain;
    double secs   = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    char what[200];
    snprintf(what, sizeof(what), "%dx%d komi %4.1f: root %s (want %s), %zu states (want %zu), ko %zu set / %zu bad [%.1fs]",
             M, N, K, vs(root), vs(rootWant), sv.keys.size(), states, kos, koBad, secs);
    check(what, root == rootWant && sv.keys.size() == states && koBad == 0);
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
        RefGameMarkov<2, 4, 0.5f> m{};
        m.b = b;
        // Black (1,2) captures W(1,1); B(1,2) is then alone with (1,1) as its only liberty.
        m.play({1, 2});
        check("ko shape: capturing one stone with a lone stone in atari sets koP there", m.koP == (int2{1, 1}));
        bool koSet = m.koP != NO_KO;
        auto rr    = m.play(PASS); // white passes under ko: clears ko, black to move, no end
        check("pass under ko clears the ko and continues", koSet && rr.isOther() && m.koP == NO_KO && m.player == 1);
    }
    // Exhaustive ko check: expect() (every stone move from every reachable state).
}

int main() {
    printf("RefGameMarkov, USE_BENSON = %d\n", (int)USE_BENSON);
    unit();
    printf("\nReachable states, values and the ko rule\n");
    expect<1, 2, 0.5f>(V_DRAW, 13, 13);
    expect<1, 3, 0.5f>(V_WIN, 13, 15);
    expect<1, 3, 1.5f>(V_WIN, 13, 15);
    expect<1, 4, 0.5f>(V_WIN, 61, 63);
    expect<1, 4, 2.5f>(V_WIN, 61, 63);
    expect<1, 5, 0.5f>(V_DRAW, 193, 197);
    expect<1, 5, 1.5f>(V_DRAW, 194, 198);
    expect<1, 5, 3.5f>(V_DRAW, 194, 198);
    expect<1, 6, 0.5f>(V_DRAW, 597, 603);
    expect<1, 6, 2.5f>(V_DRAW, 601, 607);
    expect<1, 7, 0.5f>(V_DRAW, 1775, 1785);
    expect<1, 7, 1.5f>(V_DRAW, 1778, 1788);
    expect<2, 2, 0.5f>(V_DRAW, 81, 85);
    expect<2, 2, 1.5f>(V_DRAW, 81, 85);
    expect<2, 3, 0.5f>(V_DRAW, 701, 795);
    expect<2, 3, 1.5f>(V_DRAW, 717, 811);
    expect<2, 3, 2.5f>(V_DRAW, 731, 825);
    expect<2, 3, 3.5f>(V_DRAW, 733, 827);
    expect<2, 4, 0.5f>(V_WIN, 6845, 7319);
    expect<2, 4, 1.5f>(V_WIN, 6917, 7391);
    expect<2, 4, 2.5f>(V_WIN, 7041, 7515);
    expect<2, 4, 7.5f>(V_WIN, 7121, 7595);
    expect<3, 3, 0.5f>(V_WIN, 20373, 22647);
    expect<3, 3, 2.5f>(V_WIN, 21090, 23366);
    expect<3, 3, 8.5f>(V_WIN, 21483, 23759);
    expect<3, 3, 9.5f>(V_LOSS, 1, 24380);
    expect<3, 4, 0.5f>(V_WIN, 584173, 612893);
    expect<3, 4, 2.5f>(V_WIN, 596231, 624361);
    expect<3, 4, 4.5f>(V_DRAW, 606725, 633341);
    printf("\nSUMMARY: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}