/*
 * Code to generate patches of the aperiodic 'hat' tiling discovered
 * in 2023.
 *
 * This uses the 'combinatorial coordinates' system documented in my
 * public article
 * https://www.chiark.greenend.org.uk/~sgtatham/quasiblog/aperiodic-tilings/
 *
 * The internal document auxiliary/doc/hats.html also contains an
 * explanation of the basic ideas of this algorithm (less polished but
 * containing more detail).
 *
 * Neither of those documents can really be put in a source file,
 * because they just have too many complicated diagrams. So read at
 * least one of those first; the comments in here will refer to it.
 *
 * Discoverers' website: https://cs.uwaterloo.ca/~csk/hat/
 * Preprint of paper:    https://arxiv.org/abs/2303.10798
 */

#include <algorithm>
#include <assert.h>
#ifdef NO_TGMATH_H
#  include <math.h>
#else
#  include <tgmath.h>
#endif
#include <optional>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "puzzles.h"
#include "puzzles/random.hpp"
#include "hat.h"
#include "hat-internal.h"

KiteEnum::KiteEnum(int w_, int h_)
{
    Kite start = { {0,0}, {0, 3}, {3, 0}, {2, 2} };

    for (size_t i = 0; i < KE_NKEEP; i++)
        recent[i] = start;          /* initialise to *something* */
    curr_index = 0;
    curr = &recent[curr_index];
    state = 1;
    w = w_;
    h = h_;
    x = 0;
    y = 0;
}

bool KiteEnum::next()
{
    KiteEnum *s = this;
    unsigned lastbut1 = s->last_index;
    s->last_index = s->curr_index;
    s->curr_index = (s->curr_index + 1) % KE_NKEEP;
    s->curr = &s->recent[s->curr_index];

    switch (s->state) {
        /* States 1,2,3 walk rightwards along the upper side of a
         * horizontal grid line with a pointy kite end at the start
         * point */
      case 1:
        s->last_step = KS_F_RIGHT;
        s->state = 2;
        break;

      case 2:
        if (s->x+1 >= s->w) {
            s->last_step = KS_F_RIGHT;
            s->state = 4;
            break;
        }
        s->last_step = KS_RIGHT;
        s->state = 3;
        s->x++;
        break;

      case 3:
        s->last_step = KS_RIGHT;
        s->state = 1;
        break;

        /* State 4 is special: we've just moved up into a row below a
         * grid line, but we can't produce the rightmost tile of that
         * row because it's not adjacent any tile so far emitted. So
         * instead, emit the second-rightmost tile, and next time,
         * we'll emit the rightmost. */
      case 4:
        s->last_step = KS_LEFT;
        s->state = 5;
        break;

        /* And now we have to emit the third-rightmost tile relative
         * to the last but one tile we emitted (the one from state 2,
         * not state 4). */
      case 5:
        s->last_step = KS_RIGHT;
        s->last_index = lastbut1;
        s->state = 6;
        break;

        /* Now states 6-8 handle the general case of walking leftwards
         * along the lower side of a line, starting from a
         * right-angled kite end. */
      case 6:
        if (s->x <= 0) {
            if (s->y+1 >= s->h) {
                s->state = 0;
                return false;
            }
            s->last_step = KS_RIGHT;
            s->state = 9;
            s->y++;
            break;
        }
        s->last_step = KS_F_RIGHT;
        s->state = 7;
        s->x--;
        break;

      case 7:
        s->last_step = KS_RIGHT;
        s->state = 8;
        break;

      case 8:
        s->last_step = KS_RIGHT;
        s->state = 6;
        break;

        /* States 9,10,11 walk rightwards along the upper side of a
         * horizontal grid line with a right-angled kite end at the
         * start point. This time there's no awkward transition from
         * the previous row. */
      case 9:
        s->last_step = KS_RIGHT;
        s->state = 10;
        break;

      case 10:
        s->last_step = KS_RIGHT;
        s->state = 11;
        break;

      case 11:
        if (s->x+1 >= s->w) {
            /* Another awkward transition to the next row, where we
             * have to generate it based on the previous state-9 tile.
             * But this time at least we generate the rightmost tile
             * of the new row, so the next states will be simple. */
            s->last_step = KS_F_RIGHT;
            s->last_index = lastbut1;
            s->state = 12;
            break;
        }
        s->last_step = KS_F_RIGHT;
        s->state = 9;
        s->x++;
        break;

        /* States 12,13,14 walk leftwards along the upper edge of a
         * horizontal grid line with a pointy kite end at the start
         * point */
      case 12:
        s->last_step = KS_F_RIGHT;
        s->state = 13;
        break;

      case 13:
        if (s->x <= 0) {
            if (s->y+1 >= s->h) {
                s->state = 0;
                return false;
            }
            s->last_step = KS_LEFT;
            s->state = 1;
            s->y++;
            break;
        }
        s->last_step = KS_RIGHT;
        s->state = 14;
        s->x--;
        break;

      case 14:
        s->last_step = KS_RIGHT;
        s->state = 12;
        break;

      default:
        return false;
    }

    *s->curr = kite_step(s->recent[s->last_index], s->last_step);
    return true;
}

/*
 * The actual tables.
 */
#include "hat-tables.h"

/*
 * One set of tables that we write by hand: the permitted ways to
 * extend the coordinate system outwards from a given metatile.
 *
 * One obvious approach would be to make a table of all the places
 * each metatile can appear in the expansion of another (e.g. H can be
 * subtile 0, 1 or 2 of another H, subtile 0 of a T, or 0 or 1 of a P
 * or an F), and when we need to decide what our current topmost tile
 * turns out to be a subtile of, choose equiprobably at random from
 * those options.
 *
 * That's what I did originally, but a better approach is to skew the
 * probabilities. We'd like to generate our patch of actual tiling
 * uniformly at random, in the sense that if you selected uniformly
 * from a very large region of the plane, the distribution of possible
 * finite patches of tiling would converge to some limit as that
 * region tended to infinity, and we'd be picking from that limiting
 * distribution on finite patches.
 *
 * For this we have to refer back to the original paper, which
 * indicates the subset of each metatile's expansion that can be
 * considered to 'belong' to that metatile, such that every subtile
 * belongs to exactly one parent metatile, and the overlaps are
 * eliminated. Reading out the diagrams from their Figure 2.8:
 *
 * - H: we discard three of the outer F subtiles, in the symmetric
 *    positions index by our coordinates as 7, 10, 11. So we keep the
 *    remaining subtiles {0,1,2,3,4,5,6,8,9,12}, which consist of
 *    three H, one T, three P and three F.
 *
 * - T: only the central H expanded from a T is considered to belong
 *   to it, so we just keep {0}, a single H.
 *
 * - P: we discard everything intersected by a long edge of the
 *   parallelogram, leaving the central three tiles and the endmost
 *   pair of F. That is, we keep {0,1,4,5,10}, consisting of two H,
 *   one P and two F.
 *
 * - F: looks like P at one end, and we retain the corresponding set
 *   of tiles there, but at the other end we keep the two F on either
 *   side of the endmost one. So we keep {0,1,3,6,8,10}, consisting of
 *   two H, one P and _three_ F.
 *
 * Adding up the tile numbers gives us this matrix system:
 *
 * (H_1)   (3 1 2 2)(H_0)
 * (T_1) = (1 0 0 0)(T_0)
 * (P_1)   (3 0 1 1)(P_0)
 * (F_1)   (3 0 2 3)(F_0)
 *
 * which says that if you have a patch of metatiling consisting of H_0
 * H tiles, T_0 T tiles etc, then this matrix shows the number H_1 of
 * smaller H tiles, etc, expanded from it.
 *
 * If you expand _many_ times, that's equivalent to raising the matrix
 * to a power:
 *
 *                  n
 * (H_n)   (3 1 2 2) (H_0)
 * (T_n) = (1 0 0 0) (T_0)
 * (P_n)   (3 0 1 1) (P_0)
 * (F_n)   (3 0 2 3) (F_0)
 *
 * The limiting distribution of metatiles is obtained by looking at
 * the four-way ratio between H_n, T_n, P_n and F_n as n tends to
 * infinity. To calculate this, we find the eigenvalues and
 * eigenvectors of the matrix, and extract the eigenvector
 * corresponding to the eigenvalue of largest magnitude. (Things get
 * more complicated in cases where there isn't a _unique_ eigenvalue
 * of largest magnitude, but here, there is.)
 *
 * That eigenvector is
 *
 *   [          1          ]      [ 1                      ]
 *   [ (7 - 3 sqrt(5)) / 2 ]  ~=  [ 0.14589803375031545538 ]
 *   [    3 sqrt(5) - 6    ]      [ 0.70820393249936908922 ]
 *   [ (9 - 3 sqrt(5)) / 2 ]      [ 1.14589803375031545538 ]
 *
 * So those are the limiting relative proportions of metatiles.
 *
 * So if we have a particular metatile, how likely is it for its
 * parent to be one of those? We have to adjust by the number of
 * metatiles of each type that each tile has as its children. For
 * example, the P and F tiles have one P child each, but the H has
 * three P children. So if we have a P, the proportion of H in its
 * potential ancestry is three times what's shown here. (And T can't
 * occur at all as a parent.)
 *
 * In other words, we should choose _each coordinate_ with probability
 * corresponding to one of those numbers (scaled down so they all sum
 * to 1). Continuing to use P as an example, it will be:
 *
 *  - child 4 of H with relative probability 1
 *  - child 5 of H with relative probability 1
 *  - child 6 of H with relative probability 1
 *  - child 4 of P with relative probability 0.70820393249936908922
 *  - child 3 of F with relative probability 1.14589803375031545538
 *
 * and then we obtain the true probabilities by scaling those values
 * down so that they sum to 1.
 *
 * The tables below give a reasonable approximation in 32-bit
 * integers to these proportions.
 */

typedef struct MetatilePossibleParent {
    TileType type;
    unsigned index;
    unsigned long probability;
} MetatilePossibleParent;

/* The above probabilities scaled up by 10000000 */
#define PROB_H 10000000
#define PROB_T  1458980
#define PROB_P  7082039
#define PROB_F 11458980

static const MetatilePossibleParent parents_H[] = {
    { TT_H,  0, PROB_H },
    { TT_H,  1, PROB_H },
    { TT_H,  2, PROB_H },
    { TT_T,  0, PROB_T },
    { TT_P,  0, PROB_P },
    { TT_P,  1, PROB_P },
    { TT_F,  0, PROB_F },
    { TT_F,  1, PROB_F },
};
static const MetatilePossibleParent parents_T[] = {
    { TT_H,  3, PROB_H },
};
static const MetatilePossibleParent parents_P[] = {
    { TT_H,  4, PROB_H },
    { TT_H,  5, PROB_H },
    { TT_H,  6, PROB_H },
    { TT_P,  4, PROB_P },
    { TT_F,  3, PROB_F },
};
static const MetatilePossibleParent parents_F[] = {
    { TT_H,  8, PROB_H },
    { TT_H,  9, PROB_H },
    { TT_H, 12, PROB_H },
    { TT_P,  5, PROB_P },
    { TT_P, 10, PROB_P },
    { TT_F,  6, PROB_F },
    { TT_F,  8, PROB_F },
    { TT_F, 10, PROB_F },
};

static const MetatilePossibleParent *const possible_parents[] = {
    parents_H, parents_T, parents_P, parents_F,
};
static const size_t n_possible_parents[] = {
    lenof(parents_H), lenof(parents_T), lenof(parents_P), lenof(parents_F),
};

/*
 * Similarly, we also want to choose our absolute starting hat with
 * close to uniform probability, which again we do by looking at the
 * limiting ratio of the metatile types, and this time, scaling by the
 * number of hats in each metatile.
 *
 * We cheatingly use the same MetatilePossibleParent struct, because
 * it's got all the right fields, even if it has an inappropriate
 * name.
 */
static const MetatilePossibleParent starting_hats[] = {
    { TT_H,  0, PROB_H },
    { TT_H,  1, PROB_H },
    { TT_H,  2, PROB_H },
    { TT_H,  3, PROB_H },
    { TT_T,  0, PROB_P },
    { TT_P,  0, PROB_P },
    { TT_P,  1, PROB_P },
    { TT_F,  0, PROB_F },
    { TT_F,  1, PROB_F },
};

#undef PROB_H
#undef PROB_T
#undef PROB_P
#undef PROB_F

static const MetatilePossibleParent *choose_mpp(
    random_state *rs, const MetatilePossibleParent *parents, size_t nparents)
{
    /*
     * If we needed to do this _efficiently_, we'd rewrite all those
     * tables above as cumulative frequency tables and use binary
     * search. But this happens about log n times in a grid of area n,
     * so it hardly matters, and it's easier to keep the tables
     * legible.
     */
    unsigned long limit = 0, value;
    size_t i;

    for (i = 0; i < nparents; i++)
        limit += parents[i].probability;

    value = rs->upto(limit);

    for (i = 0; i+1 < nparents; i++) {
        if (value < parents[i].probability)
            return &parents[i];
        value -= parents[i].probability;
    }

    assert(i == nparents - 1);
    assert(value < parents[i].probability);
    return &parents[i];
}

HatContext::HatContext(random_state *rs_)
{
    const MetatilePossibleParent *starting_hat = choose_mpp(
        rs_, starting_hats, lenof(starting_hats));

    rs = rs_;
    prototype.c.resize(3);
    prototype.c[2].type = starting_hat->type;
    prototype.c[2].index = -1;
    prototype.c[1].type = TT_HAT;
    prototype.c[1].index = starting_hat->index;
    prototype.c[0].type = TT_KITE;
    prototype.c[0].index = rs_->upto(HAT_KITES);
}

static inline int metatile_char_to_enum(char metatile)
{
    return (metatile == 'H' ? TT_H :
            metatile == 'T' ? TT_T :
            metatile == 'P' ? TT_P :
            metatile == 'F' ? TT_F : -1);
}

HatContext::HatContext(const HatPatchParams &hp)
{
    rs = nullptr;
    assert(hp.coords.size() >= 3);

    prototype.c.resize(hp.coords.size() + 1);
    for (size_t i = 0; i < hp.coords.size(); i++)
        prototype.c[i].index = hp.coords[i];

    prototype.c[hp.coords.size()].type =
        static_cast<TileType>(metatile_char_to_enum(hp.final_metatile));
    prototype.c[hp.coords.size()].index = -1;

    prototype.c[0].type = TT_KITE;
    prototype.c[1].type = TT_HAT;

    for (size_t i = hp.coords.size() - 1; i > 1; i--) {
        TileType metatile = prototype.c[i+1].type;
        assert(hp.coords[i] < nchildren[metatile]);
        prototype.c[i].type = children[metatile][hp.coords[i]];
    }

    assert(hp.coords[0] < 8);
}

/*
 * Extend hc until it has at least n coordinates in, by copying from
 * prototype if needed, and extending prototype if needed in
 * order to do that.
 */
void HatContext::extend_coords(HatCoords &hc, size_t n)
{
    if (prototype.c.size() < n) {
        prototype.c.reserve(n);
        while (prototype.c.size() < n) {
            TileType type = prototype.c.back().type;
            assert(prototype.c.back().index == -1);
            const MetatilePossibleParent *parent;

            if (rs)
                parent = choose_mpp(rs, possible_parents[type],
                                    n_possible_parents[type]);
            else
                parent = possible_parents[type];

            prototype.c.back().index = parent->index;
            prototype.c.push_back(HatCoord{-1, parent->type});
        }
    }

    hc.c.reserve(n);
    while (hc.c.size() < n) {
        size_t sz = hc.c.size();
        assert(hc.c[sz - 1].index == -1);
        assert(hc.c[sz - 1].type == prototype.c[sz - 1].type);
        hc.c[sz - 1].index = prototype.c[sz - 1].index;
        hc.c.push_back(HatCoord{-1, prototype.c[sz].type});
    }
}

/*
 * The actual system for finding the coordinates of an adjacent kite.
 */

/*
 * Kitemap step: ensure we have enough coordinates to know two levels
 * of meta-tiling, and use the kite map for the outer layer to move
 * around the individual kites. If this fails, return std::nullopt.
 */
static std::optional<HatCoords> try_step_coords_kitemap(
    HatContext &ctx, HatCoords &hc_in, KiteStep step)
{
    ctx.extend_coords(hc_in, 4);
    hat_coords_debug("  try kitemap  ", hc_in, "\n");
    unsigned kite = hc_in.c[0].index;
    unsigned hat = hc_in.c[1].index;
    unsigned meta = hc_in.c[2].index;
    TileType meta2type = hc_in.c[3].type;
    const KitemapEntry *ke = &kitemap[meta2type][
        kitemap_index(step, kite, hat, meta)];
    if (ke->kite >= 0) {
        /*
         * Success! We've got coordinates for the next kite in this
         * direction.
         */
        HatCoords hc_out = hc_in;

        hc_out.c[2].index = ke->meta;
        hc_out.c[2].type = children[meta2type][ke->meta];
        hc_out.c[1].index = ke->hat;
        hc_out.c[1].type = TT_HAT;
        hc_out.c[0].index = ke->kite;
        hc_out.c[0].type = TT_KITE;

        hat_coords_debug("  success!     ", hc_out, "\n");
        return hc_out;
    }

    return std::nullopt;
}

/*
 * Recursive metamap step. Try using the metamap to rewrite the
 * coordinates at hc.c[depth] and hc.c[depth+1] (using the metamap
 * for the tile type described in hc.c[depth+2]). If successful,
 * recurse back down to see if this led to a successful step via the
 * kitemap. If even that fails (so that we need to try a higher-order
 * metamap rewrite), return std::nullopt.
 */
static std::optional<HatCoords> try_step_coords_metamap(
    HatContext &ctx, HatCoords &hc_in, KiteStep step, size_t depth)
{
    std::optional<HatCoords> hc_tmp;

    ctx.extend_coords(hc_in, depth+3);
#ifdef HAT_COORDS_DEBUG
    fprintf(stderr, "  try meta %-4d", (int)depth);
    hat_coords_debug("", hc_in, "\n");
#endif
    unsigned meta_orig = hc_in.c[depth].index;
    unsigned meta2_orig = hc_in.c[depth+1].index;
    TileType meta3type = hc_in.c[depth+2].type;

    unsigned meta = meta_orig, meta2 = meta2_orig;

    while (true) {
        const MetamapEntry *me;
        HatCoords &hc_curr = hc_tmp ? *hc_tmp : hc_in;

        auto hc_out = (depth > 2)
            ? try_step_coords_metamap(ctx, hc_curr, step, depth - 1)
            : try_step_coords_kitemap(ctx, hc_curr, step);
        if (hc_out)
            return hc_out;

        me = &metamap[meta3type][metamap_index(meta, meta2)];
        assert(me->meta != -1);
        if (me->meta == static_cast<int>(meta_orig) &&
            me->meta2 == static_cast<int>(meta2_orig))
            return std::nullopt;

        meta = me->meta;
        meta2 = me->meta2;

        if (!hc_tmp)
            hc_tmp = hc_in;

        hc_tmp->c[depth+1].index = meta2;
        hc_tmp->c[depth+1].type = children[meta3type][meta2];
        hc_tmp->c[depth].index = meta;
        hc_tmp->c[depth].type = children[hc_tmp->c[depth+1].type][meta];

        hat_coords_debug("  rewritten -> ", *hc_tmp, "\n");
    }
}

/*
 * The top-level algorithm for finding the next tile.
 */
HatCoords HatContext::step(HatCoords &hc_in, KiteStep step)
{
#ifdef HAT_COORDS_DEBUG
    static const char *const directions[] = {
        " left\n", " right\n", " forward left\n", " forward right\n" };
    hat_coords_debug("step start     ", hc_in, directions[step]);
#endif

    /*
     * First, just try a kitemap step immediately. If that succeeds,
     * we're done.
     */
    if (auto hc_out = try_step_coords_kitemap(*this, hc_in, step))
        return *hc_out;

    /*
     * Otherwise, try metamap rewrites at successively higher layers
     * until one works. Each one will recurse back down to the
     * kitemap, as described above.
     */
    for (size_t depth = 2;; depth++) {
        if (auto hc_out = try_step_coords_metamap(*this, hc_in, step, depth))
            return *hc_out;
    }
}

/*
 * Generate a random set of parameters for a tiling of a given size.
 */
void HatPatchParams::randomise(int w, int h, random_state *rs)
{
    HatContext ctx(rs);
    HatCoords coords_buf[KE_NKEEP];
    KiteEnum s(w, h);

    coords_buf[s.curr_index] = ctx.initial_coords();

    while (s.next()) {
        coords_buf[s.curr_index] = ctx.step(
            coords_buf[s.last_index], s.last_step);
    }

    size_t n = ctx.prototype.c.size() - 1;
    coords.resize(n);
    for (size_t i = 0; i < n; i++)
        coords[i] = static_cast<unsigned char>(ctx.prototype.c[i].index);
    final_metatile = tilechars[ctx.prototype.c[n].type];
}

const char *HatPatchParams::validate() const
{
    if (coords.size() < 3)
        return "Grid parameters require at least three coordinates";
    if (metatile_char_to_enum(final_metatile) < 0)
        return "Grid parameters contain an invalid final metatile";
    if (coords[0] >= 8)
        return "Grid parameters contain an invalid kite index";

    TileType metatile = static_cast<TileType>(metatile_char_to_enum(final_metatile));
    for (size_t i = coords.size() - 1; i > 1; i--) {
        if (coords[i] >= nchildren[metatile])
            return "Grid parameters contain an invalid metatile index";
        metatile = children[metatile][coords[i]];
    }

    if (coords[1] >= hats_in_metatile[metatile])
        return "Grid parameters contain an invalid hat index";

    return nullptr;
}

void maybe_report_hat(int w, int h, Kite kite, const HatCoords &hc,
                      internal_hat_callback_fn cb, void *cbctx)
{
    Kite kite0;
    Point vertices[14];
    size_t i, j;
    bool reversed = false;
    int coords[28];

    /* Only iterate from kite #0 of a hat */
    if (hc.c[0].index != 0)
        return;
    kite0 = kite;

    /*
     * Identify reflected hats: they are always hat #3 of an H
     * metatile. If we find one, reflect the starting kite so that the
     * kite_step operations below will go in the other direction.
     */
    if (hc.c[2].type == TT_H && hc.c[1].index == 3) {
        reversed = true;
        Point tmp = kite.left;
        kite.left = kite.right;
        kite.right = tmp;
    }

    vertices[0] = kite.centre;
    vertices[1] = kite.right;
    vertices[2] = kite.outer;
    vertices[3] = kite.left;
    kite = kite_left(kite);            /* now on kite #1 */
    kite = kite_forward_right(kite);   /* now on kite #2 */
    vertices[4] = kite.centre;
    kite = kite_right(kite);           /* now on kite #3 */
    vertices[5] = kite.right;
    vertices[6] = kite.outer;
    kite = kite_forward_left(kite);    /* now on kite #4 */
    vertices[7] = kite.left;
    vertices[8] = kite.centre;
    kite = kite_right(kite);           /* now on kite #5 */
    kite = kite_right(kite);           /* now on kite #6 */
    kite = kite_right(kite);           /* now on kite #7 */
    vertices[9] = kite.right;
    vertices[10] = kite.outer;
    vertices[11] = kite.left;
    kite = kite_left(kite);            /* now on kite #6 again */
    vertices[12] = kite.outer;
    vertices[13] = kite.left;

    if (reversed) {
        /* For a reversed kite, also reverse the vertex order, so that
         * we report every polygon in a consistent orientation */
        for (i = 0, j = 13; i < j; i++, j--) {
            Point tmp = vertices[i];
            vertices[i] = vertices[j];
            vertices[j] = tmp;
        }
    }

    /*
     * Convert from our internal coordinate system into the orthogonal
     * one used in this module's external API. In the same loop, we
     * might as well do the bounds check.
     */
    for (i = 0; i < 14; i++) {
        Point v = vertices[i];
        int x = (v.x * 2 + v.y) / 3, y = v.y;

        if (x < 0 || x > 4*w || y < 0 || y > 6*h)
            return;       /* a vertex of this kite is out of bounds */

        coords[2*i] = x;
        coords[2*i+1] = y;
    }

    cb(cbctx, kite0, hc, coords);
}

struct internal_ctx {
    hat_tile_callback_fn external_cb;
    void *external_cbctx;
};
static void report_hat(void *vctx, Kite kite0, const HatCoords &hc, int *coords)
{
    struct internal_ctx *ctx = (struct internal_ctx *)vctx;
    ctx->external_cb(ctx->external_cbctx, 14, coords);
}

/*
 * Generate a hat tiling from a previously generated set of parameters.
 */
void HatPatchParams::generate(int w, int h,
                              hat_tile_callback_fn cb, void *cbctx) const
{
    HatContext ctx(*this);
    HatCoords coords_buf[KE_NKEEP];
    KiteEnum s(w, h);
    struct internal_ctx report_hat_ctx{cb, cbctx};

    coords_buf[s.curr_index] = ctx.initial_coords();
    maybe_report_hat(w, h, *s.curr, coords_buf[s.curr_index],
                     report_hat, &report_hat_ctx);

    while (s.next()) {
        coords_buf[s.curr_index] = ctx.step(
            coords_buf[s.last_index], s.last_step);
        maybe_report_hat(w, h, *s.curr, coords_buf[s.curr_index],
                         report_hat, &report_hat_ctx);
    }
}
