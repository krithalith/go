#pragma once
#include "core.hpp"
#include "ref_game_markov.hpp"

// ============================================================================
// Retrograde analyzer for RefGameMarkov (see ref_game_markov.hpp).
//
// Deliberately a separate copy of RefRetro rather than a shared template, so
// that optimizations specific to the Markov game (no pass counter, no koPassed,
// state = (board, koP, player)) can be added here without touching RefRetro.
//
// Fixed assumptions: superko = DRAW (the Markov fixpoint remainder) and
// fractional komi (score() never ties).
//
// State = (board, koP, player). It is stored as core.hpp's RawState/RawKey with
// pass = koPassed = 0 (those key bits are simply unused here).
//
// Phases (as in RefRetro):
//   build(): BFS over every state reachable from the seed states (default: the
//            empty board) by legal play. Moves whose play() doesn't return
//            OTHER (score after an ending pass, Benson adjudication, illegal
//            = curLoss) are terminal options and never become states. Forward
//            edges are inverted into a predecessor CSR.
//   solve(): Counter-based retrograde analysis, FIFO, so distance-to-end is
//            exact (wins fastest, losses slowest). Unresolved = DRAW.
//   lookup(): Value of any built state as a depth-0 PlayResult.
//
// Values are absolute, as everywhere else: WIN = black wins.
// ============================================================================
template <int M_, int N_, float Komi_>
struct RefRetroMarkov {
    static constexpr int M      = M_;
    static constexpr int N      = N_;
    static constexpr int CELLS  = M * N;
    static constexpr float Komi = Komi_;
    using Game                  = RefGameMarkov<M, N, Komi>;

    static_assert(Komi != (float)(int)Komi, "RefRetroMarkov assumes fractional komi (no DRAW from score())");

    // -------------------------------
    //             STATE
    // -------------------------------

    using RawState = ::RawState<M, N>;
    using Key      = RawKey<M, N>;

    static int2 moveOf(int mv) { return mv < 0 ? PASS : int2{mv / N, mv % N}; } // mv = -1 is pass

    // Occupied points, the ko point and (with USE_BENSON) points inside either Benson region
    // just return curLoss from play(); skipping them is equivalent (a losing option never
    // changes a max/min that always includes pass, which is always legal here) and saves a full play() call each.
    static bool trivialIllegal(const Game &g, int mv) {
        if (mv < 0) return false;
        int2 p = moveOf(mv);
        if (g.b[p] != 0 || p == g.koP) return true;
        if constexpr (USE_BENSON) return g.bensonBlack[p] || g.bensonWhite[p];
        return false;
    }

    // Play mv on a copy of g. Returns false for an illegal move (play() returns the mover's
    // loss without switching the player; only suicide gets this far past trivialIllegal).
    static bool tryMove(const Game &g, int mv, Game &c, PlayResult &r) {
        c = g;
        r = c.play(moveOf(mv));
        return c.player != g.player;
    }

    static int8_t sign(PlayResult r) { return r.isWin() ? 1 : r.isLoss() ? -1 : 0; }

    static bool goodFor(int mover, int8_t v) { return (mover == 1 && v == 1) || (mover == 2 && v == -1); }

    // -------------------------------
    //             TABLES
    // -------------------------------

    static constexpr int8_t UNKNOWN = 2;

    std::vector<u64> keys{};                            // state index -> packed state (index 0 = root)
    std::unordered_map<u64, u32, KeyHash> index{};      // packed state -> state index
    std::vector<u8> outCnt{};                           // non-terminal successor edges per state
    std::vector<u8> termWin{};                          // some terminal option wins for the mover
    std::vector<u64> predOff{};                         // CSR offsets into preds
    std::vector<u32> preds{};                           // predecessor state indices
    std::vector<int8_t> val{};                          // 1 = WIN, 0 = DRAW, -1 = LOSS (absolute)
    std::vector<u16> dist{};                            // plies to game end under optimal play (0 = draw)
    u64 edgeCnt = 0;
    bool verbose = true;

    static RawState rootState() { return RawState{}; }
    // Markov state from its three components (pass = koPassed = 0).
    static RawState state(const Board<M, N> &b, int2 koP, int player) { return RawState{b, koP, player, 0, 0}; }

    // -------------------------------
    //             BUILD
    // -------------------------------

    // Seeds must have pass = koPassed = 0. The first seed gets index 0 ("root" in the queries
    // below). Extra seeds let you solve positions not reachable from the empty board.
    void build(const std::vector<RawState> &seeds = {rootState()}) {
        keys.clear(); index.clear(); outCnt.clear(); termWin.clear();
        std::vector<u32> fwd{};
        std::vector<u64> fwdOff{0};

        for (auto &sd : seeds) {
            if (sd.pass != 0 || sd.koPassed != 0) { fprintf(stderr, "RefRetroMarkov: seed with pass/koPassed\n"); std::abort(); }
            u64 k = Key::pack(sd);
            if (index.try_emplace(k, (u32)keys.size()).second) keys.push_back(k);
        }

        for (size_t i = 0; i < keys.size(); i++) {
            RawState s = Key::unpack(keys[i]);
            Game g     = Game::fromRaw(s);
            u8 cnt     = 0;
            bool tw    = false;

            for (int mv = -1; mv < CELLS; mv++) {
                if (trivialIllegal(g, mv)) continue;
                Game c;
                PlayResult r;
                if (!tryMove(g, mv, c, r)) continue; // suicide
                if (r.isOther()) {
                    u64 k           = Key::pack(c.raw());
                    auto [it, isNew] = index.try_emplace(k, (u32)keys.size());
                    if (isNew) {
                        if (keys.size() >= 0xFFFFFFFFULL) { fprintf(stderr, "RefRetroMarkov: >2^32 states\n"); std::abort(); }
                        keys.push_back(k);
                    }
                    fwd.push_back(it->second);
                    cnt++;
                } else {
                    if (r.isDraw()) { fprintf(stderr, "RefRetroMarkov: unexpected DRAW from play()\n"); std::abort(); }
                    if (goodFor(s.player, sign(r))) tw = true;
                }
            }

            outCnt.push_back(cnt);
            termWin.push_back(tw);
            fwdOff.push_back(fwd.size());
            if (verbose && (i + 1) % 1000000 == 0)
                { printf("  build: %zu expanded, %zu discovered, %zu edges\n", i + 1, keys.size(), fwd.size()); fflush(stdout); }
        }

        // Invert forward edges into a predecessor CSR.
        const size_t S = keys.size();
        edgeCnt        = fwd.size();
        predOff.assign(S + 1, 0);
        for (u32 t : fwd) predOff[t + 1]++;
        for (size_t i = 0; i < S; i++) predOff[i + 1] += predOff[i];
        preds.assign(edgeCnt, 0);
        std::vector<u64> cursor(predOff.begin(), predOff.end() - 1);
        for (size_t i = 0; i < S; i++)
            for (u64 e = fwdOff[i]; e < fwdOff[i + 1]; e++) preds[cursor[fwd[e]]++] = (u32)i;

        if (verbose) { printf("  build done: %zu states, %llu edges\n", S, (unsigned long long)edgeCnt); fflush(stdout); }
    }

    // -------------------------------
    //             SOLVE
    // -------------------------------

    void solve() {
        const size_t S = keys.size();
        val.assign(S, UNKNOWN);
        dist.assign(S, 0);
        std::vector<u8> remaining(outCnt);
        std::vector<u32> queue{};
        queue.reserve(S);

        for (size_t i = 0; i < S; i++) {
            int mover = Key::player(keys[i]);
            if (termWin[i]) { // wins immediately via a terminal option
                val[i]  = mover == 1 ? 1 : -1;
                dist[i] = 1;
                queue.push_back((u32)i);
            } else if (outCnt[i] == 0) { // every option is terminal and bad for the mover
                val[i]  = mover == 1 ? -1 : 1;
                dist[i] = 1;
                queue.push_back((u32)i);
            }
        }

        for (size_t head = 0; head < queue.size(); head++) {
            u32 t    = queue[head];
            int8_t v = val[t];
            if (dist[t] == 0xFFFF) { fprintf(stderr, "RefRetroMarkov: distance overflow\n"); std::abort(); }
            for (u64 e = predOff[t]; e < predOff[t + 1]; e++) {
                u32 s = preds[e];
                if (val[s] != UNKNOWN) continue;
                // Either v wins for s's mover (s resolved now), or it's one more losing option.
                if (goodFor(Key::player(keys[s]), v) || --remaining[s] == 0) {
                    val[s]  = v;
                    dist[s] = dist[t] + 1;
                    queue.push_back(s);
                }
            }
        }

        for (auto &x : val)
            if (x == UNKNOWN) x = 0; // fixpoint remainder: nobody can force an end -> DRAW

        if (verbose) {
            auto c = counts();
            printf("  solve done: WIN %zu  DRAW %zu  LOSS %zu  | root %s (dist %d)\n", c[2], c[1], c[0],
                   name(rootValue()), rootDistance());
        }
    }

    void run() { build(); solve(); }

    // -------------------------------
    //             QUERIES
    // -------------------------------

    static PlayResult toResult(int8_t v) { return v == 1 ? WIN : (v == -1 ? LOSS : DRAW); }
    static const char *name(PlayResult r) {
        return r.isWin() ? "WIN" : r.isLoss() ? "LOSS" : r.isDraw() ? "DRAW" : "OTHER";
    }

    long findIndex(const RawState &s) const {
        auto it = index.find(Key::pack(s));
        return it == index.end() ? -1 : (long)it->second;
    }

    // Depth-0 (history-free) value, or OTHER if s was not built (not reachable from the seeds).
    PlayResult lookup(const RawState &s) const {
        long i = findIndex(s);
        return i < 0 ? OTHER : toResult(val[i]);
    }
    template <typename G>
    PlayResult lookupGame(const G &g) const { return lookup(g.raw()); }

    // Plies to game end under optimal play (winner fastest, loser slowest); 0 for draws, -1 if unknown.
    int distance(const RawState &s) const {
        long i = findIndex(s);
        return i < 0 ? -1 : (int)dist[i];
    }

    PlayResult rootValue() const { return toResult(val[0]); }
    int rootDistance() const { return dist[0]; }

    // {LOSS, DRAW, WIN} state counts.
    std::array<size_t, 3> counts() const {
        std::array<size_t, 3> c{};
        for (auto x : val) c[x + 1]++;
        return c;
    }

    // Best move from s (mv = -1 is pass) and the value it leads to: winner takes the fastest
    // win, loser the slowest loss, a drawing side any drawing move.
    struct Choice {
        int mv          = -2;
        PlayResult res  = OTHER;
        int dist        = -1;
        bool terminal   = false;
    };
    Choice bestMove(const RawState &s) const {
        Game g = Game::fromRaw(s);
        Choice best{};
        auto score = [&](PlayResult r, int d) { // higher is better for the mover
            int v = sign(r);
            if (s.player == 2) v = -v;
            return v * 100000 + (v > 0 ? -d : (v < 0 ? d : 0));
        };
        for (int mv = -1; mv < CELLS; mv++) {
            if (trivialIllegal(g, mv)) continue;
            Game c;
            PlayResult r;
            if (!tryMove(g, mv, c, r)) continue;
            Choice ch{mv, r, 0, !r.isOther()};
            if (r.isOther()) {
                RawState t = c.raw();
                ch.res     = lookup(t);
                ch.dist    = distance(t);
            }
            if (best.mv == -2 || score(ch.res, ch.dist) > score(best.res, best.dist)) best = ch;
        }
        return best;
    }

    // Print a principal variation from s; stops at game end or after maxPlies (draws loop forever).
    void printLine(RawState s, int maxPlies = 60) const {
        for (int ply = 0; ply < maxPlies; ply++) {
            Game g = Game::fromRaw(s);
            g.printCur();
            printf("value %s dist %d\n", name(lookup(s)), distance(s));
            Choice ch = bestMove(s);
            if (ch.mv == -1) printf("-> %s passes\n\n", s.player == 1 ? "B" : "W");
            else printf("-> %s plays (%d,%d)\n\n", s.player == 1 ? "B" : "W", moveOf(ch.mv).m, moveOf(ch.mv).n);
            if (ch.terminal) {
                printf("game ends: %s\n", name(ch.res));
                return;
            }
            g.play(moveOf(ch.mv));
            s = g.raw();
        }
        printf("(stopped after %d plies)\n", maxPlies);
    }

    // -------------------------------
    //         WITNESS REBUILD
    // -------------------------------

    struct WitnessStats {
        int prover            = 0;     // 1 = black, 2 = white
        bool winMode          = false; // true: witness of a forced win; false: of a non-loss (draw)
        size_t states         = 0;     // non-terminal states in the witness
        size_t proverNodes    = 0;     // ... of which the prover is to move (1 move kept each)
        size_t opponentNodes  = 0;     // ... of which the opponent is to move (all moves kept)
        size_t edges          = 0;     // transitions kept, including those into terminals
        size_t terminalStates = 0;     // unique terminal positions (board, koP, player)
        size_t terminalBoards = 0;     // unique terminal boards
        size_t scoreEnds      = 0;     // unique terminal positions ended by a pass (score())
        size_t bensonEnds     = 0;     // unique terminal positions ended by Benson adjudication
        size_t violations     = 0;     // opponent moves escaping the witness -- must be 0
    };

    // Rebuild the reachable space from the root, but at every prover node keep only ONE move
    // (the opponent keeps all legal moves). The result is a certificate for the root value:
    //   - winMode (root is a win for the prover): the kept move is a winning move with
    //     strictly smaller distance-to-end than the current state (terminal wins count as 0).
    //     Every opponent move also strictly decreases distance, so the witness is acyclic and
    //     never relies on repetition -- a plain proof tree folded into a DAG by transpositions.
    //   - draw mode (root is a draw): the kept move never loses for the prover. The witness may
    //     contain cycles; it certifies "the prover does not lose" (and is only meaningful for
    //     whichever side you pick, since both sides hold such a witness).
    // prover = 0 picks the winner automatically, and black if the root is a draw.
    //
    // Move choice at prover nodes: an immediate terminal win if there is one, otherwise the
    // fastest winning (or, in draw mode, a winning-else-drawing) move. With greedyShare, a
    // qualifying move into a state already in the witness is preferred over a new state.
    // Neither is guaranteed minimal -- finding the smallest witness is a much harder problem.
    //
    // Illegal moves (suicide: the player doesn't switch) are not terminals and are ignored; occupied, ko and
    // Benson points are skipped as in build().
    WitnessStats minimalRebuild(int prover = 0, bool greedyShare = false) const {
        WitnessStats st{};
        const size_t S = keys.size();
        if (val.size() != S) { fprintf(stderr, "minimalRebuild: call solve() first\n"); return st; }
        if (prover == 0) prover = val[0] == -1 ? 2 : 1;
        st.prover  = prover;
        st.winMode = goodFor(prover, val[0]);
        if (!st.winMode && val[0] != 0) {
            printf("  witness: root is a LOSS for %s, nothing to certify\n", prover == 1 ? "black" : "white");
            return st;
        }

        auto losesForProver = [&](int8_t v) { return goodFor(3 - prover, v); };
        // A successor state qualifies if it keeps the certificate valid from state i.
        auto qualifies = [&](u32 i, u32 j) {
            return st.winMode ? (goodFor(prover, val[j]) && dist[j] < dist[i]) : !losesForProver(val[j]);
        };

        const u64 boardMask = Key::BOARD_MASK;
        std::vector<u8> in(S, 0);
        std::vector<u32> queue{0};
        in[0] = 1;
        std::unordered_map<u64, bool> terminals{}; // packed terminal position -> ended by Benson
        std::unordered_map<u64, bool> termBoards{};

        auto addTerminal = [&](const Game &c, bool benson) {
            u64 k = Key::pack(c.raw());
            terminals.emplace(k, benson);
            termBoards.emplace(k & boardMask, true);
            st.edges++;
        };
        auto addState = [&](u32 j) {
            st.edges++;
            if (!in[j]) { in[j] = 1; queue.push_back(j); }
        };

        for (size_t head = 0; head < queue.size(); head++) {
            u32 i      = queue[head];
            RawState s = Key::unpack(keys[i]);
            Game g     = Game::fromRaw(s);

            if (s.player == prover) {
                st.proverNodes++;
                int bestMv = -2, bestJ = -1;
                bool bestShared = false, termFound = false;
                Game bestTerm{};
                for (int mv = -1; mv < CELLS && !termFound; mv++) {
                    if (trivialIllegal(g, mv)) continue;
                    Game c;
                    PlayResult r;
                    if (!tryMove(g, mv, c, r)) continue;
                    if (!r.isOther()) {
                        if (goodFor(prover, sign(r))) { termFound = true; bestTerm = c; bestMv = mv; }
                        continue;
                    }
                    long j = findIndex(c.raw());
                    if (j < 0 || !qualifies(i, (u32)j)) continue;
                    bool shared = greedyShare && in[j];
                    // Prefer shared states (greedy), then the smallest distance to end (win mode).
                    // In draw mode the first non-losing move is kept (pass is tried first); a
                    // winning move is as good as a drawing one for a non-loss certificate.
                    bool better = bestJ < 0 || (shared && !bestShared) ||
                                  (shared == bestShared && (st.winMode ? dist[j] < dist[bestJ] : false));
                    if (better) { bestJ = (int)j; bestMv = mv; bestShared = shared; }
                }
                if (termFound) addTerminal(bestTerm, bestMv >= 0);
                else if (bestJ >= 0) addState((u32)bestJ);
                else st.violations++; // should never happen: the value says a good move exists
            } else {
                st.opponentNodes++;
                for (int mv = -1; mv < CELLS; mv++) {
                    if (trivialIllegal(g, mv)) continue;
                    Game c;
                    PlayResult r;
                    if (!tryMove(g, mv, c, r)) continue; // suicide
                    if (!r.isOther()) {
                        if (goodFor(s.player, sign(r))) st.violations++; // opponent ends the game in its favour
                        addTerminal(c, mv >= 0);
                        continue;
                    }
                    long j = findIndex(c.raw());
                    if (j < 0 || !qualifies(i, (u32)j)) { st.violations++; continue; }
                    addState((u32)j);
                }
            }
        }

        st.states         = queue.size();
        st.terminalStates = terminals.size();
        st.terminalBoards = termBoards.size();
        for (auto &[k, benson] : terminals) (benson ? st.bensonEnds : st.scoreEnds)++;

        if (verbose) {
            printf("  witness (%s, %s%s): %zu states (%.3f%% of %zu) = %zu %s-to-move + %zu %s-to-move, "
                   "%zu edges\n",
                   prover == 1 ? "black" : "white", st.winMode ? "forced win" : "non-loss",
                   greedyShare ? ", greedy sharing" : "", st.states, 100.0 * st.states / S, S, st.proverNodes,
                   prover == 1 ? "B" : "W", st.opponentNodes, prover == 1 ? "W" : "B", st.edges);
            printf("    terminals: %zu unique positions (%zu by score, %zu by Benson), %zu unique boards | "
                   "violations %zu\n",
                   st.terminalStates, st.scoreEnds, st.bensonEnds, st.terminalBoards, st.violations);
            fflush(stdout);
        }
        return st;
    }
};