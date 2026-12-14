/*
 * unequal.cpp
 *
 * Implementation of 'Futoshiki', a puzzle featured in the Guardian.
 */

#include "latin.h"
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
#include <ctime>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace puzzles::unequal_game {

constexpr float kFlashTime = 0.4f;
constexpr int kPreferredTileSize = 32;

enum Colour {
    COL_BACKGROUND,
    COL_GRID,
    COL_TEXT,
    COL_GUESS,
    COL_ERROR,
    COL_PENCIL,
    COL_HIGHLIGHT,
    COL_LOWLIGHT,
    COL_SPENT = COL_LOWLIGHT,
    NCOLOURS
};

enum Mode {
    MODE_UNEQUAL,  // Puzzle indicators are 'greater-than'.
    MODE_ADJACENT  // Puzzle indicators are 'adjacent number'.
};

enum PrefItem {
    PREF_PENCIL_KEEP_HIGHLIGHT,
    N_PREF_ITEMS
};

constexpr unsigned int F_IMMUTABLE   = 1;
constexpr unsigned int F_ADJ_UP      = 2;
constexpr unsigned int F_ADJ_RIGHT   = 4;
constexpr unsigned int F_ADJ_DOWN    = 8;
constexpr unsigned int F_ADJ_LEFT    = 16;
constexpr unsigned int F_ERROR       = 32;
constexpr unsigned int F_ERROR_UP    = 64;
constexpr unsigned int F_ERROR_RIGHT = 128;
constexpr unsigned int F_ERROR_DOWN  = 256;
constexpr unsigned int F_ERROR_LEFT  = 512;
constexpr unsigned int F_SPENT_UP    = 1024;
constexpr unsigned int F_SPENT_RIGHT = 2048;
constexpr unsigned int F_SPENT_DOWN  = 4096;
constexpr unsigned int F_SPENT_LEFT  = 8192;

constexpr unsigned int adj_to_spent(unsigned int x) noexcept { return x << 9; }

constexpr unsigned int F_ERROR_MASK = F_ERROR | F_ERROR_UP | F_ERROR_RIGHT | F_ERROR_DOWN | F_ERROR_LEFT;
constexpr unsigned int F_SPENT_MASK = F_SPENT_UP | F_SPENT_RIGHT | F_SPENT_DOWN | F_SPENT_LEFT;

enum Difficulty {
    DIFF_LATIN,
    DIFF_EASY,
    DIFF_SET,
    DIFF_EXTREME,
    DIFF_RECURSIVE,
    DIFFCOUNT,
    DIFF_IMPOSSIBLE = diff_impossible,
    DIFF_AMBIGUOUS = diff_ambiguous,
    DIFF_UNFINISHED = diff_unfinished
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {
    "Trivial", "Easy", "Tricky", "Extreme", "Recursive"
};
constexpr std::array<char, DIFFCOUNT> kDiffChars = {'t', 'e', 'k', 'x', 'r'};
constexpr const char *kDiffConfig = ":Trivial:Easy:Tricky:Extreme:Recursive";

struct AdjInfo {
    unsigned int f, fo, fe;
    int dx, dy;
    char c, ac;
};

constexpr std::array<AdjInfo, 4> kAdjThan = {{
    {F_ADJ_UP,    F_ADJ_DOWN,  F_ERROR_UP,     0, -1, '^', '-'},
    {F_ADJ_RIGHT, F_ADJ_LEFT,  F_ERROR_RIGHT,  1,  0, '>', '|'},
    {F_ADJ_DOWN,  F_ADJ_UP,    F_ERROR_DOWN,   0,  1, 'v', '-'},
    {F_ADJ_LEFT,  F_ADJ_RIGHT, F_ERROR_LEFT,  -1,  0, '<', '|'},
}};

struct Params : Cloneable<Params, GameParams> {
    int order = 4;
    int diff = DIFF_EASY;
    Mode mode = MODE_UNEQUAL;

    Params() = default;
    Params(int order_, int diff_, Mode mode_) : order(order_), diff(diff_), mode(mode_) {}
};

struct State : Cloneable<State, GameState> {
    int order = 0;
    bool completed = false;
    bool cheated = false;
    Mode mode = MODE_UNEQUAL;
    Grid2D<digit> nums;
    std::vector<unsigned char> hints; // order^3, indexed (x*order + y)*order + n
    Grid2D<unsigned int> flags;

    unsigned char &hint(int x, int y, int n) noexcept {
        return hints[static_cast<std::size_t>((x * order + y) * order + n)];
    }
    unsigned char hint(int x, int y, int n) const noexcept {
        return hints[static_cast<std::size_t>((x * order + y) * order + n)];
    }
};

struct UI : GameUI {
    int hx = 0;
    int hy = 0;
    bool hshow = false;
    bool hpencil = false;
    bool hcursor = false;
    bool pencil_keep_highlight = false;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    int order = 0;
    bool started = false;
    Mode mode = MODE_UNEQUAL;
    Grid2D<digit> nums;
    std::vector<unsigned char> hints;
    Grid2D<unsigned int> flags;

    int hx = 0;
    int hy = 0;
    bool hshow = false;
    bool hpencil = false;
    bool hflash = false;

    int gap_size() const noexcept { return tilesize / 2; }
    int square_size() const noexcept { return tilesize + gap_size(); }
    int border() const noexcept { return tilesize / 2; }
    int coord(int c) const noexcept { return c * square_size() + border(); }
    int from_coord(int c) const noexcept { return (c - border() + square_size()) / square_size() - 1; }
    int draw_size() const noexcept { return tilesize * order + gap_size() * (order - 1) + border() * 2; }

    unsigned char &hint(int x, int y, int n) noexcept {
        return hints[static_cast<std::size_t>((x * order + y) * order + n)];
    }
    unsigned char hint(int x, int y, int n) const noexcept {
        return hints[static_cast<std::size_t>((x * order + y) * order + n)];
    }
};

struct SolverLink {
    int len, gx, gy, lx, ly;
};

struct SolverCtx {
    State *state = nullptr;
    std::vector<SolverLink> links;
};

struct SfreeDeleter {
    void operator()(void *p) const noexcept { sfree(p); }
};

#ifdef STANDALONE_SOLVER
static int maxtries = 50;
#define MAXTRIES maxtries
#else
constexpr int MAXTRIES = 50;
#endif
static int gg_solved = 0;

namespace {

MoveResult move_result_from_c(char *r) {
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    return MoveResult::none();
}

std::unique_ptr<State> blank_game(int order, Mode mode) {
    auto state = std::make_unique<State>();
    state->order = order;
    state->mode = mode;
    state->nums.resize(order, order, 0);
    state->hints.assign(static_cast<std::size_t>(order * order * order), 0);
    state->flags.resize(order, order, 0);
    return state;
}

bool check_num_adj(const digit *grid, State &state, int x, int y, bool me) {
    unsigned int f = state.flags(x, y);
    bool ret = true;
    int o = state.order;

    for (int i = 0; i < 4; ++i) {
        int dx = kAdjThan[i].dx, dy = kAdjThan[i].dy;
        if (x + dx < 0 || x + dx >= o || y + dy < 0 || y + dy >= o)
            continue;

        int n = grid[y * o + x];
        int dn = grid[(y + dy) * o + (x + dx)];

        assert(n != 0);
        if (dn == 0) continue;

        if (state.mode == MODE_ADJACENT) {
            int gd = std::abs(n - dn);
            if ((f & kAdjThan[i].f) && gd != 1) {
                if (me) state.flags(x, y) |= kAdjThan[i].fe;
                ret = false;
            }
            if (!(f & kAdjThan[i].f) && gd == 1) {
                if (me) state.flags(x, y) |= kAdjThan[i].fe;
                ret = false;
            }
        } else {
            if ((f & kAdjThan[i].f) && n <= dn) {
                if (me) state.flags(x, y) |= kAdjThan[i].fe;
                ret = false;
            }
        }
    }
    return ret;
}

bool check_num_error(const digit *grid, State &state, int x, int y, bool mark_errors) {
    int o = state.order;
    int val = grid[y * o + x];
    bool ret = true;

    assert(val != 0);

    for (int yy = 0; yy < o; ++yy) {
        if (yy == y) continue;
        if (grid[yy * o + x] == val) ret = false;
    }

    for (int xx = 0; xx < o; ++xx) {
        if (xx == x) continue;
        if (grid[y * o + xx] == val) ret = false;
    }

    if (!ret && mark_errors)
        state.flags(x, y) |= F_ERROR;
    return ret;
}

/* Returns: -1 for 'wrong', 0 for 'incomplete', 1 for 'complete and correct' */
int check_complete(digit *grid, State &state, bool mark_errors) {
    int ret = 1, o = state.order;

    if (mark_errors)
        assert(grid == state.nums.data());

    for (int x = 0; x < o; ++x) {
        for (int y = 0; y < o; ++y) {
            if (mark_errors)
                state.flags(x, y) &= ~F_ERROR_MASK;
            if (grid[y * o + x] == 0) {
                ret = 0;
            } else {
                if (!check_num_error(grid, state, x, y, mark_errors)) ret = -1;
                if (!check_num_adj(grid, state, x, y, mark_errors)) ret = -1;
            }
        }
    }
    if (ret == 1 && latin_check(grid, o))
        ret = -1;
    return ret;
}

char n2c(digit n, int order) noexcept {
    if (n == 0) return ' ';
    if (order < 10) {
        if (n < 10) return static_cast<char>('0' + n);
    } else {
        if (n < 11) return static_cast<char>('0' + n - 1);
        n = static_cast<digit>(n - 11);
        if (n <= 26) return static_cast<char>('A' + n);
    }
    return '?';
}

int c2n(int c, int order) noexcept {
    if (c < 0 || c > 0xff)
        return -1;
    if (c == ' ' || c == '\b')
        return 0;
    if (order < 10) {
        if (c >= '0' && c <= '9')
            return c - '0';
    } else {
        if (c >= '0' && c <= '9')
            return c - '0' + 1;
        if (c >= 'A' && c <= 'Z')
            return c - 'A' + 11;
        if (c >= 'a' && c <= 'z')
            return c - 'a' + 11;
    }
    return -1;
}

std::string format_state_text(const State &st) {
    std::string ret;
    ret.reserve(static_cast<std::size_t>((st.order * 2) * (st.order * 2 - 1)));

    for (int y = 0; y < st.order; ++y) {
        for (int x = 0; x < st.order; ++x) {
            digit n = st.nums(x, y);
            ret.push_back(n > 0 ? n2c(n, st.order) : '.');

            if (x < st.order - 1) {
                if (st.mode == MODE_ADJACENT) {
                    ret.push_back((st.flags(x, y) & F_ADJ_RIGHT) ? '|' : ' ');
                } else {
                    if (st.flags(x, y) & F_ADJ_RIGHT)
                        ret.push_back('>');
                    else if (st.flags(x + 1, y) & F_ADJ_LEFT)
                        ret.push_back('<');
                    else
                        ret.push_back(' ');
                }
            }
        }
        ret.push_back('\n');

        if (y < st.order - 1) {
            for (int x = 0; x < st.order; ++x) {
                if (st.mode == MODE_ADJACENT) {
                    ret.push_back((st.flags(x, y) & F_ADJ_DOWN) ? '-' : ' ');
                } else {
                    if (st.flags(x, y) & F_ADJ_DOWN)
                        ret.push_back('v');
                    else if (st.flags(x, y + 1) & F_ADJ_UP)
                        ret.push_back('^');
                    else
                        ret.push_back(' ');
                }

                if (x < st.order - 1)
                    ret.push_back(' ');
            }
            ret.push_back('\n');
        }
    }
    return ret;
}

#ifdef STANDALONE_SOLVER
void game_debug(const State &st) {
    std::string dbg = format_state_text(st);
    std::fputs(dbg.c_str(), stdout);
}
#endif

SolverCtx *new_ctx(State *state) {
    auto *ctx = new SolverCtx();
    ctx->state = state;

    if (state->mode == MODE_ADJACENT)
        return ctx;

    int o = state->order;
    for (int x = 0; x < o; ++x) {
        for (int y = 0; y < o; ++y) {
            unsigned int f = state->flags(x, y);
            for (int i = 0; i < 4; ++i) {
                if (f & kAdjThan[i].f)
                    ctx->links.push_back({1, x, y, x + kAdjThan[i].dx, y + kAdjThan[i].dy});
            }
        }
    }
    return ctx;
}

void *clone_ctx(void *vctx) {
    auto *ctx = static_cast<SolverCtx *>(vctx);
    return new_ctx(ctx->state);
}

void free_ctx(void *vctx) {
    delete static_cast<SolverCtx *>(vctx);
}

void solver_nminmax(struct latin_solver *solver, int x, int y,
                    int *min_r, int *max_r, unsigned char **ns_r) {
    int o = solver->o, min = o, max = 0;
    assert(x >= 0 && y >= 0 && x < o && y < o);

    unsigned char *ns = solver->cube + cubepos(x, y, 1);

    if (grid(x, y) > 0) {
        min = max = grid(x, y) - 1;
    } else {
        for (int n = 0; n < o; ++n) {
            if (ns[n]) {
                if (n > max) max = n;
                if (n < min) min = n;
            }
        }
    }
    if (min_r) *min_r = min;
    if (max_r) *max_r = max;
    if (ns_r) *ns_r = ns;
}

int solver_links(struct latin_solver *solver, void *vctx) {
    auto *ctx = static_cast<SolverCtx *>(vctx);
    int nchanged = 0;

    for (const auto &link : ctx->links) {
        int lmin = 0, gmax = 0;
        unsigned char *gns = nullptr, *lns = nullptr;
        solver_nminmax(solver, link.gx, link.gy, nullptr, &gmax, &gns);
        solver_nminmax(solver, link.lx, link.ly, &lmin, nullptr, &lns);

        for (int j = 0; j < solver->o; ++j) {
            if (gns[j] && j < lmin + link.len) {
#ifdef STANDALONE_SOLVER
                if (solver_show_working) {
                    std::printf("%*slink elimination, (%d,%d) > (%d,%d):\n",
                                solver_recurse_depth * 4, "",
                                link.gx + 1, link.gy + 1, link.lx + 1, link.ly + 1);
                    std::printf("%*s  ruling out %d at (%d,%d)\n",
                                solver_recurse_depth * 4, "",
                                j + 1, link.gx + 1, link.gy + 1);
                }
#endif
                cube(link.gx, link.gy, j + 1) = false;
                ++nchanged;
            }
            if (lns[j] && j > gmax - link.len) {
#ifdef STANDALONE_SOLVER
                if (solver_show_working) {
                    std::printf("%*slink elimination, (%d,%d) > (%d,%d):\n",
                                solver_recurse_depth * 4, "",
                                link.gx + 1, link.gy + 1, link.lx + 1, link.ly + 1);
                    std::printf("%*s  ruling out %d at (%d,%d)\n",
                                solver_recurse_depth * 4, "",
                                j + 1, link.lx + 1, link.ly + 1);
                }
#endif
                cube(link.lx, link.ly, j + 1) = false;
                ++nchanged;
            }
        }
    }
    return nchanged;
}

int solver_adjacent(struct latin_solver *solver, void *vctx) {
    auto *ctx = static_cast<SolverCtx *>(vctx);
    int nchanged = 0, o = solver->o;

    for (int x = 0; x < o; ++x) {
        for (int y = 0; y < o; ++y) {
            if (grid(x, y) == 0) continue;

            for (int i = 0; i < 4; ++i) {
                bool isadjacent = (ctx->state->flags(x, y) & kAdjThan[i].f) != 0;
                int nx = x + kAdjThan[i].dx, ny = y + kAdjThan[i].dy;
                if (nx < 0 || ny < 0 || nx >= o || ny >= o)
                    continue;

                for (int n = 0; n < o; ++n) {
                    int gd = std::abs((n + 1) - grid(x, y));
                    if (isadjacent && gd == 1) continue;
                    if (!isadjacent && gd != 1) continue;
                    if (!cube(nx, ny, n + 1)) continue;

#ifdef STANDALONE_SOLVER
                    if (solver_show_working) {
                        std::printf("%*sadjacent elimination, (%d,%d):%d %s (%d,%d):\n",
                                    solver_recurse_depth * 4, "",
                                    x + 1, y + 1, grid(x, y),
                                    isadjacent ? "|" : "!|", nx + 1, ny + 1);
                        std::printf("%*s  ruling out %d at (%d,%d)\n",
                                    solver_recurse_depth * 4, "", n + 1, nx + 1, ny + 1);
                    }
#endif
                    cube(nx, ny, n + 1) = false;
                    ++nchanged;
                }
            }
        }
    }
    return nchanged;
}

int solver_adjacent_set(struct latin_solver *solver, void *vctx) {
    auto *ctx = static_cast<SolverCtx *>(vctx);
    int o = solver->o, nchanged = 0;
    std::vector<int> scratch(static_cast<std::size_t>(o));

    for (int x = 0; x < o; ++x) {
        for (int y = 0; y < o; ++y) {
            for (int i = 0; i < 4; ++i) {
                bool isadjacent = (ctx->state->flags(x, y) & kAdjThan[i].f) != 0;
                int nx = x + kAdjThan[i].dx, ny = y + kAdjThan[i].dy;
                if (nx < 0 || ny < 0 || nx >= o || ny >= o)
                    continue;

                std::fill(scratch.begin(), scratch.end(), 0);

                for (int n = 0; n < o; ++n) {
                    if (!cube(x, y, n + 1)) continue;

                    for (int nn = 0; nn < o; ++nn) {
                        if (n == nn) continue;
                        int gd = std::abs(nn - n);
                        if (isadjacent && gd != 1) continue;
                        if (!isadjacent && gd == 1) continue;
                        scratch[nn] = 1;
                    }
                }

                for (int n = 0; n < o; ++n) {
                    if (scratch[n] == 1) continue;
                    if (!cube(nx, ny, n + 1)) continue;

#ifdef STANDALONE_SOLVER
                    if (solver_show_working) {
                        std::printf("%*sadjacent possible elimination, (%d,%d) %s (%d,%d):\n",
                                    solver_recurse_depth * 4, "",
                                    x + 1, y + 1, isadjacent ? "|" : "!|", nx + 1, ny + 1);
                        std::printf("%*s  ruling out %d at (%d,%d)\n",
                                    solver_recurse_depth * 4, "", n + 1, nx + 1, ny + 1);
                    }
#endif
                    cube(nx, ny, n + 1) = false;
                    ++nchanged;
                }
            }
        }
    }
    return nchanged;
}

int solver_easy(struct latin_solver *solver, void *vctx) {
    auto *ctx = static_cast<SolverCtx *>(vctx);
    if (ctx->state->mode == MODE_ADJACENT)
        return solver_adjacent(solver, vctx);
    return solver_links(solver, vctx);
}

int solver_set(struct latin_solver *solver, void *vctx) {
    auto *ctx = static_cast<SolverCtx *>(vctx);
    if (ctx->state->mode == MODE_ADJACENT)
        return solver_adjacent_set(solver, vctx);
    return 0;
}

constexpr usersolver_t kUnequalSolvers[DIFFCOUNT] = {
    nullptr,
    solver_easy,
    solver_set,
    nullptr,
    nullptr,
};

bool unequal_valid(struct latin_solver *solver, void *vctx) {
    auto *ctx = static_cast<SolverCtx *>(vctx);
    if (ctx->state->mode == MODE_ADJACENT) {
        int o = solver->o;
        for (int x = 0; x + 1 < o; ++x) {
            for (int y = 0; y + 1 < o; ++y) {
                int v = grid(x, y);
                for (int i = 0; i < 4; ++i) {
                    bool should_be_adj = (ctx->state->flags(x, y) & kAdjThan[i].f) != 0;
                    int nx = x + kAdjThan[i].dx, ny = y + kAdjThan[i].dy;
                    if (nx < 0 || ny < 0 || nx >= o || ny >= o)
                        continue;

                    int nv = grid(nx, ny);
                    bool is_adj = (std::abs(v - nv) == 1);

                    if (is_adj && !should_be_adj) {
#ifdef STANDALONE_SOLVER
                        if (solver_show_working)
                            std::printf("%*s(%d,%d):%d and (%d,%d):%d have "
                                        "adjacent values, but should not\n",
                                        solver_recurse_depth * 4, "",
                                        x + 1, y + 1, v, nx + 1, ny + 1, nv);
#endif
                        return false;
                    }
                    if (!is_adj && should_be_adj) {
#ifdef STANDALONE_SOLVER
                        if (solver_show_working)
                            std::printf("%*s(%d,%d):%d and (%d,%d):%d do not have "
                                        "adjacent values, but should\n",
                                        solver_recurse_depth * 4, "",
                                        x + 1, y + 1, v, nx + 1, ny + 1, nv);
#endif
                        return false;
                    }
                }
            }
        }
    } else {
        for (const auto &link : ctx->links) {
            int gv = grid(link.gx, link.gy);
            int lv = grid(link.lx, link.ly);
            if (gv <= lv) {
#ifdef STANDALONE_SOLVER
                if (solver_show_working)
                    std::printf("%*s(%d,%d):%d should be greater than (%d,%d):%d, "
                                "but is not\n", solver_recurse_depth * 4, "",
                                link.gx + 1, link.gy + 1, gv,
                                link.lx + 1, link.ly + 1, lv);
#endif
                return false;
            }
        }
    }
    return true;
}

int solver_state(State &state, int maxdiff) {
    SolverCtx *ctx = new_ctx(&state);
    struct latin_solver solver{};
    int diff;

    if (latin_solver_alloc(&solver, state.nums.data(), state.order)) {
        diff = latin_solver_main(&solver, maxdiff,
                                 DIFF_LATIN, DIFF_SET, DIFF_EXTREME,
                                 DIFF_EXTREME, DIFF_RECURSIVE,
                                 kUnequalSolvers, unequal_valid, ctx,
                                 clone_ctx, free_ctx);
    } else {
        diff = DIFF_IMPOSSIBLE;
    }

    std::memcpy(state.hints.data(), solver.cube,
                static_cast<std::size_t>(state.order * state.order * state.order));

    free_ctx(ctx);
    latin_solver_free(&solver);

    if (diff == DIFF_IMPOSSIBLE) return -1;
    if (diff == DIFF_UNFINISHED) return 0;
    if (diff == DIFF_AMBIGUOUS) return 2;
    return 1;
}

std::unique_ptr<State> solver_hint(const State &state, int *diff_r,
                                   int mindiff, int maxdiff) {
    auto ret = std::make_unique<State>(state);
    int diff = mindiff, r = 0;

    for (; diff <= maxdiff; ++diff) {
        r = solver_state(*ret, diff);
        if (r != 0) break;
    }

    if (diff_r) *diff_r = (r > 0) ? diff : -1;
    return ret;
}

std::string latin_desc(const digit *sq, int order) {
    int o2 = order * order;
    std::string soln;
    soln.reserve(static_cast<std::size_t>(o2 + 1));
    soln.push_back('S');
    for (int i = 0; i < o2; ++i)
        soln.push_back(n2c(sq[i], order));
    return soln;
}

bool gg_place_clue(State &state, int ccode, const digit *latin, bool checkonly) {
    int loc = ccode / 5, which = ccode % 5;
    int x = loc % state.order, y = loc / state.order;

    assert(loc < state.order * state.order);

    if (which == 4) {
        if (state.nums[loc] != 0) {
#ifdef STANDALONE_SOLVER
            if (state.nums[loc] != latin[loc]) {
                std::printf("inconsistency for (%d,%d): state %d latin %d\n",
                            x + 1, y + 1, state.nums[loc], latin[loc]);
            }
#endif
            assert(state.nums[loc] == latin[loc]);
            return false;
        }
        if (!checkonly)
            state.nums[loc] = latin[loc];
    } else {
        if (state.mode == MODE_ADJACENT)
            return false;
        if (state.flags[loc] & kAdjThan[which].f)
            return false;

        int lx = x + kAdjThan[which].dx;
        int ly = y + kAdjThan[which].dy;
        if (lx < 0 || ly < 0 || lx >= state.order || ly >= state.order)
            return false;

        int lloc = loc + kAdjThan[which].dx + kAdjThan[which].dy * state.order;
        if (latin[loc] <= latin[lloc])
            return false;

        if (!checkonly)
            state.flags[loc] |= kAdjThan[which].f;
    }
    return true;
}

bool gg_remove_clue(State &state, int ccode, bool checkonly) {
    int loc = ccode / 5, which = ccode % 5;
#ifdef STANDALONE_SOLVER
    int x = loc % state.order, y = loc / state.order;
#endif

    assert(loc < state.order * state.order);

    if (which == 4) {
        if (state.nums[loc] == 0) return false;
        if (!checkonly) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working)
                std::printf("gg_remove_clue: removing %d at (%d,%d)",
                            state.nums[loc], x + 1, y + 1);
#endif
            state.nums[loc] = 0;
        }
    } else {
        if (state.mode == MODE_ADJACENT)
            return false;
        if (!(state.flags[loc] & kAdjThan[which].f))
            return false;
        if (!checkonly) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working)
                std::printf("gg_remove_clue: removing %c at (%d,%d)",
                            kAdjThan[which].c, x + 1, y + 1);
#endif
            state.flags[loc] &= ~kAdjThan[which].f;
        }
    }
    return true;
}

int gg_best_clue(State &state, const std::vector<int> &scratch, const digit *latin) {
    int ls = state.order * state.order * 5;
    int maxposs = 0, minclues = 5, best = -1;

#ifdef STANDALONE_SOLVER
    if (solver_show_working) {
        game_debug(state);
        latin_solver_debug(state.hints.data(), state.order);
    }
#endif

    for (int i = ls; i-- > 0;) {
        if (!gg_place_clue(state, scratch[i], latin, true)) continue;

        int loc = scratch[i] / 5;
        int nposs = 0, nclues = 0;
        for (int j = 0; j < state.order; ++j)
            if (state.hints[static_cast<std::size_t>(loc * state.order + j)])
                ++nposs;
        for (int j = 0; j < 4; ++j)
            if (state.flags[loc] & kAdjThan[j].f)
                ++nclues;

        if (nposs > maxposs || (nposs == maxposs && nclues < minclues)) {
            best = i;
            maxposs = nposs;
            minclues = nclues;
#ifdef STANDALONE_SOLVER
            if (solver_show_working) {
                int x = loc % state.order, y = loc / state.order;
                std::printf("gg_best_clue: b%d (%d,%d) new best [%d poss, %d clues].\n",
                            best, x + 1, y + 1, nposs, nclues);
            }
#endif
        }
    }
    assert(best != -1);
    return best;
}

int game_assemble(State &st, const std::vector<int> &scratch, const digit *latin,
                  int difficulty) {
    auto copy = std::make_unique<State>(st);

    if (difficulty >= DIFF_RECURSIVE)
        difficulty = DIFF_RECURSIVE - 1;

#ifdef STANDALONE_SOLVER
    if (solver_show_working) {
        game_debug(st);
        latin_solver_debug(st.hints.data(), st.order);
    }
#endif

    while (true) {
        ++gg_solved;
        if (solver_state(*copy, difficulty) == 1) break;

        int best = gg_best_clue(*copy, scratch, latin);
        gg_place_clue(st, scratch[best], latin, false);
        gg_place_clue(*copy, scratch[best], latin, false);
    }
#ifdef STANDALONE_SOLVER
    if (solver_show_working) {
        std::string dbg = format_state_text(st);
        std::printf("game_assemble: done, %d solver iterations:\n%s\n",
                    gg_solved, dbg.c_str());
    }
#endif
    return 0;
}

void game_strip(State &st, const std::vector<int> &scratch, const digit *latin,
                int difficulty) {
    int o = st.order, o2 = o * o, lscratch = o2 * 5;
    auto copy = blank_game(st.order, st.mode);

    for (int i = 0; i < lscratch; ++i) {
        if (!gg_remove_clue(st, scratch[i], false)) continue;

        copy->nums = st.nums;
        copy->flags = st.flags;
        ++gg_solved;
        if (solver_state(*copy, difficulty) != 1) {
            bool ret = gg_place_clue(st, scratch[i], latin, false);
            assert(ret);
            (void)ret;
        } else {
#ifdef STANDALONE_SOLVER
            if (solver_show_working)
                std::printf("game_strip: clue was redundant.");
#endif
        }
    }
}

void add_adjacent_flags(State &state, const digit *latin) {
    int o = state.order;
    for (int y = 0; y < o; ++y) {
        for (int x = 0; x < o; ++x) {
            if (x < o - 1 && std::abs(latin[y * o + x] - latin[y * o + x + 1]) == 1) {
                state.flags(x, y) |= F_ADJ_RIGHT;
                state.flags(x + 1, y) |= F_ADJ_LEFT;
            }
            if (y < o - 1 && std::abs(latin[y * o + x] - latin[(y + 1) * o + x]) == 1) {
                state.flags(x, y) |= F_ADJ_DOWN;
                state.flags(x, y + 1) |= F_ADJ_UP;
            }
        }
    }
}

std::unique_ptr<State> load_game(const Params &params, std::string_view desc,
                                 const char **why_r) {
    auto state = blank_game(params.order, params.mode);
    std::string dstr(desc);
    const char *p = dstr.c_str();
    int i = 0, o = params.order;
    const char *why = nullptr;

    while (*p) {
        while (*p >= 'a' && *p <= 'z') {
            i += *p - 'a' + 1;
            ++p;
        }
        if (i >= o * o) {
            why = "Too much data to fill grid";
            goto fail;
        }
        if (*p < '0' || *p > '9') {
            why = "Expecting number in game description";
            goto fail;
        }
        int n = std::atoi(p);
        if (n < 0 || n > o) {
            why = "Out-of-range number in game description";
            goto fail;
        }
        state->nums[i] = static_cast<digit>(n);
        while (*p >= '0' && *p <= '9') ++p;

        if (state->nums[i] != 0)
            state->flags[i] |= F_IMMUTABLE;

        while (*p == 'U' || *p == 'R' || *p == 'D' || *p == 'L') {
            switch (*p) {
                case 'U': state->flags[i] |= F_ADJ_UP;    break;
                case 'R': state->flags[i] |= F_ADJ_RIGHT; break;
                case 'D': state->flags[i] |= F_ADJ_DOWN;  break;
                case 'L': state->flags[i] |= F_ADJ_LEFT;  break;
                default:
                    why = "Expecting flag URDL in game description";
                    goto fail;
            }
            ++p;
        }
        ++i;
        if (i < o * o && *p != ',') {
            why = "Missing separator";
            goto fail;
        }
        if (*p == ',') ++p;
    }

    if (i < o * o) {
        why = "Not enough data to fill grid";
        goto fail;
    }

    for (int y = 0; y < o; ++y) {
        for (int x = 0; x < o; ++x) {
            for (int n = 0; n < 4; ++n) {
                if (state->flags(x, y) & kAdjThan[n].f) {
                    int nx = x + kAdjThan[n].dx;
                    int ny = y + kAdjThan[n].dy;
                    if (nx < 0 || ny < 0 || nx >= o || ny >= o) {
                        why = "Flags go off grid";
                        goto fail;
                    }
                    if (params.mode == MODE_ADJACENT) {
                        if (!(state->flags(nx, ny) & kAdjThan[n].fo)) {
                            why = "Flags contradicting each other";
                            goto fail;
                        }
                    } else {
                        if (state->flags(nx, ny) & kAdjThan[n].fo) {
                            why = "Flags contradicting each other";
                            goto fail;
                        }
                    }
                }
            }
        }
    }

    return state;

fail:
    if (why_r) *why_r = why;
    return nullptr;
}

void draw_gt(Drawing dr, int ox, int oy,
             int dx1, int dy1, int dx2, int dy2, int col) {
    int xdx = (dx1 + dx2) ? 0 : 1;
    int xdy = (dx1 + dx2) ? 1 : 0;
    std::array<int, 12> coords = {
        ox + xdx,             oy + xdy,
        ox + xdx + dx1,       oy + xdy + dy1,
        ox + xdx + dx1 + dx2, oy + xdy + dy1 + dy2,
        ox - xdx + dx1 + dx2, oy - xdy + dy1 + dy2,
        ox - xdx + dx1,       oy - xdy + dy1,
        ox - xdx,             oy - xdy,
    };
    dr.polygon(coords, col, col);
}

int dir_colour(unsigned int f, unsigned int err_flag, unsigned int spent_flag, int fg) noexcept {
    return (f & err_flag) ? COL_ERROR : (f & spent_flag) ? COL_SPENT : fg;
}

void draw_gts(Drawing dr, const DrawState &ds, int ox, int oy,
              unsigned int f, int bg, int fg) {
    int ts = ds.tilesize;
    int g = ds.gap_size(), g2 = (g + 1) / 2, g4 = (g + 1) / 4;

    if (f & F_ADJ_UP) {
        if (bg >= 0) dr.rect(ox, oy - g, ts, g, bg);
        draw_gt(dr, ox + g2, oy - g4, g2, -g2, g2, g2,
                dir_colour(f, F_ERROR_UP, F_SPENT_UP, fg));
        dr.update(ox, oy - g, ts, g);
    }
    if (f & F_ADJ_RIGHT) {
        if (bg >= 0) dr.rect(ox + ts, oy, g, ts, bg);
        draw_gt(dr, ox + ts + g4, oy + g2, g2, g2, -g2, g2,
                dir_colour(f, F_ERROR_RIGHT, F_SPENT_RIGHT, fg));
        dr.update(ox + ts, oy, g, ts);
    }
    if (f & F_ADJ_DOWN) {
        if (bg >= 0) dr.rect(ox, oy + ts, ts, g, bg);
        draw_gt(dr, ox + g2, oy + ts + g4, g2, g2, g2, -g2,
                dir_colour(f, F_ERROR_DOWN, F_SPENT_DOWN, fg));
        dr.update(ox, oy + ts, ts, g);
    }
    if (f & F_ADJ_LEFT) {
        if (bg >= 0) dr.rect(ox - g, oy, g, ts, bg);
        draw_gt(dr, ox - g4, oy + g2, -g2, g2, g2, g2,
                dir_colour(f, F_ERROR_LEFT, F_SPENT_LEFT, fg));
        dr.update(ox - g, oy, g, ts);
    }
}

void draw_adjs(Drawing dr, const DrawState &ds, int ox, int oy,
               unsigned int f, int bg, int fg) {
    int ts = ds.tilesize;
    int g = ds.gap_size(), g38 = 3 * (g + 1) / 8, g4 = (g + 1) / 4;

    if (f & (F_ADJ_RIGHT | F_ERROR_RIGHT)) {
        if (f & F_ADJ_RIGHT)
            dr.rect(ox + ts + g38, oy, g4, ts,
                    dir_colour(f, F_ERROR_RIGHT, F_SPENT_RIGHT, fg));
        else
            dr.rect_outline(ox + ts + g38, oy, g4, ts, COL_ERROR);
    } else if (bg >= 0) {
        dr.rect(ox + ts + g38, oy, g4, ts, bg);
    }
    dr.update(ox + ts, oy, g, ts);

    if (f & (F_ADJ_DOWN | F_ERROR_DOWN)) {
        if (f & F_ADJ_DOWN)
            dr.rect(ox, oy + ts + g38, ts, g4,
                    dir_colour(f, F_ERROR_DOWN, F_SPENT_DOWN, fg));
        else
            dr.rect_outline(ox, oy + ts + g38, ts, g4, COL_ERROR);
    } else if (bg >= 0) {
        dr.rect(ox, oy + ts + g38, ts, g4, bg);
    }
    dr.update(ox, oy + ts, ts, g);
}

void draw_furniture(Drawing dr, const DrawState &ds, const State &state,
                    const UI &ui, int x, int y, bool hflash) {
    int ox = ds.coord(x), oy = ds.coord(y);
    int ts = ds.tilesize;
    unsigned int f = state.flags(x, y);
    int bg = hflash ? COL_HIGHLIGHT : COL_BACKGROUND;
    bool hon = ui.hshow && x == ui.hx && y == ui.hy;

    dr.rect(ox, oy, ts, ts, (hon && !ui.hpencil) ? COL_HIGHLIGHT : bg);

    if (hon && ui.hpencil) {
        std::array<int, 6> coords = {
            ox, oy,
            ox + ts / 2, oy,
            ox, oy + ts / 2
        };
        dr.polygon(coords, COL_HIGHLIGHT, COL_HIGHLIGHT);
    }

    dr.rect_outline(ox, oy, ts, ts, COL_GRID);
    dr.update(ox, oy, ts, ts);

    if (ds.mode == MODE_ADJACENT)
        draw_adjs(dr, ds, ox, oy, f, COL_BACKGROUND, COL_GRID);
    else
        draw_gts(dr, ds, ox, oy, f, COL_BACKGROUND, COL_TEXT);
}

void draw_num(Drawing dr, const DrawState &ds, int x, int y) {
    int ox = ds.coord(x), oy = ds.coord(y);
    int ts = ds.tilesize;
    unsigned int f = ds.flags(x, y);
    char str[2] = {n2c(ds.nums(x, y), ds.order), '\0'};

    dr.text(ox + ts / 2, oy + ts / 2,
            FONT_VARIABLE, 3 * ts / 4, ALIGN_VCENTRE | ALIGN_HCENTRE,
            (f & F_IMMUTABLE) ? COL_TEXT : (f & F_ERROR) ? COL_ERROR : COL_GUESS,
            str);
}

void draw_hints(Drawing dr, const DrawState &ds, int x, int y) {
    int ox = ds.coord(x), oy = ds.coord(y);
    int ts = ds.tilesize;
    int nhints = 0;

    for (int i = 0; i < ds.order; ++i)
        if (ds.hint(x, y, i))
            ++nhints;

    int hw = 1;
    while (hw * hw < nhints) ++hw;
    if (hw < 3) hw = 3;
    int hh = (nhints + hw - 1) / hw;
    if (hh < 2) hh = 2;
    int hmax = std::max(hw, hh);
    int fontsz = ts / (hmax * (11 - hmax) / 8);

    for (int i = 0, j = 0; i < ds.order; ++i) {
        if (ds.hint(x, y, i)) {
            int hx = j % hw, hy = j / hw;
            char str[2] = {n2c(static_cast<digit>(i + 1), ds.order), '\0'};
            dr.text(ox + (4 * hx + 3) * ts / (4 * hw + 2),
                    oy + (4 * hy + 3) * ts / (4 * hh + 2),
                    FONT_VARIABLE, fontsz,
                    ALIGN_VCENTRE | ALIGN_HCENTRE, COL_PENCIL, str);
            ++j;
        }
    }
}

} // namespace

class UnequalGame final : public Game {
public:
    const char *name() const override { return "Unequal"; }
    const char *winhelp_topic() const override { return "games.unequal"; }
    const char *htmlhelp_topic() const override { return "unequal"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_prefs() const override { return true; }
    bool has_request_keys() const override { return true; }
    bool can_print() const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON | REQUIRE_NUMPAD; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(4, DIFF_EASY, MODE_UNEQUAL);
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<std::tuple<int, int, Mode>, 12> kPresets = {{
            {4, DIFF_EASY,    MODE_UNEQUAL},
            {5, DIFF_EASY,    MODE_UNEQUAL},
            {5, DIFF_SET,     MODE_UNEQUAL},
            {5, DIFF_SET,     MODE_ADJACENT},
            {5, DIFF_EXTREME, MODE_UNEQUAL},
            {6, DIFF_EASY,    MODE_UNEQUAL},
            {6, DIFF_SET,     MODE_UNEQUAL},
            {6, DIFF_SET,     MODE_ADJACENT},
            {6, DIFF_EXTREME, MODE_UNEQUAL},
            {7, DIFF_SET,     MODE_UNEQUAL},
            {7, DIFF_SET,     MODE_ADJACENT},
            {7, DIFF_EXTREME, MODE_UNEQUAL},
        }};

        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &[order, diff, mode] : kPresets) {
            std::string title = std::string(mode == MODE_ADJACENT ? "Adjacent" : "Unequal") +
                                ": " + std::to_string(order) + "x" + std::to_string(order) +
                                " " + kDiffNames[diff];
            out.push_back({std::move(title), std::make_unique<Params>(order, diff, mode)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();

        ret.order = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;

        if (*p == 'a') {
            ++p;
            ret.mode = MODE_ADJACENT;
        } else {
            ret.mode = MODE_UNEQUAL;
        }

        if (*p == 'd') {
            ++p;
            ret.diff = DIFFCOUNT + 1;
            if (*p) {
                for (int i = 0; i < DIFFCOUNT; ++i)
                    if (*p == kDiffChars[i])
                        ret.diff = i;
                ++p;
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.order);
        if (p.mode == MODE_ADJACENT)
            ret.push_back('a');
        if (full) {
            ret.push_back('d');
            ret.push_back(kDiffChars[p.diff]);
        }
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::choices("Mode", ":Unequal:Adjacent", static_cast<int>(p.mode)),
            ConfigField::integer("Size (s*s)", p.order),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[1].sval.c_str()),
            cfg[2].selected,
            static_cast<Mode>(cfg[0].selected));
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.order < 3 || p.order > 32)
            return "Order must be between 3 and 32";
        if (p.diff >= DIFFCOUNT)
            return "Unknown difficulty rating";
        if (p.order < 5 && p.mode == MODE_ADJACENT && p.diff >= DIFF_SET)
            return "Order must be at least 5 for Adjacent puzzles of this difficulty.";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        Params params = static_cast<const Params &>(gp);
        int o2 = params.order * params.order;
        int lscratch = o2 * 5;
        int ntries = 1;
        auto state = blank_game(params.order, params.mode);
        std::vector<int> scratch(static_cast<std::size_t>(lscratch));
        for (int i = 0; i < lscratch; ++i)
            scratch[i] = (i % o2) * 5 + 4 - (i / o2);

        std::unique_ptr<digit, SfreeDeleter> sq;

        while (true) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working)
                std::printf("new_game_desc: generating %s puzzle, ntries so far %d\n",
                            kDiffNames[params.diff], ntries);
#endif
            sq.reset(latin_generate(params.order, rs.raw()));
            latin_debug(sq.get(), params.order);

            rs.shuffle(std::span<int>(scratch.data(), static_cast<std::size_t>(lscratch / 5)));
            rs.shuffle(std::span<int>(scratch.data() + lscratch / 5,
                                      static_cast<std::size_t>(4 * lscratch / 5)));

            state->nums.fill(0);
            state->flags.fill(0);

            if (state->mode == MODE_ADJACENT)
                add_adjacent_flags(*state, sq.get());

            gg_solved = 0;
            if (game_assemble(*state, scratch, sq.get(), params.diff) < 0)
                continue;
            game_strip(*state, scratch, sq.get(), params.diff);

            if (params.diff > 0) {
                auto copy = std::make_unique<State>(*state);
                int nsol = solver_state(*copy, params.diff - 1);
                if (nsol > 0) {
#ifdef STANDALONE_SOLVER
                    if (solver_show_working)
                        std::printf("game_assemble: puzzle as generated is too easy.\n");
#endif
                    if (ntries < MAXTRIES) {
                        ++ntries;
                        continue;
                    }
#ifdef STANDALONE_SOLVER
                    if (solver_show_working)
                        std::printf("Unable to generate %s %dx%d after %d attempts.\n",
                                    kDiffNames[params.diff],
                                    params.order, params.order, MAXTRIES);
#endif
                    --params.diff;
                }
            }
            break;
        }

#ifdef STANDALONE_SOLVER
        if (solver_show_working)
            std::printf("new_game_desc: generated %s puzzle; %d attempts (%d solver).\n",
                        kDiffNames[params.diff], ntries, gg_solved);
#endif

        std::string ret;
        for (int y = 0; y < params.order; ++y) {
            for (int x = 0; x < params.order; ++x) {
                unsigned int f = state->flags(x, y);
                ret += std::to_string(state->nums(x, y));
                if (f & F_ADJ_UP)    ret.push_back('U');
                if (f & F_ADJ_RIGHT) ret.push_back('R');
                if (f & F_ADJ_DOWN)  ret.push_back('D');
                if (f & F_ADJ_LEFT)  ret.push_back('L');
                ret.push_back(',');
            }
        }
        aux = latin_desc(sq.get(), params.order);
        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const char *why = nullptr;
        auto dummy = load_game(static_cast<const Params &>(gp), desc, &why);
        if (dummy)
            assert(!why);
        else
            assert(why);
        return why;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        auto st = load_game(static_cast<const Params &>(gp), desc, nullptr);
        assert(st != nullptr);
        return st;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &,
                                     const char *aux, const char **) const override {
        if (aux)
            return std::string(aux);

        const auto &st = static_cast<const State &>(orig_gs);
        auto solved = std::make_unique<State>(st);
        for (int r = 0; r < st.order * st.order; ++r) {
            if (!(solved->flags[r] & F_IMMUTABLE))
                solved->nums[r] = 0;
        }
        int r = solver_state(*solved, DIFFCOUNT - 1);
        if (r > 0)
            return latin_desc(solved->nums.data(), solved->order);
        return std::nullopt;
    }

    std::string text_format(const GameState &gs) const override {
        return format_state_text(static_cast<const State &>(gs));
    }

    std::vector<KeyLabel> request_keys(const GameParams &gp) const override {
        int order = static_cast<const Params &>(gp).order;
        char off = (order > 9) ? '0' : '1';
        std::vector<KeyLabel> keys;
        keys.reserve(static_cast<std::size_t>(order + 1));

        for (int i = 0; i < order; ++i) {
            if (i == 10) off = 'a' - 10;
            keys.push_back({std::nullopt, i + off});
        }
        keys.push_back({std::nullopt, '\b'});
        return keys;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->hshow = ui->hcursor = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        auto &ui = static_cast<UI &>(gui);
        return {
            ConfigField::boolean("Keep mouse highlight after changing a pencil mark",
                                 ui.pencil_keep_highlight, "pencil-keep-highlight"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        static_cast<UI &>(gui).pencil_keep_highlight = cfg[PREF_PENCIL_KEEP_HIGHLIGHT].bval;
    }

    void changed_state(GameUI &gui, const GameState &, const GameState &new_gs) const override {
        auto &ui = static_cast<UI &>(gui);
        const auto &newst = static_cast<const State &>(new_gs);
        if (ui.hshow && ui.hpencil && !ui.hcursor && newst.nums(ui.hx, ui.hy) != 0)
            ui.hshow = false;
    }

    const char *current_key_label(const GameUI &gui, const GameState &,
                                  int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        if (ui.hshow && IS_CURSOR_SELECT(button))
            return ui.hpencil ? "Ink" : "Pencil";
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int ox, int oy, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int x = ds.from_coord(ox), y = ds.from_coord(oy);
        bool shift_or_control = (button & (MOD_SHFT | MOD_CTRL)) != 0;

        button = STRIP_BUTTON_MODIFIERS(button);

        if (x >= 0 && x < ds.order && y >= 0 && y < ds.order && IS_MOUSE_DOWN(button)) {
            if (oy - ds.coord(y) > ds.tilesize && ox - ds.coord(x) > ds.tilesize)
                return MoveResult::none();

            if (oy - ds.coord(y) > ds.tilesize) {
                if (st.flags(x, y) & F_ADJ_DOWN)
                    return MoveResult::move("F" + std::to_string(x) + "," + std::to_string(y) +
                                            "," + std::to_string(F_SPENT_DOWN));
                if (y + 1 < ds.order && (st.flags(x, y + 1) & F_ADJ_UP))
                    return MoveResult::move("F" + std::to_string(x) + "," + std::to_string(y + 1) +
                                            "," + std::to_string(F_SPENT_UP));
                return MoveResult::none();
            }

            if (ox - ds.coord(x) > ds.tilesize) {
                if (st.flags(x, y) & F_ADJ_RIGHT)
                    return MoveResult::move("F" + std::to_string(x) + "," + std::to_string(y) +
                                            "," + std::to_string(F_SPENT_RIGHT));
                if (x + 1 < ds.order && (st.flags(x + 1, y) & F_ADJ_LEFT))
                    return MoveResult::move("F" + std::to_string(x + 1) + "," + std::to_string(y) +
                                            "," + std::to_string(F_SPENT_LEFT));
                return MoveResult::none();
            }

            if (button == LEFT_BUTTON) {
                if (st.flags(x, y) & F_IMMUTABLE)
                    ui.hshow = false;
#ifdef STYLUS_BASED
                else if (x == ui.hx && y == ui.hy && ui.hshow && !ui.hpencil) {
                    ui.hpencil = true;
                    ui.hshow = (st.nums(x, y) == 0);
                } else if (x == ui.hx && y == ui.hy && ui.hshow && ui.hpencil)
#else
                else if (x == ui.hx && y == ui.hy && ui.hshow && !ui.hpencil)
#endif
                    ui.hshow = false;
                else {
                    ui.hx = x;
                    ui.hy = y;
                    ui.hpencil = false;
                    ui.hshow = true;
                }
                ui.hcursor = false;
                return MoveResult::ui_update();
            }
            if (button == RIGHT_BUTTON) {
                if (st.nums(x, y) != 0)
                    ui.hshow = false;
                else if (x == ui.hx && y == ui.hy && ui.hshow && ui.hpencil)
                    ui.hshow = false;
                else {
                    ui.hx = x;
                    ui.hy = y;
                    ui.hpencil = true;
                    ui.hshow = true;
                }
                ui.hcursor = false;
                return MoveResult::ui_update();
            }
        }

        if (IS_CURSOR_MOVE(button)) {
            if (shift_or_control) {
                int nx = ui.hx, ny = ui.hy;
                move_cursor(button, &nx, &ny, ds.order, ds.order, false, nullptr);
                ui.hshow = true;
                ui.hcursor = true;

                int i = 0;
                for (; i < 4 && (nx != ui.hx + kAdjThan[i].dx || ny != ui.hy + kAdjThan[i].dy); ++i) {}
                if (i == 4)
                    return MoveResult::ui_update();

                if (!((st.flags(ui.hx, ui.hy) & kAdjThan[i].f) ||
                      (st.flags(nx, ny) & kAdjThan[i].fo)))
                    return MoveResult::ui_update();

                bool self = (st.mode == MODE_ADJACENT)
                                ? (kAdjThan[i].dx >= 0 && kAdjThan[i].dy >= 0)
                                : ((st.flags(ui.hx, ui.hy) & kAdjThan[i].f) != 0);

                if (self)
                    return MoveResult::move("F" + std::to_string(ui.hx) + "," + std::to_string(ui.hy) +
                                            "," + std::to_string(adj_to_spent(kAdjThan[i].f)));
                return MoveResult::move("F" + std::to_string(nx) + "," + std::to_string(ny) +
                                        "," + std::to_string(adj_to_spent(kAdjThan[i].fo)));
            } else {
                ui.hcursor = true;
                return move_result_from_c(
                    move_cursor(button, &ui.hx, &ui.hy, ds.order, ds.order, false, &ui.hshow));
            }
        }

        if (ui.hshow && IS_CURSOR_SELECT(button)) {
            ui.hpencil = !ui.hpencil;
            ui.hcursor = true;
            return MoveResult::ui_update();
        }

        int n = c2n(button, st.order);
        if (ui.hshow && n >= 0 && n <= ds.order) {
            if (st.flags(ui.hx, ui.hy) & F_IMMUTABLE)
                return MoveResult::none();
            if (ui.hpencil && st.nums(ui.hx, ui.hy) > 0)
                return MoveResult::none();

            if ((!ui.hpencil || n == 0) && st.nums(ui.hx, ui.hy) == n) {
                bool anypencil = false;
                for (int i = 0; i < st.order; ++i)
                    anypencil = anypencil || (st.hint(ui.hx, ui.hy, i) != 0);
                if (!anypencil) {
                    if (!ui.hcursor) {
                        ui.hshow = false;
                        return MoveResult::ui_update();
                    }
                    return MoveResult::none();
                }
            }

            char ch = (ui.hpencil && n > 0) ? 'P' : 'R';
            std::string mv = std::string(1, ch) + std::to_string(ui.hx) + "," +
                             std::to_string(ui.hy) + "," + std::to_string(n);

            if (!ui.hcursor && !(ui.hpencil && ui.pencil_keep_highlight))
                ui.hshow = false;

            return MoveResult::move(std::move(mv));
        }

        if (button == 'H' || button == 'h')
            return MoveResult::move("H");
        if (button == 'M' || button == 'm')
            return MoveResult::move("M");

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move_sv) const override {
        const auto &st = static_cast<const State &>(gs);
        if (move_sv.empty())
            return nullptr;
        std::string move_str(move_sv);
        const char *move = move_str.c_str();
        int x = 0, y = 0, n = 0;

        if ((move[0] == 'P' || move[0] == 'R') &&
            std::sscanf(move + 1, "%d,%d,%d", &x, &y, &n) == 3 &&
            x >= 0 && x < st.order && y >= 0 && y < st.order &&
            n >= 0 && n <= st.order) {
            auto ret = std::make_unique<State>(st);
            if (move[0] == 'P' && n > 0) {
                ret->hint(x, y, n - 1) = !ret->hint(x, y, n - 1);
            } else {
                ret->nums(x, y) = static_cast<digit>(n);
                for (int i = 0; i < st.order; ++i)
                    ret->hint(x, y, i) = 0;
                if (!ret->completed && check_complete(ret->nums.data(), *ret, true) > 0)
                    ret->completed = true;
            }
            return ret;
        } else if (move[0] == 'S') {
            auto ret = std::make_unique<State>(st);
            ret->cheated = true;
            const char *p = move + 1;
            for (int i = 0; i < st.order * st.order; ++i) {
                int v = c2n(static_cast<unsigned char>(*p), st.order);
                if (!*p || v <= 0 || v > st.order)
                    return nullptr;
                ret->nums[i] = static_cast<digit>(v);
                ++p;
            }
            if (*p) return nullptr;
            if (!ret->completed && check_complete(ret->nums.data(), *ret, true) > 0)
                ret->completed = true;
            return ret;
        } else if (move[0] == 'M') {
            auto ret = std::make_unique<State>(st);
            std::fill(ret->hints.begin(), ret->hints.end(), static_cast<unsigned char>(1));
            return ret;
        } else if (move[0] == 'H') {
            auto ret = solver_hint(st, nullptr, DIFF_EASY, DIFF_EASY);
            check_complete(ret->nums.data(), *ret, true);
            return ret;
        } else if (move[0] == 'F' &&
                   std::sscanf(move + 1, "%d,%d,%d", &x, &y, &n) == 3 &&
                   x >= 0 && x < st.order && y >= 0 && y < st.order &&
                   (static_cast<unsigned int>(n) & ~F_SPENT_MASK) == 0) {
            auto ret = std::make_unique<State>(st);
            ret->flags(x, y) ^= static_cast<unsigned int>(n);
            return ret;
        }

        return nullptr;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        DrawState ds;
        ds.tilesize = tilesize;
        ds.order = p.order;
        x = y = ds.draw_size();
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);

        ret[COL_TEXT] = {0.0f, 0.0f, 0.0f};
        ret[COL_GRID] = {0.5f, 0.5f, 0.5f};
        ret[COL_GUESS] = {0.0f, 0.6f * ret[COL_BACKGROUND].g, 0.0f};
        ret[COL_ERROR] = {1.0f, 0.0f, 0.0f};
        ret[COL_PENCIL] = {
            0.5f * ret[COL_BACKGROUND].r,
            0.5f * ret[COL_BACKGROUND].g,
            ret[COL_BACKGROUND].b,
        };
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->order = st.order;
        ds->mode = st.mode;
        ds->nums.resize(st.order, st.order, 0);
        ds->hints.assign(static_cast<std::size_t>(st.order * st.order * st.order), 0);
        ds->flags.resize(st.order, st.order, 0);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        bool hflash = flashtime > 0.0f &&
                      (flashtime <= kFlashTime / 3.0f || flashtime >= kFlashTime * 2.0f / 3.0f);

        if (!ds.started) {
            int sz = ds.draw_size();
            dr.rect(0, 0, sz, sz, COL_BACKGROUND);
            dr.update(0, 0, sz, sz);
        }

        bool hchanged = (ds.hx != ui.hx || ds.hy != ui.hy ||
                         ds.hshow != ui.hshow || ds.hpencil != ui.hpencil);

        for (int x = 0; x < ds.order; ++x) {
            for (int y = 0; y < ds.order; ++y) {
                bool stale = !ds.started || (hflash != ds.hflash);

                if (hchanged && ((x == ui.hx && y == ui.hy) || (x == ds.hx && y == ds.hy)))
                    stale = true;

                if (st.nums(x, y) != ds.nums(x, y)) {
                    ds.nums(x, y) = st.nums(x, y);
                    stale = true;
                }
                if (st.flags(x, y) != ds.flags(x, y)) {
                    ds.flags(x, y) = st.flags(x, y);
                    stale = true;
                }
                if (ds.nums(x, y) == 0) {
                    for (int i = 0; i < ds.order; ++i) {
                        if (st.hint(x, y, i) != ds.hint(x, y, i)) {
                            ds.hint(x, y, i) = st.hint(x, y, i);
                            stale = true;
                        }
                    }
                }
                if (stale) {
                    draw_furniture(dr, ds, st, ui, x, y, hflash);
                    if (ds.nums(x, y) > 0)
                        draw_num(dr, ds, x, y);
                    else
                        draw_hints(dr, ds, x, y);
                }
            }
        }

        ds.hx = ui.hx;
        ds.hy = ui.hy;
        ds.hshow = ui.hshow;
        ds.hpencil = ui.hpencil;
        ds.started = true;
        ds.hflash = hflash;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed && !oldst.cheated && !newst.cheated)
            return kFlashTime;
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.hshow) {
            *x = ds.coord(ui.hx);
            *y = ds.coord(ui.hy);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *ui,
                    float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 1000, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &st = static_cast<const State &>(gs);
        int ink = print_mono_colour(dr.raw(), 0);
        int o = st.order;

        DrawState ds;
        ds.tilesize = tilesize;
        ds.order = o;

        print_line_width(dr.raw(), 2 * tilesize / 40);

        for (int y = 0; y < o; ++y) {
            for (int x = 0; x < o; ++x) {
                int ox = ds.coord(x), oy = ds.coord(y);
                digit n = st.nums(x, y);

                dr.rect_outline(ox, oy, tilesize, tilesize, ink);

                char str[2] = {n ? n2c(n, o) : ' ', '\0'};
                dr.text(ox + tilesize / 2, oy + tilesize / 2,
                        FONT_VARIABLE, tilesize / 2,
                        ALIGN_VCENTRE | ALIGN_HCENTRE, ink, str);

                if (st.mode == MODE_ADJACENT)
                    draw_adjs(dr, ds, ox, oy, st.flags(x, y), -1, ink);
                else
                    draw_gts(dr, ds, ox, oy, st.flags(x, y), -1, ink);
            }
        }
    }
};

} // namespace puzzles::unequal_game

PUZZLES_REGISTER_GAME(unequal, puzzles::unequal_game::UnequalGame)

#ifdef STANDALONE_SOLVER

namespace {

const char *quis = nullptr;

void pdiff(int diff) {
    using namespace puzzles::unequal_game;
    if (diff == DIFF_IMPOSSIBLE)
        std::printf("Game is impossible.\n");
    else if (diff == DIFF_UNFINISHED)
        std::printf("Game has incomplete.\n");
    else if (diff == DIFF_AMBIGUOUS)
        std::printf("Game has multiple solutions.\n");
    else
        std::printf("Game has difficulty %s.\n", kDiffNames[diff]);
}

int solve_puzzle(const puzzles::unequal_game::UnequalGame &game,
                 const puzzles::unequal_game::Params &p,
                 std::string_view desc, int debug) {
    using namespace puzzles::unequal_game;
    auto gs = game.new_game(nullptr, p, desc);
    auto &st = static_cast<State &>(*gs);
    SolverCtx *ctx = new_ctx(&st);
    struct latin_solver solver{};
    int diff;

    solver_show_working = debug;
    game_debug(st);

    if (latin_solver_alloc(&solver, st.nums.data(), st.order)) {
        diff = latin_solver_main(&solver, DIFF_RECURSIVE,
                                 DIFF_LATIN, DIFF_SET, DIFF_EXTREME,
                                 DIFF_EXTREME, DIFF_RECURSIVE,
                                 kUnequalSolvers, unequal_valid, ctx,
                                 clone_ctx, free_ctx);
    } else {
        diff = DIFF_IMPOSSIBLE;
    }

    free_ctx(ctx);
    latin_solver_free(&solver);

    if (debug) pdiff(diff);

    game_debug(st);
    return diff;
}

void check_params(const puzzles::unequal_game::UnequalGame &game,
                  const puzzles::unequal_game::Params &p) {
    if (const char *msg = game.validate_params(p, true)) {
        std::fprintf(stderr, "%s: %s", quis, msg);
        std::exit(1);
    }
}

int gen_puzzle(const puzzles::unequal_game::UnequalGame &game,
               const puzzles::unequal_game::Params &p,
               puzzles::Random rs, int debug) {
    check_params(game, p);
    solver_show_working = debug;
    std::optional<std::string> aux;
    std::string desc = game.new_desc(p, rs, aux, false);
    return solve_puzzle(game, p, desc, debug);
}

void soak_puzzles(const puzzles::unequal_game::UnequalGame &game,
                  puzzles::unequal_game::Params &p,
                  puzzles::Random rs) {
    using namespace puzzles::unequal_game;
    check_params(game, p);

    solver_show_working = 0;
    maxtries = 1;

    std::time_t tt_start = std::time(nullptr);
    std::time_t tt_now = tt_start;
    int n = 0, neasy = 0, realdiff = p.diff;

    std::printf("Soak-generating an %s %dx%d grid, difficulty %s.\n",
                p.mode == MODE_ADJACENT ? "adjacent" : "unequal",
                p.order, p.order, kDiffNames[p.diff]);

    while (true) {
        p.diff = realdiff;
        std::optional<std::string> aux;
        std::string desc = game.new_desc(p, rs, aux, false);
        auto gs = game.new_game(nullptr, p, desc);
        solver_state(static_cast<State &>(*gs), DIFF_RECURSIVE);

        ++n;
        if (realdiff != p.diff) ++neasy;

        std::time_t tt_last = std::time(nullptr);
        if (tt_last > tt_now) {
            tt_now = tt_last;
            std::printf("%d total, %3.1f/s; %d/%2.1f%% easy, %3.1f/s good.\n",
                        n, static_cast<double>(n) / static_cast<double>(tt_now - tt_start),
                        neasy, static_cast<double>(neasy) * 100.0 / static_cast<double>(n),
                        static_cast<double>(n - neasy) / static_cast<double>(tt_now - tt_start));
        }
    }
}

void usage_exit(const char *msg) {
    if (msg)
        std::fprintf(stderr, "%s: %s\n", quis, msg);
    std::fprintf(stderr, "Usage: %s [--seed SEED] --soak <params> | [game_id [game_id ...]]\n", quis);
    std::exit(1);
}

} // namespace

int main(int argc, const char *argv[]) {
    using namespace puzzles::unequal_game;
    UnequalGame game;
    std::time_t seed = std::time(nullptr);
    int do_soak = 0;

    maxtries = 50;
    quis = argv[0];

    while (--argc > 0) {
        const char *p = *++argv;
        if (std::strcmp(p, "--soak") == 0) {
            do_soak = 1;
        } else if (std::strcmp(p, "--seed") == 0) {
            if (argc == 0)
                usage_exit("--seed needs an argument");
            seed = static_cast<std::time_t>(std::atoi(*++argv));
            --argc;
        } else if (*p == '-') {
            usage_exit("unrecognised option");
        } else {
            break;
        }
    }

    std::unique_ptr<random_state, decltype(&random_free)> rs_owner(
        random_new(reinterpret_cast<const char *>(&seed), sizeof(std::time_t)),
        &random_free);
    puzzles::Random rs(rs_owner.get());

    if (do_soak == 1) {
        if (argc != 1) usage_exit("only one argument for --soak");
        auto gp = game.default_params();
        auto &p = static_cast<Params &>(*gp);
        game.decode_params(p, *argv);
        soak_puzzles(game, p, rs);
    } else if (argc > 0) {
        for (int i = 0; i < argc; ++i) {
            std::string id = *argv++;
            auto colon = id.find(':');
            auto gp = game.default_params();
            auto &p = static_cast<Params &>(*gp);
            if (colon != std::string::npos) {
                std::string pstr = id.substr(0, colon);
                std::string desc = id.substr(colon + 1);
                game.decode_params(p, pstr);
                if (const char *err = game.validate_desc(p, desc)) {
                    std::fprintf(stderr, "%s: %s\n", quis, err);
                    return 1;
                }
                solve_puzzle(game, p, desc, 1);
            } else {
                game.decode_params(p, id);
                gen_puzzle(game, p, rs, 1);
            }
        }
    } else {
        while (true) {
            auto gp = game.default_params();
            auto &p = static_cast<Params &>(*gp);
            p.order = static_cast<int>(rs.upto(7)) + 3;
            p.diff = static_cast<int>(rs.upto(4));
            int diff = gen_puzzle(game, p, rs, 0);
            pdiff(diff);
        }
    }

    return 0;
}

#endif
