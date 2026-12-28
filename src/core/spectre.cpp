/*
 * Code to generate patches of the aperiodic 'spectre' tiling
 * discovered in 2023.
 *
 * Resources about the tiling from its discoverers:
 * https://cs.uwaterloo.ca/~csk/spectre/
 * https://arxiv.org/abs/2305.17743
 *
 * Writeup of the generation algorithm:
 * https://www.chiark.greenend.org.uk/~sgtatham/quasiblog/aperiodic-spectre/
 */

#include <algorithm>
#include <cassert>
#include <cstring>
#include <set>

#include "puzzles.h"
#include "puzzles/random.hpp"

#include "spectre-internal.h"

#include "spectre-tables-manual.h"
#include "spectre-tables-auto.h"

static const char *const letters =
    #define STRINGIFY(x) #x
    HEX_LETTERS(STRINGIFY)
    #undef STRINGIFY
    ;

bool spectre_valid_hex_letter(char letter)
{
    return strchr(letters, letter) != NULL;
}

static Hex hex_from_letter(char letter)
{
    char buf[2];
    buf[0] = letter;
    buf[1] = '\0';
    return static_cast<Hex>(strcspn(letters, buf));
}

static char hex_to_letter(unsigned char letter)
{
    return letters[letter];
}

struct HexData {
    const struct MapEntry *hexmap, *hexin, *specmap, *specin;
    const struct MapEdge *hexedges, *specedges;
    const Hex *subhexes;
    const struct Possibility *poss;
    size_t nposs;
};

static const struct HexData hexdata[] = {
    #define HEXDATA_ENTRY(x) { hexmap_##x, hexin_##x, specmap_##x, \
            specin_##x, hexedges_##x, specedges_##x, subhexes_##x, \
            poss_##x, lenof(poss_##x) },
    HEX_LETTERS(HEXDATA_ENTRY)
    #undef HEXDATA_ENTRY
};

static const struct Possibility *choose_poss(
    random_state *rs, const struct Possibility *poss, size_t nposs)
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

    for (i = 0; i < nposs; i++)
        limit += poss[i].prob;

    value = rs->upto(limit);

    for (i = 0; i+1 < nposs; i++) {
        if (value < poss[i].prob)
            return &poss[i];
        value -= poss[i].prob;
    }

    assert(i == nposs - 1);
    assert(value < poss[i].prob);
    return &poss[i];
}

void Spectre::place(Point u, Point v, int index_of_u)
{
    /* Vector from u to v */
    Point disp = point_sub(v, u);

    for (size_t i = 0; i < 14; i++) {
        vertices[(i + index_of_u) % 14] = u;
        u = point_add(u, disp);
        disp = point_mul(disp, point_rot(
                             spectre_angles[(i + 1 + index_of_u) % 14]));
    }
}

std::unique_ptr<Spectre> SpectreContext::initial_spectre() const
{
    auto spec = std::make_unique<Spectre>();
    spec->place(start_vertices[0], start_vertices[1], 0);
    spec->sc = prototype;
    return spec;
}

std::unique_ptr<Spectre> SpectreContext::adjacent_spectre(
    const Spectre &src_spec, unsigned src_edge, unsigned *dst_edge_out)
{
    unsigned dst_edge;
    auto dst_spec = std::make_unique<Spectre>();
    dst_spec->sc = src_spec.sc;
    step(dst_spec->sc, src_edge, &dst_edge);
    dst_spec->place(src_spec.vertices[(src_edge+1) % 14],
                    src_spec.vertices[src_edge], dst_edge);
    if (dst_edge_out)
        *dst_edge_out = dst_edge;
    return dst_spec;
}

struct SpectreCmp {
    bool operator()(const Spectre *a, const Spectre *b) const noexcept {
        /* We should only ever need to compare the first two vertices of
         * any Spectre, because those force the rest */
        for (size_t i = 0; i < 2; i++) {
            for (size_t j = 0; j < 4; j++) {
                int ac = a->vertices[i].coeffs[j], bc = b->vertices[i].coeffs[j];
                if (ac != bc)
                    return ac < bc;
            }
        }
        return false;
    }
};

void SpectreContext::set_start_vertices(int orient)
{
    Point minus_sqrt3 = point_add(point_rot(5), point_rot(-5));
    Point basicedge = point_mul(point_add(point_rot(0), point_rot(-3)),
                                point_rot(orient));
    Point diagonal = point_add(basicedge, point_mul(basicedge, point_rot(-3)));
    start_vertices[0] = point_mul(diagonal, minus_sqrt3);
    start_vertices[1] = point_add(start_vertices[0], basicedge);
    orientation = orient;
}

SpectreContext::SpectreContext(random_state *rs_)
    : rs(rs_)
{
    const struct Possibility *poss = choose_poss(rs_, poss_spectre, lenof(poss_spectre));
    prototype.index = poss->lo;
    prototype.c.push_back(HexCoord{-1, static_cast<Hex>(poss->hi)});

    set_start_vertices(rs_->upto(6) * 2 + prototype.index);
}

SpectreContext::SpectreContext(const SpectrePatchParams &ps)
{
    prototype.index = ps.coords[0];
    prototype.c.resize(ps.coords.size());
    for (size_t i = 1; i < ps.coords.size(); i++)
        prototype.c[i-1].index = ps.coords[i];
    prototype.c[ps.coords.size()-1].index = -1;

    prototype.c[ps.coords.size()-1].type = hex_from_letter(ps.final_hex);
    for (size_t i = ps.coords.size() - 1; i-- > 0 ;) {
        const struct HexData *h = &hexdata[prototype.c[i+1].type];
        prototype.c[i].type = h->subhexes[prototype.c[i].index];
    }

    set_start_vertices(ps.orientation);
}

/*
 * Extend sc until it has at least n coordinates in, by copying from
 * prototype if needed, and extending prototype if needed in
 * order to do that.
 */
void SpectreContext::extend_coords(SpectreCoords &sc, size_t n)
{
    if (prototype.c.size() < n) {
        prototype.c.reserve(n);
        while (prototype.c.size() < n) {
            const struct HexData *h = &hexdata[prototype.c.back().type];
            if (!rs) {
                owned_rs = std::make_unique<puzzles::RandomState>("dummy", 5);
                rs = owned_rs.get();
            }

            const struct Possibility *poss = choose_poss(rs, h->poss, h->nposs);
            prototype.c.back().index = poss->lo;
            prototype.c.push_back(HexCoord{-1, static_cast<Hex>(poss->hi)});
        }
    }

    sc.c.reserve(n);
    while (sc.c.size() < n) {
        size_t sz = sc.c.size();
        assert(sc.c[sz - 1].index == -1);
        assert(sc.c[sz - 1].type == prototype.c[sz - 1].type);
        sc.c[sz - 1].index = prototype.c[sz - 1].index;
        sc.c.push_back(HexCoord{-1, prototype.c[sz].type});
    }
}

void SpectreContext::step_hex(SpectreCoords &sc, size_t depth,
                              unsigned edge, unsigned *outedge)
{
    const struct HexData *h;
    const struct MapEntry *m;

    extend_coords(sc, depth+2);

    assert(0 <= sc.c[depth].index);
    assert(sc.c[depth].index < static_cast<int>(num_subhexes(sc.c[depth].type)));
    assert(edge < 6);

    h = &hexdata[sc.c[depth+1].type];
    m = &h->hexmap[6 * sc.c[depth].index + edge];
    if (!m->internal) {
        unsigned recedge;
        const struct MapEdge *me;
        step_hex(sc, depth+1, m->hi, &recedge);
        assert(recedge < 6);
        h = &hexdata[sc.c[depth+1].type];
        me = &h->hexedges[recedge];
        assert(m->lo < me->len);
        m = &h->hexin[me->startindex + me->len - 1 - m->lo];
        assert(m->internal);
    }
    sc.c[depth].index = m->hi;
    sc.c[depth].type = h->subhexes[sc.c[depth].index];
    *outedge = m->lo;

    if (depth == 0) {
        unsigned char new_hex_colour;

        if (!((edge ^ sc.incoming_hex_edge) & 1)) {
            new_hex_colour = sc.prev_hex_colour;
        } else {
            new_hex_colour = 0+1+2 - sc.hex_colour - sc.prev_hex_colour;
        }

        sc.prev_hex_colour = sc.hex_colour;
        sc.hex_colour = new_hex_colour;
        sc.incoming_hex_edge = m->lo;
    }
}

void SpectreContext::step(SpectreCoords &sc, unsigned edge, unsigned *outedge)
{
    const struct HexData *h;
    const struct MapEntry *m;

    assert(0 <= sc.index);
    assert(sc.index < static_cast<int>(num_spectres(sc.c[0].type)));
    assert(edge < 14);

    h = &hexdata[sc.c[0].type];
    m = &h->specmap[14 * sc.index + edge];

    while (!m->internal) {
        unsigned recedge;
        const struct MapEdge *me;
        step_hex(sc, 0, m->hi, &recedge);
        assert(recedge < 6);
        h = &hexdata[sc.c[0].type];
        me = &h->specedges[recedge];
        assert(m->lo < me->len);
        m = &h->specin[me->startindex + me->len - 1 - m->lo];
    }
    sc.index = m->hi;
    *outedge = m->lo;
}

void SpectreContext::generate(bool (*callback)(void *cbctx, const Spectre *spec),
                              void *cbctx)
{
    std::vector<std::unique_ptr<Spectre>> owned;
    std::set<Spectre *, SpectreCmp> placed;
    Spectre *qhead = nullptr, *qtail = nullptr;

    {
        auto spec_ptr = initial_spectre();
        Spectre *spec = spec_ptr.get();
        owned.push_back(std::move(spec_ptr));
        placed.insert(spec);

        if (callback(cbctx, spec))
            qhead = qtail = spec;
    }

    while (qhead) {
        Spectre *spec = qhead;

        for (unsigned edge = 0; edge < 14; edge++) {
            auto new_spec_ptr = adjacent_spectre(*spec, edge, nullptr);
            Spectre *new_spec = new_spec_ptr.get();

            if (placed.find(new_spec) != placed.end())
                continue;

            if (!callback(cbctx, new_spec))
                continue;

            placed.insert(new_spec);
            owned.push_back(std::move(new_spec_ptr));
            qtail->next = new_spec;
            qtail = new_spec;
        }

        qhead = qhead->next;
    }
}

const char *SpectrePatchParams::validate() const
{
    if (coords.empty())
        return "expected at least one numeric coordinate";
    if (!spectre_valid_hex_letter(final_hex))
        return "invalid final hexagon type";

    Hex h = hex_from_letter(final_hex);
    for (size_t i = coords.size(); i-- > 0 ;) {
        unsigned limit = (i == 0) ? num_spectres(h) : num_subhexes(h);
        if (coords[i] >= limit)
            return "coordinate out of range";

        if (i > 0)
            h = hexdata[h].subhexes[coords[i]];
    }

    return nullptr;
}

struct SpectreCallbackContext {
    int xoff, yoff;
    Coord xmin, xmax, ymin, ymax;

    spectre_tile_callback_fn external_cb;
    void *external_cbctx;
};

static bool spectre_internal_callback(void *vctx, const Spectre *spec)
{
    struct SpectreCallbackContext *ctx = (struct SpectreCallbackContext *)vctx;
    size_t i;
    int output_coords[4*14];

    for (i = 0; i < 14; i++) {
        Point p = spec->vertices[i];
        Coord x = point_x(p), y = point_y(p);
        if (coord_cmp(x, ctx->xmin) < 0 || coord_cmp(x, ctx->xmax) > 0 ||
            coord_cmp(y, ctx->ymin) < 0 || coord_cmp(y, ctx->ymax) > 0)
            return false;

        output_coords[4*i + 0] = ctx->xoff + x.c1;
        output_coords[4*i + 1] = x.cr3;
        output_coords[4*i + 2] = ctx->yoff - y.c1;
        output_coords[4*i + 3] = -y.cr3;
    }

    if (ctx->external_cb)
        ctx->external_cb(ctx->external_cbctx, output_coords);

    return true;
}

static void spectre_set_bounds(struct SpectreCallbackContext *cbctx,
                               int w, int h)
{
    cbctx->xoff = w/2;
    cbctx->yoff = h/2;
    cbctx->xmin.c1 = -cbctx->xoff;
    cbctx->xmax.c1 = -cbctx->xoff + w;
    cbctx->ymin.c1 = cbctx->yoff - h;
    cbctx->ymax.c1 = cbctx->yoff;
    cbctx->xmin.cr3 = 0;
    cbctx->xmax.cr3 = 0;
    cbctx->ymin.cr3 = 0;
    cbctx->ymax.cr3 = 0;
}

void SpectrePatchParams::randomise(int w, int h, random_state *rs)
{
    SpectreContext ctx(rs);
    struct SpectreCallbackContext cbctx[1];

    spectre_set_bounds(cbctx, w, h);
    cbctx->external_cb = nullptr;
    cbctx->external_cbctx = nullptr;

    ctx.generate(spectre_internal_callback, cbctx);

    orientation = ctx.orientation;
    size_t n = ctx.prototype.c.size();
    coords.resize(n);
    coords[0] = static_cast<unsigned char>(ctx.prototype.index);
    for (size_t i = 1; i < n; i++)
        coords[i] = static_cast<unsigned char>(ctx.prototype.c[i-1].index);
    final_hex = hex_to_letter(ctx.prototype.c[n-1].type);
}

void SpectrePatchParams::generate(
    int w, int h, spectre_tile_callback_fn external_cb,
    void *external_cbctx) const
{
    SpectreContext ctx(*this);
    struct SpectreCallbackContext cbctx[1];

    spectre_set_bounds(cbctx, w, h);
    cbctx->external_cb = external_cb;
    cbctx->external_cbctx = external_cbctx;

    ctx.generate(spectre_internal_callback, cbctx);
}
