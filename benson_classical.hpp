#pragma once
#include "core.hpp"
#include <cstdio>
#include <cstdint>
#include <vector>
#include <algorithm>

// ============================================================================
// Classical Benson's algorithm, implemented per the precise definition
// (Benson 1976; see also the Wikipedia summary):
//
//   Let X = set of all Black chains, R = set of all Black-enclosed regions.
//   Repeat until neither step removes anything further:
//     1. Remove from X every chain with fewer than 2 vital regions in R,
//        where a region is VITAL TO A SPECIFIC CHAIN if EVERY empty point
//        of that region is also a liberty of THAT chain (not just "the
//        region touches only alive chains" -- vitality is a per-chain,
//        whole-region property).
//     2. Remove from R every region bordering a chain no longer in X.
//   Final X = the unconditionally alive chains, and the associated area is
//   those chains' stones plus only the regions that are VITAL to at least
//   one surviving chain -- not any region that merely ends up bordering
//   only alive chains. A region with even one point that isn't itself
//   adjacent to the chain is not "fully touching" it and is not part of
//   the strict Benson region, regardless of what else borders it.
//
// The per-chain vitality check is the crux that an earlier, wrong attempt
// missed: a region can be vital to one chain that borders it everywhere,
// while NOT being vital to a different chain that only borders part of it.
// Two black chains can appear to "share two eyes" while actually sharing
// none properly -- each region touches each chain at only one of its
// points -- in which case both chains are correctly captured. Concretely,
// on
//   0 0 1
//   1 1 0
// both chains touch both of the board's two empty regions, but neither
// region is vital to BOTH chains at once (region {(0,0),(0,1)} is vital to
// the {(1,0),(1,1)} chain but not to the lone {(0,2)} stone, since (0,0)
// doesn't border it) -- so the lone stone is removed first (only 1 vital
// region), which then disqualifies both regions for the other chain too
// (step 2), which then kills it as well. Direct simulation against
// RefGame::play() confirms White can indeed capture everything here.
// ============================================================================

template <int M, int N>
static std::vector<int2> nbrs(int2 p) {
    std::vector<int2> n{};
    if (p.m + 1 < M) n.push_back({p.m + 1, p.n});
    if (p.m - 1 >= 0) n.push_back({p.m - 1, p.n});
    if (p.n + 1 < N) n.push_back({p.m, p.n + 1});
    if (p.n - 1 >= 0) n.push_back({p.m, p.n - 1});
    return n;
}

template <int M, int N>
static int labelChains(const Board<M, N> &b, std::vector<std::vector<int>> &id) {
    id.assign(M, std::vector<int>(N, -1));
    int next = 0;
    for (int r = 0; r < M; r++) {
        for (int c = 0; c < N; c++) {
            if (b[{r, c}] != 1 || id[r][c] != -1) continue;
            std::vector<int2> stack{{r, c}};
            id[r][c] = next;
            while (!stack.empty()) {
                int2 cur = stack.back(); stack.pop_back();
                for (auto np : nbrs<M, N>(cur))
                    if (b[np] == 1 && id[np.m][np.n] == -1) { id[np.m][np.n] = next; stack.push_back(np); }
            }
            next++;
        }
    }
    return next;
}

template <int M, int N>
static int labelRegions(const Board<M, N> &b, std::vector<std::vector<int>> &id) {
    id.assign(M, std::vector<int>(N, -1));
    int next = 0;
    for (int r = 0; r < M; r++) {
        for (int c = 0; c < N; c++) {
            if (b[{r, c}] != 0 || id[r][c] != -1) continue;
            std::vector<int2> stack{{r, c}};
            id[r][c] = next;
            while (!stack.empty()) {
                int2 cur = stack.back(); stack.pop_back();
                for (auto np : nbrs<M, N>(cur))
                    if (b[np] == 0 && id[np.m][np.n] == -1) { id[np.m][np.n] = next; stack.push_back(np); }
            }
            next++;
        }
    }
    return next;
}

template <int M, int N>
Board<M, N> bensonRegionClassical(const Board<M, N> &b) {
    std::vector<std::vector<int>> chainId, regionId;
    int numChains = labelChains<M, N>(b, chainId);
    int numRegions = labelRegions<M, N>(b, regionId);

    std::vector<std::vector<int2>> regionPoints(numRegions);
    for (int r = 0; r < M; r++)
        for (int c = 0; c < N; c++)
            if (b[{r, c}] == 0) regionPoints[regionId[r][c]].push_back({r, c});

    std::vector<bool> chainAlive(numChains, true);
    std::vector<bool> regionInR(numRegions, true);

    bool changed = true;
    while (changed) {
        changed = false;

        // Step 1: remove chains with < 2 vital regions still in R.
        std::vector<int> vitalCount(numChains, 0);
        for (int rid = 0; rid < numRegions; rid++) {
            if (!regionInR[rid]) continue;
            std::vector<int> candidates;
            for (auto &p : regionPoints[rid])
                for (auto np : nbrs<M, N>(p))
                    if (b[np] == 1) candidates.push_back(chainId[np.m][np.n]);
            std::sort(candidates.begin(), candidates.end());
            candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());

            for (int cid : candidates) {
                bool vital = true;
                for (auto &p : regionPoints[rid]) {
                    bool touches = false;
                    for (auto np : nbrs<M, N>(p))
                        if (b[np] == 1 && chainId[np.m][np.n] == cid) { touches = true; break; }
                    if (!touches) { vital = false; break; }
                }
                if (vital) vitalCount[cid]++;
            }
        }
        for (int cid = 0; cid < numChains; cid++)
            if (chainAlive[cid] && vitalCount[cid] < 2) { chainAlive[cid] = false; changed = true; }

        // Step 2: remove regions bordering a chain no longer in X.
        for (int rid = 0; rid < numRegions; rid++) {
            if (!regionInR[rid]) continue;
            bool touchesDead = false;
            for (auto &p : regionPoints[rid])
                for (auto np : nbrs<M, N>(p))
                    if (b[np] == 1 && !chainAlive[chainId[np.m][np.n]]) { touchesDead = true; break; }
            if (touchesDead) { regionInR[rid] = false; changed = true; }
        }
    }

    // Final area: alive chains' stones, plus only the regions that are actually VITAL to
    // some surviving chain -- not merely "any region that survived the removal process".
    // A region touching only alive chains but NOT vital to any of them (because it has at
    // least one point that isn't itself adjacent to the chain -- not "fully touching") is
    // not part of the strict Benson region, regardless of how it looks otherwise.
    std::vector<bool> regionIsVitalToSomeAliveChain(numRegions, false);
    for (int rid = 0; rid < numRegions; rid++) {
        if (!regionInR[rid]) continue;
        std::vector<int> candidates;
        for (auto &p : regionPoints[rid])
            for (auto np : nbrs<M, N>(p))
                if (b[np] == 1) candidates.push_back(chainId[np.m][np.n]);
        std::sort(candidates.begin(), candidates.end());
        candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
        for (int cid : candidates) {
            if (!chainAlive[cid]) continue;
            bool vital = true;
            for (auto &p : regionPoints[rid]) {
                bool touches = false;
                for (auto np : nbrs<M, N>(p))
                    if (b[np] == 1 && chainId[np.m][np.n] == cid) { touches = true; break; }
                if (!touches) { vital = false; break; }
            }
            if (vital) { regionIsVitalToSomeAliveChain[rid] = true; break; }
        }
    }

    Board<M, N> result{};
    for (int r = 0; r < M; r++)
        for (int c = 0; c < N; c++) {
            if (b[{r, c}] == 1) { if (chainAlive[chainId[r][c]]) result[{r, c}] = 1; }
            else if (regionIsVitalToSomeAliveChain[regionId[r][c]]) result[{r, c}] = 1;
        }
    return result;
}
