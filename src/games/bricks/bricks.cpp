/*
 * bricks.cpp: Implementation for Tawamurenga puzzles.
 * (C) 2021 Lennard Sprong
 * Created for Simon Tatham's Portable Puzzle Collection
 * See LICENCE for licence details
 *
 * Objective of the game: Shade several cells in the hexagonal grid
 * while following these rules:
 * 1. Each shaded cell must have at least one shaded cell below it
 *    (unless it's on the bottom row).
 * 2. There can not be 3 or more shaded cells in a horizontal row.
 * 3. A number indicates the amount of shaded cells around it.
 * 4. Cells with numbers cannot be shaded.
 *
 * This genre was invented by Nikoli.
 */

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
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

#ifdef STANDALONE_SOLVER
#include <ctime>
#endif

namespace puzzles::bricks_game {

enum Colour {
    COL_MIDLIGHT,
    COL_LOWLIGHT,
    COL_HIGHLIGHT,
    COL_BORDER,
    COL_SHADE,
    COL_ERROR,
    COL_CURSOR,
    NCOLOURS
};

using Cell = unsigned int;

constexpr Cell NUM_MASK      = 0x007u;
constexpr Cell F_BOUND       = 0x008u;

constexpr Cell F_SHADE       = 0x010u;
constexpr Cell F_UNSHADE     = 0x020u;
constexpr Cell F_EMPTY       = 0x030u;
constexpr Cell COL_MASK      = 0x030u;

constexpr Cell FE_ERROR      = 0x040u;
constexpr Cell FE_TOPLEFT    = 0x080u;
constexpr Cell FE_TOPRIGHT   = 0x100u;
constexpr Cell FE_LINE_LEFT  = 0x200u;
constexpr Cell FE_LINE_RIGHT = 0x400u;
constexpr Cell ERROR_MASK    = 0x7C0u;

constexpr Cell FE_CURSOR     = 0x800u;

enum Difficulty {
    DIFF_EASY,
    DIFF_NORMAL,
    DIFF_TRICKY,
    DIFFCOUNT
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {"Easy", "Normal", "Tricky"};
constexpr std::array<char, DIFFCOUNT> kDiffChars = {'e', 'n', 't'};
constexpr const char *kDiffConfig = ":Easy:Normal:Tricky";

constexpr int kPreferredTileSize = 48;
constexpr int kPrintSquareSize = 900;
constexpr double kMinimumShaded = 0.4;
constexpr float kFlashFrame = 0.12f;
constexpr float kFlashTime = kFlashFrame * 5.0f;

enum ValidateStatus {
    STATUS_COMPLETE,
    STATUS_UNFINISHED,
    STATUS_INVALID
};

struct Params : Cloneable<Params, GameParams> {
#ifndef PORTRAIT_SCREEN
    int w = 7;
    int h = 6;
#else
    int h = 7;
    int w = 6;
#endif
    int diff = DIFF_EASY;

    Params() = default;
#ifndef PORTRAIT_SCREEN
    Params(int w_, int h_, int diff_) : w(w_), h(h_), diff(diff_) {}
#else
    Params(int h_, int w_, int diff_) : h(h_), w(w_), diff(diff_) {}
#endif
};

struct PresetSpec {
    int a;
    int b;
    int diff;
};

constexpr std::array<PresetSpec, 6> kPresets = {{
    {7,  6, DIFF_EASY},
    {7,  6, DIFF_NORMAL},
    {7,  6, DIFF_TRICKY},
    {10, 8, DIFF_EASY},
    {10, 8, DIFF_NORMAL},
    {10, 8, DIFF_TRICKY},
}};

constexpr std::size_t kDefaultPreset = 0;

struct State : Cloneable<State, GameState> {
    int pw = 0;
    int h = 0;
    int w = 0;

    Grid2D<Cell> grid;

    bool completed = false;
    bool cheated = false;
};

struct UI : GameUI {
    bool cshow = false;
    int cx = 0;
    int cy = 0;

    Cell dragtype = 0;
    std::vector<int> drag;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    int w = 0;
    int h = 0;
    double thickness = 0.0;
    int offsetx = 0;
    int offsety = 0;

    Grid2D<Cell> oldgrid;
    Grid2D<Cell> grid;
    int prevdrags = 0;
};

namespace {

struct Step {
    int dx, dy;
};

constexpr std::array<Step, 6> kSteps = {{
    {0, -1}, {1, -1},
    {-1, 0}, {1, 0},
    {-1, 1}, {0, 1},
}};

void bricks_grid_size(const Params &params, int &w, int &h) noexcept {
    w = params.w;
    h = params.h;
    w += ((h + 1) / 2) - 1;
}

void bricks_apply_bounds(Grid2D<Cell> &grid) {
    int w = grid.width(), h = grid.height();
    grid.fill(F_EMPTY);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < y / 2; ++x)
            grid(w - x - 1, y) = F_BOUND;
        int extra = ((h | y) & 1) ? 0 : 1;
        for (int x = 0; x + extra < (h - y) / 2; ++x)
            grid(x, y) = F_BOUND;
    }
}

void game_set_offsets(int h, int tilesize, int &offsetx, int &offsety) noexcept {
    offsetx = tilesize / 2;
    offsety = tilesize / 2;
    offsetx -= ((h / 2) - 1) * tilesize;
    if (h & 1)
        offsetx -= tilesize;
}

ValidateStatus bricks_validate_threes(Grid2D<Cell> &grid) {
    int w = grid.width(), h = grid.height();
    ValidateStatus ret = STATUS_COMPLETE;

    for (int y = 0; y < h; ++y) {
        for (int x = 1; x < w - 1; ++x) {
            int i1 = y * w + x - 1;
            int i2 = y * w + x;
            int i3 = y * w + x + 1;

            if ((grid[i1] & COL_MASK) == F_SHADE &&
                (grid[i2] & COL_MASK) == F_SHADE &&
                (grid[i3] & COL_MASK) == F_SHADE) {
                ret = STATUS_INVALID;
                grid[i1] |= FE_LINE_LEFT;
                grid[i2] |= FE_LINE_LEFT | FE_LINE_RIGHT;
                grid[i3] |= FE_LINE_RIGHT;
            }
        }
    }
    return ret;
}

ValidateStatus bricks_validate_gravity(Grid2D<Cell> &grid) {
    int w = grid.width(), h = grid.height();
    ValidateStatus ret = STATUS_COMPLETE;

    for (int y = 0; y < h - 1; ++y) {
        for (int x = 0; x < w; ++x) {
            int i1 = y * w + x;
            if ((grid[i1] & COL_MASK) != F_SHADE)
                continue;

            int i2 = (y + 1) * w + x - 1;
            int i3 = (y + 1) * w + x;

            Cell n2 = (x == 0) ? F_BOUND : grid[i2];
            if (!(n2 & F_BOUND))
                n2 &= COL_MASK;
            Cell n3 = grid[i3];
            if (!(n3 & F_BOUND))
                n3 &= COL_MASK;

            if (n2 != F_SHADE && n3 != F_SHADE)
                ret = std::max(STATUS_UNFINISHED, ret);

            bool w2 = !n2 || n2 == F_UNSHADE || n2 == F_BOUND;
            bool w3 = !n3 || n3 == F_UNSHADE || n3 == F_BOUND;

            if (w2 && w3) {
                ret = STATUS_INVALID;
                grid[i1] |= FE_ERROR;
                if (n2 != F_BOUND)
                    grid[i2] |= FE_TOPRIGHT;
                if (n3 != F_BOUND)
                    grid[i3] |= FE_TOPLEFT;
            }
        }
    }
    return ret;
}

ValidateStatus bricks_validate_counts(Grid2D<Cell> &grid) {
    int w = grid.width(), h = grid.height();
    ValidateStatus ret = STATUS_COMPLETE;

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            Cell n = grid(x, y);
            if ((n & COL_MASK) || (n & F_BOUND))
                continue;
            n &= NUM_MASK;
            if (n == 7)
                continue;

            int shade = 0, unshade = 0;
            for (const auto &step : kSteps) {
                int x2 = x + step.dx;
                int y2 = y + step.dy;

                if (!grid.in_bounds(x2, y2)) {
                    ++unshade;
                } else {
                    Cell n2 = grid(x2, y2);
                    if (n2 & COL_MASK) {
                        n2 &= COL_MASK;
                        if (n2 == F_SHADE)
                            ++shade;
                        else if (n2 == F_UNSHADE)
                            ++unshade;
                    } else {
                        ++unshade;
                    }
                }
            }

            if (shade < static_cast<int>(n))
                ret = std::max(ret, STATUS_UNFINISHED);

            if (shade > static_cast<int>(n) || 6 - unshade < static_cast<int>(n)) {
                ret = STATUS_INVALID;
                grid(x, y) |= FE_ERROR;
            }
        }
    }
    return ret;
}

ValidateStatus bricks_validate(Grid2D<Cell> &grid, bool strict) {
    for (Cell &c : grid)
        c &= ~ERROR_MASK;

    ValidateStatus ret = STATUS_COMPLETE;
    ret = std::max(bricks_validate_threes(grid), ret);
    ret = std::max(bricks_validate_gravity(grid), ret);
    ret = std::max(bricks_validate_counts(grid), ret);

    if (strict) {
        for (Cell c : grid) {
            if ((c & COL_MASK) == F_EMPTY)
                return STATUS_UNFINISHED;
        }
    }
    return ret;
}

/* ****** *
 * Solver *
 * ****** */

int bricks_solver_try(State &state) {
    int s = state.w * state.h;
    int ret = 0;

    for (int i = 0; i < s; ++i) {
        if ((state.grid[i] & COL_MASK) != F_EMPTY)
            continue;

        for (int d = 0; d <= 1; ++d) {
            state.grid[i] = d ? F_SHADE : F_UNSHADE;
            if (bricks_validate(state.grid, false) == STATUS_INVALID) {
                state.grid[i] = d ? F_UNSHADE : F_SHADE;
                ++ret;
                break;
            } else {
                state.grid[i] = F_EMPTY;
            }
        }
    }
    return ret;
}

ValidateStatus bricks_solve_game(State &state, int maxdiff,
                                 std::vector<Cell> *temp,
                                 bool clear, bool strict);

int bricks_solver_recurse(State &state, int maxdiff, std::vector<Cell> &temp) {
    int s = state.w * state.h;
    int ret = 0;

    for (int i = 0; i < s; ++i) {
        if ((state.grid[i] & COL_MASK) != F_EMPTY)
            continue;

        for (int d = 0; d <= 1; ++d) {
            std::copy_n(state.grid.data(), s, temp.data());
            state.grid[i] = d ? F_SHADE : F_UNSHADE;
            ValidateStatus tempresult = bricks_solve_game(state, maxdiff - 1, nullptr, false, false);
            std::copy_n(temp.data(), s, state.grid.data());
            if (tempresult == STATUS_INVALID) {
                state.grid[i] = d ? F_UNSHADE : F_SHADE;
                ++ret;
                break;
            }
        }
    }
    return ret;
}

ValidateStatus bricks_solve_game(State &state, int maxdiff,
                                 std::vector<Cell> *temp,
                                 bool clear, bool strict) {
    int s = state.w * state.h;
    std::vector<Cell> local_temp;
    if (!temp && maxdiff >= DIFF_NORMAL) {
        local_temp.resize(static_cast<std::size_t>(s));
        temp = &local_temp;
    }

    if (clear) {
        for (int i = 0; i < s; ++i) {
            if (state.grid[i] & COL_MASK)
                state.grid[i] = F_EMPTY;
        }
    }

    ValidateStatus ret = STATUS_UNFINISHED;
    while ((ret = bricks_validate(state.grid, strict)) == STATUS_UNFINISHED) {
        if (bricks_solver_try(state))
            continue;

        if (maxdiff < DIFF_NORMAL)
            break;

        if (bricks_solver_recurse(state, maxdiff, *temp))
            continue;

        break;
    }

    return ret;
}

/* **************** *
 * Puzzle Generator *
 * **************** */

void bricks_fill_grid(State &state, Random rs) {
    int w = state.w, h = state.h;

    for (int y = h - 1; y >= 0; --y) {
        int run = 0;
        for (int x = 0; x < w; ++x) {
            int i1 = y * w + x;
            if (state.grid[i1] & F_BOUND)
                continue;

            int i2 = (y + 1) * w + x - 1;
            int i3 = (y + 1) * w + x;

            Cell n2 = (x == 0 || y == h - 1) ? F_BOUND : state.grid[i2];
            if (!(n2 & F_BOUND))
                n2 &= COL_MASK;
            Cell n3 = (y == h - 1) ? F_BOUND : state.grid[i3];
            if (!(n3 & F_BOUND))
                n3 &= COL_MASK;

            if (run == 2 || (y != h - 1 && n2 != F_SHADE && n3 != F_SHADE) || rs.upto(3) == 0) {
                state.grid[i1] = F_UNSHADE;
                run = 0;
            } else {
                state.grid[i1] = F_SHADE;
                ++run;
            }
        }
    }
}

int bricks_build_numbers(State &state) {
    int total = 0;
    int w = state.w, h = state.h;

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            Cell n = state.grid(x, y);
            if (n == F_SHADE)
                ++total;
            if (n == F_SHADE || (n & F_BOUND))
                continue;

            unsigned int shade = 0;
            for (const auto &step : kSteps) {
                int x2 = x + step.dx;
                int y2 = y + step.dy;
                if (!state.grid.in_bounds(x2, y2))
                    continue;
                if ((state.grid(x2, y2) & COL_MASK) == F_SHADE)
                    ++shade;
            }
            state.grid(x, y) = shade;
        }
    }
    return total;
}

void bricks_remove_numbers(State &state, int maxdiff, std::vector<Cell> &tempgrid, Random rs) {
    int s = state.w * state.h;
    std::vector<int> spaces(static_cast<std::size_t>(s));
    for (int j = 0; j < s; ++j)
        spaces[static_cast<std::size_t>(j)] = j;

    rs.shuffle(std::span<int>(spaces));
    for (int j = 0; j < s; ++j) {
        int i1 = spaces[static_cast<std::size_t>(j)];
        Cell temp = state.grid[i1];
        if (temp & F_BOUND)
            continue;
        state.grid[i1] = F_EMPTY;

        if (bricks_solve_game(state, maxdiff, &tempgrid, true, true) != STATUS_COMPLETE)
            state.grid[i1] = temp;
    }
}

/* **************** *
 * Drawing helpers  *
 * **************** */

void bricks_draw_err_rectangle(Drawing dr, int x, int y, int w, int h, int tilesize) {
    int thick = tilesize / 10;
    int margin = tilesize / 20;

    dr.rect(x + margin, y + margin, w - 2 * margin, thick, COL_ERROR);
    dr.rect(x + margin, y + margin, thick, h - 2 * margin, COL_ERROR);
    dr.rect(x + margin, y + h - margin - thick, w - 2 * margin, thick, COL_ERROR);
    dr.rect(x + w - margin - thick, y + margin, thick, h - 2 * margin, COL_ERROR);
}

/* Copied from tents.c */
void bricks_draw_err_gravity(Drawing dr, int tilesize, int x, int y) {
    std::array<int, 8> coords = {
        x - tilesize * 2 / 5, y,
        x, y - tilesize * 2 / 5,
        x + tilesize * 2 / 5, y,
        x, y + tilesize * 2 / 5
    };
    dr.polygon(coords, COL_ERROR, COL_BORDER);

    int xext = tilesize / 16;
    int yext = tilesize * 2 / 5 - (xext * 2 + 2);
    dr.rect(x - xext, y - yext, xext * 2 + 1, yext * 2 + 1 - (xext * 3), COL_HIGHLIGHT);
    dr.rect(x - xext, y + yext - xext * 2 + 1, xext * 2 + 1, xext * 2, COL_HIGHLIGHT);
}

} // namespace

class BricksGame final : public Game {
public:
    const char *name() const override { return "Bricks"; }
    const char *winhelp_topic() const override { return "games.bricks"; }
    const char *htmlhelp_topic() const override { return "bricks"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    bool has_preset_menu() const override { return true; }
    bool has_encode_ui() const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        const auto &p = kPresets[kDefaultPreset];
        return std::make_unique<Params>(p.a, p.b, p.diff);
    }

    struct ::preset_menu *preset_menu() const override {
        struct ::preset_menu *menu = preset_menu_new();
        for (const auto &spec : kPresets) {
            auto p = std::make_unique<Params>(spec.a, spec.b, spec.diff);
            std::string title = std::to_string(p->w) + "x" + std::to_string(p->h) +
                                " " + kDiffNames[static_cast<std::size_t>(p->diff)];
            preset_menu_add_preset(
                menu,
                detail::dup_std_string(title),
                reinterpret_cast<game_params *>(static_cast<GameParams *>(p.release())));
        }
        return menu;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();
        params.w = params.h = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            params.h = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        }
        if (*p == 'd') {
            ++p;
            params.diff = DIFFCOUNT + 1; /* ...which is invalid */
            if (*p) {
                for (int i = 0; i < DIFFCOUNT; ++i) {
                    if (*p == kDiffChars[static_cast<std::size_t>(i)])
                        params.diff = i;
                }
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string out = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (full) {
            out.push_back('d');
            out.push_back(kDiffChars[static_cast<std::size_t>(p.diff)]);
        }
        return out;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        auto ret = std::make_unique<Params>();
        ret->w = std::atoi(cfg[0].sval.c_str());
        ret->h = std::atoi(cfg[1].sval.c_str());
        ret->diff = cfg[2].selected;
        return ret;
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 2) return "Width must be at least 2";
        if (p.h < 2) return "Height must be at least 2";
        if (p.diff >= DIFFCOUNT) return "Unknown difficulty rating";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = 0, h = 0;
        bricks_grid_size(params, w, h);
        int spaces = params.w * params.h;

        State state;
        state.w = w;
        state.h = h;
        state.pw = params.w;
        state.grid.resize(w, h, F_EMPTY);
        std::vector<Cell> tempgrid(static_cast<std::size_t>(w * h));

        while (true) {
            bricks_apply_bounds(state.grid);

            bricks_fill_grid(state, rs);
            bricks_build_numbers(state);

            /* Find ambiguous areas by solving the game, then filling in all unknown squares with a number */
            bricks_solve_game(state, DIFF_EASY, &tempgrid, true, false);
            int total = bricks_build_numbers(state);

            /* Enforce minimum percentage of shaded squares */
            if ((total * 1.0f) / spaces < kMinimumShaded)
                continue;

            bricks_remove_numbers(state, params.diff, tempgrid, rs);

            /* Enforce minimum difficulty */
            if (params.diff > DIFF_EASY && spaces > 6 &&
                bricks_solve_game(state, DIFF_EASY, &tempgrid, true, true) == STATUS_COMPLETE)
                continue;

            break;
        }

        std::string ret;
        int area = w * h;
        int run = 0;
        enum { RUN_NONE, RUN_BLANK, RUN_NUMBER } runtype = RUN_NONE;
        for (int i = 0; i <= area; ++i) {
            Cell n = (i == area) ? 0u : state.grid[i];

            if (runtype == RUN_BLANK && (i == area || !(n & COL_MASK))) {
                while (run >= 26) {
                    ret.push_back('z');
                    run -= 26;
                }
                if (run)
                    ret.push_back(static_cast<char>('a' + run - 1));
                run = 0;
            }

            if (i == area)
                break;

            if (n <= 7) {
                if (runtype == RUN_NUMBER)
                    ret.push_back('_');
                ret += std::to_string(n);
                runtype = RUN_NUMBER;
            } else if (n & COL_MASK) {
                runtype = RUN_BLANK;
                ++run;
            }
        }
        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        int s = params.w * params.h;
        std::size_t pos = 0;
        int i = 0;

        while (pos < desc.size()) {
            char ch = desc[pos];
            if (std::isdigit(static_cast<unsigned char>(ch))) {
                Cell n = 0;
                while (pos < desc.size() && std::isdigit(static_cast<unsigned char>(desc[pos]))) {
                    n = n * 10u + static_cast<Cell>(desc[pos] - '0');
                    ++pos;
                }
                if (n > 7)
                    return "Number is out of range";
                ++i;
            } else if (ch >= 'a' && ch <= 'z') {
                i += (ch - 'a') + 1;
                ++pos;
            } else if (ch >= 'A' && ch <= 'Z') {
                i += (ch - 'A') + 1;
                ++pos;
            } else {
                ++pos;
            }
        }

        if (i < s) return "Not enough spaces";
        if (i > s) return "Too many spaces";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = 0, h = 0;
        bricks_grid_size(params, w, h);

        auto state = std::make_unique<State>();
        state->w = w;
        state->h = h;
        state->pw = params.w;
        state->grid.resize(w, h, F_EMPTY);
        bricks_apply_bounds(state->grid);

        std::size_t pos = 0;
        int i = 0, j = 0;
        while (pos < desc.size()) {
            if (state->grid[i] == F_BOUND) {
                ++i;
                continue;
            }
            if (j > 0) {
                ++i;
                --j;
                continue;
            }

            char ch = desc[pos];
            if (std::isdigit(static_cast<unsigned char>(ch))) {
                Cell val = 0;
                while (pos < desc.size() && std::isdigit(static_cast<unsigned char>(desc[pos]))) {
                    val = val * 10u + static_cast<Cell>(desc[pos] - '0');
                    ++pos;
                }
                state->grid[i] = val;
                ++j;
            } else if (ch >= 'a' && ch <= 'z') {
                j += (ch - 'a') + 1;
                ++pos;
            } else {
                ++pos;
            }
        }

        return state;
    }

    std::optional<std::string> solve(const GameState &orig, const GameState &,
                                     const char *, const char **error) const override {
        State solved = static_cast<const State &>(orig);
        int s = solved.w * solved.h;

        bricks_solve_game(solved, DIFF_TRICKY, nullptr, true, true);
        ValidateStatus result = bricks_validate(solved.grid, false);

        if (result == STATUS_INVALID) {
            if (error) *error = "Puzzle is invalid.";
            return std::nullopt;
        }

        std::string ret;
        ret.reserve(static_cast<std::size_t>(s + 1));
        ret.push_back('S');
        for (int i = 0; i < s; ++i) {
            Cell n = solved.grid[i] & COL_MASK;
            ret.push_back(n == F_SHADE ? '1' : n == F_UNSHADE ? '0' : '-');
        }
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        int sw = state.w;
        int h = state.h;
        int w = state.pw + 1;

        std::string ret(static_cast<std::size_t>(w * 2 * h), ' ');
        for (int y = 1; y <= h; ++y)
            ret[static_cast<std::size_t>(w * 2 * y - 1)] = '\n';

        for (int y = 0; y < h; ++y) {
            std::size_t idx = static_cast<std::size_t>(w * 2 * y);
            if (y & 1) ++idx;

            for (int x = 0; x < sw; ++x) {
                Cell n = state.grid(x, y) & ~ERROR_MASK;
                if (n == F_BOUND) continue;

                if (n == F_SHADE)        ret[idx++] = '#';
                else if (n == F_UNSHADE) ret[idx++] = '-';
                else if (n == F_EMPTY)   ret[idx++] = '.';
                else if (n == 7)         ret[idx++] = '?';
                else if (n <= 6)         ret[idx++] = static_cast<char>('0' + n);
                else                     ++idx;

                ++idx;
            }
        }
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.w, s = w * state.h;
        auto ui = std::make_unique<UI>();

        int i = 0;
        for (; i < s; ++i) {
            if (state.grid[i] != F_BOUND)
                break;
        }
        ui->cx = i % w;
        ui->cy = i / w;
        return ui;
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int ox, int oy, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        int w = state.w, h = state.h;
        int dx = 0, dy = 0;
        int tilesize = ds.tilesize;
        int hx = ui.cx;
        int hy = ui.cy;
        int shift = button & MOD_SHFT, control = button & MOD_CTRL;
        button &= ~(MOD_SHFT | MOD_CTRL);

        if (button == (MOD_NUM_KEYPAD | '8')) button = CURSOR_UP;
        if (button == (MOD_NUM_KEYPAD | '2')) button = CURSOR_DOWN;
        if (button == (MOD_NUM_KEYPAD | '4')) button = CURSOR_LEFT;
        if (button == (MOD_NUM_KEYPAD | '6')) button = CURSOR_RIGHT;

        if (button == CURSOR_UP && ui.cy > 0 && (ui.cy & 1) == 0)
            button = MOD_NUM_KEYPAD | '9';
        else if (button == CURSOR_DOWN && ui.cy < h - 1 && (ui.cy & 1))
            button = MOD_NUM_KEYPAD | '1';
        else if (button == (MOD_NUM_KEYPAD | '7'))
            button = CURSOR_UP;
        else if (button == (MOD_NUM_KEYPAD | '3'))
            button = CURSOR_DOWN;

        if      (button == CURSOR_UP)              { dx =  0; dy = -1; }
        else if (button == CURSOR_DOWN)            { dx =  0; dy =  1; }
        else if (button == CURSOR_LEFT)            { dx = -1; dy =  0; }
        else if (button == CURSOR_RIGHT)           { dx =  1; dy =  0; }
        else if (button == (MOD_NUM_KEYPAD | '7')) { dx = -1; dy = -1; }
        else if (button == (MOD_NUM_KEYPAD | '1')) { dx = -1; dy =  1; }
        else if (button == (MOD_NUM_KEYPAD | '9')) { dx =  1; dy = -1; }
        else if (button == (MOD_NUM_KEYPAD | '3')) { dx =  1; dy =  1; }

        if (dx || dy) {
            ui.cshow = true;
            ui.cx = std::clamp(ui.cx + dx, 0, w - 1);
            ui.cy = std::clamp(ui.cy + dy, 0, h - 1);

            int extra = ((h | ui.cy) & 1) ? 0 : 1;
            ui.cx = std::min(ui.cx, w - (ui.cy / 2) - 1);
            ui.cx = std::max(ui.cx, ((h - ui.cy) / 2) - extra);

            if (shift | control) {
                char c = (shift && control) ? 'C' : control ? 'A' : 'B';
                std::string buf;

                int i1 = hy * w + hx;
                int i2 = ui.cy * w + ui.cx;
                Cell n1 = state.grid[i1] & NUM_MASK;
                Cell n2 = state.grid[i2] & NUM_MASK;

                if (!((c == 'A' && n1 == F_SHADE) ||
                      (c == 'B' && n1 == F_UNSHADE) ||
                      (c == 'C' && n1 == F_EMPTY)))
                    buf += std::string(1, c) + std::to_string(i1) + ";";

                if (!(i1 == i2 ||
                      (c == 'A' && n2 == F_SHADE) ||
                      (c == 'B' && n2 == F_UNSHADE) ||
                      (c == 'C' && n2 == F_EMPTY)))
                    buf += std::string(1, c) + std::to_string(i2) + ";";

                if (!buf.empty())
                    return MoveResult::move(std::move(buf));
            }
            return MoveResult::ui_update();
        }

        oy -= ds.offsety;
        ox -= ds.offsetx;
        int gy = (oy < 0) ? -1 : oy / tilesize;
        ox -= gy * tilesize / 2;
        int gx = (ox < 0) ? -1 : ox / tilesize;

        if (IS_MOUSE_DOWN(button)) {
            ui.dragtype = 0;
            ui.drag.clear();
        }

        if (IS_MOUSE_DOWN(button) || IS_MOUSE_DRAG(button)) {
            if (gx >= 0 && gx < w && gy >= 0 && gy < h) {
                hx = gx;
                hy = gy;
                ui.cshow = false;
            } else {
                return MoveResult::no_effect();
            }
        }

        if (IS_MOUSE_DOWN(button)) {
            int i = hy * w + hx;
            Cell old = state.grid[i] & COL_MASK;

            if (button == LEFT_BUTTON)
                ui.dragtype = (old == F_UNSHADE ? F_EMPTY : old == F_SHADE ? F_UNSHADE : F_SHADE);
            else if (button == RIGHT_BUTTON)
                ui.dragtype = (old == F_UNSHADE ? F_SHADE : old == F_SHADE ? F_EMPTY : F_UNSHADE);
            else
                ui.dragtype = F_EMPTY;

            ui.drag.clear();
            if (ui.dragtype || old)
                ui.drag.push_back(i);

            return MoveResult::ui_update();
        }

        if (IS_MOUSE_DRAG(button) && ui.dragtype) {
            int i = hy * w + hx;
            if (state.grid[i] == ui.dragtype)
                return MoveResult::no_effect();
            if (std::find(ui.drag.begin(), ui.drag.end(), i) != ui.drag.end())
                return MoveResult::no_effect();

            ui.drag.push_back(i);
            return MoveResult::ui_update();
        }

        if (IS_MOUSE_RELEASE(button) && !ui.drag.empty()) {
            char c = (ui.dragtype == F_SHADE) ? 'A' : (ui.dragtype == F_UNSHADE) ? 'B' : 'C';
            std::string buf;
            for (int j : ui.drag) {
                if (!(state.grid[j] & COL_MASK))
                    continue;
                buf += std::string(1, c) + std::to_string(j) + ";";
            }
            ui.drag.clear();

            if (!buf.empty())
                return MoveResult::move(std::move(buf));
            return MoveResult::ui_update();
        }

        /* Place one */
        if (ui.cshow && (button == CURSOR_SELECT || button == CURSOR_SELECT2 ||
                         button == '\b' || button == '0' || button == '1' || button == '2')) {
            int i = ui.cy * w + ui.cx;
            Cell old = state.grid[i] & COL_MASK;
            if (!old)
                return MoveResult::no_effect();

            char c = 'C';
            if (button == '0' || button == '2')
                c = 'B';
            else if (button == '1')
                c = 'A';
            else if (button == CURSOR_SELECT)
                c = (old == F_EMPTY ? 'A' : old == F_SHADE ? 'B' : 'C');
            else if (button == CURSOR_SELECT2)
                c = (old == F_EMPTY ? 'B' : old == F_UNSHADE ? 'A' : 'C');

            if ((old == F_SHADE && c == 'A') ||
                (old == F_UNSHADE && c == 'B') ||
                (old == F_EMPTY && c == 'C'))
                return MoveResult::no_effect();

            return MoveResult::move(std::string(1, c) + std::to_string(i) + ";");
        }

        return MoveResult::unused();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move) const override {
        const auto &state = static_cast<const State &>(gs);
        int s = state.w * state.h;
        auto ret = std::make_unique<State>(state);

        std::string mstr(move);
        const char *p = mstr.c_str();

        while (*p) {
            char c = 0;
            int i = 0;
            if (*p == 'S') {
                for (i = 0; i < s; ++i) {
                    ++p;
                    if (!*p || !(*p == '1' || *p == '0' || *p == '-'))
                        return nullptr;
                    if (!(state.grid[i] & COL_MASK))
                        continue;

                    if (*p == '0')      ret->grid[i] = F_UNSHADE;
                    else if (*p == '1') ret->grid[i] = F_SHADE;
                    else                ret->grid[i] = F_EMPTY;
                }
                ret->cheated = true;
            } else if (std::sscanf(p, "%c%d", &c, &i) == 2 && i >= 0 && i < s &&
                       (c == 'A' || c == 'B' || c == 'C')) {
                if (state.grid[i] & COL_MASK)
                    ret->grid[i] = (c == 'A' ? F_SHADE : c == 'B' ? F_UNSHADE : F_EMPTY);
            } else {
                return nullptr;
            }

            while (*p && *p != ';') ++p;
            if (*p == ';') ++p;
        }

        if (bricks_validate(ret->grid, false) == STATUS_COMPLETE)
            ret->completed = true;
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        tilesize &= ~1;
        x = (p.w + 1) * tilesize + (tilesize / 2);
        y = (p.h + 1) * tilesize;
    }

    void set_size(Drawing, GameDrawState &gds,
                  const GameParams &gp, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &p = static_cast<const Params &>(gp);
        tilesize &= ~1;
        ds.tilesize = tilesize;
        ds.thickness = std::max(2.0, tilesize / 7.0);
        compute_size(gp, tilesize, nullptr, ds.w, ds.h);
        game_set_offsets(p.h, tilesize, ds.offsetx, ds.offsety);
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_MIDLIGHT, COL_HIGHLIGHT, COL_LOWLIGHT);
        ret[COL_BORDER] = {0.0f, 0.0f, 0.0f};
        ret[COL_SHADE]  = {0.1f, 0.1f, 0.1f};
        ret[COL_ERROR]  = {1.0f, 0.0f, 0.0f};
        ret[COL_CURSOR] = {0.0f, 0.7f, 0.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->oldgrid.resize(state.w, state.h, ~Cell{0});
        ds->grid = state.grid;
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        int w = state.w, h = state.h;
        int tilesize = ds.tilesize;
        int ndrags = static_cast<int>(ui.drag.size());

        bool flash = false;
        if (flashtime > 0.0f)
            flash = (static_cast<int>(flashtime / kFlashFrame) & 1) != 0;
        else if (ds.prevdrags >= ndrags)
            ds.grid = state.grid;

        for (int i = ds.prevdrags; i < ndrags; ++i) {
            int pos = ui.drag[static_cast<std::size_t>(i)];
            if (ds.grid[pos] & COL_MASK)
                ds.grid[pos] = ui.dragtype;
        }

        ds.prevdrags = ndrags;
        if (ds.prevdrags > 0)
            bricks_validate(ds.grid, false);

        for (int i = 0; i < w * h; ++i) {
            Cell n = ds.grid[i];
            if (n & F_BOUND) continue;

            int tx = (i % w) * tilesize + ds.offsetx + (i / w) * tilesize / 2;
            int ty = (i / w) * tilesize + ds.offsety;

            if (flash && (n & COL_MASK) == F_SHADE)
                n = F_EMPTY;

            if (ui.cshow && ui.cx == i % w && ui.cy == i / w)
                n |= FE_CURSOR;

            if (ds.oldgrid[i] == n) continue;

            int colour = (n & F_BOUND) ? COL_MIDLIGHT
                       : (n & COL_MASK) == F_SHADE ? COL_SHADE
                       : ((n & COL_MASK) == F_UNSHADE || !(n & COL_MASK)) ? COL_HIGHLIGHT
                                                                          : COL_MIDLIGHT;

            int tx1 = tx;
            int clipw = tilesize + 1;

            if (i % w == 0 || (ds.grid[i - 1] & F_BOUND)) {
                tx1 -= tilesize;
                clipw += tilesize;
                dr.update(tx1 + 1, ty, tilesize + 1, tilesize + 1);
                dr.rect(tx1 + 1, ty + 1, tilesize - 1, tilesize - 1, COL_MIDLIGHT);
            }

            if (i % w == w - 1 || (ds.grid[i + 1] & F_BOUND)) {
                clipw += tilesize;
                dr.update(tx + tilesize + 1, ty, tilesize + 1, tilesize + 1);
                dr.rect(tx + tilesize + 1, ty + 1, tilesize - 1, tilesize - 1, COL_MIDLIGHT);
            }

            auto clip_guard = dr.scoped_clip(tx1, ty, clipw, tilesize + 1);
            dr.update(tx, ty, tilesize + 1, tilesize + 1);
            dr.rect(tx + 1, ty + 1, tilesize - 1, tilesize - 1, colour);
            ds.oldgrid[i] = n;

            if (!(n & F_BOUND)) {
                std::array<int, 8> sqc = {
                    tx, ty,
                    tx + tilesize, ty,
                    tx + tilesize, ty + tilesize,
                    tx, ty + tilesize
                };
                dr.polygon(sqc, -1, COL_BORDER);
            }

            if (n & (FE_LINE_LEFT | FE_LINE_RIGHT)) {
                int left = tx + 1, right = tx + tilesize - 1;
                if (n & FE_LINE_LEFT)
                    right += tilesize / 2;
                if (n & FE_LINE_RIGHT)
                    left -= tilesize / 2;
                bricks_draw_err_rectangle(dr, left, ty + 1, right - left, tilesize - 1, tilesize);
            }

            int cx = tx + (tilesize / 2);
            int cy = ty + (tilesize / 2);

            if (!(n & (COL_MASK | F_BOUND))) {
                std::string label = ((n & NUM_MASK) == 7) ? "?" : std::to_string(n & NUM_MASK);
                dr.text(cx, cy, FONT_VARIABLE, tilesize / 2,
                        ALIGN_HCENTRE | ALIGN_VCENTRE,
                        (n & FE_ERROR) ? COL_ERROR : COL_BORDER, label);
            } else if (n & FE_ERROR) {
                bricks_draw_err_gravity(dr, tilesize, cx, ty + tilesize);
            }

            if (n & FE_TOPLEFT)
                bricks_draw_err_gravity(dr, tilesize, tx, ty);
            if (n & FE_TOPRIGHT)
                bricks_draw_err_gravity(dr, tilesize, tx + tilesize, ty);

            if (n & FE_CURSOR)
                dr.rect_corners(cx, cy, tilesize / 3, COL_CURSOR);
        }
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        if (!oldstate.completed && newstate.completed &&
            !oldstate.cheated && !newstate.cheated)
            return kFlashTime;
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cshow) {
            *x = ui.cx * ds.tilesize + ds.offsetx + ui.cx * ds.tilesize / 2;
            *y = ui.cy * ds.tilesize + ds.offsety;
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    bool timing_state(const GameState &, GameUI *) const override {
        return true;
    }

    void print_size(const GameParams &gp, const GameUI *ui, float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, kPrintSquareSize, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.w, h = state.h;
        int ink = print_mono_colour(dr.raw(), 0);
        int offsetx = 0, offsety = 0;
        game_set_offsets(h, tilesize, offsetx, offsety);

        for (int i = 0; i < w * h; ++i) {
            Cell n = state.grid[i];
            if (n & F_BOUND) continue;

            int tx = (i % w) * tilesize + offsetx + (i / w) * tilesize / 2;
            int ty = (i / w) * tilesize + offsety;

            if ((n & COL_MASK) == F_SHADE) {
                dr.rect(tx + 1, ty + 1, tilesize - 1, tilesize - 1, ink);
            } else if (!(n & F_BOUND)) {
                std::array<int, 8> sqc = {
                    tx, ty,
                    tx + tilesize, ty,
                    tx + tilesize, ty + tilesize,
                    tx, ty + tilesize
                };
                dr.polygon(sqc, -1, ink);
            }

            int cx = tx + (tilesize / 2);
            int cy = ty + (tilesize / 2);

            if (!(n & (COL_MASK | F_BOUND))) {
                std::string label = ((n & NUM_MASK) == 7) ? "?" : std::to_string(n & NUM_MASK);
                dr.text(cx, cy, FONT_VARIABLE, tilesize / 2,
                        ALIGN_HCENTRE | ALIGN_VCENTRE, ink, label);
            }
        }
    }
};

} // namespace puzzles::bricks_game

PUZZLES_REGISTER_GAME(bricks, puzzles::bricks_game::BricksGame)

/* ***************** *
 * Standalone solver *
 * ***************** */

#ifdef STANDALONE_SOLVER

namespace {
const char *quis = nullptr;

[[noreturn]] void usage_exit(const char *msg) {
    if (msg)
        std::fprintf(stderr, "%s: %s\n", quis, msg);
    std::fprintf(stderr,
                 "Usage: %s [-v] [--seed SEED] <params> | [game_id [game_id ...]]\n",
                 quis);
    std::exit(1);
}
} // namespace

int main(int argc, char *argv[]) {
    using namespace puzzles::bricks_game;
    BricksGame game;
    std::time_t seed = std::time(nullptr);
    std::unique_ptr<puzzles::GameParams> params;
    char *id = nullptr;
    char *desc = nullptr;

    quis = argv[0];

    while (--argc > 0) {
        char *p = *++argv;
        if (std::strcmp(p, "--seed") == 0) {
            if (argc == 0)
                usage_exit("--seed needs an argument");
            seed = static_cast<std::time_t>(std::atoi(*++argv));
            --argc;
        } else if (*p == '-') {
            usage_exit("unrecognised option");
        } else {
            id = p;
        }
    }

    if (id) {
        desc = std::strchr(id, ':');
        if (desc)
            *desc++ = '\0';

        params = game.default_params();
        game.decode_params(*params, id);
        if (const char *err = game.validate_params(*params, true)) {
            std::fprintf(stderr, "Parameters are invalid\n");
            std::fprintf(stderr, "%s: %s", argv[0], err);
            return 1;
        }
    }

    if (!desc) {
        random_state *rs = random_new(reinterpret_cast<const char *>(&seed), sizeof(std::time_t));
        if (!params)
            params = game.default_params();
        std::optional<std::string> aux;
        std::printf("Generating puzzle with parameters %s\n",
                    game.encode_params(*params, true).c_str());
        std::string desc_gen = game.new_desc(*params, puzzles::Random(rs), aux, false);

        auto st = game.new_game(nullptr, *params, desc_gen);
        std::string fmt = game.text_format(*st);
        std::fputs(fmt.c_str(), stdout);

        std::printf("Game ID: %s\n", desc_gen.c_str());
        random_free(rs);
    } else {
        if (const char *err = game.validate_desc(*params, desc)) {
            std::fprintf(stderr, "Description is invalid\n");
            std::fprintf(stderr, "%s", err);
            return 1;
        }

        auto input = game.new_game(nullptr, *params, desc);
        auto &st = static_cast<State &>(*input);

        bricks_solve_game(st, DIFF_TRICKY, nullptr, true, false);

        std::string fmt = game.text_format(st);
        std::fputs(fmt.c_str(), stdout);
    }

    return 0;
}

#endif
