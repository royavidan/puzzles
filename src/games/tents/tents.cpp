/*
 * tents.cpp: Puzzle involving placing tents next to trees subject to
 * some confusing conditions.
 */

#include "puzzles/dsf.hpp"
#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"
#include "matching.h"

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

namespace puzzles::tents_game {

#if defined STANDALONE_SOLVER
#define SOLVER_DIAGNOSTICS
static bool verbose = false;
#elif defined SOLVER_DIAGNOSTICS
#define verbose true
#endif

enum Difficulty {
    DIFF_EASY,
    DIFF_TRICKY,
    DIFFCOUNT
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {"Easy", "Tricky"};
constexpr std::array<char, DIFFCOUNT> kDiffChars = {'e', 't'};
constexpr const char *kDiffConfig = ":Easy:Tricky";

constexpr int kPreferredTileSize = 32;
constexpr float kFlashTime = 0.30f;

enum Colour {
    COL_BACKGROUND,
    COL_GRID,
    COL_GRASS,
    COL_TREETRUNK,
    COL_TREELEAF,
    COL_TENT,
    COL_ERROR,
    COL_ERRTEXT,
    COL_ERRTRUNK,
    NCOLOURS
};

enum Cell : char {
    BLANK = 0,
    TREE,
    TENT,
    NONTENT,
    MAGIC
};

enum Dir : char {
    N = 0,
    U,
    L,
    R,
    D,
    MAXDIR
};

enum ErrorBit {
    ERR_ADJ_TOPLEFT = 4,
    ERR_ADJ_TOP,
    ERR_ADJ_TOPRIGHT,
    ERR_ADJ_LEFT,
    ERR_ADJ_RIGHT,
    ERR_ADJ_BOTLEFT,
    ERR_ADJ_BOT,
    ERR_ADJ_BOTRIGHT,
    ERR_OVERCOMMITTED
};

constexpr int dir_dx(int d) noexcept { return (d == R) - (d == L); }
constexpr int dir_dy(int d) noexcept { return (d == D) - (d == U); }
constexpr char flip_dir(int d) noexcept { return static_cast<char>(U + D - d); }

struct Params : Cloneable<Params, GameParams> {
    int w = 8;
    int h = 8;
    int diff = DIFF_EASY;

    Params() = default;
    Params(int w_, int h_, int diff_) : w(w_), h(h_), diff(diff_) {}
};

struct State : Cloneable<State, GameState> {
    Params p;
    Grid2D<char> grid;
    std::shared_ptr<const std::vector<int>> numbers;
    bool completed = false;
    bool used_solve = false;
};

struct UI : GameUI {
    int dsx = -1, dsy = -1;
    int dex = -1, dey = -1;
    int drag_button = -1;
    bool drag_ok = false;

    int cx = 0, cy = 0;
    bool cdisp = false;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    bool started = false;
    Params p;
    Grid2D<int> drawn;
    std::vector<int> numbersdrawn;
    int cx = -1, cy = -1;

    int tlborder() const noexcept { return tilesize / 2; }
    int brborder() const noexcept { return tilesize * 3 / 2; }
    int coord(int c) const noexcept { return c * tilesize + tlborder(); }
    int from_coord(int c) const noexcept { return (c - tlborder() + tilesize) / tilesize - 1; }
};

struct SolverScratch {
    Grid2D<char> links;
    std::vector<int> locs;
    std::vector<char> place;
    std::vector<char> mrows;
    std::vector<char> trows;

    SolverScratch(int w, int h)
        : links(w, h, N),
          locs(static_cast<std::size_t>(std::max(w, h))),
          place(static_cast<std::size_t>(std::max(w, h))),
          mrows(static_cast<std::size_t>(3 * std::max(w, h))),
          trows(static_cast<std::size_t>(3 * std::max(w, h))) {}
};

namespace {

constexpr std::array<std::array<int, 3>, 6> kPresets = {{
    {8, 8, DIFF_EASY},
    {8, 8, DIFF_TRICKY},
    {10, 10, DIFF_EASY},
    {10, 10, DIFF_TRICKY},
    {15, 15, DIFF_EASY},
    {15, 15, DIFF_TRICKY},
}};

/*
 * Solver. Returns 0 for impossibility, 1 for success, 2 for
 * ambiguity or failure to converge.
 */
int tents_solve(int w, int h, const Grid2D<char> &grid, const std::vector<int> &numbers,
                Grid2D<char> &soln, SolverScratch &sc, int diff) {
    sc.links.fill(N);
    soln = grid;

    while (true) {
        bool done_something = false;

        /*
         * Any tent which has only one unattached tree adjacent to
         * it can be tied to that tree.
         */
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (soln(x, y) == TENT && !sc.links(x, y)) {
                    int linkd = 0;
                    int d = 1;
                    for (; d < MAXDIR; ++d) {
                        int x2 = x + dir_dx(d), y2 = y + dir_dy(d);
                        if (soln.in_bounds(x2, y2) &&
                            soln(x2, y2) == TREE && !sc.links(x2, y2)) {
                            if (linkd) break;
                            linkd = d;
                        }
                    }
                    if (d == MAXDIR && linkd == 0) {
#ifdef SOLVER_DIAGNOSTICS
                        if (verbose)
                            std::printf("tent at %d,%d cannot link to anything\n", x, y);
#endif
                        return 0;
                    } else if (d == MAXDIR) {
                        int x2 = x + dir_dx(linkd), y2 = y + dir_dy(linkd);
#ifdef SOLVER_DIAGNOSTICS
                        if (verbose)
                            std::printf("tent at %d,%d can only link to tree at %d,%d\n",
                                        x, y, x2, y2);
#endif
                        sc.links(x, y) = static_cast<char>(linkd);
                        sc.links(x2, y2) = flip_dir(linkd);
                        done_something = true;
                    }
                }
            }
        }

        if (done_something) continue;
        if (diff < 0) break;

        /*
         * Mark a blank square as NONTENT if it is not orthogonally
         * adjacent to any unmatched tree.
         */
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (soln(x, y) == BLANK) {
                    bool can_be_tent = false;
                    for (int d = 1; d < MAXDIR; ++d) {
                        int x2 = x + dir_dx(d), y2 = y + dir_dy(d);
                        if (soln.in_bounds(x2, y2) &&
                            soln(x2, y2) == TREE && !sc.links(x2, y2))
                            can_be_tent = true;
                    }
                    if (!can_be_tent) {
#ifdef SOLVER_DIAGNOSTICS
                        if (verbose)
                            std::printf("%d,%d cannot be a tent (no adjacent unmatched tree)\n",
                                        x, y);
#endif
                        soln(x, y) = NONTENT;
                        done_something = true;
                    }
                }
            }
        }

        if (done_something) continue;

        /*
         * Mark a blank square as NONTENT if it is (perhaps diagonally)
         * adjacent to any other tent.
         */
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (soln(x, y) == BLANK) {
                    bool imposs = false;
                    for (int dy = -1; dy <= +1; ++dy) {
                        for (int dx = -1; dx <= +1; ++dx) {
                            if (dy || dx) {
                                int x2 = x + dx, y2 = y + dy;
                                if (soln.in_bounds(x2, y2) && soln(x2, y2) == TENT)
                                    imposs = true;
                            }
                        }
                    }
                    if (imposs) {
#ifdef SOLVER_DIAGNOSTICS
                        if (verbose)
                            std::printf("%d,%d cannot be a tent (adjacent tent)\n", x, y);
#endif
                        soln(x, y) = NONTENT;
                        done_something = true;
                    }
                }
            }
        }

        if (done_something) continue;

        /*
         * Any tree which has exactly one {unattached tent, BLANK}
         * adjacent to it must have its tent in that square.
         */
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (soln(x, y) == TREE && !sc.links(x, y)) {
                    int linkd = 0, linkd2 = 0, nd = 0;
                    for (int d = 1; d < MAXDIR; ++d) {
                        int x2 = x + dir_dx(d), y2 = y + dir_dy(d);
                        if (!soln.in_bounds(x2, y2)) continue;
                        if (soln(x2, y2) == BLANK ||
                            (soln(x2, y2) == TENT && !sc.links(x2, y2))) {
                            if (linkd) linkd2 = d;
                            else linkd = d;
                            ++nd;
                        }
                    }
                    if (nd == 0) {
#ifdef SOLVER_DIAGNOSTICS
                        if (verbose)
                            std::printf("tree at %d,%d cannot link to anything\n", x, y);
#endif
                        return 0;
                    } else if (nd == 1) {
                        int x2 = x + dir_dx(linkd), y2 = y + dir_dy(linkd);
#ifdef SOLVER_DIAGNOSTICS
                        if (verbose)
                            std::printf("tree at %d,%d can only link to tent at %d,%d\n",
                                        x, y, x2, y2);
#endif
                        soln(x2, y2) = TENT;
                        sc.links(x, y) = static_cast<char>(linkd);
                        sc.links(x2, y2) = flip_dir(linkd);
                        done_something = true;
                    } else if (nd == 2 && (!dir_dx(linkd) != !dir_dx(linkd2)) &&
                               diff >= DIFF_TRICKY) {
                        int x2 = x + dir_dx(linkd) + dir_dx(linkd2);
                        int y2 = y + dir_dy(linkd) + dir_dy(linkd2);
                        assert(soln.in_bounds(x2, y2));
                        if (soln(x2, y2) == BLANK) {
#ifdef SOLVER_DIAGNOSTICS
                            if (verbose)
                                std::printf("possible tent locations for tree at %d,%d rule out tent at %d,%d\n",
                                            x, y, x2, y2);
#endif
                            soln(x2, y2) = NONTENT;
                            done_something = true;
                        }
                    }
                }
            }
        }

        if (done_something) continue;

        /*
         * Row/column clue deductions via enumeration of valid tent placements.
         */
        for (int i = 0; i < w + h; ++i) {
            int start, step, len, start1, start2;

            if (i < w) {
                start = i;
                step = w;
                len = h;
                start1 = (i > 0) ? start - 1 : -1;
                start2 = (i + 1 < w) ? start + 1 : -1;
            } else {
                start = (i - w) * w;
                step = 1;
                len = w;
                start1 = (i > w) ? start - w : -1;
                start2 = (i + 1 < w + h) ? start + w : -1;
            }

            if (diff < DIFF_TRICKY)
                start1 = start2 = -1;

            int k = numbers[static_cast<std::size_t>(i)];
            int n = 0;
            for (int j = 0; j < len; ++j) {
                if (soln[start + j * step] == TENT)
                    --k;
                else if (soln[start + j * step] == BLANK)
                    sc.locs[static_cast<std::size_t>(n++)] = j;
            }

            if (n == 0) continue;

            for (int j = 0; j < n; ++j)
                sc.place[static_cast<std::size_t>(j)] = (j < k ? TENT : NONTENT);

            char *mrow = sc.mrows.data();
            char *trow = sc.trows.data();
            char *trow1 = trow + len;
            char *trow2 = trow + 2 * len;
            std::memset(mrow, MAGIC, static_cast<std::size_t>(3 * len));

            while (true) {
                bool valid = true;
                for (int j = 0; j + 1 < n; ++j) {
                    if (sc.place[j] == TENT && sc.place[j + 1] == TENT &&
                        sc.locs[j + 1] == sc.locs[j] + 1) {
                        valid = false;
                        break;
                    }
                }

                if (valid) {
                    std::memset(trow, MAGIC, static_cast<std::size_t>(len));
                    std::memset(trow + len, BLANK, static_cast<std::size_t>(2 * len));
                    for (int j = 0; j < n; ++j) {
                        trow[sc.locs[j]] = sc.place[j];
                        if (sc.place[j] == TENT) {
                            for (int jj = sc.locs[j] - 1; jj <= sc.locs[j] + 1; ++jj)
                                if (jj >= 0 && jj < len)
                                    trow1[jj] = trow2[jj] = NONTENT;
                        }
                    }

                    for (int j = 0; j < 3 * len; ++j) {
                        if (trow[j] == MAGIC) continue;
                        if (mrow[j] == MAGIC || mrow[j] == trow[j])
                            mrow[j] = trow[j];
                        else
                            mrow[j] = BLANK;
                    }
                }

                int p = 0;
                int j = n - 1;
                for (; j > 0; --j) {
                    if (sc.place[j] == TENT) ++p;
                    if (sc.place[j] == NONTENT && sc.place[j - 1] == TENT) {
                        sc.place[j - 1] = NONTENT;
                        sc.place[j] = TENT;
                        while (p--) sc.place[++j] = TENT;
                        while (++j < n) sc.place[j] = NONTENT;
                        break;
                    }
                }
                if (j <= 0) break;
            }

            if (mrow[sc.locs[0]] == MAGIC)
                return 0;

            for (int j = 0; j < len; ++j) {
                for (int whichrow = 0; whichrow < 3; ++whichrow) {
                    char *mthis = mrow + whichrow * len;
                    int tstart = (whichrow == 0 ? start : whichrow == 1 ? start1 : start2);
                    if (tstart >= 0 && mthis[j] != MAGIC && mthis[j] != BLANK &&
                        soln[tstart + j * step] == BLANK) {
                        int pos = tstart + j * step;
#ifdef SOLVER_DIAGNOSTICS
                        if (verbose)
                            std::printf("%s %d forces %s at %d,%d\n",
                                        step == 1 ? "row" : "column",
                                        step == 1 ? start / w : start,
                                        mthis[j] == TENT ? "tent" : "non-tent",
                                        pos % w, pos / w);
#endif
                        soln[pos] = mthis[j];
                        done_something = true;
                    }
                }
            }
        }

        if (!done_something) break;
    }

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (soln(x, y) == BLANK) return 2;
            if (soln(x, y) != NONTENT && sc.links(x, y) == 0) return 2;
        }
    }

    return 1;
}

int drag_xform(const UI &ui, int x, int y, int v) noexcept {
    int xmin = std::min(ui.dsx, ui.dex);
    int xmax = std::max(ui.dsx, ui.dex);
    int ymin = std::min(ui.dsy, ui.dey);
    int ymax = std::max(ui.dsy, ui.dey);

    if (ui.drag_button == LEFT_BUTTON) {
        xmin = xmax = ui.dsx;
        ymin = ymax = ui.dsy;
    }

    if (x < xmin || x > xmax || y < ymin || y > ymax)
        return v;
    if (v == TREE)
        return v;

    if (xmin == xmax && ymin == ymax) {
        if (ui.drag_button == (LEFT_BUTTON | MOD_STYLUS))
            v = (v == BLANK ? TENT : (v == TENT ? NONTENT : BLANK));
        else if (ui.drag_button & MOD_STYLUS)
            v = (v == BLANK ? NONTENT : (v == NONTENT ? TENT : BLANK));
        else if (ui.drag_button == LEFT_BUTTON)
            v = (v == BLANK ? TENT : BLANK);
        else
            v = (v == BLANK ? NONTENT : BLANK);
    } else {
        if (ui.drag_button == RIGHT_BUTTON || (ui.drag_button & MOD_STYLUS))
            v = (v == BLANK ? NONTENT : v);
    }

    return v;
}

MoveResult from_cursor_result(const char *r) {
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    return MoveResult::none();
}

std::vector<int> find_errors(const State &st, const Grid2D<char> &grid) {
    int w = st.p.w, h = st.p.h;
    int wh = w * h;
    std::vector<int> ret(static_cast<std::size_t>(wh + w + h), 0);
    std::vector<int> tmp(static_cast<std::size_t>(wh), 0);
    const auto &nums = *st.numbers;

    /* Spot tent-adjacency violations. */
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (y + 1 < h && x + 1 < w &&
                ((grid(x, y) == TENT && grid(x + 1, y + 1) == TENT) ||
                 (grid(x, y + 1) == TENT && grid(x + 1, y) == TENT))) {
                ret[y * w + x] |= 1 << ERR_ADJ_BOTRIGHT;
                ret[(y + 1) * w + x] |= 1 << ERR_ADJ_TOPRIGHT;
                ret[y * w + (x + 1)] |= 1 << ERR_ADJ_BOTLEFT;
                ret[(y + 1) * w + (x + 1)] |= 1 << ERR_ADJ_TOPLEFT;
            }
            if (y + 1 < h && grid(x, y) == TENT && grid(x, y + 1) == TENT) {
                ret[y * w + x] |= 1 << ERR_ADJ_BOT;
                ret[(y + 1) * w + x] |= 1 << ERR_ADJ_TOP;
            }
            if (x + 1 < w && grid(x, y) == TENT && grid(x + 1, y) == TENT) {
                ret[y * w + x] |= 1 << ERR_ADJ_RIGHT;
                ret[y * w + (x + 1)] |= 1 << ERR_ADJ_LEFT;
            }
        }
    }

    /* Spot numeric clue violations. */
    for (int x = 0; x < w; ++x) {
        int tents = 0, maybetents = 0;
        for (int y = 0; y < h; ++y) {
            if (grid(x, y) == TENT) ++tents;
            else if (grid(x, y) == BLANK) ++maybetents;
        }
        ret[wh + x] = (tents > nums[x] || tents + maybetents < nums[x]) ? 1 : 0;
    }
    for (int y = 0; y < h; ++y) {
        int tents = 0, maybetents = 0;
        for (int x = 0; x < w; ++x) {
            if (grid(x, y) == TENT) ++tents;
            else if (grid(x, y) == BLANK) ++maybetents;
        }
        ret[wh + w + y] = (tents > nums[w + y] || tents + maybetents < nums[w + y]) ? 1 : 0;
    }

    /* Identify groups of tents with too few trees between them. */
    DisjointSet dsf(wh);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w - 1; ++x) {
            if ((grid(x, y) == TREE && grid(x + 1, y) == TENT) ||
                (grid(x, y) == TENT && grid(x + 1, y) == TREE))
                dsf.merge(y * w + x, y * w + x + 1);
        }
    }
    for (int y = 0; y < h - 1; ++y) {
        for (int x = 0; x < w; ++x) {
            if ((grid(x, y) == TREE && grid(x, y + 1) == TENT) ||
                (grid(x, y) == TENT && grid(x, y + 1) == TREE))
                dsf.merge(y * w + x, (y + 1) * w + x);
        }
    }
    for (int i = 0; i < wh; ++i) {
        int root = dsf.canonify(i);
        if (grid[i] == TREE) ++tmp[root];
        else if (grid[i] == TENT) --tmp[root];
    }
    for (int i = 0; i < wh; ++i) {
        int root = dsf.canonify(i);
        if (grid[i] == TENT && tmp[root] < 0)
            ret[i] |= 1 << ERR_OVERCOMMITTED;
    }

    /* Identify groups of trees with too few tents (or blanks) between them. */
    auto is_maybe_tent = [](char c) { return c == TENT || c == BLANK; };
    dsf.reinit();
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w - 1; ++x) {
            if ((grid(x, y) == TREE && is_maybe_tent(grid(x + 1, y))) ||
                (is_maybe_tent(grid(x, y)) && grid(x + 1, y) == TREE))
                dsf.merge(y * w + x, y * w + x + 1);
        }
    }
    for (int y = 0; y < h - 1; ++y) {
        for (int x = 0; x < w; ++x) {
            if ((grid(x, y) == TREE && is_maybe_tent(grid(x, y + 1))) ||
                (is_maybe_tent(grid(x, y)) && grid(x, y + 1) == TREE))
                dsf.merge(y * w + x, (y + 1) * w + x);
        }
    }
    std::fill(tmp.begin(), tmp.end(), 0);
    for (int i = 0; i < wh; ++i) {
        int root = dsf.canonify(i);
        if (grid[i] == TREE) ++tmp[root];
        else if (is_maybe_tent(grid[i])) --tmp[root];
    }
    for (int i = 0; i < wh; ++i) {
        int root = dsf.canonify(i);
        if (grid[i] == TREE && tmp[root] > 0)
            ret[i] |= 1 << ERR_OVERCOMMITTED;
    }

    return ret;
}

void draw_err_adj(Drawing dr, const DrawState &ds, int x, int y) {
    int ts = ds.tilesize;
    std::array<int, 8> coords = {
        x - ts * 2 / 5, y,
        x, y - ts * 2 / 5,
        x + ts * 2 / 5, y,
        x, y + ts * 2 / 5
    };
    dr.polygon(coords, COL_ERROR, COL_GRID);

    int xext = ts / 16;
    int yext = ts * 2 / 5 - (xext * 2 + 2);
    dr.rect(x - xext, y - yext, xext * 2 + 1, yext * 2 + 1 - (xext * 3), COL_ERRTEXT);
    dr.rect(x - xext, y + yext - xext * 2 + 1, xext * 2 + 1, xext * 2, COL_ERRTEXT);
}

void draw_tile(Drawing dr, const DrawState &ds,
               int x, int y, int v, bool cur, bool printing) {
    int ts = ds.tilesize;
    int tx = ds.coord(x), ty = ds.coord(y);
    int cx = tx + ts / 2, cy = ty + ts / 2;

    int err = v & ~15;
    v &= 15;

    {
        auto clip = dr.scoped_clip(tx, ty, ts, ts);

        if (!printing) {
            dr.rect(tx, ty, ts, ts, COL_GRID);
            dr.rect(tx + 1, ty + 1, ts - 1, ts - 1,
                    (v == BLANK ? COL_BACKGROUND : COL_GRASS));
        }

        if (v == TREE) {
            int trunk_col = (err & (1 << ERR_OVERCOMMITTED)) ? COL_ERRTRUNK : COL_TREETRUNK;
            if (printing)
                dr.rect_outline(cx - ts / 15, ty + ts * 3 / 10,
                                2 * (ts / 15) + 1, ts * 9 / 10 - ts * 3 / 10, trunk_col);
            else
                dr.rect(cx - ts / 15, ty + ts * 3 / 10,
                        2 * (ts / 15) + 1, ts * 9 / 10 - ts * 3 / 10, trunk_col);

            for (int i = 0; i < (printing ? 2 : 1); ++i) {
                int col = (i == 1 ? COL_BACKGROUND :
                           ((err & (1 << ERR_OVERCOMMITTED)) ? COL_ERROR : COL_TREELEAF));
                int sub = i * (ts / 32);
                dr.circle(cx, ty + ts * 4 / 10, ts / 4 - sub, col, col);
                dr.circle(cx + ts / 5, ty + ts / 4, ts / 8 - sub, col, col);
                dr.circle(cx - ts / 5, ty + ts / 4, ts / 8 - sub, col, col);
                dr.circle(cx + ts / 4, ty + ts * 6 / 13, ts / 8 - sub, col, col);
                dr.circle(cx - ts / 4, ty + ts * 6 / 13, ts / 8 - sub, col, col);
            }
        } else if (v == TENT) {
            std::array<int, 6> coords = {
                cx - ts / 3, cy + ts / 3,
                cx + ts / 3, cy + ts / 3,
                cx, cy - ts / 3
            };
            int col = (err & (1 << ERR_OVERCOMMITTED)) ? COL_ERROR : COL_TENT;
            dr.polygon(coords, (printing ? -1 : col), col);
        }

        if (err & (1 << ERR_ADJ_TOPLEFT))  draw_err_adj(dr, ds, tx, ty);
        if (err & (1 << ERR_ADJ_TOP))      draw_err_adj(dr, ds, tx + ts / 2, ty);
        if (err & (1 << ERR_ADJ_TOPRIGHT)) draw_err_adj(dr, ds, tx + ts, ty);
        if (err & (1 << ERR_ADJ_LEFT))     draw_err_adj(dr, ds, tx, ty + ts / 2);
        if (err & (1 << ERR_ADJ_RIGHT))    draw_err_adj(dr, ds, tx + ts, ty + ts / 2);
        if (err & (1 << ERR_ADJ_BOTLEFT))  draw_err_adj(dr, ds, tx, ty + ts);
        if (err & (1 << ERR_ADJ_BOT))      draw_err_adj(dr, ds, tx + ts / 2, ty + ts);
        if (err & (1 << ERR_ADJ_BOTRIGHT)) draw_err_adj(dr, ds, tx + ts, ty + ts);

        if (cur) {
            int coff = ts / 8;
            dr.rect_outline(tx + coff, ty + coff,
                            ts - coff * 2 + 1, ts - coff * 2 + 1, COL_GRID);
        }
    }

    dr.update(tx + 1, ty + 1, ts - 1, ts - 1);
}

void int_redraw(Drawing dr, DrawState &ds, const State &st,
                const UI *ui, float flashtime, bool printing) {
    int w = st.p.w, h = st.p.h;
    int ts = ds.tilesize;
    int cx = -1, cy = -1;
    bool cmoved = false;

    if (ui) {
        if (ui->cdisp) { cx = ui->cx; cy = ui->cy; }
        if (cx != ds.cx || cy != ds.cy) cmoved = true;
    }

    if (printing || !ds.started) {
        if (printing)
            print_line_width(dr.raw(), ts / 64);

        for (int y = 0; y <= h; ++y)
            dr.line(ds.coord(0), ds.coord(y), ds.coord(w), ds.coord(y), COL_GRID);
        for (int x = 0; x <= w; ++x)
            dr.line(ds.coord(x), ds.coord(0), ds.coord(x), ds.coord(h), COL_GRID);
    }

    bool flashing = (flashtime > 0.0f) && (static_cast<int>(flashtime * 3 / kFlashTime) != 1);

    std::vector<int> errors;
    if (ui && ui->drag_button >= 0) {
        Grid2D<char> tmpgrid = st.grid;
        tmpgrid(ui->dsx, ui->dsy) = static_cast<char>(
            drag_xform(*ui, ui->dsx, ui->dsy, tmpgrid(ui->dsx, ui->dsy)));
        errors = find_errors(st, tmpgrid);
    } else {
        errors = find_errors(st, st.grid);
    }

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int v = st.grid(x, y);
            bool credraw = false;

            if (ui && ui->drag_button >= 0)
                v = drag_xform(*ui, x, y, v);

            if (flashing && (v == TREE || v == TENT))
                v = NONTENT;

            if (cmoved && ((x == cx && y == cy) || (x == ds.cx && y == ds.cy)))
                credraw = true;

            v |= errors[static_cast<std::size_t>(y * w + x)];

            if (printing || ds.drawn(x, y) != v || credraw) {
                draw_tile(dr, ds, x, y, v, (x == cx && y == cy), printing);
                if (!printing)
                    ds.drawn(x, y) = v;
            }
        }
    }

    const auto &nums = *st.numbers;
    for (int x = 0; x < w; ++x) {
        int err = errors[static_cast<std::size_t>(w * h + x)];
        if (printing || ds.numbersdrawn[x] != err) {
            dr.rect(ds.coord(x), ds.coord(h) + 1, ts, ds.brborder() - 1, COL_BACKGROUND);
            dr.text(ds.coord(x) + ts / 2, ds.coord(h + 1),
                    FONT_VARIABLE, ts / 2, ALIGN_HCENTRE | ALIGN_VNORMAL,
                    (err ? COL_ERROR : COL_GRID), std::to_string(nums[x]));
            dr.update(ds.coord(x), ds.coord(h) + 1, ts, ds.brborder() - 1);
            if (!printing)
                ds.numbersdrawn[x] = err;
        }
    }
    for (int y = 0; y < h; ++y) {
        int err = errors[static_cast<std::size_t>(w * h + w + y)];
        if (printing || ds.numbersdrawn[w + y] != err) {
            dr.rect(ds.coord(w) + 1, ds.coord(y), ds.brborder() - 1, ts, COL_BACKGROUND);
            dr.text(ds.coord(w + 1), ds.coord(y) + ts / 2,
                    FONT_VARIABLE, ts / 2, ALIGN_HRIGHT | ALIGN_VCENTRE,
                    (err ? COL_ERROR : COL_GRID), std::to_string(nums[w + y]));
            dr.update(ds.coord(w) + 1, ds.coord(y), ds.brborder() - 1, ts);
            if (!printing)
                ds.numbersdrawn[w + y] = err;
        }
    }

    if (cmoved) {
        ds.cx = cx;
        ds.cy = cy;
    }
}

} // namespace

class TentsGame final : public Game {
public:
    const char *name() const override { return "Tents"; }
    const char *winhelp_topic() const override { return "games.tents"; }
    const char *htmlhelp_topic() const override { return "tents"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_print() const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON | STYLUS_SUPPORT; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(8, 8, DIFF_EASY);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &pr : kPresets) {
            std::string title = std::to_string(pr[0]) + "x" + std::to_string(pr[1]) +
                                " " + kDiffNames[pr[2]];
            out.push_back({std::move(title), std::make_unique<Params>(pr[0], pr[1], pr[2])});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string str(sv);
        const char *s = str.c_str();
        ret.w = ret.h = std::atoi(s);
        while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        if (*s == 'x') {
            ++s;
            ret.h = std::atoi(s);
            while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        }
        if (*s == 'd') {
            ++s;
            for (int i = 0; i < DIFFCOUNT; ++i)
                if (*s == kDiffChars[i])
                    ret.diff = i;
            if (*s) ++s;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string out = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (full) {
            out.push_back('d');
            out.push_back(kDiffChars[p.diff]);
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
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[2].selected);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 4 || p.h < 4)
            return "Width and height must both be at least four";
        if (p.w > (INT_MAX - 1) / p.h)
            return "Width times height must not be unreasonably large";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        Params params = static_cast<const Params &>(gp);
        int w = params.w, h = params.h;
        int wh = w * h;
        int ntrees = wh / 5;

        Grid2D<char> grid(w, h, BLANK);
        Grid2D<char> puzzle(w, h, BLANK);
        std::vector<int> numbers(static_cast<std::size_t>(w + h), 0);
        Grid2D<char> soln(w, h, BLANK);
        std::vector<int> order(static_cast<std::size_t>(wh));
        std::vector<int> treemap(static_cast<std::size_t>(wh));
        std::vector<int> adjdata(static_cast<std::size_t>(ntrees * 4 + wh));
        std::vector<int *> adjlists(static_cast<std::size_t>(ntrees));
        std::vector<int> adjsizes(static_cast<std::size_t>(ntrees));
        std::vector<int> outr(static_cast<std::size_t>(4 * ntrees));
        SolverScratch sc(w, h);

        if (params.diff > DIFF_EASY && params.w <= 4 && params.h <= 4)
            params.diff = DIFF_EASY;

        while (true) {
            for (int i = 0; i < wh; ++i) {
                order[i] = i;
                treemap[i] = -1;
            }

            grid.fill(BLANK);
            int j = ntrees;
            int nr = 0;
            for (int i = 0; j > 0 && i + j <= wh; ++i) {
                int which = i + static_cast<int>(rs.upto(static_cast<unsigned long>(wh - i)));
                std::swap(order[which], order[i]);

                int x = order[i] % w;
                int y = order[i] / w;
                bool ok = true;
                for (int dy = -1; dy <= +1; ++dy) {
                    for (int dx = -1; dx <= +1; ++dx) {
                        if (grid.in_bounds(x + dx, y + dy) && grid(x + dx, y + dy) == TENT)
                            ok = false;
                    }
                }
                if (ok) {
                    grid[order[i]] = TENT;
                    for (int d = 1; d < MAXDIR; ++d) {
                        int x2 = x + dir_dx(d), y2 = y + dir_dy(d);
                        if (grid.in_bounds(x2, y2) && treemap[y2 * w + x2] == -1)
                            treemap[y2 * w + x2] = nr++;
                    }
                    --j;
                }
            }
            if (j > 0) continue;

            int *adjptr = adjdata.data();
            int nl = 0;
            for (int i = 0; i < wh; ++i) {
                if (grid[i] == TENT) {
                    int x = i % w, y = i / w;
                    adjlists[nl] = adjptr;
                    for (int d = 1; d < MAXDIR; ++d) {
                        int x2 = x + dir_dx(d), y2 = y + dir_dy(d);
                        if (grid.in_bounds(x2, y2)) {
                            assert(treemap[y2 * w + x2] != -1);
                            *adjptr++ = treemap[y2 * w + x2];
                        }
                    }
                    adjsizes[nl] = static_cast<int>(adjptr - adjlists[nl]);
                    ++nl;
                }
            }

            j = matching(ntrees, nr, adjlists.data(), adjsizes.data(),
                         rs.raw(), nullptr, outr.data());
            if (j < ntrees) continue;

            for (int i = 0; i < wh; ++i)
                if (treemap[i] != -1 && outr[treemap[i]] != -1)
                    grid[i] = TREE;

            /* Reject grids with any completely empty column or row. */
            bool has_empty = false;
            for (int x = 0; x < w && !has_empty; ++x) {
                bool any = false;
                for (int y = 0; y < h; ++y)
                    if (grid(x, y) != BLANK) { any = true; break; }
                if (!any) has_empty = true;
            }
            for (int y = 0; y < h && !has_empty; ++y) {
                bool any = false;
                for (int x = 0; x < w; ++x)
                    if (grid(x, y) != BLANK) { any = true; break; }
                if (!any) has_empty = true;
            }
            if (has_empty) continue;

            for (int x = 0; x < w; ++x) {
                int n = 0;
                for (int y = 0; y < h; ++y)
                    if (grid(x, y) == TENT) ++n;
                numbers[x] = n;
            }
            for (int y = 0; y < h; ++y) {
                int n = 0;
                for (int x = 0; x < w; ++x)
                    if (grid(x, y) == TENT) ++n;
                numbers[w + y] = n;
            }

            for (int i = 0; i < wh; ++i)
                puzzle[i] = (grid[i] == TREE) ? TREE : BLANK;
            int r_easy = tents_solve(w, h, puzzle, numbers, soln, sc, params.diff - 1);
            int r_hard = tents_solve(w, h, puzzle, numbers, soln, sc, params.diff);
            if (r_easy == 2 && r_hard == 1)
                break;
        }

        std::string ret;
        int run = 0;
        for (int i = 0; i <= wh; ++i) {
            bool c = (i < wh ? grid[i] == TREE : true);
            if (c) {
                ret.push_back(run == 0 ? '_' : static_cast<char>(run - 1 + 'a'));
                run = 0;
            } else {
                ++run;
                while (run > 25) {
                    ret.push_back('z');
                    run -= 25;
                }
            }
        }
        for (int i = 0; i < w + h; ++i) {
            ret.push_back(',');
            ret += std::to_string(numbers[i]);
        }

        std::string aux_str = "S";
        for (int i = 0; i < wh; ++i) {
            if (grid[i] == TENT) {
                aux_str += ";T" + std::to_string(i % w) + "," + std::to_string(i / w);
            }
        }
        aux = std::move(aux_str);

        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h;
        int area = 0;
        std::size_t pos = 0;

        while (pos < desc.size() && desc[pos] != ',') {
            char ch = desc[pos];
            if (ch == '_')
                area += 1;
            else if (ch >= 'a' && ch < 'z')
                area += ch - 'a' + 2;
            else if (ch == 'z')
                area += 25;
            else if (ch == '!' || ch == '-') {
                if (area == 0 || area > w * h)
                    return "Tent or non-tent placed off the grid";
            } else
                return "Invalid character in grid specification";
            ++pos;
        }
        if (area < w * h + 1)
            return "Not enough data to fill grid";
        else if (area > w * h + 1)
            return "Too much data to fill grid";

        for (int i = 0; i < w + h; ++i) {
            if (pos >= desc.size())
                return "Not enough numbers given after grid specification";
            else if (desc[pos] != ',')
                return "Invalid character in number list";
            ++pos;
            while (pos < desc.size() && std::isdigit(static_cast<unsigned char>(desc[pos])))
                ++pos;
        }

        if (pos < desc.size())
            return "Unexpected additional data at end of game description";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc_sv) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h;
        auto st = std::make_unique<State>();
        st->p = p;
        st->grid.resize(w, h, BLANK);
        auto nums = std::make_shared<std::vector<int>>(static_cast<std::size_t>(w + h), 0);

        std::string dstr(desc_sv);
        const char *desc = dstr.c_str();
        int i = 0;
        while (*desc) {
            int run;
            char type = TREE;

            if (*desc == '_')
                run = 0;
            else if (*desc >= 'a' && *desc < 'z')
                run = *desc - ('a' - 1);
            else if (*desc == 'z') {
                run = 25;
                type = BLANK;
            } else {
                assert(*desc == '!' || *desc == '-');
                run = -1;
                type = (*desc == '!' ? TENT : NONTENT);
            }

            ++desc;
            i += run;
            assert(i >= 0 && i <= w * h);
            if (i == w * h) {
                assert(type == TREE);
                break;
            } else {
                if (type != BLANK)
                    st->grid[i++] = type;
            }
        }

        for (int k = 0; k < w + h; ++k) {
            assert(*desc == ',');
            ++desc;
            (*nums)[k] = std::atoi(desc);
            while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
        }
        assert(!*desc);

        st->numbers = std::move(nums);
        return st;
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *aux, const char **error) const override {
        const auto &st = static_cast<const State &>(gs);
        if (aux)
            return std::string(aux);

        int w = st.p.w, h = st.p.h;
        SolverScratch sc(w, h);
        Grid2D<char> soln(w, h, BLANK);
        int ret = tents_solve(w, h, st.grid, *st.numbers, soln, sc, DIFFCOUNT - 1);
        if (ret != 1) {
            if (error) {
                *error = (ret == 0)
                    ? "This puzzle is not self-consistent"
                    : "Unable to find a unique solution for this puzzle";
            }
            return std::nullopt;
        }

        std::string move = "S";
        for (int i = 0; i < w * h; ++i) {
            if (soln[i] == TENT)
                move += ";T" + std::to_string(i % w) + "," + std::to_string(i / w);
        }
        return move;
    }

    bool can_format_as_text_now(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return p.w <= 1998 && p.h <= 1998;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.p.w, h = st.p.h;
        int cw = 4, ch = 2, gw = (w + 1) * cw + 2, gh = (h + 1) * ch + 1, len = gw * gh;
        std::string board(static_cast<std::size_t>(len - 1), ' ');
        board.back() = '\n';

        const auto &nums = *st.numbers;
        for (int r = 0; r <= h; ++r) {
            for (int c = 0; c <= w; ++c) {
                int cell = r * ch * gw + cw * c;
                int center = cell + gw * ch / 2 + cw / 2;
                int n = 1000;

                if (r == h && c == w) {
                    /* NOP */
                } else if (c == w) {
                    n = nums[w + r];
                } else if (r == h) {
                    n = nums[c];
                } else {
                    switch (st.grid(c, r)) {
                        case BLANK:   board[center] = '.'; break;
                        case TREE:    board[center] = 'T'; break;
                        case TENT:    std::memcpy(&board[center - 1], "//\\", 3); break;
                        case NONTENT: break;
                        default:      std::memcpy(&board[center - 1], "wtf", 3); break;
                    }
                }

                if (n < 100) {
                    board[center] = static_cast<char>('0' + n % 10);
                    if (n >= 10) board[center - 1] = static_cast<char>('0' + n / 10);
                } else if (n < 1000) {
                    board[center + 1] = static_cast<char>('0' + n % 10);
                    board[center] = static_cast<char>('0' + n / 10 % 10);
                    board[center - 1] = static_cast<char>('0' + n / 100);
                }

                board[cell] = '+';
                std::memset(&board[cell + 1], '-', static_cast<std::size_t>(cw - 1));
                for (int i = 1; i < ch; ++i)
                    board[cell + i * gw] = '|';
            }

            for (int c = 0; c < ch; ++c) {
                board[(r * ch + c) * gw + gw - 2] = (c == 0 ? '+' : r < h ? '|' : ' ');
                board[(r * ch + c) * gw + gw - 1] = '\n';
            }
        }

        std::memset(&board[len - gw], '-', static_cast<std::size_t>(gw - 2 - cw));
        for (int c = 0; c <= w; ++c)
            board[len - gw + cw * c] = '+';

        return board;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cdisp = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &st = static_cast<const State &>(gs);
        char v = st.grid(ui.cx, ui.cy);
        if (IS_CURSOR_SELECT(button) && ui.cdisp) {
            switch (v) {
                case BLANK:   return button == CURSOR_SELECT ? "Tent" : "Green";
                case TENT:
                case NONTENT: return "Clear";
                default:      break;
            }
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int w = st.p.w, h = st.p.h;

        bool shift = (button & MOD_SHFT) != 0;
        bool control = (button & MOD_CTRL) != 0;
        int stylus = button & MOD_STYLUS;
        button = STRIP_BUTTON_MODIFIERS(button);

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            x = ds.from_coord(x);
            y = ds.from_coord(y);
            if (!st.grid.in_bounds(x, y))
                return MoveResult::none();

            ui.drag_button = button | stylus;
            ui.dsx = ui.dex = x;
            ui.dsy = ui.dey = y;
            ui.drag_ok = true;
            ui.cdisp = false;
            return MoveResult::ui_update();
        }

        if ((IS_MOUSE_DRAG(button) || IS_MOUSE_RELEASE(button)) && ui.drag_button > 0) {
            x = ds.from_coord(x);
            y = ds.from_coord(y);
            if (!st.grid.in_bounds(x, y)) {
                ui.drag_ok = false;
            } else {
                if (std::abs(x - ui.dsx) < std::abs(y - ui.dsy))
                    x = ui.dsx;
                else
                    y = ui.dsy;
                ui.dex = x;
                ui.dey = y;
                ui.drag_ok = true;
            }

            if (IS_MOUSE_DRAG(button))
                return MoveResult::ui_update();

            if (!ui.drag_ok) {
                ui.drag_button = -1;
                return MoveResult::ui_update();
            }

            int xmin = std::min(ui.dsx, ui.dex);
            int xmax = std::max(ui.dsx, ui.dex);
            int ymin = std::min(ui.dsy, ui.dey);
            int ymax = std::max(ui.dsy, ui.dey);
            assert(0 <= xmin && xmin <= xmax && xmax < w);
            assert(0 <= ymin && ymin <= ymax && ymax < h);

            std::string buf;
            for (int gy = ymin; gy <= ymax; ++gy) {
                for (int gx = xmin; gx <= xmax; ++gx) {
                    int v = drag_xform(ui, gx, gy, st.grid(gx, gy));
                    if (st.grid(gx, gy) != v) {
                        if (!buf.empty()) buf.push_back(';');
                        buf.push_back(v == BLANK ? 'B' : v == TENT ? 'T' : 'N');
                        buf += std::to_string(gx) + "," + std::to_string(gy);
                    }
                }
            }

            ui.drag_button = -1;
            if (buf.empty())
                return MoveResult::ui_update();
            return MoveResult::move(std::move(buf));
        }

        if (IS_CURSOR_MOVE(button)) {
            if (shift || control) {
                int indices[2];
                indices[0] = ui.cx + w * ui.cy;
                char *ret = move_cursor(button, &ui.cx, &ui.cy, w, h, false, &ui.cdisp);
                indices[1] = ui.cx + w * ui.cy;

                std::string buf;
                for (int i = 0; i <= (indices[0] != indices[1] ? 1 : 0); ++i) {
                    if (st.grid[indices[i]] == BLANK ||
                        (control && st.grid[indices[i]] == TENT)) {
                        if (!buf.empty()) buf.push_back(';');
                        buf += "N" + std::to_string(indices[i] % w) + "," +
                               std::to_string(indices[i] / w);
                    }
                }
                if (!buf.empty())
                    return MoveResult::move(std::move(buf));
                return from_cursor_result(ret);
            }
            return from_cursor_result(
                move_cursor(button, &ui.cx, &ui.cy, w, h, false, &ui.cdisp));
        }

        if (ui.cdisp) {
            char rep = 0;
            char v = st.grid(ui.cx, ui.cy);
            if (v != TREE) {
#ifdef SINGLE_CURSOR_SELECT
                if (button == CURSOR_SELECT)
                    rep = v == BLANK ? 'T' : v == TENT ? 'N' : 'B';
#else
                if (button == CURSOR_SELECT)
                    rep = v == BLANK ? 'T' : 'B';
                else if (button == CURSOR_SELECT2)
                    rep = v == BLANK ? 'N' : 'B';
                else if (button == 'T' || button == 'N' || button == 'B')
                    rep = static_cast<char>(button);
#endif
            }
            if (rep) {
                return MoveResult::move(
                    std::string(1, rep) + std::to_string(ui.cx) + "," + std::to_string(ui.cy));
            }
        } else if (IS_CURSOR_SELECT(button)) {
            ui.cdisp = true;
            return MoveResult::ui_update();
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move_sv) const override {
        const auto &from = static_cast<const State &>(gs);
        int w = from.p.w, h = from.p.h;
        auto ret = std::make_unique<State>(from);

        std::string mstr(move_sv);
        const char *move = mstr.c_str();
        while (*move) {
            char c = *move;
            if (c == 'S') {
                ret->used_solve = true;
                for (int i = 0; i < w * h; ++i)
                    if (ret->grid[i] != TREE)
                        ret->grid[i] = NONTENT;
                ++move;
            } else if (c == 'B' || c == 'T' || c == 'N') {
                ++move;
                int x = 0, y = 0, n = 0;
                if (std::sscanf(move, "%d,%d%n", &x, &y, &n) != 2 ||
                    !ret->grid.in_bounds(x, y))
                    return nullptr;
                if (ret->grid(x, y) == TREE)
                    return nullptr;
                ret->grid(x, y) = (c == 'B' ? BLANK : c == 'T' ? TENT : NONTENT);
                move += n;
            } else {
                return nullptr;
            }
            if (*move == ';')
                ++move;
            else if (*move)
                return nullptr;
        }

        /* Check for completion. */
        int ntents = 0, ntrees = 0;
        for (int i = 0; i < w * h; ++i) {
            if (ret->grid[i] == TENT) ++ntents;
            else if (ret->grid[i] == TREE) ++ntrees;
        }

        if (ntents == ntrees) {
            const auto &nums = *ret->numbers;
            bool ok = true;

            for (int x = 0; x < w && ok; ++x) {
                int n = 0;
                for (int y = 0; y < h; ++y)
                    if (ret->grid(x, y) == TENT) ++n;
                if (nums[x] != n) ok = false;
            }
            for (int y = 0; y < h && ok; ++y) {
                int n = 0;
                for (int x = 0; x < w; ++x)
                    if (ret->grid(x, y) == TENT) ++n;
                if (nums[w + y] != n) ok = false;
            }
            for (int y = 0; y < h && ok; ++y) {
                for (int x = 0; x < w && ok; ++x) {
                    if (x + 1 < w && ret->grid(x, y) == TENT && ret->grid(x + 1, y) == TENT)
                        ok = false;
                    if (y + 1 < h && ret->grid(x, y) == TENT && ret->grid(x, y + 1) == TENT)
                        ok = false;
                    if (x + 1 < w && y + 1 < h) {
                        if (ret->grid(x, y) == TENT && ret->grid(x + 1, y + 1) == TENT)
                            ok = false;
                        if (ret->grid(x, y + 1) == TENT && ret->grid(x + 1, y) == TENT)
                            ok = false;
                    }
                }
            }

            if (ok) {
                std::vector<int> gridids(static_cast<std::size_t>(w * h), 0);
                std::vector<int> adjdata(static_cast<std::size_t>(ntrees * 4));
                std::vector<int *> adjlists(static_cast<std::size_t>(ntrees));
                std::vector<int> adjsizes(static_cast<std::size_t>(ntrees));

                int n = 0;
                for (int i = 0; i < w * h; ++i)
                    if (ret->grid[i] == TENT) gridids[i] = n++;
                assert(n == ntrees);
                n = 0;
                for (int i = 0; i < w * h; ++i)
                    if (ret->grid[i] == TREE) gridids[i] = n++;
                assert(n == ntrees);

                int *adjptr = adjdata.data();
                for (int y = 0; y < h; ++y) {
                    for (int x = 0; x < w; ++x) {
                        if (ret->grid(x, y) == TREE) {
                            int treeid = gridids[y * w + x];
                            adjlists[treeid] = adjptr;
                            for (int d = 1; d < MAXDIR; ++d) {
                                int x2 = x + dir_dx(d), y2 = y + dir_dy(d);
                                if (ret->grid.in_bounds(x2, y2) && ret->grid(x2, y2) == TENT)
                                    *adjptr++ = gridids[y2 * w + x2];
                            }
                            adjsizes[treeid] = static_cast<int>(adjptr - adjlists[treeid]);
                        }
                    }
                }

                if (matching(ntrees, ntrees, adjlists.data(), adjsizes.data(),
                             nullptr, nullptr, nullptr) == ntrees) {
                    ret->completed = true;
                }
            }
        }

        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int tl = tilesize / 2;
        int br = tilesize * 3 / 2;
        x = tl + br + tilesize * p.w;
        y = tl + br + tilesize * p.h;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3];
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_GRID]       = {0.0f, 0.0f, 0.0f};
        ret[COL_GRASS]      = {0.7f, 1.0f, 0.5f};
        ret[COL_TREETRUNK]  = {0.6f, 0.4f, 0.0f};
        ret[COL_TREELEAF]   = {0.0f, 0.7f, 0.0f};
        ret[COL_TENT]       = {0.8f, 0.7f, 0.0f};
        ret[COL_ERROR]      = {1.0f, 0.0f, 0.0f};
        ret[COL_ERRTEXT]    = {1.0f, 1.0f, 1.0f};
        ret[COL_ERRTRUNK]   = {0.6f, 0.0f, 0.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->p = st.p;
        ds->drawn.resize(st.p.w, st.p.h, MAGIC);
        ds->numbersdrawn.assign(static_cast<std::size_t>(st.p.w + st.p.h), 2);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        int_redraw(dr, static_cast<DrawState &>(gds), static_cast<const State &>(new_gs),
                   static_cast<const UI *>(gui), flashtime, false);
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs, int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed && !oldst.used_solve && !newst.used_solve)
            return kFlashTime;
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cdisp) {
            *x = ds.coord(ui.cx);
            *y = ds.coord(ui.cy);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *ui, float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 600, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &st = static_cast<const State &>(gs);
        DrawState ads;
        ads.tilesize = tilesize;

        int c = print_mono_colour(dr.raw(), 1); assert(c == COL_BACKGROUND);
        c = print_mono_colour(dr.raw(), 0); assert(c == COL_GRID);
        c = print_mono_colour(dr.raw(), 1); assert(c == COL_GRASS);
        c = print_mono_colour(dr.raw(), 0); assert(c == COL_TREETRUNK);
        c = print_mono_colour(dr.raw(), 0); assert(c == COL_TREELEAF);
        c = print_mono_colour(dr.raw(), 0); assert(c == COL_TENT);
        (void)c;

        int_redraw(dr, ads, st, nullptr, 0.0f, true);
    }
};

} // namespace puzzles::tents_game

PUZZLES_REGISTER_GAME(tents, puzzles::tents_game::TentsGame)

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::tents_game;
    TentsGame game;
    const char *progname = argv[0];
    char *id = nullptr;
    bool grade = false;
    bool really_verbose = false;

    while (--argc > 0) {
        char *p = *++argv;
        if (std::strcmp(p, "-v") == 0) {
            really_verbose = true;
        } else if (std::strcmp(p, "-g") == 0) {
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

    auto gp = game.default_params();
    game.decode_params(*gp, id);
    if (const char *err = game.validate_desc(*gp, desc)) {
        std::fprintf(stderr, "%s: %s\n", progname, err);
        return 1;
    }

    auto &p = static_cast<Params &>(*gp);
    auto gs = game.new_game(nullptr, p, desc);
    auto gs2 = game.new_game(nullptr, p, desc);
    auto &s = static_cast<State &>(*gs);
    auto &s2 = static_cast<State &>(*gs2);

    SolverScratch sc(p.w, p.h);

    int ret = -1;
    int diff = 0;
    for (; diff < DIFFCOUNT; ++diff) {
        ret = tents_solve(p.w, p.h, s.grid, *s.numbers, s2.grid, sc, diff);
        if (ret < 2)
            break;
    }

    if (diff == DIFFCOUNT) {
        if (grade)
            std::printf("Difficulty rating: too hard to solve internally\n");
        else
            std::printf("Unable to find a unique solution\n");
    } else if (grade) {
        if (ret == 0)
            std::printf("Difficulty rating: impossible (no solution exists)\n");
        else if (ret == 1)
            std::printf("Difficulty rating: %s\n", kDiffNames[diff]);
    } else {
        verbose = really_verbose;
        ret = tents_solve(p.w, p.h, s.grid, *s.numbers, s2.grid, sc, diff);
        if (ret == 0)
            std::printf("Puzzle is inconsistent\n");
        else
            std::fputs(game.text_format(s2).c_str(), stdout);
    }

    return 0;
}

#endif
