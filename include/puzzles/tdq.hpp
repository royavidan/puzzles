#ifndef PUZZLES_TDQ_HPP
#define PUZZLES_TDQ_HPP

#include <cassert>
#include <cstdint>
#include <vector>

namespace puzzles {

class TodoQueue {
public:
    explicit TodoQueue(int n) : queue_(n, 0), flags_(n, 0) {}

    void add(int k) noexcept {
        assert(static_cast<unsigned>(k) < queue_.size());
        if (!flags_[k]) {
            queue_[ip_] = k;
            flags_[k] = 1;
            if (++ip_ == static_cast<int>(queue_.size()))
                ip_ = 0;
        }
    }

    int remove() noexcept {
        int ret = queue_[op_];
        if (!flags_[ret])
            return -1;
        flags_[ret] = 0;
        if (++op_ == static_cast<int>(queue_.size()))
            op_ = 0;
        return ret;
    }

    void fill() noexcept {
        for (int i = 0; i < static_cast<int>(queue_.size()); ++i)
            add(i);
    }

private:
    std::vector<int> queue_;
    std::vector<std::uint8_t> flags_;
    int ip_ = 0;
    int op_ = 0;
};

} // namespace puzzles

#endif // PUZZLES_TDQ_HPP
