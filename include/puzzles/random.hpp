#ifndef PUZZLES_RANDOM_HPP
#define PUZZLES_RANDOM_HPP

#include "puzzles.h"

#include <span>

namespace puzzles {

class Random {
public:
    explicit Random(random_state *rs) noexcept : rs_(rs) {}

    unsigned long bits(int n) const { return random_bits(rs_, n); }
    unsigned long upto(unsigned long limit) const { return random_upto(rs_, limit); }

    template <typename T>
    void shuffle(std::span<T> items) const {
        ::shuffle(items.data(), static_cast<int>(items.size()),
                  static_cast<int>(sizeof(T)), rs_);
    }

    random_state *raw() const noexcept { return rs_; }

private:
    random_state *rs_;
};

} // namespace puzzles

#endif // PUZZLES_RANDOM_HPP
