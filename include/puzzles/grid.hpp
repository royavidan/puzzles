#ifndef PUZZLES_GRID_HPP
#define PUZZLES_GRID_HPP

#include <memory>
#include "grid.h"

namespace puzzles {

struct GridDeleter {
    void operator()(grid *g) const noexcept {
        if (g)
            grid_free(g);
    }
};

using GridPtr = std::unique_ptr<grid, GridDeleter>;

inline GridPtr make_grid(grid_type type, int width, int height,
                         const char *desc) {
    return GridPtr(grid_new(type, width, height, desc));
}

} // namespace puzzles

#endif // PUZZLES_GRID_HPP
