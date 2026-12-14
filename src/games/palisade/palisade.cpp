/*
 * palisade.cpp: Nikoli's `Five Cells' puzzle.
 *
 * See http://nikoli.co.jp/en/puzzles/five_cells.html
 */

#include "puzzles/dsf.hpp"
#include "puzzles/game.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::palisade_game {

using Clue = signed char;
using BorderFlag = unsigned char;
using DsFlags = int;

constexpr Clue kEmpty = static_cast<Clue>(-1);
constexpr float kFlashTime = 0.7f;
constexpr float kDarker = 0.9f;

constexpr int bit(int i) noexcept { return 1 << i; }
constexpr BorderFlag border_bit(int i) noexcept { return static_cast<BorderFlag>(1 << i); }
constexpr BorderFlag kBorderU = border_bit(0);
constexpr BorderFlag kBorderR = border_bit(1);
constexpr BorderFlag kBorderD = border_bit(2);
constexpr BorderFlag kBorderL = border_bit(3);
constexpr int flip_dir(int i) noexcept { return i ^ 2; }
constexpr BorderFlag kBorderMask = kBorderU | kBorderR | kBorderD | kBorderL;
constexpr BorderFlag disabled(BorderFlag b) noexcept { return static_cast<BorderFlag>(b << 4); }

constexpr int border_error(int b) noexcept { return b << 8; }
constexpr int kFlagErrorClue = bit(12);
constexpr int kFlagFlash = bit(13);
constexpr int contains_cursor(int x) noexcept { return x << 14; }

constexpr std::array<int, 4> kDx = { 0, +1,  0, -1 };
constexpr std::array<int, 4> kDy = {-1,  0, +1,  0 };
constexpr std::array<int, 16> kBitCount = {0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4};

constexpr int kComputeJ = -1;

enum Colour {
    COL_BACKGROUND,
    COL_FLASH,
    COL_GRID,
    COL_CLUE = COL_GRID,
    COL_LINE_YES = COL_GRID,
    COL_LINE_MAYBE,
    COL_LINE_NO,
    COL_ERROR,
    NCOLOURS
};

enum EdgeClick {
    MAYBE_LEFT, MAYBE_RIGHT, ON_LEFT, ON_RIGHT, OFF_LEFT, OFF_RIGHT
};

struct Params : Cloneable<Params, GameParams> {
    int w = 5;
    int h = 5;
    int k = 5;

    Params() = default;
    Params(int w_, int h_, int k_) : w(w_), h(h_), k(k_) {}
};

struct SharedState {
    Params params;
    std::vector<Clue> clues;
};

struct State : Cloneable<State, GameState> {
    std::shared_ptr<const SharedState> shared;
    std::vector<BorderFlag> borders; /* length w*h */
    bool completed = false;
    bool cheated = false;
};

struct UI : GameUI {
    /* Half-grid coordinates - (0,0) is top-left corner of top-left square;
     * (1,1) is center of top-left grid square. */
    int x = 1;
    int y = 1;
    bool show = false;
    bool legacy_cursor = false;
    bool clear_complete_regions = false;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    std::vector<DsFlags> grid;

    int margin() const noexcept { return tilesize / 2; }
    int line_width() const noexcept { return (3 * tilesize / 32 > 1) ? (3 * tilesize / 32) : 1; }
    int center() const noexcept { return (tilesize / 2) + line_width() / 2; }
    int from_coord(int c) const noexcept { return (c - margin()) / tilesize; }
};

namespace {

bool out_of_bounds(int x, int y, int w, int h) noexcept {
    return x < 0 || x >= w || y < 0 || y >= h;
}

/* --- Solver ------------------------------------------------------- */

struct SolverCtx {
    const Params &params;
    const std::vector<Clue> &clues;
    std::vector<BorderFlag> &borders;
    DisjointSet dsf;

    SolverCtx(const Params &p, const std::vector<Clue> &c, std::vector<BorderFlag> &b)
        : params(p), clues(c), borders(b), dsf(p.w * p.h) {}

    void connect(int i, int j) { dsf.merge(i, j); }

    bool connected(int i, int j, int dir) {
        if (j == kComputeJ) j = i + kDx[static_cast<std::size_t>(dir)] + params.w * kDy[static_cast<std::size_t>(dir)];
        return dsf.equivalent(i, j);
    }

    void disconnect(int i, int j, int dir) {
        if (j == kComputeJ) j = i + kDx[static_cast<std::size_t>(dir)] + params.w * kDy[static_cast<std::size_t>(dir)];
        borders[static_cast<std::size_t>(i)] |= border_bit(dir);
        borders[static_cast<std::size_t>(j)] |= border_bit(flip_dir(dir));
    }

    bool disconnected(int i, int j, int dir) const noexcept {
        assert(j == kComputeJ || j == i + kDx[static_cast<std::size_t>(dir)] + params.w * kDy[static_cast<std::size_t>(dir)]);
        return (borders[static_cast<std::size_t>(i)] & border_bit(dir)) != 0;
    }

    bool maybe(int i, int j, int dir) {
        assert(j == kComputeJ || j == i + kDx[static_cast<std::size_t>(dir)] + params.w * kDy[static_cast<std::size_t>(dir)]);
        return !disconnected(i, j, dir) && !connected(i, j, dir);
    }
};

void solver_connected_clues_versus_region_size(SolverCtx &ctx) {
    int w = ctx.params.w, h = ctx.params.h, wh = w * h;

    for (int i = 0; i < wh; ++i) {
        if (ctx.clues[static_cast<std::size_t>(i)] == kEmpty) continue;
        for (int dir = 0; dir < 4; ++dir) {
            int j = i + kDx[static_cast<std::size_t>(dir)] + w * kDy[static_cast<std::size_t>(dir)];
            if (ctx.disconnected(i, j, dir)) continue;
            if (ctx.clues[static_cast<std::size_t>(j)] == kEmpty) continue;
            if ((8 - ctx.clues[static_cast<std::size_t>(i)] - ctx.clues[static_cast<std::size_t>(j)] > ctx.params.k) ||
                (ctx.clues[static_cast<std::size_t>(i)] == 3 && ctx.clues[static_cast<std::size_t>(j)] == 3 &&
                 ctx.params.k != 2)) {
                ctx.disconnect(i, j, dir);
            }
        }
    }
}

bool solver_number_exhausted(SolverCtx &ctx) {
    int w = ctx.params.w, h = ctx.params.h, wh = w * h;
    bool changed = false;

    for (int i = 0; i < wh; ++i) {
        Clue clue = ctx.clues[static_cast<std::size_t>(i)];
        if (clue == kEmpty) continue;

        if (kBitCount[ctx.borders[static_cast<std::size_t>(i)] & kBorderMask] == clue) {
            for (int dir = 0; dir < 4; ++dir) {
                int j = i + kDx[static_cast<std::size_t>(dir)] + w * kDy[static_cast<std::size_t>(dir)];
                if (!ctx.maybe(i, j, dir)) continue;
                ctx.connect(i, j);
                changed = true;
            }
            continue;
        }

        int off = 0;
        for (int dir = 0; dir < 4; ++dir) {
            int j = i + kDx[static_cast<std::size_t>(dir)] + w * kDy[static_cast<std::size_t>(dir)];
            if (!ctx.disconnected(i, j, dir) && ctx.connected(i, j, dir))
                ++off;
        }

        if (clue == 4 - off) {
            for (int dir = 0; dir < 4; ++dir) {
                int j = i + kDx[static_cast<std::size_t>(dir)] + w * kDy[static_cast<std::size_t>(dir)];
                if (!ctx.maybe(i, j, dir)) continue;
                ctx.disconnect(i, j, dir);
                changed = true;
            }
        }
    }
    return changed;
}

bool solver_not_too_big(SolverCtx &ctx) {
    int w = ctx.params.w, h = ctx.params.h, wh = w * h;
    bool changed = false;

    for (int i = 0; i < wh; ++i) {
        int size = ctx.dsf.component_size(i);
        for (int dir = 0; dir < 4; ++dir) {
            int j = i + kDx[static_cast<std::size_t>(dir)] + w * kDy[static_cast<std::size_t>(dir)];
            if (!ctx.maybe(i, j, dir)) continue;
            if (size + ctx.dsf.component_size(j) <= ctx.params.k) continue;
            ctx.disconnect(i, j, dir);
            changed = true;
        }
    }
    return changed;
}

bool solver_not_too_small(SolverCtx &ctx) {
    int w = ctx.params.w, h = ctx.params.h, wh = w * h, k = ctx.params.k;
    bool changed = false;
    std::vector<int> outs(static_cast<std::size_t>(wh), -1);

    for (int i = 0; i < wh; ++i) {
        int ci = ctx.dsf.canonify(i);
        if (ctx.dsf.component_size(ci) == k) continue;
        for (int dir = 0; dir < 4; ++dir) {
            int j = i + kDx[static_cast<std::size_t>(dir)] + w * kDy[static_cast<std::size_t>(dir)];
            if (!ctx.maybe(i, j, dir)) continue;
            int cj = ctx.dsf.canonify(j);
            if (outs[static_cast<std::size_t>(ci)] == -1) outs[static_cast<std::size_t>(ci)] = cj;
            else if (outs[static_cast<std::size_t>(ci)] != cj) outs[static_cast<std::size_t>(ci)] = -2;
        }
    }

    for (int i = 0; i < wh; ++i) {
        int j = outs[static_cast<std::size_t>(i)];
        if (i != ctx.dsf.canonify(i)) continue;
        if (j < 0) continue;
        ctx.connect(i, j);
        changed = true;
    }
    return changed;
}

bool solver_no_dangling_edges(SolverCtx &ctx) {
    int w = ctx.params.w, h = ctx.params.h;
    bool changed = false;

    for (int r = 1; r < h; ++r) {
        for (int c = 1; c < w; ++c) {
            int i = r * w + c, j = i - w - 1, noline = 0;
            std::array<int, 4> squares = { i, j, j, i };
            int e = -1, f = -1, de = -1, df = -1;

            for (int dir = 0; dir < 4; ++dir) {
                if (!ctx.connected(squares[static_cast<std::size_t>(dir)], kComputeJ, dir)) {
                    df = dir;
                    f = squares[static_cast<std::size_t>(df)];
                    if (e != -1) continue;
                    e = f;
                    de = df;
                } else {
                    ++noline;
                }
            }

            if (4 - noline == 1) {
                assert(e != -1);
                ctx.disconnect(e, kComputeJ, de);
                changed = true;
                continue;
            }
            if (4 - noline != 2) continue;

            assert(e != -1 && f != -1);
            if (ctx.borders[static_cast<std::size_t>(e)] & border_bit(de)) {
                if (!(ctx.borders[static_cast<std::size_t>(f)] & border_bit(df))) {
                    ctx.disconnect(f, kComputeJ, df);
                    changed = true;
                }
            } else if (ctx.borders[static_cast<std::size_t>(f)] & border_bit(df)) {
                ctx.disconnect(e, kComputeJ, de);
                changed = true;
            }
        }
    }
    return changed;
}

bool solver_equivalent_edges(SolverCtx &ctx) {
    int w = ctx.params.w, h = ctx.params.h, wh = w * h;
    bool changed = false;

    for (int i = 0; i < wh; ++i) {
        Clue clue = ctx.clues[static_cast<std::size_t>(i)];
        if (clue < 1 || clue > 3) continue;

        int n_on = 0, n_off = 0;
        if (clue == 2) {
            for (int dirj = 0; dirj < 4; ++dirj) {
                int j = i + kDx[static_cast<std::size_t>(dirj)] + w * kDy[static_cast<std::size_t>(dirj)];
                if (ctx.disconnected(i, j, dirj)) ++n_on;
                else if (ctx.connected(i, j, dirj)) ++n_off;
            }
        }

        for (int dirj = 0; dirj < 4; ++dirj) {
            int j = i + kDx[static_cast<std::size_t>(dirj)] + w * kDy[static_cast<std::size_t>(dirj)];
            if (!ctx.maybe(i, j, dirj)) continue;

            for (int dirk = dirj + 1; dirk < 4; ++dirk) {
                int k = i + kDx[static_cast<std::size_t>(dirk)] + w * kDy[static_cast<std::size_t>(dirk)];
                if (!ctx.maybe(i, k, dirk)) continue;
                if (!ctx.connected(j, k, -1)) continue;

                if (n_on + 2 > clue) {
                    ctx.connect(i, j);
                    ctx.connect(i, k);
                    changed = true;
                } else if (n_off + 2 > 4 - clue) {
                    ctx.disconnect(i, j, dirj);
                    ctx.disconnect(i, k, dirk);
                    changed = true;
                }
            }
        }
    }
    return changed;
}

void build_dsf(int w, int h, const std::vector<BorderFlag> &border, DisjointSet &dsf, bool black) {
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            auto idx = static_cast<std::size_t>(y * w + x);
            if (x + 1 < w && (black ? !(border[idx] & kBorderR) : (border[idx] & disabled(kBorderR))))
                dsf.merge(y * w + x, y * w + (x + 1));
            if (y + 1 < h && (black ? !(border[idx] & kBorderD) : (border[idx] & disabled(kBorderD))))
                dsf.merge(y * w + x, (y + 1) * w + x);
        }
    }
}

bool is_solved(const Params &params, const std::vector<Clue> &clues,
               const std::vector<BorderFlag> &border) {
    int w = params.w, h = params.h, wh = w * h, k = params.k;
    DisjointSet dsf(wh);
    build_dsf(w, h, border, dsf, true);

    for (int i = 0; i < wh; ++i) {
        if (dsf.component_size(i) != k) return false;
        auto idx = static_cast<std::size_t>(i);
        if (clues[idx] == kEmpty) continue;
        if (clues[idx] != kBitCount[border[idx] & kBorderMask]) return false;
    }

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            auto idx = static_cast<std::size_t>(y * w + x);
            if (x + 1 < w && (border[idx] & kBorderR) && dsf.equivalent(y * w + x, y * w + (x + 1)))
                return false;
            if (y + 1 < h && (border[idx] & kBorderD) && dsf.equivalent(y * w + x, (y + 1) * w + x))
                return false;
        }
    }
    return true;
}

bool solver(const Params &params, const std::vector<Clue> &clues, std::vector<BorderFlag> &borders) {
    SolverCtx ctx(params, clues, borders);
    solver_connected_clues_versus_region_size(ctx);
    bool changed;
    do {
        changed = false;
        changed |= solver_number_exhausted(ctx);
        changed |= solver_not_too_big(ctx);
        changed |= solver_not_too_small(ctx);
        changed |= solver_no_dangling_edges(ctx);
        changed |= solver_equivalent_edges(ctx);
    } while (changed);
    return is_solved(params, clues, borders);
}

void init_borders(int w, int h, std::vector<BorderFlag> &borders) {
    borders.assign(static_cast<std::size_t>(w * h), 0);
    for (int c = 0; c < w; ++c) {
        borders[static_cast<std::size_t>(c)] |= kBorderU;
        borders[static_cast<std::size_t>(w * h - 1 - c)] |= kBorderD;
    }
    for (int r = 0; r < h; ++r) {
        borders[static_cast<std::size_t>(r * w)] |= kBorderL;
        borders[static_cast<std::size_t>(w * h - 1 - r * w)] |= kBorderR;
    }
}

std::string flip_pair(int gx, int gy, BorderFlag f1, int hx, int hy, BorderFlag f2) {
    return "F" + std::to_string(gx) + "," + std::to_string(gy) + "," + std::to_string(f1) +
           "F" + std::to_string(hx) + "," + std::to_string(hy) + "," + std::to_string(f2);
}

int border_colour(DsFlags flags, BorderFlag border) noexcept {
    if (flags & border_error(border)) return COL_ERROR;
    if (flags & border)               return COL_LINE_YES;
    if (flags & disabled(border))     return COL_LINE_NO;
    return COL_LINE_MAYBE;
}

void draw_tile(Drawing dr, const DrawState &ds, int r, int c, DsFlags flags, int clue) {
    int ts = ds.tilesize;
    int lw = ds.line_width();
    int x = ds.margin() + ts * c;
    int y = ds.margin() + ts * r;

    {
        auto guard = dr.scoped_clip(x, y, ts + lw, ts + lw);
        dr.rect(x + lw, y + lw, ts - lw, ts - lw,
                (flags & kFlagFlash) ? COL_FLASH : COL_BACKGROUND);

        if (clue != kEmpty) {
            char buf[2] = { static_cast<char>('0' + clue), '\0' };
            dr.text(x + ds.center(), y + ds.center(), FONT_VARIABLE,
                    ts / 2, ALIGN_VCENTRE | ALIGN_HCENTRE,
                    (flags & kFlagErrorClue) ? COL_ERROR : COL_CLUE, buf);
        }

        dr.rect(x + lw, y,      ts - lw, lw,      border_colour(flags, kBorderU));
        dr.rect(x + ts, y + lw, lw,      ts - lw, border_colour(flags, kBorderR));
        dr.rect(x + lw, y + ts, ts - lw, lw,      border_colour(flags, kBorderD));
        dr.rect(x,      y + lw, lw,      ts - lw, border_colour(flags, kBorderL));
    }
    dr.update(x, y, ts + lw, ts + lw);
}

void compute_cursor_location(const DrawState &ds, int cur_x, int cur_y, bool legacy_cursor,
                             int &center_x, int &center_y, int &w, int &h, bool &corners) noexcept {
    int off_x = cur_x % 2, off_y = cur_y % 2;
    int ts = ds.tilesize;
    int x = ds.margin() + ts * (cur_x / 2);
    int y = ds.margin() + ts * (cur_y / 2);

    enum CurType { TOP_LEFT_CORNER, LEFT_BORDER, TOP_BORDER, TILE_CENTER };
    int cur_type = (off_x << 1) + off_y;

    center_x = x + ((off_x == 0) ? ds.line_width() / 2 : ds.center());
    center_y = y + ((off_y == 0) ? ds.line_width() / 2 : ds.center());

    const std::array<std::pair<int, int>, 4> dims = {{
        { ts / 3,     ts / 3 },
        { ts / 3,     2 * ts / 3 },
        { 2 * ts / 3, ts / 3 },
        { 2 * ts / 3, 2 * ts / 3 },
    }};
    w = dims[static_cast<std::size_t>(cur_type)].first;
    h = dims[static_cast<std::size_t>(cur_type)].second;
    corners = legacy_cursor && cur_type == TILE_CENTER;
}

void draw_cursor(Drawing dr, const DrawState &ds, int cur_x, int cur_y, bool legacy_cursor) {
    int center_x = 0, center_y = 0, w = 0, h = 0;
    bool corners = false;
    compute_cursor_location(ds, cur_x, cur_y, legacy_cursor, center_x, center_y, w, h, corners);

    if (corners)
        dr.rect_corners(center_x, center_y, ds.tilesize / 3, COL_GRID);
    else
        dr.rect_outline(center_x - w / 2, center_y - h / 2, w, h, COL_GRID);

    dr.update(center_x - w / 2, center_y - h / 2, w, h);
}

void print_line(Drawing dr, int x1, int y1, int x2, int y2, int colour, bool full) {
    if (!full) {
        constexpr int kSubdivisions = 8;
        for (int i = 1; i < kSubdivisions; ++i) {
            int x = (x1 * (kSubdivisions - i) + x2 * i) / kSubdivisions;
            int y = (y1 * (kSubdivisions - i) + y2 * i) / kSubdivisions;
            dr.circle(x, y, 3, colour, colour);
        }
    } else {
        dr.line(x1, y1, x2, y2, colour);
    }
}

} // namespace

class PalisadeGame final : public Game {
public:
    const char *name() const override { return "Palisade"; }
    const char *winhelp_topic() const override { return "games.palisade"; }
    const char *htmlhelp_topic() const override { return "palisade"; }
    int preferred_tilesize() const override { return 48; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_prefs() const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    bool wants_statusbar() const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(5, 5, 5);
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<std::array<int, 3>, 4> kPresets = {{
            { 5, 5, 5 }, { 8, 6, 6 }, { 10, 8, 8 }, { 15, 12, 10 },
        }};
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &pr : kPresets) {
            std::string title = std::to_string(pr[0]) + " x " + std::to_string(pr[1]) +
                                ", regions of size " + std::to_string(pr[2]);
            out.push_back({std::move(title), std::make_unique<Params>(pr[0], pr[1], pr[2])});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();
        params.w = params.h = params.k = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            params.h = std::atoi(++p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        }
        if (*p == 'n') params.k = std::atoi(++p);
    }

    std::string encode_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        return std::to_string(p.w) + "x" + std::to_string(p.h) + "n" + std::to_string(p.k);
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::integer("Region size", p.k),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            std::atoi(cfg[2].sval.c_str()));
    }

    const char *validate_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.k < 1) return "Region size must be at least one";
        if (p.w < 1) return "Width must be at least one";
        if (p.h < 1) return "Height must be at least one";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";
        int wh = p.w * p.h;
        if (wh % p.k) return "Region size must divide grid area";
        if (!full) return nullptr;
        if (p.k == wh) return "Region size must be less than the grid area";
        assert(p.k < wh);
        if (p.k == 2 && p.w != 1 && p.h != 1)
            return "Region size can't be two unless width or height is one";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h, wh = w * h, k = p.k;

        std::vector<Clue> numbers(static_cast<std::size_t>(wh));
        std::vector<BorderFlag> rim, scratch_borders;
        init_borders(w, h, rim);

        std::vector<int> shuf(static_cast<std::size_t>(wh));
        for (int i = 0; i < wh; ++i) shuf[static_cast<std::size_t>(i)] = i;
        rs.shuffle(std::span<int>(shuf));

        static_assert(('@' & kBorderMask) == 0);
        std::string soln(static_cast<std::size_t>(wh + 1), '@');
        soln[0] = 'S';

        using DsfPtr = std::unique_ptr<DSF, decltype(&dsf_free)>;
        DsfPtr dsf(nullptr, &dsf_free);

        do {
            std::fill(soln.begin() + 1, soln.end(), '@');
            dsf.reset(divvy_rectangle(w, h, k, rs.raw()));

            for (int r = 0; r < h; ++r) {
                for (int c = 0; c < w; ++c) {
                    int i = r * w + c;
                    numbers[static_cast<std::size_t>(i)] = 0;
                    for (int dir = 0; dir < 4; ++dir) {
                        int rr = r + kDy[static_cast<std::size_t>(dir)];
                        int cc = c + kDx[static_cast<std::size_t>(dir)];
                        int ii = rr * w + cc;
                        if (out_of_bounds(cc, rr, w, h) || !dsf_equivalent(dsf.get(), i, ii)) {
                            ++numbers[static_cast<std::size_t>(i)];
                            soln[static_cast<std::size_t>(i + 1)] |= static_cast<char>(border_bit(dir));
                        }
                    }
                }
            }
            scratch_borders = rim;
        } while (!solver(p, numbers, scratch_borders));

        for (int i = 0; i < wh; ++i) {
            int j = shuf[static_cast<std::size_t>(i)];
            Clue copy = numbers[static_cast<std::size_t>(j)];
            scratch_borders = rim;
            numbers[static_cast<std::size_t>(j)] = kEmpty;
            if (!solver(p, numbers, scratch_borders))
                numbers[static_cast<std::size_t>(j)] = copy;
        }

        aux = std::move(soln);

        std::string output;
        output.reserve(static_cast<std::size_t>(wh));
        int r = 0;
        for (int i = 0; i < wh; ++i) {
            if (numbers[static_cast<std::size_t>(i)] != kEmpty) {
                while (r > 0) {
                    while (r > 26) {
                        output.push_back('z');
                        r -= 26;
                    }
                    output.push_back(static_cast<char>('a' - 1 + r));
                    r = 0;
                }
                output.push_back(static_cast<char>('0' + numbers[static_cast<std::size_t>(i)]));
            } else {
                ++r;
            }
        }
        return output;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int wh = p.w * p.h, squares = 0;

        for (char ch : desc) {
            auto uch = static_cast<unsigned char>(ch);
            if (std::islower(uch)) {
                squares += ch - 'a' + 1;
            } else if (std::isdigit(uch)) {
                if (ch > '4') {
                    static char buf[] = "Invalid (too large) number: '5'";
                    buf[sizeof(buf) - 3] = ch;
                    return buf;
                }
                ++squares;
            } else if (std::isprint(uch)) {
                static char buf[] = "Invalid character in data: '?'";
                buf[sizeof(buf) - 3] = ch;
                return buf;
            } else {
                return "Invalid (unprintable) character in data";
            }
        }
        if (squares > wh) return "Data describes too many squares";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int wh = p.w * p.h;
        auto shared = std::make_shared<SharedState>();
        shared->params = p;
        shared->clues.assign(static_cast<std::size_t>(wh), kEmpty);

        int i = 0;
        for (char ch : desc) {
            auto uch = static_cast<unsigned char>(ch);
            if (std::isdigit(uch))
                shared->clues[static_cast<std::size_t>(i++)] = static_cast<Clue>(ch - '0');
            else if (std::isalpha(uch))
                i += ch - 'a' + 1;
        }

        auto st = std::make_unique<State>();
        st->shared = std::move(shared);
        init_borders(p.w, p.h, st->borders);
        st->completed = (p.k == wh);
        st->cheated = false;
        return st;
    }

    std::optional<std::string> solve(const GameState &orig, const GameState &,
                                     const char *aux, const char **error) const override {
        if (aux) return std::string(aux);

        const auto &st = static_cast<const State &>(orig);
        const Params &p = st.shared->params;
        int wh = p.w * p.h;

        std::vector<BorderFlag> borders;
        init_borders(p.w, p.h, borders);
        if (solver(p, st.shared->clues, borders)) {
            std::string move;
            move.reserve(static_cast<std::size_t>(wh + 1));
            move.push_back('S');
            for (int i = 0; i < wh; ++i)
                move.push_back(static_cast<char>(borders[static_cast<std::size_t>(i)] | '@'));
            return move;
        }
        if (error) *error = "Sorry, I can't solve this puzzle";
        return std::nullopt;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.shared->params.w, h = st.shared->params.h;
        constexpr int cw = 4, ch = 2;
        int gw = cw * w + 2, gh = ch * h + 1, len = gw * gh;
        std::string board(static_cast<std::size_t>(len), ' ');

        for (int r = 0; r < h; ++r) {
            for (int c = 0; c < w; ++c) {
                int cell = r * ch * gw + cw * c;
                int center = cell + gw * ch / 2 + cw / 2;
                int i = r * w + c;
                Clue clue = st.shared->clues[static_cast<std::size_t>(i)];
                BorderFlag b = st.borders[static_cast<std::size_t>(i)];

                if (clue != kEmpty)
                    board[static_cast<std::size_t>(center)] = static_cast<char>('0' + clue);
                board[static_cast<std::size_t>(cell)] = '+';

                if (b & kBorderU)
                    std::fill_n(board.begin() + cell + 1, cw - 1, '-');
                else if (b & disabled(kBorderU))
                    board[static_cast<std::size_t>(cell + cw / 2)] = 'x';

                if (b & kBorderL)
                    board[static_cast<std::size_t>(cell + gw)] = '|';
                else if (b & disabled(kBorderL))
                    board[static_cast<std::size_t>(cell + gw)] = 'x';
            }
            for (int c = 0; c < ch; ++c) {
                board[static_cast<std::size_t>((r * ch + c) * gw + gw - 2)] = c ? '|' : '+';
                board[static_cast<std::size_t>((r * ch + c) * gw + gw - 1)] = '\n';
            }
        }
        std::copy_n(board.begin(), gw, board.begin() + (len - gw));
        return board;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->show = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        const auto &ui = static_cast<const UI &>(gui);
        return {
            ConfigField::choices("Cursor mode", ":Half-grid:Full-grid",
                                 ui.legacy_cursor ? 1 : 0, "cursor-mode", ":half:full"),
            ConfigField::boolean("Automatically clear edges in completed regions",
                                 ui.clear_complete_regions, "clear-complete-regions"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        auto &ui = static_cast<UI &>(gui);
        ui.legacy_cursor = (cfg[0].selected != 0);
        ui.clear_complete_regions = cfg[1].bval;
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int w = state.shared->params.w, h = state.shared->params.h;
        bool control = (button & MOD_CTRL) != 0;
        bool shift = (button & MOD_SHFT) != 0;

        button = STRIP_BUTTON_MODIFIERS(button);

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            int gx = ds.from_coord(x), gy = ds.from_coord(y);
            int px = (x - ds.margin()) % ds.tilesize;
            int py = (y - ds.margin()) % ds.tilesize;
            int possible = kBorderMask;

            if (out_of_bounds(gx, gy, w, h)) return MoveResult::none();

            possible &= ~(2 * px < ds.tilesize ? kBorderR : kBorderL);
            possible &= ~(2 * py < ds.tilesize ? kBorderD : kBorderU);
            px = std::min(px, ds.tilesize - px);
            py = std::min(py, ds.tilesize - py);
            possible &= ~(px < py ? (kBorderU | kBorderD) : (kBorderL | kBorderR));

            int dir = 0;
            for (; dir < 4 && border_bit(dir) != possible; ++dir) {}
            if (dir == 4) return MoveResult::none();

            ui.x = std::clamp(2 * gx + 1 + kDx[static_cast<std::size_t>(dir)], 1, 2 * w - 1);
            ui.y = std::clamp(2 * gy + 1 + kDy[static_cast<std::size_t>(dir)], 1, 2 * h - 1);

            int hx = gx + kDx[static_cast<std::size_t>(dir)];
            int hy = gy + kDy[static_cast<std::size_t>(dir)];
            if (out_of_bounds(hx, hy, w, h)) return MoveResult::none();

            ui.show = false;

            BorderFlag b = state.borders[static_cast<std::size_t>(gy * w + gx)];
            int mode = (button == RIGHT_BUTTON ? 1 : 0) |
                       (((b & border_bit(dir)) >> dir) << 1) |
                       (((b & disabled(border_bit(dir))) >> dir) >> 2);

            switch (mode) {
            case MAYBE_LEFT:
            case ON_RIGHT:
                return MoveResult::move(flip_pair(gx, gy, border_bit(dir),
                                                  hx, hy, border_bit(flip_dir(dir))));
            case MAYBE_RIGHT:
            case OFF_LEFT:
                return MoveResult::move(flip_pair(gx, gy, disabled(border_bit(dir)),
                                                  hx, hy, disabled(border_bit(flip_dir(dir)))));
            case ON_LEFT:
                return MoveResult::move(
                    flip_pair(gx, gy, border_bit(dir), hx, hy, border_bit(flip_dir(dir))) +
                    flip_pair(gx, gy, disabled(border_bit(dir)), hx, hy, disabled(border_bit(flip_dir(dir)))));
            case OFF_RIGHT:
                return MoveResult::move(
                    flip_pair(gx, gy, disabled(border_bit(dir)), hx, hy, disabled(border_bit(flip_dir(dir)))) +
                    flip_pair(gx, gy, border_bit(dir), hx, hy, border_bit(flip_dir(dir))));
            }
        }

        if (IS_CURSOR_MOVE(button)) {
            if (ui.legacy_cursor && (control || shift)) {
                int i = (ui.y / 2) * w + (ui.x / 2);
                ui.show = true;
                int nx = ui.x / 2, ny = ui.y / 2;
                move_cursor(button, &nx, &ny, w, h, false, nullptr);
                if (out_of_bounds(nx, ny, w, h)) return MoveResult::none();

                int dir = 0;
                for (; dir < 4; ++dir)
                    if (kDx[static_cast<std::size_t>(dir)] == nx - ui.x / 2 &&
                        kDy[static_cast<std::size_t>(dir)] == ny - ui.y / 2)
                        break;
                if (dir == 4) return MoveResult::none();

                BorderFlag flag = 0;
                if (control) flag |= border_bit(dir);
                if (shift) flag |= disabled(border_bit(dir));

                BorderFlag newflag = static_cast<BorderFlag>(state.borders[static_cast<std::size_t>(i)] ^ flag);
                if ((newflag & border_bit(dir)) && (newflag & disabled(border_bit(dir))))
                    return MoveResult::none();

                BorderFlag oppflag = 0;
                if (control) oppflag |= border_bit(flip_dir(dir));
                if (shift) oppflag |= disabled(border_bit(flip_dir(dir)));
                return MoveResult::move(flip_pair(ui.x / 2, ui.y / 2, flag, nx, ny, oppflag));
            } else {
                int mdx = (button == CURSOR_LEFT) ? -1 : ((button == CURSOR_RIGHT) ? +1 : 0);
                int mdy = (button == CURSOR_DOWN) ? +1 : ((button == CURSOR_UP)    ? -1 : 0);

                if (ui.legacy_cursor) {
                    mdx *= 2;
                    mdy *= 2;
                    ui.x |= 1;
                    ui.y |= 1;
                }
                ui.show = true;
                ui.x = std::clamp(ui.x + mdx, 1, 2 * w - 1);
                ui.y = std::clamp(ui.y + mdy, 1, 2 * h - 1);
                return MoveResult::ui_update();
            }
        } else if (IS_CURSOR_SELECT(button)) {
            int px = ui.x % 2, py = ui.y % 2;
            int gx = ui.x / 2, gy = ui.y / 2;
            int dir = (px == 0) ? 3 : 0; /* left = 3; up = 0 */
            int hx = gx + kDx[static_cast<std::size_t>(dir)];
            int hy = gy + kDy[static_cast<std::size_t>(dir)];

            if (!ui.show) {
                ui.show = true;
                return MoveResult::ui_update();
            }
            if (px == py)
                return MoveResult::no_effect();

            BorderFlag b = state.borders[static_cast<std::size_t>(gy * w + gx)];
            int mode = (button == CURSOR_SELECT2 ? 1 : 0) |
                       (((b & border_bit(dir)) >> dir) << 1) |
                       (((b & disabled(border_bit(dir))) >> dir) >> 2);

            switch (mode) {
            case MAYBE_LEFT:
            case ON_LEFT:
            case ON_RIGHT:
                return MoveResult::move(flip_pair(gx, gy, border_bit(dir),
                                                  hx, hy, border_bit(flip_dir(dir))));
            case MAYBE_RIGHT:
            case OFF_LEFT:
            case OFF_RIGHT:
                return MoveResult::move(flip_pair(gx, gy, disabled(border_bit(dir)),
                                                  hx, hy, disabled(border_bit(flip_dir(dir)))));
            }
        }
        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.shared->params.w, h = state.shared->params.h, wh = w * h;
        auto ret = std::make_unique<State>(state);

        if (!move.empty() && move[0] == 'S') {
            if (static_cast<int>(move.size()) != wh + 1) return nullptr;
            for (int i = 0; i < wh; ++i) {
                auto ch = static_cast<BorderFlag>(move[static_cast<std::size_t>(i + 1)]);
                ret->borders[static_cast<std::size_t>(i)] =
                    static_cast<BorderFlag>((ch & kBorderMask) | disabled(static_cast<BorderFlag>(~ch & kBorderMask)));
            }
            ret->cheated = ret->completed = true;
            return ret;
        }

        std::string mstr(move);
        const char *p = mstr.c_str();
        int nchars = 0, x = 0, y = 0, flag = 0;
        while (std::sscanf(p, "F%d,%d,%d%n", &x, &y, &flag, &nchars) == 3 &&
               !out_of_bounds(x, y, w, h)) {
            p += nchars;
            for (int i = 0; i < 4; ++i) {
                if ((flag & border_bit(i)) &&
                    out_of_bounds(x + kDx[static_cast<std::size_t>(i)],
                                  y + kDy[static_cast<std::size_t>(i)], w, h))
                    return nullptr;
            }
            ret->borders[static_cast<std::size_t>(y * w + x)] ^= static_cast<BorderFlag>(flag);
        }
        if (*p) return nullptr;

        if (!ret->completed)
            ret->completed = is_solved(ret->shared->params, ret->shared->clues, ret->borders);
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        DrawState tmp;
        tmp.tilesize = tilesize;
        x = p.w * tilesize + tmp.line_width() + 2 * tmp.margin();
        y = p.h * tilesize + tmp.line_width() + 2 * tmp.margin();
    }

    void set_size(Drawing, GameDrawState &gds,
                  const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, -1, COL_FLASH);

        ret[COL_GRID] = {0.0f, 0.0f, 0.0f};
        ret[COL_ERROR] = {1.0f, 0.0f, 0.0f};

        const RGB &bg = ret[COL_BACKGROUND];
        ret[COL_LINE_MAYBE] = {bg.r * kDarker, bg.g * kDarker, 0.0f};
        ret[COL_LINE_NO] = {bg.r * kDarker, bg.g * kDarker, bg.b * kDarker};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &) const override {
        return std::make_unique<DrawState>();
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        int w = state.shared->params.w, h = state.shared->params.h, wh = w * h;
        int k = state.shared->params.k;
        bool flash = (static_cast<int>(flashtime * 5.0f / kFlashTime) % 2) != 0;

        if (ds.grid.empty()) {
            int lw = ds.line_width();
            int bgw = w * ds.tilesize + lw + 2 * ds.margin();
            int bgh = h * ds.tilesize + lw + 2 * ds.margin();

            for (int r = 0; r <= h; ++r)
                for (int c = 0; c <= w; ++c)
                    dr.rect(ds.margin() + ds.tilesize * c, ds.margin() + ds.tilesize * r,
                            lw, lw, COL_GRID);
            dr.update(0, 0, bgw, bgh);

            ds.grid.assign(static_cast<std::size_t>(wh), ~0);
            dr.status_bar("Region size: " + std::to_string(k));
        }

        DisjointSet black_border_dsf(wh), yellow_border_dsf(wh);
        build_dsf(w, h, state.borders, black_border_dsf, true);
        build_dsf(w, h, state.borders, yellow_border_dsf, false);

        for (int r = 0; r < h; ++r) {
            for (int c = 0; c < w; ++c) {
                int i = r * w + c;
                auto idx = static_cast<std::size_t>(i);
                Clue clue = state.shared->clues[idx];
                bool force_uncertain_edges_off =
                    ui.clear_complete_regions && black_border_dsf.component_size(i) == k;
                int on = kBitCount[state.borders[idx] & kBorderMask];
                int off = force_uncertain_edges_off
                              ? 4 - on
                              : kBitCount[(state.borders[idx] >> 4) & kBorderMask];

                DsFlags flags = state.borders[idx];
                if (flash) flags |= kFlagFlash;
                if (clue != kEmpty && (on > clue || clue > 4 - off))
                    flags |= kFlagErrorClue;

                if (ui.show) {
                    for (int u = 0; u < 3; ++u)
                        for (int v = 0; v < 3; ++v)
                            if (ui.x == 2 * c + u && ui.y == 2 * r + v)
                                flags |= contains_cursor(bit(3 * u + v));
                }

                for (int dir = 0; dir < 4; ++dir) {
                    int rr = r + kDy[static_cast<std::size_t>(dir)];
                    int cc = c + kDx[static_cast<std::size_t>(dir)];
                    int ii = rr * w + cc;
                    if (out_of_bounds(cc, rr, w, h)) continue;

                    if (((yellow_border_dsf.component_size(i) > k ||
                          yellow_border_dsf.component_size(ii) > k) &&
                         yellow_border_dsf.canonify(i) != yellow_border_dsf.canonify(ii)) ||
                        ((black_border_dsf.component_size(i) < k ||
                          black_border_dsf.component_size(ii) < k) &&
                         black_border_dsf.canonify(i) != black_border_dsf.canonify(ii)) ||
                        ((state.borders[idx] & border_bit(dir)) &&
                         (yellow_border_dsf.canonify(i) == yellow_border_dsf.canonify(ii) ||
                          (black_border_dsf.component_size(i) <= k &&
                           black_border_dsf.canonify(i) == black_border_dsf.canonify(ii))))) {
                        flags |= border_error(border_bit(dir));
                    }
                }

                if (force_uncertain_edges_off)
                    flags |= static_cast<int>(kBorderMask) << 4;

                if (flags == ds.grid[idx]) continue;
                ds.grid[idx] = flags;
                draw_tile(dr, ds, r, c, flags, clue);
            }
        }

        if (ui.show)
            draw_cursor(dr, ds, ui.x, ui.y, ui.legacy_cursor);
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (newst.completed && !newst.cheated && !oldst.completed)
            return kFlashTime;
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.show) {
            int center_x = 0, center_y = 0;
            bool corners = false;
            compute_cursor_location(ds, ui.x, ui.y, ui.legacy_cursor,
                                    center_x, center_y, *w, *h, corners);
            *x = center_x - *w / 2;
            *y = center_y - *h / 2;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *ui, float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 700, ui, pw, ph); /* 7mm, like loopy */
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.shared->params.w, h = state.shared->params.h;
        int ink = print_mono_colour(dr.raw(), 0);
        DrawState ds;
        ds.tilesize = tilesize;

        for (int r = 0; r < h; ++r) {
            for (int c = 0; c < w; ++c) {
                int x = ds.margin() + tilesize * c;
                int y = ds.margin() + tilesize * r;
                auto idx = static_cast<std::size_t>(r * w + c);
                Clue clue = state.shared->clues[idx];
                BorderFlag b = state.borders[idx];

                if (clue != kEmpty) {
                    char buf[2] = { static_cast<char>('0' + clue), '\0' };
                    dr.text(x + ds.center(), y + ds.center(), FONT_VARIABLE,
                            tilesize / 2, ALIGN_VCENTRE | ALIGN_HCENTRE, ink, buf);
                }

                print_line(dr, x,            y,            x + tilesize, y,            ink, (b & kBorderU) != 0);
                print_line(dr, x + tilesize, y,            x + tilesize, y + tilesize, ink, (b & kBorderR) != 0);
                print_line(dr, x,            y + tilesize, x + tilesize, y + tilesize, ink, (b & kBorderD) != 0);
                print_line(dr, x,            y,            x,            y + tilesize, ink, (b & kBorderL) != 0);
            }
        }

        for (int r = 1; r < h; ++r) {
            for (int c = 1; c < w; ++c) {
                int j = r * w + c, i = j - 1 - w;
                int x = ds.margin() + tilesize * c;
                int y = ds.margin() + tilesize * r;
                if (state.borders[static_cast<std::size_t>(i)] & (kBorderD | kBorderR)) continue;
                if (state.borders[static_cast<std::size_t>(j)] & (kBorderU | kBorderL)) continue;
                dr.circle(x, y, 3, ink, ink);
            }
        }
    }
};

} // namespace puzzles::palisade_game

PUZZLES_REGISTER_GAME(palisade, puzzles::palisade_game::PalisadeGame)
