#include "puzzles/dsf.hpp"
#include "puzzles.h"

#include <algorithm>
#include <cassert>

namespace puzzles {

DisjointSet::DisjointSet(int size, Mode mode)
    : parent_or_size_(static_cast<std::size_t>(size)),
      flip_(mode == Mode::TrackFlip ? static_cast<std::size_t>(size) : 0),
      min_elem_(mode == Mode::TrackMin ? static_cast<std::size_t>(size) : 0)
{
    assert(size > 0 && static_cast<unsigned>(size) <= kIndexMask + 1 && "Bad dsf size");
    reinit();
}

void DisjointSet::reinit()
{
    std::fill(parent_or_size_.begin(), parent_or_size_.end(), kFlagCanonical | 1U);
    for (std::size_t i = 0; i < min_elem_.size(); ++i)
        min_elem_[i] = static_cast<unsigned>(i);
}

std::size_t DisjointSet::find_root(std::size_t n) const noexcept
{
    while (!(parent_or_size_[n] & kFlagCanonical))
        n = parent_or_size_[n];
    return n;
}

void DisjointSet::path_compress(std::size_t n, std::size_t root) noexcept
{
    while (!(parent_or_size_[n] & kFlagCanonical)) {
        std::size_t prev = n;
        n = parent_or_size_[n];
        parent_or_size_[prev] = static_cast<unsigned>(root);
    }
    assert(n == root);
}

int DisjointSet::canonify(int n)
{
    assert(0 <= n && static_cast<std::size_t>(n) < parent_or_size_.size() && "Overrun in dsf_canonify");
    std::size_t root = find_root(static_cast<std::size_t>(n));
    path_compress(static_cast<std::size_t>(n), root);
    return static_cast<int>(root);
}

void DisjointSet::merge(int n1, int n2)
{
    assert(0 <= n1 && static_cast<std::size_t>(n1) < parent_or_size_.size() && "Overrun in dsf_merge");
    assert(0 <= n2 && static_cast<std::size_t>(n2) < parent_or_size_.size() && "Overrun in dsf_merge");
    assert(flip_.empty() && "dsf_merge on a flip dsf");

    std::size_t r1 = find_root(static_cast<std::size_t>(n1));
    std::size_t r2 = find_root(static_cast<std::size_t>(n2));
    std::size_t root = r1;

    if (r1 != r2) {
        unsigned s1 = parent_or_size_[r1] & kIndexMask;
        unsigned s2 = parent_or_size_[r2] & kIndexMask;
        if (s1 > s2) {
            root = r1;
            parent_or_size_[r2] = static_cast<unsigned>(root);
        } else {
            root = r2;
            parent_or_size_[r1] = static_cast<unsigned>(root);
        }
        parent_or_size_[root] = (s1 + s2) | kFlagCanonical;

        if (!min_elem_.empty())
            min_elem_[root] = std::min(min_elem_[r1], min_elem_[r2]);
    }

    path_compress(static_cast<std::size_t>(n1), root);
    path_compress(static_cast<std::size_t>(n2), root);
}

int DisjointSet::component_size(int n)
{
    int root = canonify(n);
    return static_cast<int>(parent_or_size_[static_cast<std::size_t>(root)] & kIndexMask);
}

int DisjointSet::minimal(int n)
{
    assert(!min_elem_.empty() && "dsf_minimal on a non-min dsf");
    int root = canonify(n);
    return static_cast<int>(min_elem_[static_cast<std::size_t>(root)]);
}

std::size_t DisjointSet::find_root_flip(std::size_t n, unsigned &flip) const noexcept
{
    flip = 0;
    while (!(parent_or_size_[n] & kFlagCanonical)) {
        flip ^= flip_[n];
        n = parent_or_size_[n];
    }
    return n;
}

void DisjointSet::path_compress_flip(std::size_t n, std::size_t root, unsigned flip) noexcept
{
    while (!(parent_or_size_[n] & kFlagCanonical)) {
        std::size_t prev = n;
        unsigned flip_prev = flip;
        n = parent_or_size_[n];
        flip ^= flip_[prev];
        flip_[prev] = static_cast<std::uint8_t>(flip_prev);
        parent_or_size_[prev] = static_cast<unsigned>(root);
    }
    assert(n == root);
}

int DisjointSet::canonify_flip(int n, bool &inverse)
{
    assert(0 <= n && static_cast<std::size_t>(n) < parent_or_size_.size() && "Overrun in dsf_canonify_flip");
    assert(!flip_.empty() && "dsf_canonify_flip on a non-flip dsf");

    unsigned flip = 0;
    std::size_t root = find_root_flip(static_cast<std::size_t>(n), flip);
    path_compress_flip(static_cast<std::size_t>(n), root, flip);
    inverse = (flip != 0);
    return static_cast<int>(root);
}

void DisjointSet::merge_flip(int n1, int n2, bool inverse)
{
    assert(0 <= n1 && static_cast<std::size_t>(n1) < parent_or_size_.size() && "Overrun in dsf_merge_flip");
    assert(0 <= n2 && static_cast<std::size_t>(n2) < parent_or_size_.size() && "Overrun in dsf_merge_flip");
    assert(!flip_.empty() && "dsf_merge_flip on a non-flip dsf");

    unsigned f1 = 0, f2 = 0;
    std::size_t r1 = find_root_flip(static_cast<std::size_t>(n1), f1);
    std::size_t r2 = find_root_flip(static_cast<std::size_t>(n2), f2);
    std::size_t root = r1;
    unsigned inv = inverse ? 1U : 0U;

    if (r1 == r2) {
        assert((f1 ^ f2 ^ inv) == 0 && "Inconsistency in dsf_merge_flip");
    } else {
        unsigned s1 = parent_or_size_[r1] & kIndexMask;
        unsigned s2 = parent_or_size_[r2] & kIndexMask;
        if (s1 > s2) {
            root = r1;
            parent_or_size_[r2] = static_cast<unsigned>(root);
            flip_[r2] = static_cast<std::uint8_t>(f1 ^ f2 ^ inv);
            f2 ^= flip_[r2];
        } else {
            root = r2;
            parent_or_size_[r1] = static_cast<unsigned>(root);
            flip_[r1] = static_cast<std::uint8_t>(f1 ^ f2 ^ inv);
            f1 ^= flip_[r1];
        }
        parent_or_size_[root] = (s1 + s2) | kFlagCanonical;

        if (!min_elem_.empty())
            min_elem_[root] = std::min(min_elem_[r1], min_elem_[r2]);
    }

    path_compress_flip(static_cast<std::size_t>(n1), root, f1);
    path_compress_flip(static_cast<std::size_t>(n2), root, f2);
}

} // namespace puzzles

/* C ABI bridge for legacy C games */
struct DSF {
    puzzles::DisjointSet impl;
    DSF(int size, puzzles::DisjointSet::Mode mode) : impl(size, mode) {}
};

extern "C" {

DSF *dsf_new(int size) { return new DSF(size, puzzles::DisjointSet::Mode::Standard); }
DSF *dsf_new_flip(int size) { return new DSF(size, puzzles::DisjointSet::Mode::TrackFlip); }
DSF *dsf_new_min(int size) { return new DSF(size, puzzles::DisjointSet::Mode::TrackMin); }
void dsf_reinit(DSF *dsf) { dsf->impl.reinit(); }
void dsf_copy(DSF *to, DSF *from) {
    assert(to->impl.size() == from->impl.size() && "Mismatch in dsf_copy");
    assert(!to->impl.has_flip() || from->impl.has_flip());
    assert(!to->impl.has_min() || from->impl.has_min());
    to->impl = from->impl;
}
void dsf_free(DSF *dsf) { delete dsf; }
int dsf_canonify(DSF *dsf, int n) { return dsf->impl.canonify(n); }
void dsf_merge(DSF *dsf, int n1, int n2) { dsf->impl.merge(n1, n2); }
bool dsf_equivalent(DSF *dsf, int n1, int n2) { return dsf->impl.equivalent(n1, n2); }
int dsf_size(DSF *dsf, int n) { return dsf->impl.component_size(n); }
int dsf_canonify_flip(DSF *dsf, int n, bool *inverse) {
    bool inv = false;
    int r = dsf->impl.canonify_flip(n, inv);
    *inverse = inv;
    return r;
}
void dsf_merge_flip(DSF *dsf, int n1, int n2, bool inverse) {
    dsf->impl.merge_flip(n1, n2, inverse);
}
int dsf_minimal(DSF *dsf, int n) { return dsf->impl.minimal(n); }

} // extern "C"
