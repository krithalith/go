#pragma once
#include "core.hpp"
#include <cstdio>
#include <cstdlib>
#include <tuple>
#include <vector>

template <int M, int N>
struct BensonChecker {
    static inline std::vector<int2> neighbors(int2 p) {
        std::vector<int2> n{};
        if (p.m + 1 < M) n.push_back({p.m + 1, p.n});
        if (p.m - 1 >= 0) n.push_back({p.m - 1, p.n});
        if (p.n + 1 < N) n.push_back({p.m, p.n + 1});
        if (p.n - 1 >= 0) n.push_back({p.m, p.n - 1});
        return n;
    }

    // Check if point reaches color. Returns chain seeded by point and chain neighbors of target color.
    static std::tuple<std::vector<int2>, std::vector<int2>> getChainAndEdge(const Board<M, N> &b, int2 p, int tarC) { 
        Board<M, N> visited{};
        visited[p] = 1;
        std::vector<int2> extent{p};
        int frontier = 0;
        auto curC    = b[p];

        Board<M, N> visited2{};
        std::vector<int2> extent2{};

        if (curC == tarC) {
            printf("Bad getChain\n");
            abort();
        }

        while (1) {
            int curSize = extent.size();
            if (frontier == curSize) break;
            for (int i = frontier; i < curSize; i++) {
                for (auto np : neighbors(extent[i])) {
                    if (b[np] == tarC && !visited2[np]) { // New tarC found.
                        visited2[np] = 1;
                        extent2.push_back(np);
                    }
                    if (b[np] == curC && !visited[np]) { // New curC found.
                        visited[np] = 1;
                        extent.push_back(np);
                    }
                }
            }
            frontier = curSize;
        }

        return {extent, extent2};
    }

    static Board<M, N> checkSingle(Board<M, N> b) {
        Board<M, N> area = {};
        while (1) { // Need loop in case captures are required to make other stones vulnerable.
            // printf("BIG LOOP\n");
            area                = {};
            int anythingChanged = 0;
            for (int m = 0; m < M; m++) {
                for (int n = 0; n < N; n++) {
                    // printf("Checking %d %d\n", m, n);
                    if (b[m][n] == 1) {                                     // For black stones
                        std::vector<int2> whiteSuicideSpots{};
                        auto [chain, edge] = getChainAndEdge(b, {m, n}, 0); // Find chain and lib edge for this stone
                        if (!edge.size()) {                                 // Black chain no libs -> kill
                            for (auto p : chain) b[p] = 0;
                            anythingChanged = 1;
                            // printf("black chain no libs from start\n");
                        } else {                           // Black chain with libs -> check if capturable
                            auto b2 = b;                   // New board
                            for (auto p : edge) b2[p] = 2; // Make edge white on new board
                            int numWhiteSuicide = 0;       // Keep track of required white suicides
                            for (auto p : edge) {
                                if (b2[p] == 2) { // Check if edge pos still white
                                    auto [chainWhite, edgeWhite] = getChainAndEdge(b2, p, 0);
                                    if (!edgeWhite.size()) { // White is committing suicide!
                                        numWhiteSuicide++;
                                        for (auto p2 : chainWhite) {
                                            whiteSuicideSpots.push_back(p2);
                                            b2[p2] = 0;
                                        }
                                    }
                                }
                            }
                            if (numWhiteSuicide < 2) { // Capture by white posssible if fewer than 2 suicide required
                                for (auto p : chain) b[p] = 0;
                                anythingChanged = 1;
                            }
                            // printf("Num suicide %d!\n", numWhiteSuicide);
                        }
                        if (b[m][n] == 1) { // Black was not capturable -> Add chain and white suicide edges to Benson area.
                            for (auto p : chain) area[p] = 1;
                            for (auto p : whiteSuicideSpots) area[p] = 1;
                        }
                    }
                }
            }
            if (!anythingChanged) break;
        }
        // printf("\nBenson check done\n");
        return area;
    }
};