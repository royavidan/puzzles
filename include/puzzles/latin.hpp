#ifndef PUZZLES_LATIN_HPP
#define PUZZLES_LATIN_HPP

#include <memory>
#include <vector>

#include "latin.h"

namespace puzzles {

/*
 * RAII guard for struct latin_solver (calls latin_solver_free on destruction).
 */
class LatinSolverGuard {
public:
    LatinSolverGuard() = default;
    ~LatinSolverGuard() { reset(); }

    LatinSolverGuard(const LatinSolverGuard &) = delete;
    LatinSolverGuard &operator=(const LatinSolverGuard &) = delete;

    bool alloc(digit *grid, int o) {
        reset();
        allocated_ = true;
        return latin_solver_alloc(&solver_, grid, o);
    }

    void reset() noexcept {
        if (allocated_) {
            latin_solver_free(&solver_);
            allocated_ = false;
        }
    }

    struct latin_solver *get() noexcept { return &solver_; }
    const struct latin_solver *get() const noexcept { return &solver_; }
    struct latin_solver *operator->() noexcept { return &solver_; }
    const struct latin_solver *operator->() const noexcept { return &solver_; }
    struct latin_solver &operator*() noexcept { return solver_; }
    const struct latin_solver &operator*() const noexcept { return solver_; }

private:
    struct latin_solver solver_{};
    bool allocated_ = false;
};

/*
 * RAII deleter / unique_ptr for struct latin_solver_scratch.
 */
struct LatinScratchDeleter {
    void operator()(struct latin_solver_scratch *s) const noexcept {
        if (s)
            latin_solver_free_scratch(s);
    }
};
using LatinScratchPtr =
    std::unique_ptr<struct latin_solver_scratch, LatinScratchDeleter>;

inline LatinScratchPtr make_latin_scratch(struct latin_solver *solver) {
    return LatinScratchPtr(latin_solver_new_scratch(solver));
}

/*
 * C++20 Latin square / rectangle generators returning std::vector<digit>.
 */
std::vector<digit> latin_generate_vec(int o, random_state *rs);
std::vector<digit> latin_generate_rect_vec(int w, int h, random_state *rs);

} // namespace puzzles

#endif // PUZZLES_LATIN_HPP
