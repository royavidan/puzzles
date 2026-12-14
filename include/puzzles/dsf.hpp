#ifndef PUZZLES_DSF_HPP
#define PUZZLES_DSF_HPP

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace puzzles {

class DisjointSet {
public:
    enum class Mode { Standard, TrackMin, TrackFlip };

    explicit DisjointSet(int size, Mode mode = Mode::Standard);

    void reinit();
    int size() const noexcept { return static_cast<int>(parent_or_size_.size()); }

    int canonify(int n);
    void merge(int n1, int n2);
    bool equivalent(int n1, int n2) { return canonify(n1) == canonify(n2); }
    int component_size(int n);

    // TrackMin mode
    int minimal(int n);

    // TrackFlip mode
    int canonify_flip(int n, bool &inverse);
    void merge_flip(int n1, int n2, bool inverse);

    bool has_flip() const noexcept { return !flip_.empty(); }
    bool has_min() const noexcept { return !min_elem_.empty(); }

private:
    static constexpr unsigned kIndexMask = std::numeric_limits<unsigned>::max() >> 1;
    static constexpr unsigned kFlagCanonical = ~kIndexMask;

    std::size_t find_root(std::size_t n) const noexcept;
    void path_compress(std::size_t n, std::size_t root) noexcept;
    std::size_t find_root_flip(std::size_t n, unsigned &flip) const noexcept;
    void path_compress_flip(std::size_t n, std::size_t root, unsigned flip) noexcept;

    std::vector<unsigned> parent_or_size_;
    std::vector<std::uint8_t> flip_;
    std::vector<unsigned> min_elem_;
};

} // namespace puzzles

#endif // PUZZLES_DSF_HPP
