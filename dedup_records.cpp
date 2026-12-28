// Sorts and deduplicates a proof records file (forward_solve -C, FILE.cert.proofs) on disk, for
// records too large to sort in memory. The output is what certificate.hpp's Ranks::load makes of
// the input in memory: the records sorted by key, each key once, with its least rank. Feed it to
// forward_solve -E as usual (its own sort then finds the work already done).
//   g++ -std=c++20 -O3 -march=native -fopenmp dedup_records.cpp -o dedup_records
//   ./dedup_records IN.proofs OUT.proofs TMPDIR [-g CHUNK_GB] [-w] [-k]
// IN is only read. The sorted chunks go to TMPDIR (at most the size of IN; they are removed at the
// end unless -k), then OUT is merged from them: TMPDIR and OUT can be on another disk than IN.
// -g: the memory per chunk (default 48 GB; the sort needs about that much RAM).
// -w: 20-byte records (128-bit keys: boards of more than 36 points); default 12 bytes.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <parallel/algorithm>
#include <queue>
#include <string>
#include <vector>

using u32 = uint32_t;
using u64 = unsigned long long;
template <class Key> struct __attribute__((packed)) Rec { Key key; u32 rank; };
template <class Key> static bool less(const Rec<Key> &a, const Rec<Key> &b) { return a.key < b.key || (a.key == b.key && a.rank < b.rank); }

static auto t0 = std::chrono::steady_clock::now();
static double secs() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); }

// A sorted run on disk, read through a buffer.
template <class Key> struct Run {
    FILE *f = nullptr;
    std::vector<Rec<Key>> buf;
    size_t pos = 0, len = 0;
    bool next(Rec<Key> &r) {
        if (pos == len) {
            len = fread(buf.data(), sizeof(Rec<Key>), buf.size(), f), pos = 0;
            if (len == 0) return false;
        }
        r = buf[pos++];
        return true;
    }
};

template <class Key> static int dedup(const char *in, const char *out, const std::string &tmp, double chunkGB, bool keep) {
    using R = Rec<Key>;
    FILE *f = fopen(in, "rb");
    if (!f) { perror(in); return 1; }
    const u64 bytes = std::filesystem::file_size(in);
    if (bytes % sizeof(R)) { fprintf(stderr, "%s: not a whole number of %zu-byte records (-w for 20-byte records)\n", in, sizeof(R)); return 1; }
    const u64 total = bytes / sizeof(R), per = std::max<u64>(1, (u64)(chunkGB * 1e9 / sizeof(R)));
    printf("%s: %llu records of %zu bytes, chunks of %llu records [%.0fs]\n", in, total, sizeof(R), per, secs());

    // 1. Sorted, deduplicated chunks.
    std::vector<std::string> runs;
    std::vector<R> v;
    u64 kept = 0;
    for (u64 done = 0; done < total;) {
        const u64 n = std::min(per, total - done);
        v.resize(n);
        if (fread(v.data(), sizeof(R), n, f) != n) { fprintf(stderr, "%s: read failed\n", in); return 1; }
        __gnu_parallel::sort(v.begin(), v.end(), less<Key>, __gnu_parallel::balanced_quicksort_tag());
        v.erase(std::unique(v.begin(), v.end(), [](const R &a, const R &b) { return a.key == b.key; }), v.end());
        const std::string path = tmp + "/dedup-run-" + std::to_string(runs.size()) + ".tmp";
        FILE *g = fopen(path.c_str(), "wb");
        if (!g || fwrite(v.data(), sizeof(R), v.size(), g) != v.size() || fclose(g) != 0) { perror(path.c_str()); return 1; }
        runs.push_back(path), done += n, kept += v.size();
        printf("  chunk %zu: %llu records, %zu distinct [%.0fs]\n", runs.size(), n, v.size(), secs());
    }
    fclose(f);
    std::vector<R>().swap(v);

    // 2. Merge, keeping the least rank of each key (equal keys come out in rank order).
    std::vector<Run<Key>> rs(runs.size());
    for (size_t i = 0; i < runs.size(); i++) {
        rs[i].f = fopen(runs[i].c_str(), "rb");
        if (!rs[i].f) { perror(runs[i].c_str()); return 1; }
        rs[i].buf.resize(1 << 22);
    }
    auto cmp = [](const std::pair<R, size_t> &a, const std::pair<R, size_t> &b) { return less<Key>(b.first, a.first); };
    std::priority_queue<std::pair<R, size_t>, std::vector<std::pair<R, size_t>>, decltype(cmp)> heap(cmp);
    for (size_t i = 0; i < rs.size(); i++) {
        R r;
        if (rs[i].next(r)) heap.push({r, i});
    }
    FILE *o = fopen(out, "wb");
    if (!o) { perror(out); return 1; }
    std::vector<R> ob;
    ob.reserve(1 << 22);
    u64 written = 0;
    bool any = false, ok = true;
    Key last{};
    while (!heap.empty() && ok) {
        auto [r, i] = heap.top();
        heap.pop();
        if (!any || r.key != last) {
            ob.push_back(r), last = r.key, any = true;
            if (ob.size() == ob.capacity()) {
                ok = fwrite(ob.data(), sizeof(R), ob.size(), o) == ob.size(), written += ob.size(), ob.clear();
                if (written % (1ULL << 28) < (1ULL << 22)) printf("  merged: %llu distinct written [%.0fs]\n", written, secs());
            }
        }
        R nr;
        if (rs[i].next(nr)) heap.push({nr, i});
    }
    if (ok) ok = fwrite(ob.data(), sizeof(R), ob.size(), o) == ob.size(), written += ob.size();
    if (fclose(o) != 0 || !ok) { perror(out); return 1; }
    for (auto &r : rs) fclose(r.f);
    if (!keep)
        for (auto &p : runs) std::filesystem::remove(p);
    printf("%s: %llu records in, %llu distinct out (%.2f per position), %s [%.0fs]\n", out, total, written, (double)total / std::max<u64>(written, 1),
           keep ? "chunks kept" : "chunks removed", secs());
    return 0;
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    std::vector<const char *> pos;
    double gb = 48;
    bool wide = false, keep = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-g") && i + 1 < argc) gb = atof(argv[++i]);
        else if (!strcmp(argv[i], "-w")) wide = true;
        else if (!strcmp(argv[i], "-k")) keep = true;
        else pos.push_back(argv[i]);
    }
    if (pos.size() != 3 || gb <= 0) { fprintf(stderr, "usage: %s IN.proofs OUT.proofs TMPDIR [-g CHUNK_GB] [-w] [-k]\n", argv[0]); return 2; }
    return wide ? dedup<unsigned __int128>(pos[0], pos[1], pos[2], gb, keep) : dedup<u64>(pos[0], pos[1], pos[2], gb, keep);
}
