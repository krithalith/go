#pragma once
#include "ref_retro_dense.hpp"

// ============================================================================
// DenseDraws: tools for looking at the DRAW states of a solved DenseRetro
// (usually loaded from a dump). Nothing here changes the values.
//
// A state is a draw iff the player to move has no winning move but has a
// drawing one; both sides keep it a draw by playing drawing moves, and
// following drawing moves must eventually repeat a position. So a "draw line"
// is a stem followed by a cycle, and the cycle is the drawing mechanism.
//
//   findLasso(s)     breadth-first search over drawing moves from s (actual,
//                    not symmetry-reduced, positions: the cycle returns to
//                    the identical board, ko point and player -- a genuine
//                    superko repetition). Returns the first stem + cycle found,
//                    which has a shortest (stem + cycle) length.
//   drawOpenings()   drawn positions within `plies` of the empty board.
//   census()         draw states by stone count / ko / mover ahead or behind.
//   sampleCycles()   random draw states -> cycle statistics (length, passes,
//                    captures, how many points ever change: local vs global).
// ============================================================================
template <class D>
struct DenseDraws {
    using St   = typename D::St;
    using Fast = typename D::Fast;
    using Mask = typename D::Mask;
    static constexpr int M = D::M, N = D::N, C = D::C;
    D &d;

    explicit DenseDraws(D &dd) : d(dd) {}

    // -------------------------------
    //            BASICS
    // -------------------------------

    // Value from the MOVER's point of view: +1 win, 0 draw, -1 loss.
    int moverValue(const St &s) const {
        int c = d.get(d.indexOfSt(s));
        return D::pending(c) ? 0 : D::isWin(c) ? 1 : -1;
    }
    static u64 key(const St &s) {
        return (u64)s.b | (u64)s.w << C | (u64)(s.ko + 1) << (2 * C) | (u64)(s.player - 1) << (2 * C + 6);
    }
    static_assert(2 * C + 7 <= 64, "DenseDraws: key needs 2C+7 bits");

    struct Option {
        int mv;       // -1 pass
        int outcome;  // for the mover: +1 / 0 / -1
        bool ends;    // the move ends the game
        St child;
    };
    std::vector<Option> options(const St &s) const {
        std::vector<Option> out;
        Fast::moves(s, [&](int mv, PlayResult r, const St &c) {
            if (!r.isOther()) out.push_back({mv, (r.isWin() == (s.player == 1)) ? 1 : -1, true, c});
            else out.push_back({mv, -moverValue(c), false, c});
            return true;
        });
        return out;
    }
    static std::string moveName(int mv) {
        if (mv < 0) return "pass";
        char b[16];
        snprintf(b, sizeof b, "%d,%d", mv / N, mv % N);
        return b;
    }

    // -------------------------------
    //             LASSO
    // -------------------------------

    struct Step {
        St s;       // position before the move
        int mv;     // move played from s (-1 = pass)
        int w, dr, l; // the mover's options at s: winning / drawing / losing
    };
    struct Lasso {
        bool found = false;
        std::vector<Step> stem, cycle; // cycle[0].s is where the cycle starts and ends
        size_t nodes = 0;
    };
    Lasso findLasso(const St &start, size_t maxNodes = 2000000, int maxDepth = 200) const {
        struct Node {
            St s;
            u32 parent;
            int mv, depth;
        };
        Lasso res;
        if (moverValue(start) != 0) return res;
        std::vector<Node> nodes{{start, ~0u, -2, 0}};
        std::unordered_map<u64, u32> seen{{key(start), 0}};
        auto isAncestor = [&](u32 v, u32 u) { // v on the path root..u?
            for (u32 x = u; x != ~0u; x = nodes[x].parent)
                if (x == v) return true;
            return false;
        };
        auto path = [&](u32 u) { // node indices root..u
            std::vector<u32> p;
            for (u32 x = u; x != ~0u; x = nodes[x].parent) p.push_back(x);
            std::reverse(p.begin(), p.end());
            return p;
        };
        for (size_t h = 0; h < nodes.size() && nodes.size() < maxNodes; h++) {
            if (nodes[h].depth >= maxDepth) break;
            St s = nodes[h].s;
            for (auto &o : options(s)) {
                if (o.ends || o.outcome != 0) continue; // drawing moves only
                u64 k = key(o.child);
                auto it = seen.find(k);
                if (it != seen.end()) {
                    u32 v = it->second;
                    if (!isAncestor(v, (u32)h)) continue; // a transposition, not a cycle
                    // Stem: root..v; cycle: v..h, then the move h -> v.
                    auto p = path((u32)h);
                    auto fill = [&](Step &st, u32 idx, int mv) {
                        st.s  = nodes[idx].s;
                        st.mv = mv;
                        st.w = st.dr = st.l = 0;
                        for (auto &q : options(st.s)) (q.outcome > 0 ? st.w : q.outcome < 0 ? st.l : st.dr)++;
                    };
                    bool inCycle = false;
                    for (size_t i = 0; i < p.size(); i++) {
                        if (p[i] == v) inCycle = true;
                        Step st;
                        fill(st, p[i], i + 1 < p.size() ? nodes[p[i + 1]].mv : o.mv);
                        (inCycle ? res.cycle : res.stem).push_back(st);
                    }
                    res.found = true;
                    res.nodes = nodes.size();
                    return res;
                }
                seen.emplace(k, (u32)nodes.size());
                nodes.push_back({o.child, (u32)h, o.mv, nodes[h].depth + 1});
            }
        }
        res.nodes = nodes.size();
        return res;
    }

    // Replays a lasso: every move is legal, every position a draw, the cycle returns to its start.
    bool verify(const Lasso &L) const {
        if (!L.found || L.cycle.empty()) return false;
        std::vector<Step> all = L.stem;
        all.insert(all.end(), L.cycle.begin(), L.cycle.end());
        for (size_t i = 0; i < all.size(); i++) {
            if (moverValue(all[i].s) != 0) return false;
            const St &next = i + 1 < all.size() ? all[i + 1].s : L.cycle.front().s;
            bool ok = false;
            for (auto &o : options(all[i].s))
                if (o.mv == all[i].mv && !o.ends && o.child == next) ok = true;
            if (!ok) return false;
        }
        return true;
    }

    // -------------------------------
    //           PRINTING
    // -------------------------------

    static std::vector<std::string> boardLines(const St &s, const std::string &title) {
        std::vector<std::string> l{title};
        for (int r = 0; r < M; r++) {
            std::string row;
            for (int c = 0; c < N; c++) {
                int i = r * N + c;
                row += (s.b >> i & 1) ? " X" : (s.w >> i & 1) ? " O" : i == s.ko ? " k" : " .";
            }
            l.push_back(row);
        }
        return l;
    }
    void printLasso(const Lasso &L, const char *title, int perRow = 0) const {
        if (!perRow) perRow = std::max(1, 120 / (2 * N + 20));
        printf("%s\n", title);
        if (!L.found) { printf("  no cycle found (searched %zu positions)\n\n", L.nodes); return; }
        printf("  stem %zu plies, cycle %zu plies%s (X = black, O = white, k = ko point; W/D/L = the mover's"
               " winning / drawing / losing options; * = in the cycle)\n\n",
               L.stem.size(), L.cycle.size(), verify(L) ? "" : "  ** REPLAY CHECK FAILED **");
        std::vector<std::vector<std::string>> boards;
        int ply = 0;
        auto add = [&](const Step &st, bool cyc) {
            char t[96];
            snprintf(t, sizeof t, "%s%d. %c %-5s W%d D%d L%d", cyc ? "*" : " ", ++ply, st.s.player == 1 ? 'B' : 'W',
                     moveName(st.mv).c_str(), st.w, st.dr, st.l);
            boards.push_back(boardLines(st.s, t));
        };
        for (auto &st : L.stem) add(st, false);
        for (auto &st : L.cycle) add(st, true);
        char t[64];
        snprintf(t, sizeof t, " = position *%zu again", L.stem.size() + 1);
        boards.push_back(boardLines(L.cycle.front().s, t));
        D::printSideBySide(boards, perRow);
    }

    // -------------------------------
    //          CYCLE STATS
    // -------------------------------

    struct CycleInfo {
        int length = 0, passes = 0, koPasses = 0, captures1 = 0, capturesMany = 0, koSets = 0, changedCells = 0;
    };
    static CycleInfo describe(const std::vector<Step> &cyc) {
        CycleInfo ci;
        ci.length = (int)cyc.size();
        Mask changed = 0;
        for (size_t i = 0; i < cyc.size(); i++) {
            const St &a = cyc[i].s, &b = cyc[(i + 1) % cyc.size()].s;
            changed |= (a.b ^ b.b) | (a.w ^ b.w);
            if (cyc[i].mv < 0) {
                ci.passes++;
                if (a.ko >= 0) ci.koPasses++;
                continue;
            }
            int before = __builtin_popcount(a.b | a.w), after = __builtin_popcount(b.b | b.w);
            int captured = before + 1 - after;
            if (captured == 1) ci.captures1++;
            if (captured > 1) ci.capturesMany++;
            if (b.ko >= 0) ci.koSets++;
        }
        ci.changedCells = __builtin_popcount(changed);
        return ci;
    }

    // -------------------------------
    //           OPENINGS
    // -------------------------------

    struct Opening {
        std::vector<int> moves; // from the empty board
        St s;                   // the drawn position after them
    };
    // Drawn positions reached from the empty board within `plies` moves (any moves), one per
    // symmetry class, in order of discovery (shallowest first).
    std::vector<Opening> drawOpenings(int plies = 2) const {
        std::vector<Opening> out;
        std::unordered_set<u64> classes;
        std::vector<Opening> layer{{{}, St{0, 0, -1, 1}}};
        for (int p = 0; p <= plies && !layer.empty(); p++) {
            std::vector<Opening> next;
            for (auto &o : layer) {
                if (moverValue(o.s) == 0 && classes.insert(d.indexOfSt(o.s)).second) out.push_back(o);
                if (p == plies) continue;
                for (auto &q : options(o.s)) {
                    if (q.ends) continue;
                    Opening n = o;
                    n.moves.push_back(q.mv);
                    n.s = q.child;
                    next.push_back(n);
                }
            }
            layer.swap(next);
        }
        return out;
    }

    // -------------------------------
    //            CENSUS
    // -------------------------------

    // Draw states by number of stones (0..C) and by ko / mover ahead, over all canonical states.
    void census() const {
        const long long nm = (long long)d.canonBlack.size();
        std::vector<u64> byStones(C + 1, 0), all(C + 1, 0);
        u64 draws = 0, drawKo = 0, drawAhead = 0, koStates = 0;
        DENSE_PRAGMA(omp parallel)
        {
            std::vector<u64> bs(C + 1, 0), al(C + 1, 0);
            u64 dr = 0, dk = 0, da = 0, ks = 0;
            DENSE_PRAGMA(omp for schedule(dynamic, 64) nowait)
            for (long long mi = 0; mi < nm; mi++) {
                d.walkMask((size_t)mi, [&](Mask b, Mask w, u64 bi, const u64 *koIdx, int nk) {
                    int stones  = __builtin_popcount(b | w);
                    bool bAhead = Fast::blackAhead(b, w);
                    auto one = [&](int player, u64 idx, bool ko) {
                        al[stones]++;
                        ks += ko;
                        if (!D::pending(d.get(idx))) return;
                        dr++, bs[stones]++;
                        dk += ko;
                        da += (player == 1) == bAhead;
                    };
                    one(1, 2 * bi, false);
                    one(2, 2 * bi + 1, false);
                    if (nk) {
                        int pl[2 * C], cell[2 * C];
                        d.koList(b, w, d.stabOf(b, w), pl, cell, nk);
                        for (int j = 0; j < nk; j++) one(pl[j], koIdx[j], true);
                    }
                });
            }
            DENSE_PRAGMA(omp critical)
            {
                for (int i = 0; i <= C; i++) byStones[i] += bs[i], all[i] += al[i];
                draws += dr, drawKo += dk, drawAhead += da, koStates += ks;
            }
        }
        printf("Draw census: %llu draw states of %llu (%.3f%%)\n", (unsigned long long)draws,
               (unsigned long long)d.nStates, 100.0 * draws / d.nStates);
        printf("  with an active ko: %llu (%.2f%% of draws; ko states are %.2f%% of all states)\n",
               (unsigned long long)drawKo, 100.0 * drawKo / std::max<u64>(draws, 1), 100.0 * koStates / d.nStates);
        printf("  player to move ahead on the current score: %.2f%% of draws\n",
               100.0 * drawAhead / std::max<u64>(draws, 1));
        printf("  by number of stones on the board:\n    stones %14s %14s %9s\n", "draws", "states", "draw %");
        for (int i = 0; i <= C; i++)
            if (all[i])
                printf("    %6d %14llu %14llu %8.3f%%\n", i, (unsigned long long)byStones[i], (unsigned long long)all[i],
                       100.0 * byStones[i] / all[i]);
        printf("\n");
    }

    // K draw states drawn at random (deterministically from the seed), as actual positions.
    std::vector<St> sampleDraws(size_t k, u64 seed) const {
        u64 draws = d.absCounts()[1];
        std::vector<St> out;
        if (!draws) return out;
        const long long nm = (long long)d.canonBlack.size();
        DENSE_PRAGMA(omp parallel)
        {
            std::vector<St> loc;
            DENSE_PRAGMA(omp for schedule(dynamic, 64) nowait)
            for (long long mi = 0; mi < nm; mi++) {
                d.walkMask((size_t)mi, [&](Mask b, Mask w, u64 bi, const u64 *koIdx, int nk) {
                    auto one = [&](int player, int ko, u64 idx) {
                        if (D::pending(d.get(idx)) && mix64(idx ^ mix64(seed)) % draws < k)
                            loc.push_back(St{b, w, ko, player});
                    };
                    one(1, -1, 2 * bi);
                    one(2, -1, 2 * bi + 1);
                    if (nk) {
                        int pl[2 * C], cell[2 * C];
                        d.koList(b, w, d.stabOf(b, w), pl, cell, nk);
                        for (int j = 0; j < nk; j++) one(pl[j], cell[j], koIdx[j]);
                    }
                });
            }
            DENSE_PRAGMA(omp critical)
            out.insert(out.end(), loc.begin(), loc.end());
        }
        std::sort(out.begin(), out.end(), [](const St &a, const St &b) { return key(a) < key(b); });
        return out;
    }

    // Cycle statistics over random draw states (each: shortest stem + cycle from it).
    void sampleCycles(size_t k, u64 seed, size_t maxNodes, int showExamples) const {
        auto ss = sampleDraws(k, seed);
        printf("Cycles from %zu random draw states (search cap %zu positions each):\n", ss.size(), maxNodes);
        std::vector<Lasso> ls(ss.size());
        DENSE_PRAGMA(omp parallel for schedule(dynamic, 1))
        for (long long i = 0; i < (long long)ss.size(); i++) ls[i] = findLasso(ss[i], maxNodes);
        std::map<int, int> lenHist, changedHist;
        u64 found = 0, badReplay = 0, withKoPass = 0, withPlainPass = 0, withCap1 = 0, withCapMany = 0, stemSum = 0, noCapture = 0;
        for (auto &L : ls) {
            if (!L.found) continue;
            found++;
            badReplay += !verify(L);
            auto ci = describe(L.cycle);
            lenHist[ci.length]++;
            changedHist[ci.changedCells]++;
            stemSum += L.stem.size();
            withKoPass += ci.koPasses > 0;
            withPlainPass += ci.passes > ci.koPasses;
            withCap1 += ci.captures1 > 0;
            withCapMany += ci.capturesMany > 0;
            noCapture += ci.captures1 + ci.capturesMany == 0;
        }
        printf("  cycle found for %llu of %zu (mean stem %.1f plies); replay check failures: %llu\n",
               (unsigned long long)found, ss.size(), found ? (double)stemSum / found : 0.0,
               (unsigned long long)badReplay);
        auto pct = [&](u64 x) { return found ? 100.0 * x / found : 0.0; };
        printf("  cycles containing: a pass under ko %.1f%%, a pass without ko %.1f%%, a single-stone capture %.1f%%,"
               " a multi-stone capture %.1f%%, no capture at all %.1f%%\n",
               pct(withKoPass), pct(withPlainPass), pct(withCap1), pct(withCapMany), pct(noCapture));
        printf("  cycle length (plies): ");
        for (auto [l, c] : lenHist) printf(" %d:%d", l, c);
        printf("\n  points that change during the cycle: ");
        for (auto [l, c] : changedHist) printf(" %d:%d", l, c);
        printf("\n\n");
        int shown = 0;
        for (size_t i = 0; i < ls.size() && shown < showExamples; i++) {
            if (!ls[i].found) continue;
            char t[64];
            snprintf(t, sizeof t, "Example %d (random draw state %zu):", ++shown, i + 1);
            printLasso(ls[i], t);
        }
    }
};
