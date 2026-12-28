/*
 * Standalone test program for spectre.c.
 */

#include <assert.h>
#ifdef NO_TGMATH_H
#  include <math.h>
#else
#  include <tgmath.h>
#endif
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "puzzles.h"
#include "puzzles/random.hpp"
#include "spectre-internal.h"
#include "spectre-tables-manual.h"
#include "spectre-tables-auto.h"
#include "spectre-help.h"

static void step_tests(void)
{
    puzzles::RandomState rs("12345", 5);
    SpectreContext ctx(&rs);
    unsigned outedge;

    /* Simplest possible transition: between the two Spectres making
     * up a G hex. */
    {
        SpectreCoords sc;
        sc.index = 0;
        sc.c = { {-1, HEX_G} };
        ctx.step(sc, 12, &outedge);
        assert(outedge == 5);
        assert(sc.index == 1);
        assert(sc.c.size() == 1);
        assert(sc.c[0].type == HEX_G);
        assert(sc.c[0].index == -1);
    }

    /* Test the double Spectre transition. */
    {
        SpectreCoords sc;
        sc.index = 1;
        sc.c = { {2, HEX_G}, {-1, HEX_F} };
        ctx.step(sc, 1, &outedge);
        assert(outedge == 6);
        assert(sc.index == 0);
        assert(sc.c.size() == 2);
        assert(sc.c[0].type == HEX_D);
        assert(sc.c[0].index == 5);
        assert(sc.c[1].type == HEX_F);
        assert(sc.c[1].index == -1);
    }

    {
        SpectreCoords sc;
        sc.index = 1;
        sc.c = { {2, HEX_G}, {-1, HEX_F} };
        ctx.step(sc, 13, &outedge);
        assert(outedge == 4);
        assert(sc.index == 0);
        assert(sc.c.size() == 2);
        assert(sc.c[0].type == HEX_S);
        assert(sc.c[0].index == 3);
        assert(sc.c[1].type == HEX_F);
        assert(sc.c[1].index == -1);
    }

    /* A couple of randomly generated transition tests that go a long
     * way up the stack. */
    {
        SpectreCoords sc;
        sc.index = 0;
        sc.c = { {3, HEX_S}, {7, HEX_Y}, {4, HEX_Y}, {4, HEX_Y},
                 {0, HEX_F}, {1, HEX_X}, {-1, HEX_G} };
        ctx.step(sc, 13, &outedge);
        assert(outedge == 12);
        assert(sc.index == 0);
        assert(sc.c.size() == 7);
        assert(sc.c[0].type == HEX_Y);
        assert(sc.c[0].index == 1);
        assert(sc.c[1].type == HEX_P);
        assert(sc.c[1].index == 1);
        assert(sc.c[2].type == HEX_D);
        assert(sc.c[2].index == 5);
        assert(sc.c[3].type == HEX_Y);
        assert(sc.c[3].index == 4);
        assert(sc.c[4].type == HEX_X);
        assert(sc.c[4].index == 7);
        assert(sc.c[5].type == HEX_S);
        assert(sc.c[5].index == 3);
        assert(sc.c[6].type == HEX_G);
        assert(sc.c[6].index == -1);
    }

    {
        SpectreCoords sc;
        sc.index = 0;
        sc.c = { {7, HEX_Y}, {6, HEX_F}, {4, HEX_Y}, {7, HEX_X},
                 {0, HEX_L}, {3, HEX_S}, {-1, HEX_F} };
        ctx.step(sc, 0, &outedge);
        assert(outedge == 1);
        assert(sc.index == 0);
        assert(sc.c.size() == 7);
        assert(sc.c[0].type == HEX_P);
        assert(sc.c[0].index == 1);
        assert(sc.c[1].type == HEX_F);
        assert(sc.c[1].index == 0);
        assert(sc.c[2].type == HEX_Y);
        assert(sc.c[2].index == 7);
        assert(sc.c[3].type == HEX_F);
        assert(sc.c[3].index == 0);
        assert(sc.c[4].type == HEX_G);
        assert(sc.c[4].index == 2);
        assert(sc.c[5].type == HEX_D);
        assert(sc.c[5].index == 5);
        assert(sc.c[6].type == HEX_F);
        assert(sc.c[6].index == -1);
    }
}

struct genctx {
    Graphics *gr;
    FILE *fp; /* for non-graphical output modes */
    random_state *rs;
    Coord xmin, xmax, ymin, ymax;
};

static void gctx_set_size(
    struct genctx *gctx, int width, int height, double scale, bool centre,
    int *xmin, int *xmax, int *ymin, int *ymax)
{
    if (centre) {
        *xmax = ceil(width/(2*scale));
        *xmin = -*xmax;
        *ymax = ceil(height/(2*scale));
        *ymin = -*ymax;
    } else {
        *xmin = *ymin = 0;
        *xmax = ceil(width/scale);
        *ymax = ceil(height/scale);
    }

    /* point_x() and point_y() double their output to avoid having
     * to use fractions, so double the bounds we'll compare their
     * results against */
    gctx->xmin.c1 = *xmin * 2; gctx->xmin.cr3 = 0;
    gctx->xmax.c1 = *xmax * 2; gctx->xmax.cr3 = 0;
    gctx->ymin.c1 = *ymin * 2; gctx->ymin.cr3 = 0;
    gctx->ymax.c1 = *ymax * 2; gctx->ymax.cr3 = 0;
}

static bool callback(void *vctx, const Spectre *spec)
{
    struct genctx *gctx = (struct genctx *)vctx;
    size_t i;

    for (i = 0; i < 14; i++) {
        Point p = spec->vertices[i];
        Coord x = point_x(p), y = point_y(p);
        if (coord_cmp(x, gctx->xmin) >= 0 && coord_cmp(x, gctx->xmax) <= 0 &&
            coord_cmp(y, gctx->ymin) >= 0 && coord_cmp(y, gctx->ymax) <= 0)
            goto ok;
    }
    return false;

  ok:
    gr_draw_spectre_from_coords(gctx->gr, &spec->sc, spec->vertices);
    if (gctx->fp) {
        fprintf(gctx->fp, "spectre('%s', %d, [",
                hex_names[spec->sc.c[0].type], spec->sc.index);
        for (i = 0; i < 14; i++) {
            Point p = spec->vertices[i];
            Coord x = point_x(p), y = point_y(p);
            fprintf(gctx->fp, "%s((%d,%d),(%d,%d))", i ? ", " : "",
                    x.c1, x.cr3, y.c1, y.cr3);
        }
        fprintf(gctx->fp, "])\n");
    }
    return true;
}

static SpectreContext make_spectrectx_with_four_colouring(random_state *rs)
{
    SpectreContext ctx(rs);
    ctx.prototype.hex_colour = rs->upto(3);
    ctx.prototype.prev_hex_colour = (ctx.prototype.hex_colour + 1 +
                                     rs->upto(2)) % 3;
    ctx.prototype.incoming_hex_edge = rs->upto(2);
    return ctx;
}

static void generate_bfs(struct genctx *gctx)
{
    SpectreContext ctx = make_spectrectx_with_four_colouring(gctx->rs);
    ctx.generate(callback, gctx);
}

static inline Point reflected(Point p)
{
    /*
     * This reflection operation is used as a conjugation by
     * periodic_cheat(). For that purpose, it doesn't matter _what_
     * reflection it is, only that it reverses sense.
     *
     * generate_raster() also uses it to conjugate between the 'find
     * edges intersecting a horizontal line' and 'ditto vertical'
     * operations, so for that purpose, it wants to be the specific
     * reflection about the 45-degree line that swaps the positive x-
     * and y-axes.
     */
    Point r;
    size_t i;
    for (i = 0; i < 4; i++)
        r.coeffs[i] = p.coeffs[3-i];
    return r;
}
static void reflect_spectre(Spectre *spec)
{
    size_t i;
    for (i = 0; i < 14; i++)
        spec->vertices[i] = reflected(spec->vertices[i]);
}

static void periodic_cheat(struct genctx *gctx)
{
    Spectre start, sh, sv;
    size_t i;

    {
        Point u = {{ 0, 0, 0, 0 }};
        Point v = {{ 1, 0, 0, 1 }};
        v = point_mul(v, point_rot(1));
        start.place(u, v, 0);
    }

    sh = start;
    while (callback(gctx, &sh)) {
        sv = sh;
        i = 0;
        do {
            if (i) {
                sv.place(sv.vertices[6], sv.vertices[7], 0);
            } else {
                sv.place(reflected(sv.vertices[6]),
                         reflected(sv.vertices[7]), 0);
                reflect_spectre(&sv);
            }
            i ^= 1;
        } while (callback(gctx, &sv));

        sv = sh;
        i = 0;
        do {
            if (i) {
                sv.place(sv.vertices[0], sv.vertices[1], 6);
            } else {
                sv.place(reflected(sv.vertices[0]),
                         reflected(sv.vertices[1]), 6);
                reflect_spectre(&sv);
            }
            i ^= 1;
        } while (callback(gctx, &sv));

        sh.place(sh.vertices[12], sh.vertices[11], 4);
    }

    sh = start;
    do {
        sh.place(sh.vertices[5], sh.vertices[4], 11);

        sv = sh;
        i = 0;
        do {
            if (i) {
                sv.place(sv.vertices[6], sv.vertices[7], 0);
            } else {
                sv.place(reflected(sv.vertices[6]),
                         reflected(sv.vertices[7]), 0);
                reflect_spectre(&sv);
            }
            i ^= 1;
        } while (callback(gctx, &sv));

        sv = sh;
        i = 0;
        do {
            if (i) {
                sv.place(sv.vertices[0], sv.vertices[1], 6);
            } else {
                sv.place(reflected(sv.vertices[0]),
                         reflected(sv.vertices[1]), 6);
                reflect_spectre(&sv);
            }
            i ^= 1;
        } while (callback(gctx, &sv));
    } while (callback(gctx, &sh));
}

static size_t find_crossings(struct genctx *gctx, const Spectre *spec, Coord y,
                             size_t direction, unsigned *edges_out)
{
    /*
     * Find edges of this Spectre which cross the horizontal line
     * specified by the coordinate y.
     *
     * For tie-breaking purposes, we're treating the line as actually
     * being at y + epsilon, so that a line with one endpoint _on_
     * that coordinate is counted as crossing it if it goes upwards,
     * and not downwards. Put another way, we seek edges one of whose
     * vertices is < y and the other >= y.
     *
     * Also, we're only interested in crossings in a particular
     * direction, specified by 'direction' being 0 or 1.
     */
    size_t i, j;
    struct Edge {
        unsigned edge;
        /* Location of the crossing point, as the ratio of two Coord */
        Coord n, d;
    } edges[14];
    size_t nedges = 0;

    for (i = 0; i < 14; i++) {
        Coord yc[2], d[2];

        yc[0] = point_y(spec->vertices[i]);
        yc[1] = point_y(spec->vertices[(i+1) % 14]);
        for (j = 0; j < 2; j++)
            d[j] = coord_sub(yc[j], y);
        if (coord_sign(d[1-direction]) >= 0 && coord_sign(d[direction]) < 0) {
            Coord a0 = coord_abs(d[0]), a1 = coord_abs(d[1]);
            Coord x0 = point_x(spec->vertices[i]);
            Coord x1 = point_x(spec->vertices[(i+1) % 14]);

            edges[nedges].d = coord_add(a0, a1);
            edges[nedges].n = coord_add(coord_mul(a1, x0), coord_mul(a0, x1));
            edges[nedges].edge = i;

            nedges++;

            /*
             * Insertion sort: swap this edge backwards in the array
             * until it's in the right order.
             */
            {
                size_t j = nedges - 1;
                while (j > 0 && coord_cmp(
                           coord_mul(edges[j-1].n, edges[j].d),
                           coord_mul(edges[j].n, edges[j-1].d)) > 0) {
                    struct Edge tmp = edges[j-1];
                    edges[j-1] = edges[j];
                    edges[j] = tmp;
                    j--;
                }
            }
        }
    }

    for (i = 0; i < nedges; i++)
        edges_out[i] = edges[i].edge;
    return nedges;
}

static void raster_emit(struct genctx *gctx, const Spectre *spec,
                        Coord y, unsigned edge)
{
    unsigned edges[14];
    size_t nedges;

    Coord yprev = coord_sub(y, coord_construct(2, 4));
    if (find_crossings(gctx, spec, yprev, true, edges))
        return;      /* we've seen this on a previous raster_x pass */

    if (edge != (unsigned)-1) {
        nedges = find_crossings(gctx, spec, y, false, edges);
        assert(nedges > 0);
        if (edge != edges[0])
            return; /* we've seen this before within the same raster_x pass */
    }

    callback(gctx, spec);
}

static void raster_x(struct genctx *gctx, SpectreContext &ctx,
                     const Spectre &start, Coord *yptr, Coord xlimit)
{
    Coord y;
    size_t i;
    unsigned incoming_edge;

    for (i = 0; i < 14; i++)
        if (coord_cmp(point_y(start.vertices[i]), *yptr) > 0)
            break;
    if (i == 14)
        return;

    y = *yptr;
    *yptr = coord_add(*yptr, coord_construct(2, 4));

    auto curr = std::make_unique<Spectre>(start);
    curr->next = nullptr;
    incoming_edge = -1;
    while (true) {
        unsigned edges[14];
        size_t nedges;

        raster_emit(gctx, curr.get(), y, incoming_edge);

        nedges = find_crossings(gctx, curr.get(), y, true, edges);

        assert(nedges > 0);

        for (i = 0; i+1 < nedges; i++) {
            auto next = ctx.adjacent_spectre(*curr, edges[i], &incoming_edge);
            raster_emit(gctx, next.get(), y, incoming_edge);
        }

        curr = ctx.adjacent_spectre(*curr, edges[nedges-1], &incoming_edge);

        for (i = 0; i < 14; i++)
            if (coord_cmp(point_x(curr->vertices[i]), xlimit) < 0)
                break;
        if (i == 14)
            break;
    }
}
static void raster_y(struct genctx *gctx, SpectreContext &ctx,
                     const Spectre &start, Coord x, Coord ylimit,
                     Coord *yptr, Coord xlimit)
{
    auto curr = std::make_unique<Spectre>(start);
    curr->next = nullptr;

    while (true) {
        unsigned edges[14];
        size_t i, nedges;

        raster_x(gctx, ctx, *curr, yptr, xlimit);

        reflect_spectre(curr.get());
        nedges = find_crossings(gctx, curr.get(), x, false, edges);
        reflect_spectre(curr.get());

        assert(nedges > 0);

        for (i = 0; i+1 < nedges; i++) {
            auto next = ctx.adjacent_spectre(*curr, edges[i], nullptr);
            raster_x(gctx, ctx, *next, yptr, xlimit);
        }

        curr = ctx.adjacent_spectre(*curr, edges[nedges-1], nullptr);

        for (i = 0; i < 14; i++)
            if (coord_cmp(point_y(curr->vertices[i]), ylimit) < 0)
                break;
        if (i == 14)
            break;
    }
}

static void generate_raster(struct genctx *gctx)
{
    SpectreContext ctx = make_spectrectx_with_four_colouring(gctx->rs);
    Coord y = coord_integer(-10);

    auto start = ctx.initial_spectre();

    {
        Point offset = {{ -5, 0, 0, -5 }};
        for (size_t i = 0; i < 14; i++)
            start->vertices[i] = point_add(start->vertices[i], offset);
    }

    raster_y(gctx, ctx, *start, coord_integer(-10), gctx->ymax, &y, gctx->xmax);
}

static void generate_hexes(struct genctx *gctx)
{
    SpectreContext ctx(gctx->rs);
    SpectreCoords sc = ctx.initial_coords();
    unsigned orient, outedge, inedge;
    bool printed_any = false;
    size_t r = 1, ri = 0, rj = 0;

    Point centre = {{ 0, 0, 0, 0 }};
    const Point six = {{ 6, 0, 0, 0 }};

    orient = gctx->rs->upto(6);

    while (true) {
        Point top = {{ -2, 0, 4, 0 }};
        Point vertices[6];
        bool print_this = false;
        size_t i;

        for (i = 0; i < 6; i++) {
            vertices[i] = point_add(centre, point_mul(
                                        top, point_rot(2 * (orient + i))));
            Coord x = point_x(vertices[i]), y = point_y(vertices[i]);
            if (coord_cmp(x, gctx->xmin) >= 0 &&
                coord_cmp(x, gctx->xmax) <= 0 &&
                coord_cmp(y, gctx->ymin) >= 0 &&
                coord_cmp(y, gctx->ymax) <= 0)
                print_this = true;
        }

        if (print_this) {
            printed_any = true;
            gr_draw_hex(gctx->gr, -1, sc.c[0].type, vertices);
        }

        outedge = (ri == 0 && rj == 0) ? 5 : ri;
        if (++rj >= r) {
            rj = 0;
            if (++ri >= 6) {
                ri = 0;
                if (!printed_any)
                    break;
                printed_any = false;
                ++r;
            }
        }

        ctx.step_hex(sc, 0, (outedge + 6 - orient) % 6, &inedge);
        orient = (outedge + 9 - inedge) % 6;

        centre = point_add(centre, point_mul(six, point_rot(4 + 2 * outedge)));
    }
}

int main(int argc, char **argv)
{
    const char *random_seed = "12345";
    const char *outfile = "-";
    bool four_colour = false;
    enum {
        TESTS, TILING_BFS, TILING_RASTER, CHEAT, HEXES
    } mode = TILING_RASTER;
    enum { SVG, PYTHON } outmode = SVG;
    double scale = 10, linewidth = 1.5;
    int width = 1024, height = 768;
    bool arcs = false;

    while (--argc > 0) {
        const char *arg = *++argv;
        if (!strcmp(arg, "--help")) {
            printf("  usage: spectre-test [FIXME]\n"
                   "   also: spectre-test --test\n");
            return 0;
        } else if (!strcmp(arg, "--test")) {
            mode = TESTS;
        } else if (!strcmp(arg, "--hex")) {
            mode = HEXES;
        } else if (!strcmp(arg, "--bfs")) {
            mode = TILING_BFS;
        } else if (!strcmp(arg, "--cheat")) {
            mode = CHEAT;
        } else if (!strcmp(arg, "--python")) {
            outmode = PYTHON;
        } else if (!strcmp(arg, "--arcs")) {
            arcs = true;
        } else if (!strncmp(arg, "--seed=", 7)) {
            random_seed = arg+7;
        } else if (!strcmp(arg, "--fourcolour")) {
            four_colour = true;
        } else if (!strncmp(arg, "--scale=", 8)) {
            scale = atof(arg+8);
        } else if (!strncmp(arg, "--width=", 8)) {
            width = atof(arg+8);
        } else if (!strncmp(arg, "--height=", 9)) {
            height = atof(arg+9);
        } else if (!strncmp(arg, "--linewidth=", 12)) {
            linewidth = atof(arg+12);
        } else if (!strcmp(arg, "-o")) {
            if (--argc <= 0) {
                fprintf(stderr, "expected argument to '%s'\n", arg);
                return 1;
            }
            outfile = *++argv;
        } else {
            fprintf(stderr, "unexpected extra argument '%s'\n", arg);
            return 1;
        }
    }

    switch (mode) {
      case TESTS: {
        step_tests();
        break;
      }

      case TILING_BFS:
      case TILING_RASTER:
      case CHEAT: {
        struct genctx gctx[1];
        bool close_output = false;
        int xmin, xmax, ymin, ymax;

        gctx_set_size(gctx, width, height, scale, (mode != TILING_RASTER),
                      &xmin, &xmax, &ymin, &ymax);

        switch (outmode) {
          case SVG:
            gctx->gr = gr_new(outfile, xmin, xmax, ymin, ymax, scale);
            gctx->gr->number_cells = false;
            gctx->gr->four_colour = four_colour;
            gctx->gr->linewidth = linewidth;
            gctx->gr->arcs = arcs;
            gctx->fp = NULL;
            break;
          case PYTHON:
            gctx->gr = NULL;
            if (!strcmp(outfile, "-")) {
                gctx->fp = stdout;
            } else {
                gctx->fp = fopen(outfile, "w");
                close_output = true;
            }
            break;
        }

        gctx->rs = new puzzles::RandomState(random_seed, static_cast<int>(strlen(random_seed)));
        switch (mode) {
          case TILING_RASTER:
            generate_raster(gctx);
            break;
          case TILING_BFS:
            generate_bfs(gctx);
            break;
          case CHEAT:
            periodic_cheat(gctx);
            break;
          default: /* shouldn't happen */
            break;
        }
        delete gctx->rs;
        gr_free(gctx->gr);
        if (close_output)
            fclose(gctx->fp);
        break;
      }

      case HEXES: {
        struct genctx gctx[1];
        int xmin, xmax, ymin, ymax;

        gctx_set_size(gctx, width, height, scale, true,
                      &xmin, &xmax, &ymin, &ymax);

        gctx->gr = gr_new(outfile, xmin, xmax, ymin, ymax, scale);
        gctx->gr->jigsaw_mode = true;
        gctx->gr->number_edges = false;
        gctx->gr->linewidth = linewidth;
        gctx->rs = new puzzles::RandomState(random_seed, static_cast<int>(strlen(random_seed)));
        generate_hexes(gctx);          /* FIXME: bounds */
        delete gctx->rs;
        gr_free(gctx->gr);
        break;
      }
    }
}
