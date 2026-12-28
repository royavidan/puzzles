#ifndef PUZZLES_GRID_HPP
#define PUZZLES_GRID_HPP

#include <memory>
#include <optional>
#include <string>

#include "puzzles.h"

/* Useful macros */
#define SQ(x) ( (x) * (x) )

struct grid_face;
struct grid_edge;
struct grid_dot;

struct grid_face {
    int index; /* index in grid->faces[] where this face appears */
    int order; /* Number of edges, also the number of dots */
    grid_edge **edges; /* edges around this face */
    grid_dot **dots; /* corners of this face */
    bool has_incentre;
    int ix, iy; /* incentre (centre of largest inscribed circle) */

    void find_incentre();
};

struct grid_edge {
    grid_dot *dot1, *dot2;
    grid_face *face1, *face2; /* nullptr for the infinite outside face */
    int index; /* index in grid->edges[] where this edge appears */
};

struct grid_dot {
    int index; /* index in grid->dots[] where this dot appears */
    int order;
    grid_edge **edges;
    grid_face **faces; /* A nullptr grid_face* means infinite outside face */
    int x, y;
};

/* Grids are specified by type: GRID_SQUARE, GRID_KITE, etc. */
#define GRIDGEN_LIST(A) \
  A(SQUARE,square) \
  A(HONEYCOMB,honeycomb) \
  A(TRIANGULAR,triangular) \
  A(SNUBSQUARE,snubsquare) \
  A(CAIRO,cairo) \
  A(GREATHEXAGONAL,greathexagonal) \
  A(KAGOME,kagome) \
  A(OCTAGONAL,octagonal) \
  A(KITE,kites) \
  A(FLORET,floret) \
  A(DODECAGONAL,dodecagonal) \
  A(GREATDODECAGONAL,greatdodecagonal) \
  A(GREATGREATDODECAGONAL,greatgreatdodecagonal) \
  A(COMPASSDODECAGONAL,compassdodecagonal) \
  A(PENROSE_P2,penrose_p2_kite) \
  A(PENROSE_P3,penrose_p3_thick) \
  A(HATS,hats) \
  A(SPECTRES,spectres) \
  /* end of list */

#define ENUM(upper,lower) GRID_ ## upper,
enum grid_type { GRIDGEN_LIST(ENUM) GRID_TYPE_MAX };
#undef ENUM

namespace puzzles {

struct Grid {
    int num_faces = 0, size_faces = 0;
    grid_face **faces = nullptr;
    int num_edges = 0, size_edges = 0;
    grid_edge **edges = nullptr;
    int num_dots = 0, size_dots = 0;
    grid_dot **dots = nullptr;

    int lowest_x = 0, lowest_y = 0, highest_x = 0, highest_y = 0;
    int tilesize = 0;

    Grid() = default;
    ~Grid();
    Grid(const Grid &) = delete;
    Grid &operator=(const Grid &) = delete;

    grid_edge *nearest_edge(int x, int y) const;

    static const char *validate_params(grid_type type, int width, int height);
    static std::optional<std::string> new_desc(grid_type type, int width, int height,
                                               random_state *rs);
    static const char *validate_desc(grid_type type, int width, int height,
                                     const char *desc);
    static std::unique_ptr<Grid> create(grid_type type, int width, int height,
                                        const char *desc);
    static void compute_size(grid_type type, int width, int height,
                             int *tilesize, int *xextent, int *yextent);
};

} // namespace puzzles

using grid = puzzles::Grid;

#endif // PUZZLES_GRID_HPP
