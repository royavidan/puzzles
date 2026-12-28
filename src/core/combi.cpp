#include "puzzles/combi.hpp"

#include <numeric>

namespace puzzles {

Combinations::Iterator::Iterator(int r, int n)
    : r_(r), n_(n), done_(r < 0 || r > n) {
    if (!done_) {
        current_.resize(static_cast<std::size_t>(r));
        std::iota(current_.begin(), current_.end(), 0);
    }
}

std::span<const int> Combinations::Iterator::operator*() const noexcept {
    return current_;
}

Combinations::Iterator &Combinations::Iterator::operator++() {
    int i = r_ - 1;
    while (i >= 0 && current_[static_cast<std::size_t>(i)] == n_ - r_ + i)
        --i;
    if (i < 0) {
        done_ = true;
        return *this;
    }
    int base = ++current_[static_cast<std::size_t>(i)];
    for (int j = i + 1; j < r_; ++j)
        current_[static_cast<std::size_t>(j)] = base + (j - i);
    return *this;
}

void Combinations::Iterator::operator++(int) {
    ++(*this);
}

bool Combinations::Iterator::operator==(Sentinel) const noexcept {
    return done_;
}

Combinations::Combinations(int r, int n) noexcept : r_(r), n_(n) {}

Combinations::Iterator Combinations::begin() const {
    return Iterator(r_, n_);
}

Combinations::Sentinel Combinations::end() const noexcept {
    return {};
}

} // namespace puzzles
