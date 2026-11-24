// Checks a certificate (forward_solve -C) on its own: the prover wins the start position by a
// forced finite line against every defense, given the wall tables (each checked by table_verify).
//   g++ -std=c++20 -O3 -march=native -fopenmp -DRM=6 -DRN=6 -DKOMI=-3.5f cert_verify.cpp -o cv
//   ./cv CERT [-S MOVES] -T TABLE_OR_DIRECTORY ...
// -S: the start, as for forward_solve ("r,c" moves and "pass", separated by ';'); default the empty
// board. The board and komi are compiled in and must match the certificate's.
//
// Used from the production code: FastMarkov (moves, game ends, score, the overlay pi_S; checked
// against RefGameMarkov by test_fast_markov), and the tables as oracles only: a value per
// table-white-to-move state (WallTable::position, valueAt; checked by table_verify). The format, the keys,
// the check and the bounds are this file's own; the search and the production adjudicators play no part.
//
// The certificate: entries (key, rank). Every entry s must satisfy
//   rank 0:                        a bound says the prover wins s;
//   rank r >= 1, prover to move:   some move leads to a child of rank below r;
//   rank r >= 1, opponent to move: every move (the pass included) does;
// where a child's rank is 0 if the move ends the game as a prover win or a bound says the prover
// wins the child, r if the child is an entry of rank r, and none otherwise.
// The start must be an entry or decided by a bound.
// Then every entry is a forced finite win (induction on the rank; a cycle cannot satisfy this).
//
// The bounds, each in its own section (a plain-table certificate needs only the first); a position
// is decided if any placement of any bound proves it (each is a theorem on its own):
//   1. plain (proofs.md Theorem 1, Corollary 1'): a table along one side of the board;
//   2. split (Theorem C', Section 3.5): two ko-master tables on the two strips of a cut;
//   3. contract (Theorem C, Corollary C): a tier-0 and a tier-2 table joined by a contract stone.
#include "fast_markov.hpp"
#include "wall_table.hpp"
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

using u32  = uint32_t;
using u64  = unsigned long long;
using u128 = unsigned __int128;
constexpr int C = RM * RN;
using Game = FastMarkov<RM, RN, KOMI>;
using St   = Game::St;

// ============================================================================
// Keys: the canonical board in base 3 (cell row * RN + col: 1 black, 2 white; the smallest code over
// the board's symmetries, ties broken by the smallest image of the ko point), then
// key = (code * (C + 1) + (ko + 1)) * 2 + (player - 1) + 1. In 8 bytes when every key fits.
// ============================================================================
constexpr bool keyFits64() {
    u128 v = 2 * (C + 1);
    for (int i = 0; i < C; i++) v *= 3;
    return v + 1 < ((u128)1 << 64);
}
using Key = std::conditional_t<keyFits64(), u64, u128>;
constexpr int NSYM = RM == RN ? 8 : 4; // g & 1: rows reversed, g & 2: columns reversed, g & 4: transposed
static int img[8][C];
static Key p3[C];
static void buildKeys() {
    for (int i = 0; i < C; i++) p3[i] = i ? p3[i - 1] * 3 : 1;
    for (int g = 0; g < NSYM; g++)
        for (int i = 0; i < C; i++) {
            int r = i / RN, c = i % RN;
            if (g & 1) r = RM - 1 - r;
            if (g & 2) c = RN - 1 - c;
            if (g & 4) std::swap(r, c);
            img[g][i] = r * RN + c;
        }
}
static Key keyOf(const St &s) {
    Key best = 0;
    int bestKo = 0;
    for (int g = 0; g < NSYM; g++) {
        Key code = 0;
        for (u64 m = s.b; m; m &= m - 1) code += p3[img[g][std::countr_zero(m)]];
        for (u64 m = s.w; m; m &= m - 1) code += 2 * p3[img[g][std::countr_zero(m)]];
        const int k = s.ko < 0 ? -1 : img[g][s.ko];
        if (g == 0 || code < best || (code == best && k < bestKo)) best = code, bestKo = k;
    }
    return (best * (C + 1) + (Key)(bestKo + 1)) * 2 + (Key)(s.player - 1) + 1;
}
static St stateOfKey(Key key) {
    Key x = key - 1;
    St s{0, 0, -1, 1};
    s.player = (int)(x % 2) + 1, x /= 2;
    s.ko     = (int)(x % (C + 1)) - 1, x /= C + 1;
    for (int i = 0; i < C; i++, x /= 3) {
        if (x % 3 == 1) s.b |= 1ULL << i;
        if (x % 3 == 2) s.w |= 1ULL << i;
    }
    return s;
}

// ============================================================================
// The file (little-endian): a 56-byte header {"GOCERT1\0", u32 rows, cols, prover (1 black, 2 white),
// name length; float komi; u32 0; u64 entries, start key low, high}, the name (the adjudications the
// search used, as text), then the entries, sorted by key: 16-byte key, u32 rank.
// ============================================================================
struct Header { char magic[8]; u32 m, n, prover, nameLen; float komi; u32 zero; u64 count, rootLo, rootHi; };
struct __attribute__((packed)) FileRec { u64 lo, hi; u32 rank; };
struct __attribute__((packed)) Entry { Key key; u32 rank; };
static Header head;
static std::string certName;
static std::vector<Entry> entries;
static bool readCertificate(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return false; }
    bool ok = fread(&head, sizeof head, 1, f) == 1 && !memcmp(head.magic, "GOCERT1", 8);
    if (ok && (head.m != RM || head.n != RN || head.komi != KOMI || (head.prover != 1 && head.prover != 2))) {
        fprintf(stderr, "%s: a certificate for %ux%u komi %.1f, not %dx%d komi %.1f\n", path, head.m, head.n, head.komi, RM, RN, KOMI);
        fclose(f);
        return false;
    }
    certName.resize(ok ? head.nameLen : 0);
    ok = ok && fread(certName.data(), 1, head.nameLen, f) == head.nameLen;
    entries.resize(ok ? head.count : 0);
    std::vector<FileRec> buf(1 << 20);
    for (u64 i = 0, k; ok && i < head.count; i += k) {
        k  = std::min<u64>(head.count - i, buf.size());
        ok = fread(buf.data(), sizeof(FileRec), k, f) == k;
        for (u64 j = 0; ok && j < k; j++) {
            const u128 key = (u128)buf[j].hi << 64 | buf[j].lo;
            ok             = key == (Key)key; // else a key this board cannot have
            entries[i + j] = {(Key)key, buf[j].rank};
        }
    }
    fclose(f);
    if (!ok) fprintf(stderr, "%s: not a certificate, or truncated or damaged\n", path);
    return ok;
}
static long rankOf(Key k) { // -1: not an entry
    auto it = std::lower_bound(entries.begin(), entries.end(), k, [](const Entry &e, Key x) { return e.key < x; });
    return it != entries.end() && it->key == k ? (long)it->rank : -1;
}

// ============================================================================
// Tables, as oracles. The geometry is this file's own (as in table_verify.cpp): a TM x TN table has
// the region on rows 0 .. TM-3 and the wall row TM-2 (the row behind it is never played); the
// contract stone c is in column CT, on the region's last row (tier 0) or in the wall row (tier 2).
// Names: board... is the real board, black and white as in the game; table... is a table's board,
// where table black is the region player and table white the opponent. A bound is asked whether one
// board color (the prover) wins; that color plays table black (tableBlackColor: 1 black, 2 white).
// ============================================================================
struct Table {
    int tm, tn, ct, tier, rc; // rows, columns, contract column (-1: none), tier, region points
    bool km;                  // table white is ko master (contract tables and -DWALLKOMASTER=1 ones)
    u64 cfix;                 // the tier-0 contract stone (a region bit)
    virtual ~Table() = default;
    virtual bool load(const char *path) = 0;
    // The table state: the overlay pi_S of table black's and table white's stones (region bits) and
    // the ko (a region cell or -1), with the wall (and a tier-2 contract stone) added.
    virtual St view(u64 tableBlack, u64 tableWhite, int tableKo, bool tableBlackToMove) const = 0;
    // The level, table white to move: the stored value.
    virtual int W(u64 tableBlack, u64 tableWhite, int tableKo) const = 0;
    // The level, table black to move: the best stone, and the pass if `withPass` (-1: no stone, no pass).
    virtual int B(u64 tableBlack, u64 tableWhite, int tableKo, bool withPass) const = 0;
    int margin(int level) const { return level - rc; } // the region's margin
};
template <int TM, int TN, int CT, int TIER, int KM>
struct TableOf : Table {
    static constexpr int RC     = (TM - 2) * TN;
    static constexpr u64 CBIT   = CT < 0 ? 0 : 1ULL << ((TIER == 0 ? TM - 3 : TM - 2) * TN + CT);
    static constexpr u64 WALLM  = (((1ULL << TN) - 1) << ((TM - 2) * TN)) & ~CBIT;
    static constexpr u64 BWALL  = TIER == 2 ? CBIT : 0;
    static constexpr u64 REGION = (1ULL << RC) - 1;
    using T = WallTable<TM, TN, CT, TIER, (CT >= 0 ? -1 : KM)>;
    using G = FastMarkov<TM - 1, TN, 0.5f, WALLM, BWALL>; // the komi plays no part
    static_assert(T::RC == RC, "cert_verify: not the table's geometry");
    T t;
    TableOf() { tm = TM, tn = TN, ct = CT, tier = TIER, rc = RC, km = T::KOMASTER, cfix = TIER == 0 ? CBIT : 0, t.verbose = false; }
    bool load(const char *path) override { return t.load(path); }
    St view(u64 tableBlack, u64 tableWhite, int tableKo, bool tableBlackToMove) const override {
        const auto v = G::overlay({tableBlack | BWALL, tableWhite, tableKo, tableBlackToMove ? 1 : 2});
        return {v.b, v.w, v.ko, v.player};
    }
    int W(u64 tableBlack, u64 tableWhite, int tableKo) const override {
        if (km) tableKo = -1; // table white is ko master: a ko state is worth the board without the ko
        const u64 p = t.position((u32)(tableBlack & REGION), (u32)(tableWhite & REGION), tableKo);
        return p == T::NOWHERE ? 0 : t.valueAt(p);
    }
    int B(u64 tableBlack, u64 tableWhite, int tableKo, bool withPass) const override {
        int best = -1;
        if (withPass) { // table white to move, the ko gone; ends the game (at the board's level) if table black is behind
            best = W(tableBlack, tableWhite, -1);
            if (tableKo < 0)
                best = std::min(best, G::score(tableBlack, tableWhite) - std::popcount(tableBlack & ~REGION) + std::popcount(tableWhite & ~REGION) + RC);
        }
        G::template stones<1>(tableBlack, tableWhite, tableKo, [&](u64 nextBlack, u64 nextWhite, int nextKo) {
            best = std::max(best, W(nextBlack, nextWhite, nextKo));
            return true;
        });
        return best;
    }
};
// The table of width TN, TM0 <= tm <= TMMAX rows and region <= 30, for the header's (tm, ct, tier,
// km); nullptr: no such table fits the board.
template <int TN, int TMMAX, int TM = 3, int K = 0>
static Table *make(int tm, int ct, int tier, bool km) {
    if constexpr (TM > TMMAX || (TM - 2) * TN > MAX_REGION || TN < 2) return nullptr;
    else if (tm != TM) return make<TN, TMMAX, TM + 1>(tm, ct, tier, km);
    else if (ct < 0) return km ? (Table *)new TableOf<TM, TN, -1, 0, 1> : new TableOf<TM, TN, -1, 0, 0>;
    else if constexpr (K < (TN + 1) / 2) {
        if (ct != K) return make<TN, TMMAX, TM, K + 1>(tm, ct, tier, km);
        return tier == 0 ? (Table *)new TableOf<TM, TN, K, 0, 0> : new TableOf<TM, TN, K, 2, 0>;
    } else return nullptr;
}
static std::vector<std::unique_ptr<Table>> tables;
static bool loadTables(const std::vector<std::string> &paths) {
    std::vector<std::string> files;
    for (const std::string &p : paths) {
        if (!std::filesystem::is_directory(p)) { files.push_back(p); continue; }
        std::vector<std::string> in;
        for (auto &e : std::filesystem::directory_iterator(p))
            if (e.is_regular_file()) in.push_back(e.path().string());
        std::sort(in.begin(), in.end());
        files.insert(files.end(), in.begin(), in.end());
    }
    for (const std::string &file : files) {
        struct { char magic[8]; u32 m, n, bits, nt; u64 nAlive, nWords, nKoAlive, tag; } h{}; // WallTable::DumpHeader
        FILE *fp = fopen(file.c_str(), "rb");
        if (!fp) { perror(file.c_str()); return false; }
        const bool got = fread(&h, sizeof h, 1, fp) == 1 && !memcmp(h.magic, "WALLPAK1", 8);
        fclose(fp);
        // The tag: contract column + 1 | (tier + 1) << 8, painted << 16, ko master << 17, full board << 18.
        if (!got || !(h.tag >> 16 & 1) || (h.tag >> 18 & 1)) { printf("  (%s: not a painted wall table, skipped)\n", file.c_str()); continue; }
        const int tm = (int)h.m, tn = (int)h.n, ct = h.tag & 0xffff ? (int)(h.tag & 255) - 1 : -1;
        const int tier = ct >= 0 ? (int)(h.tag >> 8 & 255) - 1 : 0;
        const bool km  = h.tag >> 17 & 1;
        Table *t       = tn == RN ? make<RN, RM + 1>(tm, ct, tier, km) : tn == RM ? make<RM, RN + 1>(tm, ct, tier, km) : nullptr;
        if (!t) { printf("  (%s: a %dx%d table, fits no side or cut of the board: skipped)\n", file.c_str(), tm, tn); continue; }
        tables.emplace_back(t);
        if (!t->load(file.c_str())) { fprintf(stderr, "%s: cannot read the table\n", file.c_str()); return false; }
        printf("  table %s: %dx%d%s\n", file.c_str(), tm, tn, ct < 0 ? (km ? ", ko master" : "") : tier == 0 ? ", contract tier 0" : ", contract tier 2");
    }
    return true;
}
static const Table *findTable(int tm, int tn, int ct, int tier, bool km) {
    for (auto &t : tables)
        if (t->tm == tm && t->tn == tn && t->ct == ct && (ct < 0 ? t->km == km : t->tier == tier)) return t.get();
    return nullptr;
}

// A strip: the `depth` lines of the board next to one edge, read as a table's region. The lines are
// board rows (byColumns false: every line has RN cells) or board columns (byColumns true: RM cells).
//   edge 0: the strip starts at board row 0 (or column 0); edge 1: at row RM-1 (or column RN-1).
//   Table row r is the r-th line from that edge (r = 0 on the edge, then inwards).
//   Table column j is cell j along the line (mirror: counted from the line's other end).
// So a table's region always faces the board's edge with its row 0, and its wall row lies on the
// line just past the strip (or just beyond the board).
struct Strip {
    std::vector<int> cell; // table region cell (row-major, as the table numbers them) -> board cell
    // The strip of `board` as table region bits: the stones of the board color tableBlackColor become
    // table black, the other color's table white; the ko becomes a table region cell (-1: none, or
    // not in the strip).
    void read(const St &board, int tableBlackColor, u64 &tableBlack, u64 &tableWhite, int &tableKo) const {
        const u64 boardBlack = board.b, boardWhite = board.w;
        const u64 toBlack = tableBlackColor == 1 ? boardBlack : boardWhite, toWhite = tableBlackColor == 1 ? boardWhite : boardBlack;
        tableBlack = tableWhite = 0, tableKo = -1;
        for (int t = 0; t < (int)cell.size(); t++) {
            tableBlack |= (toBlack >> cell[t] & 1) << t, tableWhite |= (toWhite >> cell[t] & 1) << t;
            if (cell[t] == board.ko) tableKo = t;
        }
    }
};
static Strip strip(bool byColumns, int edge, int depth, bool mirror) {
    const int nLines  = byColumns ? RN : RM; // lines from edge 0 to edge 1
    const int lineLen = byColumns ? RM : RN; // cells per line: the table's width
    Strip s;
    for (int r = 0; r < depth; r++)
        for (int j = 0; j < lineLen; j++) {
            const int line = edge == 0 ? r : nLines - 1 - r;  // which board row (or column)
            const int pos  = mirror ? lineLen - 1 - j : j;    // which cell along it
            s.cell.push_back(byColumns ? pos * RN + line : line * RN + pos);
        }
    return s;
}

// ============================================================================
// 1. Plain bound (Theorem 1, Corollary 1'). A plain table (not ko master) along a side of the board:
// its region is the side's first TM-2 rows, the wall the next row (on the board, or just beyond it),
// every other point is outside. For table black (the prover):
//     real margin  >=  table margin  -  (points outside the region)
// with the stored value (table white to move) or one ply of maximum, pass included (table black to move).
// ============================================================================
struct Plain { const Table *t; Strip s; };
static std::vector<Plain> plains;
static void placePlain() {
    for (auto &t : tables)
        for (int byColumns = 0; byColumns < 2; byColumns++) {
            const int nLines = byColumns ? RN : RM, lineLen = byColumns ? RM : RN;
            if (t->ct < 0 && !t->km && t->tn == lineLen && t->tm <= nLines + 1)
                for (int edge = 0; edge < 2; edge++) plains.push_back({t.get(), strip(byColumns, edge, t->tm - 2, false)});
        }
}
static bool plainWins(const St &board, int tableBlackColor, float target) {
    const bool tableBlackToMove = board.player == tableBlackColor;
    for (const Plain &p : plains) {
        u64 tableBlack, tableWhite;
        int tableKo;
        p.s.read(board, tableBlackColor, tableBlack, tableWhite, tableKo);
        const St table  = p.t->view(tableBlack, tableWhite, tableKo, tableBlackToMove);
        const int level = tableBlackToMove ? p.t->B(table.b, table.w, table.ko, true) : p.t->W(table.b, table.w, table.ko);
        if (p.t->margin(level) - (C - p.t->rc) > target) return true;
    }
    return false;
}

// ============================================================================
// 2. Split bound (Theorem C'). A cut of the board's lines into strip A (the RA lines at one edge) and
// strip B (the other RB lines, from the opposite edge), each read by a ko-master plain table of its
// own size, the other strip as its wall:
//     real margin  >=  A margin + B margin                       (table white to move)
//     real margin  >=  that after one stone in A or in B, no pass (table black to move)
// ============================================================================
struct Cut { const Table *a, *b; Strip sa, sb; };
static std::vector<Cut> splits;
static void placeSplits() {
    for (int byColumns = 0; byColumns < 2; byColumns++) {
        const int nLines = byColumns ? RN : RM, lineLen = byColumns ? RM : RN;
        for (int ra = 1; ra < nLines; ra++) {
            const int rb   = nLines - ra;
            const Table *a = findTable(ra + 2, lineLen, -1, 0, true), *b = findTable(rb + 2, lineLen, -1, 0, true);
            if (a && b)
                for (int edge = 0; edge < (ra == rb ? 1 : 2); edge++) // A at this edge, B at the other; equal halves: one way
                    splits.push_back({a, b, strip(byColumns, edge, ra, false), strip(byColumns, 1 - edge, rb, false)});
        }
    }
}
// Also the contract bound (section 3) with `contract`: c must be table black's stone and stay so in
// A's overlay, and A's bottom (c lost) decides nothing.
static bool cutWins(const Cut &k, const St &board, int tableBlackColor, float target, bool contract) {
    u64 blackA, whiteA, blackB, whiteB; // table black's and table white's stones, in strip A and in strip B
    int koA, koB;
    k.sa.read(board, tableBlackColor, blackA, whiteA, koA);
    k.sb.read(board, tableBlackColor, blackB, whiteB, koB);
    if (contract && !(blackA & k.a->cfix)) return false; // c is not table black's
    const bool tableBlackToMove = board.player == tableBlackColor;
    const St tableA = k.a->view(blackA, whiteA, koA, tableBlackToMove), tableB = k.b->view(blackB, whiteB, koB, tableBlackToMove);
    if (contract && !(tableA.b & k.a->cfix)) return false; // c's chain lived only off B: painted
    const int bottom = contract ? 0 : -1;                    // A's levels above this decide
    if (!tableBlackToMove) {
        const int levelA = k.a->W(tableA.b, tableA.w, tableA.ko);
        return levelA > bottom && k.a->margin(levelA) + k.b->margin(k.b->W(tableB.b, tableB.w, tableB.ko)) > target;
    }
    // Table black to move: a stone in A (B has no ko then), or one in B (A has none then).
    const int stoneA = k.a->B(tableA.b, tableA.w, tableA.ko, false);
    if (stoneA > bottom && k.a->margin(stoneA) + k.b->margin(k.b->W(tableB.b, tableB.w, -1)) > target) return true;
    const int levelA0 = k.a->W(tableA.b, tableA.w, -1), stoneB = k.b->B(tableB.b, tableB.w, tableB.ko, false);
    return levelA0 > bottom && stoneB >= 0 && k.a->margin(levelA0) + k.b->margin(stoneB) > target;
}

// ============================================================================
// 3. Contract bound (Theorem C, Corollary C). A cut into strip A (tier-0 table: the contract stone c
// on A's row next to B, in column k) and strip B (tier-2 table: c in B's wall); cutWins with `contract`.
// ============================================================================
static std::vector<Cut> contracts;
static void placeContracts() {
    for (int byColumns = 0; byColumns < 2; byColumns++) {
        const int nLines = byColumns ? RN : RM, lineLen = byColumns ? RM : RN;
        for (int ra = 1; ra < nLines; ra++)
            for (int k = 0; k < (lineLen + 1) / 2; k++) {
                const int rb   = nLines - ra;
                const Table *a = findTable(ra + 2, lineLen, k, 0, true), *b = findTable(rb + 2, lineLen, k, 2, true);
                if (a && b)
                    for (int edge = 0; edge < 2; edge++) // A at this edge, B at the other
                        for (int mirror = 0; mirror < (2 * k == lineLen - 1 ? 1 : 2); mirror++) // c at cell k, or lineLen-1-k
                            contracts.push_back({a, b, strip(byColumns, edge, ra, mirror), strip(byColumns, 1 - edge, rb, mirror)});
            }
    }
}

// The prover's color wins `board` by some placement of some bound: board black's margin above
// komi, board white's above -komi.
static int prover;
static bool decided(const St &board) {
    const float target = prover == 1 ? KOMI : -KOMI;
    if (plainWins(board, prover, target)) return true;
    for (const Cut &k : splits)
        if (cutWins(k, board, prover, target, false)) return true;
    for (const Cut &k : contracts)
        if (cutWins(k, board, prover, target, true)) return true;
    return false;
}

// ============================================================================
// The check.
// ============================================================================
int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    const char *certPath = nullptr;
    std::vector<std::string> tablePaths;
    std::vector<int> startMoves;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-T") && i + 1 < argc) tablePaths.push_back(argv[++i]);
        else if (!strcmp(argv[i], "-S") && i + 1 < argc)
            for (char *tok = strtok(argv[++i], " ;"); tok; tok = strtok(nullptr, " ;")) {
                int r, c;
                if (!strcmp(tok, "pass")) startMoves.push_back(-1);
                else if (sscanf(tok, "%d,%d", &r, &c) == 2 && r >= 0 && r < RM && c >= 0 && c < RN) startMoves.push_back(r * RN + c);
                else { fprintf(stderr, "-S: bad move '%s'\n", tok); return 2; }
            }
        else if (!certPath && argv[i][0] != '-') certPath = argv[i];
        else { certPath = nullptr; break; }
    }
    if (!certPath) { fprintf(stderr, "usage: %s CERT [-S MOVES] [-T TABLE_OR_DIRECTORY]...\n", argv[0]); return 2; }
    const auto t0 = std::chrono::steady_clock::now();
    auto secs     = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    buildKeys();

    St start{0, 0, -1, 1};
    for (int mv : startMoves) {
        bool found = false;
        Game::moves(start, [&](int m, PlayResult r, const St &c) {
            if (m == mv && r == OTHER) start = c, found = true;
            return !found;
        });
        if (!found) { fprintf(stderr, "-S: an illegal move, or one that ends the game\n"); return 2; }
    }
    if (!readCertificate(certPath)) return 1;
    prover = (int)head.prover;
    printf("%dx%d komi %.1f: %s wins (certificate %s, %llu entries; written with: %s)\n", RM, RN, KOMI,
           prover == 1 ? "black" : "white", certPath, head.count, certName.c_str());
    if (!loadTables(tablePaths)) return 1;
    placePlain(), placeSplits(), placeContracts();
    printf("  placements: %zu plain, %zu split, %zu contract [%.0fs]\n", plains.size(), splits.size(), contracts.size(), secs());

    u64 bad = 0;
    for (u64 i = 1; i < entries.size() && !bad; i++)
        if (!(entries[i - 1].key < entries[i].key)) bad++, printf("  *** entries %llu and %llu: not in increasing key order\n", i - 1, i);

    // Every entry.
    const int win  = prover == 1 ? WIN : LOSS; // the game's results are board black's
    auto childRank = [&](const St &child, PlayResult r) -> long { // -1: none
        if (r != OTHER) return r == win ? 0 : -1;
        const long rk = rankOf(keyOf(child));
        return rk >= 0 ? rk : decided(child) ? 0 : -1;
    };
    std::atomic<u64> failures{0}, done{0};
#pragma omp parallel for schedule(dynamic, 1024)
    for (u64 i = 0; i < entries.size(); i++) {
        const long rk = entries[i].rank;
        const St board = stateOfKey(entries[i].key);
        bool ok        = keyOf(board) == entries[i].key; // a position, in its canonical form
        if (ok && rk == 0) ok = decided(board);
        else if (ok) {
            const bool proverToMove = board.player == prover;
            bool some = false, all = true;
            Game::moves(board, [&](int, PlayResult r, const St &child) {
                const long v    = childRank(child, r);
                const bool good = v >= 0 && v < rk;
                some = some || good, all = all && good;
                return proverToMove ? !some : all;
            });
            ok = proverToMove ? some : all;
        }
        if (!ok && failures++ < 10)
            printf("  *** entry %llu (rank %ld) fails: %s to move\n%s", i, rk, board.player == 1 ? "black" : "white", Game::text(board).c_str());
        if (++done % (1ULL << 26) == 0) printf("    checked %llu of %llu entries [%.0fs]\n", (u64)done, head.count, secs());
    }
    bad += failures;

    // The start: the certificate's own, and an entry or decided.
    const Key root = (Key)((u128)head.rootHi << 64 | head.rootLo), sk = keyOf(start);
    printf("  start (%s):\n%s", startMoves.empty() ? "the empty board" : "after -S", Game::text(start).c_str());
    if (sk != root) bad++, printf("  *** the certificate is for another start position:\n%s", Game::text(stateOfKey(root)).c_str());
    else if (rankOf(sk) < 0 && !decided(start)) bad++, printf("  *** the start is neither an entry nor decided by a bound\n");

    printf("%s: %llu failures [%.0fs]\n", bad ? "*** INVALID ***" : "VALID", bad, secs());
    if (!bad) printf("  (%s wins at komi %.1f by a forced finite line, given the tables)\n", prover == 1 ? "black" : "white", KOMI);
    return bad ? 1 : 0;
}
