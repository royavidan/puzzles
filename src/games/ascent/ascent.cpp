/*
 * ascent.cpp: Implementation of Hidoku puzzles.
 * (C) 2015 Lennard Sprong
 * Created for Simon Tatham's Portable Puzzle Collection
 * See LICENCE for licence details
 *
 * Objective: Place each number from 1 to n once.
 * Consecutive numbers must be orthogonally or diagonally adjacent.
 *
 * This puzzle type was invented by Gyora Benedek.
 * Edges mode is an implementation of 1to25 invented by Jeff Widderich.
 */

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"
#include "matching.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstddef>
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

namespace puzzles::ascent_game {

#ifdef STANDALONE_SOLVER
bool solver_verbose = false;
#define solver_printf if (!solver_verbose) {} else std::printf
#else
#define solver_printf(...)
#endif

enum Colour {
    COL_MIDLIGHT,
    COL_LOWLIGHT,
    COL_HIGHLIGHT,
    COL_BORDER,
    COL_LINE,
    COL_IMMUTABLE,
    COL_ERROR,
    COL_CURSOR,
    COL_ARROW,
    NCOLOURS
};

using Number = int;
using Cell = int;

constexpr Number kNumberEmpty = -1;
constexpr Number kNumberWall = -2;
constexpr Number kNumberBound = -3;
constexpr Number kNumberMove = -4;
constexpr Number kNumberClear = -5;
constexpr Number kNumberFlagMove = 0x4000;
constexpr Number kNumberFlagMask = kNumberFlagMove;

constexpr bool is_obstacle(Number i) noexcept { return i <= -2; }
constexpr Number number_edge(Number n) noexcept { return -10 - n; }
constexpr bool is_number_edge(Number i) noexcept { return i <= -10; }

constexpr Cell kCellNone = -1;
constexpr Cell kCellMultiple = -2;

constexpr int kMaximumDirs = 8;
constexpr int kFlagEndpoint = 1 << kMaximumDirs;
constexpr int kFlagComplete = 1 << (kMaximumDirs + 1);
constexpr int kFlagError = 1 << (kMaximumDirs + 2);
constexpr int kFlagUser = 1 << (kMaximumDirs + 3);

constexpr int kMaxAttempts = 1000;
constexpr int kPreferredTileSize = 48;
constexpr int kPrintSquareSize = 900;
constexpr float kDragRadius = 0.6f;
constexpr float kFlashFrame = 0.03f;
constexpr int kFlashSize = 4;
constexpr float kErrorMargin = 0.1f;

constexpr char kTargetShow = 0x1;
constexpr char kTargetConnected = 0x2;

enum Difficulty {
    DIFF_EASY,
    DIFF_NORMAL,
    DIFF_TRICKY,
    DIFF_HARD,
    DIFFCOUNT
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {
    "Easy", "Normal", "Tricky", "Hard"
};
constexpr std::array<char, DIFFCOUNT> kDiffChars = {'e', 'n', 't', 'h'};
constexpr const char *kDiffConfig = ":Easy:Normal:Tricky:Hard";

enum Mode {
    MODE_ORTHOGONAL,
    MODE_RECT,
    MODE_HEXAGON,
    MODE_HONEYCOMB,
    MODE_EDGES,
    MODECOUNT
};

constexpr std::array<char, MODECOUNT> kModeChars = {'O', 'R', 'H', 'C', 'E'};
constexpr const char *kModeConfig =
    ":Rectangle (No diagonals):Rectangle:Hexagon:Honeycomb:Edges";

constexpr bool is_hexagonal(int mode) noexcept {
    return mode == MODE_HEXAGON || mode == MODE_HONEYCOMB;
}

struct BitArray {
    std::vector<unsigned char> data;

    BitArray() = default;
    explicit BitArray(int bits) : data(static_cast<std::size_t>((bits + 7) / 8), 0) {}

    void resize(int bits) {
        data.assign(static_cast<std::size_t>((bits + 7) / 8), 0);
    }

    void clear() {
        std::fill(data.begin(), data.end(), 0);
    }

    bool empty() const noexcept { return data.empty(); }

    bool get(int i) const noexcept {
        return (data[static_cast<std::size_t>(i / 8)] & (1u << (i % 8))) != 0;
    }

    void set(int i) noexcept {
        data[static_cast<std::size_t>(i / 8)] |= static_cast<unsigned char>(1u << (i % 8));
    }

    void clr(int i) noexcept {
        data[static_cast<std::size_t>(i / 8)] &= static_cast<unsigned char>(~(1u << (i % 8)));
    }
};

struct Step {
    int dx, dy;
};

struct Movement {
    int dircount;
    /* dirs[n] must be the inverse of dirs[dircount-(n+1)] */
    std::array<Step, kMaximumDirs> dirs;
};

constexpr Movement kMovementOrthogonal = {
    4, {{
        {0, -1},
        {-1, 0}, {1, 0},
        {0, 1},
    }}
};

constexpr Movement kMovementFull = {
    8, {{
        {-1, -1}, {0, -1}, {1, -1},
        {-1, 0},           {1, 0},
        {-1, 1},  {0, 1},  {1, 1},
    }}
};

/*
 * Hexagonal grids are implemented as normal square grids, but disallowing
 * movement in the top-left and bottom-right directions.
 */
constexpr Movement kMovementHex = {
    6, {{
        {0, -1}, {1, -1},
        {-1, 0},          {1, 0},
        {-1, 1}, {0, 1},
    }}
};

constexpr const Movement &movement_for_mode(int mode) noexcept {
    if (mode == MODE_ORTHOGONAL)
        return kMovementOrthogonal;
    if (is_hexagonal(mode))
        return kMovementHex;
    return kMovementFull;
}

struct Params : Cloneable<Params, GameParams> {
#ifndef PORTRAIT_SCREEN
    int w = 7;
    int h = 6;
#else
    int h = 7;
    int w = 6;
#endif
    int diff = DIFF_EASY;
    int mode = MODE_RECT;
    bool removeends = false;
    bool symmetrical = false;

    Params() = default;
#ifndef PORTRAIT_SCREEN
    Params(int a, int b, int diff_, int mode_, bool rem, bool sym)
        : w(a), h(b), diff(diff_), mode(mode_), removeends(rem), symmetrical(sym) {}
#else
    Params(int a, int b, int diff_, int mode_, bool rem, bool sym)
        : h(a), w(b), diff(diff_), mode(mode_), removeends(rem), symmetrical(sym) {}
#endif
};

struct PresetSpec {
    int a, b;
    int diff, mode;
    bool removeends, symmetrical;
};

constexpr std::array<PresetSpec, 11> kAscentPresets = {{
    {7,  6, DIFF_EASY,   MODE_RECT,  false, false},
    {7,  6, DIFF_NORMAL, MODE_RECT,  false, false},
    {7,  6, DIFF_TRICKY, MODE_RECT,  false, false},
    {7,  6, DIFF_HARD,   MODE_RECT,  false, false},
    {10, 8, DIFF_EASY,   MODE_RECT,  false, false},
    {10, 8, DIFF_NORMAL, MODE_RECT,  false, false},
    {10, 8, DIFF_TRICKY, MODE_RECT,  false, false},
    {10, 8, DIFF_HARD,   MODE_RECT,  false, false},
    {5,  5, DIFF_NORMAL, MODE_EDGES, true,  false},
    {5,  5, DIFF_TRICKY, MODE_EDGES, true,  false},
    {5,  5, DIFF_HARD,   MODE_EDGES, true,  false},
}};

constexpr std::array<PresetSpec, 6> kHoneycombPresets = {{
    {7,  6, DIFF_NORMAL, MODE_HONEYCOMB, false, false},
    {7,  6, DIFF_TRICKY, MODE_HONEYCOMB, false, false},
    {7,  6, DIFF_HARD,   MODE_HONEYCOMB, false, false},
    {10, 8, DIFF_NORMAL, MODE_HONEYCOMB, false, false},
    {10, 8, DIFF_TRICKY, MODE_HONEYCOMB, false, false},
    {10, 8, DIFF_HARD,   MODE_HONEYCOMB, false, false},
}};

constexpr std::array<PresetSpec, 6> kHexagonalPresets = {{
    {7, 7, DIFF_NORMAL, MODE_HEXAGON, false, false},
    {7, 7, DIFF_TRICKY, MODE_HEXAGON, false, false},
    {7, 7, DIFF_HARD,   MODE_HEXAGON, false, false},
    {9, 9, DIFF_NORMAL, MODE_HEXAGON, false, false},
    {9, 9, DIFF_TRICKY, MODE_HEXAGON, false, false},
    {9, 9, DIFF_HARD,   MODE_HEXAGON, false, false},
}};

constexpr std::size_t kDefaultPreset = 0;

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int mode = MODE_RECT;

    Grid2D<Number> grid;
    BitArray immutable;
    std::vector<int> path;

    Number last = 0;
    bool completed = false;
    bool cheated = false;
};

struct UI : GameUI {
    enum class CursorShow { None, Keyboard, Mouse };

    Cell held = kCellNone;
    Number select = kNumberEmpty;
    Number next_target = kNumberEmpty;
    Number prev_target = kNumberEmpty;
    char next_target_mode = 0;
    char prev_target_mode = 0;
    int dir = 0;

    std::vector<Cell> positions;
    std::vector<Number> prevhints;
    std::vector<Number> nexthints;
    int s = 1;

    CursorShow cshow = CursorShow::None;
    Cell typing_cell = kCellNone;
    Number typing_number = 0;
    int cx = 0;
    int cy = 0;

    Cell doubleclick_cell = -1;
    int dragx = -1;
    int dragy = -1;

    bool move_with_numpad = false;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    int w = 0;
    int h = 0;
    double thickness = 0.0;
    int offsetx = 0;
    int offsety = 0;

    std::vector<int> colours;
    bool redraw = true;
    std::vector<Cell> oldpositions;
    std::vector<Number> oldgrid;
    Cell oldheld = 0;
    Number old_next_target = 0;
    Number old_prev_target = 0;
    std::vector<int> oldpath;
    std::vector<int> path;
    std::vector<Number> prevhints;
    std::vector<Number> nexthints;

    ::drawing *dr_ = nullptr;
    blitter *bl = nullptr;
    bool bl_on = false;
    int blx = -1;
    int bly = -1;
    int blr = -1;

    ~DrawState() override {
        if (bl && dr_)
            blitter_free(dr_, bl);
    }
};

namespace {

/* ******************** *
 * Validation and Tools *
 * ******************** */

void ascent_grid_size(const Params &params, int &w, int &h) noexcept {
    w = params.w;
    h = params.h;

    if (params.mode == MODE_HONEYCOMB) {
        w += ((h + 1) / 2) - 1;
    } else if (params.mode == MODE_EDGES) {
        w += 2;
        h += 2;
    }
}

bool is_near(Cell a, Cell b, int w, int mode) noexcept {
    int dx = (a % w) - (b % w);
    int dy = (a / w) - (b / w);

    if (mode == MODE_ORTHOGONAL)
        return (std::abs(dx) + std::abs(dy)) == 1;

    if (is_hexagonal(mode) && dx == dy)
        return false;

    return (std::abs(dx) | std::abs(dy)) == 1;
}

bool is_edge_valid(Cell edge, Cell i, int w, int h) noexcept {
    if ((edge / w) > 0 && (edge / w) < h - 1)
        return i / w == (edge / w);

    if ((edge % w) > 0 && (edge % w) < w - 1)
        return i % w == (edge % w);

    return std::abs((i % w) - (edge % w)) == std::abs((i / w) - (edge / w));
}

bool check_completion(const Grid2D<Number> &grid, int mode) {
    int w = grid.width(), h = grid.height(), s = w * h;
    int x = -1, y = -1;
    Number last = s - 1;
    const Movement &movement = movement_for_mode(mode);

    for (int i = 0; i < s; ++i) {
        if (grid[i] == kNumberEmpty) return false;
        if (grid[i] == 0) {
            x = i % w;
            y = i / w;
        }
        if (is_obstacle(grid[i]))
            --last;
    }
    if (x == -1)
        return false;

    while (grid(x, y) != last) {
        int d = 0, x2 = -1, y2 = -1;
        for (; d < movement.dircount; ++d) {
            x2 = x + movement.dirs[d].dx;
            y2 = y + movement.dirs[d].dy;
            if (!grid.in_bounds(x2, y2))
                continue;
            if (grid(x2, y2) == grid(x, y) + 1)
                break;
        }
        if (d == movement.dircount) return false;
        x = x2;
        y = y2;
    }

    for (int gy = 0; gy < h; ++gy) {
        for (int gx = 0; gx < w; ++gx) {
            int i = gy * w + gx;
            if (!is_number_edge(grid[i]))
                continue;
            Number n = number_edge(grid[i]);
            bool found = false;
            for (int y2 = 0; y2 < h; ++y2) {
                for (int x2 = 0; x2 < w; ++x2) {
                    if (is_edge_valid(i, y2 * w + x2, w, h) && grid(x2, y2) == n)
                        found = true;
                }
            }
            if (!found) return false;
        }
    }
    return true;
}

Number ascent_follow_path(const State &state, Cell i, Cell prev, int *length) {
    int w = state.w;
    const Movement &movement = movement_for_mode(state.mode);
    Cell i2 = i;
    Cell start = prev;
    int len = 0;

    while (state.grid[i] == kNumberEmpty && i != start) {
        int dir = 0;
        for (; dir < movement.dircount; ++dir) {
            if (!(state.path[static_cast<std::size_t>(i)] & (1 << dir))) continue;
            i2 = (movement.dirs[dir].dy * w) + movement.dirs[dir].dx + i;
            if (i2 != prev) break;
        }

        if (dir == movement.dircount) {
            if (length) *length = len;
            return kNumberEmpty;
        }

        prev = i;
        i = i2;
        ++len;
        if (start == kCellNone)
            start = prev;
    }

    if (length) *length = len;
    return state.grid[i];
}

void update_path_hints(std::vector<Number> &prevhints,
                       std::vector<Number> &nexthints,
                       const State &state) {
    int s = state.w * state.h;
    std::fill(prevhints.begin(), prevhints.end(), kNumberEmpty);
    std::fill(nexthints.begin(), nexthints.end(), kNumberEmpty);
    if (state.path.empty()) return;

    for (int i = 0; i < s; ++i) {
        int p = state.path[static_cast<std::size_t>(i)];
        if (!p || state.grid[i] != kNumberEmpty || (p & kFlagComplete))
            continue;

        int len = 0;
        Number other = ascent_follow_path(state, i, kCellNone, &len);
        if (other >= 0) {
            Number hint = other - len;
            prevhints[static_cast<std::size_t>(i)] = hint >= 0 ? hint : kNumberWall;
            hint = other + len;
            nexthints[static_cast<std::size_t>(i)] = hint <= state.last ? hint : kNumberWall;
        }
    }
}

/*
 * Path generator by Steffen Bauer
 * Employing the algorithm described at:
 * http://clisby.net/projects/hamiltonian_path/
 */

void reverse_path(int i1, int i2, std::vector<Cell> &path) {
    std::reverse(path.begin() + i1, path.begin() + i2 + 1);
}

int backbite_left(Step step, int n, std::vector<Cell> &path,
                  int w, int h, const BitArray *walls) {
    int neighx = (path[0] % w) + step.dx;
    int neighy = (path[0] / w) + step.dy;
    if (neighx < 0 || neighx >= w || neighy < 0 || neighy >= h) return n;

    int neigh = neighy * w + neighx;
    if (walls && walls->get(neigh)) return n;

    for (int i = 1; i < n; ++i) {
        if (neigh == path[static_cast<std::size_t>(i)]) {
            reverse_path(0, i - 1, path);
            return n;
        }
    }

    reverse_path(0, n - 1, path);
    path[static_cast<std::size_t>(n)] = neigh;
    return n + 1;
}

int backbite_right(Step step, int n, std::vector<Cell> &path,
                   int w, int h, const BitArray *walls) {
    int neighx = (path[static_cast<std::size_t>(n - 1)] % w) + step.dx;
    int neighy = (path[static_cast<std::size_t>(n - 1)] / w) + step.dy;
    if (neighx < 0 || neighx >= w || neighy < 0 || neighy >= h) return n;

    int neigh = neighy * w + neighx;
    if (walls && walls->get(neigh)) return n;

    for (int i = n - 2; i >= 0; --i) {
        if (neigh == path[static_cast<std::size_t>(i)]) {
            reverse_path(i + 1, n - 1, path);
            return n;
        }
    }

    path[static_cast<std::size_t>(n)] = neigh;
    return n + 1;
}

int backbite(Step step, int n, std::vector<Cell> &path,
             int w, int h, Random rs, const BitArray *walls) {
    return rs.upto(2) ? backbite_left(step, n, path, w, h, walls)
                      : backbite_right(step, n, path, w, h, walls);
}

std::optional<Grid2D<Number>> generate_hamiltonian_path(int w, int h, Random rs,
                                                        const Params &params) {
    int s = w * h;
    std::vector<Cell> path(static_cast<std::size_t>(s));
    BitArray walls;
    const BitArray *walls_ptr = nullptr;
    int n = 1, attempts = 0, wallcount = 0;

    const Movement &movement = movement_for_mode(params.mode);

    if (params.mode == MODE_HEXAGON) {
        int center = h / 2;
        walls.resize(s);
        walls_ptr = &walls;
        for (int j1 = 1; j1 <= center; ++j1) {
            for (int j2 = 0; j2 < j1; ++j2) {
                int i = ((center - j1) * w) + j2;
                walls.set(i);
                walls.set(s - (i + 1));
                wallcount += 2;
            }
        }
    }
    if (params.mode == MODE_HONEYCOMB) {
        walls.resize(s);
        walls_ptr = &walls;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < y / 2; ++x) {
                walls.set(y * w + (w - x - 1));
                ++wallcount;
            }
            int extra = ((h | y) & 1) ? 0 : 1;
            for (int x = 0; x + extra < (h - y) / 2; ++x) {
                walls.set(y * w + x);
                ++wallcount;
            }
        }
    }
    if (params.mode == MODE_EDGES) {
        walls.resize(s);
        walls_ptr = &walls;
        for (int i = 0; i < w; ++i) {
            walls.set(i);
            walls.set(i + w * (h - 1));
            wallcount += 2;
        }
        for (int i = 1; i < h - 1; ++i) {
            walls.set(w * i);
            walls.set(w * i + (w - 1));
            wallcount += 2;
        }
    }

    int start = 0;
    do {
        start = static_cast<int>(rs.upto(static_cast<unsigned long>(s)));
    } while (walls_ptr && walls_ptr->get(start));
    path[0] = start;

    while (n + wallcount < s && attempts < kMaxAttempts) {
        Step step = movement.dirs[rs.upto(static_cast<unsigned long>(movement.dircount))];
        int nn = backbite(step, n, path, w, h, rs, walls_ptr);
        if (n == nn)
            ++attempts;
        else
            attempts = 0;
        n = nn;
    }

    if (n + wallcount == s) {
        Grid2D<Number> ret(w, h, -2);
        for (int i = 0; i < n; ++i)
            ret[path[static_cast<std::size_t>(i)]] = i;
        return ret;
    }
    return std::nullopt;
}

void update_positions(std::vector<Cell> &positions, const Grid2D<Number> &grid) {
    int s = grid.size();
    positions.assign(static_cast<std::size_t>(s), kCellNone);
    for (int i = 0; i < s; ++i) {
        Number n = grid[i];
        if (n < 0 || n >= s) continue;
        auto idx = static_cast<std::size_t>(n);
        positions[idx] = (positions[idx] == kCellNone ? i : kCellMultiple);
    }
}

/* ****** *
 * Solver *
 * ****** */

struct SolverScratch {
    int w = 0;
    int h = 0;
    int mode = MODE_RECT;
    const Movement *movement = nullptr;

    std::vector<Cell> positions;
    Grid2D<Number> grid;
    Number end = 0;

    BitArray marks;
    std::vector<int> path;
    bool found_endpoints = false;
    BitArray overlap;

    SolverScratch(int w_, int h_, int mode_, Number last)
        : w(w_), h(h_), mode(mode_), movement(&movement_for_mode(mode_)),
          positions(static_cast<std::size_t>(w_ * h_), kCellNone),
          grid(w_, h_, kNumberEmpty),
          end(last),
          marks(w_ * h_ * w_ * h_),
          path(static_cast<std::size_t>(w_ * h_), 0),
          overlap(w_ * h_ * 2) {}
};

int solver_place(SolverScratch &scratch, Cell pos, Number num) {
    int w = scratch.w, s = w * scratch.h;

    scratch.grid[pos] = num;
    auto nidx = static_cast<std::size_t>(num);
    scratch.positions[nidx] = (scratch.positions[nidx] == kCellNone ? pos : kCellMultiple);

    for (Cell i = 0; i < s; ++i) {
        if (i == pos) continue;
        scratch.marks.clr(i * s + num);
    }

    for (Number n = 0; n < scratch.end; ++n) {
        if (n == num) continue;
        scratch.marks.clr(pos * s + n);
    }

    solver_printf("Placing %d at %d,%d\n", num + 1, pos % w, pos / w);
    return 1;
}

int solver_single_position(SolverScratch &scratch) {
    int s = scratch.w * scratch.h;
    int ret = 0;

    for (Number n = 0; n <= scratch.end; ++n) {
        if (scratch.positions[static_cast<std::size_t>(n)] != kCellNone) continue;
        Cell found = kCellNone;
        for (Cell i = 0; i < s; ++i) {
            if (scratch.grid[i] != kNumberEmpty) continue;
            if (!scratch.marks.get(i * s + n)) continue;
            found = (found == kCellNone) ? i : kCellMultiple;
        }
        assert(found != kCellNone);
        if (found >= 0) {
            solver_printf("Single possibility for number %d\n", n + 1);
            ret += solver_place(scratch, found, n);
        }
    }
    return ret;
}

int solver_single_number(SolverScratch &scratch, bool simple) {
    int w = scratch.w, s = w * scratch.h;
    int ret = 0;

    for (Cell i = 0; i < s; ++i) {
        if (scratch.grid[i] != kNumberEmpty) continue;
        Number found = kNumberEmpty;
        for (Number n = 0; n <= scratch.end; ++n) {
            if (!scratch.marks.get(i * s + n)) continue;
            found = (found == kNumberEmpty) ? n : kNumberWall;
        }
        assert(found != kNumberEmpty);
        if (found >= 0) {
            if (simple &&
                (found == 0 || scratch.positions[static_cast<std::size_t>(found - 1)] == -1) &&
                (found == scratch.end || scratch.positions[static_cast<std::size_t>(found + 1)] == -1)) {
                solver_printf("Ignoring possibility %d for cell %d,%d\n", found + 1, i % w, i / w);
                continue;
            }
            solver_printf("Single possibility for cell %d,%d\n", i % w, i / w);
            ret += solver_place(scratch, i, found);
        }
    }
    return ret;
}

int solver_near(SolverScratch &scratch, Cell near, Number num, int distance) {
    int w = scratch.w, s = scratch.h * w;
    int ret = 0;
    assert(num >= 0 && num < s);

    for (Cell i = 0; i < s; ++i) {
        if (!scratch.marks.get(i * s + num)) continue;
        int hdist = (i % w) - (near % w);
        int vdist = (i / w) - (near / w);
        if (scratch.mode == MODE_ORTHOGONAL ||
            (is_hexagonal(scratch.mode) && ((hdist < 0 && vdist < 0) || (hdist > 0 && vdist > 0)))) {
            if (std::abs(hdist) + std::abs(vdist) <= distance) continue;
        } else {
            if (std::max(std::abs(hdist), std::abs(vdist)) <= distance) continue;
        }
        scratch.marks.clr(i * s + num);
        ++ret;
    }

    if (ret) {
        solver_printf("Removed %d mark%s of %d for being too far away from %d,%d (%d)\n",
                      ret, ret != 1 ? "s" : "", num + 1, near % w, near / w, scratch.grid[near] + 1);
    }
    return ret;
}

int solver_proximity_simple(SolverScratch &scratch) {
    Number end = scratch.end;
    int ret = 0;

    for (Number n = 0; n <= end; ++n) {
        Cell i = scratch.positions[static_cast<std::size_t>(n)];
        if (i < 0) continue;

        if (n > 0 && scratch.positions[static_cast<std::size_t>(n - 1)] == kCellNone)
            ret += solver_near(scratch, i, n - 1, 1);
        if (n < end - 1 && scratch.positions[static_cast<std::size_t>(n + 1)] == kCellNone)
            ret += solver_near(scratch, i, n + 1, 1);
    }
    return ret;
}

int solver_proximity_full(SolverScratch &scratch) {
    Number end = scratch.end;
    int ret = 0;

    for (Number n = 0; n <= end; ++n) {
        Cell i = scratch.positions[static_cast<std::size_t>(n)];
        if (i < 0) continue;

        Number n2 = n - 1;
        while (n2 >= 0 && scratch.positions[static_cast<std::size_t>(n2)] == kCellNone) {
            ret += solver_near(scratch, i, n2, std::abs(n - n2));
            --n2;
        }
        n2 = n + 1;
        while (n2 <= end - 1 && scratch.positions[static_cast<std::size_t>(n2)] == kCellNone) {
            ret += solver_near(scratch, i, n2, std::abs(n - n2));
            ++n2;
        }
    }
    return ret;
}

int ascent_find_direction(Cell i1, Cell i2, int w, const Movement &movement) noexcept {
    for (int dir = 0; dir < movement.dircount; ++dir) {
        if (i2 - i1 == (movement.dirs[dir].dy * w + movement.dirs[dir].dx))
            return dir;
    }
    return -1;
}

#ifdef STANDALONE_SOLVER
void solver_debug_path(const SolverScratch &scratch) {
    if (!solver_verbose || scratch.movement->dircount != 8) return;

    int w = scratch.w, h = scratch.h;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int p = scratch.path[static_cast<std::size_t>(y * w + x)];
            std::printf("%c%c%c", (p & 1) ? '\\' : ' ', (p & 2) ? '|' : ' ', (p & 4) ? '/' : ' ');
        }
        std::printf("\n");
        for (int x = 0; x < w; ++x) {
            int p = scratch.path[static_cast<std::size_t>(y * w + x)];
            char c = ((p & kFlagEndpoint) && (p & kFlagComplete)) ? '#'
                   : (p & kFlagEndpoint) ? 'O'
                   : (p & kFlagComplete) ? 'X' : '*';
            std::printf("%c%c%c", (p & 8) ? '-' : ' ', c, (p & 16) ? '-' : ' ');
        }
        std::printf("\n");
        for (int x = 0; x < w; ++x) {
            int p = scratch.path[static_cast<std::size_t>(y * w + x)];
            std::printf("%c%c%c", (p & 32) ? '/' : ' ', (p & 64) ? '|' : ' ', (p & 128) ? '\\' : ' ');
        }
        std::printf("\n");
    }
}
#else
inline void solver_debug_path(const SolverScratch &) {}
#endif

void solver_initialize_path(SolverScratch &scratch) {
    int w = scratch.w, h = scratch.h;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int mask = kFlagEndpoint;
            for (int dir = 0; dir < scratch.movement->dircount; ++dir) {
                int x2 = x + scratch.movement->dirs[dir].dx;
                int y2 = y + scratch.movement->dirs[dir].dy;
                if (x2 < 0 || x2 >= w || y2 < 0 || y2 >= h)
                    continue;
                mask |= (1 << dir);
            }
            scratch.path[static_cast<std::size_t>(y * w + x)] = mask;
        }
    }
    solver_debug_path(scratch);
}

int solver_update_path(SolverScratch &scratch) {
    int w = scratch.w, h = scratch.h, s = w * h;
    Number end = scratch.end;
    int ret = 0;

    Cell ib = scratch.positions[0];
    Cell ic = scratch.positions[static_cast<std::size_t>(end)];
    if (!scratch.found_endpoints && ib != kCellNone && ic != kCellNone) {
        scratch.found_endpoints = true;
        ++ret;
        for (Cell i = 0; i < s; ++i) {
            if (i == ib || i == ic) continue;
            scratch.path[static_cast<std::size_t>(i)] &= ~kFlagEndpoint;
        }
    }

    Cell i = scratch.positions[1];
    if (i != kCellNone && ib != kCellNone &&
        !(scratch.path[static_cast<std::size_t>(ib)] & kFlagComplete)) {
        scratch.path[static_cast<std::size_t>(ib)] =
            (1 << ascent_find_direction(ib, i, w, *scratch.movement)) | kFlagEndpoint;
    }

    i = scratch.positions[static_cast<std::size_t>(end - 1)];
    if (i != kCellNone && ic != kCellNone &&
        !(scratch.path[static_cast<std::size_t>(ic)] & kFlagComplete)) {
        scratch.path[static_cast<std::size_t>(ic)] =
            (1 << ascent_find_direction(ic, i, w, *scratch.movement)) | kFlagEndpoint;
    }

    for (Number n = 1; n <= end - 1; ++n) {
        i = scratch.positions[static_cast<std::size_t>(n)];
        if (i == kCellNone || (scratch.path[static_cast<std::size_t>(i)] & kFlagComplete))
            continue;

        ib = scratch.positions[static_cast<std::size_t>(n - 1)];
        ic = scratch.positions[static_cast<std::size_t>(n + 1)];
        if (ib == kCellNone || ic == kCellNone) continue;

        scratch.path[static_cast<std::size_t>(i)] =
            (1 << ascent_find_direction(i, ib, w, *scratch.movement)) |
            (1 << ascent_find_direction(i, ic, w, *scratch.movement));
    }

    for (Cell c = 0; c < s; ++c) {
        if (scratch.path[static_cast<std::size_t>(c)] & kFlagComplete) continue;
        int count = 0;
        for (int dir = 0; dir <= kMaximumDirs; ++dir) {
            if (scratch.path[static_cast<std::size_t>(c)] & (1 << dir))
                ++count;
        }

        if (count == 2) {
            scratch.path[static_cast<std::size_t>(c)] |= kFlagComplete;
            solver_printf("Completed path segment at %d,%d\n", c % w, c / w);
            ++ret;
            for (int dir = 0; dir < scratch.movement->dircount; ++dir) {
                if (scratch.path[static_cast<std::size_t>(c)] & (1 << dir)) continue;
                int x = (c % w) + scratch.movement->dirs[dir].dx;
                int y = (c / w) + scratch.movement->dirs[dir].dy;
                if (x < 0 || y < 0 || x >= w || y >= h) continue;
                scratch.path[static_cast<std::size_t>(y * w + x)] &=
                    ~(1 << (scratch.movement->dircount - (dir + 1)));
            }
        }
    }

    if (ret)
        solver_debug_path(scratch);
    return ret;
}

int solver_remove_endpoints(SolverScratch &scratch) {
    if (scratch.found_endpoints) return 0;
    int w = scratch.w, s = w * scratch.h;
    Number end = scratch.end;
    int ret = 0;

    for (Cell i = 0; i < s; ++i) {
        if (scratch.path[static_cast<std::size_t>(i)] & kFlagEndpoint) {
            if (scratch.marks.get(i * s) || scratch.marks.get(i * s + end))
                continue;
            scratch.path[static_cast<std::size_t>(i)] &= ~kFlagEndpoint;
            solver_printf("Remove possible endpoint at %d,%d\n", i % w, i / w);
            ++ret;
        } else {
            if (scratch.marks.get(i * s)) {
                scratch.marks.clr(i * s);
                solver_printf("Clear mark for 1 on middle %d,%d\n", i % w, i / w);
                ++ret;
            }
            if (scratch.marks.get(i * s + end)) {
                scratch.marks.clr(i * s + end);
                solver_printf("Clear mark for %d on middle %d,%d\n", end + 1, i % w, i / w);
                ++ret;
            }
        }
    }
    return ret;
}

int solver_adjacent_path(SolverScratch &scratch) {
    int w = scratch.w, s = w * scratch.h;
    int ret = 0;

    for (Cell i = 0; i < s; ++i) {
        int pi = scratch.path[static_cast<std::size_t>(i)];
        if ((pi & kFlagComplete) && scratch.grid[i] == kNumberEmpty) {
            solver_printf("Found an unfilled %s at %d,%d",
                          (pi & kFlagEndpoint) ? "endpoint" : "path segment", i % w, i / w);

            for (int dir = 0; dir < scratch.movement->dircount; ++dir) {
                if (!(pi & (1 << dir))) continue;
                Cell i2 = scratch.movement->dirs[dir].dy * w + scratch.movement->dirs[dir].dx + i;
                Number n1 = scratch.grid[i2];
                if (n1 >= 0) {
                    solver_printf(" connected to %d", n1 + 1);
                    for (Number n = 0; n <= scratch.end; ++n) {
                        if (std::abs(n - n1) == 1) continue;
                        if (!scratch.marks.get(i * s + n)) continue;
                        scratch.marks.clr(i * s + n);
                        solver_printf("\nClear mark for %d", n + 1);
                        ++ret;
                    }
                }
            }

            if (pi & kFlagEndpoint) {
                for (Number n = 1; n < scratch.end; ++n) {
                    if (!scratch.marks.get(i * s + n)) continue;
                    scratch.marks.clr(i * s + n);
                    solver_printf("\nClear mark for %d on endpoint", n + 1);
                    ++ret;
                }
            }
            solver_printf("\n");
        }
    }
    return ret;
}

int solver_remove_path(SolverScratch &scratch) {
    int w = scratch.w, s = w * scratch.h;
    int ret = 0;

    for (Cell i1 = 0; i1 < s; ++i1) {
        if (scratch.path[static_cast<std::size_t>(i1)] & kFlagComplete) continue;
        Number n1 = scratch.grid[i1];
        if (n1 < 0) continue;
        for (int dir = 0; dir < scratch.movement->dircount; ++dir) {
            if (!(scratch.path[static_cast<std::size_t>(i1)] & (1 << dir))) continue;
            Cell i2 = scratch.movement->dirs[dir].dy * w + scratch.movement->dirs[dir].dx + i1;
            Number n2 = scratch.grid[i2];
            if (n2 >= 0 && std::abs(n1 - n2) != 1) {
                solver_printf("Disconnect %d,%d (%d) and %d,%d (%d)\n",
                              i1 % w, i1 / w, n1 + 1, i2 % w, i2 / w, n2 + 1);
                scratch.path[static_cast<std::size_t>(i1)] &= ~(1 << dir);
                scratch.path[static_cast<std::size_t>(i2)] &=
                    ~(1 << (scratch.movement->dircount - (dir + 1)));
                ++ret;
            }
        }
    }

    if (ret)
        solver_debug_path(scratch);
    return ret;
}

int solver_remove_blocks(SolverScratch &scratch) {
    int w = scratch.w, s = w * scratch.h;
    int ret = 0;
    for (Cell i1 = 0; i1 < s; ++i1) {
        if (!is_obstacle(scratch.grid[i1])) continue;
        for (int dir = 0; dir < scratch.movement->dircount; ++dir) {
            if (!(scratch.path[static_cast<std::size_t>(i1)] & (1 << dir))) continue;
            Cell i2 = scratch.movement->dirs[dir].dy * w + scratch.movement->dirs[dir].dx + i1;
            solver_printf("Disconnect block %d,%d from %d,%d\n", i1 % w, i1 / w, i2 % w, i2 / w);
            scratch.path[static_cast<std::size_t>(i2)] &=
                ~(1 << (scratch.movement->dircount - (dir + 1)));
            ++ret;
        }
        scratch.path[static_cast<std::size_t>(i1)] = 0;
    }

    if (ret)
        solver_debug_path(scratch);
    return ret;
}

int solver_overlap(SolverScratch &scratch) {
    int ret = 0;
    int w = scratch.w, s = w * scratch.h;

    for (Number n = 0; n < scratch.end; ++n) {
        if (scratch.positions[static_cast<std::size_t>(n)] != kCellNone)
            continue;

        scratch.overlap.clear();

        if (n > 0) {
            for (Cell i1 = 0; i1 < s; ++i1) {
                if (scratch.marks.get(i1 * s + (n - 1))) {
                    for (Cell i2 = 0; i2 < s; ++i2) {
                        if (is_near(i1, i2, w, scratch.mode))
                            scratch.overlap.set(i2);
                    }
                }
            }
        }

        if (n < scratch.end - 1) {
            for (Cell i1 = 0; i1 < s; ++i1) {
                if (scratch.marks.get(i1 * s + (n + 1))) {
                    for (Cell i2 = 0; i2 < s; ++i2) {
                        if (is_near(i1, i2, w, scratch.mode))
                            scratch.overlap.set(i2 + s);
                    }
                }
            }
        }

        for (Cell i1 = 0; i1 < s; ++i1) {
            if (!scratch.marks.get(i1 * s + n))
                continue;
            if ((n == 0 || scratch.overlap.get(i1)) &&
                (n == scratch.end - 1 || scratch.overlap.get(i1 + s)))
                continue;

            solver_printf("Rule out %d at %d,%d for not being near marks of adjacent numbers\n",
                          n + 1, i1 % w, i1 / w);
            scratch.marks.clr(i1 * s + n);
            ++ret;
        }
    }
    return ret;
}

void solver_edges(SolverScratch &scratch) {
    int w = scratch.w, h = scratch.h, s = w * h;
    for (Cell i1 = 0; i1 < s; ++i1) {
        if (!is_number_edge(scratch.grid[i1]))
            continue;
        Number n = number_edge(scratch.grid[i1]);
        for (Cell i2 = 0; i2 < s; ++i2) {
            if (scratch.marks.get(i2 * s + n) && !is_edge_valid(i1, i2, w, h))
                scratch.marks.clr(i2 * s + n);
        }
    }
}

void ascent_solve(const Grid2D<Number> &puzzle, int diff, SolverScratch &scratch) {
    int s = scratch.w * scratch.h;
    if (&puzzle != &scratch.grid)
        scratch.grid = puzzle;
    update_positions(scratch.positions, scratch.grid);
    scratch.marks.clear();
    scratch.found_endpoints = false;

    for (Number n = 0; n < s; ++n) {
        Cell i = scratch.positions[static_cast<std::size_t>(n)];
        if (i >= 0) {
            scratch.marks.set(i * s + n);
            continue;
        }
        for (Cell c = 0; c < s; ++c) {
            if (scratch.grid[c] == kNumberEmpty)
                scratch.marks.set(c * s + n);
        }
    }

    solver_edges(scratch);
    solver_initialize_path(scratch);
    solver_remove_blocks(scratch);

    while (true) {
        if (solver_single_position(scratch))
            continue;
        if (solver_proximity_simple(scratch))
            continue;
        if (diff < DIFF_NORMAL) break;

        if (solver_update_path(scratch))
            continue;
        if (solver_adjacent_path(scratch))
            continue;
        if (solver_remove_endpoints(scratch))
            continue;
        if (solver_remove_path(scratch))
            continue;
        if (solver_proximity_full(scratch))
            continue;

        if ((diff >= DIFF_HARD || scratch.mode == MODE_EDGES) && solver_overlap(scratch))
            continue;
        if (diff < DIFF_TRICKY) break;

        if (diff < DIFF_HARD && solver_single_number(scratch, true))
            continue;
        if (diff < DIFF_HARD) break;

        if (solver_single_number(scratch, false))
            continue;
        break;
    }
}

/* **************** *
 * Puzzle Generator *
 * **************** */

bool ascent_add_edges(SolverScratch &scratch, Grid2D<Number> &grid,
                      const Params &params, Random rs) {
    int attempts = 0;
    int w = scratch.w, h = scratch.h;
    int aw = w - 2, ah = h - 2;
    int inner = aw * ah;

    std::vector<int> adjdata(static_cast<std::size_t>((inner * 4) + (std::min(aw, ah) * 4)));
    std::vector<int *> adjlists(static_cast<std::size_t>(inner));
    std::vector<int> adjsizes(static_cast<std::size_t>(inner));
    std::vector<int> match(static_cast<std::size_t>(inner));
    std::vector<unsigned char> mscratch(matching_scratch_size(inner, w * h));
    int p = 0;

    for (int i = 0; i < inner; ++i) {
        adjlists[static_cast<std::size_t>(i)] = &adjdata[static_cast<std::size_t>(p)];
        int x = i % aw + 1;
        int y = i / aw + 1;
        int count = 0;

        if (!params.removeends && grid(x, y) == 0) {
            adjsizes[static_cast<std::size_t>(i)] = 0;
            continue;
        }

        for (int j = 0; j < w * h; ++j) {
            int x2 = j % w;
            int y2 = j / w;
            if ((x2 == 0 || x2 == w - 1 || y2 == 0 || y2 == h - 1) &&
                is_edge_valid(j, y * w + x, w, h)) {
                adjdata[static_cast<std::size_t>(p++)] = j;
                ++count;
            }
        }
        adjsizes[static_cast<std::size_t>(i)] = count;
    }

    while (attempts < kMaxAttempts) {
        int total = matching_with_scratch(mscratch.data(), inner, w * h,
                                          adjlists.data(), adjsizes.data(),
                                          rs.raw(), match.data(), nullptr);
        assert(total > 0);
        (void)total;

        scratch.grid = grid;
        for (int i = 0; i < inner; ++i) {
            if (match[static_cast<std::size_t>(i)] == -1)
                continue;
            int x = i % aw + 1;
            int y = i / aw + 1;
            scratch.grid[match[static_cast<std::size_t>(i)]] = number_edge(grid(x, y));
            scratch.grid(x, y) = kNumberEmpty;
        }

        ascent_solve(scratch.grid, params.diff, scratch);
        if (check_completion(scratch.grid, params.mode))
            break;

        ++attempts;
    }

    grid = scratch.grid;
    for (int i = 0; i < inner; ++i) {
        if (match[static_cast<std::size_t>(i)] == -1)
            continue;
        int x = i % aw + 1;
        int y = i / aw + 1;
        grid(x, y) = kNumberEmpty;
    }

    return attempts < kMaxAttempts;
}

bool ascent_remove_numbers(SolverScratch &scratch, Grid2D<Number> &grid,
                           const Params &params, Random rs) {
    int s = scratch.w * scratch.h;
    std::vector<Cell> spaces(static_cast<std::size_t>(s));
    for (int j = 0; j < s; ++j)
        spaces[static_cast<std::size_t>(j)] = j;

    rs.shuffle(std::span<Cell>(spaces));
    for (int j = 0; j < s; ++j) {
        Cell i1 = spaces[static_cast<std::size_t>(j)];
        Cell i2 = s - (i1 + 1);
        Number temp1 = grid[i1];
        Number temp2 = grid[i2];
        if (temp1 < 0) continue;
        if (params.symmetrical && temp2 < 0) continue;
        if (!params.removeends && (temp1 == 0 || temp1 == scratch.end)) continue;
        if (!params.removeends && params.symmetrical &&
            (temp2 == 0 || temp2 == scratch.end)) continue;

        grid[i1] = kNumberEmpty;
        if (params.symmetrical)
            grid[i2] = kNumberEmpty;

        ascent_solve(grid, params.diff, scratch);

        if (!check_completion(scratch.grid, params.mode)) {
            if (params.symmetrical)
                grid[i2] = temp2;
            grid[i1] = temp1;
        }
    }
    return true;
}

/* ************** *
 * UI & Path Ops  *
 * ************** */

void encode_ui_item(const std::vector<int> &arr, std::string &out) {
    int s = static_cast<int>(arr.size());
    int run = 0;
    for (int i = 0; i < s; ++i) {
        if (arr[static_cast<std::size_t>(i)] != -1) {
            if (i != 0)
                out.push_back(run ? static_cast<char>('a' + run - 1) : '_');
            if (arr[static_cast<std::size_t>(i)] == -2)
                out.push_back('-');
            else
                out += std::to_string(arr[static_cast<std::size_t>(i)]);
            run = 0;
        } else {
            if (run == 26) {
                out.push_back(static_cast<char>(('a' - 1) + run));
                run = 0;
            }
            ++run;
        }
    }
    if (run)
        out.push_back(static_cast<char>('a' + run - 1));
}

std::size_t decode_ui_item(std::vector<int> &arr, char stop,
                           std::string_view sv, std::size_t pos) {
    int s = static_cast<int>(arr.size());
    int i = 0;
    while (pos < sv.size() && sv[pos] != stop && i < s) {
        char ch = sv[pos];
        if (std::isdigit(static_cast<unsigned char>(ch))) {
            int val = 0;
            while (pos < sv.size() && std::isdigit(static_cast<unsigned char>(sv[pos]))) {
                val = val * 10 + (sv[pos] - '0');
                ++pos;
            }
            arr[static_cast<std::size_t>(i)] = (val >= s) ? -2 : val;
            ++i;
        } else if (ch == '-') {
            arr[static_cast<std::size_t>(i)] = -2;
            ++i;
            ++pos;
        } else if (ch >= 'a' && ch <= 'z') {
            i += (ch - 'a') + 1;
            ++pos;
        } else {
            ++pos;
        }
    }
    return pos;
}

void ui_clear(UI &ui) {
    ui.held = kCellNone;
    ui.select = ui.next_target = ui.prev_target = kNumberEmpty;
    ui.next_target_mode = ui.prev_target_mode = 0;
    ui.dir = 0;
}

void ui_seek(UI &ui, const State &state) {
    Number start;
    if (ui.held < 0)
        start = kNumberEmpty;
    else if (ui.nexthints[static_cast<std::size_t>(ui.held)] != kNumberEmpty)
        start = ascent_follow_path(state, ui.held, kCellNone, nullptr);
    else
        start = state.grid[ui.held];

    ui.next_target_mode = ui.prev_target_mode = 0;

    if (start < 0) {
        ui.select = kNumberEmpty;
        ui.next_target = kNumberEmpty;
        ui.prev_target = kNumberEmpty;
    } else {
        Number n = start;
        bool hasnext = (n == state.last) || (ui.positions[static_cast<std::size_t>(n + 1)] != kCellNone);
        bool hasprev = (n == 0) || (ui.positions[static_cast<std::size_t>(n - 1)] != kCellNone);
        ui.dir = (n < 0 || (hasnext && hasprev)) ? 0
               : hasnext ? -1
               : hasprev ? +1 : 0;
        ui.select = start + ui.dir;

        n = start;
        do {
            ++n;
        } while (n + 1 <= state.last && ui.positions[static_cast<std::size_t>(n)] == kCellNone);
        ui.next_target = n;

        n = start;
        do {
            --n;
        } while (n - 1 >= 0 && ui.positions[static_cast<std::size_t>(n)] == kCellNone);
        ui.prev_target = n;

        hasprev = (start == 0) || (std::abs(ui.prev_target - start) == 1);
        hasnext = (start == state.last) || (std::abs(ui.next_target - start) == 1);

        if (!hasnext || hasprev)
            ui.next_target_mode |= kTargetShow;
        if (!hasprev || hasnext)
            ui.prev_target_mode |= kTargetShow;
        if (hasnext && hasprev) {
            ui.next_target_mode |= kTargetConnected;
            ui.prev_target_mode |= kTargetConnected;
        }

        if (hasnext) {
            while (ui.next_target + 1 <= state.last &&
                   ui.positions[static_cast<std::size_t>(ui.next_target + 1)] != kCellNone)
                ++ui.next_target;
            if (ui.next_target == state.last)
                ui.next_target_mode &= ~kTargetShow;
        }
        if (hasprev) {
            while (ui.prev_target - 1 >= 0 &&
                   ui.positions[static_cast<std::size_t>(ui.prev_target - 1)] != kCellNone)
                --ui.prev_target;
            if (ui.prev_target == 0)
                ui.prev_target_mode &= ~kTargetShow;
        }

        if (ui.next_target > state.last)
            ui.next_target = kNumberEmpty;
    }
}

void ui_backtrack(UI &ui, const State &state) {
    Number n = ui.select;
    if (!ui.dir || n < 0) {
        Cell i = ui.held;
        int path = (!state.path.empty() && i >= 0) ? state.path[static_cast<std::size_t>(i)] : 0;

        if (path && state.grid[i] == kCellNone) {
            const Movement &movement = movement_for_mode(state.mode);
            int w = state.w;
            n = 0;
            for (int dir = 0; dir < movement.dircount && !n; ++dir) {
                if (!(path & (1 << dir))) continue;
                Cell i2 = (movement.dirs[dir].dy * w) + movement.dirs[dir].dx + i;
                n = ascent_follow_path(state, i2, i, nullptr);
            }
        }

        ui.select = n;
        ui.dir = 0;
        ui_seek(ui, state);
        return;
    }

    do {
        n -= ui.dir;
        ui.held = ui.positions[static_cast<std::size_t>(n)];
    } while (ui.dir && n > 0 && n < state.last && ui.held == kCellNone);

    ui.select = n + ui.dir;
    ui_seek(ui, state);
}

int ascent_count_segments(const State &ret, Cell i) {
    const Movement &movement = movement_for_mode(ret.mode);
    int segments = 0;
    int w = ret.w, s = w * ret.h;
    Number n = ret.grid[i];

    if (is_obstacle(n))
        return 2;

    if (n == 0 || n == ret.last)
        ++segments;

    for (int dir = 0; dir < movement.dircount; ++dir) {
        if (!ret.path.empty() && (ret.path[static_cast<std::size_t>(i)] & (1 << dir))) {
            Cell j = i + (w * movement.dirs[dir].dy) + movement.dirs[dir].dx;
            Number n2 = ret.grid[j];
            if (n < 0 || n2 < 0 || std::abs(n - n2) != 1)
                ++segments;
        }
    }

    if (n >= 0) {
        for (Cell j = 0; j < s; ++j) {
            if (n > 0 && ret.grid[j] == n - 1)
                ++segments;
            if (ret.grid[j] == n + 1)
                ++segments;
        }
    }

    return segments;
}

bool ascent_validate_path_move(Cell i, const State &state, const UI &ui) {
    if (ui.held < 0 || ui.held == i)
        return false;

    int w = state.w;
    Number start = ui.held >= 0 ? state.grid[ui.held] : kNumberEmpty;
    Number n = state.grid[i];

    if (!is_near(ui.held, i, w, state.mode))
        return false;

    const Movement &movement = movement_for_mode(state.mode);
    int dir1 = ascent_find_direction(ui.held, i, w, movement);
    int dir2 = ascent_find_direction(i, ui.held, w, movement);

    if (state.grid[i] >= 0 && start >= 0)
        return false;

    if (ascent_count_segments(state, ui.held) == 2 &&
        (state.path.empty() || !(state.path[static_cast<std::size_t>(ui.held)] & (1 << dir1))))
        return false;
    if (ascent_count_segments(state, i) == 2 &&
        (state.path.empty() || !(state.path[static_cast<std::size_t>(i)] & (1 << dir2))))
        return false;

    if (!state.path.empty() && !(state.path[static_cast<std::size_t>(i)] & (1 << dir2))) {
        auto ui_i = static_cast<std::size_t>(i);
        auto ui_h = static_cast<std::size_t>(ui.held);

        if (start >= 0 && ui.nexthints[ui_i] != kNumberEmpty &&
            ui.nexthints[ui_i] - start != -1 &&
            ui.prevhints[ui_i] - start != +1)
            return false;

        if (n >= 0 && ui.nexthints[ui_h] != kNumberEmpty &&
            ui.nexthints[ui_h] - n != -1 &&
            ui.prevhints[ui_h] - n != +1)
            return false;

        if (ui.nexthints[ui_i] != kNumberEmpty && ui.nexthints[ui_h] != kNumberEmpty &&
            ui.nexthints[ui_h] - ui.prevhints[ui_i] != -1 &&
            ui.prevhints[ui_h] - ui.nexthints[ui_i] != +1)
            return false;
    }

    return true;
}

std::optional<std::string> ascent_mouse_click(const State &state, UI &ui,
                                              int gx, int gy, int button, bool keyboard) {
    int w = state.w, h = state.h;
    Cell i = gy * w + gx;
    Number n = state.grid[i];
    Number start = ui.held >= 0 ? state.grid[ui.held] : kNumberEmpty;

    switch (button) {
    case LEFT_BUTTON:
        ui.doubleclick_cell = (ui.held == i) ? i : -1;

        if (is_number_edge(n) &&
            ui.positions[static_cast<std::size_t>(number_edge(n))] == kCellNone) {
            ui.held = i;
            ui.next_target = ui.prev_target = kNumberEmpty;
            ui.select = n;
            ui.dir = 0;
            return std::nullopt;
        }
        if (is_obstacle(n)) {
            ui_clear(ui);
            return std::nullopt;
        }
        if (n >= 0) {
            if (keyboard && ascent_validate_path_move(i, state, ui)) {
                std::string m = "L" + std::to_string(i) + "," + std::to_string(ui.held);
                ui.held = i;
                return m;
            }
            ui.held = i;
            ui_seek(ui, state);
            return std::nullopt;
        }
        if (n == kNumberEmpty && is_number_edge(ui.select) &&
            is_edge_valid(ui.held, i, w, h)) {
            n = number_edge(ui.select);
            std::string m = "P" + std::to_string(i) + "," + std::to_string(n);
            ui.held = i;
            ui_seek(ui, state);
            return m;
        }
        [[fallthrough]];
    case LEFT_DRAG:
        if (ui.doubleclick_cell != i)
            ui.doubleclick_cell = -1;

        if (is_number_edge(ui.select) && button == LEFT_DRAG) {
            ui.dragx = gx;
            ui.dragy = gy;
            if (ui.held % w > 0 && ui.held % w < w - 1)
                ui.dragx = -1;
            if (ui.held / w > 0 && ui.held / w < h - 1)
                ui.dragy = -1;
            return std::nullopt;
        }
        if (n >= 0 && ui.held >= 0 && start >= 0 &&
            ((n > start && (ui.next_target_mode & kTargetConnected) && n <= ui.next_target) ||
             (n < start && (ui.prev_target_mode & kTargetConnected) && n >= ui.prev_target))) {
            ui.held = i;
            ui_seek(ui, state);
            ui.cshow = UI::CursorShow::None;
            return std::nullopt;
        }
        if (n == kNumberEmpty && ui.held >= kCellNone && ui.select >= 0 &&
            ui.positions[static_cast<std::size_t>(ui.select)] == kCellNone &&
            is_near(ui.held, i, w, state.mode) &&
            !(ui.nexthints[static_cast<std::size_t>(i)] != kNumberEmpty &&
              ui.nexthints[static_cast<std::size_t>(i)] != ui.select &&
              ui.prevhints[static_cast<std::size_t>(i)] != ui.select)) {
            if (!state.path.empty() && (state.path[static_cast<std::size_t>(i)] & kFlagComplete))
                return std::nullopt;

            std::string m = "P" + std::to_string(i) + "," + std::to_string(ui.select);
            ui.held = i;
            ui_seek(ui, state);
            if (!keyboard)
                ui.cshow = UI::CursorShow::None;
            return m;
        } else if (keyboard && !ui.dir && ascent_validate_path_move(i, state, ui)) {
            std::string m = "L" + std::to_string(i) + "," + std::to_string(ui.held);
            ui.held = i;
            return m;
        } else if (n == kNumberEmpty && button == LEFT_BUTTON) {
            ui_clear(ui);
            ui.cx = i % w;
            ui.cy = i / w;
            ui.cshow = keyboard ? UI::CursorShow::Keyboard : UI::CursorShow::Mouse;

            ui.held = i;
            ui.select = kNumberEmpty;
            ui.dir = 0;
            ui_backtrack(ui, state);
            return std::nullopt;
        } else if (!ui.dir && ascent_validate_path_move(i, state, ui)) {
            std::string m = "L" + std::to_string(i) + "," + std::to_string(ui.held);
            ui.held = i;
            ui.cshow = UI::CursorShow::None;
            return m;
        }
        break;
    case LEFT_RELEASE:
        ui.dragx = ui.dragy = -1;
        if (ui.doubleclick_cell == i) {
            ui_clear(ui);
            if (ui.cshow == UI::CursorShow::Mouse)
                ui.cshow = UI::CursorShow::None;
        } else if (n == kNumberEmpty && is_number_edge(ui.select) &&
                   is_edge_valid(ui.held, i, w, h)) {
            std::string m = "P" + std::to_string(i) + "," + std::to_string(number_edge(ui.select));
            ui_clear(ui);
            return m;
        }
        break;
    case MIDDLE_BUTTON:
    case RIGHT_BUTTON:
        if (n == kNumberEmpty || state.immutable.get(i))
            ui_clear(ui);
        [[fallthrough]];
    case MIDDLE_DRAG:
    case RIGHT_DRAG:
        if (ui.typing_cell == kCellNone && !state.immutable.get(i) &&
            (n != kNumberEmpty || (!state.path.empty() && state.path[static_cast<std::size_t>(i)]))) {
            return "C" + std::to_string(i);
        }
        break;
    }

    return std::nullopt;
}

bool ascent_modify_path(State &ret, char move, Cell i, Cell i2) {
    const Movement &movement = movement_for_mode(ret.mode);
    int dir = ascent_find_direction(i, i2, ret.w, movement);
    if (dir == -1)
        return false;

    auto idx = static_cast<std::size_t>(i);
    if (move == 'L' && !(ret.path[idx] & (1 << dir)))
        ret.path[idx] |= (1 << dir);
    else
        ret.path[idx] &= ~(1 << dir);

    int segments = ascent_count_segments(ret, i);
    if (segments == 2)
        ret.path[idx] |= kFlagComplete;
    else
        ret.path[idx] &= ~kFlagComplete;

    return true;
}

void ascent_clean_path(State &state) {
    int w = state.w, s = w * state.h;
    const Movement &movement = movement_for_mode(state.mode);
    for (Cell i = 0; i < s; ++i) {
        if (state.grid[i] < 0) continue;

        for (int dir = 0; dir < movement.dircount; ++dir) {
            if (state.path[static_cast<std::size_t>(i)] & (1 << dir)) {
                Cell i2 = (movement.dirs[dir].dy * w) + movement.dirs[dir].dx + i;
                if (state.grid[i2] >= 0) {
                    ascent_modify_path(state, 'D', i, i2);
                    ascent_modify_path(state, 'D', i2, i);
                }
            }
        }

        if (ascent_count_segments(state, i) > 2) {
            for (int dir = 0; dir < movement.dircount; ++dir) {
                if (state.path[static_cast<std::size_t>(i)] & (1 << dir)) {
                    Cell i2 = (movement.dirs[dir].dy * w) + movement.dirs[dir].dx + i;
                    ascent_modify_path(state, 'D', i, i2);
                    ascent_modify_path(state, 'D', i2, i);
                }
            }
        }
    }
}

bool ascent_apply_path(State &state, const std::vector<Cell> &positions) {
    int w = state.w;
    bool ret = false;
    const Movement &movement = movement_for_mode(state.mode);

    for (Number n = 0; n <= state.last; ++n) {
        Cell i = positions[static_cast<std::size_t>(n)];
        if (i < 0) continue;
        if (!(state.path[static_cast<std::size_t>(i)] & ~kFlagComplete)) continue;

        Number cn = kNumberEmpty;

        Cell i2 = (n > 0) ? positions[static_cast<std::size_t>(n - 1)] : i;
        if (i2 != kCellNone && i2 != kCellMultiple)
            cn = n + 1;

        i2 = (n < state.last) ? positions[static_cast<std::size_t>(n + 1)] : i;
        if (i2 != kCellNone && i2 != kCellMultiple)
            cn = n - 1;

        for (int dir = 0; dir < movement.dircount; ++dir) {
            if (!(state.path[static_cast<std::size_t>(i)] & (1 << dir))) continue;

            i2 = (movement.dirs[dir].dy * w) + movement.dirs[dir].dx + i;
            if (cn != kNumberEmpty && state.grid[i2] == kNumberEmpty) {
                state.grid[i2] = cn;
                ret = true;
            } else {
                Number n2 = ascent_follow_path(state, i2, i, nullptr);
                if (n2 != kNumberEmpty && std::abs(n - n2) > 1) {
                    state.grid[i2] = (n < n2) ? n + 1 : n - 1;
                    ret = true;
                }
            }
        }
    }
    return ret;
}

/* **************** *
 * Drawing helpers  *
 * **************** */

void game_set_offsets(int h, int mode, int tilesize, int &offsetx, int &offsety) noexcept {
    offsetx = tilesize / 2;
    offsety = tilesize / 2;
    if (mode == MODE_HEXAGON) {
        offsetx -= (h / 2) * (tilesize / 2);
    } else if (mode == MODE_HONEYCOMB) {
        offsetx -= ((h / 2) - 1) * tilesize;
        if (h & 1)
            offsetx -= tilesize;
    } else if (mode == MODE_EDGES) {
        offsetx -= tilesize / 4;
        offsety -= tilesize / 4;
    }
}

constexpr std::array<float, 10> kHorizontalArrow = {
    0.45f,  0.0f,
    0.35f,  0.45f,
    -0.45f, 0.45f,
    -0.45f, -0.45f,
    0.35f,  -0.45f,
};

constexpr std::array<float, 8> kDiagonalArrow = {
    -0.45f, 0.3f,
    -0.45f, -0.45f,
    0.3f,   -0.45f,
    0.45f,  0.45f,
};

void ascent_draw_arrow(Drawing dr, Cell i, int w, int h, int tx, int ty,
                       int fill, int border, int tilesize) {
    if ((i / w) > 0 && (i / w) < h - 1) {
        std::array<int, 10> coords{};
        int hdir = (i % w) ? -1 : +1;
        for (std::size_t k = 0; k < 10; k += 2) {
            coords[k] = static_cast<int>(kHorizontalArrow[k] * tilesize * hdir) + 1 + tx;
            coords[k + 1] = static_cast<int>(kHorizontalArrow[k + 1] * tilesize) + 1 + ty;
        }
        dr.polygon(coords, fill, border);
    } else if ((i % w) > 0 && (i % w) < w - 1) {
        std::array<int, 10> coords{};
        int vdir = (i > w) ? -1 : +1;
        for (std::size_t k = 0; k < 10; k += 2) {
            coords[k + 1] = static_cast<int>(kHorizontalArrow[k] * tilesize * vdir) + 1 + ty;
            coords[k] = static_cast<int>(kHorizontalArrow[k + 1] * tilesize) + 1 + tx;
        }
        dr.polygon(coords, fill, border);
    } else {
        std::array<int, 8> coords{};
        int hdir = (i % w) ? -1 : +1;
        int vdir = (i > w) ? -1 : +1;
        for (std::size_t k = 0; k < 8; k += 2) {
            coords[k] = static_cast<int>(kDiagonalArrow[k] * tilesize * hdir) + 1 + tx;
            coords[k + 1] = static_cast<int>(kDiagonalArrow[k + 1] * tilesize * vdir) + 1 + ty;
        }
        dr.polygon(coords, fill, border);
    }
}

Number ascent_display_number(Cell i, const UI &ui, const State &state,
                             const Movement &movement) {
    Number n = state.grid[i];
    int w = state.w;

    if (n == kNumberBound || n == kNumberWall)
        return n;

    if (ui.typing_cell == i)
        return ui.typing_number - 1;

    if (!is_number_edge(ui.select) && ui.held >= 0 && ascent_validate_path_move(i, state, ui)) {
        if (n == kNumberEmpty)
            n = (ui.select >= 0 && ui.positions[static_cast<std::size_t>(ui.select)] == kCellNone)
                    ? ui.select
                    : (ui.cshow == UI::CursorShow::Keyboard ? kNumberMove : kNumberEmpty);
        else if (ui.cshow == UI::CursorShow::Keyboard)
            n |= kNumberFlagMove;
    }

    auto idx = static_cast<std::size_t>(i);
    if (n != kNumberMove && ui.nexthints[idx] != kNumberEmpty &&
        ui.nexthints[idx] != n && ui.prevhints[idx] != n)
        n = kNumberEmpty;

    if (n == kNumberEmpty && is_number_edge(ui.select) && is_edge_valid(ui.held, i, w, state.h))
        n = number_edge(ui.select);

    if (!state.path.empty()) {
        int d = ascent_find_direction(i, ui.held, w, movement);
        if (d >= 0 && (state.path[idx] & (1 << d))) {
            if (n == kNumberMove)
                n = (ui.cy * w + ui.cx == i) ? kNumberClear : kNumberEmpty;
            else if (n >= 0 && (n & kNumberFlagMove) && ui.cy * w + ui.cx == i)
                n = kNumberClear;
            else if (n >= 0)
                n &= ~kNumberFlagMove;
        }
    }

    return n;
}

} // namespace

class AscentGame final : public Game {
public:
    const char *name() const override { return "Ascent"; }
    const char *winhelp_topic() const override { return "games.ascent"; }
    const char *htmlhelp_topic() const override { return "ascent"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &gp) const override {
        return !is_hexagonal(static_cast<const Params &>(gp).mode);
    }
    bool has_preset_menu() const override { return true; }
    bool has_prefs() const override { return true; }
    bool has_encode_ui() const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    bool wants_statusbar() const override { return false; }
    bool is_timed() const override { return false; }
    bool timing_state(const GameState &, GameUI *) const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        const auto &s = kAscentPresets[kDefaultPreset];
        return std::make_unique<Params>(s.a, s.b, s.diff, s.mode, s.removeends, s.symmetrical);
    }

    struct ::preset_menu *preset_menu() const override {
        struct ::preset_menu *menu = preset_menu_new();

        for (const auto &spec : kAscentPresets) {
            auto p = std::make_unique<Params>(
                spec.a, spec.b, spec.diff, spec.mode, spec.removeends, spec.symmetrical);
            std::string title = std::to_string(p->w) + "x" + std::to_string(p->h) + " " +
                                (p->mode == MODE_EDGES ? "Edges " : "") +
                                kDiffNames[static_cast<std::size_t>(p->diff)];
            preset_menu_add_preset(
                menu,
                detail::dup_std_string(title),
                reinterpret_cast<game_params *>(static_cast<GameParams *>(p.release())));
        }

        struct ::preset_menu *honey = preset_menu_add_submenu(
            menu, detail::dup_std_string("Honeycomb"));
        for (const auto &spec : kHoneycombPresets) {
            auto p = std::make_unique<Params>(
                spec.a, spec.b, spec.diff, spec.mode, spec.removeends, spec.symmetrical);
            std::string title = std::to_string(p->w) + "x" + std::to_string(p->h) +
                                " Honeycomb " + kDiffNames[static_cast<std::size_t>(p->diff)];
            preset_menu_add_preset(
                honey,
                detail::dup_std_string(title),
                reinterpret_cast<game_params *>(static_cast<GameParams *>(p.release())));
        }

        struct ::preset_menu *hex = preset_menu_add_submenu(
            menu, detail::dup_std_string("Hexagon"));
        for (const auto &spec : kHexagonalPresets) {
            auto p = std::make_unique<Params>(
                spec.a, spec.b, spec.diff, spec.mode, spec.removeends, spec.symmetrical);
            std::string title = "Size " + std::to_string(p->w) +
                                " Hexagon " + kDiffNames[static_cast<std::size_t>(p->diff)];
            preset_menu_add_preset(
                hex,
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
        if (*p == 'm') {
            ++p;
            params.mode = MODECOUNT + 1;
            if (*p) {
                for (int i = 0; i < MODECOUNT; ++i) {
                    if (*p == kModeChars[static_cast<std::size_t>(i)])
                        params.mode = i;
                }
                ++p;
            }
        }
        if (*p == 'E') {
            params.removeends = true;
            ++p;
        }
        if (*p == 'd') {
            ++p;
            params.diff = DIFFCOUNT + 1;
            if (*p) {
                for (int i = 0; i < DIFFCOUNT; ++i) {
                    if (*p == kDiffChars[static_cast<std::size_t>(i)])
                        params.diff = i;
                }
                ++p;
            }
        } else if (params.mode == MODE_EDGES) {
            params.diff = std::max(params.diff, static_cast<int>(DIFF_NORMAL));
        }

        if (*p == 'S') {
            params.symmetrical = true;
            ++p;
        } else {
            params.symmetrical = false;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string out = std::to_string(p.w) + "x" + std::to_string(p.h) + "m" +
                          kModeChars[static_cast<std::size_t>(p.mode)];
        if (full && p.removeends)
            out.push_back('E');
        if (full) {
            out.push_back('d');
            out.push_back(kDiffChars[static_cast<std::size_t>(p.diff)]);
            if (p.symmetrical && p.mode != MODE_EDGES)
                out.push_back('S');
        }
        return out;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::boolean("Always show start and end points", !p.removeends),
            ConfigField::boolean("Symmetrical clues", p.symmetrical),
            ConfigField::choices("Grid type", kModeConfig, p.mode),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        auto ret = std::make_unique<Params>();
        ret->w = std::atoi(cfg[0].sval.c_str());
        ret->h = std::atoi(cfg[1].sval.c_str());
        ret->removeends = !cfg[2].bval;
        ret->symmetrical = cfg[3].bval;
        ret->mode = cfg[4].selected;
        ret->diff = cfg[5].selected;
        return ret;
    }

    const char *validate_params(const GameParams &gp, bool full) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.w, h = params.h;

        if (w * h >= 1000) return "Puzzle is too large";
        if (w < 2) return "Width must be at least 2";
        if (h < 2) return "Height must be at least 2";
        if (w > 50) return "Width must be no more than 50";
        if (h > 50) return "Height must be no more than 50";

        if (params.mode == MODE_HEXAGON && (h & 1) == 0)
            return "Height must be an odd number";
        if (params.mode == MODE_HEXAGON && w <= h / 2)
            return "Width is too low for hexagon grid";
        if (params.mode == MODE_EDGES && w == 2 && h == 2)
            return "Grid for Edges mode must be bigger than 2x2";
        if (full && params.mode == MODE_EDGES && params.diff < DIFF_NORMAL)
            return "Difficulty level for Edges mode must be at least Normal";
        if (full && params.symmetrical && params.mode == MODE_EDGES)
            return "Symmetrical clues must be disabled for Edges mode";

        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = 0, h = 0;
        ascent_grid_size(params, w, h);
        int s = w * h;

        SolverScratch scratch(w, h, params.mode, s - 1);
        Grid2D<Number> grid;
        bool success = false;

        do {
            scratch.end = s - 1;
            std::optional<Grid2D<Number>> generated;
            while (!generated)
                generated = generate_hamiltonian_path(w, h, rs, params);
            grid = std::move(*generated);

            for (int i = 0; i < s; ++i) {
                if (is_obstacle(grid[i]))
                    --scratch.end;
            }

            if (params.mode == MODE_EDGES)
                success = ascent_add_edges(scratch, grid, params, rs);
            else
                success = ascent_remove_numbers(scratch, grid, params, rs);
        } while (!success);

        std::string ret;
        int run = 0;
        enum { RUN_NONE, RUN_BLANK, RUN_WALL, RUN_NUMBER } runtype = RUN_NONE;
        for (int i = 0; i <= s; ++i) {
            Number n = (i == s) ? kNumberEmpty : grid[i];
            if (is_number_edge(n)) n = number_edge(n);

            if (runtype == RUN_BLANK && (i == s || n != kNumberEmpty)) {
                while (run >= 26) {
                    ret.push_back('z');
                    run -= 26;
                }
                if (run)
                    ret.push_back(static_cast<char>('a' + run - 1));
                run = 0;
            }
            if (runtype == RUN_WALL && (i == s || !is_obstacle(n))) {
                while (run >= 26) {
                    ret.push_back('Z');
                    run -= 26;
                }
                if (run)
                    ret.push_back(static_cast<char>('A' + run - 1));
                run = 0;
            }

            if (i == s)
                break;

            if (n >= 0) {
                if (runtype == RUN_NUMBER)
                    ret.push_back('_');
                ret += std::to_string(n + 1);
                runtype = RUN_NUMBER;
            } else if (n == kNumberEmpty) {
                runtype = RUN_BLANK;
                ++run;
            } else if (is_obstacle(n)) {
                runtype = RUN_WALL;
                ++run;
            }
        }
        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = 0, h = 0;
        ascent_grid_size(params, w, h);
        int s = w * h;

        Number last = 0;
        int i = 0;
        std::size_t pos = 0;
        while (pos < desc.size()) {
            char ch = desc[pos];
            if (std::isdigit(static_cast<unsigned char>(ch))) {
                Number n = 0;
                while (pos < desc.size() && std::isdigit(static_cast<unsigned char>(desc[pos]))) {
                    n = n * 10 + (desc[pos] - '0');
                    ++pos;
                }
                if (n > last) last = n;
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

        if (last > s) return "Number is too high";
        if (i < s) return "Not enough spaces";
        if (i > s) return "Too many spaces";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = 0, h = 0;
        ascent_grid_size(params, w, h);
        int s = w * h;

        auto state = std::make_unique<State>();
        state->w = w;
        state->h = h;
        state->mode = params.mode;
        state->grid.resize(w, h, kNumberEmpty);
        state->immutable.resize(s);
        state->last = s - 1;

        std::size_t pos = 0;
        int i = 0;
        while (pos < desc.size()) {
            char ch = desc[pos];
            if (std::isdigit(static_cast<unsigned char>(ch))) {
                Number val = 0;
                while (pos < desc.size() && std::isdigit(static_cast<unsigned char>(desc[pos]))) {
                    val = val * 10 + (desc[pos] - '0');
                    ++pos;
                }
                state->grid[i] = val - 1;
                state->immutable.set(i);
                ++i;
            } else if (ch >= 'a' && ch <= 'z') {
                i += (ch - 'a') + 1;
                ++pos;
            } else if (ch >= 'A' && ch <= 'Z') {
                int walls = (ch - 'A') + 1;
                ++pos;
                for (int j = i; j < walls + i; ++j) {
                    state->grid[j] = kNumberWall;
                    state->immutable.set(j);
                }
                state->last -= walls;
                i += walls;
            } else {
                ++pos;
            }
        }

        if (state->mode == MODE_EDGES) {
            for (int k = 0; k < w; ++k) {
                int j = k;
                if (state->grid[j] >= 0)
                    state->grid[j] = number_edge(state->grid[j]);
                j = k + w * (h - 1);
                if (state->grid[j] >= 0)
                    state->grid[j] = number_edge(state->grid[j]);
            }
            for (int k = 1; k < h - 1; ++k) {
                int j = w * k;
                if (state->grid[j] >= 0)
                    state->grid[j] = number_edge(state->grid[j]);
                j = w * k + (w - 1);
                if (state->grid[j] >= 0)
                    state->grid[j] = number_edge(state->grid[j]);
            }
            for (int k = 0; k < s; ++k) {
                if (is_number_edge(state->grid[k]))
                    --state->last;
            }
        }

        for (int k = 0; k < w; ++k) {
            if (state->grid[k] == kNumberWall)
                state->grid[k] = kNumberBound;
            if (state->grid[s - (k + 1)] == kNumberWall)
                state->grid[s - (k + 1)] = kNumberBound;
        }
        for (int k = 0; k < h; ++k) {
            if (state->grid[k * w] == kNumberWall)
                state->grid[k * w] = kNumberBound;
            if (state->grid[k * w + (w - 1)] == kNumberWall)
                state->grid[k * w + (w - 1)] = kNumberBound;
        }

        int walls = 0;
        do {
            walls = 0;
            for (int k = 0; k < s; ++k) {
                if (state->grid[k] != kNumberWall) continue;
                int x = k % w;
                int y = k / w;
                if ((x < w - 1 && state->grid[k + 1] == kNumberBound) ||
                    (x > 0 && state->grid[k - 1] == kNumberBound) ||
                    (y < h - 1 && state->grid[k + w] == kNumberBound) ||
                    (y > 0 && state->grid[k - w] == kNumberBound)) {
                    state->grid[k] = kNumberBound;
                    ++walls;
                }
            }
        } while (walls);

        return state;
    }

    std::optional<std::string> solve(const GameState &orig, const GameState &,
                                     const char *, const char **) const override {
        const auto &state = static_cast<const State &>(orig);
        SolverScratch scratch(state.w, state.h, state.mode, state.last);
        ascent_solve(state.grid, DIFFCOUNT, scratch);

        std::string ret = "S";
        int s = state.w * state.h;
        for (int i = 0; i < s; ++i) {
            if (scratch.grid[i] >= 0) {
                ret += std::to_string(scratch.grid[i] + 1);
                ret.push_back(',');
            } else {
                ret += "-,";
            }
        }
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.w, h = state.h;
        int space = (w * h >= 100) ? 3 : 2;
        std::string ret;
        ret.reserve(static_cast<std::size_t>(w * h * (space + 1)));

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                Number n = state.grid(x, y);
                if (is_number_edge(n))
                    n = number_edge(n);

                std::string cell;
                if (n >= 0) cell = std::to_string(n + 1);
                else if (n == kNumberWall) cell = "#";
                else if (n == kNumberBound) cell = " ";
                else cell = ".";

                if (static_cast<int>(cell.size()) < space)
                    ret.append(static_cast<std::size_t>(space - static_cast<int>(cell.size())), ' ');
                ret += cell;
                ret.push_back((x < w - 1) ? ' ' : '\n');
            }
        }
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &gs) const override {
        const GameState *raw = &gs;
        const auto *state = raw ? static_cast<const State *>(raw) : nullptr;
        int w = state ? state->w : 1;
        int s = state ? w * state->h : 1;

        auto ret = std::make_unique<UI>();
        ret->positions.assign(static_cast<std::size_t>(s), kCellNone);
        ret->prevhints.assign(static_cast<std::size_t>(s), kNumberEmpty);
        ret->nexthints.assign(static_cast<std::size_t>(s), kNumberEmpty);
        ret->s = s;

        if (!state) return ret;

        int i = 0;
        for (; i < s; ++i) {
            if (state->grid[i] != kNumberBound) break;
        }
        ret->cx = i % w;
        ret->cy = i / w;

        update_positions(ret->positions, state->grid);
        update_path_hints(ret->prevhints, ret->nexthints, *state);
        return ret;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        const auto &ui = static_cast<const UI &>(gui);
        return {
            ConfigField::choices("Numpad inputs", ":Enter numbers:Move cursor",
                                 ui.move_with_numpad ? 1 : 0, "numpad", ":number:cursor"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        static_cast<UI &>(gui).move_with_numpad = (cfg[0].selected != 0);
    }

    std::optional<std::string> encode_ui(const GameUI &gui) const override {
        const auto &ui = static_cast<const UI &>(gui);
        std::string ret;
        ret.push_back('P');
        encode_ui_item(ui.positions, ret);
        ret.push_back('H');
        encode_ui_item(ui.prevhints, ret);
        ret.push_back('N');
        encode_ui_item(ui.nexthints, ret);
        return ret;
    }

    void decode_ui(GameUI &gui, std::string_view encoding, const GameState &) const override {
        auto &ui = static_cast<UI &>(gui);
        if (encoding.empty() || encoding[0] != 'P') return;

        std::fill(ui.positions.begin(), ui.positions.end(), kCellNone);
        std::fill(ui.prevhints.begin(), ui.prevhints.end(), kNumberEmpty);
        std::fill(ui.nexthints.begin(), ui.nexthints.end(), kNumberEmpty);

        std::size_t pos = 1;
        pos = decode_ui_item(ui.positions, 'H', encoding, pos);
        pos = decode_ui_item(ui.prevhints, 'N', encoding, pos);
        decode_ui_item(ui.nexthints, '\0', encoding, pos);
    }

    void changed_state(GameUI &gui, const GameState &old_gs,
                       const GameState &new_gs) const override {
        auto &ui = static_cast<UI &>(gui);
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);

        update_positions(ui.positions, newstate.grid);
        update_path_hints(ui.prevhints, ui.nexthints, newstate);

        if (ui.held >= 0 && ui.select >= 0 && newstate.grid[ui.held] == kNumberEmpty)
            ui_backtrack(ui, newstate);

        if (!oldstate.completed && newstate.completed) {
            ui_clear(ui);
        } else {
            if (ui.held >= 0)
                ui.select = newstate.grid[ui.held];
            ui_seek(ui, newstate);
        }
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int ox, int oy, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        int w = state.w, h = state.h;
        int tilesize = ds.tilesize;
        std::optional<std::string> ret;
        Step dir{0, 0};
        bool finish_typing = false;

        oy -= ds.offsety;
        ox -= ds.offsetx;

        if (is_number_edge(ui.select) && (button == LEFT_DRAG || button == LEFT_RELEASE)) {
            int ex = ui.held % w;
            int ey = ui.held / w;
            int tx = ex * tilesize;
            int ty = ey * tilesize;

            if (ex > 0 && ex < w - 1) {
                ox = tx;
            } else if (ey > 0 && ey < h - 1) {
                oy = ty;
            } else {
                if (ex > 0) tx += (tilesize - 1);
                if (ey > 0) ty += (tilesize - 1);

                int distance = (std::abs(ox - tx) + std::abs(oy - ty) + 1) / 2;
                if (distance >= (std::min(w, h) - 1) * tilesize)
                    distance = 0;
                ox = (ex == 0) ? distance : tx - distance;
                oy = (ey == 0) ? distance : ty - distance;
            }
        }

        int gy = (oy < 0) ? -1 : oy / tilesize;
        if (is_hexagonal(state.mode))
            ox -= gy * tilesize / 2;
        int gx = (ox < 0) ? -1 : ox / tilesize;

        if (IS_MOUSE_DOWN(button)) {
            ui.cshow = UI::CursorShow::None;
            finish_typing = true;
        }

        if (ui.move_with_numpad) {
            if (button == (MOD_NUM_KEYPAD | '8')) button = CURSOR_UP;
            if (button == (MOD_NUM_KEYPAD | '2')) button = CURSOR_DOWN;
            if (button == (MOD_NUM_KEYPAD | '4')) button = CURSOR_LEFT;
            if (button == (MOD_NUM_KEYPAD | '6')) button = CURSOR_RIGHT;
        } else {
            button &= ~MOD_NUM_KEYPAD;
        }

        if (is_hexagonal(state.mode)) {
            if (button == CURSOR_UP && ui.cy > 0 && (ui.cy & 1) == 0)
                button = MOD_NUM_KEYPAD | '9';
            else if (button == CURSOR_DOWN && ui.cy < h - 1 && (ui.cy & 1))
                button = MOD_NUM_KEYPAD | '1';
            else if (button == (MOD_NUM_KEYPAD | '7'))
                button = CURSOR_UP;
            else if (button == (MOD_NUM_KEYPAD | '3'))
                button = CURSOR_DOWN;
        }

        if      (button == CURSOR_UP)              dir = { 0, -1};
        else if (button == CURSOR_DOWN)            dir = { 0,  1};
        else if (button == CURSOR_LEFT)            dir = {-1,  0};
        else if (button == CURSOR_RIGHT)           dir = { 1,  0};
        else if (button == (MOD_NUM_KEYPAD | '7')) dir = {-1, -1};
        else if (button == (MOD_NUM_KEYPAD | '1')) dir = {-1,  1};
        else if (button == (MOD_NUM_KEYPAD | '9')) dir = { 1, -1};
        else if (button == (MOD_NUM_KEYPAD | '3')) dir = { 1,  1};

        if (dir.dx || dir.dy) {
            ui.cshow = UI::CursorShow::Keyboard;
            ui.cx = std::clamp(ui.cx + dir.dx, 0, w - 1);
            ui.cy = std::clamp(ui.cy + dir.dy, 0, h - 1);

            if (state.mode == MODE_HEXAGON) {
                int center = h / 2;
                if (ui.cy < center)
                    ui.cx = std::max(ui.cx, center - ui.cy);
                else
                    ui.cx = std::min(ui.cx, (w - 1) + center - ui.cy);
            }
            if (state.mode == MODE_HONEYCOMB) {
                int extra = ((h | ui.cy) & 1) ? 0 : 1;
                ui.cx = std::min(ui.cx, w - (ui.cy / 2) - 1);
                ui.cx = std::max(ui.cx, ((h - ui.cy) / 2) - extra);
            }

            finish_typing = true;
        }

        if (IS_MOUSE_DOWN(button) && (gx < 0 || gy < 0 || gx >= w || gy >= h))
            ui_clear(ui);

        if (button == '\b' && ui.typing_cell == kCellNone)
            button = CURSOR_SELECT2;
        if (IS_CURSOR_SELECT(button) && ui.cshow == UI::CursorShow::Keyboard &&
            ui.typing_cell == kCellNone) {
            ret = ascent_mouse_click(state, ui, ui.cx, ui.cy,
                                     button == CURSOR_SELECT ? LEFT_BUTTON : RIGHT_BUTTON, true);
            if (!ret) {
                ret = ascent_mouse_click(state, ui, ui.cx, ui.cy,
                                         button == CURSOR_SELECT ? LEFT_RELEASE : RIGHT_RELEASE, true);
            }
        }
        if (IS_CURSOR_SELECT(button))
            finish_typing = true;

        if (button >= '0' && button <= '9' && ui.cshow != UI::CursorShow::None) {
            Cell i = ui.cy * w + ui.cx;
            if (state.immutable.get(i)) return MoveResult::none();
            if (ui.typing_cell == kCellNone && state.grid[i] != kNumberEmpty)
                return MoveResult::none();
            Number n = ui.typing_number * 10 + (button - '0');

            ui_clear(ui);
            ui.typing_cell = i;
            if (n < 1000)
                ui.typing_number = n;
            return MoveResult::ui_update();
        }

        if (button == '\b' && ui.typing_cell != kCellNone) {
            ui.typing_number /= 10;
            if (ui.typing_number == 0)
                ui.typing_cell = kCellNone;
            return MoveResult::ui_update();
        }

        if (gx >= 0 && gx < w && gy >= 0 && gy < h) {
            if (IS_MOUSE_DRAG(button) && ui.held >= 0 && !is_number_edge(ui.select)) {
                int hx = (gx * tilesize) + (tilesize / 2);
                int hy = (gy * tilesize) + (tilesize / 2);
                if (std::abs(ox - hx) + std::abs(oy - hy) > kDragRadius * tilesize)
                    return MoveResult::none();
            }
            ret = ascent_mouse_click(state, ui, gx, gy, button, false);
            finish_typing = true;
        }

        if (finish_typing && !ret && ui.typing_cell != kCellNone) {
            Number n = ui.typing_number - 1;
            Cell i = ui.typing_cell;
            ui.typing_cell = kCellNone;
            ui.typing_number = 0;

            if (ui.cshow == UI::CursorShow::Mouse && ui.cy * w + ui.cx == i) {
                ui.held = i;
                ui.dir = (n < state.last && ui.positions[static_cast<std::size_t>(n + 1)] == kCellNone) ? +1
                       : (n > 0 && ui.positions[static_cast<std::size_t>(n - 1)] == kCellNone) ? -1
                       : +1;
                ui.select = n + ui.dir;
                ui_seek(ui, state);
            }

            if (state.grid[i] == n || n > state.last)
                return MoveResult::ui_update();

            ret = "P" + std::to_string(i) + "," + std::to_string(n);
        }

        if (ret)
            return MoveResult::move(std::move(*ret));
        if (finish_typing)
            return MoveResult::ui_update();
        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.w, h = state.h, s = w * h;
        auto ret = std::make_unique<State>(state);

        std::string mstr(move);
        const char *p = mstr.c_str();
        Cell i = -1, i2 = -1;
        Number n = -1;

        while (*p) {
            if (*p == 'P' &&
                std::sscanf(p + 1, "%d,%d", &i, &n) == 2 &&
                i >= 0 && i < s && n >= 0 && n <= state.last) {
                if (state.immutable.get(i))
                    return nullptr;
                ret->grid[i] = n;
            } else if ((*p == 'L' || *p == 'D') &&
                       std::sscanf(p + 1, "%d,%d", &i, &i2) == 2 &&
                       i >= 0 && i < s && i2 >= 0 && i2 < s) {
                if (*p == 'L' && ret->path.empty())
                    ret->path.assign(static_cast<std::size_t>(s), 0);

                if (!ret->path.empty()) {
                    if (!ascent_modify_path(*ret, *p, i, i2) ||
                        !ascent_modify_path(*ret, *p, i2, i))
                        return nullptr;
                }
            } else if (*p == 'C') {
                i = std::atoi(p + 1);
                if (i < 0 || i >= s || state.immutable.get(i))
                    return nullptr;

                ret->grid[i] = kNumberEmpty;

                if (!ret->path.empty() && ret->path[static_cast<std::size_t>(i)]) {
                    const Movement &movement = movement_for_mode(ret->mode);
                    for (int dir = 0; dir < movement.dircount; ++dir) {
                        if (ret->path[static_cast<std::size_t>(i)] & (1 << dir)) {
                            i2 = (movement.dirs[dir].dy * w) + movement.dirs[dir].dx + i;
                            ascent_modify_path(*ret, 'D', i, i2);
                            ascent_modify_path(*ret, 'D', i2, i);
                        }
                    }
                    ret->path[static_cast<std::size_t>(i)] = 0;
                }
            } else if (*p == 'S') {
                ++p;
                for (Cell c = 0; c < s; ++c) {
                    if (*p != '-') {
                        n = std::atoi(p) - 1;
                        ret->grid[c] = n;
                        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
                    } else {
                        if (!ret->immutable.get(c)) ret->grid[c] = kNumberEmpty;
                        ++p;
                    }
                    if (!*p)
                        return nullptr;
                    ++p; /* Skip comma */
                }
            }
            while (*p && *p != ';') ++p;
            if (*p == ';') ++p;
        }

        if (!ret->path.empty()) {
            std::vector<Cell> positions(static_cast<std::size_t>(s));
            do {
                ascent_clean_path(*ret);
                update_positions(positions, ret->grid);
            } while (ascent_apply_path(*ret, positions));

            bool any_path = false;
            for (int c = 0; c < s; ++c) {
                if (ret->path[static_cast<std::size_t>(c)] & ~kFlagComplete) {
                    any_path = true;
                    break;
                }
            }
            if (!any_path)
                ret->path.clear();
        }

        if (check_completion(ret->grid, ret->mode))
            ret->completed = true;

        return ret;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &gs, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        const auto &state = static_cast<const State &>(gs);
        if (ui.cshow != UI::CursorShow::None) {
            *x = ui.cx * ds.tilesize + ds.offsetx;
            *y = ui.cy * ds.tilesize + ds.offsety;
            if (is_hexagonal(state.mode))
                *x += ui.cx * ds.tilesize / 2;
            *w = *h = ds.tilesize;
        }
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &params = static_cast<const Params &>(gp);
        x = (params.w + 1) * tilesize;
        y = (params.h + 1) * tilesize;

        if (params.mode == MODE_HONEYCOMB) {
            x += tilesize / 2;
        } else if (params.mode == MODE_EDGES) {
            x += static_cast<int>(tilesize * 1.5);
            y += static_cast<int>(tilesize * 1.5);
        }
    }

    void set_size(Drawing dr, GameDrawState &gds,
                  const GameParams &gp, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &params = static_cast<const Params &>(gp);

        ds.tilesize = tilesize;
        ds.thickness = std::max(2.0, tilesize / 7.0);
        compute_size(gp, tilesize, nullptr, ds.w, ds.h);
        game_set_offsets(params.h, params.mode, tilesize, ds.offsetx, ds.offsety);

        ds.blr = static_cast<int>(tilesize * 0.4);
        assert(!ds.bl);
        ds.dr_ = dr.raw();
        ds.bl = blitter_new(dr.raw(), tilesize, tilesize);
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_MIDLIGHT, COL_HIGHLIGHT, COL_LOWLIGHT);
        ret[COL_BORDER]    = {0.0f, 0.0f, 0.0f};
        ret[COL_LINE]      = {0.0f, 0.5f, 0.0f};
        ret[COL_IMMUTABLE] = {0.0f, 0.0f, 1.0f};
        ret[COL_ERROR]     = {1.0f, 0.0f, 0.0f};
        ret[COL_CURSOR]    = {0.0f, 0.7f, 0.0f};
        ret[COL_ARROW]     = {1.0f, 1.0f, 0.8f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing dr,
                                                 const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        auto s = static_cast<std::size_t>(state.w * state.h);

        ds->dr_ = dr.raw();
        ds->colours.assign(s, -1);
        ds->oldgrid.assign(s, -1);
        ds->oldpositions.assign(s, -1);
        ds->oldpath.assign(s, -1);
        ds->path.assign(s, -1);
        ds->nexthints.assign(s, -1);
        ds->prevhints.assign(s, -1);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        int w = state.w, h = state.h, s = w * h;
        int tilesize = ds.tilesize;
        const auto &positions = ui.positions;
        int flash = (flashtime > 0.0f) ? static_cast<int>(flashtime / kFlashFrame) : -2;
        int margin = static_cast<int>(tilesize * kErrorMargin);
        const Movement &movement = movement_for_mode(state.mode);

        if (ds.bl_on) {
            blitter_load(dr.raw(), ds.bl, ds.blx - ds.blr, ds.bly - ds.blr);
            dr.update(ds.blx - ds.blr, ds.bly - ds.blr, tilesize, tilesize);
            ds.bl_on = false;
        }

        if (ds.redraw) {
            dr.rect(0, 0, ds.w, ds.h, COL_MIDLIGHT);
            dr.update(0, 0, ds.w, ds.h);
        }

        /* Add confirmed path lines */
        for (Cell i = 0; i < s; ++i) {
            auto idx = static_cast<std::size_t>(i);
            int pathline = !state.path.empty() ? state.path[idx] : 0;
            int lines = 0;
            Number n = state.grid[i];

            if (n > 0 && positions[static_cast<std::size_t>(n)] != kCellMultiple &&
                positions[static_cast<std::size_t>(n - 1)] >= 0) {
                Cell i2 = positions[static_cast<std::size_t>(n - 1)];
                if (is_near(i, i2, w, state.mode))
                    pathline |= (1 << ascent_find_direction(i, i2, w, movement));
                else
                    pathline |= kFlagError;
                ++lines;
            }
            if (n >= 0 && n < state.last &&
                positions[static_cast<std::size_t>(n)] != kCellMultiple &&
                positions[static_cast<std::size_t>(n + 1)] >= 0) {
                Cell i2 = positions[static_cast<std::size_t>(n + 1)];
                if (is_near(i, i2, w, state.mode))
                    pathline |= (1 << ascent_find_direction(i, i2, w, movement));
                else
                    pathline |= kFlagError;
                ++lines;
            }

            if (n == 0 || n == state.last)
                ++lines;
            if (lines == 2)
                pathline |= kFlagComplete;
            if (!state.path.empty() && (state.path[idx] & ~kFlagComplete))
                pathline |= kFlagUser;

            ds.path[idx] = pathline;
        }

        /* Invalidate squares */
        for (Cell i = 0; i < s; ++i) {
            auto idx = static_cast<std::size_t>(i);
            bool dirty = false;
            Number n = ascent_display_number(i, ui, state, movement);

            if (ds.oldgrid[idx] != n) {
                dirty = true;
                ds.oldgrid[idx] = n;
            }

            if (ds.oldpath[idx] != ds.path[idx]) {
                dirty = true;
                for (Cell i2 = std::max(0, i - (w + 1)); i2 < s && i2 < i + w + 1; ++i2) {
                    if (is_near(i, i2, w, state.mode))
                        ds.colours[static_cast<std::size_t>(i2)] = -1;
                }
                ds.oldpath[idx] = ds.path[idx];
            }

            if (is_number_edge(n) &&
                positions[static_cast<std::size_t>(number_edge(n))] !=
                    ds.oldpositions[static_cast<std::size_t>(number_edge(n))])
                dirty = true;

            if (ds.prevhints[idx] != ui.prevhints[idx] ||
                ds.nexthints[idx] != ui.nexthints[idx]) {
                ds.prevhints[idx] = ui.prevhints[idx];
                ds.nexthints[idx] = ui.nexthints[idx];
                dirty = true;
            }

            if (dirty)
                ds.colours[idx] = -1;
        }

        /* Invalidate numbers */
        for (Number n = 0; n <= state.last; ++n) {
            auto nidx = static_cast<std::size_t>(n);
            if (ds.oldpositions[nidx] != positions[nidx]) {
                if (ds.oldpositions[nidx] >= 0)
                    ds.colours[static_cast<std::size_t>(ds.oldpositions[nidx])] = -1;
                if (positions[nidx] >= 0)
                    ds.colours[static_cast<std::size_t>(positions[nidx])] = -1;
                ds.oldpositions[nidx] = positions[nidx];
            }
        }

        ds.redraw = false;
        ds.oldheld = ui.held;
        ds.old_next_target = (ui.next_target_mode & kTargetShow) ? ui.next_target : kNumberEmpty;
        ds.old_prev_target = (ui.prev_target_mode & kTargetShow) ? ui.prev_target : kNumberEmpty;

        /* Draw squares */
        for (Cell i = 0; i < s; ++i) {
            auto idx = static_cast<std::size_t>(i);
            int tx = (i % w) * tilesize + ds.offsetx;
            int ty = (i / w) * tilesize + ds.offsety;
            if (is_hexagonal(state.mode))
                tx += (i / w) * tilesize / 2;
            int tx1 = tx + (tilesize / 2), ty1 = ty + (tilesize / 2);
            Number n = state.grid[i];

            if (n == kNumberBound)
                continue;

            int colour = (n == kNumberWall) ? COL_BORDER
                : (flash >= n && flash <= n + kFlashSize) ? COL_LOWLIGHT
                : (ui.dragx == i % w || ui.dragy == i / w) ? COL_HIGHLIGHT
                : (ui.held == i || ui.typing_cell == i ||
                   (ui.cshow == UI::CursorShow::Mouse && ui.cy * w + ui.cx == i)) ? COL_LOWLIGHT
                : (ds.old_next_target >= 0 &&
                   positions[static_cast<std::size_t>(ds.old_next_target)] == i) ? COL_HIGHLIGHT
                : (ds.old_prev_target >= 0 &&
                   positions[static_cast<std::size_t>(ds.old_prev_target)] == i) ? COL_HIGHLIGHT
                : COL_MIDLIGHT;

            if (ds.colours[idx] == colour) continue;

            Number fn = ascent_display_number(i, ui, state, movement);
            n = (fn < 0) ? fn : (fn & ~kNumberFlagMask);

            auto clip_guard = dr.scoped_clip(tx, ty, tilesize + 1, tilesize + 1);
            dr.update(tx, ty, tilesize + 1, tilesize + 1);
            dr.rect(tx + 1, ty + 1, tilesize - 1, tilesize - 1,
                    is_number_edge(n) ? COL_MIDLIGHT : colour);
            ds.colours[idx] = colour;

            if (ui.typing_cell != i) {
                int linecolour = (ds.path[idx] & kFlagUser) ? COL_LINE : COL_HIGHLIGHT;

                if (!is_hexagonal(state.mode)) {
                    for (int dy = -1; dy <= 1; dy += 2) {
                        Cell i2 = i + (w * dy);
                        if (i2 < 0 || i2 >= s) continue;

                        int tx2 = (i2 % w) * tilesize + ds.offsetx + (tilesize / 2);
                        int ty2 = (i2 / w) * tilesize + ds.offsety + (tilesize / 2);

                        for (int dir = 0; dir < movement.dircount; ++dir) {
                            if (!movement.dirs[dir].dy || !movement.dirs[dir].dx)
                                continue;
                            auto idx2 = static_cast<std::size_t>(i2);
                            if (ds.path[idx2] & (1 << dir)) {
                                dr.thick_line(static_cast<float>(ds.thickness),
                                              static_cast<float>(tx2 + movement.dirs[dir].dx * tilesize),
                                              static_cast<float>(ty2 + movement.dirs[dir].dy * tilesize),
                                              static_cast<float>(tx2), static_cast<float>(ty2),
                                              (ds.path[idx2] & kFlagUser) ? COL_LINE : COL_HIGHLIGHT);
                            }
                        }
                    }
                }

                if ((n == 0 || n == state.last) &&
                    (state.immutable.get(i) || positions[static_cast<std::size_t>(n)] != kCellMultiple)) {
                    if (fn & kNumberFlagMove) {
                        dr.circle(tx1, ty1, static_cast<int>(tilesize * 0.4), COL_LOWLIGHT, COL_LOWLIGHT);
                        dr.circle(tx1, ty1, static_cast<int>(tilesize * 0.3), COL_HIGHLIGHT, COL_HIGHLIGHT);
                    } else {
                        dr.circle(tx1, ty1, tilesize / 3, COL_HIGHLIGHT, COL_HIGHLIGHT);
                    }
                } else if (ds.path[idx] & ~kFlagComplete) {
                    dr.circle(tx1, ty1, static_cast<int>(ds.thickness / 2), linecolour, linecolour);
                }

                for (int dir = 0; dir < movement.dircount; ++dir) {
                    if (!(ds.path[idx] & (1 << dir))) continue;

                    Cell i2 = i + (w * movement.dirs[dir].dy) + movement.dirs[dir].dx;
                    int tx2 = (i2 % w) * tilesize + ds.offsetx + (tilesize / 2);
                    if (is_hexagonal(state.mode))
                        tx2 += (i2 / w) * tilesize / 2;
                    int ty2 = (i2 / w) * tilesize + ds.offsety + (tilesize / 2);

                    dr.thick_line(static_cast<float>(ds.thickness),
                                  static_cast<float>(tx1), static_cast<float>(ty1),
                                  static_cast<float>(tx2), static_cast<float>(ty2), linecolour);
                }
            }

            if (!is_number_edge(n)) {
                std::array<int, 8> sqc = {
                    tx, ty,
                    tx + tilesize, ty,
                    tx + tilesize, ty + tilesize,
                    tx, ty + tilesize
                };
                dr.polygon(sqc, -1, COL_BORDER);
            }

            if (state.grid[i] == kNumberEmpty && (n == 0 || n == state.last))
                dr.circle(tx1, ty1, tilesize / 3, colour, COL_LOWLIGHT);

            if (n > 0 && n < state.last && !state.path.empty() &&
                (state.path[idx] & ~kFlagComplete)) {
                dr.circle(tx1, ty1, tilesize / 3, colour, colour);
                if (fn > 0 && (fn & kNumberFlagMove))
                    dr.circle(tx1, ty1, static_cast<int>(tilesize * 0.22), COL_LOWLIGHT, COL_LOWLIGHT);
            } else if (n > 0 && n < state.last && (fn & kNumberFlagMove)) {
                dr.circle(tx1, ty1, static_cast<int>(tilesize * 0.28), COL_LOWLIGHT, COL_LOWLIGHT);
            } else if (n == kNumberMove) {
                dr.circle(tx1, ty1, static_cast<int>(tilesize * 0.22), COL_LOWLIGHT, COL_LOWLIGHT);
            }

            if (n == kNumberClear) {
                int shape = tilesize / 4;
                float lw = static_cast<float>(tilesize / 7);
                dr.thick_line(lw,
                              static_cast<float>(tx + shape), static_cast<float>(ty + shape),
                              static_cast<float>(tx + tilesize - shape),
                              static_cast<float>(ty + tilesize - shape), COL_LOWLIGHT);
                dr.thick_line(lw,
                              static_cast<float>(tx + tilesize - shape), static_cast<float>(ty + shape),
                              static_cast<float>(tx + shape),
                              static_cast<float>(ty + tilesize - shape), COL_LOWLIGHT);
            }

            if (n >= 0) {
                int textcol = state.immutable.get(i) ? COL_IMMUTABLE
                    : (state.grid[i] == kNumberEmpty && ui.typing_cell != i) ? COL_LOWLIGHT
                    : (n <= state.last && positions[static_cast<std::size_t>(n)] == kCellMultiple &&
                       ui.typing_cell != i) ? COL_ERROR
                    : COL_BORDER;

                dr.text(tx1, ty1, FONT_VARIABLE, tilesize / 2,
                        ALIGN_HCENTRE | ALIGN_VCENTRE, textcol, std::to_string(n + 1));

                if (ds.path[idx] & kFlagError) {
                    dr.thick_line(2.0f,
                                  static_cast<float>(tx + margin), static_cast<float>(ty + margin),
                                  static_cast<float>(tx + tilesize - margin),
                                  static_cast<float>(ty + tilesize - margin), COL_ERROR);
                }
            } else if (is_number_edge(n)) {
                Number en = number_edge(n);
                Cell i2 = positions[static_cast<std::size_t>(en)];
                bool error = (i2 >= 0) && !is_edge_valid(i, i2, w, h);

                ascent_draw_arrow(dr, i, w, h, tx1, ty1, COL_ARROW, COL_BORDER, tilesize);
                dr.text(tx1, ty1, FONT_VARIABLE, tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE,
                        error ? COL_ERROR : (i2 >= 0 ? COL_LOWLIGHT : COL_BORDER),
                        std::to_string(en + 1));
            } else if (n != kNumberClear) {
                if (ui.prevhints[idx] >= 0) {
                    dr.text(tx1 - (tilesize / 4), ty1 - (tilesize / 4),
                            FONT_VARIABLE, tilesize / 3, ALIGN_HCENTRE | ALIGN_VCENTRE,
                            COL_BORDER, std::to_string(ui.prevhints[idx] + 1));
                }
                if (ui.nexthints[idx] >= 0) {
                    dr.text(tx1 + (tilesize / 4), ty1 + (tilesize / 4),
                            FONT_VARIABLE, tilesize / 3, ALIGN_HCENTRE | ALIGN_VCENTRE,
                            COL_BORDER, std::to_string(ui.nexthints[idx] + 1));
                }
            }
        }

        if (ui.cshow == UI::CursorShow::Keyboard) {
            ds.blx = ui.cx * tilesize + ds.offsetx + (tilesize / 2);
            ds.bly = ui.cy * tilesize + ds.offsety + (tilesize / 2);
            if (is_hexagonal(state.mode))
                ds.blx += ui.cy * tilesize / 2;

            blitter_save(dr.raw(), ds.bl, ds.blx - ds.blr, ds.bly - ds.blr);
            ds.bl_on = true;

            dr.rect_corners(ds.blx, ds.bly, ds.blr - 1, COL_CURSOR);
            dr.update(ds.blx - ds.blr, ds.bly - ds.blr, tilesize, tilesize);
        }
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        if (!oldstate.completed && newstate.completed &&
            !oldstate.cheated && !newstate.cheated)
            return kFlashFrame * (newstate.w * newstate.h + kFlashSize);
        return 0.0f;
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *ui,
                    float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, kPrintSquareSize, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.w, h = state.h, s = w * h;
        int offsetx = 0, offsety = 0;
        std::vector<Cell> positions;

        int ink = print_mono_colour(dr.raw(), 0);
        int grey = print_grey_colour(dr.raw(), 0.8f);

        game_set_offsets(h, state.mode, tilesize, offsetx, offsety);
        update_positions(positions, state.grid);

        print_line_width(dr.raw(), tilesize / 5);
        for (Number n = 0; n < s; ++n) {
            Cell i = positions[static_cast<std::size_t>(n)];
            if (i >= 0) {
                int tx = (i % w) * tilesize + offsetx + (tilesize / 2);
                int ty = (i / w) * tilesize + offsety + (tilesize / 2);
                if (is_hexagonal(state.mode))
                    tx += (i / w) * tilesize / 2;

                if (n == 0 || n == state.last)
                    dr.circle(tx, ty, tilesize / 4, grey, grey);

                if (n == s - 1) break;

                Cell i2 = positions[static_cast<std::size_t>(n + 1)];
                if (i2 >= 0 && is_near(i, i2, w, state.mode)) {
                    int tx2 = (i2 % w) * tilesize + offsetx + (tilesize / 2);
                    int ty2 = (i2 / w) * tilesize + offsety + (tilesize / 2);
                    if (is_hexagonal(state.mode))
                        tx2 += (i2 / w) * tilesize / 2;
                    dr.line(tx, ty, tx2, ty2, grey);
                }
            } else if (n == s - 1) {
                break;
            }
        }

        print_line_width(dr.raw(), tilesize / 40);
        for (Cell i = 0; i < s; ++i) {
            int tx = (i % w) * tilesize + offsetx;
            int ty = (i / w) * tilesize + offsety;
            if (is_hexagonal(state.mode))
                tx += (i / w) * tilesize / 2;

            Number n = state.grid[i];
            if (n == kNumberBound)
                continue;

            if (!is_number_edge(n)) {
                std::array<int, 8> sqc = {
                    tx, ty,
                    tx + tilesize, ty,
                    tx + tilesize, ty + tilesize,
                    tx, ty + tilesize
                };
                dr.polygon(sqc, n == kNumberWall ? ink : -1, ink);
            } else {
                n = number_edge(n);
                ascent_draw_arrow(dr, i, w, h, tx + tilesize / 2, ty + tilesize / 2,
                                  -1, ink, tilesize);
            }

            if (n >= 0) {
                dr.text(tx + tilesize / 2, ty + tilesize / 2,
                        FONT_VARIABLE, tilesize / 2,
                        ALIGN_HCENTRE | ALIGN_VCENTRE, ink, std::to_string(n + 1));
            }
        }
    }
};

} // namespace puzzles::ascent_game

PUZZLES_REGISTER_GAME(ascent, puzzles::ascent_game::AscentGame)

/* ***************** *
 * Standalone solver *
 * ***************** */

#ifdef STANDALONE_SOLVER

static const char *quis = nullptr;

static void usage_exit(const char *msg) {
    if (msg)
        std::fprintf(stderr, "%s: %s\n", quis, msg);
    std::fprintf(stderr,
                 "Usage: %s [-v] [--seed SEED] <params> | [game_id [game_id ...]]\n",
                 quis);
    std::exit(1);
}

int main(int argc, char *argv[]) {
    using namespace puzzles;
    using namespace puzzles::ascent_game;

    AscentGame game;
    std::time_t seed = std::time(nullptr);
    std::unique_ptr<GameParams> params;
    char *id = nullptr, *desc = nullptr;

    quis = argv[0];

    while (--argc > 0) {
        char *p = *++argv;
        if (std::strcmp(p, "--seed") == 0) {
            if (argc == 0)
                usage_exit("--seed needs an argument");
            seed = static_cast<std::time_t>(std::atoi(*++argv));
            --argc;
        } else if (std::strcmp(p, "-v") == 0) {
            solver_verbose = true;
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
            std::exit(1);
        }
    }

    if (!desc) {
        random_state *rs = random_new(reinterpret_cast<const char *>(&seed), sizeof(std::time_t));
        if (!params)
            params = game.default_params();
        std::printf("Generating puzzle with parameters %s\n",
                    game.encode_params(*params, true).c_str());
        std::optional<std::string> aux;
        std::string desc_gen = game.new_desc(*params, Random(rs), aux, false);

        if (!solver_verbose) {
            auto st = game.new_game(nullptr, *params, desc_gen);
            std::fputs(game.text_format(*st).c_str(), stdout);
        }

        std::printf("Game ID: %s\n", desc_gen.c_str());
        random_free(rs);
    } else {
        if (const char *err = game.validate_desc(*params, desc)) {
            std::fprintf(stderr, "Description is invalid\n");
            std::fprintf(stderr, "%s", err);
            std::exit(1);
        }

        auto gs = game.new_game(nullptr, *params, desc);
        auto &input = static_cast<State &>(*gs);
        SolverScratch scratch(input.w, input.h, input.mode, input.last);
        ascent_solve(input.grid, DIFFCOUNT, scratch);
    }

    return 0;
}

#endif
