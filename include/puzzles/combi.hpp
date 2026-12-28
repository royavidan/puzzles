#ifndef PUZZLES_COMBI_HPP
#define PUZZLES_COMBI_HPP

#include <cstddef>
#include <iterator>
#include <span>
#include <vector>

namespace puzzles {

class Combinations {
public:
    struct Sentinel {};

    class Iterator {
    public:
        using iterator_concept = std::input_iterator_tag;
        using iterator_category = std::input_iterator_tag;
        using value_type = std::span<const int>;
        using difference_type = std::ptrdiff_t;

        Iterator(int r, int n);

        std::span<const int> operator*() const noexcept;
        Iterator &operator++();
        void operator++(int);
        bool operator==(Sentinel) const noexcept;

    private:
        int r_;
        int n_;
        bool done_;
        std::vector<int> current_;
    };

    Combinations(int r, int n) noexcept;

    Iterator begin() const;
    Sentinel end() const noexcept;

private:
    int r_;
    int n_;
};

} // namespace puzzles

#endif // PUZZLES_COMBI_HPP
