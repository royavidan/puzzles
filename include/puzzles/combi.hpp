#ifndef PUZZLES_COMBI_HPP
#define PUZZLES_COMBI_HPP

#include <cassert>
#include <span>
#include <vector>

namespace puzzles {

class Combinations {
public:
    Combinations(int r, int n);

    void reset();
    bool next();
    std::span<const int> current() const noexcept { return a_; }
    int total() const noexcept { return total_; }
    int remaining() const noexcept { return nleft_; }

private:
    int r_;
    int n_;
    int nleft_ = 0;
    int total_ = 0;
    std::vector<int> a_;
};

} // namespace puzzles

#endif // PUZZLES_COMBI_HPP
