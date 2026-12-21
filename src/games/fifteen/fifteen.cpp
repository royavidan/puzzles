/*
 * fifteen.cpp: standard 15-puzzle.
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
#include <vector>

namespace puzzles::fifteen_game {

constexpr int kPreferredTileSize = 48;
constexpr float kAnimTime = 0.13f;
constexpr float kFlashFrame = 0.13f;

enum Colour {
    COL_BACKGROUND,
    COL_TEXT,
    COL_HIGHLIGHT,
    COL_LOWLIGHT,
    NCOLOURS
};

struct Params : Cloneable<Params, GameParams> {
    int w = 4;
    int h = 4;

    Params() = default;
    Params(int w_, int h_) : w(w_), h(h_) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int n = 0;
    Grid2D<int> tiles;
    int gap_pos = 0;
    int completed = 0;      // move count at time of completion
    bool used_solve = false;
    int movecount = 0;

    int x_of(int i) const noexcept { return i % w; }
    int y_of(int i) const noexcept { return i / w; }
    int idx(int x, int y) const noexcept { return y * w + x; }
};

struct UI : GameUI {
    bool invert_cursor = false;
};

struct DrawState : GameDrawState {
    bool started = false;
    int w = 0;
    int h = 0;
    int bgcolour = COL_BACKGROUND;
    Grid2D<int> tiles;
    int tilesize = 0;

    int border() const noexcept { return tilesize / 2; }
    int highlight_w() const noexcept { return tilesize / 20; }
    int coord(int c) const noexcept { return c * tilesize + border(); }
    int from_coord(int c) const noexcept { return (c - border() + tilesize) / tilesize - 1; }
};

namespace {

int parity_for(int w, int h, int gap) noexcept {
    return (((gap % w) - (w - 1)) ^ ((gap / w) - (h - 1)) ^ ((w * h) + 1)) & 1;
}

int perm_parity(const std::vector<int> &perm) noexcept {
    int n = static_cast<int>(perm.size());
    int ret = 0;
    for (int i = 0; i < n - 1; ++i)
        for (int j = i + 1; j < n; ++j)
            if (perm[i] > perm[j])
                ret = !ret;
    return ret;
}

int perm_parity(const Grid2D<int> &perm) noexcept {
    int n = perm.size();
    int ret = 0;
    for (int i = 0; i < n - 1; ++i)
        for (int j = i + 1; j < n; ++j)
            if (perm[i] > perm[j])
                ret = !ret;
    return ret;
}

bool is_completed(const int *tiles, int n) noexcept {
    for (int p = 0; p < n; ++p)
        if (tiles[p] != (p < n - 1 ? p + 1 : 0))
            return false;
    return true;
}

void legacy_prefs_override(UI &ui_out) {
    static bool initialised = false;
    static int invert_cursor = -1;
    if (!initialised) {
        initialised = true;
        invert_cursor = getenv_bool("FIFTEEN_INVERT_CURSOR", -1);
    }
    if (invert_cursor != -1)
        ui_out.invert_cursor = (invert_cursor != 0);
}

int flip_cursor(int button) noexcept {
    switch (button) {
        case CURSOR_UP:    return CURSOR_DOWN;
        case CURSOR_DOWN:  return CURSOR_UP;
        case CURSOR_LEFT:  return CURSOR_RIGHT;
        case CURSOR_RIGHT: return CURSOR_LEFT;
        default:           return 0;
    }
}

void next_move_3x2(int ax, int ay, int bx, int by,
                   int gx, int gy, int &dx, int &dy) {
    static constexpr std::array<unsigned char, 120> kMove = {
        1,2,0,1,2,2, 2,0,0,2,0,0, 0,0,2,0,2,0, 0,0,0,2,0,2, 2,0,0,0,2,0,
        0,3,0,1,1,1, 3,0,3,2,1,2, 2,1,1,0,1,0, 2,1,2,1,0,1, 1,2,0,2,1,2,
        0,1,3,1,3,0, 1,3,1,3,0,3, 0,0,3,3,0,0, 0,0,0,1,2,1, 3,0,0,1,1,1,
        3,1,1,1,3,0, 1,1,1,1,1,1, 1,3,1,1,3,0, 1,1,3,3,1,3, 1,3,0,0,0,0
    };
    static constexpr std::array<std::pair<int, int>, 4> kDir = {
        {{+1, 0}, {-1, 0}, {0, +1}, {0, -1}}
    };

    int ea = 3 * ay + ax, eb = 3 * by + bx, eg = 3 * gy + gx;
    if (eb > ea) --eb;
    if (eg > ea) --eg;
    if (eg > eb) --eg;
    int v = kMove[ea + eb * 6 + eg * 30];
    dx = kDir[v].first;
    dy = kDir[v].second;
}

void next_move(int nx, int ny, int ox, int oy, int gx, int gy,
               int tx, int ty, int w, int &dx, int &dy) {
    const int to_tile_x = (gx < nx ? +1 : -1);
    const int to_goal_x = (gx < tx ? +1 : -1);
    const bool gap_x_on_goal_side = ((nx - tx) * (nx - gx) > 0);

    assert(nx != tx || ny != ty);
    assert(nx != gx || ny != gy);
    assert(ty <= ny);
    assert(ty <= gy);

    if (tx == w - 2 &&
        ny <= ty + 2 && (nx == tx || nx == tx + 1) &&
        oy <= ty + 2 && (ox == tx || ox == tx + 1) &&
        gy <= ty + 2 && (gx == tx || gx == tx + 1)) {
        next_move_3x2(oy - ty, tx + 1 - ox,
                      ny - ty, tx + 1 - nx,
                      gy - ty, tx + 1 - gx, dy, dx);
        dx *= -1;
        return;
    }

    if (tx == w - 1) {
        if (ny <= ty + 2 && (nx == tx || nx == tx - 1) &&
            gy <= ty + 2 && (gx == tx || gx == tx - 1)) {
            next_move_3x2(ny - ty, tx - nx, 0, 1, gy - ty, tx - gx, dy, dx);
            dx *= -1;
        } else if (gy == ty)
            dy = +1;
        else if (nx != tx || ny != ty + 1) {
            next_move((w - 1) - nx, ny, -1, -1, (w - 1) - gx, gy,
                      0, ty + 1, -1, dx, dy);
            dx *= -1;
        } else if (gx == nx)
            dy = -1;
        else
            dx = +1;
        return;
    }

    if (gy < ny) {
        if (nx == gx || (gy == ty && gx == tx)) dy = +1;
        else if (!gap_x_on_goal_side || ny - ty > std::abs(nx - tx)) dx = to_tile_x;
        else dy = +1;
    } else if (gy == ny) {
        if (nx == tx) dy = (gx > nx || ny > ty + 1) ? -1 : +1;
        else if (gap_x_on_goal_side) dx = to_tile_x;
        else if (gy == ty || (gy == ty + 1 && gx < tx)) dy = +1;
        else dy = -1;
    } else if (nx == tx) {
        if (gx > nx) dy = -1;
        else dx = +1;
    } else if (gx == nx) {
        dx = to_goal_x;
    } else if (gap_x_on_goal_side) {
        if (gy == ty + 1 && gx < tx) dx = to_tile_x;
        else dy = -1;
    } else if (ny - ty > std::abs(nx - tx)) {
        dy = -1;
    } else {
        dx = to_tile_x;
    }
}

bool compute_hint(const State &st, int &out_x, int &out_y) {
    int gx = st.x_of(st.gap_pos), gy = st.y_of(st.gap_pos);
    int w = st.w, h = st.h, n = st.n;
    int next_piece = 0, next_piece_2 = 0, solr = 0, solc = 0;
    int unsolved_rows = h, unsolved_cols = w;

    while (solr < h && solc < w) {
        int start = solr * w + solc;
        int step = (unsolved_cols <= unsolved_rows) ? 1 : w;
        int stop = (unsolved_cols <= unsolved_rows) ? unsolved_cols : unsolved_rows;
        int i = 0;
        for (; i < stop; ++i) {
            int j = start + i * step;
            if (st.tiles[j] != j + 1) {
                next_piece = j + 1;
                next_piece_2 = next_piece + step;
                break;
            }
        }
        if (i < stop) break;
        if (unsolved_cols <= unsolved_rows) { ++solr; --unsolved_rows; }
        else { ++solc; --unsolved_cols; }
    }

    if (next_piece == n)
        return false;

    int tx = st.x_of(next_piece - 1), ty = st.y_of(next_piece - 1);
    int i = 0;
    while (i < n && st.tiles[i] != next_piece) ++i;
    int nx = st.x_of(i), ny = st.y_of(i);
    i = 0;
    while (i < n && st.tiles[i] != next_piece_2) ++i;
    int ox = st.x_of(i), oy = st.y_of(i);

    int dx = 0, dy = 0;
    if (unsolved_cols <= unsolved_rows)
        next_move(nx, ny, ox, oy, gx, gy, tx, ty, w, dx, dy);
    else
        next_move(ny, nx, oy, ox, gy, gx, ty, tx, h, dy, dx);

    assert(dx || dy);
    out_x = gx + dx;
    out_y = gy + dy;
    return true;
}

void draw_tile(Drawing dr, const DrawState &ds, int x, int y, int tile, int flash_colour) {
    int ts = ds.tilesize;
    int hw = ds.highlight_w();
    if (tile == 0) {
        dr.rect(x, y, ts, ts, flash_colour);
    } else {
        std::array<int, 6> coords = {
            x + ts - 1, y + ts - 1,
            x + ts - 1, y,
            x, y + ts - 1
        };
        dr.polygon(coords, COL_LOWLIGHT, COL_LOWLIGHT);
        coords[0] = x;
        coords[1] = y;
        dr.polygon(coords, COL_HIGHLIGHT, COL_HIGHLIGHT);

        dr.rect(x + hw, y + hw, ts - 2 * hw, ts - 2 * hw, flash_colour);
        dr.text(x + ts / 2, y + ts / 2, FONT_VARIABLE, ts / 3,
                ALIGN_VCENTRE | ALIGN_HCENTRE, COL_TEXT, std::to_string(tile));
    }
    dr.update(x, y, ts, ts);
}

} // namespace

class FifteenGame final : public Game {
public:
    const char *name() const override { return "Fifteen"; }
    const char *winhelp_topic() const override { return "games.fifteen"; }
    const char *htmlhelp_topic() const override { return "fifteen"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_prefs() const override { return true; }
    bool wants_statusbar() const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(4, 4);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.push_back({"4x4", default_params()});
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        const char *s = sv.data();
        const char *end = s + sv.size();
        ret.w = ret.h = std::atoi(s);
        while (s < end && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        if (s < end && *s == 'x') {
            ++s;
            ret.h = std::atoi(s);
        }
    }

    std::string encode_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        return std::to_string(p.w) + "x" + std::to_string(p.h);
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()));
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 2 || p.h < 2)
            return "Width and height must both be at least two";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int n = p.w * p.h;
        std::vector<int> tiles(static_cast<std::size_t>(n));
        std::vector<bool> used(static_cast<std::size_t>(n));

        do {
            std::fill(tiles.begin(), tiles.end(), -1);
            std::fill(used.begin(), used.end(), false);

            int gap = static_cast<int>(rs.upto(static_cast<unsigned long>(n)));
            tiles[gap] = 0;
            used[0] = true;

            int x = 0;
            for (int i = n - 1; i > 2; --i) {
                int k = static_cast<int>(rs.upto(static_cast<unsigned long>(i)));
                int j = 0;
                for (; j < n; ++j)
                    if (!used[j] && (k-- == 0)) break;
                assert(j < n && !used[j]);
                used[j] = true;
                while (tiles[x] >= 0) ++x;
                assert(x < n);
                tiles[x] = j;
            }

            while (tiles[x] >= 0) ++x;
            int x1 = x++;
            while (tiles[x] >= 0) ++x;
            int x2 = x;

            int p1 = 0;
            while (p1 < n && used[p1]) ++p1;
            int p2 = p1 + 1;
            while (p2 < n && used[p2]) ++p2;

            int parity = parity_for(p.w, p.h, gap);
            tiles[x1] = p1;
            tiles[x2] = p2;
            if (perm_parity(tiles) != parity) {
                std::swap(tiles[x1], tiles[x2]);
                assert(perm_parity(tiles) == parity);
            }
        } while (is_completed(tiles.data(), n));

        std::string ret;
        for (int i = 0; i < n; ++i) {
            if (i > 0) ret.push_back(',');
            ret += std::to_string(tiles[i]);
        }
        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int area = p.w * p.h;
        std::vector<bool> used(static_cast<std::size_t>(area), false);
        std::size_t pos = 0;

        for (int i = 0; i < area; ++i) {
            if (pos >= desc.size() || desc[pos] < '0' || desc[pos] > '9')
                return "Not enough numbers in string";
            std::size_t start = pos;
            while (pos < desc.size() && desc[pos] >= '0' && desc[pos] <= '9') ++pos;
            if (i < area - 1 && (pos >= desc.size() || desc[pos] != ','))
                return "Expected comma after number";
            if (i == area - 1 && pos < desc.size())
                return "Excess junk at end of string";

            int num = std::atoi(std::string(desc.substr(start, pos - start)).c_str());
            if (num < 0 || num >= area) return "Number out of range";
            if (used[num]) return "Number used twice";
            used[num] = true;
            if (pos < desc.size()) ++pos;
        }
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto st = std::make_unique<State>();
        st->w = p.w;
        st->h = p.h;
        st->n = p.w * p.h;
        st->tiles.resize(p.w, p.h, 0);

        std::string dstr(desc);
        const char *q = dstr.c_str();
        for (int i = 0; i < st->n; ++i) {
            assert(*q);
            st->tiles[i] = std::atoi(q);
            if (st->tiles[i] == 0) st->gap_pos = i;
            while (*q && *q != ',') ++q;
            if (*q) ++q;
        }
        assert(!*q);
        assert(st->tiles[st->gap_pos] == 0);
        return st;
    }

    std::optional<std::string> solve(const GameState &, const GameState &,
                                     const char *, const char **) const override {
        return std::string("S");
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int col = static_cast<int>(std::to_string(st.n - 1).size());
        std::string ret;
        ret.reserve(static_cast<std::size_t>(st.h * st.w * (col + 1)));

        for (int y = 0; y < st.h; ++y) {
            for (int x = 0; x < st.w; ++x) {
                int v = st.tiles(x, y);
                std::string cell = (v == 0) ? "" : std::to_string(v);
                if (static_cast<int>(cell.size()) < col)
                    ret.append(static_cast<std::size_t>(col - static_cast<int>(cell.size())), ' ');
                ret += cell;
                ret.push_back((x + 1 == st.w) ? '\n' : ' ');
            }
        }
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        legacy_prefs_override(*ui);
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        auto &ui = static_cast<UI &>(gui);
        return {
            ConfigField::choices("Sense of arrow keys", ":Move the tile:Move the gap",
                                 ui.invert_cursor ? 1 : 0, "arrow-semantics", ":tile:gap"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        static_cast<UI &>(gui).invert_cursor = (cfg[0].selected != 0);
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        const auto &ui = *static_cast<const UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int cx = st.x_of(st.gap_pos), nx = cx;
        int cy = st.y_of(st.gap_pos), ny = cy;

        button = STRIP_BUTTON_MODIFIERS(button);
        if (button == LEFT_BUTTON) {
            nx = ds.from_coord(x);
            ny = ds.from_coord(y);
            if (nx < 0 || nx >= st.w || ny < 0 || ny >= st.h)
                return MoveResult::unused();
        } else if (IS_CURSOR_MOVE(button)) {
            button = flip_cursor(button);
            if (ui.invert_cursor) button = flip_cursor(button);
            move_cursor(button, &nx, &ny, st.w, st.h, false, nullptr);
        } else if ((button == 'h' || button == 'H') && !st.completed) {
            if (!compute_hint(st, nx, ny))
                return MoveResult::no_effect();
        } else {
            return MoveResult::unused();
        }

        if ((cx == nx) ^ (cy == ny))
            return MoveResult::move("M" + std::to_string(nx) + "," + std::to_string(ny));
        return MoveResult::no_effect();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        if (move == "S") {
            auto ret = std::make_unique<State>(from);
            for (int i = 0; i < ret->n; ++i)
                ret->tiles[i] = (i + 1) % ret->n;
            ret->gap_pos = ret->n - 1;
            ret->used_solve = true;
            ret->completed = ret->movecount = 1;
            return ret;
        }

        int gx = from.x_of(from.gap_pos), gy = from.y_of(from.gap_pos);
        int dx = 0, dy = 0;
        std::string mstr(move);
        if (mstr.empty() || mstr[0] != 'M' ||
            std::sscanf(mstr.c_str() + 1, "%d,%d", &dx, &dy) != 2 ||
            (dx == gx && dy == gy) || (dx != gx && dy != gy) ||
            dx < 0 || dx >= from.w || dy < 0 || dy >= from.h)
            return nullptr;

        int ux = (dx < gx ? -1 : dx > gx ? +1 : 0);
        int uy = (dy < gy ? -1 : dy > gy ? +1 : 0);
        int up = from.idx(ux, uy);

        auto ret = std::make_unique<State>(from);
        ret->gap_pos = from.idx(dx, dy);
        assert(ret->gap_pos >= 0 && ret->gap_pos < ret->n);
        ret->tiles[ret->gap_pos] = 0;

        for (int p = from.gap_pos; p != ret->gap_pos; p += up) {
            assert(p >= 0 && p < from.n);
            ret->tiles[p] = from.tiles[p + up];
            ret->movecount++;
        }
        if (!ret->completed && is_completed(ret->tiles.data(), ret->n))
            ret->completed = ret->movecount;
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int border = tilesize / 2;
        x = tilesize * p.w + 2 * border;
        y = tilesize * p.h + 2 * border;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);
        ret[COL_TEXT] = {0.0f, 0.0f, 0.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = st.w;
        ds->h = st.h;
        ds->tiles.resize(st.w, st.h, -1);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *old_gs, const GameState &new_gs,
                int, const GameUI *, float animtime, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);
        const auto *oldst = static_cast<const State *>(old_gs);

        int bgcolour = COL_BACKGROUND;
        if (flashtime > 0.0f) {
            int frame = static_cast<int>(flashtime / kFlashFrame);
            bgcolour = (frame % 2) ? COL_LOWLIGHT : COL_HIGHLIGHT;
        }

        if (!ds.started) {
            int hw = ds.highlight_w(), ts = ds.tilesize;
            std::array<int, 10> coords = {
                ds.coord(st.w) + hw - 1, ds.coord(st.h) + hw - 1,
                ds.coord(st.w) + hw - 1, ds.coord(0) - hw,
                ds.coord(st.w) + hw - 1 - ts, ds.coord(0) - hw + ts,
                ds.coord(0) - hw + ts, ds.coord(st.h) + hw - 1 - ts,
                ds.coord(0) - hw, ds.coord(st.h) + hw - 1
            };
            dr.polygon(coords, COL_HIGHLIGHT, COL_HIGHLIGHT);
            coords[0] = ds.coord(0) - hw;
            coords[1] = ds.coord(0) - hw;
            dr.polygon(coords, COL_LOWLIGHT, COL_LOWLIGHT);
            ds.started = true;
        }

        for (int pass = 0; pass < 2; ++pass) {
            for (int i = 0; i < st.n; ++i) {
                int t = (oldst && oldst->tiles[i] != st.tiles[i]) ? -1 : st.tiles[i];
                int t0 = t;

                if (ds.bgcolour != bgcolour || ds.tiles[i] != t || ds.tiles[i] == -1 || t == -1) {
                    int x = 0, y = 0;
                    if (t == -1) {
                        if (pass == 0) {
                            x = ds.coord(st.x_of(i));
                            y = ds.coord(st.y_of(i));
                            t = 0;
                        } else {
                            t = st.tiles[i];
                            if (t == 0) continue;
                            int x1 = ds.coord(st.x_of(i)), y1 = ds.coord(st.y_of(i));
                            int j = 0;
                            while (j < oldst->n && oldst->tiles[j] != t) ++j;
                            assert(j < oldst->n);
                            int x0 = ds.coord(st.x_of(j)), y0 = ds.coord(st.y_of(j));
                            float c = std::clamp(animtime / kAnimTime, 0.0f, 1.0f);
                            x = x0 + static_cast<int>(c * (x1 - x0));
                            y = y0 + static_cast<int>(c * (y1 - y0));
                        }
                    } else {
                        if (pass == 0) continue;
                        x = ds.coord(st.x_of(i));
                        y = ds.coord(st.y_of(i));
                    }
                    draw_tile(dr, ds, x, y, t, bgcolour);
                }
                ds.tiles[i] = t0;
            }
        }
        ds.bgcolour = bgcolour;

        const State &shown = oldst ? *oldst : st;
        std::string statusbuf;
        if (shown.used_solve) {
            statusbuf = "Moves since auto-solve: " + std::to_string(shown.movecount - shown.completed);
        } else {
            statusbuf = (shown.completed ? "COMPLETED! Moves: " : "Moves: ") +
                        std::to_string(shown.completed ? shown.completed : shown.movecount);
        }
        dr.status_bar(statusbuf);
    }

    float anim_length(const GameState &, const GameState &, int, GameUI *) const override {
        return kAnimTime;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs, int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed && !oldst.used_solve && !newst.used_solve)
            return 2.0f * kFlashFrame;
        return 0.0f;
    }

    void get_cursor_location(const GameUI &, const GameDrawState &gds,
                             const GameState &gs, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &st = static_cast<const State &>(gs);
        const auto &ds = static_cast<const DrawState &>(gds);
        *x = ds.coord(st.x_of(st.gap_pos));
        *y = ds.coord(st.y_of(st.gap_pos));
        *w = *h = ds.tilesize;
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }
};

} // namespace puzzles::fifteen_game

PUZZLES_REGISTER_GAME(fifteen, puzzles::fifteen_game::FifteenGame)

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::fifteen_game;
    FifteenGame game;
    const char *progname = argv[0];
    char *id = nullptr;
    bool grade = false;

    while (--argc > 0) {
        char *p = *++argv;
        if (std::string_view(p) == "-v") {
        } else if (std::string_view(p) == "-g") {
            grade = true;
        } else if (*p == '-') {
            std::fprintf(stderr, "%s: unrecognised option `%s'\n", progname, p);
            return 1;
        } else {
            id = p;
        }
    }

    if (!id) {
        std::fprintf(stderr, "usage: %s [-g | -v] <game_id>\n", progname);
        return 1;
    }

    char *desc = std::strchr(id, ':');
    if (!desc) {
        std::fprintf(stderr, "%s: game id expects a colon in it\n", progname);
        return 1;
    }
    *desc++ = '\0';

    auto params = game.default_params();
    game.decode_params(*params, id);
    if (const char *err = game.validate_desc(*params, desc)) {
        std::fprintf(stderr, "%s: %s\n", progname, err);
        return 1;
    }

    auto gs = game.new_game(nullptr, *params, desc);
    auto *st = static_cast<State *>(gs.get());
    bool solvable = (parity_for(st->w, st->h, st->gap_pos) == perm_parity(st->tiles));
    if (grade || !solvable) {
        std::fputs(solvable ? "Game is solvable" : "Game is unsolvable",
                   grade ? stdout : stderr);
        return !grade;
    }

    for (int limit = 5 * st->n * st->n * st->n; limit; --limit) {
        int x = 0, y = 0;
        if (!compute_hint(*st, x, y)) {
            std::fprintf(stderr, "couldn't compute next move while solving %s:%s", id, desc);
            return 1;
        }
        std::printf("Move the space to (%d, %d), moving %d into the space\n",
                    x + 1, y + 1, st->tiles(x, y));
        auto next_gs = game.execute_move(*st, "M" + std::to_string(x) + "," + std::to_string(y));
        if (!next_gs) {
            std::fprintf(stderr, "invalid move when solving %s:%s\n", id, desc);
            return 1;
        }
        gs = std::move(next_gs);
        st = static_cast<State *>(gs.get());
        if (st->completed)
            return 0;
    }

    std::fprintf(stderr, "ran out of moves for %s:%s\n", id, desc);
    return 1;
}

#endif
