#include "core.hpp"
#include <cstdint>

template <int M, int N>
static Board<M, N> fromMask(uint64_t mask) {
    Board<M, N> g{};
    int2 p{0, 0};
    for (p.m = 0; p.m < M; p.m++)
        for (p.n = 0; p.n < N; p.n++)
            if (mask & (1ULL << (p.m * N + p.n))) g[p] = 1;
    return g;
}

template <int M, int N>
static void printBoard(const Board<M, N> &g) {
    for (int m = 0; m < M; m++) {
        for (int n = 0; n < N; n++) printf("%d ", (int)g[{m, n}]);
        printf("\n");
    }
}

template <int M, int N>
struct BensonPair {
    Board<M, N> board;  // input (1 = black, 0 = empty)
    Board<M, N> region; // Benson-alive stones + enclosed territory
};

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

    static int checkSingle(Board<M, N> b, Board<M, N> &area) {
        area = {};
        int anyBenson = 0;
        while (1) { // Need loop in case captures are required to make other stones vulnerable.
            // printf("BIG LOOP\n");
            area                = {};
            anyBenson           = 0;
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
                            anyBenson = 1;
                        }
                    }
                }
            }
            if (!anythingChanged) break;
        }
        // printf("\nBenson check done\n");
        return anyBenson;
    }
};

// The free-standing function: takes only board dimensions (as template parameters,
// matching RefGame/Board's own convention). Enumerates all 2^(M*N) binary boards,
// computes the Benson region for each, prints every board with a nonempty one, and
// returns the full list of (board, region) pairs.
template <int M, int N>
std::vector<BensonPair<M, N>> allBensonRegions(bool printResults = true) {
    std::vector<BensonPair<M, N>> results;
    uint64_t total = 1ULL << (M * N);

    for (uint64_t mask = 0; mask < total; mask++) {
        Board<M, N> b = fromMask<M, N>(mask);
        Board<M, N> region{};
        auto res = BensonChecker<M, N>::checkSingle(b, region);

        if (res) {
            results.push_back({b, region});
            if (printResults) {
                printf("board:\n"); printBoard<M, N>(b);
                printf("-> Benson region:\n"); printBoard<M, N>(region);
                printf("\n");
            }
        }
    }
    printf("Boards checked: %llu, boards with a nonempty Benson region: %zu\n",
           (unsigned long long)total, results.size());
    return results;
}

int main() {
    printf("=== 4x4 boards ===\n");
    allBensonRegions<4, 4>(true);
    return 0;
}
