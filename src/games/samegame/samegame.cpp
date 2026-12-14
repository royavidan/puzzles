/*
 * samegame.cpp: 'same game' -- try to remove all the coloured squares by
 * selecting regions of contiguous colours.
 */

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace puzzles::samegame_game {

constexpr int kPreferredTileSize = 32;
constexpr int kHighlightWidth = 2;
constexpr float kFlashFrame = 0.13f;

enum Colour {
    COL_BACKGROUND,
    COL_1, COL_2, COL_3, COL_4, COL_5, COL_6, COL_7, COL_8, COL_9,
    COL_IMPOSSIBLE, COL_SEL, COL_HIGHLIGHT, COL_LOWLIGHT,
    NCOLOURS
};

/* These flags must be unique across all uses; in State, UI, and DrawState
 * (as they all get combined in DrawState). */
constexpr int TILE_COLMASK    = 0x00ff;
constexpr int TILE_SELECTED   = 0x0100; /* used in ui and drawstate */
constexpr int TILE_JOINRIGHT  = 0x0200; /* used in drawstate */
constexpr int TILE_JOINDOWN   = 0x0400; /* used in drawstate */
constexpr int TILE_JOINDIAG   = 0x0800; /* used in drawstate */
constexpr int TILE_HASSEL     = 0x1000; /* used in drawstate */
constexpr int TILE_IMPOSSIBLE = 0x2000; /* used in drawstate */

/* scoresub is 1 or 2 (for (n-1)^2 or (n-2)^2) */
struct Params : Cloneable<Params, GameParams> {
    int w = 5;
    int h = 5;
    int ncols = 3;
    int scoresub = 2;
    bool soluble = true;

    Params() = default;
    Params(int w_, int h_, int ncols_, int scoresub_, bool soluble_)
        : w(w_), h(h_), ncols(ncols_), scoresub(scoresub_), soluble(soluble_) {}
};

struct State : Cloneable<State, GameState> {
    Params params;
    int n = 0;
    Grid2D<int> tiles; /* colour only */
    int score = 0;
    bool complete = false;
    bool impossible = false;

    int col(int x, int y) const noexcept { return tiles(x, y) & TILE_COLMASK; }
};

struct UI : GameUI {
    Params params;
    Grid2D<int> tiles; /* selected-ness only */
    int nselected = 0;
    int xsel = 0;
    int ysel = 0;
    bool displaysel = false;

    int is_sel(int x, int y) const noexcept { return tiles(x, y) & TILE_SELECTED; }
};

struct DrawState : GameDrawState {
    bool started = false;
    int bgcolour = -1;
    int tileinner = 0;
    int tilegap = 0;
    Grid2D<int> tiles; /* contains colour and flags */

    int tilesize() const noexcept { return tileinner + tilegap; }
    int border() const noexcept { return tilesize() / 2; }
    int coord(int c) const noexcept { return c * tilesize() + border(); }
    int from_coord(int c) const noexcept {
        return (c - border() + tilesize()) / tilesize() - 1;
    }
};

namespace {

int npoints(const Params &params, int nsel) noexcept {
    int sdiff = nsel - params.scoresub;
    return (sdiff > 0) ? sdiff * sdiff : 0;
}

MoveResult move_cursor_result(int button, int &x, int &y, int maxw, int maxh,
                              bool wrap, bool *visible) {
    char *r = move_cursor(button, &x, &y, maxw, maxh, wrap, visible);
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    return MoveResult::none();
}

/*
 * Guaranteed-soluble grid generator.
 */
void gen_grid(int w, int h, int nc, std::vector<int> &grid, Random rs) {
    int wh = w * h;
    int tc = nc + 1;
    std::vector<int> list(static_cast<std::size_t>(wh + w));
    std::vector<int> grid2(static_cast<std::size_t>(wh));
    bool ok = false;

    do {
        /*
         * Start with two or three squares - depending on parity of w*h
         * - of a random colour.
         */
        std::fill(grid.begin(), grid.end(), 0);
        int j = 2 + (wh % 2);
        int c = 1 + static_cast<int>(rs.upto(static_cast<unsigned long>(nc)));
        if (j <= w) {
            for (int i = 0; i < j; ++i)
                grid[(h - 1) * w + i] = c;
        } else {
            assert(j <= h);
            for (int i = 0; i < j; ++i)
                grid[(h - 1 - i) * w] = c;
        }

        /*
         * Now repeatedly insert a two-square blob in the grid, of
         * whatever colour will go at the position we chose.
         */
        while (true) {
            int n = 0;

            /*
             * Build up a list of insertion points. Each point is
             * encoded as y*w+x; insertion points between columns are
             * encoded as h*w+x.
             */
            if (grid[wh - 1] == 0) {
                for (int i = 0; i < w; ++i) {
                    list[n++] = wh + i;
                    if (grid[(h - 1) * w + i] == 0)
                        break;
                }
            }

            /* Now look for places to insert within columns. */
            for (int i = 0; i < w; ++i) {
                if (grid[(h - 1) * w + i] == 0)
                    break;
                if (grid[i] != 0)
                    continue;
                for (j = h; j-- > 0;) {
                    list[n++] = j * w + i;
                    if (grid[j * w + i] == 0)
                        break;
                }
            }

            if (n == 0)
                break;

            /*
             * Go through the list one element at a time in random order,
             * and attempt to insert something there.
             */
            while (n-- > 0) {
                int i = static_cast<int>(rs.upto(static_cast<unsigned long>(n + 1)));
                int pos = list[i];
                list[i] = list[n];

                int x = pos % w;
                int y = pos / w;

                grid2 = grid;

                if (y == h) {
                    for (int col = w - 1; col > x; --col)
                        for (int row = 0; row < h; ++row)
                            grid2[row * w + col] = grid2[row * w + (col - 1)];
                    for (int row = 0; row < h; ++row)
                        grid2[row * w + x] = 0;
                    --y;
                }

                for (int row = 0; row + 1 <= y; ++row)
                    grid2[row * w + x] = grid2[(row + 1) * w + x];

                /* Pick our square colour so it doesn't match any neighbours. */
                {
                    std::array<int, 4> wrongcol{};
                    int nwrong = 0;

                    if (x > 0) wrongcol[nwrong++] = grid2[y * w + (x - 1)];
                    if (x + 1 < w) wrongcol[nwrong++] = grid2[y * w + (x + 1)];
                    if (y > 0) wrongcol[nwrong++] = grid2[(y - 1) * w + x];
                    if (y + 1 < h) wrongcol[nwrong++] = grid2[(y + 1) * w + x];

                    int unique_count = 0;
                    for (int ii = 0;; ++ii) {
                        int best = -1;
                        int min_val = (unique_count > 0) ? wrongcol[unique_count - 1] : 0;
                        for (int kk = ii; kk < nwrong; ++kk) {
                            if (wrongcol[kk] > min_val &&
                                (best == -1 || wrongcol[kk] < wrongcol[best]))
                                best = kk;
                        }
                        if (best >= 0) {
                            int v = wrongcol[best];
                            wrongcol[best] = wrongcol[unique_count];
                            wrongcol[unique_count++] = v;
                        } else {
                            break;
                        }
                    }
                    nwrong = unique_count;

                    if (nwrong == nc)
                        continue;

                    c = 1 + static_cast<int>(rs.upto(static_cast<unsigned long>(nc - nwrong)));
                    for (int ii = 0; ii < nwrong; ++ii) {
                        if (c >= wrongcol[ii])
                            ++c;
                        else
                            break;
                    }
                }

                grid2[y * w + x] = tc;

                /* Attempt to extend left, right, or up. */
                std::array<int, 4> dirs{};
                int ndirs = 0;
                if (x > 0 &&
                    grid2[y * w + (x - 1)] != c &&
                    grid2[x - 1] == 0 &&
                    (y + 1 >= h || grid2[(y + 1) * w + (x - 1)] != c) &&
                    (y + 1 >= h || grid2[(y + 1) * w + (x - 1)] != 0) &&
                    (x <= 1 || grid2[y * w + (x - 2)] != c))
                    dirs[ndirs++] = -1;
                if (x + 1 < w &&
                    grid2[y * w + (x + 1)] != c &&
                    grid2[x + 1] == 0 &&
                    (y + 1 >= h || grid2[(y + 1) * w + (x + 1)] != c) &&
                    (y + 1 >= h || grid2[(y + 1) * w + (x + 1)] != 0) &&
                    (x + 2 >= w || grid2[y * w + (x + 2)] != c))
                    dirs[ndirs++] = +1;
                if (y > 0 &&
                    grid2[x] == 0 &&
                    (x <= 0 || grid2[(y - 1) * w + (x - 1)] != c) &&
                    (x + 1 >= w || grid2[(y - 1) * w + (x + 1)] != c)) {
                    dirs[ndirs++] = 0;
                    dirs[ndirs++] = 0;
                }

                if (ndirs == 0)
                    continue;

                int dir = dirs[rs.upto(static_cast<unsigned long>(ndirs))];

                for (int row = 0; row + 1 <= y; ++row)
                    grid2[row * w + x + dir] = grid2[(row + 1) * w + x + dir];
                grid2[y * w + x + dir] = tc;

                /* Check remaining sub-area parities. */
                {
                    int nerrs = 0, nfix = 0, k = 0;
                    for (int col = 0; col < w; ++col) {
                        if (grid2[(h - 1) * w + col] == 0) {
                            if (h % 2) ++nfix;
                            continue;
                        }
                        int row = 0;
                        while (row < h && grid2[row * w + col] == 0) ++row;
                        assert(row < h);
                        if (row == 0) {
                            if (k % 2) ++nerrs;
                            k = 0;
                        } else {
                            k += row;
                        }
                    }
                    if (k % 2) ++nerrs;
                    if (nerrs > nfix)
                        continue;
                }

                /* Verify validity of the inverse move and fill tc with c. */
                {
                    bool move_ok = true;
                    int fillstart = -1, ntc = 0;

                    for (int x1 = 0, x2 = 0; x2 < w; ++x2) {
                        bool usedcol = false;
                        int y1 = h - 1;
                        for (int y2 = h - 1; y2 >= 0; --y2) {
                            if (grid2[y2 * w + x2] == tc) {
                                ++ntc;
                                if (fillstart == -1)
                                    fillstart = y2 * w + x2;
                                if ((y2 + 1 < h && grid2[(y2 + 1) * w + x2] == c) ||
                                    (y2 - 1 >= 0 && grid2[(y2 - 1) * w + x2] == c) ||
                                    (x2 + 1 < w && grid2[y2 * w + x2 + 1] == c) ||
                                    (x2 - 1 >= 0 && grid2[y2 * w + x2 - 1] == c)) {
                                    move_ok = false;
                                }
                                continue;
                            }
                            if (grid2[y2 * w + x2] == 0)
                                break;
                            usedcol = true;
                            if (grid2[y2 * w + x2] != grid[y1 * w + x1])
                                move_ok = false;
                            --y1;
                        }

                        if (usedcol) {
                            while (y1 >= 0) {
                                if (grid[y1 * w + x1] != 0)
                                    move_ok = false;
                                --y1;
                            }
                        }
                        if (!move_ok)
                            break;
                        if (usedcol)
                            ++x1;
                    }

                    if (!move_ok) {
                        assert(!"This should never happen");
                        continue;
                    }

                    int head = 0, tail = 0;
                    assert(fillstart >= 0);
                    list[tail++] = fillstart;
                    while (head < tail) {
                        int k = list[head++];
                        int kx = k % w;
                        int ky = k / w;
                        assert(grid2[k] == tc);
                        grid2[k] = c;

                        if (kx > 0 && grid2[k - 1] == tc) list[tail++] = k - 1;
                        if (kx + 1 < w && grid2[k + 1] == tc) list[tail++] = k + 1;
                        if (ky > 0 && grid2[k - w] == tc) list[tail++] = k - w;
                        if (ky + 1 < h && grid2[k + w] == tc) list[tail++] = k + w;
                    }
                    assert(head == ntc);
                }

                grid = grid2;
                break;
            }

            if (n < 0)
                break;
        }

        ok = true;
        for (int i = 0; i < wh; ++i) {
            if (grid[i] == 0) {
                ok = false;
                break;
            }
        }
    } while (!ok);
}

/*
 * Not-guaranteed-soluble grid generator.
 */
void gen_grid_random(int w, int h, int nc, std::vector<int> &grid, Random rs) {
    int n = w * h;
    std::fill(grid.begin(), grid.end(), 0);

    for (int c = 1; c <= nc; ++c) {
        for (int j = 0; j < 2; ++j) {
            int i = 0;
            do {
                i = static_cast<int>(rs.upto(static_cast<unsigned long>(n)));
            } while (grid[i] != 0);
            grid[i] = c;
        }
    }

    for (int i = 0; i < n; ++i) {
        if (grid[i] == 0)
            grid[i] = static_cast<int>(rs.upto(static_cast<unsigned long>(nc))) + 1;
    }
}

void sel_clear(UI &ui) {
    for (int &t : ui.tiles)
        t &= ~TILE_SELECTED;
    ui.nselected = 0;
}

std::string sel_movedesc(UI &ui, const State &state) {
    std::string ret = "M";
    bool first = true;
    for (int i = 0; i < state.n; ++i) {
        if (ui.tiles[i] & TILE_SELECTED) {
            if (!first) ret.push_back(',');
            ret += std::to_string(i);
            first = false;
            ui.tiles[i] &= ~TILE_SELECTED;
        }
    }
    ui.nselected = 0;
    return ret;
}

void sel_expand(UI &ui, const State &state, int tx, int ty) {
    int ns = 1, nadded = 0;
    ui.tiles(tx, ty) |= TILE_SELECTED;
    do {
        nadded = 0;
        for (int x = 0; x < state.params.w; ++x) {
            for (int y = 0; y < state.params.h; ++y) {
                if (x == tx && y == ty) continue;
                if (ui.is_sel(x, y)) continue;

                int c = state.col(x, y);
                if ((x > 0 && ui.is_sel(x - 1, y) && state.col(x - 1, y) == c) ||
                    (x + 1 < state.params.w && ui.is_sel(x + 1, y) && state.col(x + 1, y) == c) ||
                    (y > 0 && ui.is_sel(x, y - 1) && state.col(x, y - 1) == c) ||
                    (y + 1 < state.params.h && ui.is_sel(x, y + 1) && state.col(x, y + 1) == c)) {
                    ui.tiles(x, y) |= TILE_SELECTED;
                    ++nadded;
                }
            }
        }
        ns += nadded;
    } while (nadded > 0);

    if (ns > 1)
        ui.nselected = ns;
    else
        sel_clear(ui);
}

bool sg_emptycol(const State &st, int x) noexcept {
    for (int y = 0; y < st.params.h; ++y) {
        if (st.col(x, y)) return false;
    }
    return true;
}

void sg_snuggle(State &st) {
    int ndone = 0;

    /* Make all unsupported tiles fall down. */
    do {
        ndone = 0;
        for (int x = 0; x < st.params.w; ++x) {
            for (int y = st.params.h - 1; y > 0; --y) {
                if (st.col(x, y) != 0) continue;
                if (st.col(x, y - 1) != 0) {
                    std::swap(st.tiles(x, y), st.tiles(x, y - 1));
                    ++ndone;
                }
            }
        }
    } while (ndone);

    /* Shuffle all columns as far left as they can go. */
    do {
        ndone = 0;
        for (int x = 0; x < st.params.w - 1; ++x) {
            if (sg_emptycol(st, x) && !sg_emptycol(st, x + 1)) {
                ++ndone;
                for (int y = 0; y < st.params.h; ++y)
                    std::swap(st.tiles(x, y), st.tiles(x + 1, y));
            }
        }
    } while (ndone);
}

void sg_check(State &st) {
    bool complete = true, impossible = true;
    for (int x = 0; x < st.params.w; ++x) {
        for (int y = 0; y < st.params.h; ++y) {
            int c = st.col(x, y);
            if (c == 0) continue;
            complete = false;
            if (x + 1 < st.params.w && c == st.col(x + 1, y))
                impossible = false;
            if (y + 1 < st.params.h && c == st.col(x, y + 1))
                impossible = false;
        }
    }
    st.complete = complete;
    st.impossible = impossible;
}

void tile_redraw(Drawing dr, const DrawState &ds, int x, int y,
                 bool dright, bool dbelow, int tile, int bgcolour) {
    int outer = bgcolour, inner = outer, col = tile & TILE_COLMASK;
    if (col) {
        if (tile & TILE_IMPOSSIBLE) {
            outer = col;
            inner = COL_IMPOSSIBLE;
        } else if (tile & TILE_SELECTED) {
            outer = COL_SEL;
            inner = col;
        } else {
            outer = inner = col;
        }
    }

    int ts = ds.tilesize();
    int tile_w = dright ? ts : ds.tileinner;
    int tile_h = dbelow ? ts : ds.tileinner;
    int outer_w = (tile & TILE_JOINRIGHT) ? tile_w : ds.tileinner;
    int outer_h = (tile & TILE_JOINDOWN) ? tile_h : ds.tileinner;

    int cx = ds.coord(x), cy = ds.coord(y);

    if (outer_w != tile_w || outer_h != tile_h || outer == bgcolour)
        dr.rect(cx, cy, tile_w, tile_h, bgcolour);
    if (outer != bgcolour)
        dr.rect(cx, cy, outer_w, outer_h, outer);
    if (inner != outer)
        dr.rect(cx + ds.tileinner / 4, cy + ds.tileinner / 4,
                ds.tileinner / 2, ds.tileinner / 2, inner);

    if ((tile & (TILE_JOINRIGHT | TILE_JOINDOWN | TILE_JOINDIAG)) ==
            (TILE_JOINRIGHT | TILE_JOINDOWN) &&
        outer != bgcolour && ds.tilegap != 0) {
        dr.rect(cx + ds.tileinner, cy + ds.tileinner, ds.tilegap, ds.tilegap, bgcolour);
    }

    if (tile & TILE_HASSEL) {
        int sx = cx + 2, sy = cy + 2, ssz = ds.tileinner - 5;
        int scol = (outer == COL_SEL) ? COL_LOWLIGHT : COL_HIGHLIGHT;
        dr.line(sx, sy, sx + ssz, sy, scol);
        dr.line(sx + ssz, sy, sx + ssz, sy + ssz, scol);
        dr.line(sx + ssz, sy + ssz, sx, sy + ssz, scol);
        dr.line(sx, sy + ssz, sx, sy, scol);
    }

    dr.update(cx, cy, ts, ts);
}

} // namespace

class SameGame final : public Game {
public:
    const char *name() const override { return "Same Game"; }
    const char *winhelp_topic() const override { return "games.samegame"; }
    const char *htmlhelp_topic() const override { return "samegame"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool wants_statusbar() const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(5, 5, 3, 2, true);
    }

    std::vector<Preset> presets() const override {
        struct RawPreset { int w, h, ncols, scoresub; bool soluble; };
        static constexpr std::array<RawPreset, 5> kPresets = {{
            { 5, 5, 3, 2, true },
            { 10, 5, 3, 2, true },
#ifdef SLOW_SYSTEM
            { 10, 10, 3, 2, true },
#else
            { 15, 10, 3, 2, true },
#endif
            { 15, 10, 4, 2, true },
            { 20, 15, 4, 2, true }
        }};
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &pr : kPresets) {
            out.push_back({
                std::to_string(pr.w) + "x" + std::to_string(pr.h) +
                    ", " + std::to_string(pr.ncols) + " colours",
                std::make_unique<Params>(pr.w, pr.h, pr.ncols, pr.scoresub, pr.soluble)
            });
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();

        params.w = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            params.h = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        } else {
            params.h = params.w;
        }
        if (*p == 'c') {
            ++p;
            params.ncols = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        } else {
            params.ncols = 3;
        }
        if (*p == 's') {
            ++p;
            params.scoresub = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        } else {
            params.scoresub = 2;
        }
        if (*p == 'r') {
            ++p;
            params.soluble = false;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.w) + "x" + std::to_string(p.h) +
                          "c" + std::to_string(p.ncols) + "s" + std::to_string(p.scoresub);
        if (full && !p.soluble)
            ret.push_back('r');
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::integer("No. of colours", p.ncols),
            ConfigField::choices("Scoring system", ":(n-1)^2:(n-2)^2", p.scoresub - 1),
            ConfigField::boolean("Ensure solubility", p.soluble),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            std::atoi(cfg[2].sval.c_str()),
            cfg[3].selected + 1,
            cfg[4].bval);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 1 || p.h < 1)
            return "Width and height must both be positive";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";
        if (p.ncols > 9)
            return "Maximum of 9 colours";

        if (p.soluble) {
            if (p.ncols < 3)
                return "Number of colours must be at least three";
            if (p.w * p.h <= 1)
                return "Grid area must be greater than 1";
        } else {
            if (p.ncols < 2)
                return "Number of colours must be at least three";
            if ((p.w * p.h) < (p.ncols * 2))
                return "Too many colours makes given grid size impossible";
        }

        if (p.scoresub < 1 || p.scoresub > 2)
            return "Scoring system not recognised";

        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int n = p.w * p.h;
        std::vector<int> tiles(static_cast<std::size_t>(n));

        if (p.soluble)
            gen_grid(p.w, p.h, p.ncols, tiles, rs);
        else
            gen_grid_random(p.w, p.h, p.ncols, tiles, rs);

        std::string ret;
        ret.reserve(static_cast<std::size_t>(n * 2));
        for (int i = 0; i < n; ++i) {
            if (i > 0) ret.push_back(',');
            ret += std::to_string(tiles[i]);
        }
        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int area = p.w * p.h;
        std::string s(desc);
        const char *q = s.c_str();

        for (int i = 0; i < area; ++i) {
            const char *start = q;
            if (!std::isdigit(static_cast<unsigned char>(*q)))
                return "Not enough numbers in string";
            while (std::isdigit(static_cast<unsigned char>(*q))) ++q;

            if (i < area - 1 && *q != ',')
                return "Expected comma after number";
            else if (i == area - 1 && *q)
                return "Excess junk at end of string";

            int n = std::atoi(start);
            if (n < 0 || n > p.ncols)
                return "Colour out of range";

            if (*q) ++q;
        }
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto st = std::make_unique<State>();
        st->params = p;
        st->n = p.w * p.h;
        st->tiles.resize(p.w, p.h, 0);

        std::string s(desc);
        const char *q = s.c_str();
        for (int i = 0; i < st->n; ++i) {
            assert(*q);
            st->tiles[i] = std::atoi(q);
            while (*q && *q != ',') ++q;
            if (*q) ++q;
        }
        return st;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        std::string ret;
        ret.reserve(static_cast<std::size_t>(st.params.h * (st.params.w + 1)));
        for (int y = 0; y < st.params.h; ++y) {
            for (int x = 0; x < st.params.w; ++x) {
                int t = st.tiles(x, y);
                if (t <= 0) ret.push_back(' ');
                else if (t < 10) ret.push_back(static_cast<char>('0' + t));
                else ret.push_back(static_cast<char>('a' + (t - 10)));
            }
            ret.push_back('\n');
        }
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ui = std::make_unique<UI>();
        ui->params = st.params;
        ui->tiles.resize(st.params.w, st.params.h, 0);
        ui->displaysel = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    void changed_state(GameUI &gui, const GameState &, const GameState &) const override {
        sel_clear(static_cast<UI &>(gui));
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &st = static_cast<const State &>(gs);
        if (IS_CURSOR_SELECT(button)) {
            int x = ui.xsel, y = ui.ysel, c = st.col(x, y);
            if (c == 0) return "";
            if (ui.is_sel(x, y))
                return button == CURSOR_SELECT2 ? "Unselect" : "Remove";
            if ((x > 0 && st.col(x - 1, y) == c) ||
                (x + 1 < st.params.w && st.col(x + 1, y) == c) ||
                (y > 0 && st.col(x, y - 1) == c) ||
                (y + 1 < st.params.h && st.col(x, y + 1) == c))
                return "Select";
            if (ui.nselected) return "Unselect";
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        int tx = 0, ty = 0;
        if (button == RIGHT_BUTTON || button == LEFT_BUTTON) {
            ui.displaysel = false;
            tx = ds.from_coord(x);
            ty = ds.from_coord(y);
        } else if (IS_CURSOR_MOVE(button)) {
            return move_cursor_result(button, ui.xsel, ui.ysel,
                                      st.params.w, st.params.h, true, &ui.displaysel);
        } else if (IS_CURSOR_SELECT(button)) {
            ui.displaysel = true;
            tx = ui.xsel;
            ty = ui.ysel;
        } else {
            return MoveResult::unused();
        }

        if (tx < 0 || tx >= st.params.w || ty < 0 || ty >= st.params.h)
            return MoveResult::unused();
        if (st.col(tx, ty) == 0)
            return MoveResult::no_effect();

        if (ui.is_sel(tx, ty)) {
            if (button == RIGHT_BUTTON || button == CURSOR_SELECT2) {
                sel_clear(ui);
                return MoveResult::ui_update();
            }
            return MoveResult::move(sel_movedesc(ui, st));
        } else {
            sel_clear(ui);
            sel_expand(ui, st, tx, ty);
            return MoveResult::ui_update();
        }
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        if (move.empty() || move[0] != 'M')
            return nullptr;

        auto ret = std::make_unique<State>(from);
        std::string mstr(move.substr(1));
        const char *p = mstr.c_str();
        int n = 0;

        while (*p) {
            if (!std::isdigit(static_cast<unsigned char>(*p)))
                return nullptr;
            int idx = std::atoi(p);
            if (idx < 0 || idx >= ret->n)
                return nullptr;
            ++n;
            ret->tiles[idx] = 0;

            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
            if (*p == ',') ++p;
        }

        ret->score += npoints(ret->params, n);
        sg_snuggle(*ret);
        sg_check(*ret);
        return ret;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        ds.tilegap = (tilesize + 8) / 16;
        ds.tileinner = tilesize - ds.tilegap;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int tilegap = (tilesize + 8) / 16;
        int border = tilesize / 2;
        x = tilesize * p.w + 2 * border - tilegap;
        y = tilesize * p.h + 2 * border - tilegap;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);
        ret[COL_1]          = {0.0f, 0.0f, 1.0f};
        ret[COL_2]          = {0.0f, 0.5f, 0.0f};
        ret[COL_3]          = {1.0f, 0.0f, 0.0f};
        ret[COL_4]          = {0.7f, 0.7f, 0.0f};
        ret[COL_5]          = {1.0f, 0.0f, 1.0f};
        ret[COL_6]          = {0.0f, 0.8f, 0.8f};
        ret[COL_7]          = {0.5f, 0.5f, 1.0f};
        ret[COL_8]          = {0.2f, 0.8f, 0.2f};
        ret[COL_9]          = {1.0f, 0.5f, 0.5f};
        ret[COL_IMPOSSIBLE] = {0.0f, 0.0f, 0.0f};
        ret[COL_SEL]        = {1.0f, 1.0f, 1.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->tiles.resize(st.params.w, st.params.h, -1);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *old_gs, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);
        const auto *oldst = static_cast<const State *>(old_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        if (!ds.started) {
            int ts = ds.tilesize();
            std::array<int, 10> coords = {
                ds.coord(st.params.w) + kHighlightWidth - 1 - ds.tilegap,
                ds.coord(st.params.h) + kHighlightWidth - 1 - ds.tilegap,
                ds.coord(st.params.w) + kHighlightWidth - 1 - ds.tilegap,
                ds.coord(0) - kHighlightWidth,
                ds.coord(st.params.w) + kHighlightWidth - 1 - ds.tilegap - ts,
                ds.coord(0) - kHighlightWidth + ts,
                ds.coord(0) - kHighlightWidth + ts,
                ds.coord(st.params.h) + kHighlightWidth - 1 - ds.tilegap - ts,
                ds.coord(0) - kHighlightWidth,
                ds.coord(st.params.h) + kHighlightWidth - 1 - ds.tilegap
            };
            dr.polygon(coords, COL_HIGHLIGHT, COL_HIGHLIGHT);

            coords[0] = ds.coord(0) - kHighlightWidth;
            coords[1] = ds.coord(0) - kHighlightWidth;
            dr.polygon(coords, COL_LOWLIGHT, COL_LOWLIGHT);

            ds.started = true;
        }

        int bgcolour = COL_BACKGROUND;
        if (flashtime > 0.0f) {
            int frame = static_cast<int>(flashtime / kFlashFrame);
            bgcolour = (frame % 2) ? COL_LOWLIGHT : COL_HIGHLIGHT;
        }

        for (int x = 0; x < st.params.w; ++x) {
            for (int y = 0; y < st.params.h; ++y) {
                int col = st.col(x, y);
                int tile = col;
                bool dright = (x + 1 < st.params.w);
                bool dbelow = (y + 1 < st.params.h);

                tile |= ui.is_sel(x, y);
                if (st.impossible)
                    tile |= TILE_IMPOSSIBLE;
                if (dright && st.col(x + 1, y) == col)
                    tile |= TILE_JOINRIGHT;
                if (dbelow && st.col(x, y + 1) == col)
                    tile |= TILE_JOINDOWN;
                if ((tile & TILE_JOINRIGHT) && (tile & TILE_JOINDOWN) &&
                    st.col(x + 1, y + 1) == col)
                    tile |= TILE_JOINDIAG;
                if (ui.displaysel && ui.xsel == x && ui.ysel == y &&
                    !(st.complete || st.impossible))
                    tile |= TILE_HASSEL;

                if ((oldst && oldst->col(x, y) != col) ||
                    (ds.bgcolour != bgcolour) ||
                    (tile != ds.tiles(x, y))) {
                    tile_redraw(dr, ds, x, y, dright, dbelow, tile, bgcolour);
                    ds.tiles(x, y) = tile;
                }
            }
        }
        ds.bgcolour = bgcolour;

        std::string score = "Score: " + std::to_string(st.score);
        if (st.complete)
            dr.status_bar("COMPLETE! " + score);
        else if (st.impossible)
            dr.status_bar("Cannot move! " + score);
        else if (ui.nselected)
            dr.status_bar(score + "  Selected: " + std::to_string(ui.nselected) +
                          " (" + std::to_string(npoints(st.params, ui.nselected)) + ")");
        else
            dr.status_bar(score);
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs, int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if ((!oldst.complete && newst.complete) ||
            (!oldst.impossible && newst.impossible))
            return 2.0f * kFlashFrame;
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.displaysel) {
            *x = ds.coord(ui.xsel);
            *y = ds.coord(ui.ysel);
            *w = *h = ds.tilesize();
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).complete ? +1 : 0;
    }
};

} // namespace puzzles::samegame_game

PUZZLES_REGISTER_GAME(samegame, puzzles::samegame_game::SameGame)
