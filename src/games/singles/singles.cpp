/*
 * singles.cpp: implementation of Hitori ('let me alone') from Nikoli.
 */

#include "puzzles/dsf.hpp"
#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"
#include "latin.h"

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

namespace puzzles::singles_game {

#ifdef STANDALONE_SOLVER
static bool verbose = false;
#endif

constexpr int kPreferredTileSize = 32;
constexpr float kFlashTime = 0.7f;
constexpr int kMaxTries = 20;

enum Colour {
    COL_BACKGROUND,
    COL_UNUSED1,
    COL_LOWLIGHT,
    COL_BLACK,
    COL_WHITE,
    COL_BLACKNUM,
    COL_GRID,
    COL_CURSOR,
    COL_ERROR,
    NCOLOURS
};

enum Diff {
    DIFF_EASY,
    DIFF_TRICKY,
    DIFF_MAX,
    DIFF_ANY
};

constexpr std::array<const char *, DIFF_MAX> kDiffNames = {"Easy", "Tricky"};
constexpr std::array<char, DIFF_MAX> kDiffChars = {'e', 'k'};
constexpr const char *kDiffConfig = ":Easy:Tricky";

constexpr unsigned int F_BLACK   = 0x1;
constexpr unsigned int F_CIRCLE  = 0x2;
constexpr unsigned int F_ERROR   = 0x4;
constexpr unsigned int F_SCRATCH = 0x8;

constexpr unsigned int CC_MARK_ERRORS = 1;
constexpr unsigned int CC_MUST_FILL   = 2;

constexpr unsigned int DS_BLACK      = 0x1;
constexpr unsigned int DS_CIRCLE     = 0x2;
constexpr unsigned int DS_CURSOR     = 0x4;
constexpr unsigned int DS_BLACK_NUM  = 0x8;
constexpr unsigned int DS_ERROR      = 0x10;
constexpr unsigned int DS_FLASH      = 0x20;
constexpr unsigned int DS_IMPOSSIBLE = 0x40;

constexpr std::array<int, 4> kDx = {0, 1, 0, -1};
constexpr std::array<int, 4> kDy = {-1, 0, 1, 0};

struct Params : Cloneable<Params, GameParams> {
    int w = 5;
    int h = 5;
    int diff = DIFF_EASY;

    Params() = default;
    Params(int w_, int h_, int diff_) : w(w_), h(h_), diff(diff_) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int n = 0;
    int o = 0; // max(w, h)
    bool completed = false;
    bool used_solve = false;
    bool impossible = false;
    Grid2D<int> nums;
    Grid2D<unsigned int> flags;

    State() = default;
    State(int w_, int h_)
        : w(w_), h(h_), n(w_ * h_), o(std::max(w_, h_)),
          nums(w_, h_, 0), flags(w_, h_, 0u) {}

    bool in_grid(int x, int y) const noexcept {
        return x >= 0 && x < w && y >= 0 && y < h;
    }
};

struct UI : GameUI {
    int cx = 0;
    int cy = 0;
    bool cshow = false;
    bool show_black_nums = false;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    bool started = false;
    int w = 0;
    int h = 0;
    int n = 0;
    Grid2D<unsigned int> flags;

    int border() const noexcept { return tilesize / 2; }
    int crad() const noexcept { return (tilesize / 2) - 1; }
    int textsz() const noexcept { return (14 * crad() / 10) - 1; }
    int coord(int c) const noexcept { return c * tilesize + border(); }
    int from_coord(int c) const noexcept { return (c - border() + tilesize) / tilesize - 1; }
};

namespace {

MoveResult move_result_from_c(char *r) {
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    return MoveResult::none();
}

char n2c(int num) noexcept {
    if (num < 10)
        return static_cast<char>('0' + num);
    if (num < 10 + 26)
        return static_cast<char>('a' + num - 10);
    return static_cast<char>('A' + num - 10 - 26);
}

int c2n(char c) noexcept {
    if (std::isdigit(static_cast<unsigned char>(c)))
        return c - '0';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z')
        return c - 'A' + 10 + 26;
    return -1;
}

const char *unpick_desc(const Params &params, std::string_view desc,
                        std::unique_ptr<State> *sout) {
    auto state = std::make_unique<State>(params.w, params.h);
    if (static_cast<int>(desc.size()) != state->n)
        return "Game description is wrong length";

    for (int i = 0; i < state->n; ++i) {
        int num = c2n(desc[static_cast<std::size_t>(i)]);
        if (num <= 0 || num > state->o)
            return "Game description contains unexpected characters";
        state->nums[i] = num;
    }

    if (sout) *sout = std::move(state);
    return nullptr;
}

std::string generate_desc(const State &state, bool issolve) {
    std::string ret;
    ret.reserve(static_cast<std::size_t>(state.n + (issolve ? 1 : 0)));
    if (issolve) ret.push_back('S');
    for (int i = 0; i < state.n; ++i)
        ret.push_back(n2c(state.nums[i]));
    return ret;
}

std::string format_state_text(const State &state) {
    std::string ret;
    ret.reserve(static_cast<std::size_t>(state.w * 2 * state.h * 2));
    for (int y = 0; y < state.h; ++y) {
        for (int x = 0; x < state.w; ++x) {
            int i = y * state.w + x;
            if (x > 0) ret.push_back(' ');
            ret.push_back((state.flags[i] & F_BLACK) ? '*' : n2c(state.nums[i]));
        }
        ret.push_back('\n');
        for (int x = 0; x < state.w; ++x) {
            int i = y * state.w + x;
            if (x > 0) ret.push_back(' ');
            ret.push_back((state.flags[i] & F_CIRCLE) ? '~' : ' ');
        }
        ret.push_back('\n');
    }
    return ret;
}

void connect_if_same(const State &state, DisjointSet &dsf, int i1, int i2) {
    if ((state.flags[i1] & F_BLACK) != (state.flags[i2] & F_BLACK))
        return;
    dsf.merge(dsf.canonify(i1), dsf.canonify(i2));
}

void connect_dsf(const State &state, DisjointSet &dsf) {
    dsf.reinit();
    for (int x = 0; x < state.w; ++x) {
        for (int y = 0; y < state.h; ++y) {
            int i = y * state.w + x;
            if (x < state.w - 1)
                connect_if_same(state, dsf, i, i + 1);
            if (y < state.h - 1)
                connect_if_same(state, dsf, i, i + state.w);
        }
    }
}

int check_rowcol(State &state, int starti, int di, int sz, unsigned int flags) {
    int nerr = 0;
    for (int n = 0, i = starti; n < sz; ++n, i += di) {
        if (state.flags[i] & F_BLACK) continue;
        for (int m = n + 1, j = i + di; m < sz; ++m, j += di) {
            if (state.flags[j] & F_BLACK) continue;
            if (state.nums[i] != state.nums[j]) continue;

            ++nerr;
            if (!(flags & CC_MARK_ERRORS)) continue;

            if ((state.flags[i] & F_CIRCLE) && (state.flags[j] & F_CIRCLE)) {
                state.flags[i] |= F_ERROR;
                state.flags[j] |= F_ERROR;
            }
        }
    }
    return nerr;
}

bool check_complete(State &state, unsigned int flags) {
    DisjointSet dsf(state.n);
    int error = 0;

    if (flags & CC_MARK_ERRORS) {
        for (int i = 0; i < state.n; ++i)
            state.flags[i] &= ~F_ERROR;
    }
    connect_dsf(state, dsf);

    if (flags & CC_MUST_FILL) {
        for (int i = 0; i < state.n; ++i) {
            if (!(state.flags[i] & F_BLACK) && !(state.flags[i] & F_CIRCLE))
                ++error;
        }
    }

    int nwhite = 0;
    for (int i = 0; i < state.n; ++i) {
        if (state.flags[i] & F_BLACK) {
            if (dsf.component_size(i) > 1) {
                ++error;
                if (flags & CC_MARK_ERRORS)
                    state.flags[i] |= F_ERROR;
            }
        } else {
            ++nwhite;
        }
    }

    for (int x = 0; x < state.w; ++x)
        error += check_rowcol(state, x, state.w, state.h, flags);
    for (int y = 0; y < state.h; ++y)
        error += check_rowcol(state, y * state.w, 1, state.w, flags);

    int largest = 0, canonical = -1;
    for (int i = 0; i < state.n; ++i) {
        if (!(state.flags[i] & F_BLACK)) {
            int sz = dsf.component_size(i);
            if (largest < sz) {
                largest = sz;
                canonical = dsf.canonify(i);
            }
        }
    }

    if (largest < nwhite) {
        for (int i = 0; i < state.n; ++i) {
            if (!(state.flags[i] & F_BLACK) && dsf.canonify(i) != canonical) {
                ++error;
                if (flags & CC_MARK_ERRORS)
                    state.flags[i] |= F_ERROR;
            }
        }
    }

    return error == 0;
}

std::string game_state_diff(const State &src, const State &dst, bool issolve) {
    assert(src.n == dst.n);
    std::string ret;
    unsigned int fmask = F_BLACK | F_CIRCLE;

    if (issolve) ret += "S;";

    for (int x = 0; x < dst.w; ++x) {
        for (int y = 0; y < dst.h; ++y) {
            int i = y * dst.w + x;
            if ((src.flags[i] & fmask) != (dst.flags[i] & fmask)) {
                assert((dst.flags[i] & fmask) != fmask);
                char c = (dst.flags[i] & F_BLACK) ? 'B'
                       : (dst.flags[i] & F_CIRCLE) ? 'C' : 'E';
                ret.push_back(c);
                ret += std::to_string(x);
                ret.push_back(',');
                ret += std::to_string(y);
                ret.push_back(';');
            }
        }
    }
    return ret;
}

/* --- Solver --- */

enum class OpKind { Black, Circle };

struct SolverOp {
    int x = 0;
    int y = 0;
    OpKind op = OpKind::Black;
    const char *desc = nullptr;
};

struct SolverState {
    std::vector<SolverOp> ops;
    std::vector<int> scratch;

    explicit SolverState(int n) : scratch(static_cast<std::size_t>(n), -1) {}

    void add(int x, int y, OpKind op, const char *desc) {
        ops.push_back({x, y, op, desc});
    }
};

void solver_op_circle(State &state, SolverState &ss, int x, int y) {
    if (!state.in_grid(x, y)) return;
    int i = y * state.w + x;
    if (state.flags[i] & F_BLACK) {
        state.impossible = true;
        return;
    }
    if (!(state.flags[i] & F_CIRCLE))
        ss.add(x, y, OpKind::Circle, "SB - adjacent to black square");
}

void solver_op_blacken(State &state, SolverState &ss, int x, int y, int num) {
    if (!state.in_grid(x, y)) return;
    int i = y * state.w + x;
    if (state.nums[i] != num) return;
    if (state.flags[i] & F_CIRCLE) {
        state.impossible = true;
        return;
    }
    if (!(state.flags[i] & F_BLACK))
        ss.add(x, y, OpKind::Black, "SC - number on same row/col as circled");
}

int solver_ops_do(State &state, SolverState &ss) {
    std::size_t next_op = 0;
    int n_ops = 0;

    while (next_op < ss.ops.size()) {
        SolverOp op = ss.ops[next_op++];
        int i = op.y * state.w + op.x;

        if (op.op == OpKind::Black) {
            if (state.flags[i] & F_CIRCLE) {
                state.impossible = true;
                return n_ops;
            }
            if (!(state.flags[i] & F_BLACK)) {
#ifdef STANDALONE_SOLVER
                if (verbose)
                    std::printf("Adding black at (%d,%d): %s\n", op.x, op.y, op.desc);
#endif
                state.flags[i] |= F_BLACK;
                ++n_ops;
                solver_op_circle(state, ss, op.x - 1, op.y);
                solver_op_circle(state, ss, op.x + 1, op.y);
                solver_op_circle(state, ss, op.x, op.y - 1);
                solver_op_circle(state, ss, op.x, op.y + 1);
            }
        } else {
            if (state.flags[i] & F_BLACK) {
                state.impossible = true;
                return n_ops;
            }
            if (!(state.flags[i] & F_CIRCLE)) {
#ifdef STANDALONE_SOLVER
                if (verbose)
                    std::printf("Adding circle at (%d,%d): %s\n", op.x, op.y, op.desc);
#endif
                state.flags[i] |= F_CIRCLE;
                ++n_ops;
                for (int x = 0; x < state.w; ++x)
                    if (x != op.x)
                        solver_op_blacken(state, ss, x, op.y, state.nums[i]);
                for (int y = 0; y < state.h; ++y)
                    if (y != op.y)
                        solver_op_blacken(state, ss, op.x, y, state.nums[i]);
            }
        }
    }
    ss.ops.clear();
    return n_ops;
}

int solve_singlesep(const State &state, SolverState &ss) {
    std::size_t start_ops = ss.ops.size();
    for (int x = 0; x < state.w; ++x) {
        for (int y = 0; y < state.h; ++y) {
            int i = y * state.w + x;
            int ir = i + 1, irr = ir + 1;
            if (x < state.w - 2 &&
                state.nums[i] == state.nums[irr] &&
                !(state.flags[ir] & F_CIRCLE)) {
                ss.add(x + 1, y, OpKind::Circle, "SP/ST - between identical nums");
            }
            int id = i + state.w, idd = id + state.w;
            if (y < state.h - 2 &&
                state.nums[i] == state.nums[idd] &&
                !(state.flags[id] & F_CIRCLE)) {
                ss.add(x, y + 1, OpKind::Circle, "SP/ST - between identical nums");
            }
        }
    }
    return static_cast<int>(ss.ops.size() - start_ops);
}

int solve_doubles(const State &state, SolverState &ss) {
    std::size_t start_ops = ss.ops.size();
    for (int y = 0, i = 0; y < state.h; ++y) {
        for (int x = 0; x < state.w; ++x, ++i) {
            assert(i == y * state.w + x);
            if (state.flags[i] & F_BLACK) continue;

            int ii = i + 1;
            if (x < state.w - 1 &&
                !(state.flags[ii] & F_BLACK) &&
                state.nums[i] == state.nums[ii]) {
                for (int xy = 0; xy < state.w; ++xy) {
                    if (xy == x || xy == x + 1) continue;
                    if (state.nums[y * state.w + xy] == state.nums[i] &&
                        !(state.flags[y * state.w + xy] & F_BLACK))
                        ss.add(xy, y, OpKind::Black, "PI - same row as pair");
                }
            }

            ii = i + state.w;
            if (y < state.h - 1 &&
                !(state.flags[ii] & F_BLACK) &&
                state.nums[i] == state.nums[ii]) {
                for (int xy = 0; xy < state.h; ++xy) {
                    if (xy == y || xy == y + 1) continue;
                    if (state.nums[xy * state.w + x] == state.nums[i] &&
                        !(state.flags[xy * state.w + x] & F_BLACK))
                        ss.add(x, xy, OpKind::Black, "PI - same col as pair");
                }
            }
        }
    }
    return static_cast<int>(ss.ops.size() - start_ops);
}

int solve_allblackbutone(State &state, SolverState &ss) {
    std::size_t start_ops = ss.ops.size();
    std::array<int, 4> dis = {-state.w, 1, state.w, -1};

    for (int y = 0, i = 0; y < state.h; ++y) {
        for (int x = 0; x < state.w; ++x, ++i) {
            assert(i == y * state.w + x);
            if (state.flags[i] & F_BLACK) continue;

            int ifree = -1;
            bool skip = false;
            for (int d = 0; d < 4; ++d) {
                int xd = x + kDx[d], yd = y + kDy[d], id = i + dis[d];
                if (!state.in_grid(xd, yd)) continue;

                if (state.flags[id] & F_CIRCLE) {
                    skip = true;
                    break;
                }
                if (!(state.flags[id] & F_BLACK)) {
                    if (ifree != -1) {
                        skip = true;
                        break;
                    }
                    ifree = id;
                }
            }
            if (skip) continue;

            if (ifree != -1) {
                ss.add(ifree % state.w, ifree / state.w, OpKind::Circle,
                       "CC/CE/QM: white cell with single non-black around it");
            } else {
                state.impossible = true;
                return 0;
            }
        }
    }
    return static_cast<int>(ss.ops.size() - start_ops);
}

void solve_corner(const State &state, SolverState &ss, int x, int y, int dx, int dy) {
    std::array<int, 4> is{}, ns{};
    int w = state.w;

    for (int yy = 0; yy < 2; ++yy) {
        for (int xx = 0; xx < 2; ++xx) {
            is[yy * 2 + xx] = (y + dy * yy) * w + (x + dx * xx);
            ns[yy * 2 + xx] = state.nums[is[yy * 2 + xx]];
        }
    }

    if (ns[0] == ns[1] && ns[0] == ns[2] && ns[0] == ns[3]) {
        ss.add(is[0] % w, is[0] / w, OpKind::Black, "QC: corner with 4 matching");
        ss.add(is[3] % w, is[3] / w, OpKind::Black, "QC: corner with 4 matching");
    } else if (ns[0] == ns[1] && ns[0] == ns[2]) {
        ss.add(is[0] % w, is[0] / w, OpKind::Black, "TC: corner apex from 3 matching");
    } else if (ns[1] == ns[2] && ns[1] == ns[3]) {
        ss.add(is[3] % w, is[3] / w, OpKind::Black, "TC: inside apex from 3 matching");
    } else if (ns[0] == ns[1] || ns[1] == ns[3]) {
        ss.add(is[2] % w, is[2] / w, OpKind::Circle, "DC: corner with 2 matching");
    } else if (ns[0] == ns[2] || ns[2] == ns[3]) {
        ss.add(is[1] % w, is[1] / w, OpKind::Circle, "DC: corner with 2 matching");
    }
}

int solve_corners(const State &state, SolverState &ss) {
    std::size_t start_ops = ss.ops.size();
    solve_corner(state, ss, 0,           0,           1,  1);
    solve_corner(state, ss, state.w - 1, 0,          -1,  1);
    solve_corner(state, ss, state.w - 1, state.h - 1, -1, -1);
    solve_corner(state, ss, 0,           state.h - 1,  1, -1);
    return static_cast<int>(ss.ops.size() - start_ops);
}

void solve_offsetpair_pair(const State &state, SolverState &ss,
                           int x1, int y1, int x2, int y2) {
    int ox = 0, oy = 0;
    int w = state.w;

    if (x1 == x2) {
        ox = 1; oy = 0;
    } else {
        assert(y1 == y2);
        ox = 0; oy = 1;
    }

    int ax = x1 + ox, ay = y1 + oy;
    assert(state.in_grid(ax, ay));
    int an = state.nums[ay * w + ax];

    std::array<int, 2> dx = {x2 + ox + oy, x2 + ox - oy};
    std::array<int, 2> dy = {y2 + oy + ox, y2 + oy - ox};

    for (int d = 0; d < 2; ++d) {
        if (state.in_grid(dx[d], dy[d]) && (dx[d] != ax || dy[d] != ay)) {
            int dn = state.nums[dy[d] * w + dx[d]];
            if (an == dn) {
                int xd = dx[d] - x2, yd = dy[d] - y2;
                ss.add(x2 + xd, y2, OpKind::Circle, "IP: next to offset-pair");
                ss.add(x2, y2 + yd, OpKind::Circle, "IP: next to offset-pair");
            }
        }
    }
}

int solve_offsetpair(const State &state, SolverState &ss) {
    std::size_t start_ops = ss.ops.size();
    for (int x = 0; x < state.w - 1; ++x) {
        for (int y = 0; y < state.h; ++y) {
            int n1 = state.nums[y * state.w + x];
            for (int yy = y + 1; yy < state.h; ++yy) {
                int n2 = state.nums[yy * state.w + x];
                if (n1 == n2) {
                    solve_offsetpair_pair(state, ss, x, y, x, yy);
                    solve_offsetpair_pair(state, ss, x, yy, x, y);
                }
            }
        }
    }
    for (int y = 0; y < state.h - 1; ++y) {
        for (int x = 0; x < state.w; ++x) {
            int n1 = state.nums[y * state.w + x];
            for (int xx = x + 1; xx < state.w; ++xx) {
                int n2 = state.nums[y * state.w + xx];
                if (n1 == n2) {
                    solve_offsetpair_pair(state, ss, x, y, xx, y);
                    solve_offsetpair_pair(state, ss, xx, y, x, y);
                }
            }
        }
    }
    return static_cast<int>(ss.ops.size() - start_ops);
}

bool solve_hassinglewhiteregion(State &state, SolverState &ss) {
    int nwhite = 0, lwhite = -1;
    for (int i = 0; i < state.n; ++i) {
        if (!(state.flags[i] & F_BLACK)) {
            ++nwhite;
            lwhite = i;
        }
        state.flags[i] &= ~F_SCRATCH;
    }
    if (lwhite == -1) {
        state.impossible = true;
        return false;
    }

    std::fill(ss.scratch.begin(), ss.scratch.end(), -1);
    ss.scratch[0] = lwhite;
    state.flags[lwhite] |= F_SCRATCH;
    int start = 0, end = 1, next = 1;
    while (start < end) {
        for (int a = start; a < end; ++a) {
            int i = ss.scratch[static_cast<std::size_t>(a)];
            assert(i != -1);
            for (int d = 0; d < 4; ++d) {
                int x = (i % state.w) + kDx[d];
                int y = (i / state.w) + kDy[d];
                if (!state.in_grid(x, y)) continue;
                int j = y * state.w + x;
                if (state.flags[j] & (F_BLACK | F_SCRATCH)) continue;
                ss.scratch[static_cast<std::size_t>(next++)] = j;
                state.flags[j] |= F_SCRATCH;
            }
        }
        start = end;
        end = next;
    }
    return next == nwhite;
}

void solve_removesplits_check(State &state, SolverState &ss, int x, int y) {
    if (!state.in_grid(x, y)) return;
    int i = y * state.w + x;
    if ((state.flags[i] & F_CIRCLE) || (state.flags[i] & F_BLACK))
        return;

    state.flags[i] |= F_BLACK;
    bool issingle = solve_hassinglewhiteregion(state, ss);
    state.flags[i] &= ~F_BLACK;

    if (!issingle)
        ss.add(x, y, OpKind::Circle, "MC: black square here would split white region");
}

int solve_removesplits(State &state, SolverState &ss) {
    std::size_t start_ops = ss.ops.size();
    if (!solve_hassinglewhiteregion(state, ss)) {
        state.impossible = true;
        return 0;
    }

    for (int i = 0; i < state.n; ++i) {
        if (!(state.flags[i] & F_BLACK)) continue;
        int x = i % state.w, y = i / state.w;
        solve_removesplits_check(state, ss, x - 1, y - 1);
        solve_removesplits_check(state, ss, x + 1, y - 1);
        solve_removesplits_check(state, ss, x + 1, y + 1);
        solve_removesplits_check(state, ss, x - 1, y + 1);
    }
    return static_cast<int>(ss.ops.size() - start_ops);
}

int solve_sneaky(State &state, SolverState *ss) {
    int nunique = 0;
    for (int i = 0; i < state.n; ++i)
        state.flags[i] &= ~F_SCRATCH;

    for (int x = 0; x < state.w; ++x) {
        for (int y = 0; y < state.h; ++y) {
            int i = y * state.w + x;
            for (int xx = x; xx < state.w; ++xx) {
                int ii = y * state.w + xx;
                if (i == ii) continue;
                if (state.nums[i] == state.nums[ii]) {
                    state.flags[i] |= F_SCRATCH;
                    state.flags[ii] |= F_SCRATCH;
                }
            }
            for (int yy = y; yy < state.h; ++yy) {
                int ii = yy * state.w + x;
                if (i == ii) continue;
                if (state.nums[i] == state.nums[ii]) {
                    state.flags[i] |= F_SCRATCH;
                    state.flags[ii] |= F_SCRATCH;
                }
            }
        }
    }

    for (int i = 0; i < state.n; ++i) {
        if (!(state.flags[i] & F_SCRATCH)) {
            if (ss)
                ss->add(i % state.w, i / state.w, OpKind::Circle,
                        "SNEAKY: only one of its number in row and col");
            ++nunique;
        } else {
            state.flags[i] &= ~F_SCRATCH;
        }
    }
    return nunique;
}

int solve_specific(State &state, int diff, bool sneaky) {
    SolverState ss(state.n);

    if (sneaky) solve_sneaky(state, &ss);

    solve_singlesep(state, ss);
    solve_doubles(state, ss);
    solve_corners(state, ss);

    if (diff >= DIFF_TRICKY)
        solve_offsetpair(state, ss);

    while (true) {
        if (!ss.ops.empty()) solver_ops_do(state, ss);
        if (state.impossible) break;

        if (solve_allblackbutone(state, ss) > 0) continue;
        if (state.impossible) break;

        if (diff >= DIFF_TRICKY) {
            if (solve_removesplits(state, ss) > 0) continue;
            if (state.impossible) break;
        }
        break;
    }

    return state.impossible ? -1 : (check_complete(state, CC_MUST_FILL) ? 1 : 0);
}

bool new_game_is_good(const Params &params, const State &state, State &tosolve) {
    tosolve.nums = state.nums;
    tosolve.flags.fill(0u);
    tosolve.completed = false;
    tosolve.impossible = false;

    assert(params.diff < DIFF_MAX);
    int sret = solve_specific(tosolve, params.diff, false);
    int sret_easy = 0;
    if (params.diff > DIFF_EASY) {
        tosolve.flags.fill(0u);
        tosolve.completed = false;
        tosolve.impossible = false;
        sret_easy = solve_specific(tosolve, params.diff - 1, true);
    }

    return !(sret <= 0 || sret_easy > 0);
}

int best_black_col(const State &state, Random rs, std::vector<int> &scratch,
                   int idx, std::vector<int> &rownums, std::vector<int> &colnums) {
    int w = state.w, x = idx % w, y = idx / w, o = state.o;

    for (int i = 0; i < o; ++i)
        scratch[static_cast<std::size_t>(i)] = i;
    rs.shuffle(std::span<int>(scratch.data(), static_cast<std::size_t>(o)));

    int chosen = 0;
    for (int i = 0; i < o; ++i) {
        int j = scratch[static_cast<std::size_t>(i)] + 1;
        if (rownums[static_cast<std::size_t>(y * o + j - 1)] == 1 &&
            colnums[static_cast<std::size_t>(x * o + j - 1)] == 1) {
            chosen = j;
            break;
        }
    }

    if (chosen == 0) {
        for (int i = 0; i < o; ++i) {
            int j = scratch[static_cast<std::size_t>(i)] + 1;
            if (rownums[static_cast<std::size_t>(y * o + j - 1)] != 0 ||
                colnums[static_cast<std::size_t>(x * o + j - 1)] != 0) {
                chosen = j;
                break;
            }
        }
    }
    assert(chosen != 0 && "unable to place number under black cell.");

    rownums[static_cast<std::size_t>(y * o + chosen - 1)] += 1;
    colnums[static_cast<std::size_t>(x * o + chosen - 1)] += 1;
    return chosen;
}

void tile_redraw(Drawing dr, const DrawState &ds, int x, int y,
                 int num, unsigned int f) {
    int tcol = 0, bg = 0;
    bool dnum = false;

    if (f & DS_BLACK) {
        bg = (f & DS_ERROR) ? COL_ERROR : COL_BLACK;
        tcol = COL_BLACKNUM;
        dnum = (f & DS_BLACK_NUM) != 0;
    } else {
        bg = (f & DS_FLASH) ? COL_LOWLIGHT : COL_BACKGROUND;
        tcol = (f & DS_ERROR) ? COL_ERROR : COL_BLACK;
        dnum = true;
    }

    int ts = ds.tilesize;
    int cx = x + ts / 2, cy = y + ts / 2;

    dr.rect(x, y, ts, ts, bg);
    dr.rect_outline(x, y, ts, ts, (f & DS_IMPOSSIBLE) ? COL_ERROR : COL_GRID);

    if (f & DS_CIRCLE) {
        dr.circle(cx, cy, ds.crad(), tcol, tcol);
        dr.circle(cx, cy, ds.crad() - 1, bg, tcol);
    }

    if (dnum) {
        std::string buf = std::to_string(num);
        int tsz = (buf.size() == 1)
                      ? ds.textsz()
                      : (ds.crad() * 2 - 1) / static_cast<int>(buf.size());
        dr.text(cx, cy, FONT_VARIABLE, tsz, ALIGN_VCENTRE | ALIGN_HCENTRE, tcol, buf);
    }

    if (f & DS_CURSOR)
        dr.rect_corners(cx, cy, ds.textsz() / 2, COL_CURSOR);

    dr.update(x, y, ts, ts);
}

} // namespace

class SinglesGame final : public Game {
public:
    const char *name() const override { return "Singles"; }
    const char *winhelp_topic() const override { return "games.singles"; }
    const char *htmlhelp_topic() const override { return "singles"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_prefs() const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    bool wants_statusbar() const override { return false; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(5, 5, DIFF_EASY);
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<std::tuple<int, int, int>, 10> kPresets = {{
            { 5,  5, DIFF_EASY},
            { 5,  5, DIFF_TRICKY},
            { 6,  6, DIFF_EASY},
            { 6,  6, DIFF_TRICKY},
            { 8,  8, DIFF_EASY},
            { 8,  8, DIFF_TRICKY},
            {10, 10, DIFF_EASY},
            {10, 10, DIFF_TRICKY},
            {12, 12, DIFF_EASY},
            {12, 12, DIFF_TRICKY},
        }};
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (auto [w, h, d] : kPresets) {
            std::string title = std::to_string(w) + "x" + std::to_string(h) + " " + kDiffNames[d];
            out.push_back({std::move(title), std::make_unique<Params>(w, h, d)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string tmp(sv);
        const char *p = tmp.c_str();

        ret.w = ret.h = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            ret.h = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        }
        if (*p == 'd') {
            ret.diff = DIFF_MAX;
            ++p;
            for (int i = 0; i < DIFF_MAX; ++i) {
                if (*p == kDiffChars[i])
                    ret.diff = i;
            }
            if (*p) ++p;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (full) {
            ret.push_back('d');
            ret.push_back(kDiffChars[p.diff]);
        }
        return ret;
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
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[2].selected);
    }

    const char *validate_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 2 || p.h < 2)
            return "Width and height must be at least two";
        if (p.w > 10 + 26 + 26 || p.h > 10 + 26 + 26)
            return "Puzzle is too large";
        if (full && (p.diff < 0 || p.diff >= DIFF_MAX))
            return "Unknown difficulty rating";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        Params params = static_cast<const Params &>(gp);
        State state(params.w, params.h);
        State tosolve(params.w, params.h);
        int w = state.w, h = state.h, o = state.o;
        SolverState ss(state.n);

        if ((w < 4 || h < 4) && params.diff > DIFF_EASY)
            params.diff = DIFF_EASY;

        std::vector<int> scratch(static_cast<std::size_t>(state.n));
        std::vector<int> rownums(static_cast<std::size_t>(h * o));
        std::vector<int> colnums(static_cast<std::size_t>(w * o));

        while (true) {
            ss.ops.clear();
            state.flags.fill(0u);
            state.impossible = false;

            {
                std::unique_ptr<digit, decltype(&::sfree)> latin(
                    latin_generate_rect(w, h, rs.raw()), &::sfree);
                for (int i = 0; i < state.n; ++i)
                    state.nums[i] = static_cast<int>(latin.get()[i]);
            }

            for (int i = 0; i < state.n; ++i)
                scratch[static_cast<std::size_t>(i)] = i;
            rs.shuffle(std::span<int>(scratch));

            bool restart = false;
            for (int j = 0; j < state.n; ++j) {
                int i = scratch[static_cast<std::size_t>(j)];
                if ((state.flags[i] & F_CIRCLE) || (state.flags[i] & F_BLACK))
                    continue;

                ss.add(i % w, i / w, OpKind::Black, "Generator: adding random black cell");
                solver_ops_do(state, ss);

                solve_allblackbutone(state, ss);
                solver_ops_do(state, ss);

                solve_removesplits(state, ss);
                solver_ops_do(state, ss);

                if (state.impossible) {
                    restart = true;
                    break;
                }
            }
            if (restart) continue;

            std::fill(rownums.begin(), rownums.end(), 0);
            std::fill(colnums.begin(), colnums.end(), 0);
            for (int i = 0; i < state.n; ++i) {
                if (state.flags[i] & F_BLACK) continue;
                int j = state.nums[i];
                int x = i % w, y = i / w;
                rownums[static_cast<std::size_t>(y * o + j - 1)] += 1;
                colnums[static_cast<std::size_t>(x * o + j - 1)] += 1;
            }

            bool good = false;
            for (int ntries = 0; ntries <= kMaxTries; ++ntries) {
                for (int i = 0; i < state.n; ++i) {
                    if (!(state.flags[i] & F_BLACK)) continue;
                    state.nums[i] = best_black_col(state, rs, scratch, i, rownums, colnums);
                }

                if (params.diff == DIFF_ANY || new_game_is_good(params, state, tosolve)) {
                    good = true;
                    break;
                }
            }
            if (good) break;
        }

        return generate_desc(state, false);
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        return unpick_desc(static_cast<const Params &>(gp), desc, nullptr);
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        std::unique_ptr<State> state;
        const char *err = unpick_desc(static_cast<const Params &>(gp), desc, &state);
        assert(!err && state && "new_game failed to unpick");
        (void)err;
        return state;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &curr_gs,
                                     const char *, const char **error) const override {
        const auto &orig = static_cast<const State &>(orig_gs);
        const auto &curr = static_cast<const State &>(curr_gs);

        State solved = curr;
        if (solve_specific(solved, DIFF_ANY, false) > 0)
            return game_state_diff(curr, solved, true);

        solved = orig;
        if (solve_specific(solved, DIFF_ANY, false) > 0)
            return game_state_diff(curr, solved, true);

        *error = "Unable to solve puzzle.";
        return std::nullopt;
    }

    std::string text_format(const GameState &gs) const override {
        return format_state_text(static_cast<const State &>(gs));
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cshow = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        ui->show_black_nums = false;
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        auto &ui = static_cast<UI &>(gui);
        return {
            ConfigField::boolean("Show numbers on black squares",
                                 ui.show_black_nums, "show-black-nums"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        static_cast<UI &>(gui).show_black_nums = cfg[0].bval;
    }

    void changed_state(GameUI &gui, const GameState &old_gs,
                       const GameState &new_gs) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed)
            static_cast<UI &>(gui).cshow = false;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs,
                                  int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &st = static_cast<const State &>(gs);
        if (IS_CURSOR_SELECT(button) && ui.cshow) {
            unsigned int f = st.flags[ui.cy * st.w + ui.cx];
            if (f & F_BLACK) return "Restore";
            if (f & F_CIRCLE) return "Remove";
            return button == CURSOR_SELECT ? "Black" : "Circle";
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int mx, int my, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        int x = ds.from_coord(mx);
        int y = ds.from_coord(my);
        enum class Action { None, ToggleBlack, ToggleCircle, UiUpdate } action = Action::None;

        if (IS_CURSOR_MOVE(button)) {
            return move_result_from_c(
                move_cursor(button, &ui.cx, &ui.cy, state.w, state.h, true, &ui.cshow));
        } else if (IS_CURSOR_SELECT(button)) {
            x = ui.cx;
            y = ui.cy;
            if (!ui.cshow) {
                action = Action::UiUpdate;
                ui.cshow = true;
            }
            if (button == CURSOR_SELECT)
                action = Action::ToggleBlack;
            else if (button == CURSOR_SELECT2)
                action = Action::ToggleCircle;
        } else if (IS_MOUSE_DOWN(button)) {
            if (ui.cshow) {
                ui.cshow = false;
                action = Action::UiUpdate;
            }
            if (!state.in_grid(x, y)) {
                ui.show_black_nums = !ui.show_black_nums;
                action = Action::UiUpdate;
            } else if (button == LEFT_BUTTON) {
                action = Action::ToggleBlack;
            } else if (button == RIGHT_BUTTON) {
                action = Action::ToggleCircle;
            }
        }

        if (action == Action::UiUpdate)
            return MoveResult::ui_update();

        if (action == Action::ToggleBlack || action == Action::ToggleCircle) {
            int i = y * state.w + x;
            char c = 0;
            if (state.flags[i] & (F_BLACK | F_CIRCLE)) {
#ifdef STYLUS_BASED
                if (state.flags[i] & ((action == Action::ToggleBlack) ? F_BLACK : F_CIRCLE))
                    c = (action == Action::ToggleBlack) ? 'C' : 'B';
                else
#endif
                    c = 'E';
            } else {
                c = (action == Action::ToggleBlack) ? 'B' : 'C';
            }
            return MoveResult::move(std::string(1, c) + std::to_string(x) + "," + std::to_string(y));
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move_sv) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ret = std::make_unique<State>(state);
        std::string mstr(move_sv);
        const char *move = mstr.c_str();

        while (*move) {
            char c = *move;
            if (c == 'B' || c == 'C' || c == 'E') {
                ++move;
                int x = 0, y = 0, n = 0;
                if (std::sscanf(move, "%d,%d%n", &x, &y, &n) != 2 || !state.in_grid(x, y))
                    return nullptr;

                int i = y * ret->w + x;
                ret->flags[i] &= ~(F_CIRCLE | F_BLACK);
                if (c == 'B') ret->flags[i] |= F_BLACK;
                else if (c == 'C') ret->flags[i] |= F_CIRCLE;
                move += n;
            } else if (c == 'S') {
                ++move;
                ret->used_solve = true;
            } else {
                return nullptr;
            }

            if (*move == ';')
                ++move;
            else if (*move)
                return nullptr;
        }

        if (check_complete(*ret, CC_MARK_ERRORS))
            ret->completed = true;
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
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
        fill_highlight(fe, ret, COL_BACKGROUND, -1, COL_LOWLIGHT);
        ret[COL_BLACK]    = {0.0f, 0.0f, 0.0f};
        ret[COL_BLACKNUM] = {0.4f, 0.4f, 0.4f};
        ret[COL_WHITE]    = {1.0f, 1.0f, 1.0f};
        ret[COL_GRID]     = ret[COL_LOWLIGHT];
        ret[COL_UNUSED1]  = {0.0f, 0.0f, 0.0f};
        ret[COL_CURSOR]   = {0.2f, 0.8f, 0.0f};
        ret[COL_ERROR]    = {1.0f, 0.0f, 0.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = st.w;
        ds->h = st.h;
        ds->n = st.n;
        ds->flags.resize(st.w, st.h, 0u);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &gs,
                int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(gs);
        const auto &ui = *static_cast<const UI *>(gui);

        int flash = static_cast<int>(flashtime * 5.0f / kFlashTime) % 2;

        if (!ds.started) {
            int wsz = ds.tilesize * state.w + 2 * ds.border();
            int hsz = ds.tilesize * state.h + 2 * ds.border();
            dr.rect_outline(ds.coord(0) - 1, ds.coord(0) - 1,
                            ds.tilesize * state.w + 2, ds.tilesize * state.h + 2,
                            COL_GRID);
            dr.update(0, 0, wsz, hsz);
        }

        for (int x = 0; x < state.w; ++x) {
            for (int y = 0; y < state.h; ++y) {
                int i = y * state.w + x;
                unsigned int f = 0;

                if (flash) f |= DS_FLASH;
                if (state.impossible) f |= DS_IMPOSSIBLE;
                if (ui.cshow && x == ui.cx && y == ui.cy) f |= DS_CURSOR;
                if (state.flags[i] & F_BLACK) {
                    f |= DS_BLACK;
                    if (ui.show_black_nums) f |= DS_BLACK_NUM;
                }
                if (state.flags[i] & F_CIRCLE) f |= DS_CIRCLE;
                if (state.flags[i] & F_ERROR) f |= DS_ERROR;

                if (!ds.started || ds.flags[i] != f) {
                    tile_redraw(dr, ds, ds.coord(x), ds.coord(y), state.nums[i], f);
                    ds.flags[i] = f;
                }
            }
        }
        ds.started = true;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed && !newst.used_solve)
            return kFlashTime;
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cshow) {
            *x = ds.coord(ui.cx);
            *y = ds.coord(ui.cy);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *gui,
                    float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 800, gui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int ink = print_mono_colour(dr.raw(), 0);
        int paper = print_mono_colour(dr.raw(), 1);

        DrawState ds;
        ds.tilesize = tilesize;
        print_line_width(dr.raw(), 2 * ds.tilesize / 40);

        for (int x = 0; x < state.w; ++x) {
            for (int y = 0; y < state.h; ++y) {
                int ox = ds.coord(x), oy = ds.coord(y);
                int i = y * state.w + x;

                if (state.flags[i] & F_BLACK) {
                    dr.rect(ox, oy, ds.tilesize, ds.tilesize, ink);
                } else {
                    dr.rect_outline(ox, oy, ds.tilesize, ds.tilesize, ink);
                    if (state.flags[i] & F_CIRCLE)
                        dr.circle(ox + ds.tilesize / 2, oy + ds.tilesize / 2,
                                  ds.crad(), paper, ink);

                    std::string buf = std::to_string(state.nums[i]);
                    dr.text(ox + ds.tilesize / 2, oy + ds.tilesize / 2, FONT_VARIABLE,
                            ds.textsz() / static_cast<int>(buf.size()),
                            ALIGN_VCENTRE | ALIGN_HCENTRE, ink, buf);
                }
            }
        }
    }
};

} // namespace puzzles::singles_game

PUZZLES_REGISTER_GAME(singles, puzzles::singles_game::SinglesGame)

#ifdef STANDALONE_SOLVER

static void start_soak(puzzles::singles_game::SinglesGame &game,
                       puzzles::singles_game::Params &p,
                       puzzles::Random rs) {
    using namespace puzzles::singles_game;
    std::time_t tt_start = std::time(nullptr);
    std::time_t tt_now = tt_start;
    int n = 0, nblack = 0, nsneaky = 0;
    std::array<int, DIFF_MAX> ndiff{};

    std::printf("Soak-testing a %dx%d grid.\n", p.w, p.h);
    p.diff = DIFF_ANY;

    while (true) {
        ++n;
        std::optional<std::string> aux;
        std::string desc = game.new_desc(p, rs, aux, false);
        auto gs = game.new_game(nullptr, p, desc);
        auto &s = *static_cast<State *>(gs.get());
        nsneaky += solve_sneaky(s, nullptr);

        for (int diff = 0; diff < DIFF_MAX; ++diff) {
            s.flags.fill(0u);
            s.completed = false;
            s.impossible = false;
            int sret = solve_specific(s, diff, false);
            if (sret > 0) {
                ++ndiff[diff];
                break;
            } else if (sret < 0) {
                std::fprintf(stderr, "Impossible! %s\n", desc.c_str());
            }
        }
        for (int i = 0; i < s.n; ++i)
            if (s.flags[i] & F_BLACK) ++nblack;

        std::time_t tt_last = std::time(nullptr);
        if (tt_last > tt_now) {
            tt_now = tt_last;
            std::printf("%d total, %3.1f/s, bl/sn %3.1f%%/%3.1f%%: ",
                        n, static_cast<double>(n) / static_cast<double>(tt_now - tt_start),
                        static_cast<double>(nblack) * 100.0 / static_cast<double>(n * p.w * p.h),
                        static_cast<double>(nsneaky) * 100.0 / static_cast<double>(n * p.w * p.h));
            for (int diff = 0; diff < DIFF_MAX; ++diff) {
                if (diff > 0) std::printf(", ");
                std::printf("%d (%3.1f%%) %s",
                            ndiff[diff],
                            static_cast<double>(ndiff[diff]) * 100.0 / static_cast<double>(n),
                            kDiffNames[diff]);
            }
            std::printf("\n");
        }
    }
}

int main(int argc, char **argv) {
    using namespace puzzles::singles_game;
    SinglesGame game;
    const char *progname = argv[0];
    char *id = nullptr;
    bool soak = false;
    std::time_t seed = std::time(nullptr);

    std::setvbuf(stdout, nullptr, _IONBF, 0);

    while (--argc > 0) {
        char *arg = *++argv;
        if (std::strcmp(arg, "-v") == 0) {
            verbose = true;
        } else if (std::strcmp(arg, "--soak") == 0) {
            soak = true;
        } else if (std::strcmp(arg, "--seed") == 0) {
            if (argc == 0) {
                std::fprintf(stderr, "%s: --seed needs an argument", progname);
                return 1;
            }
            seed = static_cast<std::time_t>(std::atoi(*++argv));
            --argc;
        } else if (*arg == '-') {
            std::fprintf(stderr, "%s: unrecognised option `%s'\n", progname, arg);
            return 1;
        } else {
            id = arg;
        }
    }

    std::unique_ptr<random_state, decltype(&random_free)> rs(
        random_new(reinterpret_cast<const char *>(&seed), sizeof(std::time_t)),
        &random_free);

    if (!id) {
        std::fprintf(stderr, "usage: %s [-v] [--soak] <params> | <game_id>\n", progname);
        return 1;
    }

    char *desc_c = std::strchr(id, ':');
    if (desc_c) *desc_c++ = '\0';

    auto gp = game.default_params();
    auto &p = *static_cast<Params *>(gp.get());
    game.decode_params(p, id);
    if (const char *err = game.validate_params(p, true)) {
        std::fprintf(stderr, "%s: %s", progname, err);
        return 1;
    }

    if (soak) {
        if (desc_c) {
            std::fprintf(stderr, "%s: --soak only needs params, not game desc.\n", progname);
            return 1;
        }
        start_soak(game, p, puzzles::Random(rs.get()));
    } else {
        std::optional<std::string> aux;
        std::string desc = desc_c ? std::string(desc_c)
                                  : game.new_desc(p, puzzles::Random(rs.get()), aux, false);
        if (const char *err = game.validate_desc(p, desc)) {
            std::fprintf(stderr, "%s: %s\n", progname, err);
            return 1;
        }
        auto gs = game.new_game(nullptr, p, desc);
        auto &s = *static_cast<State *>(gs.get());

        if (verbose)
            std::fputs(game.text_format(s).c_str(), stdout);

        int soln = solve_specific(s, DIFF_ANY, false);
        std::fputs(game.text_format(s).c_str(), stdout);
        std::printf("Game was %s.\n\n",
                    soln < 0 ? "impossible" : soln > 0 ? "solved" : "not solved");
    }

    return 0;
}

#endif
