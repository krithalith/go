#pragma once
// The wall-table adjudications of an M x N board at one komi, from table files (forward_solve -T,
// certificate_line -T). Every file's header says what it is and where it goes:
//   plain (wall_bound.hpp), on every side it fits, both colours: a TM x TN table fits a side of
//   length TN when its region (TM - 2 rows) leaves at least one row outside: rows beyond the wall
//   (TM < depth), the wall exactly (TM = depth), or an overhanging wall (TM = depth + 1);
//   two-strip (split_bound.hpp): two KO-MASTER plain tables (wall_table -DWALLKOMASTER=1) whose
//   regions are the two strips of a cut, both colours (ko-master tables are used only here, never
//   as single plain tables);
//   contract (contract_bound.hpp): a tier-0 strip and a tier-2 strip covering the board, joined by
//   a contract stone. A cut is used when all its tables (both tiers, every contract column;
//   make_contract_tables.sh) are there.
// Tables for other boards, and incomplete cuts, are skipped with a note, so one directory can hold
// the tables of every board. Asked in order: plain (largest regions first), two-strip, contract
// (deepest tier-0 strips first).
#include "forward_solve.hpp"
#include "wall_bound.hpp"
#include "contract_bound.hpp"
#include "split_bound.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

template <int BM, int BN, float BKOMI>
struct TableAdjudicators {
    using F  = ForwardSolve<BM, BN, BKOMI>;
    using St = typename F::St;

    // One adjudication; counts its decisions.
    struct Adjudicator {
        std::string name;
        std::function<int(const St &)> decide;          // +1 black wins, -1 white wins, 0 unknown
        std::function<int(const St &, float)> decideAt; // the same at another komi (the tables hold every komi)
        std::function<std::string(const St &)> explain; // cuts: the placement that decides
        std::atomic<unsigned long long> decided{0};
    };
    std::deque<Adjudicator> adj;
    bool verbose = true; // the notes on what is loaded and skipped

    // The first adjudication that decides s (+1 / -1), or 0 (counted in its `decided`); *who gets
    // its name (and placement).
    int decide(const St &s, std::string *who = nullptr) {
        for (Adjudicator &a : adj)
            if (int r = a.decide(s)) {
                a.decided.fetch_add(1, std::memory_order_relaxed);
                if (who) *who = a.name + (a.explain ? "\n" + a.explain(s) : "");
                return r;
            }
        return 0;
    }
    // The same at another komi; *who gets the name.
    int decideAt(const St &s, float komi, std::string *who = nullptr) {
        for (Adjudicator &a : adj)
            if (int r = a.decideAt(s, komi)) {
                if (who) *who = a.name;
                return r;
            }
        return 0;
    }
    std::string names() const {
        std::string n;
        for (const Adjudicator &a : adj) n += (n.empty() ? "" : " + ") + a.name;
        return n;
    }

    // Reads the tables (files or directories). False on an error (said so).
    bool load(const std::vector<std::string> &tablePaths) {
        struct PlainFile {
            int tm, tn, km;
            std::string file;
        };
        std::vector<PlainFile> plainFiles;
        Files contractFiles;
        std::vector<std::string> files;
        for (const std::string &p : tablePaths) {
            if (std::filesystem::is_directory(p)) {
                std::vector<std::string> in;
                for (auto &e : std::filesystem::directory_iterator(p))
                    if (e.is_regular_file()) in.push_back(e.path().string());
                std::sort(in.begin(), in.end());
                files.insert(files.end(), in.begin(), in.end());
            } else files.push_back(p);
        }
        for (const std::string &file : files) {
            typename WallTable<3, 3>::DumpHeader h{}; // the same header for every table
            FILE *fp = fopen(file.c_str(), "rb");
            if (!fp) { perror(file.c_str()); return false; }
            bool got = fread(&h, sizeof h, 1, fp) == 1 && !memcmp(h.magic, "WALLPAK1", 8);
            fclose(fp);
            if (!got) { note("  (%s: not a wall table, skipped)\n", file.c_str()); continue; }
            const int tm = (int)h.m, tn = (int)h.n;
            if (!(h.tag >> 16 & 1)) { // an unpainted table (from before painting): not provable
                note("  (%s: an unpainted table, skipped)\n", file.c_str());
                continue;
            }
            if (h.tag & 0xffff) { // contract tag: (column + 1) | (tier + 1) << 8
                auto key = std::make_tuple(tm, tn, (int)(h.tag & 255) - 1, (int)(h.tag >> 8 & 255) - 1);
                if (contractFiles.count(key)) { fprintf(stderr, "%s: the same table as %s\n", file.c_str(), contractFiles[key].c_str()); return false; }
                contractFiles[key] = file;
                continue;
            }
            const int km    = (int)(h.tag >> 17 & 1);
            const bool fits = tm >= 3 && (tm - 2) * tn <= MAX_REGION && ((tn == BN && tm <= BM + 1) || (tn == BM && tm <= BN + 1));
            if (!fits) { note("  (%s: a %dx%d table fits no side of a %dx%d board, skipped)\n", file.c_str(), tm, tn, BM, BN); continue; }
            for (const PlainFile &q : plainFiles)
                if (q.tm == tm && q.tn == tn && q.km == km) { fprintf(stderr, "%s: the same table as %s\n", file.c_str(), q.file.c_str()); return false; }
            plainFiles.push_back({tm, tn, km, file});
        }
        // Plain tables: the largest regions first.
        std::stable_sort(plainFiles.begin(), plainFiles.end(), [](const PlainFile &x, const PlainFile &y) {
            return (x.tm - 2) * x.tn > (y.tm - 2) * y.tn;
        });
        for (const PlainFile &q : plainFiles) {
            bool ok = false, found;
            if (q.tn == BN) found = q.km ? plainOfSize<BN, 1>(q.tm, q.file, ok, std::make_integer_sequence<int, BM - 1>{})
                                         : plainOfSize<BN, 0>(q.tm, q.file, ok, std::make_integer_sequence<int, BM - 1>{});
            else found = q.km ? plainOfSize<BM, 1>(q.tm, q.file, ok, std::make_integer_sequence<int, BN - 1>{})
                              : plainOfSize<BM, 0>(q.tm, q.file, ok, std::make_integer_sequence<int, BN - 1>{});
            if (!found || !ok) { fprintf(stderr, "%s: could not use this table\n", q.file.c_str()); return false; }
        }
        // Two-strip cuts, from the ko-master plain tables.
        addSplits<false>(std::make_integer_sequence<int, BM - 1>{});
        if constexpr (BM != BN) addSplits<true>(std::make_integer_sequence<int, BN - 1>{});
        // Contract cuts: the deepest tier-0 strips first.
        std::set<std::tuple<int, int, int, int>> usedContract;
        if (!contractFiles.empty()) {
            bool ok = addCuts<false>(contractFiles, usedContract, std::make_integer_sequence<int, BM - 1>{});
            if constexpr (BM != BN) ok = addCuts<true>(contractFiles, usedContract, std::make_integer_sequence<int, BN - 1>{}) && ok;
            for (auto &[key, file] : contractFiles)
                if (!usedContract.count(key)) note("  (%s: in no cut of a %dx%d board, skipped)\n", file.c_str(), BM, BN);
            if (!ok) return false;
        }
        return true;
    }

private:
    template <class... A>
    void note(const char *fmt, A... a) const {
        if (verbose) printf(fmt, a...);
    }

    // The contract cuts this board can have: every tier-0 depth across the rows and (non-square)
    // across the columns whose strips fit a table. A cut is used when all its tables were given.
    using Files = std::map<std::tuple<int, int, int, int>, std::string>; // (rows, cols, column, tier) -> path
    template <bool COLS, int... k>
    bool addCuts(const Files &files, std::set<std::tuple<int, int, int, int>> &used, std::integer_sequence<int, k...>) {
        constexpr int D = COLS ? BN : BM, W = COLS ? BM : BN;
        bool ok  = true;
        auto one = [&]<int RA>() {
            if constexpr (RA * W <= MAX_REGION && (D - RA) * W <= MAX_REGION && W >= 3) {
                using CB  = ContractBound<BM, BN, RA, BKOMI, COLS>;
                auto need = CB::needed();
                std::vector<std::tuple<int, int, int, int>> missing;
                for (auto &t : need)
                    if (!files.count(t)) missing.push_back(t);
                if (missing.size() == need.size()) return; // not asked for
                for (auto &t : need) used.insert(t);
                if (!missing.empty()) { // part of a cut: not used, said so
                    if (verbose) {
                        printf("  (contract cut %s not used: missing", CB::name().c_str());
                        for (auto [m, n, c, t] : missing) printf(" %dx%d c%d tier %d;", m, n, c, t);
                        printf(" make_contract_tables.sh makes them)\n");
                    }
                    return;
                }
                auto t0  = std::chrono::steady_clock::now();
                auto *cb = new CB; // lives as long as the program
                if (!cb->load(files)) { ok = false; return; }
                note("  contract cut %s (%s): %zu placements, %.1f MB [%.1fs]\n", CB::name().c_str(),
                     COLS ? "across the columns" : "across the rows", cb->placements(), cb->bytes() / 1e6,
                     std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
                adj.emplace_back();
                adj.back().name    = "contract " + CB::name();
                adj.back().decide   = [cb](const St &s) { return cb->decide(s); };
                adj.back().decideAt = [cb](const St &s, float komi) { return cb->decide(s, nullptr, komi); };
                adj.back().explain = [cb](const St &s) { std::string w; cb->decide(s, &w); return w; };
            }
        };
        (one.template operator()<D - 1 - k>(), ...); // the deepest tier-0 strip first
        return ok;
    }

    // Plain tables (wall_bound.hpp) of every size that fits a side of the board: a TM x TN table
    // with TN the side's length and 3 <= TM <= depth + 1 (rows beyond the wall, the wall exactly,
    // or an overhanging wall). Every size that could fit is compiled (region at most MAX_REGION points); a
    // file picks its own at run time. Ko-master plain tables are for the two-strip cuts only: on
    // its own a table is at its best without ko master.
    std::map<std::tuple<int, int, int>, const void *> plainTables; // (rows, cols, ko master) -> WallTable

    template <int TM, int TN, int KM>
    bool addPlainSized(const std::string &file) {
        if constexpr (TM >= 3 && (TM - 2) * TN <= MAX_REGION) {
            using WB = WallBound<TM, TN, BM, BN, BKOMI, KM>;
            auto *wb = new WB; // lives as long as the program
            if (!wb->init(file.c_str(), verbose)) return false;
            plainTables[{TM, TN, KM}] = &wb->tbl;
            if (KM) return true; // ko master: for the two-strip cuts only
            char name[80];
            snprintf(name, sizeof name, "plain %dx%d", TM, TN);
            adj.emplace_back();
            adj.back().name   = name;
            adj.back().decide   = [wb](const St &s) { return wb->decide(s); };
            adj.back().decideAt = [wb](const St &s, float komi) { return wb->decide(s, komi); };
            return true;
        } else {
            (void)file;
            return false;
        }
    }
    // The table of tm rows (TN columns): ok = loaded. Returns whether a compiled size matched.
    template <int TN, int KM, int... i>
    bool plainOfSize(int tm, const std::string &file, bool &ok, std::integer_sequence<int, i...>) {
        bool found = false;
        ((!found && tm == i + 3 && (i + 1) * TN <= MAX_REGION ? (found = true, ok = addPlainSized<i + 3, TN, KM>(file)) : false), ...);
        return found;
    }

    // Two-strip cuts (split_bound.hpp): every split whose two strip tables, ko-master plain, were given.
    template <bool COLS, int... k>
    void addSplits(std::integer_sequence<int, k...>) {
        constexpr int D = COLS ? BN : BM, W = COLS ? BM : BN;
        auto one = [&]<int RA>() {
            constexpr int RB = D - RA;
            if constexpr (RA >= 1 && RB >= RA && RA * W <= MAX_REGION && RB * W <= MAX_REGION && W >= 3) {
                auto ia = plainTables.find({RA + 2, W, 1}), ib = plainTables.find({RB + 2, W, 1});
                if (ia == plainTables.end() || ib == plainTables.end()) return;
                using SB = SplitBound<BM, BN, RA, BKOMI, COLS>;
                auto *sb = new SB((const typename SB::TA *)ia->second, (const typename SB::TB *)ib->second);
                note("  two-strip cut %s (%s): %zu placements\n", SB::name().c_str(), COLS ? "across the columns" : "across the rows",
                     sb->placements());
                adj.emplace_back();
                adj.back().name    = "split " + SB::name();
                adj.back().decide   = [sb](const St &s) { return sb->decide(s); };
                adj.back().decideAt = [sb](const St &s, float komi) { return sb->decide(s, nullptr, komi); };
                adj.back().explain = [sb](const St &s) { std::string w; sb->decide(s, &w); return w; };
            }
        };
        (one.template operator()<k + 1>(), ...);
    }
};
