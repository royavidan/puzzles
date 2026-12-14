/*
 * netslide.cpp: cross between Net and Sixteen, courtesy of Richard
 * Boulton.
 */

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::netslide_game {

constexpr unsigned char R        = 0x01;
constexpr unsigned char U        = 0x02;
constexpr unsigned char L        = 0x04;
constexpr unsigned char D        = 0x08;
constexpr unsigned char FLASHING = 0x10;
constexpr unsigned char ACTIVE   = 0x20;

// Corner flags go in the barriers array
constexpr unsigned char RU = 0x10;
constexpr unsigned char UL = 0x20;
constexpr unsigned char LD = 0x40;
constexpr unsigned char DR = 0x80;

constexpr int kPreferredTileSize = 48;
constexpr int kTileBorder = 1;
constexpr int kWindowOffset = 0;

constexpr float kAnimTime = 0.13f;
constexpr float kFlashFrame = 0.07f;

constexpr unsigned char rot_a(unsigned char x) noexcept {
    return static_cast<unsigned char>(((x & 0x07u) << 1) | ((x & 0x08u) >> 3));
}
constexpr unsigned char rot_c(unsigned char x) noexcept {
    return static_cast<unsigned char>(((x & 0x0Eu) >> 1) | ((x & 0x01u) << 3));
}
constexpr unsigned char rot_f(unsigned char x) noexcept {
    return static_cast<unsigned char>(((x & 0x0Cu) >> 2) | ((x & 0x03u) << 2));
}
constexpr int dir_x(int d) noexcept { return d == R ? +1 : d == L ? -1 : 0; }
constexpr int dir_y(int d) noexcept { return d == D ? +1 : d == U ? -1 : 0; }
constexpr int bit_count(unsigned char x) noexcept {
    return ((x & 0x08) >> 3) + ((x & 0x04) >> 2) + ((x & 0x02) >> 1) + (x & 0x01);
}

enum Colour {
    COL_BACKGROUND,
    COL_FLASHING,
    COL_BORDER,
    COL_WIRE,
    COL_ENDPOINT,
    COL_POWERED,
    COL_BARRIER,
    COL_LOWLIGHT,
    COL_TEXT,
    NCOLOURS
};

struct Params : Cloneable<Params, GameParams> {
    int width = 3;
    int height = 3;
    bool wrapping = false;
    float barrier_probability = 1.0f;
    int movetarget = 0;

    Params() = default;
    Params(int w, int h, bool wrap, float bprob, int target = 0)
        : width(w), height(h), wrapping(wrap),
          barrier_probability(bprob), movetarget(target) {}
};

struct State : Cloneable<State, GameState> {
    int width = 0;
    int height = 0;
    int cx = 0;
    int cy = 0;
    int completed = 0;
    bool wrapping = false;
    bool used_solve = false;
    int move_count = 0;
    int movetarget = 0;
    int last_move_row = -1;
    int last_move_col = -1;
    int last_move_dir = 0;
    Grid2D<unsigned char> tiles;
    Grid2D<unsigned char> barriers;
};

struct UI : GameUI {
    int cur_x = 0;
    int cur_y = -1;
    bool cur_visible = false;
};

struct DrawState : GameDrawState {
    bool started = false;
    int width = 0;
    int height = 0;
    int tilesize = 0;
    Grid2D<unsigned char> visible;
    int cur_x = -1;
    int cur_y = -1;

    int border() const noexcept { return tilesize; }
};

namespace {

struct XYD {
    int x = 0;
    int y = 0;
    int direction = 0;

    auto operator<=>(const XYD &) const = default;
};

class SortedXYDList {
public:
    void insert(const XYD &v) {
        auto it = std::lower_bound(items_.begin(), items_.end(), v);
        if (it == items_.end() || *it != v)
            items_.insert(it, v);
    }

    XYD take_at(std::size_t idx) {
        XYD v = items_[idx];
        items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(idx));
        return v;
    }

    void erase_value(const XYD &v) {
        auto it = std::lower_bound(items_.begin(), items_.end(), v);
        if (it != items_.end() && *it == v)
            items_.erase(it);
    }

    std::size_t size() const noexcept { return items_.size(); }
    bool empty() const noexcept { return items_.empty(); }

private:
    std::vector<XYD> items_;
};

std::string format_g(float v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%g", static_cast<double>(v));
    return std::string(buf);
}

void offset_coords(int &x2, int &y2, int x1, int y1, int dir, int w, int h) noexcept {
    x2 = (x1 + w + dir_x(dir)) % w;
    y2 = (y1 + h + dir_y(dir)) % h;
}

void slide_row_grid(Grid2D<unsigned char> &tiles, int dir, int row) {
    int w = tiles.width();
    int x = (dir > 0) ? -1 : w;
    int tx = x + dir;
    int n = w - 1;
    assert(0 <= tx && tx < w);
    unsigned char endtile = tiles(tx, row);
    do {
        x = tx;
        tx = (x + dir + w) % w;
        tiles(x, row) = tiles(tx, row);
    } while (--n > 0);
    tiles(tx, row) = endtile;
}

void slide_col_grid(Grid2D<unsigned char> &tiles, int dir, int col) {
    int h = tiles.height();
    int y = (dir > 0) ? -1 : h;
    int ty = y + dir;
    int n = h - 1;
    assert(0 <= ty && ty < h);
    unsigned char endtile = tiles(col, ty);
    do {
        y = ty;
        ty = (y + dir + h) % h;
        tiles(col, y) = tiles(col, ty);
    } while (--n > 0);
    tiles(col, ty) = endtile;
}

Grid2D<unsigned char> compute_active(const State &state, int moving_row, int moving_col) {
    Grid2D<unsigned char> active(state.width, state.height, 0);
    std::vector<std::pair<int, int>> queue;
    queue.reserve(static_cast<std::size_t>(state.width * state.height));

    active(state.cx, state.cy) = ACTIVE;
    queue.emplace_back(state.cx, state.cy);

    for (std::size_t head = 0; head < queue.size(); ++head) {
        auto [x1, y1] = queue[head];
        for (int d1 = 1; d1 < 0x10; d1 <<= 1) {
            int x2 = 0, y2 = 0;
            offset_coords(x2, y2, x1, y1, d1, state.width, state.height);
            int d2 = rot_f(static_cast<unsigned char>(d1));

            if ((x2 != moving_col && y2 != moving_row) &&
                (state.tiles(x1, y1) & d1) &&
                (state.tiles(x2, y2) & d2) &&
                !(state.barriers(x1, y1) & d1) &&
                !active(x2, y2)) {
                active(x2, y2) = ACTIVE;
                queue.emplace_back(x2, y2);
            }
        }
    }
    return active;
}

void draw_filled_line(Drawing dr, int x1, int y1, int x2, int y2, int colour) {
    dr.line(x1 - 1, y1, x2 - 1, y2, COL_WIRE);
    dr.line(x1 + 1, y1, x2 + 1, y2, COL_WIRE);
    dr.line(x1, y1 - 1, x2, y2 - 1, COL_WIRE);
    dr.line(x1, y1 + 1, x2, y2 + 1, COL_WIRE);
    dr.line(x1, y1, x2, y2, colour);
}

void draw_rect_coords(Drawing dr, int x1, int y1, int x2, int y2, int colour) {
    int mx = std::min(x1, x2);
    int my = std::min(y1, y2);
    int dx = x2 + x1 - 2 * mx + 1;
    int dy = y2 + y1 - 2 * my + 1;
    dr.rect(mx, my, dx, dy, colour);
}

void draw_barrier_corner(Drawing dr, const DrawState &ds,
                         int x, int y, int dir, int phase) {
    int ts = ds.tilesize;
    int bx = ds.border() + kWindowOffset + ts * x;
    int by = ds.border() + kWindowOffset + ts * y;

    dir >>= 4;
    int dir2 = rot_a(static_cast<unsigned char>(dir));
    int dx = dir_x(dir) + dir_x(dir2);
    int dy = dir_y(dir) + dir_y(dir2);
    int x1 = (dx > 0 ? ts + kTileBorder - 1 : 0);
    int y1 = (dy > 0 ? ts + kTileBorder - 1 : 0);

    if (phase == 0) {
        draw_rect_coords(dr, bx + x1, by + y1,
                         bx + x1 - kTileBorder * dx, by + y1 - (kTileBorder - 1) * dy,
                         COL_WIRE);
        draw_rect_coords(dr, bx + x1, by + y1,
                         bx + x1 - (kTileBorder - 1) * dx, by + y1 - kTileBorder * dy,
                         COL_WIRE);
    } else {
        draw_rect_coords(dr, bx + x1, by + y1,
                         bx + x1 - (kTileBorder - 1) * dx, by + y1 - (kTileBorder - 1) * dy,
                         COL_BARRIER);
    }
}

void draw_barrier(Drawing dr, const DrawState &ds,
                  int x, int y, int dir, int phase) {
    int ts = ds.tilesize;
    int bx = ds.border() + kWindowOffset + ts * x;
    int by = ds.border() + kWindowOffset + ts * y;

    int x1 = (dir_x(dir) > 0 ? ts : dir_x(dir) == 0 ? kTileBorder : 0);
    int y1 = (dir_y(dir) > 0 ? ts : dir_y(dir) == 0 ? kTileBorder : 0);
    int w = (dir_x(dir) ? kTileBorder : ts - kTileBorder);
    int h = (dir_y(dir) ? kTileBorder : ts - kTileBorder);

    if (phase == 0) {
        dr.rect(bx + x1 - dir_x(dir), by + y1 - dir_y(dir), w, h, COL_WIRE);
    } else {
        dr.rect(bx + x1, by + y1, w, h, COL_BARRIER);
    }
}

void draw_tile(Drawing dr, const DrawState &ds, const State &state,
               int x, int y, unsigned char tile, float xshift, float yshift) {
    int ts = ds.tilesize;
    int bx = ds.border() + kWindowOffset + ts * x + static_cast<int>(xshift * ts);
    int by = ds.border() + kWindowOffset + ts * y + static_cast<int>(yshift * ts);

    dr.rect(bx, by, ts + kTileBorder, ts + kTileBorder, COL_BORDER);
    dr.rect(bx + kTileBorder, by + kTileBorder,
            ts - kTileBorder, ts - kTileBorder,
            (tile & FLASHING) ? COL_FLASHING : COL_BACKGROUND);

    float cx = kTileBorder + (ts - kTileBorder) / 2.0f - 0.5f;
    float cy = cx;
    int col = (tile & ACTIVE) ? COL_POWERED : COL_WIRE;

    for (int dir = 1; dir < 0x10; dir <<= 1) {
        if (tile & dir) {
            float ex = (ts - kTileBorder - 1.0f) / 2.0f * dir_x(dir);
            float ey = (ts - kTileBorder - 1.0f) / 2.0f * dir_y(dir);
            draw_filled_line(dr, bx + static_cast<int>(cx), by + static_cast<int>(cy),
                             bx + static_cast<int>(cx + ex), by + static_cast<int>(cy + ey),
                             COL_WIRE);
        }
    }
    for (int dir = 1; dir < 0x10; dir <<= 1) {
        if (tile & dir) {
            float ex = (ts - kTileBorder - 1.0f) / 2.0f * dir_x(dir);
            float ey = (ts - kTileBorder - 1.0f) / 2.0f * dir_y(dir);
            dr.line(bx + static_cast<int>(cx), by + static_cast<int>(cy),
                    bx + static_cast<int>(cx + ex), by + static_cast<int>(cy + ey), col);
        }
    }

    col = -1;
    if (x == state.cx && y == state.cy)
        col = COL_WIRE;
    else if (bit_count(tile) == 1)
        col = (tile & ACTIVE) ? COL_POWERED : COL_ENDPOINT;

    if (col >= 0) {
        std::array<int, 8> points = { +1, +1, +1, -1, -1, -1, -1, +1 };
        for (int i = 0; i < 8; i += 2) {
            float ex = (ts * 0.24f) * points[i];
            float ey = (ts * 0.24f) * points[i + 1];
            points[i] = bx + static_cast<int>(cx + ex);
            points[i + 1] = by + static_cast<int>(cy + ey);
        }
        dr.polygon(points, col, COL_WIRE);
    }

    for (int dir = 1; dir < 0x10; dir <<= 1) {
        int dx = dir_x(dir);
        int dy = dir_y(dir);
        int ox = x + dx;
        int oy = y + dy;
        if (ox < 0 || ox >= state.width || oy < 0 || oy >= state.height)
            continue;
        if (!(state.tiles(ox, oy) & rot_f(static_cast<unsigned char>(dir))))
            continue;

        int px = bx + (dx > 0 ? ts + kTileBorder - 1 : dx < 0 ? 0 : static_cast<int>(cx));
        int py = by + (dy > 0 ? ts + kTileBorder - 1 : dy < 0 ? 0 : static_cast<int>(cy));
        int lx = dx * (kTileBorder - 1);
        int ly = dy * (kTileBorder - 1);
        int vx = (dy ? 1 : 0);
        int vy = (dx ? 1 : 0);

        if (xshift == 0.0f && yshift == 0.0f && (tile & dir)) {
            draw_rect_coords(dr, px - vx, py - vy, px + lx + vx, py + ly + vy, COL_WIRE);
            draw_rect_coords(dr, px, py, px + lx, py + ly,
                             (tile & ACTIVE) ? COL_POWERED : COL_WIRE);
        } else {
            draw_rect_coords(dr, px, py, px, py, COL_WIRE);
        }
    }

    dr.update(bx, by, ts + kTileBorder, ts + kTileBorder);
}

void draw_tile_barriers(Drawing dr, const DrawState &ds,
                        const State &state, int x, int y) {
    int ts = ds.tilesize;
    int bx = ds.border() + kWindowOffset + ts * x;
    int by = ds.border() + kWindowOffset + ts * y;

    for (int phase = 0; phase < 2; ++phase) {
        for (int dir = 1; dir < 0x10; dir <<= 1)
            if (state.barriers(x, y) & (dir << 4))
                draw_barrier_corner(dr, ds, x, y, dir << 4, phase);
        for (int dir = 1; dir < 0x10; dir <<= 1)
            if (state.barriers(x, y) & dir)
                draw_barrier(dr, ds, x, y, dir, phase);
    }

    dr.update(bx, by, ts + kTileBorder, ts + kTileBorder);
}

void draw_arrow(Drawing dr, const DrawState &ds,
                int x, int y, int xdx, int xdy, bool cur) {
    int ts = ds.tilesize;
    int ydy = -xdx, ydx = xdy;
    x = x * ts + ds.border() + kWindowOffset;
    y = y * ts + ds.border() + kWindowOffset;

    std::array<int, 14> coords{};
    auto set_pt = [&](int n, int xx, int yy) {
        coords[2 * n + 0] = x + xx * xdx + yy * ydx;
        coords[2 * n + 1] = y + xx * xdy + yy * ydy;
    };

    set_pt(0, ts / 2,     3 * ts / 4);
    set_pt(1, 3 * ts / 4, ts / 2);
    set_pt(2, 5 * ts / 8, ts / 2);
    set_pt(3, 5 * ts / 8, ts / 4);
    set_pt(4, 3 * ts / 8, ts / 4);
    set_pt(5, 3 * ts / 8, ts / 2);
    set_pt(6, ts / 4,     ts / 2);

    dr.polygon(coords, cur ? COL_POWERED : COL_LOWLIGHT, COL_TEXT);
}

void draw_arrow_for_cursor(Drawing dr, const DrawState &ds,
                           int cur_x, int cur_y, bool cur) {
    if (cur_x == -1 && cur_y == -1)
        return;
    else if (cur_x == -1)
        draw_arrow(dr, ds, 0, cur_y + 1, 0, -1, cur);
    else if (cur_x == ds.width)
        draw_arrow(dr, ds, ds.width, cur_y, 0, +1, cur);
    else if (cur_y == -1)
        draw_arrow(dr, ds, cur_x, 0, +1, 0, cur);
    else if (cur_y == ds.height)
        draw_arrow(dr, ds, cur_x + 1, ds.height, -1, 0, cur);
    else
        assert(!"Invalid cursor position");

    int ts = ds.tilesize;
    dr.update(cur_x * ts + ds.border() + kWindowOffset,
              cur_y * ts + ds.border() + kWindowOffset,
              ts, ts);
}

} // namespace

class NetslideGame final : public Game {
public:
    const char *name() const override { return "Netslide"; }
    const char *winhelp_topic() const override { return "games.netslide"; }
    const char *htmlhelp_topic() const override { return "netslide"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return false; }
    bool can_print() const override { return false; }
    bool can_print_in_colour() const override { return false; }
    bool wants_statusbar() const override { return true; }
    bool is_timed() const override { return false; }
    int flags() const override { return 0; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(3, 3, false, 1.0f, 0);
    }

    std::vector<Preset> presets() const override {
        struct PresetSpec { int x, y; bool wrap; float bprob; const char *desc; };
        static constexpr std::array<PresetSpec, 9> kPresets = {{
            {3, 3, false, 1.0f, " easy"},
            {3, 3, false, 0.0f, " medium"},
            {3, 3, true,  0.0f, " hard"},
            {4, 4, false, 1.0f, " easy"},
            {4, 4, false, 0.0f, " medium"},
            {4, 4, true,  0.0f, " hard"},
            {5, 5, false, 1.0f, " easy"},
            {5, 5, false, 0.0f, " medium"},
            {5, 5, true,  0.0f, " hard"},
        }};
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &pr : kPresets) {
            std::string title = std::to_string(pr.x) + "x" + std::to_string(pr.y) + pr.desc;
            out.push_back({std::move(title), std::make_unique<Params>(pr.x, pr.y, pr.wrap, pr.bprob, 0)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string str(sv);
        const char *p = str.c_str();

        ret.wrapping = false;
        ret.barrier_probability = 0.0f;
        ret.movetarget = 0;

        ret.width = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            ret.height = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
            ret.wrapping = (*p == 'w');
            if (ret.wrapping) ++p;
            if (*p == 'b') {
                ret.barrier_probability = static_cast<float>(std::atof(++p));
                while (*p && (std::isdigit(static_cast<unsigned char>(*p)) || *p == '.')) ++p;
            }
            if (*p == 'm') {
                ret.movetarget = std::atoi(++p);
            }
        } else {
            ret.height = ret.width;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.width) + "x" + std::to_string(p.height);
        if (p.wrapping)
            ret.push_back('w');
        if (full && p.barrier_probability != 0.0f)
            ret += "b" + format_g(p.barrier_probability);
        if (p.movetarget)
            ret += "m" + std::to_string(p.movetarget);
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.width),
            ConfigField::integer("Height", p.height),
            ConfigField::boolean("Walls wrap around", p.wrapping),
            ConfigField::text("Barrier probability", format_g(p.barrier_probability)),
            ConfigField::integer("Number of shuffling moves", p.movetarget),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[2].bval,
            static_cast<float>(std::atof(cfg[3].sval.c_str())),
            std::atoi(cfg[4].sval.c_str()));
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.width <= 1 || p.height <= 1)
            return "Width and height must both be greater than one";
        if (p.width > INT_MAX / p.height)
            return "Width times height must not be unreasonably large";
        if (p.barrier_probability < 0.0f)
            return "Barrier probability may not be negative";
        if (p.barrier_probability > 1.0f)
            return "Barrier probability may not be greater than 1";
        if (p.movetarget < 0)
            return "Number of shuffling moves may not be negative";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.width;
        int h = params.height;
        int cx = w / 2;
        int cy = h / 2;

        Grid2D<unsigned char> tiles(w, h, 0);
        Grid2D<unsigned char> barriers(w, h, 0);

        SortedXYDList possibilities;
        if (cx + 1 < w) possibilities.insert({cx, cy, R});
        if (cy - 1 >= 0) possibilities.insert({cx, cy, U});
        if (cx - 1 >= 0) possibilities.insert({cx, cy, L});
        if (cy + 1 < h) possibilities.insert({cx, cy, D});

        while (!possibilities.empty()) {
            std::size_t idx = static_cast<std::size_t>(
                rs.upto(static_cast<unsigned long>(possibilities.size())));
            XYD picked = possibilities.take_at(idx);
            int x1 = picked.x, y1 = picked.y, d1 = picked.direction;

            int x2 = 0, y2 = 0;
            offset_coords(x2, y2, x1, y1, d1, w, h);
            int d2 = rot_f(static_cast<unsigned char>(d1));

            tiles(x1, y1) |= static_cast<unsigned char>(d1);
            assert(tiles(x2, y2) == 0);
            tiles(x2, y2) |= static_cast<unsigned char>(d2);

            if (bit_count(tiles(x1, y1)) == 3) {
                possibilities.erase_value({x1, y1, 0x0F ^ tiles(x1, y1)});
            }

            for (int d = 1; d < 0x10; d <<= 1) {
                int x3 = 0, y3 = 0;
                offset_coords(x3, y3, x2, y2, d, w, h);
                int d3 = rot_f(static_cast<unsigned char>(d));
                possibilities.erase_value({x3, y3, d3});
            }

            for (int d = 1; d < 0x10; d <<= 1) {
                if (d == d2) continue;
                if (!params.wrapping) {
                    if (d == U && y2 == 0) continue;
                    if (d == D && y2 == h - 1) continue;
                    if (d == L && x2 == 0) continue;
                    if (d == R && x2 == w - 1) continue;
                }
                int x3 = 0, y3 = 0;
                offset_coords(x3, y3, x2, y2, d, w, h);
                if (tiles(x3, y3)) continue;
                possibilities.insert({x2, y2, d});
            }
        }

        SortedXYDList barriertree;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (!(tiles(x, y) & R) && (params.wrapping || x < w - 1))
                    barriertree.insert({x, y, R});
                if (!(tiles(x, y) & D) && (params.wrapping || y < h - 1))
                    barriertree.insert({x, y, D});
            }
        }

        {
            static constexpr const char kHex[] = "0123456789abcdef";
            std::string solution;
            solution.reserve(static_cast<std::size_t>(w * h + 1));
            solution.push_back('S');
            for (int i = 0; i < w * h; ++i)
                solution.push_back(kHex[tiles[i] & 0xF]);
            aux = std::move(solution);
        }

        {
            int cols = w - 1;
            int rows = h - 1;
            int moves = params.movetarget ? params.movetarget : cols * rows * 2;
            int prevdir = -1, prevrowcol = -1, nrepeats = 0;

            for (int i = 0; i < moves; ) {
                int dir = static_cast<int>(rs.upto(4));
                int rowcol = 0;
                if (dir % 2 == 0) {
                    int col = static_cast<int>(rs.upto(static_cast<unsigned long>(cols)));
                    if (col >= cx) col += 1;
                    if (col == prevrowcol) {
                        if (dir == 2 - prevdir)
                            continue;
                        else if (dir == prevdir && (nrepeats + 1) * 2 > h)
                            continue;
                    }
                    slide_col_grid(tiles, 1 - dir, col);
                    rowcol = col;
                } else {
                    int row = static_cast<int>(rs.upto(static_cast<unsigned long>(rows)));
                    if (row >= cy) row += 1;
                    if (row == prevrowcol) {
                        if (dir == 4 - prevdir)
                            continue;
                        else if (dir == prevdir && (nrepeats + 1) * 2 > w)
                            continue;
                    }
                    slide_row_grid(tiles, 2 - dir, row);
                    rowcol = row;
                }
                if (dir == prevdir && rowcol == prevrowcol)
                    ++nrepeats;
                else
                    nrepeats = 1;
                prevdir = dir;
                prevrowcol = rowcol;
                ++i;
            }
        }

        int nbarriers = static_cast<int>(params.barrier_probability * static_cast<float>(barriertree.size()));
        assert(nbarriers >= 0 && static_cast<std::size_t>(nbarriers) <= barriertree.size());

        while (nbarriers > 0) {
            std::size_t idx = static_cast<std::size_t>(
                rs.upto(static_cast<unsigned long>(barriertree.size())));
            XYD picked = barriertree.take_at(idx);
            int x1 = picked.x, y1 = picked.y, d1 = picked.direction;
            int x2 = 0, y2 = 0;
            offset_coords(x2, y2, x1, y1, d1, w, h);
            int d2 = rot_f(static_cast<unsigned char>(d1));

            barriers(x1, y1) |= static_cast<unsigned char>(d1);
            barriers(x2, y2) |= static_cast<unsigned char>(d2);
            --nbarriers;
        }

        static constexpr const char kHex[] = "0123456789abcdef";
        std::string desc;
        desc.reserve(static_cast<std::size_t>(w * h * 3));
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                desc.push_back(kHex[tiles(x, y)]);
                if ((params.wrapping || x < w - 1) && (barriers(x, y) & R))
                    desc.push_back('v');
                if ((params.wrapping || y < h - 1) && (barriers(x, y) & D))
                    desc.push_back('h');
            }
        }
        return desc;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        int wh = params.width * params.height;
        std::size_t pos = 0;

        for (int i = 0; i < wh; ++i) {
            if (pos >= desc.size())
                return "Game description shorter than expected";
            char c = desc[pos];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
                return "Game description contained unexpected character";
            ++pos;
            while (pos < desc.size() && (desc[pos] == 'h' || desc[pos] == 'v'))
                ++pos;
        }
        if (pos < desc.size())
            return "Game description longer than expected";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        assert(params.width > 0 && params.height > 0);
        assert(params.width > 1 || params.height > 1);

        auto state = std::make_unique<State>();
        int w = state->width = params.width;
        int h = state->height = params.height;
        state->cx = w / 2;
        state->cy = h / 2;
        state->wrapping = params.wrapping;
        state->movetarget = params.movetarget;
        state->tiles.resize(w, h, 0);
        state->barriers.resize(w, h, 0);

        std::size_t pos = 0;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (pos < desc.size()) {
                    char c = desc[pos++];
                    if (c >= '0' && c <= '9')
                        state->tiles(x, y) = static_cast<unsigned char>(c - '0');
                    else if (c >= 'a' && c <= 'f')
                        state->tiles(x, y) = static_cast<unsigned char>(c - 'a' + 10);
                    else if (c >= 'A' && c <= 'F')
                        state->tiles(x, y) = static_cast<unsigned char>(c - 'A' + 10);
                }
                while (pos < desc.size() && (desc[pos] == 'h' || desc[pos] == 'v')) {
                    int d1 = (desc[pos++] == 'v') ? R : D;
                    int x2 = 0, y2 = 0;
                    offset_coords(x2, y2, x, y, d1, w, h);
                    int d2 = rot_f(static_cast<unsigned char>(d1));
                    state->barriers(x, y) |= static_cast<unsigned char>(d1);
                    state->barriers(x2, y2) |= static_cast<unsigned char>(d2);
                }
            }
        }

        if (!state->wrapping) {
            for (int x = 0; x < w; ++x) {
                state->barriers(x, 0) |= U;
                state->barriers(x, h - 1) |= D;
            }
            for (int y = 0; y < h; ++y) {
                state->barriers(0, y) |= L;
                state->barriers(w - 1, y) |= R;
            }
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                for (int dir = 1; dir < 0x10; dir <<= 1) {
                    int dir2 = rot_a(static_cast<unsigned char>(dir));
                    if (!(state->barriers(x, y) & dir))
                        continue;

                    bool corner = (state->barriers(x, y) & dir2) != 0;
                    int x1 = x + dir_x(dir), y1 = y + dir_y(dir);
                    if (x1 >= 0 && x1 < w && y1 >= 0 && y1 < h &&
                        (state->barriers(x1, y1) & dir2))
                        corner = true;

                    int x2 = x + dir_x(dir2), y2 = y + dir_y(dir2);
                    if (x2 >= 0 && x2 < w && y2 >= 0 && y2 < h &&
                        (state->barriers(x2, y2) & dir))
                        corner = true;

                    if (corner) {
                        state->barriers(x, y) |= static_cast<unsigned char>(dir << 4);
                        if (x1 >= 0 && x1 < w && y1 >= 0 && y1 < h)
                            state->barriers(x1, y1) |= static_cast<unsigned char>(rot_a(static_cast<unsigned char>(dir)) << 4);
                        if (x2 >= 0 && x2 < w && y2 >= 0 && y2 < h)
                            state->barriers(x2, y2) |= static_cast<unsigned char>(rot_c(static_cast<unsigned char>(dir)) << 4);
                        int x3 = x + dir_x(dir) + dir_x(dir2);
                        int y3 = y + dir_y(dir) + dir_y(dir2);
                        if (x3 >= 0 && x3 < w && y3 >= 0 && y3 < h)
                            state->barriers(x3, y3) |= static_cast<unsigned char>(rot_f(static_cast<unsigned char>(dir)) << 4);
                    }
                }
            }
        }

        return state;
    }

    std::optional<std::string> solve(const GameState &, const GameState &,
                                     const char *aux, const char **error) const override {
        if (!aux) {
            if (error) *error = "Solution not known for this puzzle";
            return std::nullopt;
        }
        return std::string(aux);
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cur_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    const char *current_key_label(const GameUI &gui, const GameState &, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        if (IS_CURSOR_SELECT(button) && ui.cur_visible)
            return "Slide";
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int ts = ds.tilesize;

        button = STRIP_BUTTON_MODIFIERS(button);

        if (IS_CURSOR_MOVE(button)) {
            int cpos = c2pos(state.width, state.height, ui.cur_x, ui.cur_y);
            int diff = c2diff(state.width, state.height, ui.cur_x, ui.cur_y, button);
            if (diff != 0) {
                do {
                    cpos += diff;
                    pos2c(state.width, state.height, cpos, &ui.cur_x, &ui.cur_y);
                } while (ui.cur_x == state.cx || ui.cur_y == state.cy);
            }
            ui.cur_visible = true;
            return MoveResult::ui_update();
        }

        int cx = 0, cy = 0;
        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            cx = (x - (ds.border() + kWindowOffset + kTileBorder) + 2 * ts) / ts - 2;
            cy = (y - (ds.border() + kWindowOffset + kTileBorder) + 2 * ts) / ts - 2;
            ui.cur_visible = false;
        } else if (IS_CURSOR_SELECT(button)) {
            if (ui.cur_visible) {
                cx = ui.cur_x;
                cy = ui.cur_y;
            } else {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
        } else {
            return MoveResult::none();
        }

        int dx = 0, dy = 0;
        if (cy >= 0 && cy < state.height && cy != state.cy) {
            if (cx == -1) dx = +1;
            else if (cx == state.width) dx = -1;
            else return MoveResult::none();
            dy = 0;
        } else if (cx >= 0 && cx < state.width && cx != state.cx) {
            if (cy == -1) dy = +1;
            else if (cy == state.height) dy = -1;
            else return MoveResult::none();
            dx = 0;
        } else {
            return MoveResult::none();
        }

        if (button == RIGHT_BUTTON) {
            dx = -dx;
            dy = -dy;
        }

        if (dx == 0)
            return MoveResult::move("C" + std::to_string(cx) + "," + std::to_string(dy));
        return MoveResult::move("R" + std::to_string(cy) + "," + std::to_string(dx));
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        if (move.empty())
            return nullptr;

        std::string mstr(move);
        int c = 0, d = 0;
        bool col = false;

        if ((mstr[0] == 'C' || mstr[0] == 'R') &&
            std::sscanf(mstr.c_str() + 1, "%d,%d", &c, &d) == 2 &&
            c >= 0 && c < (mstr[0] == 'C' ? from.width : from.height) &&
            d <= (mstr[0] == 'C' ? from.height : from.width) &&
            d >= -(mstr[0] == 'C' ? from.height : from.width) && d != 0) {
            col = (mstr[0] == 'C');
        } else if (mstr[0] == 'S' &&
                   mstr.size() == static_cast<std::size_t>(from.width * from.height + 1)) {
            auto ret = std::make_unique<State>(from);
            ret->used_solve = true;
            ret->completed = ret->move_count = 1;

            for (int i = 0; i < from.width * from.height; ++i) {
                char ch = mstr[static_cast<std::size_t>(i + 1)];
                int val = 0;
                if (ch >= '0' && ch <= '9') val = ch - '0';
                else if (ch >= 'A' && ch <= 'F') val = ch - 'A' + 10;
                else if (ch >= 'a' && ch <= 'f') val = ch - 'a' + 10;
                else return nullptr;
                ret->tiles[i] = static_cast<unsigned char>(val);
            }
            return ret;
        } else {
            return nullptr;
        }

        auto ret = std::make_unique<State>(from);
        if (col)
            slide_col_grid(ret->tiles, d, c);
        else
            slide_row_grid(ret->tiles, d, c);

        ret->move_count++;
        ret->last_move_row = col ? -1 : c;
        ret->last_move_col = col ? c : -1;
        ret->last_move_dir = d;

        if (!ret->completed) {
            auto active = compute_active(*ret, -1, -1);
            bool complete = true;
            for (int i = 0; i < active.size(); ++i) {
                if (!active[i]) {
                    complete = false;
                    break;
                }
            }
            if (complete)
                ret->completed = ret->move_count;
        }

        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->width = state.width;
        ds->height = state.height;
        ds->visible.resize(state.width, state.height, 0xFF);
        return ds;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &params = static_cast<const Params &>(gp);
        int border = tilesize;
        x = border * 2 + kWindowOffset * 2 + tilesize * params.width + kTileBorder;
        y = border * 2 + kWindowOffset * 2 + tilesize * params.height + kTileBorder;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3] = {};
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_WIRE]       = {0.0f, 0.0f, 0.0f};
        ret[COL_POWERED]    = {0.0f, 1.0f, 1.0f};
        ret[COL_BARRIER]    = {1.0f, 0.0f, 0.0f};
        ret[COL_ENDPOINT]   = {0.0f, 0.0f, 1.0f};
        ret[COL_BORDER]     = {0.5f * bg[0], 0.5f * bg[1], 0.5f * bg[2]};
        ret[COL_FLASHING]   = {0.75f * bg[0], 0.75f * bg[1], 0.75f * bg[2]};
        ret[COL_LOWLIGHT]   = {0.8f * bg[0], 0.8f * bg[1], 0.8f * bg[2]};
        ret[COL_TEXT]       = {0.0f, 0.0f, 0.0f};
        return ret;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *old_gs, const GameState &new_gs,
                int, const GameUI *gui,
                float t, float ft) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto *state = static_cast<const State *>(&new_gs);
        const auto *oldstate = static_cast<const State *>(old_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        if (!ds.started) {
            ds.started = true;
            for (int phase = 0; phase < 2; ++phase) {
                for (int x = 0; x < ds.width; ++x) {
                    if (state->barriers(x, 0) & UL)
                        draw_barrier_corner(dr, ds, x, -1, LD, phase);
                    if (state->barriers(x, 0) & RU)
                        draw_barrier_corner(dr, ds, x, -1, DR, phase);
                    if (state->barriers(x, 0) & U)
                        draw_barrier(dr, ds, x, -1, D, phase);
                    if (state->barriers(x, ds.height - 1) & DR)
                        draw_barrier_corner(dr, ds, x, ds.height, RU, phase);
                    if (state->barriers(x, ds.height - 1) & LD)
                        draw_barrier_corner(dr, ds, x, ds.height, UL, phase);
                    if (state->barriers(x, ds.height - 1) & D)
                        draw_barrier(dr, ds, x, ds.height, U, phase);
                }
                for (int y = 0; y < ds.height; ++y) {
                    if (state->barriers(0, y) & UL)
                        draw_barrier_corner(dr, ds, -1, y, RU, phase);
                    if (state->barriers(0, y) & LD)
                        draw_barrier_corner(dr, ds, -1, y, DR, phase);
                    if (state->barriers(0, y) & L)
                        draw_barrier(dr, ds, -1, y, R, phase);
                    if (state->barriers(ds.width - 1, y) & RU)
                        draw_barrier_corner(dr, ds, ds.width, y, UL, phase);
                    if (state->barriers(ds.width - 1, y) & DR)
                        draw_barrier_corner(dr, ds, ds.width, y, LD, phase);
                    if (state->barriers(ds.width - 1, y) & R)
                        draw_barrier(dr, ds, ds.width, y, L, phase);
                }
            }

            for (int x = 0; x < ds.width; ++x) {
                if (x == state->cx) continue;
                draw_arrow(dr, ds, x, 0, +1, 0, false);
                draw_arrow(dr, ds, x + 1, ds.height, -1, 0, false);
            }
            for (int y = 0; y < ds.height; ++y) {
                if (y == state->cy) continue;
                draw_arrow(dr, ds, ds.width, y, 0, +1, false);
                draw_arrow(dr, ds, 0, y + 1, 0, -1, false);
            }
        }

        int cur_x = ui.cur_visible ? ui.cur_x : -1;
        int cur_y = ui.cur_visible ? ui.cur_y : -1;
        if (cur_x != ds.cur_x || cur_y != ds.cur_y) {
            assert(cur_x != state->cx && cur_y != state->cy);
            draw_arrow_for_cursor(dr, ds, cur_x, cur_y, true);
            draw_arrow_for_cursor(dr, ds, ds.cur_x, ds.cur_y, false);
            ds.cur_x = cur_x;
            ds.cur_y = cur_y;
        }

        if (oldstate && oldstate->move_count > state->move_count) {
            std::swap(state, oldstate);
            t = kAnimTime - t;
        }

        float xshift = 0.0f;
        float yshift = 0.0f;
        if (oldstate && t < kAnimTime) {
            xshift = (state->last_move_row == -1) ? 0.0f : (1.0f - t / kAnimTime) * state->last_move_dir;
            yshift = (state->last_move_col == -1) ? 0.0f : (1.0f - t / kAnimTime) * state->last_move_dir;
        }

        int frame = (ft > 0.0f) ? static_cast<int>(ft / kFlashFrame) : -1;

        Grid2D<unsigned char> active = (xshift != 0.0f || yshift != 0.0f)
            ? compute_active(*state, state->last_move_row, state->last_move_col)
            : compute_active(*state, -1, -1);

        {
            int ts = ds.tilesize;
            auto clip_guard = dr.scoped_clip(
                ds.border() + kWindowOffset, ds.border() + kWindowOffset,
                ts * state->width + kTileBorder, ts * state->height + kTileBorder);

            for (int x = 0; x < ds.width; ++x) {
                for (int y = 0; y < ds.height; ++y) {
                    unsigned char c = state->tiles(x, y) | active(x, y);

                    if (frame >= 0) {
                        int xdist = std::abs(x - state->cx);
                        int ydist = std::abs(y - state->cy);
                        int dist = std::max(xdist, ydist);
                        if (frame >= dist && frame < dist + 4) {
                            unsigned char flash = ((frame - dist) & 1) ? FLASHING : 0;
                            c = static_cast<unsigned char>((c & ~FLASHING) | flash);
                        }
                    }

                    if (ds.visible(x, y) != c || ds.visible(x, y) == 0xFF ||
                        x == state->last_move_col || y == state->last_move_row) {
                        float xs = (y == state->last_move_row) ? xshift : 0.0f;
                        float ys = (x == state->last_move_col) ? yshift : 0.0f;

                        draw_tile(dr, ds, *state, x, y, c, xs, ys);
                        if (xs < 0.0f && x == 0)
                            draw_tile(dr, ds, *state, state->width, y, c, xs, ys);
                        else if (xs > 0.0f && x == state->width - 1)
                            draw_tile(dr, ds, *state, -1, y, c, xs, ys);
                        else if (ys < 0.0f && y == 0)
                            draw_tile(dr, ds, *state, x, state->height, c, xs, ys);
                        else if (ys > 0.0f && y == state->height - 1)
                            draw_tile(dr, ds, *state, x, -1, c, xs, ys);

                        if (x == state->last_move_col || y == state->last_move_row)
                            ds.visible(x, y) = 0xFF;
                        else
                            ds.visible(x, y) = c;
                    }
                }
            }

            for (int x = 0; x < ds.width; ++x)
                for (int y = 0; y < ds.height; ++y)
                    draw_tile_barriers(dr, ds, *state, x, y);
        }

        int n = state->width * state->height;
        int a = 0;
        for (int i = 0; i < n; ++i)
            if (active[i]) ++a;

        std::string statusbuf;
        if (state->used_solve) {
            statusbuf = "Moves since auto-solve: " + std::to_string(state->move_count - state->completed);
        } else {
            statusbuf = std::string(state->completed ? "COMPLETED! Moves: " : "Moves: ") +
                        std::to_string(state->completed ? state->completed : state->move_count);
        }
        if (state->movetarget)
            statusbuf += " (target " + std::to_string(state->movetarget) + ")";
        statusbuf += " Active: " + std::to_string(a) + "/" + std::to_string(n);
        dr.status_bar(statusbuf);
    }

    float anim_length(const GameState &, const GameState &, int, GameUI *) const override {
        return kAnimTime;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        if (!oldstate.completed && newstate.completed &&
            !oldstate.used_solve && !newstate.used_solve) {
            int size = std::max({newstate.cx + 1, newstate.cy + 1,
                                 newstate.width - newstate.cx, newstate.height - newstate.cy});
            return kFlashFrame * (size + 4);
        }
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cur_visible) {
            *x = ds.border() + kWindowOffset + ds.tilesize * ui.cur_x;
            *y = ds.border() + kWindowOffset + ds.tilesize * ui.cur_y;
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }
};

} // namespace puzzles::netslide_game

PUZZLES_REGISTER_GAME(netslide, puzzles::netslide_game::NetslideGame)
