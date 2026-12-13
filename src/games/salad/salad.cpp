/*
 * salad.cpp: Implementation of ABC End View and Number Ball puzzles.
 * (C) 2013 Lennard Sprong
 * Created for Simon Tatham's Portable Puzzle Collection
 * See LICENCE for licence details
 *
 * This puzzle has two different game modes: ABC End View and Number Ball.
 * Objective: Enter each letter once in each row and column.
 * Some squares remain empty.
 * ABC End View: The letters on the edge indicate which letter
 * is encountered first when 'looking' into the grid.
 * Number Ball: A circle indicates that a number must be placed here,
 * and a cross indicates a space that remains empty.
 *
 * Number Ball was invented by Inaba Naoki.
 */

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"
#include "latin.h"
#undef grid

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::salad_game {

constexpr int kDefaultTileSize = 40;
constexpr float kFlashTime = 0.7f;
constexpr float kFlashFrame = 0.1f;
constexpr int kPrintSquareSize = 800;

enum GameMode {
    GAMEMODE_LETTERS = 0,
    GAMEMODE_NUMBERS = 1
};

enum Colour {
    COL_BACKGROUND,
    COL_HIGHLIGHT,
    COL_LOWLIGHT,
    COL_BORDER,
    COL_BORDERCLUE,
    COL_PENCIL,
    COL_I_NUM,      // Immutable
    COL_I_BALL,
    COL_I_BALLBG,
    COL_I_HOLE,
    COL_G_NUM,      // Guess
    COL_G_BALL,
    COL_G_BALLBG,
    COL_G_HOLE,
    COL_E_BORDERCLUE,
    COL_E_NUM,      // Error
    COL_E_HOLE,
    NCOLOURS
};

enum Difficulty {
    DIFF_HOLESONLY = -1,
    DIFF_EASY = 0,
    DIFF_HARD = 1,
    DIFFCOUNT = 2,
    DIFF_IMPOSSIBLE = diff_impossible,
    DIFF_AMBIGUOUS = diff_ambiguous,
    DIFF_UNFINISHED = diff_unfinished
};

constexpr std::string_view kDiffChars = "ex";
constexpr const char *kDiffConfig = ":Normal:Extreme";

// This square definitely doesn't contain a character
constexpr char kLatinHCross = 'X';
// This square must contain a character
constexpr char kLatinHCircle = 'O';

constexpr int kFdCursor = 0x01;
constexpr int kFdPencil = 0x02;
constexpr int kFdError  = 0x04;
constexpr int kFdCircle = 0x08;
constexpr int kFdCross  = 0x10;
constexpr int kFdMask   = 0x1f;

struct Params : Cloneable<Params, GameParams> {
    int order = 4;
    int nums = 3;
    int mode = GAMEMODE_LETTERS;
    int diff = DIFF_EASY;

    Params() = default;
    Params(int order_, int nums_, int mode_, int diff_)
        : order(order_), nums(nums_), mode(mode_), diff(diff_) {}
};

struct State : Cloneable<State, GameState> {
    Params params;
    std::vector<digit> borderclues; // 4 * order
    Grid2D<digit> gridclues;        // order x order
    Grid2D<digit> grid;             // order x order
    Grid2D<char> holes;             // order x order: confirmed holes/characters
    bool completed = false;
    bool cheated = false;
    Grid2D<unsigned int> marks;     // order x order

    State() = default;
    explicit State(const Params &p)
        : params(p),
          borderclues(static_cast<std::size_t>(p.order) * 4, 0),
          gridclues(p.order, p.order, 0),
          grid(p.order, p.order, 0),
          holes(p.order, p.order, 0),
          marks(p.order, p.order, 0) {}
};

struct UI : GameUI {
    int hx = 0;
    int hy = 0;
    bool hpencil = false;
    bool hshow = false;
    bool hcursor = false;
};

struct DrawState : GameDrawState {
    int tilesize = kDefaultTileSize;
    bool redraw = true;
    int oldflash = -1;

    Grid2D<int> gridfs;
    std::vector<int> borderfs;
    Grid2D<digit> grid;
    Grid2D<int> oldgridfs;
    std::vector<int> oldborderfs;
    Grid2D<unsigned int> marks;

    // Scratch space
    std::vector<int> rowcount;
    std::vector<int> colcount;

    int from_coord(int c) const noexcept { return (c / tilesize) - 1; }
};

namespace {

struct CDeleter {
    void operator()(void *p) const noexcept { ::sfree(p); }
};

struct LatinSolverGuard {
    struct latin_solver solver{};
    bool active = false;

    explicit LatinSolverGuard(digit *grid, int order) {
        latin_solver_alloc(&solver, grid, order);
        active = true;
    }
    ~LatinSolverGuard() {
        if (active) latin_solver_free(&solver);
    }
    LatinSolverGuard(const LatinSolverGuard &) = delete;
    LatinSolverGuard &operator=(const LatinSolverGuard &) = delete;
};

constexpr std::array<std::tuple<int, int, int, int>, 11> kPresets = {{
    {4, 3, GAMEMODE_LETTERS, DIFF_EASY},
    {5, 3, GAMEMODE_LETTERS, DIFF_EASY},
    {5, 3, GAMEMODE_NUMBERS, DIFF_EASY},
    {5, 4, GAMEMODE_LETTERS, DIFF_EASY},
    {6, 3, GAMEMODE_NUMBERS, DIFF_EASY},
    {6, 4, GAMEMODE_LETTERS, DIFF_EASY},
    {6, 4, GAMEMODE_NUMBERS, DIFF_EASY},
    {7, 4, GAMEMODE_LETTERS, DIFF_EASY},
    {7, 4, GAMEMODE_NUMBERS, DIFF_EASY},
    {8, 5, GAMEMODE_LETTERS, DIFF_EASY},
    {8, 5, GAMEMODE_NUMBERS, DIFF_EASY},
}};

/* *********************** *
 * Latin square with holes *
 * *********************** */

struct SolverCtx {
    State *state = nullptr;
    int order = 0;
    int nums = 0;
};

void *clone_ctx(void *vctx) {
    return new SolverCtx(*static_cast<const SolverCtx *>(vctx));
}

void free_ctx(void *vctx) {
    delete static_cast<SolverCtx *>(vctx);
}

int latinholes_solver_sync(struct latin_solver *solver, SolverCtx *sctx) {
    // Check the marks for each square, and see if it confirms a square
    // being empty or not empty.
    int o = solver->o;
    int o2 = o * o;
    int nums = sctx->nums;
    int nchanged = 0;

    if (nums == o)
        return 0;

    for (int i = 0; i < o2; ++i) {
        if (sctx->state->holes[i])
            continue;

        // Check for possibilities for numbers
        bool match = false;
        for (int n = 0; n < nums; ++n) {
            if (cube(i % o, i / o, n + 1))
                match = true;
        }
        if (!match) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working)
                std::printf("Synchronize hole at %d\n", i);
#endif
            // This square must be a hole
            ++nchanged;
            sctx->state->holes[i] = kLatinHCross;
            continue;
        }

        // Check for possibilities for hole
        match = false;
        for (int n = nums; n < o; ++n) {
            if (cube(i % o, i / o, n + 1))
                match = true;
        }
        if (!match) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working)
                std::printf("Synchronize number at %d\n", i);
#endif
            // This square must be a number
            ++nchanged;
            sctx->state->holes[i] = kLatinHCircle;
        }
    }

    return nchanged;
}

int latinholes_solver_place_cross(struct latin_solver *solver, SolverCtx *sctx, int x, int y) {
    int nchanged = 0;
    int nums = sctx->nums;

#ifdef STANDALONE_SOLVER
    if (solver_show_working)
        std::printf("Place cross at %d,%d\n", x, y);
#endif

    for (int n = 0; n < nums; ++n) {
        if (!cube(x, y, n + 1))
            continue;
        cube(x, y, n + 1) = false;
        ++nchanged;
    }

    return nchanged;
}

int latinholes_solver_place_circle(struct latin_solver *solver, SolverCtx *sctx, int x, int y) {
    int nchanged = 0;
    int o = solver->o;
    int nums = sctx->nums;

#ifdef STANDALONE_SOLVER
    if (solver_show_working)
        std::printf("Place circle at %d,%d\n", x, y);
#endif

    for (int n = nums; n < o; ++n) {
        if (!cube(x, y, n + 1))
            continue;
        cube(x, y, n + 1) = false;
        ++nchanged;
    }

    return nchanged;
}

int latinholes_solver_count(struct latin_solver *solver, SolverCtx *sctx) {
    int o = solver->o;
    int nums = sctx->nums;
    int x = 0, y = 0;
    int nchanged = 0;

    for (int dir = 0; dir < 2; ++dir) {
        for (int i = 0; i < o; ++i) {
            if (dir) x = i; else y = i;

            int holecount = 0;
            int circlecount = 0;
            for (int j = 0; j < o; ++j) {
                if (dir) y = j; else x = j;

                if (sctx->state->holes(x, y) == kLatinHCross)
                    ++holecount;
                if (sctx->state->holes(x, y) == kLatinHCircle)
                    ++circlecount;
            }

            if (holecount == o - nums) {
                for (int j = 0; j < o; ++j) {
                    if (dir) y = j; else x = j;
                    if (!sctx->state->holes(x, y))
                        nchanged += latinholes_solver_place_circle(solver, sctx, x, y);
                }
            } else if (circlecount == nums) {
                for (int j = 0; j < o; ++j) {
                    if (dir) y = j; else x = j;
                    if (!sctx->state->holes(x, y))
                        nchanged += latinholes_solver_place_cross(solver, sctx, x, y);
                }
            }
        }
    }

    return nchanged;
}

bool latinholes_check(const State &state) {
    int o = state.params.order;
    int nums = state.params.nums;
    int od = o * nums;
    bool fail = false;

    std::vector<int> rows(static_cast<std::size_t>(od), 0);
    std::vector<int> cols(static_cast<std::size_t>(od), 0);
    std::vector<int> hrows(static_cast<std::size_t>(o), 0);
    std::vector<int> hcols(static_cast<std::size_t>(o), 0);

    for (int x = 0; x < o; ++x) {
        for (int y = 0; y < o; ++y) {
            digit d = state.grid(x, y);
            if (d == 0 || d > nums) {
                ++hrows[y];
                ++hcols[x];
            } else {
                ++rows[y * nums + d - 1];
                ++cols[x * nums + d - 1];
            }

            if (d == 0 && state.holes(x, y) == kLatinHCircle)
                fail = true;
        }
    }

    for (int i = 0; i < o; ++i) {
        if (hrows[i] != o - nums || hcols[i] != o - nums) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working)
                std::printf("Hole miscount in %d\n", i);
#endif
            fail = true;
        }
    }

    for (int i = 0; i < od; ++i) {
        if (rows[i] != 1 || cols[i] != 1) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working)
                std::printf("Number miscount in %d\n", i);
#endif
            fail = true;
        }
    }

    return !fail;
}

/* ******************** *
 * Salad Letters solver *
 * ******************** */

int salad_letters_solver_dir(struct latin_solver *solver, SolverCtx *sctx,
                             int si, int di, int ei, int cd) {
    digit clue = sctx->state->borderclues[cd];
    if (!clue)
        return 0;

    int o = solver->o;
    int nums = sctx->nums;
    int nchanged = 0;

    int dist = 0;
    bool found = false;
    bool outofrange = false;

    // Determine max. distance by counting the holes
    // which can never be used for the clue.
    int maxdist = o - nums;
    for (int i = si + di * (o - nums); i != ei; i += di) {
        if (sctx->state->holes[i] == kLatinHCross)
            --maxdist;
    }

    for (int i = si; i != ei; i += di) {
        // Rule out other possibilities near clue
        if (!found) {
            for (int j = 1; j <= nums; ++j) {
                if (j == clue)
                    continue;

                if (cube(i % o, i / o, j)) {
#ifdef STANDALONE_SOLVER
                    if (solver_show_working)
                        std::printf("Border %c (%d) rules out %c at %d,%d\n",
                                    clue + 'A' - 1, cd, j + 'A' - 1, i % o, i / o);
#endif
                    cube(i % o, i / o, j) = false;
                    ++nchanged;
                }
            }
        }

        if (sctx->state->holes[i] != kLatinHCross)
            found = true;

        // Rule out this possibility too far away from clue
        if (outofrange) {
            if (cube(i % o, i / o, clue)) {
#ifdef STANDALONE_SOLVER
                if (solver_show_working)
                    std::printf("Border %c is too far away from %d,%d\n",
                                clue + 'A' - 1, i % o, i / o);
#endif
                cube(i % o, i / o, clue) = false;
                ++nchanged;
            }
        }
        ++dist;

        if (sctx->state->holes[i] == kLatinHCircle || dist > maxdist)
            outofrange = true;
    }

    return nchanged;
}

int salad_letters_solver(struct latin_solver *solver, SolverCtx *sctx) {
    int nchanged = 0;
    int o = solver->o;
    int o2 = o * o;

    for (int i = 0; i < o; ++i) {
        // Top
        nchanged += salad_letters_solver_dir(solver, sctx, i, o, o2 + i, i);
        // Left
        nchanged += salad_letters_solver_dir(solver, sctx, i * o, 1, (i + 1) * o, i + o);
        // Bottom
        nchanged += salad_letters_solver_dir(solver, sctx, (o2 - o) + i, -o, i - o, i + o * 2);
        // Right
        nchanged += salad_letters_solver_dir(solver, sctx, (i + 1) * o - 1, -1, i * o - 1, i + o * 3);
    }

    return nchanged;
}

int salad_solver_easy(struct latin_solver *solver, void *vctx) {
    auto *ctx = static_cast<SolverCtx *>(vctx);
    int nchanged = 0;

    nchanged += latinholes_solver_sync(solver, ctx);
    if (ctx->state->params.mode == GAMEMODE_LETTERS)
        nchanged += salad_letters_solver(solver, ctx);
    nchanged += latinholes_solver_count(solver, ctx);

    return nchanged;
}

digit salad_scan_dir(const digit *grid, const char *holes,
                     int si, int di, int ei, bool direct) {
    for (int i = si; i != ei; i += di) {
        if (direct && grid[i] == 0 && holes[i] != kLatinHCross)
            return 0;
        if (grid[i] != 0 && grid[i] != static_cast<digit>(kLatinHCross))
            return grid[i];
    }
    return 0;
}

bool salad_checkborders(const State &state) {
    int o = state.params.order;
    int o2 = o * o;

    for (int i = 0; i < o; ++i) {
        // Top
        if (state.borderclues[i]) {
            digit c = salad_scan_dir(state.grid.data(), nullptr, i, o, o2 + i, false);
            if (c != state.borderclues[i]) return false;
        }
        // Left
        if (state.borderclues[i + o]) {
            digit c = salad_scan_dir(state.grid.data(), nullptr, i * o, 1, (i + 1) * o, false);
            if (c != state.borderclues[i + o]) return false;
        }
        // Bottom
        if (state.borderclues[i + o * 2]) {
            digit c = salad_scan_dir(state.grid.data(), nullptr, (o2 - o) + i, -o, i - o, false);
            if (c != state.borderclues[i + o * 2]) return false;
        }
        // Right
        if (state.borderclues[i + o * 3]) {
            digit c = salad_scan_dir(state.grid.data(), nullptr, (i + 1) * o - 1, -1, i * o - 1, false);
            if (c != state.borderclues[i + o * 3]) return false;
        }
    }

    return true;
}

bool salad_valid(struct latin_solver *, void *) {
    return true;
}

constexpr usersolver_t kSaladSolvers[] = {
    salad_solver_easy,
    nullptr,
};

int salad_solve(State &state, int maxdiff) {
    int o = state.params.order;
    int nums = state.params.nums;
    int o2 = o * o;
    SolverCtx ctx{&state, o, nums};

#ifdef STANDALONE_SOLVER
    if (solver_show_working)
        std::printf("Allocate solver\n");
#endif

    LatinSolverGuard guard(state.grid.data(), o);
    struct latin_solver *solver = &guard.solver;

    for (int i = 0; i < o2; ++i) {
        digit clue = state.gridclues[i];
        if (clue && clue != static_cast<digit>(kLatinHCross) &&
            clue != static_cast<digit>(kLatinHCircle)) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working)
                std::printf("Place clue %c at %d,%d\n", clue + '0', i % o, i / o);
#endif
            latin_solver_place(solver, i % o, i / o, clue);
        } else if (clue == static_cast<digit>(kLatinHCross)) {
            latinholes_solver_place_cross(solver, &ctx, i % o, i / o);
        } else if (clue == static_cast<digit>(kLatinHCircle)) {
            latinholes_solver_place_circle(solver, &ctx, i % o, i / o);
        }
    }

#ifdef STANDALONE_SOLVER
    if (solver_show_working)
        std::printf("Begin solver\n");
#endif

    bool solved = false;
    if (maxdiff != DIFF_HOLESONLY) {
        latin_solver_main(solver, maxdiff,
                          DIFF_EASY, DIFF_HARD, DIFF_HARD,
                          DIFF_HARD, DIFF_IMPOSSIBLE,
                          kSaladSolvers, salad_valid, &ctx, clone_ctx, free_ctx);
        solved = latinholes_check(state);
    } else {
        int holes = 0;
        int nchanged = 1;

#ifdef STANDALONE_SOLVER
        if (solver_show_working)
            std::printf("Check for holes only\n");
#endif

        while (nchanged) {
            nchanged = 0;
            nchanged += latinholes_solver_sync(solver, &ctx);
            nchanged += latinholes_solver_count(solver, &ctx);
        }

        for (int i = 0; i < o2; ++i) {
            if (state.holes[i] == kLatinHCross)
                ++holes;
        }

#ifdef STANDALONE_SOLVER
        if (solver_show_working)
            std::printf("Holes found: %d\n", holes);
#endif
        solved = (holes == (o - nums) * o);
    }

#ifdef STANDALONE_SOLVER
    if (solver_show_working)
        std::printf("Solution is %s\n", solved ? "valid" : "invalid");
#endif

    return solved ? 1 : 0;
}

std::unique_ptr<State> load_game(const Params &params, std::string_view desc, const char **fail) {
    int o = params.order;
    int nums = params.nums;
    int o2 = o * o;
    int ox4 = o * 4;

    auto ret = std::make_unique<State>(params);
    std::size_t idx = 0;

    // Read border clues
    if (params.mode == GAMEMODE_LETTERS) {
        int pos = 0;
        while (idx < desc.size() && desc[idx] != ',') {
            char c = desc[idx++];
            digit d = 0;
            if (pos >= ox4) {
                if (fail) *fail = "Border description is too long.";
                return nullptr;
            }

            if (c >= 'a' && c <= 'z') {
                pos += (c - 'a') + 1;
            } else if (c >= '1' && c <= '9') {
                d = static_cast<digit>(c - '0');
            } else if (c >= 'A' && c <= 'I') {
                d = static_cast<digit>((c - 'A') + 1);
            } else {
                if (fail) *fail = "Border description contains invalid characters.";
                return nullptr;
            }

            if (d > 0 && d <= nums) {
                ret->borderclues[pos] = d;
                ++pos;
            } else if (d > nums) {
                if (fail) *fail = "Border clue is out of range.";
                return nullptr;
            }
        }

        if (pos < ox4) {
            if (fail) *fail = "Description is too short.";
            return nullptr;
        }

        if (idx < desc.size() && desc[idx] == ',')
            ++idx;
    }

    // Read grid clues
    int pos = 0;
    while (idx < desc.size()) {
        char c = desc[idx++];
        digit d = 0;
        if (pos >= o2) {
            if (fail) *fail = "Grid description is too long.";
            return nullptr;
        }

        if (c >= 'a' && c <= 'z') {
            pos += (c - 'a') + 1;
        } else if (c >= '1' && c <= '9') {
            d = static_cast<digit>(c - '0');
        } else if (c >= 'A' && c <= 'I') {
            d = static_cast<digit>((c - 'A') + 1);
        } else if (c == 'O') {
            ret->gridclues[pos] = static_cast<digit>(kLatinHCircle);
            ret->holes[pos] = kLatinHCircle;
            ++pos;
        } else if (c == 'X') {
            ret->gridclues[pos] = static_cast<digit>(kLatinHCross);
            ret->holes[pos] = kLatinHCross;
            ++pos;
        } else {
            if (fail) *fail = "Grid description contains invalid characters.";
            return nullptr;
        }

        if (d > 0 && d <= nums) {
            ret->gridclues[pos] = d;
            ret->grid[pos] = d;
            ret->holes[pos] = kLatinHCircle;
            ++pos;
        } else if (d > nums) {
            if (fail) *fail = "Grid clue is out of range.";
            return nullptr;
        }
    }

    if (pos > 0 && pos < o2) {
        if (fail) *fail = "Description is too short.";
        return nullptr;
    }

    return ret;
}

std::string salad_serialize(std::span<const digit> input, char base) {
    std::string ret;
    ret.reserve(input.size());
    int run = 0;
    for (digit v : input) {
        if (v != 0) {
            if (run) {
                ret.push_back(static_cast<char>(('a' - 1) + run));
                run = 0;
            }
            if (v == static_cast<digit>(kLatinHCross))
                ret.push_back('X');
            else if (v == static_cast<digit>(kLatinHCircle))
                ret.push_back('O');
            else
                ret.push_back(static_cast<char>(v + base));
        } else {
            if (run == 26) {
                ret.push_back(static_cast<char>(('a' - 1) + run));
                run = 0;
            }
            ++run;
        }
    }
    if (run)
        ret.push_back(static_cast<char>(('a' - 1) + run));
    return ret;
}

void salad_strip_clues(State &state, Random rs, std::span<digit> clues, int diff) {
    int m = static_cast<int>(clues.size());
    std::vector<int> spaces(static_cast<std::size_t>(m));
    for (int i = 0; i < m; ++i)
        spaces[i] = i;
    rs.shuffle<int>(spaces);

    for (int j : spaces) {
        digit temp = clues[j];
        if (temp == 0)
            continue;

        clues[j] = 0;
        state.grid.fill(0);
        state.holes.fill(0);

        if (!salad_solve(state, diff))
            clues[j] = temp;
    }
}

/* ********* *
 * Generator *
 * ********* */

std::string salad_new_numbers_desc(const Params &params, Random rs) {
    int o = params.order;
    int o2 = o * o;
    int nums = params.nums;
    int diff = params.diff;
    std::vector<int> spaces(static_cast<std::size_t>(o2));

    while (true) {
        State state(params);
        {
            std::unique_ptr<digit, CDeleter> grid(latin_generate(o, rs.raw()));
            for (int i = 0; i < o2; ++i) {
                state.gridclues[i] = (grid.get()[i] > nums)
                    ? static_cast<digit>(kLatinHCross)
                    : grid.get()[i];
            }
        }

        // Remove grid clues
        for (int i = 0; i < o2; ++i)
            spaces[i] = i;
        rs.shuffle<int>(spaces);

        for (int j : spaces) {
            digit temp = state.gridclues[j];
            if (temp == 0)
                continue;

            // Remove the hole or the number on a ball
            if (temp == static_cast<digit>(kLatinHCross) ||
                temp == static_cast<digit>(kLatinHCircle))
                state.gridclues[j] = 0;
            else
                state.gridclues[j] = static_cast<digit>(kLatinHCircle);

            state.grid.fill(0);
            state.holes.fill(0);

            if (!salad_solve(state, diff)) {
                state.gridclues[j] = temp;
                continue;
            }

            // See if we can remove the entire ball
            temp = state.gridclues[j];
            if (temp == 0)
                continue;

            state.gridclues[j] = 0;
            state.grid.fill(0);
            state.holes.fill(0);

            if (!salad_solve(state, diff))
                state.gridclues[j] = temp;
        }

        // Quality check: See if all the holes can be placed
        // at the start, without entering numbers. If yes,
        // the puzzle is thrown away.
        state.grid.fill(0);
        state.holes.fill(0);
        if (!salad_solve(state, DIFF_HOLESONLY))
            return salad_serialize({state.gridclues.data(), static_cast<std::size_t>(o2)}, '0');
    }
}

std::string salad_new_letters_desc(const Params &params, Random rs) {
    int o = params.order;
    int o2 = o * o;
    int ox4 = o * 4;
    int nums = params.nums;
    int diff = params.diff;
    bool nogrid = (o < 8);

    while (true) {
        State state(params);
        {
            std::unique_ptr<digit, CDeleter> grid(latin_generate(o, rs.raw()));
            for (int i = 0; i < o2; ++i) {
                state.gridclues[i] = (grid.get()[i] <= nums)
                    ? grid.get()[i]
                    : static_cast<digit>(kLatinHCross);
            }
        }

        // Add border clues
        for (int i = 0; i < o; ++i) {
            // Top
            state.borderclues[i] = salad_scan_dir(state.gridclues.data(), nullptr, i, o, o2 + i, false);
            // Left
            state.borderclues[i + o] = salad_scan_dir(state.gridclues.data(), nullptr, i * o, 1, (i + 1) * o, false);
            // Bottom
            state.borderclues[i + o * 2] = salad_scan_dir(state.gridclues.data(), nullptr, (o2 - o) + i, -o, i - o, false);
            // Right
            state.borderclues[i + o * 3] = salad_scan_dir(state.gridclues.data(), nullptr, (i + 1) * o - 1, -1, i * o - 1, false);
        }

        if (nogrid) {
            // Remove all grid clues, and attempt to solve it
            state.gridclues.fill(0);
            state.grid.fill(0);
            state.holes.fill(0);
            if (!salad_solve(state, diff))
                continue;
        } else {
            // Remove grid clues, with full border clues
            salad_strip_clues(state, rs, {state.gridclues.data(), static_cast<std::size_t>(o2)}, diff);
        }

        // Remove border clues
        salad_strip_clues(state, rs, {state.borderclues.data(), static_cast<std::size_t>(ox4)}, diff);

        // Encode game
        std::string borderstr = salad_serialize(state.borderclues, 'A' - 1);
        std::string gridstr = salad_serialize({state.gridclues.data(), static_cast<std::size_t>(o2)}, 'A' - 1);
        return borderstr + "," + gridstr;
    }
}

/* ********* *
 * Rendering *
 * ********* */

void salad_draw_pencil(Drawing dr, const State &state, int x, int y,
                       char base, int tilesize, int tx, int ty) {
    int mmx = state.params.nums + 1;
    unsigned int cell_marks = state.marks(x, y);
    int nhints = 0;
    for (int i = 0; i < mmx; ++i) {
        if (cell_marks & (1u << i)) ++nhints;
    }

    int hw = 1;
    while (hw * hw < nhints) ++hw;
    if (hw < 3) hw = 3;
    int hh = (nhints + hw - 1) / hw;
    if (hh < 2) hh = 2;
    int hmax = std::max(hw, hh);
    int fontsz = tilesize / (hmax * (11 - hmax) / 8);

    char str[2] = {0, '\0'};
    for (int i = 0, j = 0; i < mmx; ++i) {
        if (cell_marks & (1u << i)) {
            int hx = j % hw;
            int hy = j / hw;
            str[0] = (i == mmx - 1) ? 'X' : static_cast<char>(base + i + 1);
            dr.text(tx + (4 * hx + 3) * tilesize / (4 * hw + 2),
                    ty + (4 * hy + 3) * tilesize / (4 * hh + 2),
                    FONT_VARIABLE, fontsz,
                    ALIGN_VCENTRE | ALIGN_HCENTRE, COL_PENCIL, str);
            ++j;
        }
    }
}

void salad_set_drawflags(DrawState &ds, const UI &ui, const State &state, bool hshow) {
    int o = state.params.order;
    int nums = state.params.nums;
    int o2 = o * o;

    // Count numbers
    std::fill(ds.rowcount.begin(), ds.rowcount.end(), 0);
    std::fill(ds.colcount.begin(), ds.colcount.end(), 0);
    for (int x = 0; x < o; ++x) {
        for (int y = 0; y < o; ++y) {
            if (state.holes(x, y) == kLatinHCross) {
                ++ds.rowcount[y + nums * o];
                ++ds.colcount[x + nums * o];
            } else if (state.grid(x, y)) {
                digit d = state.grid(x, y) - 1;
                ++ds.rowcount[y + d * o];
                ++ds.colcount[x + d * o];
            }
        }
    }

    // Grid flags
    for (int x = 0; x < o; ++x) {
        for (int y = 0; y < o; ++y) {
            int i = y * o + x;
            ds.gridfs[i] &= ~kFdMask;

            if (hshow && ui.hx == x && ui.hy == y)
                ds.gridfs[i] |= ui.hpencil ? kFdPencil : kFdCursor;

            digit d = state.grid[i];
            if (state.holes[i] == kLatinHCross &&
                (ds.rowcount[y + nums * o] > o - nums || ds.colcount[x + nums * o] > o - nums)) {
                ds.gridfs[i] |= kFdError;
            } else if (d > 0 &&
                       (ds.rowcount[y + (d - 1) * o] > 1 || ds.colcount[x + (d - 1) * o] > 1)) {
                ds.gridfs[i] |= kFdError;
            }

            if (state.holes[i] == kLatinHCross)
                ds.gridfs[i] |= kFdCross;
            if (state.holes[i] == kLatinHCircle)
                ds.gridfs[i] |= kFdCircle;
        }
    }

    // Check border clues
    auto update_border = [&](int idx, int si, int di, int ei) {
        if (state.borderclues[idx]) {
            digit c = salad_scan_dir(state.grid.data(), state.holes.data(), si, di, ei, true);
            if (c && c != state.borderclues[idx])
                ds.borderfs[idx] |= kFdError;
            else
                ds.borderfs[idx] &= ~kFdError;
        }
    };

    for (int i = 0; i < o; ++i) {
        update_border(i, i, o, o2 + i);
        update_border(i + o, i * o, 1, (i + 1) * o);
        update_border(i + o * 2, (o2 - o) + i, -o, i - o);
        update_border(i + o * 3, (i + 1) * o - 1, -1, i * o - 1);
    }
}

void salad_draw_balls(Drawing dr, const DrawState &ds, int x, int y,
                      int flash, const State &state) {
    int mode = state.params.mode;
    int i = x + y * state.params.order;
    if (mode == GAMEMODE_LETTERS && state.grid[i] != 0)
        return;
    if (state.holes[i] != kLatinHCircle)
        return;

    int ts = ds.tilesize;
    int tx = (x + 1) * ts + ts / 2;
    int ty = (y + 1) * ts + ts / 2;

    int bgcolor;
    if (mode == GAMEMODE_NUMBERS) {
        bgcolor = ((x + y) % 3 == flash ? COL_BACKGROUND :
                   (x + y + 1) % 3 == flash ? COL_LOWLIGHT :
                   state.gridclues[i] ? COL_I_BALLBG : COL_G_BALLBG);
    } else {
        bgcolor = (ds.gridfs[i] & kFdCursor) ? COL_LOWLIGHT : COL_BACKGROUND;
    }
    int color = state.gridclues[i] ? COL_I_BALL : COL_G_BALL;

    dr.circle(tx, ty, static_cast<int>(ts * 0.4), color, color);
    dr.circle(tx, ty, static_cast<int>(ts * 0.38), bgcolor, color);
}

void salad_draw_cross(Drawing dr, const DrawState &ds, int x, int y,
                      float thick, const State &state) {
    int i = x + y * state.params.order;
    if (state.holes[i] != kLatinHCross)
        return;

    int ts = ds.tilesize;
    int tx = (x + 1) * ts;
    int ty = (y + 1) * ts;

    int color = state.gridclues[i] ? COL_I_HOLE :
                (ds.gridfs[i] & kFdError) ? COL_E_HOLE : COL_G_HOLE;

    dr.thick_line(thick,
                  tx + ts * 0.2f, ty + ts * 0.2f,
                  tx + ts * 0.8f, ty + ts * 0.8f,
                  color);
    dr.thick_line(thick,
                  tx + ts * 0.2f, ty + ts * 0.8f,
                  tx + ts * 0.8f, ty + ts * 0.2f,
                  color);
}

} // namespace

class SaladGame final : public Game {
public:
    const char *name() const override { return "Salad"; }
    const char *winhelp_topic() const override { return "games.salad"; }
    const char *htmlhelp_topic() const override { return "salad"; }
    int preferred_tilesize() const override { return kDefaultTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_request_keys() const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
#ifndef STYLUS_BASED
    bool wants_statusbar() const override { return true; }
#else
    bool wants_statusbar() const override { return false; }
#endif
    bool is_timed() const override { return false; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        const auto &[order, nums, mode, diff] = kPresets[0];
        return std::make_unique<Params>(order, nums, mode, diff);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &[order, nums, mode, diff] : kPresets) {
            char buf[64];
            if (mode == GAMEMODE_LETTERS)
                std::snprintf(buf, sizeof(buf), "Letters: %dx%d A~%c", order, order, nums + 'A' - 1);
            else
                std::snprintf(buf, sizeof(buf), "Numbers: %dx%d 1~%c", order, order, nums + '0');
            out.push_back({buf, std::make_unique<Params>(order, nums, mode, diff)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();
        params.order = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;

        if (*p == 'n') {
            ++p;
            params.nums = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        }

        if (*p == 'B') {
            params.mode = GAMEMODE_NUMBERS;
            ++p;
        } else if (*p == 'L') {
            params.mode = GAMEMODE_LETTERS;
            ++p;
        }

        if (*p == 'd') {
            ++p;
            params.diff = DIFFCOUNT + 1; // invalid unless matched
            if (*p) {
                for (int i = 0; i < DIFFCOUNT; ++i) {
                    if (*p == kDiffChars[i])
                        params.diff = i;
                }
                ++p;
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.order) + "n" + std::to_string(p.nums) +
                          (p.mode == GAMEMODE_LETTERS ? 'L' : 'B');
        if (full) {
            ret.push_back('d');
            ret.push_back(kDiffChars[p.diff]);
        }
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::choices("Game Mode", ":ABC End View:Number Ball", p.mode),
            ConfigField::integer("Size (s*s)", p.order),
            ConfigField::integer("Symbols", p.nums),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        auto ret = std::make_unique<Params>();
        ret->mode = cfg[0].selected;
        ret->order = std::atoi(cfg[1].sval.c_str());
        ret->nums = std::atoi(cfg[2].sval.c_str());
        ret->diff = cfg[3].selected;
        return ret;
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.nums < 2)
            return "Symbols must be at least 2.";
        if (p.nums >= p.order)
            return "Symbols must be lower than the size.";
        if (p.order < 3)
            return "Size must be at least 3.";
        if (p.nums > 9)
            return "Symbols must be no more than 9.";
        if (p.diff < 0 || p.diff >= DIFFCOUNT)
            return "Unknown difficulty rating";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.mode == GAMEMODE_NUMBERS)
            return salad_new_numbers_desc(p, rs);
        return salad_new_letters_desc(p, rs);
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        const char *fail = nullptr;
        load_game(p, desc, &fail);
        return fail;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        const char *fail = nullptr;
        auto state = load_game(p, desc, &fail);
        assert(state);
        return state;
    }

    std::optional<std::string> solve(const GameState &orig, const GameState &,
                                     const char *, const char **error) const override {
        State solved(static_cast<const State &>(orig));
        if (!salad_solve(solved, DIFF_HARD)) {
            if (error) *error = "No solution found.";
            return std::nullopt;
        }

        int o = solved.params.order;
        int o2 = o * o;
        std::string ret;
        ret.reserve(static_cast<std::size_t>(o2 + 1));
        ret.push_back('S');
        for (int i = 0; i < o2; ++i) {
            if (solved.grid[i] && solved.holes[i] != kLatinHCross)
                ret.push_back(static_cast<char>(solved.grid[i] + '0'));
            else
                ret.push_back('X');
        }
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        int o = state.params.order;
        int mode = state.params.mode;
        int lr = 8 + o * 2;
        int s = lr * (o + 4);

        std::string ret(static_cast<std::size_t>(s), ' ');

        // Place newlines
        for (int i = 1; i <= o + 4; ++i)
            ret[lr * i - 1] = '\n';

        // Draw corners
        ret[lr + 2] = '+';
        ret[lr * 2 - 4] = '+';
        ret[lr * (o + 2) + 2] = '+';
        ret[lr * (o + 3) - 4] = '+';

        // Draw horizontal border
        for (int i = 3; i < lr - 4; ++i) {
            ret[i + lr] = '-';
            ret[i + lr * (o + 2)] = '-';
        }

        // Draw vertical border
        for (int i = 2; i < 2 + o; ++i) {
            ret[i * lr + 2] = '|';
            ret[i * lr + o * 2 + 4] = '|';
        }

        // Draw grid
        for (int i = 0; i < o; ++i) {
            for (int j = 0; j < o; ++j) {
                digit d = state.grid(j, i);
                char hole = state.holes(j, i);
                char c;
                if (hole == kLatinHCross)
                    c = 'x';
                else if (!d)
                    c = (hole == kLatinHCircle) ? 'O' : '.';
                else
                    c = static_cast<char>((mode == GAMEMODE_LETTERS ? 'A' + d - 1 : '0' + d));
                ret[(i + 2) * lr + 2 * j + 4] = c;
            }
        }

        // Draw border clues
        for (int i = 0; i < o; ++i) {
            if (state.borderclues[i])
                ret[i * 2 + 4] = static_cast<char>(state.borderclues[i] + 'A' - 1);
            if (state.borderclues[i + o])
                ret[(i + 2) * lr] = static_cast<char>(state.borderclues[i + o] + 'A' - 1);
            if (state.borderclues[i + o * 2])
                ret[i * 2 + 4 + lr * (o + 3)] = static_cast<char>(state.borderclues[i + o * 2] + 'A' - 1);
            if (state.borderclues[i + o * 3])
                ret[(i + 3) * lr - 2] = static_cast<char>(state.borderclues[i + o * 3] + 'A' - 1);
        }

        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        return std::make_unique<UI>();
    }

    std::vector<KeyLabel> request_keys(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        int n = p.nums;
        char base = (p.mode == GAMEMODE_LETTERS) ? 'A' : '1';
        std::vector<KeyLabel> keys;
        keys.reserve(static_cast<std::size_t>(n + 3));
        for (int i = 0; i < n; ++i)
            keys.push_back({std::nullopt, base + i});
        keys.push_back({std::nullopt, 'X'});
        keys.push_back({std::nullopt, 'O'});
        keys.push_back({std::nullopt, '\b'});
        return keys;
    }

    const char *current_key_label(const GameUI &gui, const GameState &, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        if (ui.hshow && button == CURSOR_SELECT)
            return ui.hpencil ? "Ink" : "Pencil";
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        int o = state.params.order;
        int nums = state.params.nums;
        int pos = ui.hx + o * ui.hy;
        int gx = ds.from_coord(x);
        int gy = ds.from_coord(y);

        button &= ~MOD_MASK;

        auto make_cell_move = [](char prefix, int cx, int cy, char val) {
            return MoveResult::move(std::string(1, prefix) + std::to_string(cx) + "," +
                                    std::to_string(cy) + "," + std::string(1, val));
        };

        if (gx >= 0 && gx < o && gy >= 0 && gy < o) {
            if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
                bool newpencil = (button == RIGHT_BUTTON);

                if (state.gridclues(gx, gy) == 0 ||
                    state.gridclues(gx, gy) == static_cast<digit>(kLatinHCircle)) {
                    if (ui.hx != gx || ui.hy != gy) {
                        ui.hx = gx;
                        ui.hy = gy;
                        ui.hpencil = newpencil;
                        ui.hcursor = false;
                        ui.hshow = true;
                    } else if (!ui.hshow) {
                        ui.hshow = true;
                        ui.hpencil = newpencil;
                    } else if (newpencil == ui.hpencil) {
                        ui.hpencil = !newpencil;
                    } else {
                        ui.hshow = false;
                    }
                } else {
                    ui.hshow = false;
                }
                return MoveResult::ui_update();
            }

            // Quick add Circle or Hole
            if (button == MIDDLE_BUTTON && state.gridclues(gx, gy) == 0) {
                if (state.holes(gx, gy) == 0) {
                    ui.hshow = false;
                    return make_cell_move('R', gx, gy, 'O');
                }
                if (state.holes(gx, gy) == kLatinHCircle && state.grid(gx, gy) == 0) {
                    ui.hshow = false;
                    return make_cell_move('R', gx, gy, 'X');
                }
                if (state.holes(gx, gy) == kLatinHCross) {
                    ui.hshow = false;
                    return make_cell_move('R', gx, gy, '-');
                }
            }
        }

        // Keyboard move
        if (IS_CURSOR_MOVE(button)) {
            gx = ui.hx;
            gy = ui.hy;
            move_cursor(button, &gx, &gy, o, o, false, nullptr);
            ui.hx = gx;
            ui.hy = gy;
            ui.hshow = ui.hcursor = true;
            return MoveResult::ui_update();
        }

        // Keyboard change pencil cursor
        if (ui.hshow && button == CURSOR_SELECT) {
            ui.hpencil = !ui.hpencil;
            ui.hcursor = true;
            return MoveResult::ui_update();
        }

        if (ui.hshow && (state.gridclues[pos] == 0 ||
                         state.gridclues[pos] == static_cast<digit>(kLatinHCircle))) {
            if ((button >= '0' && button <= '9') ||
                (button >= 'a' && button <= 'i') ||
                (button >= 'A' && button <= 'I') ||
                button == '\b') {
                digit d = 0;

                if (button >= '1' && button <= '9') {
                    d = static_cast<digit>(button - '0');
                    if (d > nums) return MoveResult::none();
                }
                if (button >= 'a' && button <= 'i') {
                    d = static_cast<digit>(button - 'a' + 1);
                    if (d > nums) return MoveResult::none();
                }
                if (button >= 'A' && button <= 'I') {
                    d = static_cast<digit>(button - 'A' + 1);
                    if (d > nums) return MoveResult::none();
                }

                char prefix = ui.hpencil ? 'P' : 'R';
                char val = d ? static_cast<char>(d + '0') : '-';
                if (!ui.hcursor && !ui.hpencil)
                    ui.hshow = false;
                return make_cell_move(prefix, ui.hx, ui.hy, val);
            }

            if (button == 'X' || button == 'x' || button == '-' || button == '_') {
                if (state.gridclues[pos] == static_cast<digit>(kLatinHCircle))
                    return MoveResult::none();
                char prefix = ui.hpencil ? 'P' : 'R';
                if (!ui.hcursor && !ui.hpencil)
                    ui.hshow = false;
                return make_cell_move(prefix, ui.hx, ui.hy, 'X');
            }

            if (button == 'O' || button == 'o' || button == '+' || button == '=') {
                if (state.gridclues[pos] == static_cast<digit>(kLatinHCircle) && ui.hpencil)
                    return MoveResult::none();
                if (state.grid[pos] != 0 && ui.hpencil)
                    return MoveResult::none();
                char prefix = ui.hpencil ? 'P' : 'R';
                if (!ui.hcursor && !ui.hpencil)
                    ui.hshow = false;
                return make_cell_move(prefix, ui.hx, ui.hy, 'O');
            }
        }

        if (button == 'm' || button == 'M') {
            unsigned int allmarks = (1u << (nums + 1)) - 1u;
            unsigned int marks = (1u << nums) - 1u;
            for (int i = 0; i < o * o; ++i) {
                if (!state.grid[i] && state.holes[i] != kLatinHCross &&
                    state.marks[i] != (state.holes[i] == kLatinHCircle ? marks : allmarks))
                    return MoveResult::move("M");
            }
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &state = static_cast<const State &>(gs);
        if (move.empty())
            return nullptr;

        int o = state.params.order;
        int nums = state.params.nums;

        // Auto-solve game
        if (move[0] == 'S') {
            if (move.size() < static_cast<std::size_t>(1 + o * o))
                return nullptr;
            auto ret = std::make_unique<State>(state);
            for (int i = 0; i < o * o; ++i) {
                char c = move[static_cast<std::size_t>(1 + i)];
                if (c >= '1' && c <= '9') {
                    ret->grid[i] = static_cast<digit>(c - '0');
                    ret->holes[i] = kLatinHCircle;
                } else if (c == 'X') {
                    ret->grid[i] = 0;
                    ret->holes[i] = kLatinHCross;
                } else {
                    return nullptr;
                }
            }
            ret->completed = ret->cheated = true;
            return ret;
        }

        // Write number or pencil mark in square
        int x = 0, y = 0;
        char c = 0;
        std::string mstr(move);
        if ((move[0] == 'P' || move[0] == 'R') &&
            std::sscanf(mstr.c_str() + 1, "%d,%d,%c", &x, &y, &c) == 3) {
            if (x < 0 || x >= o || y < 0 || y >= o)
                return nullptr;

            auto ret = std::make_unique<State>(state);

            if (c == '-') {
                // If square is already empty, remove pencil marks
                if (!ret->grid(x, y) && ret->holes(x, y) != kLatinHCross)
                    ret->marks(x, y) = 0;

                ret->grid(x, y) = 0;
                if (ret->gridclues(x, y) != static_cast<digit>(kLatinHCircle))
                    ret->holes(x, y) = 0;
            } else if (move[0] == 'R' && c != 'X' && c != 'O') {
                digit d = static_cast<digit>(c - '0');
                ret->grid(x, y) = d;
                ret->holes(x, y) = kLatinHCircle;
            } else if (move[0] == 'P' && c != 'X' && c != 'O') {
                digit d = static_cast<digit>(c - '1');
                ret->marks(x, y) ^= (1u << d);
            } else if (move[0] == 'R' && c == 'X') {
                ret->grid(x, y) = 0;
                ret->holes(x, y) = kLatinHCross;
            } else if (move[0] == 'P' && c == 'X') {
                ret->marks(x, y) ^= (1u << nums);
            } else if (move[0] == 'R' && c == 'O') {
                ret->grid(x, y) = 0;
                ret->holes(x, y) = kLatinHCircle;
            } else if (move[0] == 'P' && c == 'O') {
                if (ret->holes(x, y) == 0)
                    ret->holes(x, y) = kLatinHCircle;
                else if (ret->holes(x, y) == kLatinHCircle)
                    ret->holes(x, y) = 0;
            }

            if (latinholes_check(*ret) && salad_checkborders(*ret))
                ret->completed = true;

            return ret;
        }

        // Fill in every possible mark. If a square has a circle set,
        // don't include a mark for a cross.
        if (move[0] == 'M') {
            unsigned int allmarks = (1u << (nums + 1)) - 1u;
            unsigned int marks = (1u << nums) - 1u;
            auto ret = std::make_unique<State>(state);
            for (int i = 0; i < o * o; ++i) {
                if (!state.grid[i] && state.holes[i] != kLatinHCross)
                    ret->marks[i] = (state.holes[i] == kLatinHCircle) ? marks : allmarks;
            }
            return ret;
        }

        return nullptr;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.hshow) {
            *x = (ui.hx + 1) * ds.tilesize;
            *y = (ui.hy + 1) * ds.tilesize;
            *w = *h = ds.tilesize;
        }
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        x = y = (p.order + 2) * tilesize;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        ds.tilesize = tilesize;
        ds.redraw = true;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);

        ret[COL_BORDER] = {0.0f, 0.0f, 0.0f};
        ret[COL_BORDERCLUE] = {0.0f, 0.0f, 0.0f};
        ret[COL_PENCIL] = {0.5f * ret[COL_BACKGROUND].r,
                           0.5f * ret[COL_BACKGROUND].g,
                           ret[COL_BACKGROUND].b};

        // Immutable colors
        ret[COL_I_NUM] = {0.0f, 0.0f, 0.0f};
        ret[COL_I_HOLE] = {0.0f, 0.0f, 0.0f};
        ret[COL_I_BALL] = {0.0f, 0.0f, 0.0f};
        ret[COL_I_BALLBG] = {1.0f, 1.0f, 1.0f};

        // Guess colors
        ret[COL_G_NUM] = {0.0f, 0.5f, 0.0f};
        ret[COL_G_HOLE] = {0.0f, 0.25f, 0.0f};
        ret[COL_G_BALL] = {0.0f, 0.1f, 0.0f};
        ret[COL_G_BALLBG] = {0.95f, 1.0f, 0.95f};

        // Error colors
        ret[COL_E_BORDERCLUE] = {1.0f, 0.0f, 0.0f};
        ret[COL_E_NUM] = {1.0f, 0.0f, 0.0f};
        ret[COL_E_HOLE] = {1.0f, 0.0f, 0.0f};

        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        int o = state.params.order;
        int o2 = o * o;
        int ox4 = o * 4;

        auto ds = std::make_unique<DrawState>();
        ds->tilesize = kDefaultTileSize;
        ds->redraw = true;
        ds->oldflash = -1;
        ds->gridfs.resize(o, o, 0);
        ds->grid.resize(o, o, 0);
        ds->marks.resize(o, o, 0);
        ds->borderfs.assign(static_cast<std::size_t>(ox4), 0);
        ds->oldgridfs.resize(o, o, ~0);
        ds->oldborderfs.assign(static_cast<std::size_t>(ox4), ~0);
        ds->rowcount.assign(static_cast<std::size_t>(o2), 0);
        ds->colcount.assign(static_cast<std::size_t>(o2), 0);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        int mode = state.params.mode;
        int o = state.params.order;
        int ts = ds.tilesize;
        char base = (mode == GAMEMODE_LETTERS) ? ('A' - 1) : '0';
        bool hshow = ui.hshow;
        float thick = (ts <= 21) ? 1.0f : 2.5f;

        int flash = -1;
        if (flashtime > 0.0f) {
            flash = static_cast<int>(flashtime / kFlashFrame) % 3;
            hshow = false;
        }

        if (ds.redraw) {
            dr.rect(0, 0, (o + 2) * ts, (o + 2) * ts, COL_BACKGROUND);
#ifndef STYLUS_BASED
            char statusbuf[80];
            std::snprintf(statusbuf, sizeof(statusbuf), "%c~%c", base + 1, base + state.params.nums);
            dr.status_bar(statusbuf);
#endif
            dr.update(0, 0, (o + 2) * ts, (o + 2) * ts);
        }

        salad_set_drawflags(ds, ui, state, hshow);

        char buf[2] = {0, '\0'};
        for (int x = 0; x < o; ++x) {
            for (int y = 0; y < o; ++y) {
                int tx = (x + 1) * ts;
                int ty = (y + 1) * ts;
                int i = x + y * o;

                if (!ds.redraw && ds.oldgridfs[i] == ds.gridfs[i] &&
                    ds.grid[i] == state.grid[i] &&
                    ds.marks[i] == state.marks[i] &&
                    ds.oldflash == flash)
                    continue;

                ds.oldgridfs[i] = ds.gridfs[i];
                ds.grid[i] = state.grid[i];
                ds.marks[i] = state.marks[i];

                dr.update(tx, ty, ts, ts);

                // Draw background / flash
                if (mode == GAMEMODE_LETTERS && flash >= 0) {
                    int color = ((x + y) % 3 == flash ? COL_BACKGROUND :
                                 (x + y + 1) % 3 == flash ? COL_LOWLIGHT : COL_HIGHLIGHT);
                    dr.rect(tx, ty, ts, ts, color);
                } else {
                    dr.rect(tx, ty, ts, ts, COL_BACKGROUND);
                }

                // Draw cursor
                if (flash == -1 && (ds.gridfs[i] & kFdPencil)) {
                    std::array<int, 6> coords = {
                        tx, ty,
                        tx + ts / 2, ty,
                        tx, ty + ts / 2
                    };
                    dr.polygon(coords, COL_LOWLIGHT, COL_LOWLIGHT);
                } else if (flash == -1 && (ds.gridfs[i] & kFdCursor)) {
                    dr.rect(tx, ty, ts, ts, COL_LOWLIGHT);
                }

                // Cell border
                std::array<int, 8> sqc = {
                    tx, ty - 1,
                    tx + ts, ty - 1,
                    tx + ts, ty + ts - 1,
                    tx, ty + ts - 1
                };
                dr.polygon(sqc, -1, COL_BORDER);

                if (ds.gridfs[i] & kFdCircle)
                    salad_draw_balls(dr, ds, x, y, flash, state);
                else if (ds.gridfs[i] & kFdCross)
                    salad_draw_cross(dr, ds, x, y, thick, state);

                // Draw pencil marks or number/letter
                if (state.grid[i] == 0 && state.holes[i] != kLatinHCross) {
                    if (state.holes[i] == kLatinHCircle) {
                        salad_draw_pencil(dr, state, x, y, base,
                                          static_cast<int>(ts * 0.8f),
                                          static_cast<int>((x + 1.1f) * ts),
                                          static_cast<int>((y + 1.1f) * ts));
                    } else {
                        salad_draw_pencil(dr, state, x, y, base, ts, tx, ty);
                    }
                } else if (state.grid[i] != 0) {
                    int color = (state.gridclues[i] > 0 && state.gridclues[i] <= o) ? COL_I_NUM :
                                (ds.gridfs[i] & kFdError) ? COL_E_NUM : COL_G_NUM;
                    buf[0] = static_cast<char>(state.grid[i] + base);
                    dr.text(tx + ts / 2, ty + ts / 2,
                            FONT_VARIABLE, ts / 2, ALIGN_HCENTRE | ALIGN_VCENTRE, color, buf);
                }
            }
        }

        // Draw border clues
        auto draw_border_clue = [&](int j, int tx, int ty, int rx, int ry, int rw, int rh) {
            if (state.borderclues[j] != 0 && ds.borderfs[j] != ds.oldborderfs[j]) {
                int color = (ds.borderfs[j] & kFdError) ? COL_E_BORDERCLUE : COL_BORDERCLUE;
                dr.rect(rx, ry, rw, rh, COL_BACKGROUND);
                dr.update(rx, ry, rx + rw, ry + rh);
                buf[0] = static_cast<char>(state.borderclues[j] + base);
                dr.text(tx + ts / 2, ty + ts / 2,
                        FONT_VARIABLE, ts / 2, ALIGN_HCENTRE | ALIGN_VCENTRE, color, buf);
                ds.oldborderfs[j] = ds.borderfs[j];
            }
        };

        for (int i = 0; i < o; ++i) {
            // Top
            draw_border_clue(i, (i + 1) * ts, 0, (i + 1) * ts, 0, ts - 1, ts - 1);
            // Left
            draw_border_clue(i + o, 0, (i + 1) * ts, 0, (i + 1) * ts, ts - 1, ts - 1);
            // Bottom
            draw_border_clue(i + o * 2, (i + 1) * ts, (o + 1) * ts,
                             (i + 1) * ts, (o + 1) * ts, ts - 1, ts - 1);
            // Right
            draw_border_clue(i + o * 3, (o + 1) * ts, (i + 1) * ts,
                             (o + 1) * ts + 1, (i + 1) * ts + 1, ts - 2, ts - 2);
        }

        ds.redraw = false;
        ds.oldflash = flash;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed && !oldst.cheated && !newst.cheated)
            return kFlashTime;
        return 0.0f;
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    bool timing_state(const GameState &, GameUI *) const override {
        return true;
    }

    void print_size(const GameParams &gp, const GameUI *ui, float *x, float *y) const override {
        int pw = 0, ph = 0;
        // Add an extra line for the character range
        // (which would normally be in the statusbar)
        compute_size(gp, kPrintSquareSize, ui, pw, ph);
        *x = pw / 100.0f;
        *y = (ph + kPrintSquareSize) / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int o = state.params.order;
        int mode = state.params.mode;
        char base = (mode == GAMEMODE_LETTERS) ? ('A' - 1) : '0';

        int ink = print_mono_colour(dr.raw(), 0);
        int paper = print_mono_colour(dr.raw(), 1);

        // Draw character range
        {
            int tx = tilesize / 2;
            int ty = (o + 1) * tilesize + tilesize / 2;
            char rangebuf[80];
            std::snprintf(rangebuf, sizeof(rangebuf), "%c~%c", base + 1, base + state.params.nums);
            dr.text(tx + tilesize / 2, ty + tilesize / 2,
                    FONT_VARIABLE, tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE,
                    ink, rangebuf);
        }

        char buf[2] = {0, '\0'};

        // Draw border clues
        for (int i = 0; i < o; ++i) {
            if (state.borderclues[i] != 0) {
                buf[0] = static_cast<char>(state.borderclues[i] + base);
                dr.text((i + 1) * tilesize, 0,
                        FONT_VARIABLE, tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE, ink, buf);
            }
            if (state.borderclues[i + o] != 0) {
                buf[0] = static_cast<char>(state.borderclues[i + o] + base);
                dr.text(0, (i + 1) * tilesize,
                        FONT_VARIABLE, tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE, ink, buf);
            }
            if (state.borderclues[i + o * 2] != 0) {
                buf[0] = static_cast<char>(state.borderclues[i + o * 2] + base);
                dr.text((i + 1) * tilesize, (o + 1) * tilesize,
                        FONT_VARIABLE, tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE, ink, buf);
            }
            if (state.borderclues[i + o * 3] != 0) {
                buf[0] = static_cast<char>(state.borderclues[i + o * 3] + base);
                dr.text((o + 1) * tilesize, (i + 1) * tilesize,
                        FONT_VARIABLE, tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE, ink, buf);
            }
        }

        // Draw grid
        for (int x = 0; x < o; ++x) {
            for (int y = 0; y < o; ++y) {
                int tx = x * tilesize + tilesize / 2;
                int ty = y * tilesize + tilesize / 2;

                std::array<int, 8> coords = {
                    tx, ty - 1,
                    tx + tilesize, ty - 1,
                    tx + tilesize, ty + tilesize - 1,
                    tx, ty + tilesize - 1
                };
                dr.polygon(coords, -1, ink);

                if (state.gridclues(x, y) == static_cast<digit>(kLatinHCross)) {
                    dr.thick_line(2.5f,
                                  tx + tilesize * 0.2f, ty + tilesize * 0.2f,
                                  tx + tilesize * 0.8f, ty + tilesize * 0.8f,
                                  ink);
                    dr.thick_line(2.5f,
                                  tx + tilesize * 0.2f, ty + tilesize * 0.8f,
                                  tx + tilesize * 0.8f, ty + tilesize * 0.2f,
                                  ink);
                }

                if (state.gridclues(x, y) == static_cast<digit>(kLatinHCircle) ||
                    (mode != GAMEMODE_LETTERS && state.holes(x, y) == kLatinHCircle)) {
                    dr.circle(tx + tilesize / 2, ty + tilesize / 2,
                              static_cast<int>(tilesize * 0.4), ink, ink);
                    dr.circle(tx + tilesize / 2, ty + tilesize / 2,
                              static_cast<int>(tilesize * 0.38), paper, ink);
                }

                if (state.grid(x, y) != 0) {
                    buf[0] = static_cast<char>(state.grid(x, y) + base);
                    dr.text(tx + tilesize / 2, ty + tilesize / 2,
                            FONT_VARIABLE, tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE,
                            ink, buf);
                }
            }
        }
    }
};

} // namespace puzzles::salad_game

PUZZLES_REGISTER_GAME(salad, puzzles::salad_game::SaladGame)

/* ***************** *
 * Standalone solver *
 * ***************** */

#ifdef STANDALONE_SOLVER

namespace {

const char *quis = nullptr;

void usage_exit(const char *msg) {
    if (msg)
        std::fprintf(stderr, "%s: %s\n", quis, msg);
    std::fprintf(stderr, "Usage: %s [-v] [--seed SEED] <params> | [game_id [game_id ...]]\n", quis);
    std::exit(1);
}

struct RandomDeleter {
    void operator()(random_state *rs) const noexcept {
        if (rs) random_free(rs);
    }
};

} // namespace

int main(int argc, char *argv[]) {
    using namespace puzzles::salad_game;
    SaladGame game;

    std::time_t seed = std::time(nullptr);
    int attempts = 1;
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
        } else if (std::strcmp(p, "-v") == 0) {
            solver_show_working = true;
        } else if (std::strcmp(p, "--soak") == 0) {
            attempts = 10000;
        } else if (*p == '-') {
            usage_exit("unrecognised option");
        } else {
            id = p;
        }
    }

    if (id) {
        desc = std::strchr(id, ':');
        if (desc) *desc++ = '\0';

        params = game.default_params();
        game.decode_params(*params, id);
        if (const char *err = game.validate_params(*params, true)) {
            std::fprintf(stderr, "Parameters are invalid\n");
            std::fprintf(stderr, "%s: %s", argv[0], err);
            std::exit(1);
        }
    }

    if (!desc) {
        std::unique_ptr<random_state, RandomDeleter> rs(
            random_new(reinterpret_cast<const char *>(&seed), sizeof(std::time_t)));
        if (!params)
            params = game.default_params();
        std::string encoded = game.encode_params(*params, true);
        std::printf("Generating puzzle with parameters %s\n", encoded.c_str());

        for (int i = 0; i < attempts; ++i) {
            std::optional<std::string> aux;
            std::string desc_gen = game.new_desc(*params, puzzles::Random(rs.get()), aux, false);
            std::printf("Game ID: %s\n", desc_gen.c_str());

            const char *fail = nullptr;
            auto state = load_game(static_cast<const Params &>(*params), desc_gen, &fail);
            if (fail) {
                std::printf("The generated puzzle was invalid: %s\n", fail);
                return -1;
            }

            std::string fmt = game.text_format(*state);
            std::printf("%s\n", fmt.c_str());
        }
    } else {
        if (const char *err = game.validate_desc(*params, desc)) {
            std::fprintf(stderr, "Description is invalid\n");
            std::fprintf(stderr, "%s", err);
            std::exit(1);
        }

        auto gs = game.new_game(nullptr, *params, desc);
        auto &state = static_cast<State &>(*gs);
        salad_solve(state, DIFF_HARD);
        std::string fmt = game.text_format(state);
        std::printf("%s\n", fmt.c_str());
    }

    return 0;
}

#endif
