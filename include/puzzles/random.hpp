#ifndef PUZZLES_RANDOM_HPP
#define PUZZLES_RANDOM_HPP

#include "puzzles.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace puzzles {

class RandomState {
public:
    RandomState() noexcept : seedbuf_{}, databuf_{}, pos_(0) {}
    RandomState(const char *seed, int len) noexcept;
    explicit RandomState(std::string_view seed) noexcept
        : RandomState(seed.data(), static_cast<int>(seed.size())) {}

    static RandomState decode(std::string_view input) noexcept;

    unsigned long bits(int n) noexcept;
    unsigned long upto(unsigned long limit) noexcept;
    std::string encode() const;

    template <typename T>
    void shuffle(std::span<T> items) {
        ::shuffle(items.data(), static_cast<int>(items.size()),
                  static_cast<int>(sizeof(T)), this);
    }

private:
    unsigned char seedbuf_[40];
    unsigned char databuf_[20];
    int pos_;
};

class Random {
public:
    explicit Random(RandomState *rs) noexcept : rs_(rs) {}
    Random(RandomState &rs) noexcept : rs_(&rs) {}

    unsigned long bits(int n) const noexcept { return rs_->bits(n); }
    unsigned long upto(unsigned long limit) const noexcept { return rs_->upto(limit); }

    template <typename T>
    void shuffle(std::span<T> items) const {
        rs_->shuffle(items);
    }

    std::string encode() const { return rs_->encode(); }

    RandomState *raw() const noexcept { return rs_; }

private:
    RandomState *rs_;
};

} // namespace puzzles

#endif // PUZZLES_RANDOM_HPP
