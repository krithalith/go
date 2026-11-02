#pragma once
// ============================================================================
// JobSolve: a job tree over budgeted df-pn jobs (forward_solve.hpp), on one or
// more threads sharing one table.
//
// The tree. The first plies of the game as an explicit tree. Each node keeps
// its numbers (pn, dn, from its children by the same rules as df-pn), the
// work spent below it (nodes expanded by jobs) and how many jobs run below it.
// Leaves are positions with the prover to move (the root may be the other
// side's): a leaf's siblings are the opponent's replies, which all have to be
// answered, so threads on sibling leaves never do each other's work.
//
// A job: df-pn from a leaf (ForwardSolve::job), with the line starting with the
// tree path above it and the thresholds df-pn would give that leaf along the
// path, for at most jobNodes nodes (at least a tenth of that). It returns when
// the leaf is settled, when its numbers pass the thresholds (another leaf now
// looks better) or when the budget is used up.
//
// Splitting: a leaf is expanded two plies (prover move, opponent reply) once it
// has had expandWork jobs' worth of work, when a thread picking a job passes it
// (even while a job runs there: the new leaves give more threads room), while
// the tree has fewer than maxNodes nodes. So the tree grows where the work
// goes, and the effort rule can act there.
//
// Picking a job: from the root down, at each node the open child with the
// smallest pn (prover to move) or dn (opponent to move) -- unless it has already used more than effortRatio x the work of
// the next best (plus one job); then that one, unless it has had more than
// effortRatio x the work of the one after it, and so on. So the effort falls
// off geometrically down the ranking (the k-th best gets about a 1/ratio^k
// share), at every level of the tree: one line cannot eat everything, and the
// hedging costs at most a factor 1 / (1 - 1/ratio) per node. A job's budget is charged
// to its path when it starts (and corrected when it returns), so the next
// thread looking for work is sent elsewhere at once.
//
// Threads: each takes the tree's mutex only to record its result and pick its
// next job (microseconds; a job takes seconds). The table is shared without
// locks (whole-entry loads and stores). With more than one thread the search
// is not deterministic; every result is still exact.
//
// Results that depend on the line (a draw by repetition of a position above):
// as in df-pn, a disproof that leans on a position above the node is kept in
// the tree only (it holds for this path) and never stored in the table.
// ============================================================================
#include "forward_solve.hpp"
#include <pthread.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

template <int M, int N, float Komi>
struct JobSolve {
    using F     = ForwardSolve<M, N, Komi>;
    using St    = typename F::St;
    using Mask  = typename F::Mask;
    using Codes = typename F::Codes;
    using Kid   = typename F::Kid;
    using Res   = typename F::Res;
    using Key   = typename F::Key;
    using u64   = unsigned long long;
    using u32   = uint32_t;
    static constexpr int C     = M * N;
    static constexpr u32 INF   = F::INF;
    static constexpr int CLEAN = F::CLEAN;

    struct Node {
        St s;
        Key key = 0;
        int parent = -1, depth = 0, mv = -2;
        int first = -1, nkids = 0; // children: nodes[first, first + nkids)
        u32 pn = 1, dn = 1;
        int lean = CLEAN;
        u32 proofRank = F::NORANK; // proven: its proof's rank (forward_solve.hpp)
        u64 work = 0;   // nodes expanded below (running jobs are charged their budget meanwhile)
        int running = 0; // jobs running below
        int open = 0;    // unsettled leaves below
        int free = 0;    // ... of them without a job
        bool busy = false;
    };

    explicit JobSolve(F &settings) : base(settings) {}
    F &base; // settings, hooks and the table; its stats get the totals
    int threads        = 1;
    u64 jobNodes       = 100000;
    double effortRatio = 4;
    int maxNodes       = 4000000; // tree nodes (about 110 bytes each)
    double expandWork  = 10;      // a leaf with this many jobs' worth of work is split
    bool verbose       = true;
    u64 jobsRun = 0, expanded = 0;

    // 1 = the prover wins, 0 = it does not, -1 = stopped (not reached by itself).
    int solve(const St &start, int prover) {
        base.prover = prover;
        base.stats  = typename F::Stats{};
        if (base.tt->b.empty()) base.tt->resize(22);
        else base.tt->clear();
        planner.configureFrom(base);
        planner.verbose = false;
        t0 = std::chrono::steady_clock::now(), lastPrint = 0, totalNodes = 0, jobsRun = expanded = 0;
        stop = false;

        nodes.clear();
        Node r;
        r.s     = start;
        r.key   = F::keyOf(r.s, F::codesOf(r.s));
        nodes.push_back(r);
        update(0);
        // Enough leaves for every thread to start with one (and some to spare).
        while (!settled(0) && nodes[0].free < 2 * threads && (int)nodes.size() < maxNodes) {
            u32 a, b;
            int j = pick(a, b);
            if (j < 0) break;
            expand(j);
        }

        std::vector<pthread_t> th(threads);
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, (size_t)256 << 20);
        for (auto &t : th) pthread_create(&t, &attr, [](void *self) -> void * { ((JobSolve *)self)->worker(); return nullptr; }, this);
        for (auto &t : th) pthread_join(t, nullptr);

        planner.flushProofs();
        add(base.stats, planner.stats); // the workers added theirs
        base.stats.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (verbose) printTree();
        return nodes[0].pn == 0 ? 1 : nodes[0].dn == 0 ? 0 : -1;
    }

private:
    std::vector<Node> nodes;
    F planner; // generates the tree's children (under the mutex)
    std::mutex mu;
    std::atomic<bool> stop{false};
    std::chrono::steady_clock::time_point t0;
    double lastPrint = 0;
    u64 totalNodes   = 0;

    bool settled(int i) const { return nodes[i].pn == 0 || nodes[i].dn == 0; }
    bool proverToMove(int i) const { return nodes[i].s.player == base.prover; }

    // The keys of the positions from the root down to (and with) node i.
    std::vector<Key> pathTo(int i) const {
        std::vector<Key> p;
        for (int j = i; j >= 0; j = nodes[j].parent) p.push_back(nodes[j].key);
        std::reverse(p.begin(), p.end());
        return p;
    }
    void addWork(int i, long long w) {
        for (int j = i; j >= 0; j = nodes[j].parent) nodes[j].work += w;
    }

    // Node i's numbers from its children (the rules of mid()), and its counts; then up to the root.
    // A final result is stored in the table as df-pn would.
    void update(int i) {
        for (int j = i; j >= 0; j = nodes[j].parent) {
            Node &v = nodes[j];
            if (v.nkids) {
                const bool orNode = proverToMove(j);
                u64 sum = 0;
                u32 mn = INF, mx = 0;
                int lean = CLEAN, leanBest = -1, openKids = 0;
                bool settledKid = false;
                v.running = v.busy, v.open = v.free = 0; // (busy: a job started before it was split)
                for (int k = v.first; k < v.first + v.nkids; k++) {
                    const Node &c = nodes[k];
                    v.running += c.running, v.open += c.open, v.free += c.free;
                    u32 a = orNode ? c.pn : c.dn, b = orNode ? c.dn : c.pn;
                    sum += b;
                    if (b >= INF) settledKid = true;
                    else if (b > 0) mx = std::max(mx, b), openKids++;
                    mn = std::min(mn, a);
                    if (orNode) {
                        if (c.dn == 0) lean = std::min(lean, c.lean);
                    } else if (c.dn == 0 && c.lean > leanBest) leanBest = c.lean;
                }
                if (sum > F::BIG && !settledKid) sum = (u64)mx + openKids - 1;
                const bool wasSettled = v.pn == 0 || v.dn == 0;
                v.pn = orNode ? mn : F::sat(sum), v.dn = orNode ? F::sat(sum) : mn;
                v.lean = orNode ? lean : leanBest < 0 ? CLEAN : leanBest;
                if (v.pn == 0) v.lean = CLEAN;
                if (v.dn == 0 && v.lean >= v.depth) v.lean = CLEAN; // a final disproof
                if (!wasSettled && v.pn == 0) {
                    const int first = v.first;
                    v.proofRank = F::rankOfProof(orNode, v.nkids, [&](int k) {
                        return std::pair<u32, u32>{nodes[first + k].pn, nodes[first + k].proofRank};
                    });
                    if (v.proofRank >= F::NORANK) planner.stats.unranked++;
                    if (v.key) planner.record(v.key, v.proofRank);
                }
                if (!wasSettled && v.key && (v.pn == 0 || (v.dn == 0 && v.lean == CLEAN)))
                    planner.store(v.key, v.pn, v.dn, v.work, v.proofRank);
            } else {
                v.running = v.busy;
                v.open    = !settled(j);
                v.free    = v.open && !v.busy;
            }
            if (settled(j)) v.open = v.free = 0;
        }
        if (settled(0)) stop = true;
    }

    // Add node i's children (from ForwardSolve::genKids, with the tree path as the line); for a
    // node with the prover to move also their children, so the new leaves have the prover to move.
    void expandOne(int i) {
        const std::vector<Key> path = pathTo(i);
        planner.line.clear();
        for (size_t d = 0; d < path.size(); d++) planner.line[path[d]] = (int)d;
        const Node p = nodes[i];
        Kid kids[C + 1];
        const int n = planner.genKids(p.s, F::codesOf(p.s), kids);
        nodes[i].first = (int)nodes.size(), nodes[i].nkids = n;
        for (int k = 0; k < n; k++) {
            Node c;
            c.s = kids[k].s;
            c.key = kids[k].key;
            c.parent = i, c.depth = p.depth + 1, c.mv = kids[k].mv;
            c.pn = kids[k].pn, c.dn = kids[k].dn, c.lean = kids[k].lean, c.proofRank = kids[k].proofRank;
            c.open = c.free = !(c.pn == 0 || c.dn == 0);
            nodes.push_back(c);
        }
        planner.line.clear();
        expanded++;
    }
    void expand(int i) {
        expandOne(i);
        if (proverToMove(i)) {
            const int first = nodes[i].first, n = nodes[i].nkids;
            for (int k = first; k < first + n; k++)
                if (!settled(k)) {
                    expandOne(k);
                    update(k); // its numbers from its own children (and up)
                }
        }
        update(i);
    }

    // The leaf for the next job: down from the root, see the top of the file. -1 if there is none.
    // Also the thresholds df-pn would give the leaf along this path (1 + eps of the runner-up);
    // a child taken for the effort rule gets the inherited ones. The way down follows the numbers
    // and the effort rule only; a leaf reached that has had expandWork jobs' worth of work (job
    // running or not) is split on the spot and the way goes on below it. If the way ends at a leaf
    // with a job running, it is tried again keeping to children with a free leaf.
    int pick(u32 &thPn, u32 &thDn) {
        std::vector<int> order;
        for (int attempt = 0; attempt < 8; attempt++) {
            const bool needFree = attempt >= 4;
            thPn = thDn = INF;
            if (settled(0) || (needFree && nodes[0].free == 0)) return -1;
            int j = 0;
            for (;;) {
                if (!nodes[j].nkids) {
                    const bool room = (int)nodes.size() < maxNodes;
                    const double real = (double)nodes[j].work - (nodes[j].busy ? (double)jobNodes : 0); // without the running job's charge
                    if (room && real >= expandWork * (double)jobNodes) {
                        expand(j);
                        if (settled(j) || !nodes[j].nkids) break; // settled by the split: start again
                        continue;
                    }
                    if (nodes[j].busy) break; // full tree, leaf taken
                    return j;
                }
                const Node &v     = nodes[j];
                const bool orNode = proverToMove(j);
                auto num = [&](int k) { return orNode ? nodes[k].pn : nodes[k].dn; };
                order.clear(); // the open children, best number first (ties: move order)
                for (int k = v.first; k < v.first + v.nkids; k++)
                    if (!settled(k) && (!needFree || nodes[k].free)) order.push_back(k);
                if (order.empty()) break;
                std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return num(a) < num(b); });
                // The effort cascade: pass a child on to the next one while it has had more than
                // effortRatio x that one's work (plus a job).
                size_t i = 0;
                while (i + 1 < order.size() &&
                       (double)nodes[order[i]].work > effortRatio * (double)nodes[order[i + 1]].work + (double)jobNodes)
                    i++;
                const int best = order[i];
                u32 lim = INF;
                if (i == 0 && order.size() > 1 && num(order[1]) < INF)
                    lim = F::sat(std::max<u64>((u64)num(order[1]) + 1, (u64)(num(order[1]) * (1.0 + base.eps)) + 1));
                const Node &k = nodes[best];
                if (orNode) {
                    thDn = thDn >= INF ? INF : F::sat((u64)thDn - v.dn + k.dn);
                    thPn = std::min(thPn, lim);
                } else {
                    thPn = thPn >= INF ? INF : F::sat((u64)thPn - v.pn + k.pn);
                    thDn = std::min(thDn, lim);
                }
                j = best;
            }
        }
        return -1;
    }

    // After a job at node i: its children's numbers from the table (they may have been split off
    // while the job ran, and the job has moved their numbers on).
    void refreshKids(int i) {
        for (int k = nodes[i].first; k < nodes[i].first + nodes[i].nkids; k++) {
            Node &c = nodes[k];
            if (c.nkids) refreshKids(k);
            else if (!c.busy && !settled(k) && c.key) {
                planner.find(c.key, c.pn, c.dn, &c.proofRank);
            }
        }
        if (nodes[i].nkids) update(nodes[i].first); // (update climbs from one child; the rest are leaves or done)
    }

    void worker() {
        F f;
        f.configureFrom(base);
        f.verbose = false;
        f.stop    = &stop;
        for (;;) {
            int j = -1;
            u32 thPn = INF, thDn = INF;
            Node leaf;
            std::vector<Key> path;
            {
                std::lock_guard<std::mutex> g(mu);
                if (stop) break;
                j = pick(thPn, thDn);
                if (j >= 0) {
                    nodes[j].busy = true;
                    addWork(j, (long long)jobNodes);
                    update(j);
                    leaf = nodes[j];
                    path = pathTo(j);
                    path.pop_back(); // the job's own position is its node, not its line
                }
            }
            if (j < 0) { // nothing to take (the tree is full and every open leaf has a job): wait
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                continue;
            }
            const u64 n0 = f.stats.nodes;
            Res r        = f.job(leaf.s, F::codesOf(leaf.s), leaf.key, path, jobNodes, thPn, thDn);
            const u64 w  = f.stats.nodes - n0;
            std::lock_guard<std::mutex> g(mu);
            Node &v = nodes[j];
            v.busy = false;
            if (!v.nkids) v.pn = r.pn, v.dn = r.dn, v.lean = r.lean, v.proofRank = r.proofRank;
            else refreshKids(j); // split while the job ran: its numbers come from its children
            addWork(j, (long long)w - (long long)jobNodes);
            totalNodes += w, jobsRun++;
            update(j);
            if (verbose) {
                double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                if (t - lastPrint > 30) lastPrint = t, printTree();
            }
        }
        std::lock_guard<std::mutex> g(mu);
        add(base.stats, f.stats);
    }
    static void add(typename F::Stats &a, const typename F::Stats &b) {
        a.nodes += b.nodes, a.children += b.children, a.adjudicated += b.adjudicated, a.adjCalls += b.adjCalls;
        a.repetitions += b.repetitions, a.twins += b.twins;
        a.lineDisproofs += b.lineDisproofs, a.proofs += b.proofs, a.disproofs += b.disproofs;
        a.entries += b.entries, a.evicted += b.evicted, a.finalsLost += b.finalsLost, a.unranked += b.unranked;
        a.verified += b.verified, a.violations += b.violations, a.maxDepth = std::max(a.maxDepth, b.maxDepth);
    }

    // The tree as far down as fits in about 100 lines: unsettled nodes only, at most SHOW children
    // per node (the most worked; each line counts the rest).
    static constexpr int SHOW = 5;
    void printTree() const {
        double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        printf("    %llu nodes in %llu jobs (%.0f per second), tree %zu nodes, %d open leaves, %d jobs running [%.0fs]\n",
               totalNodes, jobsRun, totalNodes / std::max(t, 1e-9), nodes.size(), nodes[0].open, nodes[0].running, t);
        std::vector<int> perDepth;
        countDepths(0, perDepth);
        int maxDepth = 0, lines = 0;
        for (int d = 0; d < (int)perDepth.size() && lines + perDepth[d] <= 100; d++) lines += perDepth[d], maxDepth = d;
        printNode(0, maxDepth);
    }
    std::vector<int> shown(int i) const { // the open children printed under node i
        const Node &v = nodes[i];
        std::vector<int> open;
        for (int k = v.first; k < v.first + v.nkids; k++)
            if (!settled(k)) open.push_back(k);
        std::sort(open.begin(), open.end(), [&](int a, int b) { return nodes[a].work > nodes[b].work; });
        if ((int)open.size() > SHOW) open.resize(SHOW);
        return open;
    }
    void countDepths(int i, std::vector<int> &perDepth) const {
        const Node &v = nodes[i];
        if ((int)perDepth.size() <= v.depth) perDepth.resize(v.depth + 1, 0);
        perDepth[v.depth]++;
        for (int k : shown(i)) countDepths(k, perDepth);
    }
    static std::string human(double x) {
        char b[32];
        if (x >= 1e9) snprintf(b, 32, "%.1fG", x / 1e9);
        else if (x >= 1e6) snprintf(b, 32, "%.1fM", x / 1e6);
        else if (x >= 1e3) snprintf(b, 32, "%.1fK", x / 1e3);
        else snprintf(b, 32, "%.0f", x);
        return b;
    }
    void printNode(int i, int maxDepth) const {
        const Node &v = nodes[i];
        char name[16];
        if (v.mv == -2) snprintf(name, 16, "root");
        else if (v.mv < 0) snprintf(name, 16, "pass");
        else snprintf(name, 16, "%d,%d", v.mv / N, v.mv % N);
        int settledKids = 0;
        for (int k = v.first; k < v.first + v.nkids; k++) settledKids += settled(k);
        char num[48];
        if (v.pn == 0) snprintf(num, 48, "proven");
        else if (v.dn == 0) snprintf(num, 48, "disproven");
        else snprintf(num, 48, "pn %u dn %u", v.pn, v.dn);
        printf("      %*s%s: %s to move, %s, work %s", 2 * v.depth, "", name, v.s.player == 1 ? "black" : "white", num,
               human((double)v.work).c_str());
        if (v.running) printf(", %d running", v.running);
        if (v.nkids) printf(" | %d moves: %d settled, %d open", v.nkids, settledKids, v.nkids - settledKids);
        else if (v.busy) printf(" | job running");
        printf("\n");
        if (v.depth >= maxDepth) return;
        for (int k : shown(i)) printNode(k, maxDepth);
    }
};
