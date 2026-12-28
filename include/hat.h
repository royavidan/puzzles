#ifndef PUZZLES_HAT_H
#define PUZZLES_HAT_H

#include <cstddef>
#include <vector>

#include "puzzles.h"

typedef void (*hat_tile_callback_fn)(void *ctx, size_t nvertices,
                                     int *coords);

struct HatPatchParams {
    /*
     * A patch of hat tiling is identified by giving the coordinates
     * of the kite in one corner, using a multi-level coordinate
     * system based on metatile expansions. Coordinates are a sequence
     * of small non-negative integers. The valid range for each
     * coordinate depends on the next coordinate, or on final_metatile
     * if it's the last one in the list. The largest valid range is
     * {0,...,12}.
     *
     * 'final_metatile' is one of the characters 'H', 'T', 'P' or 'F'.
     */
    std::vector<unsigned char> coords;
    char final_metatile = 0;

    /*
     * Fill in HatPatchParams with a randomly selected set of coordinates,
     * in enough detail to generate a patch of tiling covering an area of
     * w x h 'squares' of a kite tiling.
     */
    void randomise(int w, int h, random_state *rs);

    /*
     * Validate HatPatchParams to ensure it contains no illegal
     * coordinates. Returns nullptr if it's acceptable, or an error string if
     * not.
     */
    const char *validate() const;

    /*
     * Generate the actual set of hat tiles from HatPatchParams, passing
     * each one to a callback.
     */
    void generate(int w, int h, hat_tile_callback_fn cb, void *cbctx) const;
};

#endif
