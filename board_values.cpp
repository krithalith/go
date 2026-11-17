// Full-board values for every komi at once: the table engine (wall_table.hpp) on the whole board,
// with no frame (BoardTable). One solve per board gives, for the empty board and for each first
// move, two numbers L <= U:
//     black wins (a forced finite win) at every komi below L,
//     white wins at every komi above U,
//     at a komi between them neither does (best play goes on forever).
// L is black's guaranteed margin; U comes from the colour swap: white's guaranteed margin in a
// state is black's in the swapped state (colours and player to move exchanged), which the same
// table holds. Komi is fractional, so "below L" means L - 0.5, L - 1.5, ...
//   g++ -std=c++20 -O3 -march=native -fopenmp board_values.cpp -o board_values
//   ./board_values 3x4 4x4      the boards named (rows x columns, any order)
//   ./board_values -m 16        every board with at most 16 points (rows <= columns)
//   -v                          the solver's progress (sweeps)
//   -d DIR                      after solving, dump each board's table to DIR/board-MxN.bin (dense:
//                               6 bits per white-to-move state; 5x5 is about 43 GB; table_verify.cpp
//                               checks a dump on its own)
//   -r DIR                      read the tables from DIR instead of solving (for the printout)
// Boards up to 25 points (the index has 2^points entries per black mask).
#include "wall_table.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

static bool verbose = false;
static const char *dumpDir = nullptr, *readDir = nullptr;

template <int M, int N>
static void solveBoard() {
    using T = BoardTable<M, N>;
    constexpr int C = M * N;
    auto t0 = std::chrono::steady_clock::now();
    auto tp   = std::make_unique<T>(); // freed after this board
    T &t      = *tp;
    t.verbose = verbose;
    const std::string file = std::string(dumpDir ? dumpDir : readDir ? readDir : ".") + "/board-" + std::to_string(M) + "x" +
                             std::to_string(N) + ".bin";
    typename T::SolveStats st;
    if (readDir) {
        if (!t.loadDense(file.c_str())) return;
    } else st = t.solve();
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    // Values as margins: level v = black wins at every threshold below v, i.e. margin >= v - C.
    auto lowerW = [&](unsigned long long b, unsigned long long w, int ko) { return T::regionMargin(t.W(b, w, ko)); };
    auto lowerB = [&](unsigned long long b, unsigned long long w, int ko) { return T::regionMargin(t.blackToMove(b, w, ko)); };
    // Black to move on (b, w): L = black's guaranteed margin; U = -(white's), white's being black's
    // in the swapped state (w, b), white to move.
    const int L = lowerB(0, 0, -1), U = -lowerW(0, 0, -1);
    printf("%dx%d  %2d points  L %+3d  U %+3d  %s   [%llu states, %d sweeps, %.1fs]\n", M, N, C, L, U,
           L == U ? ("value " + std::to_string(L)).c_str() : "(a gap: no forced win in between)", (unsigned long long)t.nStates,
           st.sweeps, secs);
    if (dumpDir && !readDir) {
        if (t.dumpDense(file.c_str())) printf("    dumped to %s\n", file.c_str());
        else printf("    *** the dump to %s FAILED ***\n", file.c_str());
    }
    // First moves: black plays x, then white is to move. L_x from the table; U_x = -(white's margin),
    // white's being black's after the swap: black to move, a white stone on x.
    std::vector<int> lo(C), up(C);
    bool any = false;
    for (int x = 0; x < C; x++) {
        const unsigned long long s = 1ULL << x;
        if (!T::legal(s, 0)) { lo[x] = up[x] = 999; continue; }
        lo[x] = lowerW(s, 0, -1), up[x] = -lowerB(0, s, -1), any = true;
    }
    if (!any || C == 1) return;
    printf("    first moves, L/U:\n");
    for (int r = 0; r < M; r++) {
        printf("     ");
        for (int c = 0; c < N; c++) {
            const int x = r * N + c;
            if (lo[x] == 999) printf("   ---  ");
            else if (lo[x] == up[x]) printf("   %+3d  ", lo[x]);
            else printf(" %+3d/%+-3d", lo[x], up[x]);
        }
        printf("\n");
    }
}

// Every board M x N with M <= N and at most 25 points, by name.
struct Entry {
    int m, n;
    void (*run)();
};
template <int M, int N>
static void add(std::vector<Entry> &v) {
    if constexpr (M <= N && M * N <= 25) v.push_back({M, N, &solveBoard<M, N>});
}
template <int M, int... Ns>
static void addRow(std::vector<Entry> &v, std::integer_sequence<int, Ns...>) {
    (add<M, Ns + 1>(v), ...);
}
template <int... Ms>
static std::vector<Entry> allBoards(std::integer_sequence<int, Ms...>) {
    std::vector<Entry> v;
    (addRow<Ms + 1>(v, std::make_integer_sequence<int, 25>{}), ...);
    return v;
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    const std::vector<Entry> boards = allBoards(std::make_integer_sequence<int, 5>{});
    std::vector<const Entry *> todo;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) verbose = true;
        else if (!strcmp(argv[i], "-d") && i + 1 < argc) dumpDir = argv[++i];
        else if (!strcmp(argv[i], "-r") && i + 1 < argc) readDir = argv[++i];
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) {
            const int maxC = atoi(argv[++i]);
            for (const Entry &e : boards)
                if (e.m * e.n <= maxC) todo.push_back(&e);
        } else {
            int m = 0, n = 0;
            if (sscanf(argv[i], "%dx%d", &m, &n) != 2) { fprintf(stderr, "bad board '%s' (e.g. 3x4)\n", argv[i]); return 2; }
            if (m > n) std::swap(m, n);
            const Entry *f = nullptr;
            for (const Entry &e : boards)
                if (e.m == m && e.n == n) f = &e;
            if (!f) { fprintf(stderr, "%dx%d: not a board of at most 25 points\n", m, n); return 2; }
            todo.push_back(f);
        }
    }
    if (todo.empty()) { fprintf(stderr, "usage: board_values [-v] [-d DIR | -r DIR] BOARD... | -m MAXPOINTS\n"); return 2; }
    printf("Markov rules (area scoring, no suicide, basic ko, a pass by the player behind without a ko ban ends\n"
           "the game). Black wins at every komi below L, white at every komi above U, black moves first.\n");
    for (const Entry *e : todo) e->run();
}
