#pragma once
// Big arrays for random access: ask the kernel for transparent huge pages (2 MB), which saves most
// TLB misses on tables of many GB. Only a hint: without THP (or with it off) nothing changes. With
// THP set to "madvise" this is what turns it on; with "always" it is on anyway.
//   bigAlloc: 64-byte aligned (2 MB aligned when big), zeroed, huge pages asked for; free with std::free.
//   The advice is given before the memory is first touched, so the kernel can back it with huge
//   pages from the start.
#include <sys/mman.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

inline void adviseHuge(const void *p, size_t bytes) {
#ifdef MADV_HUGEPAGE
    const uintptr_t page = 4096, s = ((uintptr_t)p + page - 1) & ~(page - 1), e = ((uintptr_t)p + bytes) & ~(page - 1);
    if (e > s) madvise((void *)s, e - s, MADV_HUGEPAGE);
#else
    (void)p, (void)bytes;
#endif
}

inline void *bigAlloc(size_t bytes, bool zero = true) {
    const size_t align = bytes >= ((size_t)1 << 21) ? ((size_t)1 << 21) : 64;
    bytes = (bytes + align - 1) / align * align;
    if (!bytes) bytes = align;
    void *p = std::aligned_alloc(align, bytes);
    if (!p) { perror("bigAlloc"); std::abort(); }
    adviseHuge(p, bytes);
    if (zero) std::memset(p, 0, bytes);
    return p;
}

// A fixed-size array of 64-bit words from bigAlloc (64-byte aligned: entries 8 q .. 8 q + 7 share a
// cache line).
struct BigArr {
    unsigned long long *p = nullptr;
    unsigned long long n = 0;
    BigArr() = default;
    BigArr(const BigArr &) = delete;
    BigArr &operator=(const BigArr &) = delete;
    ~BigArr() { std::free(p); }
    void assign(unsigned long long count) { // zeroed
        std::free(p);
        n = count;
        p = (unsigned long long *)bigAlloc(count * 8);
    }
    void clear() { std::free(p), p = nullptr, n = 0; }
    unsigned long long &operator[](unsigned long long i) { return p[i]; }
    const unsigned long long &operator[](unsigned long long i) const { return p[i]; }
    unsigned long long size() const { return n; }
};

// A fixed-size array of T from bigAlloc, every element set to one value (T trivially copyable).
template <class T>
struct BigVec {
    T *p = nullptr;
    size_t n = 0;
    BigVec() = default;
    BigVec(const BigVec &) = delete;
    BigVec &operator=(const BigVec &) = delete;
    ~BigVec() { std::free(p); }
    void assign(size_t count, const T &x) {
        std::free(p);
        n = count;
        p = (T *)bigAlloc(count * sizeof(T), false);
        for (size_t i = 0; i < n; i++) p[i] = x;
    }
    void fill(const T &x) { for (size_t i = 0; i < n; i++) p[i] = x; }
    T &operator[](size_t i) { return p[i]; }
    const T &operator[](size_t i) const { return p[i]; }
    size_t size() const { return n; }
    bool empty() const { return n == 0; }
    void release() { std::free(p), p = nullptr, n = 0; }
};
