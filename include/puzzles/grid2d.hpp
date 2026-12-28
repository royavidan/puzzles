#ifndef PUZZLES_GRID2D_HPP
#define PUZZLES_GRID2D_HPP

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <vector>

namespace puzzles {

template <typename T>
class Grid2D {
public:
    Grid2D() = default;
    Grid2D(int w, int h, const T &init = T{})
        : w_(w), h_(h), data_(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), init)
    {
        assert(w >= 0 && h >= 0);
    }

    int width() const noexcept { return w_; }
    int height() const noexcept { return h_; }
    int size() const noexcept { return w_ * h_; }
    bool empty() const noexcept { return data_.empty(); }

    bool in_bounds(int x, int y) const noexcept {
        return x >= 0 && x < w_ && y >= 0 && y < h_;
    }

    T &operator()(int x, int y) noexcept {
        assert(in_bounds(x, y));
        return data_[static_cast<std::size_t>(y) * static_cast<std::size_t>(w_) + static_cast<std::size_t>(x)];
    }

    const T &operator()(int x, int y) const noexcept {
        assert(in_bounds(x, y));
        return data_[static_cast<std::size_t>(y) * static_cast<std::size_t>(w_) + static_cast<std::size_t>(x)];
    }

    T &operator[](int idx) noexcept {
        assert(idx >= 0 && idx < size());
        return data_[static_cast<std::size_t>(idx)];
    }

    const T &operator[](int idx) const noexcept {
        assert(idx >= 0 && idx < size());
        return data_[static_cast<std::size_t>(idx)];
    }

    void fill(const T &value) { std::fill(data_.begin(), data_.end(), value); }
    void resize(int w, int h, const T &init = T{}) {
        assert(w >= 0 && h >= 0);
        w_ = w;
        h_ = h;
        data_.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), init);
    }

    T *data() noexcept { return data_.data(); }
    const T *data() const noexcept { return data_.data(); }
    auto begin() noexcept { return data_.begin(); }
    auto end() noexcept { return data_.end(); }
    auto begin() const noexcept { return data_.begin(); }
    auto end() const noexcept { return data_.end(); }

    bool operator==(const Grid2D &other) const = default;

private:
    int w_ = 0;
    int h_ = 0;
    std::vector<T> data_;
};

} // namespace puzzles

#endif // PUZZLES_GRID2D_HPP
