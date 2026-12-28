#ifndef PUZZLES_SPECTRE_H
#define PUZZLES_SPECTRE_H

#include <cstddef>
#include <vector>

#include "puzzles.h"

typedef void (*spectre_tile_callback_fn)(void *ctx, const int *coords);

#define SPECTRE_NVERTICES 14

bool spectre_valid_hex_letter(char c);

struct SpectrePatchParams {
    /*
     * A patch of Spectre tiling is identified by giving
     *
     *  - the coordinates of the central Spectre, using a
     *    combinatorial coordinate system similar to the Hat tiling in
     *    hat.h
     *
     *  - the orientation of that Spectre, as a number from 0 to 11 (a
     *    multiple of 30 degrees), with 0 representing the 'head' of
     *    the Spectre facing upwards, and numbers counting
     *    anticlockwise.
     *
     * Coordinates are a sequence of small non-negative integers. The
     * valid range for each coordinate depends on the next coordinate,
     * or on final_hex if it's the last one in the list. The largest
     * valid range is {0,...,7}.
     *
     * 'final_hex' is one of the letters GDJLXPSFY.
     * spectre_valid_hex_letter() will check that.
     */
    int orientation = 0;
    std::vector<unsigned char> coords;
    char final_hex = 0;

    void randomise(int w, int h, random_state *rs);
    const char *validate() const;
    void generate(int w, int h, spectre_tile_callback_fn cb, void *cbctx) const;
};

#endif
