/*
 * sixteen.cpp: `16-puzzle', a sliding-tiles jigsaw which differs
 * from the 15-puzzle in that you toroidally rotate a row or column
 * at a time.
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
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::sixteen_game {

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
    int movetarget = 0;

    Params() = default;
    Params(int w_, int h_, int movetarget_ = 0)
        : w(w_), h(h_), movetarget(movetarget_) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int n = 0;
    Grid2D<int> tiles;
    int completed = 0;
    bool used_solve = false;
    int movecount = 0;
    int movetarget = 0;
    int last_movement_sense = 0;

    int x_of(int i) const noexcept { return i % w; }
    int y_of(int i) const noexcept { return i / w; }
    int idx(int x, int y) const noexcept { return y * w + x; }
    bool is_tile_cursor(int i, int x, int y) const noexcept {
        return i == idx(x, y) && 0 <= x && x < w && 0 <= y && y < h;
    }
};

enum class CursorMode { Unlocked, LockTile, LockPosition };

struct UI : GameUI {
    int cur_x = 0;
    int cur_y = 0;
    bool cur_visible = false;
    CursorMode cur_mode = CursorMode::Unlocked;
};

struct DrawState : GameDrawState {
    bool started = false;
    int w = 0;
    int h = 0;
    int bgcolour = COL_BACKGROUND;
    Grid2D<int> tiles;
    int tilesize = 0;
    int cur_x = -1;
    int cur_y = -1;

    int border() const noexcept { return tilesize; }
    int highlight_w() const noexcept { return tilesize / 20; }
    int coord(int x) const noexcept { return x * tilesize + border(); }
    int from_coord(int x) const noexcept { return (x - border() + 2 * tilesize) / tilesize - 2; }
};

namespace {

int perm_parity(const std::vector<int> &perm) noexcept {
    int n = static_cast<int>(perm.size());
    int ret = 0;
    for (int i = 0; i < n - 1; ++i)
        for (int j = i + 1; j < n; ++j)
            if (perm[i] > perm[j])
                ret = !ret;
    return ret;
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

void draw_arrow(Drawing dr, const DrawState &ds, int x, int y, int xdx, int xdy, bool cur) {
    int ts = ds.tilesize;
    int ydy = -xdx, ydx = xdy;
    std::array<int, 14> coords{};

    auto set_pt = [&](int n, int xx, int yy) {
        coords[static_cast<std::size_t>(2 * n + 0)] = x + xx * xdx + yy * ydx;
        coords[static_cast<std::size_t>(2 * n + 1)] = y + xx * xdy + yy * ydy;
    };

    set_pt(0, ts / 2, 3 * ts / 4);
    set_pt(1, 3 * ts / 4, ts / 2);
    set_pt(2, 5 * ts / 8, ts / 2);
    set_pt(3, 5 * ts / 8, ts / 4);
    set_pt(4, 3 * ts / 8, ts / 4);
    set_pt(5, 3 * ts / 8, ts / 2);
    set_pt(6, ts / 4, ts / 2);

    dr.polygon(coords, cur ? COL_HIGHLIGHT : COL_LOWLIGHT, COL_TEXT);
}

void draw_arrow_for_cursor(Drawing dr, const DrawState &ds, int cur_x, int cur_y, bool cur) {
    if (cur_x == -1 && cur_y == -1)
        return;
    else if (cur_x == -1)
        draw_arrow(dr, ds, ds.coord(0), ds.coord(cur_y + 1), 0, -1, cur);
    else if (cur_x == ds.w)
        draw_arrow(dr, ds, ds.coord(ds.w), ds.coord(cur_y), 0, +1, cur);
    else if (cur_y == -1)
        draw_arrow(dr, ds, ds.coord(cur_x), ds.coord(0), +1, 0, cur);
    else if (cur_y == ds.h)
        draw_arrow(dr, ds, ds.coord(cur_x + 1), ds.coord(ds.h), -1, 0, cur);
    else
        return;

    dr.update(ds.coord(cur_x), ds.coord(cur_y), ds.tilesize, ds.tilesize);
}

} // namespace

class SixteenGame final : public Game {
public:
    const char *name() const override { return "Sixteen"; }
    const char *winhelp_topic() const override { return "games.sixteen"; }
    const char *htmlhelp_topic() const override { return "sixteen"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool wants_statusbar() const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(4, 4, 0);
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<std::pair<int, int>, 5> kPresets = {
            {{3, 3}, {4, 3}, {4, 4}, {5, 4}, {5, 5}}
        };
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (auto [w, h] : kPresets) {
            out.push_back({std::to_string(w) + "x" + std::to_string(h),
                           std::make_unique<Params>(w, h, 0)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string str(sv);
        const char *s = str.c_str();
        ret.w = ret.h = std::atoi(s);
        ret.movetarget = 0;
        while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        if (*s == 'x') {
            ++s;
            ret.h = std::atoi(s);
            while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        }
        if (*s == 'm') {
            ++s;
            ret.movetarget = std::atoi(s);
            while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        }
    }

    std::string encode_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (p.movetarget)
            ret += "m" + std::to_string(p.movetarget);
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::integer("Number of shuffling moves", p.movetarget),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            std::atoi(cfg[2].sval.c_str()));
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 2 || p.h < 2)
            return "Width and height must both be at least two";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";
        if (p.movetarget < 0)
            return "Number of shuffling moves may not be negative";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int n = p.w * p.h;
        std::vector<int> tiles(static_cast<std::size_t>(n));

        if (p.movetarget) {
            int prevoffset = -1;
            int maxdim = std::max(p.w, p.h);
            std::vector<int> prevmoves(static_cast<std::size_t>(maxdim), 0);

            for (int i = 0; i < n; ++i)
                tiles[static_cast<std::size_t>(i)] = i;

            for (int i = 0; i < p.movetarget; ++i) {
                int start = 0, offset = 0, len = 0, direction = 0, index = 0;

                while (true) {
                    int j = static_cast<int>(rs.upto(static_cast<unsigned long>(p.w + p.h)));
                    if (j < p.w) {
                        index = j;
                        start = j;
                        offset = p.w;
                        len = p.h;
                    } else {
                        index = j - p.w;
                        start = index * p.w;
                        offset = 1;
                        len = p.w;
                    }

                    direction = -1 + 2 * static_cast<int>(rs.upto(2));

                    if (offset == prevoffset) {
                        int tmp = prevmoves[static_cast<std::size_t>(index)] + direction;
                        if (std::abs(2 * tmp) > len ||
                            std::abs(tmp) < std::abs(prevmoves[static_cast<std::size_t>(index)]))
                            continue;
                    }

                    if (offset != prevoffset) {
                        std::fill(prevmoves.begin(), prevmoves.end(), 0);
                        prevoffset = offset;
                    }
                    prevmoves[static_cast<std::size_t>(index)] += direction;
                    break;
                }

                if (direction < 0) {
                    start += (len - 1) * offset;
                    offset = -offset;
                }
                int tmp = tiles[static_cast<std::size_t>(start)];
                for (int j = 0; j + 1 < len; ++j)
                    tiles[static_cast<std::size_t>(start + j * offset)] =
                        tiles[static_cast<std::size_t>(start + (j + 1) * offset)];
                tiles[static_cast<std::size_t>(start + (len - 1) * offset)] = tmp;
            }
        } else {
            std::vector<bool> used(static_cast<std::size_t>(n), false);
            std::fill(tiles.begin(), tiles.end(), -1);

            int stop = (p.w & p.h & 1) ? 2 : 0;
            int x = 0;
            for (int i = n; i > stop; --i) {
                int k = i > 1 ? static_cast<int>(rs.upto(static_cast<unsigned long>(i))) : 0;
                int j = 0;
                for (; j < n; ++j)
                    if (!used[static_cast<std::size_t>(j)] && (k-- == 0))
                        break;
                assert(j < n && !used[static_cast<std::size_t>(j)]);
                used[static_cast<std::size_t>(j)] = true;

                while (tiles[static_cast<std::size_t>(x)] >= 0) ++x;
                assert(x < n);
                tiles[static_cast<std::size_t>(x)] = j;
            }

            if (stop) {
                while (tiles[static_cast<std::size_t>(x)] >= 0) ++x;
                assert(x < n);
                int x1 = x++;
                while (tiles[static_cast<std::size_t>(x)] >= 0) ++x;
                assert(x < n);
                int x2 = x;

                int p1 = 0;
                while (p1 < n && used[static_cast<std::size_t>(p1)]) ++p1;
                int p2 = p1 + 1;
                while (p2 < n && used[static_cast<std::size_t>(p2)]) ++p2;

                tiles[static_cast<std::size_t>(x1)] = p1;
                tiles[static_cast<std::size_t>(x2)] = p2;
                if (perm_parity(tiles) != 0) {
                    std::swap(tiles[static_cast<std::size_t>(x1)],
                              tiles[static_cast<std::size_t>(x2)]);
                    assert(perm_parity(tiles) == 0);
                }
            }
        }

        std::string ret;
        for (int i = 0; i < n; ++i) {
            if (i > 0) ret.push_back(',');
            ret += std::to_string(tiles[static_cast<std::size_t>(i)] + 1);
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
            if (num < 1 || num > area)
                return "Number out of range";
            if (used[static_cast<std::size_t>(num - 1)])
                return "Number used twice";
            used[static_cast<std::size_t>(num - 1)] = true;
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
        st->movetarget = p.movetarget;

        std::string dstr(desc);
        const char *q = dstr.c_str();
        for (int i = 0; i < st->n; ++i) {
            assert(*q);
            st->tiles[i] = std::atoi(q);
            while (*q && *q != ',') ++q;
            if (*q) ++q;
        }
        assert(!*q);
        return st;
    }

    std::optional<std::string> solve(const GameState &, const GameState &,
                                     const char *, const char **) const override {
        return std::string("S");
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int col = static_cast<int>(std::to_string(st.n).size());
        std::string ret;
        ret.reserve(static_cast<std::size_t>(st.h * st.w * (col + 1)));

        for (int y = 0; y < st.h; ++y) {
            for (int x = 0; x < st.w; ++x) {
                std::string cell = std::to_string(st.tiles(x, y));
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
        ui->cur_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &st = static_cast<const State &>(gs);
        if (IS_CURSOR_SELECT(button) && ui.cur_visible) {
            if (ui.cur_x == -1 || ui.cur_x == st.w ||
                ui.cur_y == -1 || ui.cur_y == st.h)
                return button == CURSOR_SELECT2 ? "Back" : "Slide";
            if (button == CURSOR_SELECT)
                return ui.cur_mode == CursorMode::LockTile ? "Unlock" : "Lock tile";
            if (button == CURSOR_SELECT2)
                return ui.cur_mode == CursorMode::LockPosition ? "Unlock" : "Lock pos";
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        bool shift = (button & MOD_SHFT) != 0;
        bool control = (button & MOD_CTRL) != 0;
        int pad = button & MOD_NUM_KEYPAD;
        button = STRIP_BUTTON_MODIFIERS(button);

        if (IS_CURSOR_MOVE(button) || pad) {
            if (!ui.cur_visible) {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }

            if (control || shift || ui.cur_mode != CursorMode::Unlocked) {
                int nx = ui.cur_x, ny = ui.cur_y;
                int xwrap = nx, ywrap = ny;
                if (nx < 0 || nx >= st.w || ny < 0 || ny >= st.h)
                    return MoveResult::none();
                move_cursor(button | pad, &nx, &ny, st.w, st.h, false, nullptr);
                move_cursor(button | pad, &xwrap, &ywrap, st.w, st.h, true, nullptr);

                std::string buf;
                if (nx != xwrap) {
                    buf = "R" + std::to_string(ny) + "," + (nx ? "+1" : "-1");
                } else if (ny != ywrap) {
                    buf = "C" + std::to_string(nx) + "," + (ny ? "+1" : "-1");
                } else if (nx == ui.cur_x) {
                    buf = "C" + std::to_string(nx) + "," + std::to_string(ny - ui.cur_y);
                } else {
                    buf = "R" + std::to_string(ny) + "," + std::to_string(nx - ui.cur_x);
                }

                if (control || (!shift && ui.cur_mode == CursorMode::LockTile)) {
                    ui.cur_x = xwrap;
                    ui.cur_y = ywrap;
                }
                return MoveResult::move(std::move(buf));
            } else {
                int nx = ui.cur_x + 1, ny = ui.cur_y + 1;
                move_cursor(button | pad, &nx, &ny, st.w + 2, st.h + 2, false, nullptr);

                if (nx == 0 && ny == 0) {
                    int t = ui.cur_x;
                    ui.cur_x = ui.cur_y;
                    ui.cur_y = t;
                } else if (nx == 0 && ny == st.h + 1) {
                    int t = ui.cur_x;
                    ui.cur_x = (st.h - 1) - ui.cur_y;
                    ui.cur_y = (st.h - 1) - t;
                } else if (nx == st.w + 1 && ny == 0) {
                    int t = ui.cur_x;
                    ui.cur_x = (st.w - 1) - ui.cur_y;
                    ui.cur_y = (st.w - 1) - t;
                } else if (nx == st.w + 1 && ny == st.h + 1) {
                    int t = ui.cur_x;
                    ui.cur_x = st.w - st.h + ui.cur_y;
                    ui.cur_y = st.h - st.w + t;
                } else {
                    ui.cur_x = nx - 1;
                    ui.cur_y = ny - 1;
                }

                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
        }

        int cx = -1, cy = -1;
        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            cx = ds.from_coord(x);
            cy = ds.from_coord(y);
            ui.cur_visible = false;
        } else if (IS_CURSOR_SELECT(button)) {
            if (ui.cur_visible) {
                if (ui.cur_x == -1 || ui.cur_x == st.w ||
                    ui.cur_y == -1 || ui.cur_y == st.h) {
                    cx = ui.cur_x;
                    cy = ui.cur_y;
                } else {
                    CursorMode m = (button == CURSOR_SELECT2)
                                       ? CursorMode::LockPosition
                                       : CursorMode::LockTile;
                    ui.cur_mode = (ui.cur_mode == m ? CursorMode::Unlocked : m);
                    return MoveResult::ui_update();
                }
            } else {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
        } else {
            return MoveResult::none();
        }

        int dx = 0, dy = 0;
        if (cx == -1 && cy >= 0 && cy < st.h)
            dx = -1, dy = 0;
        else if (cx == st.w && cy >= 0 && cy < st.h)
            dx = +1, dy = 0;
        else if (cy == -1 && cx >= 0 && cx < st.w)
            dy = -1, dx = 0;
        else if (cy == st.h && cx >= 0 && cx < st.w)
            dy = +1, dx = 0;
        else
            return MoveResult::ui_update();

        if (button == RIGHT_BUTTON || button == CURSOR_SELECT2) {
            dx = -dx;
            dy = -dy;
        }

        if (dx)
            return MoveResult::move("R" + std::to_string(cy) + "," + std::to_string(dx));
        return MoveResult::move("C" + std::to_string(cx) + "," + std::to_string(dy));
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        if (move == "S") {
            auto ret = std::make_unique<State>(from);
            for (int i = 0; i < ret->n; ++i)
                ret->tiles[i] = i + 1;
            ret->used_solve = true;
            ret->completed = ret->movecount = 1;
            return ret;
        }

        std::string mstr(move);
        int cx = 0, cy = 0, dx = 0, dy = 0, n = 0;
        if (!mstr.empty() && mstr[0] == 'R' &&
            std::sscanf(mstr.c_str() + 1, "%d,%d", &cy, &dx) == 2 &&
            cy >= 0 && cy < from.h && -from.h <= dx && dx <= from.w) {
            cx = dy = 0;
            n = from.w;
        } else if (!mstr.empty() && mstr[0] == 'C' &&
                   std::sscanf(mstr.c_str() + 1, "%d,%d", &cx, &dy) == 2 &&
                   cx >= 0 && cx < from.w && -from.h <= dy && dy <= from.h) {
            cy = dx = 0;
            n = from.h;
        } else {
            return nullptr;
        }

        auto ret = std::make_unique<State>(from);
        do {
            int tx = (cx - dx + from.w) % from.w;
            int ty = (cy - dy + from.h) % from.h;
            ret->tiles(cx, cy) = from.tiles(tx, ty);
            cx = tx;
            cy = ty;
        } while (--n > 0);

        ret->movecount++;
        ret->last_movement_sense = dx + dy;

        if (!ret->completed) {
            ret->completed = ret->movecount;
            for (int i = 0; i < ret->n; ++i)
                if (ret->tiles[i] != i + 1)
                    ret->completed = 0;
        }
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int border = tilesize;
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
                int dir, const GameUI *gui,
                float animtime, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);
        const auto *oldst = static_cast<const State *>(old_gs);
        const auto &ui = *static_cast<const UI *>(gui);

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

            for (int i = 0; i < st.w; ++i) {
                draw_arrow(dr, ds, ds.coord(i), ds.coord(0), +1, 0, false);
                draw_arrow(dr, ds, ds.coord(i + 1), ds.coord(st.h), -1, 0, false);
            }
            for (int i = 0; i < st.h; ++i) {
                draw_arrow(dr, ds, ds.coord(st.w), ds.coord(i), 0, +1, false);
                draw_arrow(dr, ds, ds.coord(0), ds.coord(i + 1), 0, -1, false);
            }
            ds.started = true;
        }

        int cur_x = ui.cur_visible ? ui.cur_x : -1;
        int cur_y = ui.cur_visible ? ui.cur_y : -1;

        if (cur_x != ds.cur_x || cur_y != ds.cur_y) {
            draw_arrow_for_cursor(dr, ds, cur_x, cur_y, true);
            draw_arrow_for_cursor(dr, ds, ds.cur_x, ds.cur_y, false);
        }

        {
            auto clip = dr.scoped_clip(ds.coord(0), ds.coord(0),
                                       ds.tilesize * st.w, ds.tilesize * st.h);

            for (int i = 0; i < st.n; ++i) {
                int t = (oldst && oldst->tiles[i] != st.tiles[i]) ? -1 : st.tiles[i];
                int t0 = t;

                if (ds.bgcolour != bgcolour || ds.tiles[i] != t ||
                    ds.tiles[i] == -1 || t == -1 ||
                    ((ds.cur_x != cur_x || ds.cur_y != cur_y) &&
                     (st.is_tile_cursor(i, ds.cur_x, ds.cur_y) ||
                      st.is_tile_cursor(i, cur_x, cur_y)))) {
                    int x = 0, y = 0, x2 = -1, y2 = -1;

                    if (t == -1) {
                        int sense = (dir < 0) ? (assert(oldst), -oldst->last_movement_sense)
                                              : st.last_movement_sense;
                        t = st.tiles[i];

                        int x1 = ds.coord(st.x_of(i));
                        int y1 = ds.coord(st.y_of(i));
                        int j = 0;
                        while (j < oldst->n && oldst->tiles[j] != st.tiles[i]) ++j;
                        assert(j < oldst->n);
                        int x0 = ds.coord(st.x_of(j));
                        int y0 = ds.coord(st.y_of(j));

                        int dx = x1 - x0;
                        if (dx != 0 && dx != ds.tilesize * sense) {
                            dx = (dx < 0 ? dx + ds.tilesize * st.w
                                         : dx - ds.tilesize * st.w);
                            assert(std::abs(dx) == ds.tilesize);
                        }
                        int dy = y1 - y0;
                        if (dy != 0 && dy != ds.tilesize * sense) {
                            dy = (dy < 0 ? dy + ds.tilesize * st.h
                                         : dy - ds.tilesize * st.h);
                            assert(std::abs(dy) == ds.tilesize);
                        }

                        float c = std::clamp(animtime / kAnimTime, 0.0f, 1.0f);
                        x = x0 + static_cast<int>(c * dx);
                        y = y0 + static_cast<int>(c * dy);
                        x2 = x1 - dx + static_cast<int>(c * dx);
                        y2 = y1 - dy + static_cast<int>(c * dy);
                    } else {
                        x = ds.coord(st.x_of(i));
                        y = ds.coord(st.y_of(i));
                    }

                    draw_tile(dr, ds, x, y, t,
                              (x2 == -1 && st.is_tile_cursor(i, cur_x, cur_y))
                                  ? COL_LOWLIGHT : bgcolour);
                    if (x2 != -1 || y2 != -1)
                        draw_tile(dr, ds, x2, y2, t, bgcolour);
                }
                ds.tiles[i] = t0;
            }
        }

        ds.cur_x = cur_x;
        ds.cur_y = cur_y;
        ds.bgcolour = bgcolour;

        const State &shown = oldst ? *oldst : st;
        std::string statusbuf;
        if (shown.used_solve) {
            statusbuf = "Moves since auto-solve: " +
                        std::to_string(shown.movecount - shown.completed);
        } else {
            statusbuf = std::string(shown.completed ? "COMPLETED! Moves: " : "Moves: ") +
                        std::to_string(shown.completed ? shown.completed : shown.movecount);
            if (shown.movetarget)
                statusbuf += " (target " + std::to_string(shown.movetarget) + ")";
        }
        dr.status_bar(statusbuf);
    }

    float anim_length(const GameState &, const GameState &, int, GameUI *) const override {
        return kAnimTime;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed && !oldst.used_solve && !newst.used_solve)
            return 2.0f * kFlashFrame;
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cur_visible) {
            *x = ds.coord(ui.cur_x);
            *y = ds.coord(ui.cur_y);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }
};

} // namespace puzzles::sixteen_game

PUZZLES_REGISTER_GAME(sixteen, puzzles::sixteen_game::SixteenGame)
