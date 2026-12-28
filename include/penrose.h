#ifndef PUZZLES_PENROSE_H
#define PUZZLES_PENROSE_H

#include <cstddef>
#include <vector>

#include "puzzles.h"

#ifndef PENROSE_ENUM_DEFINED
#define PENROSE_ENUM_DEFINED
enum { PENROSE_P2, PENROSE_P3 };
#endif

typedef void (*penrose_tile_callback_fn)(void *ctx, const int *coords);

#define PENROSE_NVERTICES 4

bool penrose_valid_letter(char c, int which);

struct PenrosePatchParams {
    /*
     * A patch of Penrose tiling is identified by giving
     *
     *  - the coordinates of the starting triangle, using a
     *    combinatorial coordinate system
     *
     *  - which vertex of that triangle is at the centre point of the
     *    tiling
     *
     *  - the orientation of the triangle's base edge, as a number
     *    from 0 to 9, measured in tenths of a turn
     *
     * Coordinates are a sequence of letters. For a P2 tiling all
     * letters are from the set {A,B,U,V}; for P3, {C,D,X,Y}.
     */
    unsigned start_vertex = 0;
    int orientation = 0;
    std::vector<char> coords;

    void randomise(int which, int w, int h, random_state *rs);
    const char *validate(int which) const;
    void generate(int w, int h, penrose_tile_callback_fn cb, void *cbctx) const;
};

#endif
