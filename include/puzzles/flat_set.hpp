#ifndef PUZZLES_FLAT_SET_HPP
#define PUZZLES_FLAT_SET_HPP

#include <algorithm>
#include <cstddef>
#include <vector>

namespace puzzles {

/*
 * Sorted, deduplicated vector-backed set with O(1) indexed access (`take_at`),
 * useful for deterministic PRNG selection (`rs.upto(set.size())`).
 */
template <typename T>
class FlatSet {
public:
    bool insert(const T &v) {
        auto it = std::lower_bound(items_.begin(), items_.end(), v);
        if (it == items_.end() || !(*it == v)) {
            items_.insert(it, v);
            return true;
        }
        return false;
    }

    bool erase(const T &v) {
        auto it = std::lower_bound(items_.begin(), items_.end(), v);
        if (it != items_.end() && *it == v) {
            items_.erase(it);
            return true;
        }
        return false;
    }

    T take_at(std::size_t idx) {
        T v = items_[idx];
        items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(idx));
        return v;
    }

    const T &operator[](std::size_t idx) const noexcept { return items_[idx]; }
    std::size_t size() const noexcept { return items_.size(); }
    bool empty() const noexcept { return items_.empty(); }
    void clear() noexcept { items_.clear(); }

private:
    std::vector<T> items_;
};

} // namespace puzzles

#endif // PUZZLES_FLAT_SET_HPP
