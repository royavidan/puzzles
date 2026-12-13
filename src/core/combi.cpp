#include "puzzles/combi.hpp"
#include "puzzles.h"

#include <numeric>

namespace puzzles {

namespace {
long factx(long x, long y) {
    long acc = 1;
    for (long i = y; i <= x; ++i)
        acc *= i;
    return acc;
}
} // namespace

Combinations::Combinations(int r, int n) : r_(r), n_(n), a_(r, 0) {
    assert(r <= n);
    assert(n >= 1);
    total_ = static_cast<int>(factx(n, r + 1) / factx(n - r, 1));
    reset();
}

void Combinations::reset() {
    nleft_ = total_;
    std::iota(a_.begin(), a_.end(), 0);
}

bool Combinations::next() {
    if (nleft_ == total_) {
        --nleft_;
        return true;
    }
    if (nleft_ <= 0)
        return false;

    int i = r_ - 1;
    while (a_[i] == n_ - r_ + i)
        --i;
    ++a_[i];
    for (int j = i + 1; j < r_; ++j)
        a_[j] = a_[i] + j - i;

    --nleft_;
    return true;
}

} // namespace puzzles

extern "C" {

void reset_combi(combi_ctx *combi) {
    combi->nleft = combi->total;
    for (int i = 0; i < combi->r; ++i)
        combi->a[i] = i;
}

combi_ctx *new_combi(int r, int n) {
    puzzles::Combinations c(r, n);
    auto *combi = new combi_ctx{};
    combi->r = r;
    combi->n = n;
    combi->total = c.total();
    combi->a = new int[r]();
    reset_combi(combi);
    return combi;
}

combi_ctx *next_combi(combi_ctx *combi) {
    if (combi->nleft == combi->total) {
        combi->nleft--;
        return combi;
    }
    if (combi->nleft <= 0)
        return nullptr;

    int i = combi->r - 1;
    while (combi->a[i] == combi->n - combi->r + i)
        --i;
    combi->a[i] += 1;
    for (int j = i + 1; j < combi->r; ++j)
        combi->a[j] = combi->a[i] + j - i;

    combi->nleft--;
    return combi;
}

void free_combi(combi_ctx *combi) {
    if (combi) {
        delete[] combi->a;
        delete combi;
    }
}

} // extern "C"
