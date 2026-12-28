/*
 * range.cpp: implementation of the Nikoli game 'Kurodoko' / 'Kuromasu'.
 */

/*
 * Puzzle rules: the player is given a WxH grid of white squares, some
 * of which contain numbers. The goal is to paint some of the squares
 * black, such that:
 *
 *  - no cell with a number is painted black
 *  - no black cells have an adjacent (horz/vert) black cell
 *  - the white cells are all connected (through other white cells)
 *  - if a cell contains a number n, let h and v be the lengths of the
 *    maximal horizontal and vertical white sequences containing that
 *    cell.  Then n must equal h + v - 1.
 */

#include "puzzles/dsf.hpp"
#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace puzzles::range_game {

using PuzzleSize = signed char;

constexpr int kPreferredTileSize = 32;
constexpr float kFlashTime = 0.7f;

enum CellValue : int {
    BLACK = -2,
    WHITE = -1,
    EMPTY = 0
};

enum MoveColour : int {
    M_BLACK = 0,
    M_WHITE = 1
};

enum Difficulty : int {
    DIFF_NOT_TOO_BIG = 0,
    DIFF_ADJACENCY,
    DIFF_CONNECTEDNESS,
    DIFF_RECURSION
};

enum PrefItem {
    PREF_MOUSE_BUTTON_ORDER = 0,
    N_PREF_ITEMS
};

enum Colour {
    COL_BACKGROUND = 0,
    COL_GRID,
    COL_BLACK = COL_GRID,
    COL_TEXT = COL_GRID,
    COL_USER = COL_GRID,
    COL_ERROR,
    COL_LOWLIGHT,
    COL_CURSOR = COL_LOWLIGHT,
    NCOLOURS
};

struct Params : Cloneable<Params, GameParams> {
    int w = 9;
    int h = 6;

    Params() = default;
    Params(int w_, int h_) : w(w_), h(h_) {}
};

struct Square {
    int r = 0;
    int c = 0;
};

struct SolverMove {
    Square sq;
    int colour = M_BLACK;
};

struct State : Cloneable<State, GameState> {
    Params params;
    bool has_cheated = false;
    bool was_solved = false;
    Grid2D<PuzzleSize> grid;

    int width() const noexcept { return params.w; }
    int height() const noexcept { return params.h; }
    int area() const noexcept { return params.w * params.h; }
    int idx(int r, int c) const noexcept { return r * params.w + c; }
    bool out_of_bounds(int r, int c) const noexcept {
        return r < 0 || r >= params.h || c < 0 || c >= params.w;
    }

    std::vector<Square> find_clues() const;
    bool solver_reasoning_not_too_big(const std::vector<Square> &clues,
                                      std::vector<SolverMove> &moves);
    bool solver_reasoning_adjacency(const std::vector<Square> &,
                                    std::vector<SolverMove> &moves);
    bool solver_reasoning_connectedness(const std::vector<Square> &,
                                        std::vector<SolverMove> &moves);
    bool solver_reasoning_recursion(const std::vector<Square> &clues,
                                    std::vector<SolverMove> &moves);
    bool do_solve(const std::vector<Square> &clues,
                  std::vector<SolverMove> &moves, int difficulty);
    bool solve_internal(std::vector<SolverMove> &moves, int diff) const;
    int dfs_count_white(int cell);
    void newdesc_choose_black_squares(const std::vector<int> &shuffle_1toN);
    void newdesc_compute_clues();
    int newdesc_strip_clues(std::vector<int> &shuffle_1toN);
    bool find_errors(std::vector<bool> *report) const;
};

struct UI : GameUI {
    int r = 0;
    int c = 0;
    bool cursor_show = false;
    bool swap_buttons = false;
};

struct DrawCell {
    PuzzleSize value = 0;
    bool error = false;
    bool cursor = false;
    bool flash = false;

    bool operator==(const DrawCell &) const = default;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    Grid2D<DrawCell> grid;

    int border() const noexcept { return tilesize / 2; }
    int from_coord(int x) const noexcept { return (x - border()) / tilesize; }
};

namespace {

constexpr std::array<std::pair<int, int>, 4> kPresets = {{
    {9, 6}, {12, 8}, {13, 9}, {16, 11}
}};

constexpr std::array<int, 4> kDr = {+1, 0, -1, 0};
constexpr std::array<int, 4> kDc = {0, +1, 0, -1};
constexpr std::array<int, 4> kCursors = {
    CURSOR_DOWN, CURSOR_RIGHT, CURSOR_UP, CURSOR_LEFT
};

constexpr int kNotVisited = -1;

constexpr int cell_mask(int n) noexcept {
    return 1 << (n + 2);
}

int runlength(int r, int c, int dr, int dc, const State &state, int colourmask) noexcept {
    int sz = 0;
    while (!state.out_of_bounds(r, c)) {
        PuzzleSize v = state.grid[state.idx(r, c)];
        if (v > 0) {
            if (!(colourmask & ~(cell_mask(BLACK) | cell_mask(WHITE) | cell_mask(EMPTY))))
                break;
        } else if (!(cell_mask(v) & colourmask)) {
            break;
        }
        ++sz;
        r += dr;
        c += dc;
    }
    return sz;
}

void solver_makemove(int r, int c, int colour, State &state,
                     std::vector<SolverMove> &moves) {
    if (state.out_of_bounds(r, c))
        return;
    int cell = state.idx(r, c);
    if (state.grid[cell] != EMPTY)
        return;
    moves.push_back({{r, c}, colour});
    state.grid[cell] = static_cast<PuzzleSize>(colour == M_BLACK ? BLACK : WHITE);
}

} // namespace

std::vector<Square> State::find_clues() const {
    std::vector<Square> clues;
    int w = width(), h = height();
    for (int r = 0, i = 0; r < h; ++r) {
        for (int c = 0; c < w; ++c, ++i) {
            if (grid[i] > 0)
                clues.push_back({r, c});
        }
    }
    return clues;
}

bool State::solver_reasoning_not_too_big(const std::vector<Square> &clues,
                                         std::vector<SolverMove> &moves) {
    static constexpr std::array<int, 4> kRunMasks = {
        ~(cell_mask(BLACK) | cell_mask(EMPTY)),
        cell_mask(EMPTY),
        ~(cell_mask(BLACK) | cell_mask(EMPTY)),
        ~cell_mask(BLACK)
    };
    enum { RUN_WHITE, RUN_EMPTY, RUN_BEYOND, RUN_SPACE };

    int runlengths[4][4];

    for (const Square &clue_sq : clues) {
        int row = clue_sq.r, col = clue_sq.c;
        int clue = grid[idx(row, col)];

        for (int j = 0; j < 4; ++j) {
            int r = row + kDr[j], c = col + kDc[j];
            runlengths[RUN_SPACE][j] = 0;
            for (int k = 0; k <= RUN_SPACE; ++k) {
                int l = runlength(r, c, kDr[j], kDc[j], *this, kRunMasks[k]);
                if (k < RUN_SPACE) {
                    runlengths[k][j] = l;
                    r += kDr[j] * l;
                    c += kDc[j] * l;
                }
                runlengths[RUN_SPACE][j] += l;
            }
        }

        int whites = 1;
        for (int j = 0; j < 4; ++j)
            whites += runlengths[RUN_WHITE][j];

        for (int j = 0; j < 4; ++j) {
            int delta = 1 + runlengths[RUN_WHITE][j];
            int r = row + delta * kDr[j];
            int c = col + delta * kDc[j];

            if (whites == clue) {
                solver_makemove(r, c, M_BLACK, *this, moves);
                continue;
            }

            if (runlengths[RUN_EMPTY][j] == 1 &&
                whites + runlengths[RUN_EMPTY][j] + runlengths[RUN_BEYOND][j] > clue) {
                solver_makemove(r, c, M_BLACK, *this, moves);
                continue;
            }

            if (whites + runlengths[RUN_EMPTY][j] + runlengths[RUN_BEYOND][j] > clue) {
                runlengths[RUN_SPACE][j] =
                    runlengths[RUN_WHITE][j] + runlengths[RUN_EMPTY][j] - 1;
                if (runlengths[RUN_EMPTY][j] == 1)
                    solver_makemove(r, c, M_BLACK, *this, moves);
            }
        }

        int space = 1;
        for (int j = 0; j < 4; ++j)
            space += runlengths[RUN_SPACE][j];

        for (int j = 0; j < 4; ++j) {
            int r = row + kDr[j], c = col + kDc[j];
            int k = space - runlengths[RUN_SPACE][j];
            if (k >= clue)
                continue;
            for (; k < clue; ++k, r += kDr[j], c += kDc[j])
                solver_makemove(r, c, M_WHITE, *this, moves);
        }
    }
    return true;
}

bool State::solver_reasoning_adjacency(const std::vector<Square> &,
                                       std::vector<SolverMove> &moves) {
    int w = width(), h = height();
    for (int r = 0; r < h; ++r) {
        for (int c = 0; c < w; ++c) {
            if (grid[idx(r, c)] != BLACK)
                continue;
            for (int i = 0; i < 4; ++i)
                solver_makemove(r + kDr[i], c + kDc[i], M_WHITE, *this, moves);
        }
    }
    return true;
}

namespace {

int dfs_biconnect_visit(int r, int c, State &state,
                        std::vector<Square> &dfs_parent,
                        std::vector<int> &dfs_depth,
                        std::vector<SolverMove> &moves) {
    int i = state.idx(r, c);
    int mydepth = dfs_depth[i];
    int lowpoint = mydepth;
    int nchildren = 0;

    for (int j = 0; j < 4; ++j) {
        int rr = r + kDr[j], cc = c + kDc[j];
        if (state.out_of_bounds(rr, cc))
            continue;
        int cell = state.idx(rr, cc);
        if (state.grid[cell] == BLACK)
            continue;

        if (dfs_parent[cell].r == kNotVisited) {
            dfs_parent[cell] = {r, c};
            dfs_depth[cell] = mydepth + 1;
            int child_lowpoint = dfs_biconnect_visit(rr, cc, state, dfs_parent, dfs_depth, moves);

            if (child_lowpoint >= mydepth && mydepth > 0)
                solver_makemove(r, c, M_WHITE, state, moves);

            lowpoint = std::min(lowpoint, child_lowpoint);
            ++nchildren;
        } else if (rr != dfs_parent[i].r || cc != dfs_parent[i].c) {
            lowpoint = std::min(lowpoint, dfs_depth[cell]);
        }
    }

    if (mydepth == 0 && nchildren >= 2)
        solver_makemove(r, c, M_WHITE, state, moves);

    return lowpoint;
}

} // namespace

bool State::solver_reasoning_connectedness(const std::vector<Square> &,
                                           std::vector<SolverMove> &moves) {
    int w = width(), n = area();
    std::vector<Square> dfs_parent(static_cast<std::size_t>(n), {kNotVisited, 0});
    std::vector<int> dfs_depth(static_cast<std::size_t>(n), -n);

    int i = 0;
    while (i < n && grid[i] == BLACK)
        ++i;
    if (i == n)
        return true;

    dfs_parent[i] = {i / w, i % w};
    dfs_depth[i] = 0;
    dfs_biconnect_visit(i / w, i % w, *this, dfs_parent, dfs_depth, moves);
    return true;
}

bool State::solver_reasoning_recursion(const std::vector<Square> &clues,
                                       std::vector<SolverMove> &moves) {
    int w = width(), n = area();

    for (int cell = 0; cell < n; ++cell) {
        if (grid[cell] != EMPTY)
            continue;
        int r = cell / w, c = cell % w;

        for (int colour = M_BLACK; colour <= M_WHITE; ++colour) {
            State newstate = *this;
            newstate.grid[cell] = static_cast<PuzzleSize>(colour == M_BLACK ? BLACK : WHITE);
            std::vector<SolverMove> sub_moves;
            if (!newstate.do_solve(clues, sub_moves, DIFF_RECURSION)) {
                solver_makemove(r, c, M_BLACK + M_WHITE - colour, *this, moves);
                return true;
            }
            int i = 0;
            while (i < n && newstate.grid[i] != EMPTY)
                ++i;
            if (i == n)
                return true;
        }
    }
    return true;
}

namespace {

using ReasoningFn = bool (State::*)(const std::vector<Square> &, std::vector<SolverMove> &);

constexpr std::array<ReasoningFn, 4> kReasonings = {
    &State::solver_reasoning_not_too_big,
    &State::solver_reasoning_adjacency,
    &State::solver_reasoning_connectedness,
    &State::solver_reasoning_recursion
};

} // namespace

bool State::do_solve(const std::vector<Square> &clues,
                     std::vector<SolverMove> &moves, int difficulty) {
    std::size_t old_count;
    do {
        old_count = moves.size();
        for (int i = 0; i < static_cast<int>(kReasonings.size()) && i <= difficulty; ++i) {
            if (i == DIFF_RECURSION && moves.size() > old_count)
                continue;
            if (!(this->*kReasonings[i])(clues, moves))
                return false;
        }
    } while (moves.size() > old_count);
    return true;
}

bool State::solve_internal(std::vector<SolverMove> &moves, int diff) const {
    auto clues = find_clues();
    State dup = *this;
    moves.clear();
    return dup.do_solve(clues, moves, diff);
}

namespace {

int dfs_count_rec(Grid2D<PuzzleSize> &grid, int r, int c, int w, int h) {
    if (r < 0 || r >= h || c < 0 || c >= w)
        return 0;
    int cell = r * w + c;
    if (grid[cell] != WHITE)
        return 0;
    grid[cell] = EMPTY;
    return 1 +
           dfs_count_rec(grid, r, c + 1, w, h) +
           dfs_count_rec(grid, r, c - 1, w, h) +
           dfs_count_rec(grid, r + 1, c, w, h) +
           dfs_count_rec(grid, r - 1, c, w, h);
}

} // namespace

int State::dfs_count_white(int cell) {
    int w = width(), h = height(), n = area();
    int k = dfs_count_rec(grid, cell / w, cell % w, w, h);
    for (int i = 0; i < n; ++i)
        if (grid[i] == EMPTY)
            grid[i] = WHITE;
    return k;
}

void State::newdesc_choose_black_squares(const std::vector<int> &shuffle_1toN) {
    int w = width(), n = area();
    grid.fill(WHITE);

    int any_white_cell = shuffle_1toN[n - 1];
    int n_black_cells = 0;

    for (int k = 0; k < n / 3; ++k) {
        int i = shuffle_1toN[k];
        int r = i / w, c = i % w;

        bool has_black_neighbour = false;
        for (int j = 0; j < 4; ++j) {
            int rr = r + kDr[j], cc = c + kDc[j];
            if (out_of_bounds(rr, cc))
                continue;
            if (grid[idx(rr, cc)] == BLACK) {
                has_black_neighbour = true;
                break;
            }
        }
        if (has_black_neighbour)
            continue;

        grid[i] = BLACK;
        ++n_black_cells;

        if (dfs_count_white(any_white_cell) + n_black_cells < n) {
            grid[i] = WHITE;
            --n_black_cells;
        }
    }
}

void State::newdesc_compute_clues() {
    int w = width(), h = height();

    for (int r = 0; r < h; ++r) {
        int run_size = 0;
        for (int c = 0; c <= w; ++c) {
            if (c == w || grid[idx(r, c)] == BLACK) {
                for (int cc = c - run_size; cc < c; ++cc)
                    grid[idx(r, cc)] = static_cast<PuzzleSize>(
                        grid[idx(r, cc)] + run_size);
                run_size = 0;
            } else {
                ++run_size;
            }
        }
    }

    for (int c = 0; c < w; ++c) {
        int run_size = 0;
        for (int r = 0; r <= h; ++r) {
            if (r == h || grid[idx(r, c)] == BLACK) {
                for (int rr = r - run_size; rr < r; ++rr)
                    grid[idx(rr, c)] = static_cast<PuzzleSize>(
                        grid[idx(rr, c)] + run_size);
                run_size = 0;
            } else {
                ++run_size;
            }
        }
    }
}

int State::newdesc_strip_clues(std::vector<int> &shuffle_1toN) {
    int n = area();
    auto rotate = [n](int x) noexcept { return n - 1 - x; };

    int left = 0, right = n;
    for (int k = 0; ; ++k) {
        while (k < right && grid[shuffle_1toN[k]] == BLACK) {
            --right;
            std::swap(shuffle_1toN[right], shuffle_1toN[k]);
            assert(grid[shuffle_1toN[right]] == BLACK);
        }
        if (k >= right)
            break;
        assert(k >= left);
        if (grid[rotate(shuffle_1toN[k])] == BLACK) {
            std::swap(shuffle_1toN[k], shuffle_1toN[left]);
            ++left;
        }
        assert(grid[rotate(shuffle_1toN[k])] != BLACK || k == left - 1);
    }

    for (int k = 0; k < left; ++k) {
        assert(grid[rotate(shuffle_1toN[k])] == BLACK);
        grid[shuffle_1toN[k]] = EMPTY;
    }
    for (int k = left; k < right; ++k) {
        assert(grid[rotate(shuffle_1toN[k])] != BLACK);
        assert(grid[shuffle_1toN[k]] != BLACK);
    }
    for (int k = right; k < n; ++k) {
        assert(grid[shuffle_1toN[k]] == BLACK);
        grid[shuffle_1toN[k]] = EMPTY;
    }

    int clues_removed = left + (n - right);

    std::vector<SolverMove> moves;
    moves.reserve(static_cast<std::size_t>(n));
    bool ok = solve_internal(moves, DIFF_RECURSION - 1);
    if (!ok || static_cast<int>(moves.size()) < clues_removed)
        return -1;

    for (int k = left; k < right; ++k) {
        int i = shuffle_1toN[k], j = rotate(i);
        PuzzleSize clue = grid[i], clue_rot = grid[j];
        if (clue == BLACK)
            continue;
        grid[i] = grid[j] = EMPTY;
        ok = solve_internal(moves, DIFF_RECURSION - 1);
        clues_removed += 2 - (i == j);
        if (ok && static_cast<int>(moves.size()) == clues_removed)
            continue;
        grid[i] = clue;
        grid[j] = clue_rot;
        clues_removed -= 2 - (i == j);
    }

    return clues_removed;
}

namespace {

std::string newdesc_encode_game_description(const Grid2D<PuzzleSize> &grid) {
    int area = grid.size();
    std::string desc;
    int run = 0;

    for (int i = 0; i <= area; ++i) {
        int n = (i < area ? grid[i] : -1);
        if (n == 0) {
            ++run;
        } else {
            if (run > 0) {
                while (run > 0) {
                    int step = std::min(run, 26);
                    desc.push_back(static_cast<char>('a' - 1 + step));
                    run -= step;
                }
            } else {
                if (!desc.empty() && n > 0)
                    desc.push_back('_');
            }
            if (n > 0)
                desc += std::to_string(n);
            run = 0;
        }
    }
    return desc;
}

} // namespace

bool State::find_errors(std::vector<bool> *report) const {
    int w = width(), h = height(), n = area();
    int nblack = 0;
    int any_white_cell = -1;

    for (int r = 0, i = 0; r < h; ++r) {
        for (int c = 0; c < w; ++c, ++i) {
            switch (grid[i]) {
                case BLACK: {
                    ++nblack;
                    for (int j = 0; j < 4; ++j) {
                        int rr = r + kDr[j], cc = c + kDc[j];
                        if (out_of_bounds(rr, cc))
                            continue;
                        if (grid[idx(rr, cc)] != BLACK)
                            continue;
                        if (!report)
                            return true;
                        (*report)[i] = true;
                        break;
                    }
                    break;
                }
                default: {
                    int runs = 1;
                    for (int j = 0; j < 4; ++j)
                        runs += runlength(r + kDr[j], c + kDc[j], kDr[j], kDc[j],
                                          *this, ~cell_mask(BLACK));
                    if (!report) {
                        if (runs != grid[i])
                            return true;
                    } else if (runs < grid[i]) {
                        (*report)[i] = true;
                    } else {
                        runs = 1;
                        for (int j = 0; j < 4; ++j)
                            runs += runlength(r + kDr[j], c + kDc[j], kDr[j], kDc[j],
                                              *this, ~(cell_mask(BLACK) | cell_mask(EMPTY)));
                        if (runs > grid[i])
                            (*report)[i] = true;
                    }
                    [[fallthrough]];
                }
                case EMPTY:
                case WHITE:
                    any_white_cell = i;
                    break;
            }
        }
    }

    DisjointSet dsf(n);
    for (int r = 0; r < h - 1; ++r)
        for (int c = 0; c < w; ++c)
            if (grid[r * w + c] != BLACK && grid[(r + 1) * w + c] != BLACK)
                dsf.merge(r * w + c, (r + 1) * w + c);
    for (int r = 0; r < h; ++r)
        for (int c = 0; c < w - 1; ++c)
            if (grid[r * w + c] != BLACK && grid[r * w + (c + 1)] != BLACK)
                dsf.merge(r * w + c, r * w + (c + 1));

    if (any_white_cell != -1 && nblack + dsf.component_size(any_white_cell) < n) {
        if (!report)
            return true;

        int canonical = -1;
        int biggest = 0;
        for (int i = 0; i < n; ++i) {
            if (grid[i] != BLACK) {
                int sz = dsf.component_size(i);
                if (sz > biggest) {
                    biggest = sz;
                    canonical = dsf.canonify(i);
                }
            }
        }
        for (int i = 0; i < n; ++i) {
            if (grid[i] != BLACK && dsf.canonify(i) != canonical)
                (*report)[i] = true;
        }
    }

    return false;
}

namespace {

void legacy_prefs_override(UI &ui_out) {
    static bool initialised = false;
    static int swap_buttons = -1;
    if (!initialised) {
        initialised = true;
        swap_buttons = getenv_bool("RANGE_SWAP_BUTTONS", -1);
    }
    if (swap_buttons != -1)
        ui_out.swap_buttons = (swap_buttons != 0);
}

void draw_cell(Drawing dr, const DrawState &ds, int r, int c, DrawCell cell) {
    int ts = ds.tilesize;
    int border = ds.border();
    int y = border + ts * r;
    int x = border + ts * c;
    int tx = x + (ts / 2);
    int ty = y + (ts / 2);
    int dotsz = (ts + 9) / 10;

    int colour = (cell.value == BLACK
                      ? (cell.error ? COL_ERROR : COL_BLACK)
                      : (cell.flash || cell.cursor ? COL_LOWLIGHT : COL_BACKGROUND));

    dr.rect_outline(x, y, ts + 1, ts + 1, COL_GRID);
    dr.rect(x + 1, y + 1, ts - 1, ts - 1, colour);
    if (cell.error)
        dr.rect_outline(x + 1, y + 1, ts - 1, ts - 1, COL_ERROR);

    switch (cell.value) {
        case WHITE:
            dr.rect(tx - dotsz / 2, ty - dotsz / 2, dotsz, dotsz,
                    cell.error ? COL_ERROR : COL_USER);
            break;
        case BLACK:
        case EMPTY:
            break;
        default: {
            int text_colour = cell.error ? COL_ERROR : COL_GRID;
            dr.text(tx, ty, FONT_VARIABLE, ts * 3 / 5,
                    ALIGN_VCENTRE | ALIGN_HCENTRE, text_colour,
                    std::to_string(cell.value));
            break;
        }
    }

    dr.update(x, y, ts + 1, ts + 1);
}

} // namespace

class RangeGame final : public Game {
public:
    const char *name() const override { return "Range"; }
    const char *winhelp_topic() const override { return "games.range"; }
    const char *htmlhelp_topic() const override { return "range"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_prefs() const override { return true; }
    bool can_print() const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(kPresets[0].first, kPresets[0].second);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &[w, h] : kPresets) {
            out.push_back({std::to_string(w) + " x " + std::to_string(h),
                           std::make_unique<Params>(w, h)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &p = static_cast<Params &>(gp);
        const char *s = sv.data();
        const char *end = s + sv.size();
        p.w = p.h = std::atoi(s);
        while (s < end && std::isdigit(static_cast<unsigned char>(*s)))
            ++s;
        if (s < end && *s == 'x') {
            ++s;
            p.h = std::atoi(s);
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

    const char *validate_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h;
        if (w < 1) return "Error: width is less than 1";
        if (h < 1) return "Error: height is less than 1";
        if (w > SCHAR_MAX - (h - 1)) return "Error: w + h is too big";
        if (w * h < 1) return "Error: size is less than 1";
        if (full) {
            if (w == 2 && h == 2) return "Error: can't create 2x2 puzzles";
            if (w == 1 && h == 2) return "Error: can't create 1x2 puzzles";
            if (w == 2 && h == 1) return "Error: can't create 2x1 puzzles";
            if (w == 1 && h == 1) return "Error: can't create 1x1 puzzles";
        }
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int n = p.w * p.h;

        State state;
        state.params = p;
        state.grid.resize(p.w, p.h, EMPTY);

        std::vector<int> shuffle_1toN(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i)
            shuffle_1toN[i] = i;

        while (true) {
            rs.shuffle<int>(shuffle_1toN);
            state.newdesc_choose_black_squares(shuffle_1toN);
            state.newdesc_compute_clues();

            rs.shuffle<int>(shuffle_1toN);
            if (state.newdesc_strip_clues(shuffle_1toN) >= 0)
                break;
        }

        return newdesc_encode_game_description(state.grid);
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int n = p.w * p.h;
        int squares = 0;
        int range = p.w + p.h - 1;
        std::size_t pos = 0;

        while (pos < desc.size() && desc[pos] != ',') {
            char c = desc[pos++];
            if (c >= 'a' && c <= 'z') {
                squares += c - 'a' + 1;
            } else if (c == '_') {
                /* do nothing */
            } else if (c > '0' && c <= '9') {
                std::size_t start = pos - 1;
                while (pos < desc.size() && desc[pos] >= '0' && desc[pos] <= '9')
                    ++pos;
                int val = std::atoi(std::string(desc.substr(start, pos - start)).c_str());
                if (val < 1 || val > range)
                    return "Out-of-range number in game description";
                ++squares;
            } else {
                return "Invalid character in game description";
            }
        }

        if (squares < n)
            return "Not enough data to fill grid";
        if (squares > n)
            return "Too much data to fit in grid";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int n = p.w * p.h;
        auto state = std::make_unique<State>();
        state->params = p;
        state->grid.resize(p.w, p.h, EMPTY);

        int i = 0;
        std::size_t pos = 0;
        while (i < n && pos < desc.size()) {
            char c = desc[pos++];
            if (c >= 'a' && c <= 'z') {
                int squares = c - 'a' + 1;
                while (squares--)
                    state->grid[i++] = EMPTY;
            } else if (c == '_') {
                /* do nothing */
            } else if (c > '0' && c <= '9') {
                std::size_t start = pos - 1;
                while (pos < desc.size() && desc[pos] >= '0' && desc[pos] <= '9')
                    ++pos;
                int val = std::atoi(std::string(desc.substr(start, pos - start)).c_str());
                assert(val >= 1 && val <= p.w + p.h - 1);
                state->grid[i++] = static_cast<PuzzleSize>(val);
            }
        }
        assert(i == n);
        return state;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &,
                                     const char *, const char **error) const override {
        const auto &orig = static_cast<const State &>(orig_gs);
        std::vector<SolverMove> moves;
        moves.reserve(static_cast<std::size_t>(orig.area()));

        if (!orig.solve_internal(moves, DIFF_RECURSION)) {
            if (error)
                *error = "This puzzle instance contains a contradiction";
            return std::nullopt;
        }

        std::string ret = "S";
        for (const SolverMove &m : moves) {
            ret.push_back(m.colour == M_BLACK ? 'B' : 'W');
            ret.push_back(',');
            ret += std::to_string(m.sq.r);
            ret.push_back(',');
            ret += std::to_string(m.sq.c);
        }
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.width(), h = state.height();

        int cellsize = 0;
        for (int c = 0; c < w; ++c) {
            for (int r = 0; r < h; ++r) {
                int k = state.grid[state.idx(r, c)];
                int d = 0;
                for (; k; k /= 10, ++d) {}
                cellsize = std::max(cellsize, d);
            }
        }
        ++cellsize;

        std::string gridline;
        gridline.reserve(static_cast<std::size_t>(w * cellsize + 2));
        for (int c = 0; c < w; ++c) {
            gridline.push_back('+');
            gridline.append(static_cast<std::size_t>(cellsize - 1), '-');
        }
        gridline += "+\n";

        std::string ret;
        ret.reserve(gridline.size() * static_cast<std::size_t>(2 * h + 1));

        for (int r = 0, i = 0; r < h; ++r) {
            ret += gridline;
            for (int c = 0; c < w; ++c, ++i) {
                ret.push_back('|');
                switch (state.grid[i]) {
                    case BLACK:
                        ret.append(static_cast<std::size_t>(cellsize - 1), '#');
                        break;
                    case WHITE:
                        ret.append(static_cast<std::size_t>(cellsize - 1), '.');
                        break;
                    case EMPTY:
                        ret.append(static_cast<std::size_t>(cellsize - 1), ' ');
                        break;
                    default: {
                        std::string num = std::to_string(state.grid[i]);
                        if (static_cast<int>(num.size()) < cellsize - 1)
                            ret.append(static_cast<std::size_t>(cellsize - 1 - static_cast<int>(num.size())), ' ');
                        ret += num;
                        break;
                    }
                }
            }
            ret += "|\n";
        }
        ret += gridline;
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cursor_show = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        legacy_prefs_override(*ui);
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        const auto &ui = static_cast<const UI &>(gui);
        return {
            ConfigField::choices("Mouse button order",
                                 ":Left to fill, right to dot:Left to dot, right to fill",
                                 ui.swap_buttons ? 1 : 0,
                                 "left-mouse-button", ":fill:dot"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        static_cast<UI &>(gui).swap_buttons = (cfg[PREF_MOUSE_BUTTON_ORDER].selected != 0);
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs,
                                  int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &state = static_cast<const State &>(gs);
        if (IS_CURSOR_SELECT(button)) {
            int cell = state.grid[state.idx(ui.r, ui.c)];
            if (!ui.cursor_show || cell > 0)
                return "";
            switch (cell) {
                case EMPTY:
                    return button == CURSOR_SELECT ? "Fill" : "Dot";
                case WHITE:
                    return button == CURSOR_SELECT ? "Empty" : "Fill";
                case BLACK:
                    return button == CURSOR_SELECT ? "Dot" : "Empty";
            }
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        enum Action { ACT_NONE, ACT_FORWARDS, ACT_BACKWARDS, ACT_HINT };
        int r = ui.r, c = ui.c;
        Action action = ACT_NONE;
        bool shift = (button & MOD_SHFT) != 0;
        button &= ~MOD_SHFT;

        if (IS_CURSOR_SELECT(button) && !ui.cursor_show)
            return MoveResult::none();

        if (IS_MOUSE_DOWN(button)) {
            r = ds.from_coord(y + ds.tilesize) - 1;
            c = ds.from_coord(x + ds.tilesize) - 1;
            if (state.out_of_bounds(r, c))
                return MoveResult::none();
            ui.r = r;
            ui.c = c;
            ui.cursor_show = false;
        }

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            if (ui.swap_buttons)
                button = (button == LEFT_BUTTON) ? RIGHT_BUTTON : LEFT_BUTTON;
        }

        switch (button) {
            case CURSOR_SELECT:
            case LEFT_BUTTON:
                action = ACT_BACKWARDS;
                break;
            case CURSOR_SELECT2:
            case RIGHT_BUTTON:
                action = ACT_FORWARDS;
                break;
            case 'h':
            case 'H':
                action = ACT_HINT;
                break;
            case CURSOR_UP:
            case CURSOR_DOWN:
            case CURSOR_LEFT:
            case CURSOR_RIGHT:
                if (ui.cursor_show) {
                    int i = 0;
                    while (i < 4 && kCursors[i] != button)
                        ++i;
                    assert(i < 4);
                    if (shift) {
                        int pre_r = r, pre_c = c;
                        bool do_pre = (state.grid[state.idx(r, c)] == EMPTY);

                        if (state.out_of_bounds(ui.r + kDr[i], ui.c + kDc[i])) {
                            if (do_pre)
                                return MoveResult::move("W," + std::to_string(pre_r) + "," +
                                                        std::to_string(pre_c));
                            return MoveResult::none();
                        }

                        ui.r += kDr[i];
                        ui.c += kDc[i];
                        bool do_post = (state.grid[state.idx(ui.r, ui.c)] == EMPTY);

                        if (do_pre && do_post)
                            return MoveResult::move("W," + std::to_string(pre_r) + "," +
                                                    std::to_string(pre_c) + "W," +
                                                    std::to_string(ui.r) + "," +
                                                    std::to_string(ui.c));
                        if (do_pre)
                            return MoveResult::move("W," + std::to_string(pre_r) + "," +
                                                    std::to_string(pre_c));
                        if (do_post)
                            return MoveResult::move("W," + std::to_string(ui.r) + "," +
                                                    std::to_string(ui.c));
                        return MoveResult::ui_update();
                    } else if (!state.out_of_bounds(ui.r + kDr[i], ui.c + kDc[i])) {
                        ui.r += kDr[i];
                        ui.c += kDc[i];
                    }
                } else {
                    ui.cursor_show = true;
                }
                return MoveResult::ui_update();
        }

        if (action == ACT_HINT) {
            std::vector<SolverMove> moves;
            moves.reserve(static_cast<std::size_t>(state.area()));
            if (state.solve_internal(moves, DIFF_RECURSION) && !moves.empty()) {
                const SolverMove &m = moves.front();
                std::string s;
                s.push_back(m.colour == M_BLACK ? 'B' : 'W');
                s += "," + std::to_string(m.sq.r) + "," + std::to_string(m.sq.c);
                return MoveResult::move(std::move(s));
            }
            return MoveResult::none();
        }

        int cell = state.grid[state.idx(r, c)];
        if (cell > 0)
            return MoveResult::none();

        if (action == ACT_FORWARDS) {
            switch (cell) {
                case EMPTY: return MoveResult::move("W," + std::to_string(r) + "," + std::to_string(c));
                case WHITE: return MoveResult::move("B," + std::to_string(r) + "," + std::to_string(c));
                case BLACK: return MoveResult::move("E," + std::to_string(r) + "," + std::to_string(c));
            }
        } else if (action == ACT_BACKWARDS) {
            switch (cell) {
                case BLACK: return MoveResult::move("W," + std::to_string(r) + "," + std::to_string(c));
                case WHITE: return MoveResult::move("E," + std::to_string(r) + "," + std::to_string(c));
                case EMPTY: return MoveResult::move("B," + std::to_string(r) + "," + std::to_string(c));
            }
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move_sv) const override {
        const auto &from = static_cast<const State &>(gs);
        auto ret = std::make_unique<State>(from);

        std::string mstr(move_sv);
        const char *p = mstr.c_str();

        if (*p == 'S') {
            ++p;
            ret->has_cheated = ret->was_solved = true;
        }

        while (*p) {
            char what_to_do = 0;
            int r = 0, c = 0, nchars = 0;
            if (std::sscanf(p, "%c,%d,%d%n", &what_to_do, &r, &c, &nchars) < 3)
                return nullptr;
            PuzzleSize value;
            switch (what_to_do) {
                case 'W': value = WHITE; break;
                case 'E': value = EMPTY; break;
                case 'B': value = BLACK; break;
                default: return nullptr;
            }
            if (ret->out_of_bounds(r, c))
                return nullptr;
            ret->grid[ret->idx(r, c)] = value;
            p += nchars;
        }

        if (!ret->was_solved)
            ret->was_solved = !ret->find_errors(nullptr);

        return ret;
    }

    float flash_length(const GameState &from_gs, const GameState &to_gs,
                       int, GameUI *) const override {
        const auto &from = static_cast<const State &>(from_gs);
        const auto &to = static_cast<const State &>(to_gs);
        if (!from.was_solved && to.was_solved && !to.has_cheated)
            return kFlashTime;
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cursor_show) {
            *x = ds.border() + ds.tilesize * ui.c;
            *y = ds.border() + ds.tilesize * ui.r;
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).was_solved ? +1 : 0;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *,
                      int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        x = (1 + p.w) * tilesize;
        y = (1 + p.h) * tilesize;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &,
                  int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, -1, COL_LOWLIGHT);
        ret[COL_GRID] = {0.0f, 0.0f, 0.0f};
        ret[COL_ERROR] = {1.0f, 0.0f, 0.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        DrawCell init{static_cast<PuzzleSize>(state.width() + state.height()), false, false, false};
        ds->grid.resize(state.width(), state.height(), init);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds, const GameState *oldstate,
                const GameState &gs, int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(gs);
        const auto &ui = *static_cast<const UI *>(gui);

        int w = state.width(), h = state.height(), n = state.area();
        bool flash = (static_cast<int>(flashtime * 5.0f / kFlashTime) % 2) != 0;

        std::vector<bool> errors(static_cast<std::size_t>(n), false);
        state.find_errors(&errors);

        assert(oldstate == nullptr);
        (void)oldstate;

        for (int r = 0, i = 0; r < h; ++r) {
            for (int c = 0; c < w; ++c, ++i) {
                DrawCell cell{state.grid[i], errors[i],
                              (r == ui.r && c == ui.c && ui.cursor_show), flash};
                if (cell != ds.grid[i]) {
                    draw_cell(dr, ds, r, c, cell);
                    ds.grid[i] = cell;
                }
            }
        }
    }

    void print_size(const GameParams &gp, const GameUI *ui,
                    float *x, float *y) const override {
        int print_width = 0, print_height = 0;
        compute_size(gp, 800, ui, print_width, print_height);
        *x = print_width / 100.0f;
        *y = print_height / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *,
               int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.width(), h = state.height();
        DrawState ds;
        ds.tilesize = tilesize;

        int colour;
        colour = dr.print_mono_colour( 1); assert(colour == COL_BACKGROUND);
        colour = dr.print_mono_colour( 0); assert(colour == COL_GRID);
        colour = dr.print_mono_colour( 1); assert(colour == COL_ERROR);
        colour = dr.print_mono_colour( 0); assert(colour == COL_LOWLIGHT);
        colour = dr.print_mono_colour( 0); assert(colour == NCOLOURS);
        (void)colour;

        for (int r = 0, i = 0; r < h; ++r)
            for (int c = 0; c < w; ++c, ++i)
                draw_cell(dr, ds, r, c, DrawCell{state.grid[i], false, false, false});

        dr.print_line_width( 3 * tilesize / 40);
        dr.rect_outline(ds.border(), ds.border(), w * tilesize, h * tilesize, COL_GRID);
    }
};

} // namespace puzzles::range_game

PUZZLES_REGISTER_GAME(range, puzzles::range_game::RangeGame)
