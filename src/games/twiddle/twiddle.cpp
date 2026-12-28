/*
 * twiddle.cpp: Puzzle involving rearranging a grid of squares by
 * rotating subsquares. Adapted and generalised from a
 * door-unlocking puzzle in Metroid Prime 2 (the one in the Main
 * Gyro Chamber).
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
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::twiddle_game {

constexpr int kPreferredTileSize = 48;
constexpr float kAnimPerBlkSizeUnit = 0.13f;
constexpr float kFlashFrame = 0.13f;

enum Colour {
    COL_BACKGROUND,
    COL_TEXT,
    COL_HIGHLIGHT,
    COL_HIGHLIGHT_GENTLE,
    COL_LOWLIGHT,
    COL_LOWLIGHT_GENTLE,
    COL_HIGHCURSOR,
    COL_LOWCURSOR,
    NCOLOURS
};

constexpr unsigned CUR_TOP    = 1;
constexpr unsigned CUR_RIGHT  = 2;
constexpr unsigned CUR_BOTTOM = 4;
constexpr unsigned CUR_LEFT   = 8;

struct Params : Cloneable<Params, GameParams> {
    int w = 3;
    int h = 3;
    int n = 2;
    bool rowsonly = false;
    bool orientable = false;
    int movetarget = 0;

    Params() = default;
    Params(int w_, int h_, int n_, bool rowsonly_ = false,
           bool orientable_ = false, int movetarget_ = 0)
        : w(w_), h(h_), n(n_), rowsonly(rowsonly_),
          orientable(orientable_), movetarget(movetarget_) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int n = 0;
    bool orientable = false;
    Grid2D<int> grid;
    int completed = 0;
    bool used_solve = false;
    int movecount = 0;
    int movetarget = 0;
    int lastx = -1;
    int lasty = -1;
    int lastr = -1;
};

struct UI : GameUI {
    int cur_x = 0;
    int cur_y = 0;
    bool cur_visible = false;
};

struct DrawState : GameDrawState {
    bool started = false;
    int w = 0;
    int h = 0;
    int bgcolour = COL_BACKGROUND;
    Grid2D<int> grid;
    int tilesize = 0;
    int cur_x = 0;
    int cur_y = 0;

    int border() const noexcept { return tilesize / 2; }
    int highlight_w() const noexcept { return tilesize / 20; }
    int coord(int x) const noexcept { return x * tilesize + border(); }
    int from_coord(int x) const noexcept { return (x - border() + tilesize) / tilesize - 1; }
};

namespace {

struct Rotation {
    int cx = 0, cy = 0, cw = 0, ch = 0;
    int ox = 0, oy = 0;
    float c = 1.0f, s = 0.0f;
    int lc = 0, rc = 0, tc = 0, bc = 0;
};

void do_rotate(int *grid, int w, int h, int n, bool orientable,
               int x, int y, int dir) {
    assert(x >= 0 && x + n <= w);
    assert(y >= 0 && y + n <= h);
    dir &= 3;
    if (dir == 0)
        return;

    grid += y * w + x;

    for (int i = 0; i < (n + 1) / 2; ++i) {
        for (int j = 0; j < n / 2; ++j) {
            std::array<int, 4> p = {
                j * w + i,
                i * w + (n - j - 1),
                (n - j - 1) * w + (n - i - 1),
                (n - i - 1) * w + j
            };
            std::array<int, 4> g = {
                grid[p[0]], grid[p[1]], grid[p[2]], grid[p[3]]
            };

            for (int k = 0; k < 4; ++k) {
                int v = g[(k + dir) & 3];
                if (orientable)
                    v ^= ((v + dir) ^ v) & 3;
                grid[p[k]] = v;
            }
        }
    }

    if (orientable && (n & 1)) {
        int v = grid[(n / 2) * (w + 1)];
        v ^= ((v + dir) ^ v) & 3;
        grid[(n / 2) * (w + 1)] = v;
    }
}

bool grid_complete(const int *grid, int wh, bool orientable) noexcept {
    bool ok = true;
    for (int i = 1; i < wh; ++i)
        if (grid[i] < grid[i - 1])
            ok = false;
    if (orientable) {
        for (int i = 0; i < wh; ++i)
            if (grid[i] & 3)
                ok = false;
    }
    return ok;
}

void rotate_pt(int *xy, const Rotation *rot) noexcept {
    if (rot) {
        float xf = static_cast<float>(xy[0] - rot->ox);
        float yf = static_cast<float>(xy[1] - rot->oy);
        float xf2 = rot->c * xf + rot->s * yf;
        float yf2 = -rot->s * xf + rot->c * yf;

        xy[0] = static_cast<int>(xf2 + rot->ox + 0.5f);
        xy[1] = static_cast<int>(yf2 + rot->oy + 0.5f);
    }
}

int highlight_colour(float angle) noexcept {
    static constexpr std::array<int, 32> kColours = {
        COL_LOWLIGHT,
        COL_LOWLIGHT_GENTLE, COL_LOWLIGHT_GENTLE, COL_LOWLIGHT_GENTLE,
        COL_HIGHLIGHT_GENTLE, COL_HIGHLIGHT_GENTLE, COL_HIGHLIGHT_GENTLE,
        COL_HIGHLIGHT, COL_HIGHLIGHT, COL_HIGHLIGHT, COL_HIGHLIGHT,
        COL_HIGHLIGHT, COL_HIGHLIGHT, COL_HIGHLIGHT, COL_HIGHLIGHT,
        COL_HIGHLIGHT, COL_HIGHLIGHT,
        COL_HIGHLIGHT_GENTLE, COL_HIGHLIGHT_GENTLE, COL_HIGHLIGHT_GENTLE,
        COL_LOWLIGHT_GENTLE, COL_LOWLIGHT_GENTLE, COL_LOWLIGHT_GENTLE,
        COL_LOWLIGHT, COL_LOWLIGHT, COL_LOWLIGHT, COL_LOWLIGHT,
        COL_LOWLIGHT, COL_LOWLIGHT, COL_LOWLIGHT, COL_LOWLIGHT,
        COL_LOWLIGHT,
    };

    return kColours[static_cast<int>((angle + 2.0f * static_cast<float>(PI)) /
                                     (static_cast<float>(PI) / 16.0f)) & 31];
}

float anim_length_for(const State &newstate) noexcept {
    return static_cast<float>(kAnimPerBlkSizeUnit * std::sqrt(newstate.n - 1));
}

void draw_tile(Drawing dr, const DrawState &ds, const State &state,
               int x, int y, int tile, int flash_colour,
               const Rotation *rot, unsigned cedges) {
    int ts = ds.tilesize;
    int hw = ds.highlight_w();
    std::array<int, 8> coords{};

    if (rot && (x < rot->cx || y < rot->cy ||
                x >= rot->cx + rot->cw || y >= rot->cy + rot->ch))
        rot = nullptr;

    std::optional<Drawing::ClipGuard> clip_guard;
    if (rot)
        clip_guard.emplace(dr.raw(), rot->cx, rot->cy, rot->cw, rot->ch);

    coords[4] = x + ts / 2;
    coords[5] = y + ts / 2;
    rotate_pt(coords.data() + 4, rot);

    // Right side
    coords[0] = x + ts - 1;
    coords[1] = y + ts - 1;
    rotate_pt(coords.data() + 0, rot);
    coords[2] = x + ts - 1;
    coords[3] = y;
    rotate_pt(coords.data() + 2, rot);
    dr.polygon(std::span<const int>(coords.data(), 6),
               rot ? rot->rc : COL_LOWLIGHT,
               rot ? rot->rc : (cedges & CUR_RIGHT) ? COL_LOWCURSOR : COL_LOWLIGHT);

    // Bottom side
    coords[2] = x;
    coords[3] = y + ts - 1;
    rotate_pt(coords.data() + 2, rot);
    dr.polygon(std::span<const int>(coords.data(), 6),
               rot ? rot->bc : COL_LOWLIGHT,
               rot ? rot->bc : (cedges & CUR_BOTTOM) ? COL_LOWCURSOR : COL_LOWLIGHT);

    // Left side
    coords[0] = x;
    coords[1] = y;
    rotate_pt(coords.data() + 0, rot);
    dr.polygon(std::span<const int>(coords.data(), 6),
               rot ? rot->lc : COL_HIGHLIGHT,
               rot ? rot->lc : (cedges & CUR_LEFT) ? COL_HIGHCURSOR : COL_HIGHLIGHT);

    // Top side
    coords[2] = x + ts - 1;
    coords[3] = y;
    rotate_pt(coords.data() + 2, rot);
    dr.polygon(std::span<const int>(coords.data(), 6),
               rot ? rot->tc : COL_HIGHLIGHT,
               rot ? rot->tc : (cedges & CUR_TOP) ? COL_HIGHCURSOR : COL_HIGHLIGHT);

    // Main centre area
    if (rot) {
        coords[0] = x + hw;
        coords[1] = y + hw;
        rotate_pt(coords.data() + 0, rot);
        coords[2] = x + hw;
        coords[3] = y + ts - 1 - hw;
        rotate_pt(coords.data() + 2, rot);
        coords[4] = x + ts - 1 - hw;
        coords[5] = y + ts - 1 - hw;
        rotate_pt(coords.data() + 4, rot);
        coords[6] = x + ts - 1 - hw;
        coords[7] = y + hw;
        rotate_pt(coords.data() + 6, rot);
        dr.polygon(coords, flash_colour, flash_colour);
    } else {
        dr.rect(x + hw, y + hw, ts - 2 * hw, ts - 2 * hw, flash_colour);
    }

    // Orientation triangle
    if (state.orientable) {
        int xdx = 0, xdy = 0, ydx = 0, ydy = 0;
        switch (tile & 3) {
            case 0: xdx = 1;  xdy = 0;  ydx = 0;  ydy = 1;  break;
            case 1: xdx = 0;  xdy = -1; ydx = 1;  ydy = 0;  break;
            case 2: xdx = -1; xdy = 0;  ydx = 0;  ydy = -1; break;
            default: xdx = 0; xdy = 1;  ydx = -1; ydy = 0;  break;
        }

        int cx = x + ts / 2;
        int cy = y + ts / 2;
        int displ = ts / 2 - hw - 2;
        int displ2 = ts / 3 - hw;

        coords[0] = cx - displ * xdx + displ2 * ydx;
        coords[1] = cy - displ * xdy + displ2 * ydy;
        rotate_pt(coords.data() + 0, rot);
        coords[2] = cx + displ * xdx + displ2 * ydx;
        coords[3] = cy + displ * xdy + displ2 * ydy;
        rotate_pt(coords.data() + 2, rot);
        coords[4] = cx - displ * ydx;
        coords[5] = cy - displ * ydy;
        rotate_pt(coords.data() + 4, rot);
        dr.polygon(std::span<const int>(coords.data(), 6),
                   COL_LOWLIGHT_GENTLE, COL_LOWLIGHT_GENTLE);
    }

    coords[0] = x + ts / 2;
    coords[1] = y + ts / 2;
    rotate_pt(coords.data() + 0, rot);
    dr.text(coords[0], coords[1], FONT_VARIABLE, ts / 3,
            ALIGN_VCENTRE | ALIGN_HCENTRE, COL_TEXT, std::to_string(tile / 4));

    clip_guard.reset();
    dr.update(x, y, ts, ts);
}

MoveResult map_cursor_result(const char *res) noexcept {
    if (res == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (res == MOVE_NO_EFFECT) return MoveResult::no_effect();
    if (res == MOVE_UNUSED)    return MoveResult::unused();
    return MoveResult::none();
}

} // namespace

class TwiddleGame final : public Game {
public:
    const char *name() const override { return "Twiddle"; }
    const char *winhelp_topic() const override { return "games.twiddle"; }
    const char *htmlhelp_topic() const override { return "twiddle"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool wants_statusbar() const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(3, 3, 2, false, false, 0);
    }

    std::vector<Preset> presets() const override {
        struct PresetDef {
            const char *title;
            int w, h, n;
            bool rowsonly;
            bool orientable;
        };
        static constexpr std::array<PresetDef, 8> kPresets = {{
            {"3x3 rows only", 3, 3, 2, true, false},
            {"3x3 normal", 3, 3, 2, false, false},
            {"3x3 orientable", 3, 3, 2, false, true},
            {"4x4 normal", 4, 4, 2, false, false},
            {"4x4 orientable", 4, 4, 2, false, true},
            {"4x4, rotating 3x3 blocks", 4, 4, 3, false, false},
            {"5x5, rotating 3x3 blocks", 5, 5, 3, false, false},
            {"6x6, rotating 4x4 blocks", 6, 6, 4, false, false},
        }};
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &pr : kPresets) {
            out.push_back({pr.title,
                           std::make_unique<Params>(pr.w, pr.h, pr.n, pr.rowsonly, pr.orientable, 0)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string str(sv);
        const char *s = str.c_str();
        ret.w = ret.h = std::atoi(s);
        ret.n = 2;
        ret.rowsonly = false;
        ret.orientable = false;
        ret.movetarget = 0;

        while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        if (*s == 'x') {
            ++s;
            ret.h = std::atoi(s);
            while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        }
        if (*s == 'n') {
            ++s;
            ret.n = std::atoi(s);
            while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        }
        while (*s) {
            if (*s == 'r') {
                ret.rowsonly = true;
                ++s;
            } else if (*s == 'o') {
                ret.orientable = true;
                ++s;
            } else if (*s == 'm') {
                ++s;
                ret.movetarget = std::atoi(s);
                while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
            } else {
                ++s;
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.w) + "x" + std::to_string(p.h) +
                          "n" + std::to_string(p.n);
        if (p.rowsonly) ret.push_back('r');
        if (p.orientable) ret.push_back('o');
        if (p.movetarget) ret += "m" + std::to_string(p.movetarget);
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::integer("Rotating block size", p.n),
            ConfigField::boolean("One number per row", p.rowsonly),
            ConfigField::boolean("Orientation matters", p.orientable),
            ConfigField::integer("Number of shuffling moves", p.movetarget),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            std::atoi(cfg[2].sval.c_str()),
            cfg[3].bval,
            cfg[4].bval,
            std::atoi(cfg[5].sval.c_str()));
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.n < 2)
            return "Rotating block size must be at least two";
        if (p.w < p.n)
            return "Width must be at least the rotating block size";
        if (p.h < p.n)
            return "Height must be at least the rotating block size";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";
        if (p.movetarget < 0)
            return "Number of shuffling moves may not be negative";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h, n = p.n, wh = w * h;

        std::vector<int> grid(static_cast<std::size_t>(wh));
        for (int i = 0; i < wh; ++i)
            grid[static_cast<std::size_t>(i)] = ((p.rowsonly ? i / w : i) + 1) * 4;

        int total_moves = p.movetarget;
        if (!total_moves)
            total_moves = w * h * n * n * 2 + static_cast<int>(rs.upto(2));

        int rw = w - n + 1;
        int rh = h - n + 1;

        do {
            std::vector<int> prevmoves(static_cast<std::size_t>(rw * rh), 0);

            for (int i = 0; i < total_moves; ++i) {
                int x = 0, y = 0, r = 0, oldtotal = 0, newtotal = 0;
                do {
                    x = static_cast<int>(rs.upto(static_cast<unsigned long>(rw)));
                    y = static_cast<int>(rs.upto(static_cast<unsigned long>(rh)));
                    r = 2 * static_cast<int>(rs.upto(2)) - 1;

                    oldtotal = prevmoves[static_cast<std::size_t>(y * rw + x)];
                    newtotal = oldtotal + r;
                } while ((w != n || h != n) &&
                         (std::abs(newtotal) < std::abs(oldtotal) || std::abs(newtotal) > 2));

                do_rotate(grid.data(), w, h, n, p.orientable, x, y, r);

                prevmoves[static_cast<std::size_t>(y * rw + x)] += r;
                for (int dy = -n + 1; dy <= n - 1; ++dy) {
                    if (y + dy < 0 || y + dy >= rh) continue;
                    for (int dx = -n + 1; dx <= n - 1; ++dx) {
                        if (x + dx < 0 || x + dx >= rw) continue;
                        if (dx == 0 && dy == 0) continue;
                        prevmoves[static_cast<std::size_t>((y + dy) * rw + (x + dx))] = 0;
                    }
                }
            }
        } while (grid_complete(grid.data(), wh, p.orientable));

        std::string ret;
        for (int i = 0; i < wh; ++i) {
            ret += std::to_string(grid[static_cast<std::size_t>(i)] / 4);
            if (p.orientable)
                ret.push_back("uldr"[grid[static_cast<std::size_t>(i)] & 3]);
            else if (i + 1 < wh)
                ret.push_back(',');
        }
        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int wh = p.w * p.h;
        std::size_t pos = 0;

        for (int i = 0; i < wh; ++i) {
            if (pos >= desc.size() || desc[pos] < '0' || desc[pos] > '9')
                return "Not enough numbers in string";
            while (pos < desc.size() && desc[pos] >= '0' && desc[pos] <= '9')
                ++pos;

            if (!p.orientable && i < wh - 1) {
                if (pos >= desc.size() || desc[pos] != ',')
                    return "Expected comma after number";
            } else if (p.orientable && i < wh) {
                if (pos >= desc.size() ||
                    (desc[pos] != 'l' && desc[pos] != 'r' &&
                     desc[pos] != 'u' && desc[pos] != 'd'))
                    return "Expected orientation letter after number";
            } else if (i == wh - 1 && pos < desc.size()) {
                return "Excess junk at end of string";
            }

            if (pos < desc.size()) ++pos;
        }
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h, n = p.n, wh = w * h;

        auto st = std::make_unique<State>();
        st->w = w;
        st->h = h;
        st->n = n;
        st->orientable = p.orientable;
        st->movetarget = p.movetarget;
        st->grid.resize(w, h, 0);

        std::string dstr(desc);
        const char *q = dstr.c_str();
        for (int i = 0; i < wh; ++i) {
            st->grid[i] = 4 * std::atoi(q);
            while (*q >= '0' && *q <= '9') ++q;
            if (*q) {
                if (p.orientable) {
                    switch (*q) {
                        case 'l': st->grid[i] |= 1; break;
                        case 'd': st->grid[i] |= 2; break;
                        case 'r': st->grid[i] |= 3; break;
                        default: break;
                    }
                }
                ++q;
            }
        }
        return st;
    }

    std::optional<std::string> solve(const GameState &, const GameState &,
                                     const char *, const char **) const override {
        return std::string("S");
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int wh = st.w * st.h;
        int col = 0;
        for (int i = 0; i < wh; ++i) {
            int len = static_cast<int>(std::to_string(st.grid[i] / 4).size());
            if (col < len) col = len;
        }

        std::string ret;
        ret.reserve(static_cast<std::size_t>(st.h * st.w * (col + (st.orientable ? 1 : 0) + 1)));

        for (int y = 0; y < st.h; ++y) {
            for (int x = 0; x < st.w; ++x) {
                int v = st.grid(x, y);
                std::string cell = std::to_string(v / 4);
                if (static_cast<int>(cell.size()) < col)
                    ret.append(static_cast<std::size_t>(col - static_cast<int>(cell.size())), ' ');
                ret += cell;
                if (st.orientable)
                    ret.push_back("^<v>"[v & 3]);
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

    const char *current_key_label(const GameUI &gui, const GameState &, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        if (!ui.cur_visible) return "";
        switch (button) {
            case CURSOR_SELECT:  return "Turn left";
            case CURSOR_SELECT2: return "Turn right";
            default:             return "";
        }
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int w = st.w, h = st.h, n = st.n;

        button = button & (~MOD_MASK | MOD_NUM_KEYPAD);

        if (IS_CURSOR_MOVE(button)) {
            return map_cursor_result(
                move_cursor(button, &ui.cur_x, &ui.cur_y,
                            w - n + 1, h - n + 1, false, &ui.cur_visible));
        }

        int dir = 0;
        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            x -= (n - 1) * ds.tilesize / 2;
            y -= (n - 1) * ds.tilesize / 2;
            x = ds.from_coord(x);
            y = ds.from_coord(y);
            dir = (button == LEFT_BUTTON ? 1 : -1);
            if (x < 0 || x > w - n || y < 0 || y > h - n)
                return MoveResult::none();
            ui.cur_visible = false;
        } else if (IS_CURSOR_SELECT(button)) {
            if (ui.cur_visible) {
                x = ui.cur_x;
                y = ui.cur_y;
                dir = (button == CURSOR_SELECT2) ? -1 : +1;
            } else {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
        } else if (button == 'a' || button == 'A' || button == MOD_NUM_KEYPAD + '7') {
            x = y = 0;
            dir = (button == 'A' ? -1 : +1);
        } else if (button == 'b' || button == 'B' || button == MOD_NUM_KEYPAD + '9') {
            x = w - n;
            y = 0;
            dir = (button == 'B' ? -1 : +1);
        } else if (button == 'c' || button == 'C' || button == MOD_NUM_KEYPAD + '1') {
            x = 0;
            y = h - n;
            dir = (button == 'C' ? -1 : +1);
        } else if (button == 'd' || button == 'D' || button == MOD_NUM_KEYPAD + '3') {
            x = w - n;
            y = h - n;
            dir = (button == 'D' ? -1 : +1);
        } else if (button == MOD_NUM_KEYPAD + '8' && (w - n) % 2 == 0) {
            x = (w - n) / 2;
            y = 0;
            dir = +1;
        } else if (button == MOD_NUM_KEYPAD + '2' && (w - n) % 2 == 0) {
            x = (w - n) / 2;
            y = h - n;
            dir = +1;
        } else if (button == MOD_NUM_KEYPAD + '4' && (h - n) % 2 == 0) {
            x = 0;
            y = (h - n) / 2;
            dir = +1;
        } else if (button == MOD_NUM_KEYPAD + '6' && (h - n) % 2 == 0) {
            x = w - n;
            y = (h - n) / 2;
            dir = +1;
        } else if (button == MOD_NUM_KEYPAD + '5' && (w - n) % 2 == 0 && (h - n) % 2 == 0) {
            x = (w - n) / 2;
            y = (h - n) / 2;
            dir = +1;
        } else {
            return MoveResult::none();
        }

        return MoveResult::move("M" + std::to_string(x) + "," +
                                std::to_string(y) + "," + std::to_string(dir));
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        int w = from.w, h = from.h, n = from.n, wh = w * h;

        if (move == "S") {
            auto ret = std::make_unique<State>(from);
            std::sort(ret->grid.begin(), ret->grid.end());
            for (int &v : ret->grid)
                v &= ~3;
            ret->used_solve = true;
            ret->completed = ret->movecount = 1;
            return ret;
        }

        std::string mstr(move);
        int x = 0, y = 0, dir = 0;
        if (mstr.empty() || mstr[0] != 'M' ||
            std::sscanf(mstr.c_str() + 1, "%d,%d,%d", &x, &y, &dir) != 3 ||
            x < 0 || y < 0 || x > w - n || y > h - n)
            return nullptr;

        auto ret = std::make_unique<State>(from);
        ret->movecount++;
        do_rotate(ret->grid.data(), w, h, n, ret->orientable, x, y, dir);
        ret->lastx = x;
        ret->lasty = y;
        ret->lastr = dir;

        if (!ret->completed && grid_complete(ret->grid.data(), wh, ret->orientable))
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

        const RGB bg = ret[COL_BACKGROUND];
        ret[COL_HIGHCURSOR] = {bg.r * 1.0f, bg.g * 0.5f, bg.b * 0.5f};
        ret[COL_HIGHLIGHT_GENTLE] = {bg.r * 1.1f, bg.g * 1.1f, bg.b * 1.1f};
        ret[COL_LOWLIGHT_GENTLE]  = {bg.r * 0.9f, bg.g * 0.9f, bg.b * 0.9f};
        ret[COL_TEXT]             = {0.0f, 0.0f, 0.0f};
        ret[COL_LOWCURSOR] = {
            ret[COL_HIGHCURSOR].r * 0.6f,
            ret[COL_HIGHCURSOR].g * 0.6f,
            ret[COL_HIGHCURSOR].b * 0.6f
        };
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = st.w;
        ds->h = st.h;
        ds->grid.resize(st.w, st.h, -1);
        ds->cur_x = ds->cur_y = -st.n;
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
        int n = st.n;

        int cx = ui.cur_visible ? ui.cur_x : -n;
        int cy = ui.cur_visible ? ui.cur_y : -n;
        bool cmoved = (cx != ds.cur_x || cy != ds.cur_y);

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

        int lastx = -1, lasty = -1, lastr = -1;
        Rotation srot{};
        const Rotation *rot = nullptr;

        if (oldst) {
            float anim_max = anim_length_for(st);
            if (dir > 0) {
                lastx = st.lastx;
                lasty = st.lasty;
                lastr = st.lastr;
            } else {
                lastx = oldst->lastx;
                lasty = oldst->lasty;
                lastr = -oldst->lastr;
            }

            rot = &srot;
            srot.cx = ds.coord(lastx);
            srot.cy = ds.coord(lasty);
            srot.cw = srot.ch = ds.tilesize * n;
            srot.ox = srot.cx + srot.cw / 2;
            srot.oy = srot.cy + srot.ch / 2;
            float angle = (-static_cast<float>(PI) / 2.0f * lastr) * (1.0f - animtime / anim_max);
            srot.c = std::cos(angle);
            srot.s = std::sin(angle);

            srot.lc = highlight_colour(static_cast<float>(PI) + angle);
            srot.rc = highlight_colour(angle);
            srot.tc = highlight_colour(static_cast<float>(PI / 2.0) + angle);
            srot.bc = highlight_colour(static_cast<float>(-PI / 2.0) + angle);

            dr.rect(srot.cx, srot.cy, srot.cw, srot.ch, bgcolour);
        }

        for (int i = 0; i < st.w * st.h; ++i) {
            int tx = i % st.w, ty = i / st.w;
            int t = (oldst && lastx >= 0 && lasty >= 0 &&
                     tx >= lastx && tx < lastx + n &&
                     ty >= lasty && ty < lasty + n)
                        ? -1 : st.grid[i];

            bool cc = false;
            if (cmoved) {
                if (tx == cx || tx == cx + n - 1 || ty == cy || ty == cy + n - 1)
                    cc = true;
                if (tx == ds.cur_x || tx == ds.cur_x + n - 1 ||
                    ty == ds.cur_y || ty == ds.cur_y + n - 1)
                    cc = true;
            }

            if (ds.bgcolour != bgcolour || ds.grid[i] != t ||
                ds.grid[i] == -1 || t == -1 || cc) {
                unsigned cedges = 0;
                if (tx == cx         && ty >= cy && ty <= cy + n - 1) cedges |= CUR_LEFT;
                if (ty == cy         && tx >= cx && tx <= cx + n - 1) cedges |= CUR_TOP;
                if (tx == cx + n - 1 && ty >= cy && ty <= cy + n - 1) cedges |= CUR_RIGHT;
                if (ty == cy + n - 1 && tx >= cx && tx <= cx + n - 1) cedges |= CUR_BOTTOM;

                draw_tile(dr, ds, st, ds.coord(tx), ds.coord(ty),
                          st.grid[i], bgcolour, rot, cedges);
                ds.grid[i] = t;
            }
        }

        ds.bgcolour = bgcolour;
        ds.cur_x = cx;
        ds.cur_y = cy;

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

    float anim_length(const GameState &, const GameState &new_gs,
                      int, GameUI *) const override {
        return anim_length_for(static_cast<const State &>(new_gs));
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
                             const GameState &gs, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        const auto &st = static_cast<const State &>(gs);
        if (ui.cur_visible) {
            *x = ds.coord(ui.cur_x);
            *y = ds.coord(ui.cur_y);
            *w = *h = st.n * ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }
};

} // namespace puzzles::twiddle_game

PUZZLES_REGISTER_GAME(twiddle, puzzles::twiddle_game::TwiddleGame)
