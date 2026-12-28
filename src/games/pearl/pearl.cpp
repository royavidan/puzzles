/*
 * pearl.cpp: Nikoli's `Masyu' puzzle.
 */

#include "puzzles/dsf.hpp"
#include "puzzles/game.hpp"
#include "puzzles/grid.hpp"
#include "puzzles/grid2d.hpp"
#include "puzzles/tdq.hpp"

#include "loopgen.h"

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
#include <utility>
#include <vector>

namespace puzzles::pearl_game {

#ifdef STANDALONE_SOLVER
#define SOLVER_DIAGNOSTICS
static bool solver_show_working = false;
#endif

constexpr int kPreferredTileSize = 31;
constexpr float kFlashTime = 0.5f;

constexpr char kNoClue = 0;
constexpr char kCorner = 1;
constexpr char kStraight = 2;

constexpr int R = 1;
constexpr int U = 2;
constexpr int L = 4;
constexpr int D = 8;

constexpr int dx_of(int d) noexcept { return (d == R) - (d == L); }
constexpr int dy_of(int d) noexcept { return (d == D) - (d == U); }
constexpr int flip_dir(int d) noexcept { return ((d << 2) | (d >> 2)) & 0xF; }
constexpr int cw_dir(int d) noexcept { return ((d << 3) | (d >> 1)) & 0xF; }
constexpr int ccw_dir(int d) noexcept { return ((d << 1) | (d >> 3)) & 0xF; }

constexpr int LR = L | R;
constexpr int UD = U | D;
constexpr int LU = L | U;
constexpr int LD = L | D;
constexpr int RU = R | U;
constexpr int RD = R | D;
constexpr char kBlank = 0;

constexpr int bLR = 1 << LR;
constexpr int bUD = 1 << UD;
constexpr int bLU = 1 << LU;
constexpr int bLD = 1 << LD;
constexpr int bRU = 1 << RU;
constexpr int bRD = 1 << RD;
constexpr int bBLANK = 1 << kBlank;

constexpr char kErrorClue = 16;

constexpr unsigned int DS_ESHIFT = 4;
constexpr unsigned int DS_DSHIFT = 8;
constexpr unsigned int DS_MSHIFT = 12;
constexpr unsigned int DS_ERROR_CLUE = 1U << 20;
constexpr unsigned int DS_FLASH = 1U << 21;
constexpr unsigned int DS_CURSOR = 1U << 22;

enum Colour {
    COL_BACKGROUND,
    COL_HIGHLIGHT,
    COL_LOWLIGHT,
    COL_CURSOR_BACKGROUND = COL_LOWLIGHT,
    COL_BLACK,
    COL_WHITE,
    COL_ERROR,
    COL_GRID,
    COL_FLASH,
    COL_DRAGON,
    COL_DRAGOFF,
    NCOLOURS
};

enum Difficulty {
    DIFF_EASY,
    DIFF_TRICKY,
    DIFFCOUNT
};

static constexpr std::array<const char *, DIFFCOUNT + 1> kDiffNames = {
    "Easy", "Tricky", "(count)"
};
static constexpr std::array<char, DIFFCOUNT> kDiffChars = { 'e', 't' };
static constexpr const char *kDiffConfig = ":Easy:Tricky";

enum GuiStyle {
    GUI_MASYU,
    GUI_LOOPY
};

struct Params : Cloneable<Params, GameParams> {
    int w = 8;
    int h = 8;
    int difficulty = DIFF_TRICKY;
    bool nosolve = false;

    Params() = default;
    Params(int w_, int h_, int diff_, bool nosolve_ = false)
        : w(w_), h(h_), difficulty(diff_), nosolve(nosolve_) {}
};

struct SharedState {
    int w = 0;
    int h = 0;
    int sz = 0;
    Grid2D<char> clues;
};

struct UI;

struct State : Cloneable<State, GameState> {
    std::shared_ptr<const SharedState> shared;
    Grid2D<char> lines;
    Grid2D<char> errors;
    Grid2D<char> marks;
    bool completed = false;
    bool used_solve = false;

    bool in_grid(int gx, int gy) const noexcept {
        return gx >= 0 && gx < shared->w && gy >= 0 && gy < shared->h;
    }

    void clear_solution() {
        lines.fill(kBlank);
        errors.fill(kBlank);
        marks.fill(kBlank);
    }

    bool dsf_update_completion(int ax, int ay, int dir, DisjointSet &dsf) const;
    bool check_completion(bool mark);
    std::string solve_for_diff(const Grid2D<char> &old_lines,
                               const Grid2D<char> &new_lines) const;
    void interpret_ui_drag(const UI &ui,
                           bool &clearing, int i, int &sx, int &sy,
                           int &dx, int &dy, int &dir,
                           int &oldstate, int &newstate) const;
    void update_ui_drag(UI &ui, int gx, int gy) const;
    MoveResult mark_in_direction(int x, int y, int dir, bool primary) const;
};

struct UI : GameUI {
    std::vector<int> dragcoords;
    int ndragcoords = -1;
    int clickx = 0;
    int clicky = 0;
    int curx = 0;
    int cury = 0;
    bool cursor_active = false;
    GuiStyle gui_style = GUI_MASYU;
};

struct DrawState : GameDrawState {
    int halfsz = 0;
    bool started = false;
    int w = 0;
    int h = 0;
    int sz = 0;
    Grid2D<unsigned int> lflags;
    Grid2D<char> draglines;

    int tile_size() const noexcept { return halfsz * 2 + 1; }
    int border(const UI *ui) const noexcept {
        bool loopy = (ui && ui->gui_style == GUI_LOOPY);
        return loopy ? (tile_size() / 8) : (tile_size() / 2);
    }
    int border_width() const noexcept { return std::max(tile_size() / 32, 1); }
    int coord(int c, const UI *ui) const noexcept { return c * tile_size() + border(ui); }
    int centered_coord(int c, const UI *ui) const noexcept { return coord(c, ui) + tile_size() / 2; }
    int from_coord(int c, const UI *ui) const noexcept {
        int b = border(ui);
        return (c < b) ? -1 : ((c - b) / tile_size());
    }
};

namespace {

constexpr int kDefaultPreset = 3;

struct PresetSpec {
    int w;
    int h;
    int difficulty;
};

constexpr std::array<PresetSpec, 8> kPresets = {{
    {6, 6, DIFF_EASY},
    {6, 6, DIFF_TRICKY},
    {8, 8, DIFF_EASY},
    {8, 8, DIFF_TRICKY},
    {10, 10, DIFF_EASY},
    {10, 10, DIFF_TRICKY},
    {12, 8, DIFF_EASY},
    {12, 8, DIFF_TRICKY},
}};

constexpr int count_bits(int l) noexcept {
    constexpr std::array<int, 16> kBits = {
        0, 1, 1, 2, 1, 2, 2, 3,
        1, 2, 2, 3, 2, 3, 3, 4
    };
    return (l < 0 || l > 15) ? 4 : kBits[l];
}

constexpr int key_direction(int btn) noexcept {
    return (btn == CURSOR_DOWN) ? D : (btn == CURSOR_UP) ? U : (btn == CURSOR_LEFT) ? L : R;
}

/* ----------------------------------------------------------------------
 * Solver.
 */

int pearl_solve(int w, int h, const char *clues, char *result,
                int difficulty, bool partial) {
    const int W = 2 * w + 1;
    const int H = 2 * h + 1;
    std::vector<short> workspace(static_cast<std::size_t>(W * H), 0);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            short val = 0;
            switch (clues[y * w + x]) {
                case kCorner:
                    val = bLU | bLD | bRU | bRD;
                    break;
                case kStraight:
                    val = bLR | bUD;
                    break;
                default:
                    val = bLR | bUD | bLU | bLD | bRU | bRD | bBLANK;
                    break;
            }
            workspace[(2 * y + 1) * W + (2 * x + 1)] = val;
        }
    }
    for (int y = 0; y <= h; ++y)
        for (int x = 0; x < w; ++x)
            workspace[(2 * y) * W + (2 * x + 1)] = (y == 0 || y == h) ? 2 : 3;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x <= w; ++x)
            workspace[(2 * y + 1) * W + (2 * x)] = (x == 0 || x == w) ? 2 : 3;

    DisjointSet dsf(w * h);
    int ret = -1;

    while (true) {
        bool done_something = false;

#ifdef SOLVER_DIAGNOSTICS
        if (solver_show_working) {
            for (int y = 0; y < H; ++y) {
                for (int x = 0; x < W; ++x)
                    std::printf("%*x", (x & 1) ? 5 : 2, workspace[y * W + x]);
                std::printf("\n");
            }
        }
#endif

        // Discard square states inconsistent with known edges.
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                short &cell = workspace[(2 * y + 1) * W + (2 * x + 1)];
                for (int b = 0; b < 0xD; ++b) {
                    if (cell & (1 << b)) {
                        for (int d = 1; d <= 8; d += d) {
                            int ex = 2 * x + 1 + dx_of(d);
                            int ey = 2 * y + 1 + dy_of(d);
                            if (workspace[ey * W + ex] == ((b & d) ? 2 : 1)) {
                                cell &= ~(1 << b);
#ifdef SOLVER_DIAGNOSTICS
                                if (solver_show_working)
                                    std::printf("edge (%d,%d)-(%d,%d) rules out "
                                                "state %d for square (%d,%d)\n",
                                                ex / 2, ey / 2, (ex + 1) / 2, (ey + 1) / 2,
                                                b, x, y);
#endif
                                done_something = true;
                                break;
                            }
                        }
                    }
                }
                if (!cell) {
#ifdef SOLVER_DIAGNOSTICS
                    if (solver_show_working)
                        std::printf("edge check at (%d,%d): inconsistency\n", x, y);
#endif
                    ret = 0;
                    break;
                }
            }
            if (ret == 0) break;
        }
        if (ret == 0) break;

        // Nail down unknown edges forced by neighbouring square states.
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int edgeor = 0, edgeand = 15;
                short cell = workspace[(2 * y + 1) * W + (2 * x + 1)];
                for (int b = 0; b < 0xD; ++b) {
                    if (cell & (1 << b)) {
                        edgeor |= b;
                        edgeand &= b;
                    }
                }
                if (edgeand & ~edgeor) {
#ifdef SOLVER_DIAGNOSTICS
                    if (solver_show_working)
                        std::printf("square check at (%d,%d): inconsistency\n", x, y);
#endif
                    ret = 0;
                    break;
                }
                for (int d = 1; d <= 8; d += d) {
                    int ex = 2 * x + 1 + dx_of(d);
                    int ey = 2 * y + 1 + dy_of(d);
                    if (!(edgeor & d) && workspace[ey * W + ex] == 3) {
                        workspace[ey * W + ex] = 2;
                        done_something = true;
#ifdef SOLVER_DIAGNOSTICS
                        if (solver_show_working)
                            std::printf("possible states of square (%d,%d) force "
                                        "edge (%d,%d)-(%d,%d) to be disconnected\n",
                                        x, y, ex / 2, ey / 2, (ex + 1) / 2, (ey + 1) / 2);
#endif
                    } else if ((edgeand & d) && workspace[ey * W + ex] == 3) {
                        workspace[ey * W + ex] = 1;
                        done_something = true;
#ifdef SOLVER_DIAGNOSTICS
                        if (solver_show_working)
                            std::printf("possible states of square (%d,%d) force "
                                        "edge (%d,%d)-(%d,%d) to be connected\n",
                                        x, y, ex / 2, ey / 2, (ex + 1) / 2, (ey + 1) / 2);
#endif
                    }
                }
            }
            if (ret == 0) break;
        }
        if (ret == 0) break;

        if (done_something) continue;

        // Longer-range clue-based deductions.
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                switch (clues[y * w + x]) {
                    case kCorner:
                        for (int d = 1; d <= 8; d += d) {
                            int ex = 2 * x + 1 + dx_of(d);
                            int ey = 2 * y + 1 + dy_of(d);
                            int fx = ex + dx_of(d);
                            int fy = ey + dy_of(d);
                            int type = d | flip_dir(d);
                            if (workspace[ey * W + ex] == 1) {
                                if (workspace[fy * W + fx] != (1 << type)) {
                                    workspace[fy * W + fx] = static_cast<short>(1 << type);
                                    done_something = true;
#ifdef SOLVER_DIAGNOSTICS
                                    if (solver_show_working)
                                        std::printf("corner clue at (%d,%d) forces "
                                                    "square (%d,%d) into state %d\n",
                                                    x, y, fx / 2, fy / 2, type);
#endif
                                }
                            } else if (workspace[ey * W + ex] == 3) {
                                if (!(workspace[fy * W + fx] & (1 << type))) {
                                    workspace[ey * W + ex] = 2;
                                    done_something = true;
#ifdef SOLVER_DIAGNOSTICS
                                    if (solver_show_working)
                                        std::printf("corner clue at (%d,%d), plus "
                                                    "square (%d,%d) not being state %d, "
                                                    "disconnects edge (%d,%d)-(%d,%d)\n",
                                                    x, y, fx / 2, fy / 2, type,
                                                    ex / 2, ey / 2, (ex + 1) / 2, (ey + 1) / 2);
#endif
                                }
                            }
                        }
                        break;

                    case kStraight:
                        for (int d = 1; d <= 2; d += d) {
                            int fx = 2 * x + 1 + 2 * dx_of(d);
                            int fy = 2 * y + 1 + 2 * dy_of(d);
                            int gx = 2 * x + 1 - 2 * dx_of(d);
                            int gy = 2 * y + 1 - 2 * dy_of(d);
                            int type = d | flip_dir(d);
                            if (!(workspace[(2 * y + 1) * W + (2 * x + 1)] & (1 << type)))
                                continue;
                            if (!(workspace[fy * W + fx] &
                                  ((1 << (flip_dir(d) | ccw_dir(d))) |
                                   (1 << (flip_dir(d) | cw_dir(d))))) &&
                                !(workspace[gy * W + gx] &
                                  ((1 << (d | ccw_dir(d))) |
                                   (1 << (d | cw_dir(d)))))) {
                                workspace[(2 * y + 1) * W + (2 * x + 1)] &= ~(1 << type);
                                done_something = true;
#ifdef SOLVER_DIAGNOSTICS
                                if (solver_show_working)
                                    std::printf("straight clue at (%d,%d) cannot "
                                                "corner at (%d,%d) or (%d,%d) so is "
                                                "not state %d\n",
                                                x, y, fx / 2, fy / 2, gx / 2, gy / 2, type);
#endif
                            }
                        }
                        for (int d = 1; d <= 8; d += d) {
                            int fx = 2 * x + 1 + 2 * dx_of(d);
                            int fy = 2 * y + 1 + 2 * dy_of(d);
                            int gx = 2 * x + 1 - 2 * dx_of(d);
                            int gy = 2 * y + 1 - 2 * dy_of(d);
                            int type = d | flip_dir(d);
                            if (workspace[(2 * y + 1) * W + (2 * x + 1)] != (1 << type))
                                continue;
                            if (!(workspace[fy * W + fx] & ~(bLR | bUD)) &&
                                (workspace[gy * W + gx] & ~(bLU | bLD | bRU | bRD))) {
                                workspace[gy * W + gx] &= (bLU | bLD | bRU | bRD);
                                done_something = true;
#ifdef SOLVER_DIAGNOSTICS
                                if (solver_show_working)
                                    std::printf("straight clue at (%d,%d) connecting "
                                                "to straight at (%d,%d) makes (%d,%d) "
                                                "a corner\n",
                                                x, y, fx / 2, fy / 2, gx / 2, gy / 2);
#endif
                            }
                        }
                        break;
                }
            }
        }

        if (done_something) continue;

        // Detect completed loops and shortcut loops.
        dsf.reinit();
        int nonblanks = 0;
        int loopclass = -1;

        for (int y = 1; y < H - 1 && ret != 0; ++y) {
            for (int x = 1; x < W - 1; ++x) {
                if ((y ^ x) & 1) {
                    int ax = (x - 1) / 2, ay = (y - 1) / 2, ac = ay * w + ax;
                    int bx = x / 2, by = y / 2, bc = by * w + bx;
                    if (workspace[y * W + x] == 1) {
                        int ae = dsf.canonify(ac);
                        int be = dsf.canonify(bc);
                        if (ae == be) {
                            if (loopclass != -1) {
#ifdef SOLVER_DIAGNOSTICS
                                if (solver_show_working)
                                    std::printf("two loops found in grid!\n");
#endif
                                ret = 0;
                                break;
                            }
                            loopclass = ae;
                        } else {
                            dsf.merge(ac, bc);
                        }
                    }
                } else if ((y & x) & 1) {
                    if (!(workspace[y * W + x] & bBLANK))
                        ++nonblanks;
                }
            }
        }
        if (ret == 0) break;

        if (loopclass != -1) {
#ifdef SOLVER_DIAGNOSTICS
            if (solver_show_working)
                std::printf("loop found in grid!\n");
#endif
            for (int y = 0; y < h && ret != 0; ++y) {
                for (int x = 0; x < w; ++x) {
                    if (dsf.canonify(y * w + x) != loopclass) {
                        if (workspace[(y * 2 + 1) * W + (x * 2 + 1)] & bBLANK) {
                            workspace[(y * 2 + 1) * W + (x * 2 + 1)] = bBLANK;
                        } else {
#ifdef SOLVER_DIAGNOSTICS
                            if (solver_show_working)
                                std::printf("non-blank square (%d,%d) found outside loop!\n", x, y);
#endif
                            ret = 0;
                            break;
                        }
                    }
                }
            }
            if (ret == 0) break;
            ret = 1;
            break;
        }

        // Further deductions are considered 'tricky'.
        if (difficulty != DIFF_EASY) {
            for (int y = 1; y < H - 1; ++y) {
                for (int x = 1; x < W - 1; ++x) {
                    if ((y ^ x) & 1) {
                        if (workspace[y * W + x] == 3) {
                            int ac = ((y - 1) / 2) * w + ((x - 1) / 2);
                            int bc = (y / 2) * w + (x / 2);
                            int ae = dsf.canonify(ac);
                            int be = dsf.canonify(bc);
                            if (ae == be && dsf.component_size(ae) < nonblanks) {
                                workspace[y * W + x] = 2;
                                done_something = true;
#ifdef SOLVER_DIAGNOSTICS
                                if (solver_show_working)
                                    std::printf("edge (%d,%d)-(%d,%d) would "
                                                "create a shortcut loop, hence "
                                                "must be disconnected\n",
                                                x / 2, y / 2, (x + 1) / 2, (y + 1) / 2);
#endif
                            }
                        }
                    } else if ((y & x) & 1) {
                        int ae = dsf.canonify((y / 2) * w + (x / 2));
                        for (int b = 2; b < 0xD; ++b) {
                            if (!(workspace[y * W + x] & (1 << b))) continue;
                            int e = -1;
                            int connections = 0;
                            for (int d = 1; d <= 8; d += d) {
                                if (!(b & d)) continue;
                                int xx = x / 2 + dx_of(d);
                                int yy = y / 2 + dy_of(d);
                                int ee = dsf.canonify(yy * w + xx);
                                if (e == -1) e = ee;
                                else if (e != ee) e = -2;
                                if (workspace[(y + dy_of(d)) * W + (x + dx_of(d))] == 1)
                                    ++connections;
                            }
                            if (e >= 0 && connections < 2) {
                                int loopsize = dsf.component_size(e) + (e != ae ? 1 : 0);
                                if (loopsize < nonblanks) {
                                    workspace[y * W + x] &= ~(1 << b);
                                    done_something = true;
#ifdef SOLVER_DIAGNOSTICS
                                    if (solver_show_working)
                                        std::printf("square (%d,%d) would "
                                                    "create a shortcut loop in "
                                                    "state %d, hence cannot be\n",
                                                    x / 2, y / 2, b);
#endif
                                }
                            }
                        }
                    }
                }
            }
        }

        if (done_something) continue;
        ret = 2;
        break;
    }

    if (ret == 1 || partial) {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int b = 0;
                for (; b < 0xD; ++b) {
                    if (workspace[(2 * y + 1) * W + (2 * x + 1)] == (1 << b)) {
                        result[y * w + x] = static_cast<char>(b);
                        break;
                    }
                }
                if (ret == 1) assert(b < 0xD);
            }
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                for (int d = 1; d <= 8; d += d) {
                    int nx = x + dx_of(d), ny = y + dy_of(d);
                    int rlink = (0 <= nx && nx < w && 0 <= ny && ny < h)
                        ? (result[ny * w + nx] & flip_dir(d))
                        : 0;
                    if (!rlink)
                        result[y * w + x] &= static_cast<char>(~d);
                }
            }
        }
    }

    assert(ret >= 0);
    return ret;
}

/* ----------------------------------------------------------------------
 * Loop generator.
 */

struct LoopgenBiasCtx {
    struct Boundary {
        int colour = FACE_WHITE;
        std::vector<bool> edges;
        std::optional<TodoQueue> edges_todo;
        std::vector<char> vertextypes;
        std::vector<int> neighbour[2];
        std::optional<TodoQueue> vertextypes_todo;
        std::vector<char> blackclues;
        std::optional<TodoQueue> blackclues_todo;
    };
    std::array<Boundary, 2> boundaries;
    std::vector<char> faces;
    std::optional<TodoQueue> faces_todo;
    int score = 0;
    grid *g = nullptr;
};

int pearl_loopgen_bias(void *vctx, char *board, int face) {
    auto *ctx = static_cast<LoopgenBiasCtx *>(vctx);
    grid *g = ctx->g;

    ctx->faces_todo->add(face);
    int j = 0;
    while ((j = ctx->faces_todo->remove()) >= 0) {
        int oldface = ctx->faces[j];
        int newface = board[j];
        ctx->faces[j] = static_cast<char>(newface);
        for (auto &b : ctx->boundaries) {
            int c = b.colour;
            if (oldface == c || newface == c) {
                grid_face *f = g->faces[face];
                for (int k = 0; k < f->order; ++k)
                    b.edges_todo->add(f->edges[k]->index);
            }
        }
    }

    for (auto &b : ctx->boundaries) {
        int c = b.colour;
        while ((j = b.edges_todo->remove()) >= 0) {
            grid_edge *e = g->edges[j];
            int fc1 = e->face1 ? board[e->face1->index] : FACE_BLACK;
            int fc2 = e->face2 ? board[e->face2->index] : FACE_BLACK;
            bool oldedge = b.edges[j];
            bool newedge = (fc1 == c) ^ (fc2 == c);
            if (oldedge != newedge) {
                b.edges[j] = newedge;
                b.vertextypes_todo->add(e->dot1->index);
                b.vertextypes_todo->add(e->dot2->index);
            }
        }

        while ((j = b.vertextypes_todo->remove()) >= 0) {
            grid_dot *d = g->dots[j];
            int neighbours[2] = {0, 0};
            int type = 0, n = 0;
            for (int k = 0; k < d->order; ++k) {
                grid_edge *e = d->edges[k];
                grid_dot *d2 = (e->dot1 == d) ? e->dot2 : e->dot1;
                int dir = (d->y == d2->y) + 2 * (d->x + d->y > d2->x + d2->y);
                if (b.edges[e->index]) {
                    type |= 1 << dir;
                    neighbours[n++] = d2->index;
                }
            }
            if (type != 0 && type != 0x5 && type != 0xA)
                type |= 0x10;

            if (type != b.vertextypes[j]) {
                if (b.vertextypes[j]) {
                    b.blackclues_todo->add(b.neighbour[0][j]);
                    b.blackclues_todo->add(b.neighbour[1][j]);
                }
                b.blackclues_todo->add(j);
                b.vertextypes[j] = static_cast<char>(type);
                if (b.vertextypes[j]) {
                    b.neighbour[0][j] = neighbours[0];
                    b.neighbour[1][j] = neighbours[1];
                    b.blackclues_todo->add(b.neighbour[0][j]);
                    b.blackclues_todo->add(b.neighbour[1][j]);
                }
            }
        }

        while ((j = b.blackclues_todo->remove()) >= 0) {
            ctx->score -= b.blackclues[j];
            b.blackclues[j] = ((b.vertextypes[j] & 0x10) &&
                               !((b.vertextypes[b.neighbour[0][j]] |
                                  b.vertextypes[b.neighbour[1][j]]) & 0x10))
                ? 1 : 0;
            ctx->score += b.blackclues[j];
        }
    }

    return ctx->score;
}

void pearl_loopgen(int w, int h, char *lines, Random rs, grid *g) {
    std::vector<char> board(static_cast<std::size_t>(g->num_faces));
    int s = g->tilesize;
    std::fill_n(lines, w * h, char{0});

    LoopgenBiasCtx biasctx;
    biasctx.g = g;
    biasctx.faces.assign(static_cast<std::size_t>(g->num_faces), FACE_GREY);
    biasctx.faces_todo.emplace(g->num_faces);
    biasctx.faces_todo->fill();

    for (auto &b : biasctx.boundaries) {
        b.edges.assign(static_cast<std::size_t>(g->num_edges), false);
        b.edges_todo.emplace(g->num_edges);
        b.edges_todo->fill();
        b.vertextypes.assign(static_cast<std::size_t>(g->num_dots), 0);
        b.neighbour[0].assign(static_cast<std::size_t>(g->num_dots), 0);
        b.neighbour[1].assign(static_cast<std::size_t>(g->num_dots), 0);
        b.vertextypes_todo.emplace(g->num_dots);
        b.vertextypes_todo->fill();
        b.blackclues.assign(static_cast<std::size_t>(g->num_dots), 0);
        b.blackclues_todo.emplace(g->num_dots);
        b.blackclues_todo->fill();
    }
    biasctx.boundaries[0].colour = FACE_WHITE;
    biasctx.boundaries[1].colour = FACE_BLACK;

    generate_loop(g, board.data(), rs.raw(), pearl_loopgen_bias, &biasctx);

    for (int i = 0; i < g->num_edges; ++i) {
        grid_edge *e = g->edges[i];
        int c1 = FACE_COLOUR(e->face1);
        int c2 = FACE_COLOUR(e->face2);
        assert(c1 != FACE_GREY);
        assert(c2 != FACE_GREY);
        if (c1 != c2) {
            int x1 = e->dot1->x / s, y1 = e->dot1->y / s;
            int x2 = e->dot2->x / s, y2 = e->dot2->y / s;
            if (x1 == x2) {
                if (y1 > y2) std::swap(y1, y2);
                assert(y1 + 1 == y2);
                lines[y1 * w + x1] |= D;
                lines[y2 * w + x1] |= U;
            } else if (y1 == y2) {
                if (x1 > x2) std::swap(x1, x2);
                assert(x1 + 1 == x2);
                lines[y1 * w + x1] |= R;
                lines[y1 * w + x2] |= L;
            } else {
                assert(!"grid with diagonal coords?!");
            }
        }
    }
}

int new_clues(const Params &params, Random rs, char *clues, char *grid_out) {
    int w = params.w, h = params.h, diff = params.difficulty;
    int ngen = 0;
    auto g = Grid::create(GRID_SQUARE, w - 1, h - 1, nullptr);

    if (w == 5 && h == 5 && diff > DIFF_EASY)
        diff = DIFF_EASY;

    while (true) {
        ++ngen;
        pearl_loopgen(w, h, grid_out, rs, g.get());

        // Set up maximal clue array.
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int type = grid_out[y * w + x];
                clues[y * w + x] = kNoClue;

                if ((bLR | bUD) & (1 << type)) {
                    int d = 1;
                    for (; d <= 8; d += d) {
                        if (!(type & d)) continue;
                        int xx = x + dx_of(d), yy = y + dy_of(d);
                        assert(xx >= 0 && xx < w && yy >= 0 && yy < h);
                        if ((bLU | bLD | bRU | bRD) & (1 << grid_out[yy * w + xx]))
                            break;
                    }
                    if (d <= 8) clues[y * w + x] = kStraight;
                } else if ((bLU | bLD | bRU | bRD) & (1 << type)) {
                    int d = 1;
                    for (; d <= 8; d += d) {
                        if (!(type & d)) continue;
                        int xx = x + dx_of(d), yy = y + dy_of(d);
                        assert(xx >= 0 && xx < w && yy >= 0 && yy < h);
                        if (!((bLR | bUD) & (1 << grid_out[yy * w + xx])))
                            break;
                    }
                    if (d > 8) clues[y * w + x] = kCorner;
                }
            }
        }

        if (!params.nosolve) {
            int ret = pearl_solve(w, h, clues, grid_out, diff, false);
            assert(ret > 0);
            if (ret != 1) continue;

            if (diff > DIFF_EASY) {
                ret = pearl_solve(w, h, clues, grid_out, diff - 1, false);
                assert(ret > 0);
                if (ret == 1) continue;
            }

            std::vector<int> straights, corners;
            for (int i = 0; i < w * h; ++i)
                if (clues[i] == kStraight) straights.push_back(i);
            for (int i = 0; i < w * h; ++i)
                if (clues[i] == kStraight) corners.push_back(i);

            int nstraightpos = static_cast<int>(straights.size());
            int ncornerpos = static_cast<int>(corners.size());
            int nstraights = nstraightpos;
            int ncorners = ncornerpos;

            rs.shuffle(std::span<int>(straights));
            rs.shuffle(std::span<int>(corners));

            while (nstraightpos > 0 || ncornerpos > 0) {
                int cluepos = 0;
                if (nstraightpos > 0 && ncornerpos > 0) {
                    if (nstraights >= ncorners)
                        cluepos = straights[--nstraightpos];
                    else
                        cluepos = straights[--ncornerpos];
                } else {
                    if (nstraightpos > 0)
                        cluepos = straights[--nstraightpos];
                    else
                        cluepos = straights[--ncornerpos];
                }

                int y = cluepos / w, x = cluepos % w;
                char clue = clues[y * w + x];
                clues[y * w + x] = 0;

                ret = pearl_solve(w, h, clues, grid_out, diff, false);
                assert(ret > 0);
                if (ret != 1) clues[y * w + x] = clue;
            }
        }

        break;
    }

    debug(("%d %dx%d loops before finished puzzle.\n", ngen, w, h));
    return ngen;
}

} // namespace

/* ----------------------------------------------------------------------
 * Completion check & helpers.
 */

bool State::dsf_update_completion(int ax, int ay, int dir, DisjointSet &dsf) const {
    int w = shared->w;
    int ac = ay * w + ax;
    if (!(lines[ac] & dir)) return true;

    int bx = ax + dx_of(dir), by = ay + dy_of(dir);
    if (!in_grid(bx, by)) return false;

    int bc = by * w + bx;
    if (!(lines[bc] & flip_dir(dir))) return false;

    dsf.merge(ac, bc);
    return true;
}

bool State::check_completion(bool mark) {
    int w = shared->w, h = shared->h;
    bool had_error = false;
    enum { COMP_NONE, COMP_LOOP, COMP_PATH, COMP_SILLY, COMP_EMPTY };

    if (mark) errors.fill(0);

    auto record_error = [&](int x, int y, int e) {
        had_error = true;
        if (mark) errors(x, y) |= static_cast<char>(e);
    };

    DisjointSet dsf(w * h);
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            if (!dsf_update_completion(x, y, R, dsf) ||
                !dsf_update_completion(x, y, D, dsf))
                return false;
        }
    }

    std::vector<int> component_state(static_cast<std::size_t>(w * h), COMP_NONE);
    for (int i = 0; i < w * h; ++i)
        if (dsf.canonify(i) == i)
            component_state[i] = COMP_LOOP;

    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            int type = lines(x, y);
            int degree = count_bits(type);
            int comp = dsf.canonify(y * w + x);
            if (degree > 2) {
                record_error(x, y, type);
                component_state[comp] = COMP_SILLY;
            } else if (degree == 0) {
                component_state[comp] = COMP_EMPTY;
            } else if (degree == 1) {
                if (component_state[comp] != COMP_SILLY)
                    component_state[comp] = COMP_PATH;
            }
        }
    }

    int nsilly = 0, nloop = 0, npath = 0, total_pathsize = 0;
    int largest_comp = -1, largest_size = -1;
    for (int i = 0; i < w * h; ++i) {
        if (component_state[i] == COMP_SILLY) {
            ++nsilly;
        } else if (component_state[i] == COMP_PATH) {
            total_pathsize += dsf.component_size(i);
            npath = 1;
        } else if (component_state[i] == COMP_LOOP) {
            ++nloop;
            int this_size = dsf.component_size(i);
            if (this_size > largest_size) {
                largest_comp = i;
                largest_size = this_size;
            }
        }
    }
    if (largest_size < total_pathsize) {
        largest_comp = -1;
        largest_size = total_pathsize;
    }

    if (nloop > 0 && nloop + npath > 1) {
        for (int i = 0; i < w * h; ++i) {
            int comp = dsf.canonify(i);
            if ((component_state[comp] == COMP_PATH && -1 != largest_comp) ||
                (component_state[comp] == COMP_LOOP && comp != largest_comp))
                record_error(i % w, i / w, lines[i]);
        }
    }

    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            int type = lines(x, y);
            char clue = shared->clues(x, y);
            if (clue == kCorner) {
                if ((bLR | bUD) & (1 << type))
                    record_error(x, y, kErrorClue);
                for (int d = 1; d <= 8; d += d) {
                    if (!(type & d)) continue;
                    int xx = x + dx_of(d), yy = y + dy_of(d);
                    if (!in_grid(xx, yy)) {
                        record_error(x, y, d);
                    } else if ((bLU | bLD | bRU | bRD) & (1 << lines(xx, yy))) {
                        record_error(x, y, kErrorClue);
                    }
                }
            } else if (clue == kStraight) {
                if ((bLU | bLD | bRU | bRD) & (1 << type))
                    record_error(x, y, kErrorClue);
                int straights_touched = 0;
                for (int d = 1; d <= 8; d += d) {
                    if (!(type & d)) continue;
                    int xx = x + dx_of(d), yy = y + dy_of(d);
                    if (!in_grid(xx, yy)) {
                        record_error(x, y, d);
                    } else if ((bLR | bUD) & (1 << lines(xx, yy))) {
                        ++straights_touched;
                    }
                }
                if (straights_touched >= 2 && count_bits(type) >= 2)
                    record_error(x, y, kErrorClue);
            }
        }
    }

    if (nloop == 1 && nsilly == 0 && npath == 0) {
        for (int x = 0; x < w; ++x) {
            for (int y = 0; y < h; ++y) {
                if (lines(x, y) == kBlank && shared->clues(x, y) != kNoClue)
                    record_error(x, y, kErrorClue);
            }
        }
        if (!had_error)
            completed = true;
    }

    return true;
}

std::string State::solve_for_diff(const Grid2D<char> &old_lines,
                                  const Grid2D<char> &new_lines) const {
    int w = shared->w, h = shared->h;
    std::string move = "S";
    for (int i = 0; i < w * h; ++i) {
        if (old_lines[i] != new_lines[i]) {
            move += ";R" + std::to_string(static_cast<int>(new_lines[i])) + "," +
                    std::to_string(i % w) + "," + std::to_string(i / w);
        }
    }
    return move;
}

namespace {

void legacy_prefs_override(UI &ui_out) {
    static bool initialised = false;
    static int gui_style = -1;
    if (!initialised) {
        initialised = true;
        switch (getenv_bool("PEARL_GUI_LOOPY", -1)) {
            case 0: gui_style = GUI_MASYU; break;
            case 1: gui_style = GUI_LOOPY; break;
        }
    }
    if (gui_style != -1)
        ui_out.gui_style = static_cast<GuiStyle>(gui_style);
}

} // namespace

void State::interpret_ui_drag(const UI &ui,
                              bool &clearing, int i, int &sx, int &sy,
                              int &dx, int &dy, int &dir,
                              int &oldstate, int &newstate) const {
    int w = shared->w;
    int sp = ui.dragcoords[i], dp = ui.dragcoords[i + 1];
    sy = sp / w;
    sx = sp % w;
    dy = dp / w;
    dx = dp % w;
    dir = (dy > sy ? D : dy < sy ? U : dx > sx ? R : L);
    oldstate = lines[sp] & dir;
    if (oldstate) {
        newstate = clearing ? 0 : dir;
    } else {
        newstate = dir;
        clearing = false;
    }
}

void State::update_ui_drag(UI &ui, int gx, int gy) const {
    int w = shared->w;
    if (!in_grid(gx, gy) || ui.ndragcoords < 0) return;

    int pos = gy * w + gx;
    int lastpos = ui.dragcoords[ui.ndragcoords > 0 ? ui.ndragcoords - 1 : 0];
    if (pos == lastpos) return;

    if (ui.ndragcoords == 0)
        ui.ndragcoords = 1;

    for (int i = 1; i < ui.ndragcoords; ++i) {
        if (pos == ui.dragcoords[i]) {
            ui.ndragcoords = i + 1;
            return;
        }
    }

    if (pos == ui.dragcoords[0]) {
        ui.dragcoords[ui.ndragcoords] = pos;
        bool clearing = true;
        int cur_lines = lines[pos] & (L | R | U | D);
        for (int i = 0; i < ui.ndragcoords; ++i) {
            int sx = 0, sy = 0, dx = 0, dy = 0, dir = 0, oldstate = 0, newstate = 0;
            interpret_ui_drag(ui, clearing, i, sx, sy, dx, dy, dir, oldstate, newstate);
            if (sx == gx && sy == gy)
                cur_lines ^= (oldstate ^ newstate);
            if (dx == gx && dy == gy)
                cur_lines ^= (flip_dir(oldstate) ^ flip_dir(newstate));
        }
        if (count_bits(cur_lines) > 2) {
            ui.ndragcoords = 1;
            return;
        }
    }

    int oy = ui.dragcoords[ui.ndragcoords - 1] / w;
    int ox = ui.dragcoords[ui.ndragcoords - 1] % w;
    if (ox == gx || oy == gy) {
        int dx = (gx < ox ? -1 : gx > ox ? +1 : 0);
        int dy = (gy < oy ? -1 : gy > oy ? +1 : 0);
        int dir = (dy > 0 ? D : dy < 0 ? U : dx > 0 ? R : L);
        while (ox != gx || oy != gy) {
            if (marks(ox, oy) & dir) break;
            ox += dx;
            oy += dy;
            ui.dragcoords[ui.ndragcoords++] = oy * w + ox;
        }
    }
}

MoveResult State::mark_in_direction(int x, int y, int dir, bool primary) const {
    int x2 = x + dx_of(dir), y2 = y + dy_of(dir);
    int dir2 = flip_dir(dir);
    char ch = primary ? 'F' : 'M';

    if (!in_grid(x, y) || !in_grid(x2, y2))
        return MoveResult::ui_update();

    const auto &other = primary ? marks : lines;
    if ((other(x, y) & dir) || (other(x2, y2) & dir2))
        return MoveResult::ui_update();

    return MoveResult::move(
        std::string(1, ch) + std::to_string(dir) + "," + std::to_string(x) + "," + std::to_string(y) +
        ";" + std::string(1, ch) + std::to_string(dir2) + "," + std::to_string(x2) + "," + std::to_string(y2));
}

namespace {

void draw_lines_specific(Drawing dr, const DrawState &ds, const UI *ui,
                         int x, int y, unsigned int lflags, unsigned int shift, int c) {
    int ox = ds.coord(x, ui), oy = ds.coord(y, ui);
    int t2 = ds.halfsz, t16 = ds.halfsz / 4;
    int cx = ox + t2, cy = oy + t2;

    for (int d = 1; d < 16; d *= 2) {
        int xoff = t2 * dx_of(d), yoff = t2 * dy_of(d);
        int xnudge = std::abs(t16 * dx_of(cw_dir(d)));
        int ynudge = std::abs(t16 * dy_of(cw_dir(d)));

        if ((lflags >> shift) & static_cast<unsigned int>(d)) {
            int lx = cx + ((xoff < 0) ? xoff : 0) - xnudge;
            int ly = cy + ((yoff < 0) ? yoff : 0) - ynudge;

            if (c == COL_DRAGOFF && !(lflags & static_cast<unsigned int>(d))) continue;
            if (c == COL_DRAGON && (lflags & static_cast<unsigned int>(d))) continue;

            dr.rect(lx, ly, std::abs(xoff) + 2 * xnudge + 1, std::abs(yoff) + 2 * ynudge + 1, c);
            dr.rect(cx - t16, cy - t16, 2 * t16 + 1, 2 * t16 + 1, c);
        }
    }
}

void draw_square(Drawing dr, const DrawState &ds, const UI *ui,
                 int x, int y, unsigned int lflags, char clue) {
    int ts = ds.tile_size();
    int ox = ds.coord(x, ui), oy = ds.coord(y, ui);
    int t2 = ds.halfsz, t16 = ds.halfsz / 4;
    int cx = ox + t2, cy = oy + t2;

    {
        auto clip_guard = dr.scoped_clip(ox, oy, ts, ts);
        dr.rect(ox, oy, ts, ts,
                (lflags & DS_CURSOR) ? COL_CURSOR_BACKGROUND : COL_BACKGROUND);

        if (ui->gui_style == GUI_LOOPY) {
            dr.circle(cx, cy, t16, COL_GRID, COL_GRID);
        } else {
            dr.line(ox, oy, ds.coord(x + 1, ui), oy, COL_GRID);
            dr.line(ox, oy, ox, ds.coord(y + 1, ui), COL_GRID);
        }

        for (int d = 1; d < 16; d *= 2) {
            int xoff = t2 * dx_of(d), yoff = t2 * dy_of(d);
            if ((x == 0 && d == L) || (y == 0 && d == U) ||
                (x == ds.w - 1 && d == R) || (y == ds.h - 1 && d == D))
                continue;

            if ((lflags >> DS_MSHIFT) & static_cast<unsigned int>(d)) {
                int mx = cx + xoff, my = cy + yoff, msz = t16;
                dr.line(mx - msz, my - msz, mx + msz, my + msz, COL_BLACK);
                dr.line(mx - msz, my + msz, mx + msz, my - msz, COL_BLACK);
            } else if (ui->gui_style == GUI_LOOPY) {
                dr.line(cx, cy, cx + xoff, cy + yoff, COL_GRID);
            }
        }

        draw_lines_specific(dr, ds, ui, x, y, lflags, 0,
                            (lflags & DS_FLASH) ? COL_FLASH : COL_BLACK);
        draw_lines_specific(dr, ds, ui, x, y, lflags, DS_ESHIFT, COL_ERROR);
        draw_lines_specific(dr, ds, ui, x, y, lflags, DS_DSHIFT, COL_DRAGOFF);
        draw_lines_specific(dr, ds, ui, x, y, lflags, DS_DSHIFT, COL_DRAGON);

        if (clue != kNoClue) {
            int c = (lflags & DS_FLASH) ? COL_FLASH :
                    (clue == kStraight) ? COL_WHITE : COL_BLACK;
            if (lflags & DS_ERROR_CLUE)
                dr.circle(cx, cy, ts * 3 / 8, COL_ERROR, COL_ERROR);
            dr.circle(cx, cy, ts / 4, c, COL_BLACK);
        }
    }
    dr.update(ox, oy, ts, ts);
}

} // namespace

class PearlGame final : public Game {
public:
    const char *name() const override { return "Pearl"; }
    const char *winhelp_topic() const override { return "games.pearl"; }
    const char *htmlhelp_topic() const override { return "pearl"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_prefs() const override { return true; }
    bool can_print() const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        const auto &pr = kPresets[kDefaultPreset];
        return std::make_unique<Params>(pr.w, pr.h, pr.difficulty, false);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &pr : kPresets) {
            std::string title = std::to_string(pr.w) + "x" + std::to_string(pr.h) +
                                " " + kDiffNames[pr.difficulty];
            out.push_back({std::move(title),
                           std::make_unique<Params>(pr.w, pr.h, pr.difficulty, false)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string buf(sv);
        const char *s = buf.c_str();
        ret.w = ret.h = std::atoi(s);
        while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        if (*s == 'x') {
            ++s;
            ret.h = std::atoi(s);
            while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        }
        ret.difficulty = DIFF_EASY;
        if (*s == 'd') {
            ++s;
            for (int i = 0; i < DIFFCOUNT; ++i)
                if (*s == kDiffChars[i]) ret.difficulty = i;
            if (*s) ++s;
        }
        ret.nosolve = false;
        if (*s == 'n') {
            ret.nosolve = true;
            ++s;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string out = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (full) {
            out.push_back('d');
            out.push_back(kDiffChars[p.difficulty]);
            if (p.nosolve) out.push_back('n');
        }
        return out;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::choices("Difficulty", kDiffConfig, p.difficulty),
            ConfigField::boolean("Allow unsoluble", p.nosolve),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[2].selected,
            cfg[3].bval);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 5) return "Width must be at least five";
        if (p.h < 5) return "Height must be at least five";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";
        if (p.difficulty < 0 || p.difficulty >= DIFFCOUNT)
            return "Unknown difficulty level";
        if (p.difficulty >= DIFF_TRICKY && p.w + p.h < 11)
            return "Width or height must be at least six for Tricky";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int sz = p.w * p.h;
        std::vector<char> grid_out(static_cast<std::size_t>(sz), 0);
        std::vector<char> clues(static_cast<std::size_t>(sz), 0);

        new_clues(p, rs, clues.data(), grid_out.data());

        std::string desc;
        desc.reserve(static_cast<std::size_t>(sz));
        for (int i = 0; i < sz; ++i) {
            if (clues[i] == kNoClue && !desc.empty() &&
                desc.back() >= 'a' && desc.back() < 'z') {
                desc.back()++;
            } else if (clues[i] == kNoClue) {
                desc.push_back('a');
            } else if (clues[i] == kCorner) {
                desc.push_back('B');
            } else if (clues[i] == kStraight) {
                desc.push_back('W');
            }
        }

        std::string aux_str(static_cast<std::size_t>(sz), '0');
        for (int i = 0; i < sz; ++i)
            aux_str[i] = static_cast<char>(grid_out[i] < 10 ? (grid_out[i] + '0')
                                                            : (grid_out[i] + 'A' - 10));
        aux = std::move(aux_str);
        return desc;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        const int totalsize = p.w * p.h;
        int sizesofar = 0;
        for (char c : desc) {
            if (c >= 'a' && c <= 'z')
                sizesofar += c - 'a' + 1;
            else if (c == 'B' || c == 'W')
                ++sizesofar;
            else
                return "unrecognised character in string";
        }
        if (sizesofar > totalsize) return "string too long";
        if (sizesofar < totalsize) return "string too short";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto sh = std::make_shared<SharedState>();
        sh->w = p.w;
        sh->h = p.h;
        sh->sz = p.w * p.h;
        sh->clues.resize(p.w, p.h, kNoClue);

        int j = 0;
        for (char c : desc) {
            assert(j < sh->sz);
            if (c >= 'a' && c <= 'z') {
                int n = c - 'a' + 1;
                assert(j + n <= sh->sz);
                while (n-- > 0) sh->clues[j++] = kNoClue;
            } else if (c == 'B') {
                sh->clues[j++] = kCorner;
            } else if (c == 'W') {
                sh->clues[j++] = kStraight;
            }
        }

        auto st = std::make_unique<State>();
        st->shared = std::move(sh);
        st->lines.resize(p.w, p.h, kBlank);
        st->errors.resize(p.w, p.h, kBlank);
        st->marks.resize(p.w, p.h, kBlank);
        return st;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &curr_gs,
                                     const char *aux, const char **error) const override {
        const auto &orig = static_cast<const State &>(orig_gs);
        const auto &curr = static_cast<const State &>(curr_gs);
        State solved = orig;
        int sz = orig.shared->sz;
        int ret = 0;

        if (aux) {
            for (int i = 0; i < sz; ++i) {
                if (aux[i] >= '0' && aux[i] <= '9')
                    solved.lines[i] = static_cast<char>(aux[i] - '0');
                else if (aux[i] >= 'A' && aux[i] <= 'F')
                    solved.lines[i] = static_cast<char>(aux[i] - 'A' + 10);
                else {
                    if (error) *error = "invalid char in aux";
                    return std::nullopt;
                }
            }
            ret = 1;
        } else {
            ret = pearl_solve(curr.shared->w, curr.shared->h,
                              curr.shared->clues.data(), solved.lines.data(),
                              DIFFCOUNT, false);
            if (ret < 1)
                ret = pearl_solve(orig.shared->w, orig.shared->h,
                                  orig.shared->clues.data(), solved.lines.data(),
                                  DIFFCOUNT, false);
        }

        if (ret < 1) {
            if (error) *error = "Unable to find solution";
            return std::nullopt;
        }
        return solved.solve_for_diff(curr.lines, solved.lines);
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.shared->w, h = st.shared->h;
        constexpr int cw = 4, ch = 2;
        int gw = cw * (w - 1) + 2, gh = ch * (h - 1) + 1;
        std::string board(static_cast<std::size_t>(gw * gh), ' ');

        for (int r = 0; r < h; ++r) {
            for (int c = 0; c < w; ++c) {
                int i = r * w + c;
                int cell = r * ch * gw + c * cw;
                board[cell] = "+BW"[static_cast<unsigned char>(st.shared->clues[i])];
                if (c < w - 1 && ((st.lines[i] & R) || (st.lines[i + 1] & L)))
                    std::fill_n(board.begin() + cell + 1, cw - 1, '-');
                if (r < h - 1 && ((st.lines[i] & D) || (st.lines[i + w] & U)))
                    for (int j = 1; j < ch; ++j) board[cell + j * gw] = '|';
                if (c < w - 1 && ((st.marks[i] & R) || (st.marks[i + 1] & L)))
                    board[cell + cw / 2] = 'x';
                if (r < h - 1 && ((st.marks[i] & D) || (st.marks[i + w] & U)))
                    board[cell + (ch / 2) * gw] = 'x';
            }
            for (int j = 0; j < (r == h - 1 ? 1 : ch); ++j)
                board[r * ch * gw + (gw - 1) + j * gw] = '\n';
        }
        return board;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ui = std::make_unique<UI>();
        ui->dragcoords.resize(static_cast<std::size_t>(st.shared->sz + 1), 0);
        ui->cursor_active = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        ui->gui_style = GUI_MASYU;
        legacy_prefs_override(*ui);
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        auto &ui = static_cast<UI &>(gui);
        return {
            ConfigField::choices("Puzzle appearance", ":Traditional:Loopy-style",
                                 static_cast<int>(ui.gui_style),
                                 "appearance", ":traditional:loopy"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        static_cast<UI &>(gui).gui_style = static_cast<GuiStyle>(cfg[0].selected);
    }

    const char *current_key_label(const GameUI &gui, const GameState &, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        if (IS_CURSOR_SELECT(button) && ui.cursor_active) {
            if (button == CURSOR_SELECT)
                return (ui.ndragcoords == -1) ? "Start" : "Stop";
            if (button == CURSOR_SELECT2 && ui.ndragcoords >= 0)
                return "Cancel";
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int w = st.shared->w, h = st.shared->h;
        int gx = ds.from_coord(x, &ui), gy = ds.from_coord(y, &ui);
        bool release = false;

        bool shift = (button & MOD_SHFT) != 0;
        bool control = (button & MOD_CTRL) != 0;
        button = STRIP_BUTTON_MODIFIERS(button);

        if (IS_MOUSE_DOWN(button)) {
            ui.cursor_active = false;
            if (!st.in_grid(gx, gy)) {
                ui.ndragcoords = -1;
                return MoveResult::ui_update();
            }
            ui.clickx = x;
            ui.clicky = y;
            ui.dragcoords[0] = gy * w + gx;
            ui.ndragcoords = 0;
            return MoveResult::ui_update();
        }

        if (button == LEFT_DRAG && ui.ndragcoords >= 0) {
            st.update_ui_drag(ui, gx, gy);
            return MoveResult::ui_update();
        }

        if (IS_MOUSE_RELEASE(button)) release = true;

        if (IS_CURSOR_MOVE(button)) {
            if (!ui.cursor_active) {
                ui.cursor_active = true;
            } else if (control || shift) {
                if (ui.ndragcoords > 0) return MoveResult::no_effect();
                ui.ndragcoords = -1;
                MoveResult move = st.mark_in_direction(ui.curx, ui.cury,
                                                       key_direction(button), control);
                if (control && !shift && move.kind == MoveResult::Kind::Move)
                    move_cursor(button, &ui.curx, &ui.cury, w, h, false, nullptr);
                return move;
            } else {
                move_cursor(button, &ui.curx, &ui.cury, w, h, false, nullptr);
                if (ui.ndragcoords >= 0)
                    st.update_ui_drag(ui, ui.curx, ui.cury);
            }
            return MoveResult::ui_update();
        }

        if (IS_CURSOR_SELECT(button)) {
            if (!ui.cursor_active) {
                ui.cursor_active = true;
                return MoveResult::ui_update();
            } else if (button == CURSOR_SELECT) {
                if (ui.ndragcoords == -1) {
                    ui.ndragcoords = 0;
                    ui.dragcoords[0] = ui.cury * w + ui.curx;
                    ui.clickx = ds.centered_coord(ui.curx, &ui);
                    ui.clicky = ds.centered_coord(ui.cury, &ui);
                    return MoveResult::ui_update();
                } else {
                    release = true;
                }
            } else if (button == CURSOR_SELECT2) {
                if (ui.ndragcoords >= 0) {
                    ui.ndragcoords = -1;
                    return MoveResult::ui_update();
                }
                return MoveResult::no_effect();
            }
        }

        if (button == 27 || button == '\b') {
            if (ui.ndragcoords >= 0) {
                ui.ndragcoords = -1;
                return MoveResult::ui_update();
            }
            return MoveResult::no_effect();
        }

        if (release) {
            if (ui.ndragcoords > 0) {
                std::string buf;
                bool clearing = true;
                for (int i = 0; i < ui.ndragcoords - 1; ++i) {
                    int sx = 0, sy = 0, dx = 0, dy = 0, dir = 0, oldstate = 0, newstate = 0;
                    st.interpret_ui_drag(ui, clearing, i, sx, sy, dx, dy, dir, oldstate, newstate);
                    if (oldstate != newstate) {
                        if (!buf.empty()) buf.push_back(';');
                        buf += "F" + std::to_string(dir) + "," + std::to_string(sx) + "," +
                               std::to_string(sy) + ";F" + std::to_string(flip_dir(dir)) + "," +
                               std::to_string(dx) + "," + std::to_string(dy);
                    }
                }
                ui.ndragcoords = -1;
                return buf.empty() ? MoveResult::ui_update() : MoveResult::move(std::move(buf));
            } else if (ui.ndragcoords == 0) {
                ui.ndragcoords = -1;
                x = ui.clickx;
                y = ui.clicky;
                gx = ds.from_coord(x, &ui);
                gy = ds.from_coord(y, &ui);
                int cx = ds.centered_coord(gx, &ui);
                int cy = ds.centered_coord(gy, &ui);

                if (!st.in_grid(gx, gy)) return MoveResult::ui_update();
                if (std::max(std::abs(x - cx), std::abs(y - cy)) < ds.tile_size() / 4)
                    return MoveResult::ui_update();

                int direction = (std::abs(x - cx) < std::abs(y - cy))
                    ? ((y < cy) ? U : D)
                    : ((x < cx) ? L : R);
                return st.mark_in_direction(gx, gy, direction, button == LEFT_RELEASE);
            }
        }

        if (button == 'H' || button == 'h')
            return MoveResult::move("H");

        return MoveResult::unused();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move_sv) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ret = std::make_unique<State>(st);
        std::string mstr(move_sv);
        const char *move = mstr.c_str();
        int w = st.shared->w, h = st.shared->h;

        debug(("move: %s\n", move));

        while (*move) {
            char c = *move;
            if (c == 'S') {
                ret->used_solve = true;
                ++move;
            } else if (c == 'L' || c == 'N' || c == 'R' || c == 'F' || c == 'M') {
                ++move;
                int l = 0, x = 0, y = 0, n = 0;
                if (std::sscanf(move, "%d,%d,%d%n", &l, &x, &y, &n) != 3) return nullptr;
                if (!st.in_grid(x, y) || l < 0 || l > 15) return nullptr;

                char mask = static_cast<char>(l);
                if (c == 'L') ret->lines(x, y) |= mask;
                else if (c == 'N') ret->lines(x, y) &= static_cast<char>(~mask);
                else if (c == 'R') {
                    ret->lines(x, y) = mask;
                    ret->marks(x, y) &= static_cast<char>(~mask);
                } else if (c == 'F') ret->lines(x, y) ^= mask;
                else if (c == 'M') ret->marks(x, y) ^= mask;

                if ((ret->lines(x, y) & mask) && (ret->marks(x, y) & mask))
                    return nullptr;

                move += n;
            } else if (std::string_view(move) == "H") {
                pearl_solve(w, h, ret->shared->clues.data(), ret->lines.data(), DIFFCOUNT, true);
                for (int i = 0; i < w * h; ++i)
                    ret->marks[i] &= static_cast<char>(~ret->lines[i]);
                ++move;
            } else {
                return nullptr;
            }

            if (*move == ';') ++move;
            else if (*move) return nullptr;
        }

        if (!ret->check_completion(true)) return nullptr;
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *gui, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        const auto *ui = static_cast<const UI *>(gui);
        DrawState ds;
        ds.halfsz = (tilesize - 1) / 2;
        int ts = ds.tile_size();
        int b = ds.border(ui);
        x = p.w * ts + 2 * b;
        y = p.h * ts + 2 * b;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).halfsz = (tilesize - 1) / 2;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);
        ret[COL_BLACK]   = {0.0f, 0.0f, 0.0f};
        ret[COL_WHITE]   = {1.0f, 1.0f, 1.0f};
        ret[COL_GRID]    = {0.4f, 0.4f, 0.4f};
        ret[COL_ERROR]   = {1.0f, 0.0f, 0.0f};
        ret[COL_DRAGON]  = {0.0f, 0.0f, 1.0f};
        ret[COL_DRAGOFF] = {0.8f, 0.8f, 1.0f};
        ret[COL_FLASH]   = {1.0f, 1.0f, 1.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = st.shared->w;
        ds->h = st.shared->h;
        ds->sz = st.shared->sz;
        ds->lflags.resize(ds->w, ds->h, 0);
        ds->draglines.resize(ds->w, ds->h, 0);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(gs);
        const auto *ui = static_cast<const UI *>(gui);
        int w = st.shared->w, h = st.shared->h;
        bool force = false;

        if (!ds.started) {
            int ts = ds.tile_size();
            int b = ds.border(ui);
            int bw = ds.border_width();
            if (ui->gui_style == GUI_MASYU) {
                dr.rect(b - bw, b - bw, w * ts + 2 * bw + 1, h * ts + 2 * bw + 1, COL_GRID);
            }
            dr.update(0, 0, w * ts + 2 * b, h * ts + 2 * b);
            ds.started = true;
            force = true;
        }

        unsigned int flashing = 0;
        if (flashtime > 0.0f &&
            (flashtime <= kFlashTime / 3.0f || flashtime >= kFlashTime * 2.0f / 3.0f))
            flashing = DS_FLASH;

        ds.draglines.fill(0);
        if (ui->ndragcoords > 0) {
            bool clearing = true;
            for (int i = 0; i < ui->ndragcoords - 1; ++i) {
                int sx = 0, sy = 0, dx = 0, dy = 0, dir = 0, oldstate = 0, newstate = 0;
                st.interpret_ui_drag(*ui, clearing, i, sx, sy, dx, dy, dir, oldstate, newstate);
                ds.draglines(sx, sy) ^= static_cast<char>(oldstate ^ newstate);
                ds.draglines(dx, dy) ^= static_cast<char>(flip_dir(oldstate) ^ flip_dir(newstate));
            }
        }

        for (int x = 0; x < w; ++x) {
            for (int y = 0; y < h; ++y) {
                unsigned int f = static_cast<unsigned int>(static_cast<unsigned char>(st.lines(x, y)));
                unsigned int eline = static_cast<unsigned int>(st.errors(x, y) & (R | U | L | D));
                f |= eline << DS_ESHIFT;
                f |= static_cast<unsigned int>(static_cast<unsigned char>(ds.draglines(x, y))) << DS_DSHIFT;
                f |= static_cast<unsigned int>(static_cast<unsigned char>(st.marks(x, y))) << DS_MSHIFT;
                if (st.errors(x, y) & kErrorClue) f |= DS_ERROR_CLUE;
                f |= flashing;
                if (ui->cursor_active && x == ui->curx && y == ui->cury) f |= DS_CURSOR;

                if (f != ds.lflags(x, y) || force) {
                    ds.lflags(x, y) = f;
                    draw_square(dr, ds, ui, x, y, f, st.shared->clues(x, y));
                }
            }
        }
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
        if (ui.cursor_active) {
            *x = ds.coord(ui.curx, &ui);
            *y = ds.coord(ui.cury, &ui);
            *w = *h = ds.tile_size();
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *gui, float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 600, gui, pw, ph);
        *x = static_cast<float>(pw) / 100.0f;
        *y = static_cast<float>(ph) / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *gui, int tilesize) const override {
        const auto &st = static_cast<const State &>(gs);
        const auto *ui = static_cast<const UI *>(gui);
        int w = st.shared->w, h = st.shared->h;
        int black = dr.print_mono_colour( 0);
        int white = dr.print_mono_colour( 1);

        DrawState ds;
        ds.w = w;
        ds.h = h;
        ds.sz = st.shared->sz;
        ds.halfsz = (tilesize - 1) / 2;
        int ts = ds.tile_size();

        if (ui->gui_style == GUI_MASYU) {
            for (int x = 0; x <= w; ++x)
                dr.line(ds.coord(x, ui), ds.coord(0, ui), ds.coord(x, ui), ds.coord(h, ui), black);
            for (int y = 0; y <= h; ++y)
                dr.line(ds.coord(0, ui), ds.coord(y, ui), ds.coord(w, ui), ds.coord(y, ui), black);
        } else {
            dr.print_line_width( ts / 40);
            dr.print_line_dotted( true);
            for (int x = 0; x < w; ++x) {
                for (int y = 0; y < h; ++y) {
                    int cx = ds.coord(x, ui) + ds.halfsz;
                    int cy = ds.coord(y, ui) + ds.halfsz;
                    dr.circle(cx, cy, tilesize / 10, black, black);
                    if (x + 1 < w)
                        dr.line(cx + tilesize / 5, cy, cx + tilesize - tilesize / 5, cy, black);
                    if (y + 1 < h)
                        dr.line(cx, cy + tilesize / 5, cx, cy + tilesize - tilesize / 5, black);
                }
            }
            dr.print_line_dotted( false);
        }

        for (int x = 0; x < w; ++x) {
            for (int y = 0; y < h; ++y) {
                int cx = ds.coord(x, ui) + ds.halfsz;
                int cy = ds.coord(y, ui) + ds.halfsz;
                char clue = st.shared->clues(x, y);

                draw_lines_specific(dr, ds, ui, x, y,
                                    static_cast<unsigned int>(static_cast<unsigned char>(st.lines(x, y))),
                                    0, black);
                if (clue != kNoClue) {
                    int c = (clue == kCorner) ? black : white;
                    dr.circle(cx, cy, ts / 4, c, black);
                }
            }
        }
    }
};

} // namespace puzzles::pearl_game

PUZZLES_REGISTER_GAME(pearl, puzzles::pearl_game::PearlGame)

#ifdef STANDALONE_SOAK_TEST

#include <ctime>

namespace {

const char *quis = nullptr;

void usage(FILE *out) {
    std::fprintf(out, "usage: %s <params>\n", quis);
}

void pnum(int n, int ntot, const char *desc) {
    std::printf("%2.1f%% (%d) %s", static_cast<double>(n) * 100.0 / static_cast<double>(ntot), n, desc);
}

void start_soak(puzzles::pearl_game::Params &p, puzzles::Random rs, int nsecs) {
    using namespace puzzles::pearl_game;
    std::time_t tt_start = std::time(nullptr);
    std::time_t tt_last = tt_start;
    int n = 0, nsolved = 0, nimpossible = 0;

    std::printf("Soak-testing a %dx%d grid (any difficulty)", p.w, p.h);
    if (nsecs > 0) std::printf(" for %d seconds", nsecs);
    std::printf(".\n");

    p.nosolve = true;
    std::vector<char> grid_out(static_cast<std::size_t>(p.w * p.h));
    std::vector<char> clues(static_cast<std::size_t>(p.w * p.h));

    while (true) {
        n += new_clues(p, rs, clues.data(), grid_out.data());
        int ret = pearl_solve(p.w, p.h, clues.data(), grid_out.data(), DIFF_TRICKY, false);
        if (ret <= 0) ++nimpossible;
        if (ret == 1) ++nsolved;

        std::time_t tt_now = std::time(nullptr);
        if (tt_now > tt_last) {
            tt_last = tt_now;
            double elapsed = static_cast<double>(tt_now - tt_start);
            std::printf("%d total, %3.1f/s, ", n, static_cast<double>(n) / elapsed);
            pnum(nsolved, n, "solved");
            std::printf(", %3.1f/s", static_cast<double>(nsolved) / elapsed);
            if (nimpossible > 0) pnum(nimpossible, n, "impossible");
            std::printf("\n");
        }
        if (nsecs > 0 && (tt_now - tt_start) > nsecs) {
            std::printf("\n");
            break;
        }
    }
}

} // namespace

int main(int argc, char *argv[]) {
    using namespace puzzles::pearl_game;
    PearlGame game;
    std::time_t seed = std::time(nullptr);
    char *id = nullptr;

    std::setvbuf(stdout, nullptr, _IONBF, 0);
    quis = argv[0];

    while (--argc > 0) {
        char *arg = *++argv;
        if (std::string_view(arg) == "-e" || std::string_view(arg) == "--seed") {
            seed = std::atoi(*++argv);
            --argc;
        } else if (*arg == '-') {
            std::fprintf(stderr, "%s: unrecognised option `%s'\n", argv[0], arg);
            usage(stderr);
            return 1;
        } else {
            id = arg;
        }
    }

    puzzles::RandomState rs(reinterpret_cast<const char *>(&seed), sizeof(std::time_t));
    auto gp = game.default_params();
    auto &p = static_cast<Params &>(*gp);

    if (id) {
        if (std::strchr(id, ':')) {
            std::fprintf(stderr, "soak takes params only.\n");
        } else {
            game.decode_params(p, id);
            if (const char *err = game.validate_params(p, true)) {
                std::fprintf(stderr, "%s: %s", argv[0], err);
            } else {
                start_soak(p, puzzles::Random(rs), 0);
            }
        }
    } else {
        for (int i = 5; i <= 12; ++i) {
            p.w = p.h = i;
            start_soak(p, puzzles::Random(rs), 5);
        }
    }

    return 0;
}

#endif /* STANDALONE_SOAK_TEST */

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::pearl_game;
    PearlGame game;
    char *id = nullptr;
    bool grade = false;
    bool really_show_working = false;

    while (--argc > 0) {
        char *arg = *++argv;
        if (std::string_view(arg) == "-v") {
            really_show_working = true;
        } else if (std::string_view(arg) == "-g") {
            grade = true;
        } else if (*arg == '-') {
            std::fprintf(stderr, "%s: unrecognised option `%s'\n", argv[0], arg);
            return 1;
        } else {
            id = arg;
        }
    }

    if (!id) {
        std::fprintf(stderr, "usage: %s [-g | -v] <game_id>\n", argv[0]);
        return 1;
    }

    char *desc = std::strchr(id, ':');
    if (!desc) {
        std::fprintf(stderr, "%s: game id expects a colon in it\n", argv[0]);
        return 1;
    }
    *desc++ = '\0';

    auto gp = game.default_params();
    auto &p = static_cast<Params &>(*gp);
    game.decode_params(p, id);
    if (const char *err = game.validate_desc(p, desc)) {
        std::fprintf(stderr, "%s: %s\n", argv[0], err);
        return 1;
    }

    auto gs = game.new_game(nullptr, p, desc);
    auto &s = static_cast<State &>(*gs);

    int ret = -1;
    int diff = 0;
    solver_show_working = false;
    for (diff = 0; diff < DIFFCOUNT; ++diff) {
        s.clear_solution();
        ret = pearl_solve(p.w, p.h, s.shared->clues.data(), s.lines.data(), diff, false);
        if (ret < 2) break;
    }

    if (grade) {
        if (ret == 0)
            std::printf("Difficulty rating: impossible (no solution exists)\n");
        else if (diff < DIFFCOUNT)
            std::printf("Difficulty rating: %s\n", kDiffNames[ret]);
        else
            std::printf("Difficulty rating: ambiguous\n");
    } else {
        solver_show_working = really_show_working;
        s.clear_solution();
        ret = pearl_solve(p.w, p.h, s.shared->clues.data(), s.lines.data(), diff, false);
        if (ret == 0) {
            std::printf("Puzzle is inconsistent\n");
        } else if (ret == 2) {
            std::printf("Unable to find a unique solution\n");
        } else {
            std::string text = game.text_format(s);
            std::fputs(text.c_str(), stdout);
        }
    }

    return 0;
}

#endif /* STANDALONE_SOLVER */
