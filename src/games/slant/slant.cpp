/*
 * slant.cpp: Puzzle from nikoli.co.jp involving drawing a diagonal
 * line through each square of a grid.
 */

/*
 * In this puzzle you have a grid of squares, each of which must
 * contain a diagonal line; you also have clue numbers placed at
 * _points_ of that grid, which means there's a (w+1) x (h+1) array
 * of possible clue positions.
 *
 * Convention throughout this file: w and h are the dimensions of the
 * grid of squares, and W and H are the dimensions of the grid of
 * points (W == w+1, H == h+1).
 *
 * Clue arrays are W*H signed chars: 0..4, or -1 for no clue.
 * Solution arrays are w*h signed chars: +1 for '/', -1 for '\', 0 for unknown.
 */

#include "puzzles/dsf.hpp"
#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::slant_game {

constexpr int kPreferredTileSize = 32;
constexpr float kFlashTime = 0.30f;

enum Colour {
    COL_BACKGROUND,
    COL_GRID,
    COL_INK,
    COL_SLANT1,
    COL_SLANT2,
    COL_ERROR,
    COL_CURSOR,
    COL_FILLEDSQUARE,
    COL_GROUNDED,
    NCOLOURS
};

enum PrefItem {
    PREF_MOUSE_BUTTON_ORDER,
    PREF_FADE_GROUNDED,
    N_PREF_ITEMS
};

#if defined(STANDALONE_SOLVER)
#define SOLVER_DIAGNOSTICS
static bool verbose = false;
#elif defined(SOLVER_DIAGNOSTICS)
#define verbose true
#endif

enum Difficulty {
    DIFF_EASY,
    DIFF_HARD,
    DIFFCOUNT
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {"Easy", "Hard"};
constexpr std::array<char, DIFFCOUNT> kDiffChars = {'e', 'h'};
constexpr const char *kDiffConfig = ":Easy:Hard";

constexpr unsigned char ERR_VERTEX = 1;
constexpr unsigned char ERR_SQUARE = 2;

// Bit fields in DrawState::grid and DrawState::todraw
constexpr long BACKSLASH = 0x00000001L;
constexpr long FORWSLASH = 0x00000002L;
constexpr long L_T       = 0x00000004L;
constexpr long ERR_L_T   = 0x00000008L;
constexpr long L_B       = 0x00000010L;
constexpr long ERR_L_B   = 0x00000020L;
constexpr long T_L       = 0x00000040L;
constexpr long ERR_T_L   = 0x00000080L;
constexpr long T_R       = 0x00000100L;
constexpr long ERR_T_R   = 0x00000200L;
constexpr long C_TL      = 0x00000400L;
constexpr long ERR_C_TL  = 0x00000800L;
constexpr long FLASH     = 0x00001000L;
constexpr long ERRSLASH  = 0x00002000L;
constexpr long ERR_TL    = 0x00004000L;
constexpr long ERR_TR    = 0x00008000L;
constexpr long ERR_BL    = 0x00010000L;
constexpr long ERR_BR    = 0x00020000L;
constexpr long CURSOR    = 0x00040000L;
constexpr long GROUNDED  = 0x00080000L;

struct Params : Cloneable<Params, GameParams> {
    int w = 8;
    int h = 8;
    int diff = DIFF_EASY;

    Params() = default;
    Params(int w_, int h_, int diff_) : w(w_), h(h_), diff(diff_) {}
};

struct Clues {
    int w = 0;
    int h = 0;
    Grid2D<signed char> clues; // (w+1) x (h+1)
};

struct State : Cloneable<State, GameState> {
    Params p;
    std::shared_ptr<const Clues> clues;
    Grid2D<signed char> soln;     // w x h
    Grid2D<unsigned char> errors; // (w+1) x (h+1): ERR_VERTEX | ERR_SQUARE
    Grid2D<unsigned char> grounded; // w x h
    bool completed = false;
    bool used_solve = false;
};

struct UI : GameUI {
    int cur_x = 0;
    int cur_y = 0;
    bool cur_visible = false;
    bool swap_buttons = false;
    bool fade_grounded = false;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    Grid2D<long> grid;   // (w+2) x (h+2)
    Grid2D<long> todraw; // (w+2) x (h+2)

    int border() const noexcept { return tilesize; }
    int clue_radius() const noexcept { return tilesize / 3; }
    int clue_textsize() const noexcept { return tilesize / 2; }
    int coord(int c) const noexcept { return c * tilesize + border(); }
    int from_coord(int c) const noexcept { return (c - border() + tilesize) / tilesize - 1; }
};

struct SolverScratch {
    DisjointSet connected;
    std::vector<int> exits;
    std::vector<bool> border;
    DisjointSet equiv;
    std::vector<signed char> slashval;
    std::vector<unsigned char> vbitmap;
    const signed char *clues = nullptr;

    SolverScratch(int w, int h)
        : connected((w + 1) * (h + 1)),
          exits(static_cast<std::size_t>((w + 1) * (h + 1)), 0),
          border(static_cast<std::size_t>((w + 1) * (h + 1)), false),
          equiv(w * h),
          slashval(static_cast<std::size_t>(w * h), 0),
          vbitmap(static_cast<std::size_t>(w * h), 0) {}
};

namespace {

MoveResult move_result_from_c(char *r) {
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    return MoveResult::none();
}

void merge_vertices(DisjointSet &connected, SolverScratch *sc, int i, int j) {
    int exits = -1;
    bool border = false;

    if (sc) {
        i = connected.canonify(i);
        j = connected.canonify(j);
        exits = sc->exits[i] + sc->exits[j] - 2;
        border = sc->border[i] || sc->border[j];
    }

    connected.merge(i, j);

    if (sc) {
        i = connected.canonify(i);
        sc->exits[i] = exits;
        sc->border[i] = border;
    }
}

void decr_exits(SolverScratch &sc, int i) {
    if (sc.clues[i] < 0) {
        i = sc.connected.canonify(i);
        sc.exits[i]--;
    }
}

bool fill_square(int w, int h, int x, int y, int v,
                 signed char *soln, DisjointSet &connected, SolverScratch *sc) {
    int W = w + 1;
    int ci1, ci2, di1, di2;

    assert(x >= 0 && x < w && y >= 0 && y < h);

    if (soln[y * w + x] == v)
        return true;

#ifdef SOLVER_DIAGNOSTICS
    if (verbose)
        std::printf("  placing %c in %d,%d\n", v == -1 ? '\\' : '/', x, y);
#endif

    if (soln[y * w + x] != 0) {
#ifdef SOLVER_DIAGNOSTICS
        if (verbose)
            std::printf("  but there's already a %c in it!\n",
                        soln[y * w + x] == -1 ? '\\' : '/');
        return false;
#endif
    }

    if (v < 0) {
        ci1 = y * W + x;
        ci2 = (y + 1) * W + (x + 1);
        di1 = y * W + (x + 1);
        di2 = (y + 1) * W + x;
    } else {
        ci1 = y * W + (x + 1);
        ci2 = (y + 1) * W + x;
        di1 = y * W + x;
        di2 = (y + 1) * W + (x + 1);
    }

    if (connected.equivalent(ci1, ci2)) {
#ifdef SOLVER_DIAGNOSTICS
        if (verbose)
            std::printf("  but it would make a loop!\n");
        return false;
#endif
    }

    soln[y * w + x] = static_cast<signed char>(v);

    if (sc) {
        int c = sc->equiv.canonify(y * w + x);
        sc->slashval[c] = static_cast<signed char>(v);
    }

    merge_vertices(connected, sc, ci1, ci2);
    if (sc) {
        decr_exits(*sc, di1);
        decr_exits(*sc, di2);
    }
    return true;
}

bool vbitmap_clear(int w, int /*h*/, SolverScratch &sc,
                   int x, int y, int vbits, const char *reason, ...) {
    bool done_something = false;

    for (int vbit = 1; vbit <= 8; vbit <<= 1) {
        if (vbits & sc.vbitmap[y * w + x] & vbit) {
            done_something = true;
#ifdef SOLVER_DIAGNOSTICS
            if (verbose) {
                va_list ap;
                std::printf("ruling out %c shape at (%d,%d)-(%d,%d) (",
                            "!v^!>!!!<"[vbit], x, y,
                            x + ((vbit & 0x3) != 0), y + ((vbit & 0xC) != 0));
                va_start(ap, reason);
                std::vprintf(reason, ap);
                va_end(ap);
                std::printf(")\n");
            }
#else
            (void)reason;
#endif
            sc.vbitmap[y * w + x] &= static_cast<unsigned char>(~vbit);
        }
    }

    return done_something;
}

/*
 * Solver. Returns 0 for impossibility, 1 for success, 2 for
 * ambiguity or failure to converge.
 */
int slant_solve(int w, int h, const signed char *clues,
                signed char *soln, SolverScratch &sc, int difficulty) {
    int W = w + 1, H = h + 1;
    bool done_something;

    std::memset(soln, 0, static_cast<std::size_t>(w * h));
    sc.clues = clues;
    sc.connected.reinit();
    sc.equiv.reinit();
    std::fill(sc.slashval.begin(), sc.slashval.end(), 0);
    std::fill(sc.vbitmap.begin(), sc.vbitmap.end(), static_cast<unsigned char>(0xF));

    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            sc.border[y * W + x] = (y == 0 || y == H - 1 || x == 0 || x == W - 1);
            sc.exits[y * W + x] = (clues[y * W + x] < 0) ? 4 : clues[y * W + x];
        }
    }

    do {
        done_something = false;

        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                struct Neighbour { int pos, slash; };
                std::array<Neighbour, 4> neighbours{};
                int nneighbours = 0;
                int c = clues[y * W + x];
                if (c < 0)
                    continue;

                if (x > 0 && y > 0)
                    neighbours[nneighbours++] = {(y - 1) * w + (x - 1), -1};
                if (x > 0 && y < h)
                    neighbours[nneighbours++] = {y * w + (x - 1), +1};
                if (x < w && y < h)
                    neighbours[nneighbours++] = {y * w + x, -1};
                if (x < w && y > 0)
                    neighbours[nneighbours++] = {(y - 1) * w + x, +1};

                int nu = 0;
                int nl = c;
                int last = neighbours[nneighbours - 1].pos;
                int eq = (soln[last] == 0) ? sc.equiv.canonify(last) : -1;
                int meq = -1, mj1 = -1, mj2 = -1;

                for (int i = 0; i < nneighbours; ++i) {
                    int j = neighbours[i].pos;
                    int s = neighbours[i].slash;
                    if (soln[j] == 0) {
                        ++nu;
                        if (meq < 0 && difficulty > DIFF_EASY) {
                            int eq2 = sc.equiv.canonify(j);
                            if (eq == eq2 && last != j) {
                                meq = eq;
                                mj1 = last;
                                mj2 = j;
                                --nl;
                                nu -= 2;
                            } else {
                                eq = eq2;
                            }
                        }
                    } else {
                        eq = -1;
                        if (soln[j] == s)
                            --nl;
                    }
                    last = j;
                }

                if (nl < 0 || nl > nu) {
#ifdef SOLVER_DIAGNOSTICS
                    if (verbose)
                        std::printf("need %d / %d lines around clue point at %d,%d!\n",
                                    nl, nu, x, y);
#endif
                    return 0;
                }

                if (nu > 0 && (nl == 0 || nl == nu)) {
#ifdef SOLVER_DIAGNOSTICS
                    if (verbose) {
                        if (meq >= 0)
                            std::printf("partially (since %d,%d == %d,%d) ",
                                        mj1 % w, mj1 / w, mj2 % w, mj2 / w);
                        std::printf("%s around clue point at %d,%d\n",
                                    nl ? "filling" : "emptying", x, y);
                    }
#endif
                    for (int i = 0; i < nneighbours; ++i) {
                        int j = neighbours[i].pos;
                        int s = neighbours[i].slash;
                        if (soln[j] == 0 && j != mj1 && j != mj2) {
                            if (!fill_square(w, h, j % w, j / w, (nl ? s : -s),
                                             soln, sc.connected, &sc))
                                return 0;
                        }
                    }
                    done_something = true;
                } else if (nu == 2 && nl == 1 && difficulty > DIFF_EASY) {
                    last = -1;
                    int i = 0;
                    for (; i < nneighbours; ++i) {
                        int j = neighbours[i].pos;
                        if (soln[j] == 0 && j != mj1 && j != mj2) {
                            if (last < 0)
                                last = i;
                            else if (last == i - 1 || (last == 0 && i == 3))
                                break;
                        }
                    }
                    if (i < nneighbours) {
                        assert(last >= 0);
#ifdef SOLVER_DIAGNOSTICS
                        if (verbose && meq >= 0)
                            std::printf("since %d,%d == %d,%d, ",
                                        mj1 % w, mj1 / w, mj2 % w, mj2 / w);
#endif
                        mj1 = neighbours[last].pos;
                        mj2 = neighbours[i].pos;
#ifdef SOLVER_DIAGNOSTICS
                        if (verbose)
                            std::printf("clue point at %d,%d implies %d,%d == %d,%d\n",
                                        x, y, mj1 % w, mj1 / w, mj2 % w, mj2 / w);
#endif
                        mj1 = sc.equiv.canonify(mj1);
                        int sv1 = sc.slashval[mj1];
                        mj2 = sc.equiv.canonify(mj2);
                        int sv2 = sc.slashval[mj2];
                        if (sv1 != 0 && sv2 != 0 && sv1 != sv2) {
#ifdef SOLVER_DIAGNOSTICS
                            if (verbose)
                                std::printf("merged two equivalence classes with"
                                            " different slash values!\n");
#endif
                            return 0;
                        }
                        sv1 = sv1 ? sv1 : sv2;
                        sc.equiv.merge(mj1, mj2);
                        mj1 = sc.equiv.canonify(mj1);
                        sc.slashval[mj1] = static_cast<signed char>(sv1);
                    }
                }
            }
        }

        if (done_something)
            continue;

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
#ifdef SOLVER_DIAGNOSTICS
                const char *reason = "<internal error>";
#endif
                if (soln[y * w + x])
                    continue;

                bool fs = false, bs = false;
                int v = (difficulty > DIFF_EASY)
                            ? sc.slashval[sc.equiv.canonify(y * w + x)]
                            : 0;

                int c1 = sc.connected.canonify(y * W + x);
                int c2 = sc.connected.canonify((y + 1) * W + (x + 1));
                if (c1 == c2) {
                    fs = true;
#ifdef SOLVER_DIAGNOSTICS
                    reason = "simple loop avoidance";
#endif
                }
                if (difficulty > DIFF_EASY &&
                    !sc.border[c1] && !sc.border[c2] &&
                    sc.exits[c1] <= 1 && sc.exits[c2] <= 1) {
                    fs = true;
#ifdef SOLVER_DIAGNOSTICS
                    reason = "dead end avoidance";
#endif
                }
                if (v == +1) {
                    fs = true;
#ifdef SOLVER_DIAGNOSTICS
                    reason = "equivalence to an already filled square";
#endif
                }

                c1 = sc.connected.canonify(y * W + (x + 1));
                c2 = sc.connected.canonify((y + 1) * W + x);
                if (c1 == c2) {
                    bs = true;
#ifdef SOLVER_DIAGNOSTICS
                    reason = "simple loop avoidance";
#endif
                }
                if (difficulty > DIFF_EASY &&
                    !sc.border[c1] && !sc.border[c2] &&
                    sc.exits[c1] <= 1 && sc.exits[c2] <= 1) {
                    bs = true;
#ifdef SOLVER_DIAGNOSTICS
                    reason = "dead end avoidance";
#endif
                }
                if (v == -1) {
                    bs = true;
#ifdef SOLVER_DIAGNOSTICS
                    reason = "equivalence to an already filled square";
#endif
                }

                if (fs && bs) {
#ifdef SOLVER_DIAGNOSTICS
                    if (verbose)
                        std::printf("%d,%d has no consistent slash!\n", x, y);
#endif
                    return 0;
                }

                if (fs) {
#ifdef SOLVER_DIAGNOSTICS
                    if (verbose)
                        std::printf("employing %s\n", reason);
#endif
                    if (!fill_square(w, h, x, y, +1, soln, sc.connected, &sc))
                        return 0;
                    done_something = true;
                } else if (bs) {
#ifdef SOLVER_DIAGNOSTICS
                    if (verbose)
                        std::printf("employing %s\n", reason);
#endif
                    if (!fill_square(w, h, x, y, -1, soln, sc.connected, &sc))
                        return 0;
                    done_something = true;
                }
            }
        }

        if (done_something)
            continue;

        if (difficulty <= DIFF_EASY)
            continue;

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int s = soln[y * w + x];
                if (s != 0) {
                    if (x > 0)
                        done_something |=
                            vbitmap_clear(w, h, sc, x - 1, y, (s < 0 ? 0x1 : 0x2),
                                          "contradicts known edge at (%d,%d)", x, y);
                    if (x + 1 < w)
                        done_something |=
                            vbitmap_clear(w, h, sc, x, y, (s < 0 ? 0x2 : 0x1),
                                          "contradicts known edge at (%d,%d)", x, y);
                    if (y > 0)
                        done_something |=
                            vbitmap_clear(w, h, sc, x, y - 1, (s < 0 ? 0x4 : 0x8),
                                          "contradicts known edge at (%d,%d)", x, y);
                    if (y + 1 < h)
                        done_something |=
                            vbitmap_clear(w, h, sc, x, y, (s < 0 ? 0x8 : 0x4),
                                          "contradicts known edge at (%d,%d)", x, y);
                }

                if (x + 1 < w && !(sc.vbitmap[y * w + x] & 0x3)) {
                    int n1 = y * w + x, n2 = y * w + (x + 1);
                    if (!sc.equiv.equivalent(n1, n2)) {
                        sc.equiv.merge(n1, n2);
                        done_something = true;
#ifdef SOLVER_DIAGNOSTICS
                        if (verbose)
                            std::printf("(%d,%d) and (%d,%d) must be equivalent"
                                        " because both v-shapes are ruled out\n",
                                        x, y, x + 1, y);
#endif
                    }
                }
                if (y + 1 < h && !(sc.vbitmap[y * w + x] & 0xC)) {
                    int n1 = y * w + x, n2 = (y + 1) * w + x;
                    if (!sc.equiv.equivalent(n1, n2)) {
                        sc.equiv.merge(n1, n2);
                        done_something = true;
#ifdef SOLVER_DIAGNOSTICS
                        if (verbose)
                            std::printf("(%d,%d) and (%d,%d) must be equivalent"
                                        " because both v-shapes are ruled out\n",
                                        x, y, x, y + 1);
#endif
                    }
                }

                if (y == 0 || x == 0)
                    continue;
                int c = clues[y * W + x];
                if (c < 0)
                    continue;

                if (c == 1) {
                    done_something |=
                        vbitmap_clear(w, h, sc, x - 1, y - 1, 0x5,
                                      "points at 1 clue at (%d,%d)", x, y);
                    done_something |=
                        vbitmap_clear(w, h, sc, x - 1, y, 0x2,
                                      "points at 1 clue at (%d,%d)", x, y);
                    done_something |=
                        vbitmap_clear(w, h, sc, x, y - 1, 0x8,
                                      "points at 1 clue at (%d,%d)", x, y);
                } else if (c == 3) {
                    done_something |=
                        vbitmap_clear(w, h, sc, x - 1, y - 1, 0xA,
                                      "points away from 3 clue at (%d,%d)", x, y);
                    done_something |=
                        vbitmap_clear(w, h, sc, x - 1, y, 0x1,
                                      "points away from 3 clue at (%d,%d)", x, y);
                    done_something |=
                        vbitmap_clear(w, h, sc, x, y - 1, 0x4,
                                      "points away from 3 clue at (%d,%d)", x, y);
                } else if (c == 2) {
                    done_something |=
                        vbitmap_clear(w, h, sc, x - 1, y - 1,
                                      (sc.vbitmap[y * w + (x - 1)] & 0x3) ^ 0x3,
                                      "propagated by 2 clue at (%d,%d)", x, y);
                    done_something |=
                        vbitmap_clear(w, h, sc, x - 1, y - 1,
                                      (sc.vbitmap[(y - 1) * w + x] & 0xC) ^ 0xC,
                                      "propagated by 2 clue at (%d,%d)", x, y);
                    done_something |=
                        vbitmap_clear(w, h, sc, x - 1, y,
                                      (sc.vbitmap[(y - 1) * w + (x - 1)] & 0x3) ^ 0x3,
                                      "propagated by 2 clue at (%d,%d)", x, y);
                    done_something |=
                        vbitmap_clear(w, h, sc, x, y - 1,
                                      (sc.vbitmap[(y - 1) * w + (x - 1)] & 0xC) ^ 0xC,
                                      "propagated by 2 clue at (%d,%d)", x, y);
                }
            }
        }
    } while (done_something);

    for (int i = 0; i < w * h; ++i)
        if (!soln[i])
            return 2;
    return 1;
}

void slant_generate(int w, int h, signed char *soln, Random rs) {
    int W = w + 1, H = h + 1;
    std::memset(soln, 0, static_cast<std::size_t>(w * h));

    DisjointSet connected(W * H);
    std::vector<int> indices(static_cast<std::size_t>(w * h));
    std::iota(indices.begin(), indices.end(), 0);
    rs.shuffle(std::span<int>(indices));

    for (int idx : indices) {
        int y = idx / w;
        int x = idx % w;

        bool fs = connected.equivalent(y * W + x, (y + 1) * W + (x + 1));
        bool bs = connected.equivalent((y + 1) * W + x, y * W + (x + 1));
        assert(!(fs && bs));

        int v = fs ? +1 : bs ? -1 : 2 * static_cast<int>(rs.upto(2)) - 1;
        bool ok = fill_square(w, h, x, y, v, soln, connected, nullptr);
        assert(ok);
        (void)ok;
    }
}

int vertex_degree(int w, int h, const signed char *soln, int x, int y,
                  bool anti, int *sx, int *sy) {
    int ret = 0;
    int a = anti ? 1 : 0;

    assert(x >= 0 && x <= w && y >= 0 && y <= h);
    if (x > 0 && y > 0 && soln[(y - 1) * w + (x - 1)] - a < 0) {
        if (sx) *sx = x - 1;
        if (sy) *sy = y - 1;
        ++ret;
    }
    if (x > 0 && y < h && soln[y * w + (x - 1)] + a > 0) {
        if (sx) *sx = x - 1;
        if (sy) *sy = y;
        ++ret;
    }
    if (x < w && y > 0 && soln[(y - 1) * w + x] + a > 0) {
        if (sx) *sx = x;
        if (sy) *sy = y - 1;
        ++ret;
    }
    if (x < w && y < h && soln[y * w + x] - a < 0) {
        if (sx) *sx = x;
        if (sy) *sy = y;
        ++ret;
    }

    return anti ? 4 - ret : ret;
}

struct NeighbourCtx {
    const State *state = nullptr;
    int i = 0;
    int n = 0;
    std::array<int, 4> neighbours{};
};

int slant_neighbour(int vertex, void *vctx) {
    auto *ctx = static_cast<NeighbourCtx *>(vctx);

    if (vertex >= 0) {
        int w = ctx->state->p.w, h = ctx->state->p.h, W = w + 1;
        int x = vertex % W, y = vertex / W;
        ctx->n = ctx->i = 0;
        if (x < w && y < h && ctx->state->soln(x, y) < 0)
            ctx->neighbours[ctx->n++] = (y + 1) * W + (x + 1);
        if (x > 0 && y > 0 && ctx->state->soln(x - 1, y - 1) < 0)
            ctx->neighbours[ctx->n++] = (y - 1) * W + (x - 1);
        if (x > 0 && y < h && ctx->state->soln(x - 1, y) > 0)
            ctx->neighbours[ctx->n++] = (y + 1) * W + (x - 1);
        if (x < w && y > 0 && ctx->state->soln(x, y - 1) > 0)
            ctx->neighbours[ctx->n++] = (y - 1) * W + (x + 1);
    }

    if (ctx->i < ctx->n)
        return ctx->neighbours[ctx->i++];
    return -1;
}

bool check_completion(State &state) {
    int w = state.p.w, h = state.p.h, W = w + 1, H = h + 1;
    bool err = false;

    state.errors.fill(0);
    state.grounded.fill(0);

    // Detect grounded (border-connected) components
    {
        DisjointSet connected(W * H);

        for (int x = 0; x <= w; ++x) {
            connected.merge(x, 0);
            connected.merge(h * W + x, 0);
        }
        for (int y = 0; y <= h; ++y) {
            connected.merge(y * W, 0);
            connected.merge(y * W + w, 0);
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                switch (state.soln(x, y)) {
                    case -1:
                        connected.merge(y * W + x, (y + 1) * W + (x + 1));
                        break;
                    case +1:
                        connected.merge(y * W + (x + 1), (y + 1) * W + x);
                        break;
                    default:
                        continue;
                }
            }
        }

        int root_NW = connected.canonify(0);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int slash = state.soln(x, y);
                if (slash && connected.canonify(y * W + x + (slash == 1 ? 1 : 0)) == root_NW)
                    state.grounded(x, y) = 1;
            }
        }
    }

    // Detect and error-highlight loops in the grid
    {
        std::unique_ptr<findloopstate, decltype(&findloop_free_state)> fls(
            findloop_new_state(W * H), &findloop_free_state);
        NeighbourCtx ctx;
        ctx.state = &state;

        if (findloop_run(fls.get(), W * H, slant_neighbour, &ctx))
            err = true;

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int u, v;
                if (state.soln(x, y) == 0) {
                    continue;
                } else if (state.soln(x, y) > 0) {
                    u = y * W + (x + 1);
                    v = (y + 1) * W + x;
                } else {
                    u = (y + 1) * W + (x + 1);
                    v = y * W + x;
                }
                if (findloop_is_loop_edge(fls.get(), u, v))
                    state.errors(x, y) |= ERR_SQUARE;
            }
        }
    }

    // Check degree of each clue vertex
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            int c = state.clues->clues(x, y);
            if (c < 0)
                continue;

            if (vertex_degree(w, h, state.soln.data(), x, y, false, nullptr, nullptr) > c ||
                vertex_degree(w, h, state.soln.data(), x, y, true, nullptr, nullptr) > 4 - c) {
                state.errors(x, y) |= ERR_VERTEX;
                err = true;
            }
        }
    }

    if (err)
        return false;

    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (state.soln(x, y) == 0)
                return false;

    return true;
}

void legacy_prefs_override(UI &ui_out) {
    static bool initialised = false;
    static int swap_buttons = -1;

    if (!initialised) {
        initialised = true;
        swap_buttons = getenv_bool("SLANT_SWAP_BUTTONS", -1);
    }

    if (swap_buttons != -1)
        ui_out.swap_buttons = (swap_buttons != 0);
}

void draw_clue(Drawing dr, const DrawState &ds,
               int x, int y, long v, bool err, int bg, int colour) {
    int ccol = colour >= 0 ? colour : ((x ^ y) & 1) ? COL_SLANT1 : COL_SLANT2;
    int tcol = colour >= 0 ? colour : err ? COL_ERROR : COL_INK;

    if (v < 0)
        return;

    char p[2] = {static_cast<char>(v + '0'), '\0'};
    dr.circle(ds.coord(x), ds.coord(y), ds.clue_radius(),
              bg >= 0 ? bg : COL_BACKGROUND, ccol);
    dr.text(ds.coord(x), ds.coord(y), FONT_VARIABLE,
            ds.clue_textsize(), ALIGN_VCENTRE | ALIGN_HCENTRE, tcol, p);
}

void draw_tile(Drawing dr, const DrawState &ds, const Clues &clues,
               int x, int y, long v) {
    int w = clues.w, h = clues.h;
    int ts = ds.tilesize;
    int chesscolour = (x ^ y) & 1;
    int fscol = chesscolour ? COL_SLANT2 : COL_SLANT1;
    int bscol = chesscolour ? COL_SLANT1 : COL_SLANT2;

    {
        auto clip_guard = dr.scoped_clip(ds.coord(x), ds.coord(y), ts, ts);

        dr.rect(ds.coord(x), ds.coord(y), ts, ts,
                (v & FLASH) ? COL_GRID :
                (v & CURSOR) ? COL_CURSOR :
                (v & (BACKSLASH | FORWSLASH)) ? COL_FILLEDSQUARE :
                COL_BACKGROUND);

        // Draw the grid lines
        if (x >= 0 && x < w && y >= 0)
            dr.rect(ds.coord(x), ds.coord(y), ts + 1, 1, COL_GRID);
        if (x >= 0 && x < w && y < h)
            dr.rect(ds.coord(x), ds.coord(y + 1), ts + 1, 1, COL_GRID);
        if (y >= 0 && y < h && x >= 0)
            dr.rect(ds.coord(x), ds.coord(y), 1, ts + 1, COL_GRID);
        if (y >= 0 && y < h && x < w)
            dr.rect(ds.coord(x + 1), ds.coord(y), 1, ts + 1, COL_GRID);
        if (x == -1 && y == -1)
            dr.rect(ds.coord(x + 1), ds.coord(y + 1), 1, 1, COL_GRID);
        if (x == -1 && y == h)
            dr.rect(ds.coord(x + 1), ds.coord(y), 1, 1, COL_GRID);
        if (x == w && y == -1)
            dr.rect(ds.coord(x), ds.coord(y + 1), 1, 1, COL_GRID);
        if (x == w && y == h)
            dr.rect(ds.coord(x), ds.coord(y), 1, 1, COL_GRID);

        // Draw the slash
        if (v & BACKSLASH) {
            int scol = (v & ERRSLASH) ? COL_ERROR :
                       (v & GROUNDED) ? COL_GROUNDED : bscol;
            dr.line(ds.coord(x), ds.coord(y), ds.coord(x + 1), ds.coord(y + 1), scol);
            dr.line(ds.coord(x) + 1, ds.coord(y), ds.coord(x + 1), ds.coord(y + 1) - 1, scol);
            dr.line(ds.coord(x), ds.coord(y) + 1, ds.coord(x + 1) - 1, ds.coord(y + 1), scol);
        } else if (v & FORWSLASH) {
            int scol = (v & ERRSLASH) ? COL_ERROR :
                       (v & GROUNDED) ? COL_GROUNDED : fscol;
            dr.line(ds.coord(x + 1), ds.coord(y), ds.coord(x), ds.coord(y + 1), scol);
            dr.line(ds.coord(x + 1) - 1, ds.coord(y), ds.coord(x), ds.coord(y + 1) - 1, scol);
            dr.line(ds.coord(x + 1), ds.coord(y) + 1, ds.coord(x) + 1, ds.coord(y + 1), scol);
        }

        // Draw dots on the grid corners from neighbouring slashes
        if (v & (L_T | BACKSLASH))
            dr.rect(ds.coord(x), ds.coord(y) + 1, 1, 1, (v & ERR_L_T) ? COL_ERROR : bscol);
        if (v & (L_B | FORWSLASH))
            dr.rect(ds.coord(x), ds.coord(y + 1) - 1, 1, 1, (v & ERR_L_B) ? COL_ERROR : fscol);
        if (v & (T_L | BACKSLASH))
            dr.rect(ds.coord(x) + 1, ds.coord(y), 1, 1, (v & ERR_T_L) ? COL_ERROR : bscol);
        if (v & (T_R | FORWSLASH))
            dr.rect(ds.coord(x + 1) - 1, ds.coord(y), 1, 1, (v & ERR_T_R) ? COL_ERROR : fscol);
        if (v & (C_TL | BACKSLASH))
            dr.rect(ds.coord(x), ds.coord(y), 1, 1, (v & ERR_C_TL) ? COL_ERROR : bscol);

        // Draw the clues at the corners
        if (x >= 0 && y >= 0)
            draw_clue(dr, ds, x, y, clues.clues(x, y), (v & ERR_TL) != 0, -1, -1);
        if (x < w && y >= 0)
            draw_clue(dr, ds, x + 1, y, clues.clues(x + 1, y), (v & ERR_TR) != 0, -1, -1);
        if (x >= 0 && y < h)
            draw_clue(dr, ds, x, y + 1, clues.clues(x, y + 1), (v & ERR_BL) != 0, -1, -1);
        if (x < w && y < h)
            draw_clue(dr, ds, x + 1, y + 1, clues.clues(x + 1, y + 1), (v & ERR_BR) != 0, -1, -1);
    }

    dr.update(ds.coord(x), ds.coord(y), ts, ts);
}

} // namespace

class SlantGame final : public Game {
public:
    const char *name() const override { return "Slant"; }
    const char *winhelp_topic() const override { return "games.slant"; }
    const char *htmlhelp_topic() const override { return "slant"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_prefs() const override { return true; }
    bool can_print() const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(8, 8, DIFF_EASY);
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<std::tuple<int, int, int>, 6> kPresets = {{
            {5, 5, DIFF_EASY},
            {5, 5, DIFF_HARD},
            {8, 8, DIFF_EASY},
            {8, 8, DIFF_HARD},
            {12, 10, DIFF_EASY},
            {12, 10, DIFF_HARD},
        }};

        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &[w, h, diff] : kPresets) {
            std::string title = std::to_string(w) + "x" + std::to_string(h) + " " + kDiffNames[diff];
            out.push_back({std::move(title), std::make_unique<Params>(w, h, diff)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();
        ret.w = ret.h = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            ret.h = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        }
        if (*p == 'd') {
            ++p;
            for (int i = 0; i < DIFFCOUNT; ++i)
                if (*p == kDiffChars[i])
                    ret.diff = i;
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

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 2 || p.h < 2)
            return "Width and height must both be at least two";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h, W = w + 1, H = h + 1;
        std::vector<signed char> soln(static_cast<std::size_t>(w * h));
        std::vector<signed char> tmpsoln(static_cast<std::size_t>(w * h));
        std::vector<signed char> clues(static_cast<std::size_t>(W * H));
        std::vector<int> clueindices(static_cast<std::size_t>(W * H));
        SolverScratch sc(w, h);

        do {
            slant_generate(w, h, soln.data(), rs);

            for (int y = 0; y < H; ++y) {
                for (int x = 0; x < W; ++x) {
                    int v = 0;
                    if (x > 0 && y > 0 && soln[(y - 1) * w + (x - 1)] == -1) ++v;
                    if (x > 0 && y < h && soln[y * w + (x - 1)] == +1) ++v;
                    if (x < w && y > 0 && soln[(y - 1) * w + x] == +1) ++v;
                    if (x < w && y < h && soln[y * w + x] == -1) ++v;
                    clues[y * W + x] = static_cast<signed char>(v);
                }
            }

            assert(slant_solve(w, h, clues.data(), tmpsoln.data(), sc, DIFF_EASY) == 1);

            std::iota(clueindices.begin(), clueindices.end(), 0);
            rs.shuffle(std::span<int>(clueindices));

            for (int j = 0; j < 2; ++j) {
                for (int idx : clueindices) {
                    int y = idx / W;
                    int x = idx % W;
                    signed char v = clues[y * W + x];
                    bool xb = (x == 0 || x == W - 1);
                    bool yb = (y == 0 || y == H - 1);
                    int pass = (p.diff == DIFF_EASY || v == 4 || v == 0 ||
                                (v == 2 && (xb || yb)) || (v == 1 && xb && yb))
                                   ? 0
                                   : 1;
                    if (pass == j) {
                        clues[y * W + x] = -1;
                        if (slant_solve(w, h, clues.data(), tmpsoln.data(), sc, p.diff) != 1)
                            clues[y * W + x] = v;
                    }
                }
            }
        } while (p.diff > 0 &&
                 slant_solve(w, h, clues.data(), tmpsoln.data(), sc, p.diff - 1) <= 1);

        // Encode clue set into game desc
        std::string desc;
        desc.reserve(static_cast<std::size_t>(W * H));
        int run = 0;
        for (int i = 0; i <= W * H; ++i) {
            int n = (i < W * H) ? clues[i] : -2;
            if (n == -1) {
                ++run;
            } else {
                while (run > 0) {
                    int c = 'a' - 1 + run;
                    if (run > 26) c = 'z';
                    desc.push_back(static_cast<char>(c));
                    run -= c - ('a' - 1);
                }
                if (n >= 0)
                    desc.push_back(static_cast<char>('0' + n));
                run = 0;
            }
        }
        assert(static_cast<int>(desc.size()) <= W * H);

        // Encode solution as aux_info
        std::string auxbuf(static_cast<std::size_t>(w * h), '/');
        for (int i = 0; i < w * h; ++i)
            auxbuf[i] = (soln[i] < 0) ? '\\' : '/';
        aux = std::move(auxbuf);

        return desc;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int area = (p.w + 1) * (p.h + 1);
        int squares = 0;

        for (char ch : desc) {
            if (ch >= 'a' && ch <= 'z')
                squares += ch - 'a' + 1;
            else if (ch >= '0' && ch <= '4')
                ++squares;
            else
                return "Invalid character in game description";
        }

        if (squares < area)
            return "Not enough data to fill grid";
        if (squares > area)
            return "Too much data to fit in grid";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h, W = w + 1, H = h + 1;

        auto st = std::make_unique<State>();
        st->p = p;
        st->soln.resize(w, h, 0);
        st->errors.resize(W, H, 0);
        st->grounded.resize(w, h, 0);

        auto clues = std::make_shared<Clues>();
        clues->w = w;
        clues->h = h;
        clues->clues.resize(W, H, -1);

        int squares = 0;
        for (char ch : desc) {
            if (ch >= 'a' && ch <= 'z') {
                squares += ch - 'a' + 1;
            } else if (ch >= '0' && ch <= '4') {
                clues->clues[squares++] = static_cast<signed char>(ch - '0');
            } else {
                assert(!"can't get here");
            }
        }
        assert(squares == W * H);
        st->clues = std::move(clues);

        return st;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &,
                                     const char *aux, const char **error) const override {
        const auto &st = static_cast<const State &>(orig_gs);
        int w = st.p.w, h = st.p.h;
        std::vector<signed char> soln_buf;
        const signed char *soln = nullptr;
        int bs = -1;

        if (aux) {
            soln = reinterpret_cast<const signed char *>(aux);
            bs = static_cast<signed char>('\\');
        } else {
            SolverScratch sc(w, h);
            soln_buf.resize(static_cast<std::size_t>(w * h));
            int ret = slant_solve(w, h, st.clues->clues.data(), soln_buf.data(), sc, DIFF_HARD);
            if (ret != 1) {
                if (error) {
                    *error = (ret == 0)
                                 ? "This puzzle is not self-consistent"
                                 : "Unable to find a unique solution for this puzzle";
                }
                return std::nullopt;
            }
            soln = soln_buf.data();
        }

        std::string move = "S";
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int v = (soln[y * w + x] == bs) ? -1 : +1;
                if (st.soln(x, y) != v) {
                    move.push_back(';');
                    move.push_back(v < 0 ? '\\' : '/');
                    move += std::to_string(x);
                    move.push_back(',');
                    move += std::to_string(y);
                }
            }
        }
        return move;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.p.w, h = st.p.h, W = w + 1, H = h + 1;
        std::string ret;
        ret.reserve(static_cast<std::size_t>((h + H) * (w + W + 1)));

        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                signed char c = st.clues->clues(x, y);
                ret.push_back(c >= 0 ? static_cast<char>(c + '0') : '+');
                if (x < w)
                    ret.push_back('-');
            }
            ret.push_back('\n');
            if (y < h) {
                for (int x = 0; x < W; ++x) {
                    ret.push_back('|');
                    if (x < w) {
                        signed char s = st.soln(x, y);
                        ret.push_back(s != 0 ? (s < 0 ? '\\' : '/') : ' ');
                    }
                }
                ret.push_back('\n');
            }
        }
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cur_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        legacy_prefs_override(*ui);
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        auto &ui = static_cast<UI &>(gui);
        return {
            ConfigField::choices("Mouse button order",
                                 ":Left \\, right /:Left /, right \\",
                                 ui.swap_buttons ? 1 : 0,
                                 "left-button", ":\\:/"),
            ConfigField::boolean("Fade grounded components",
                                 ui.fade_grounded, "fade-grounded"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        auto &ui = static_cast<UI &>(gui);
        ui.swap_buttons = (cfg[PREF_MOUSE_BUTTON_ORDER].selected != 0);
        ui.fade_grounded = cfg[PREF_FADE_GROUNDED].bval;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs,
                                  int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &st = static_cast<const State &>(gs);
        if (IS_CURSOR_SELECT(button) && ui.cur_visible) {
            switch (st.soln(ui.cur_x, ui.cur_y)) {
                case 0:  return button == CURSOR_SELECT ? "\\" : "/";
                case -1: return button == CURSOR_SELECT ? "/" : "Blank";
                case +1: return button == CURSOR_SELECT ? "Blank" : "\\";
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
        enum { CLOCKWISE, ANTICLOCKWISE, NONE } action = NONE;

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            if (ui.swap_buttons)
                button = (button == LEFT_BUTTON) ? RIGHT_BUTTON : LEFT_BUTTON;
            action = (button == LEFT_BUTTON) ? CLOCKWISE : ANTICLOCKWISE;

            x = ds.from_coord(x);
            y = ds.from_coord(y);
            if (x < 0 || y < 0 || x >= w || y >= h)
                return MoveResult::unused();
            ui.cur_visible = false;
        } else if (IS_CURSOR_SELECT(button)) {
            if (!ui.cur_visible) {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
            x = ui.cur_x;
            y = ui.cur_y;
            action = (button == CURSOR_SELECT2) ? ANTICLOCKWISE : CLOCKWISE;
        } else if (IS_CURSOR_MOVE(button)) {
            return move_result_from_c(
                move_cursor(button, &ui.cur_x, &ui.cur_y, w, h, false, &ui.cur_visible));
        } else if (button == '\\' || button == '\b' || button == '/') {
            int cx = ui.cur_x, cy = ui.cur_y;
            if (button == ("\\" "\b" "/")[st.soln(cx, cy) + 1])
                return MoveResult::no_effect();
            char ch = (button == '\b') ? 'C' : static_cast<char>(button);
            return MoveResult::move(std::string(1, ch) + std::to_string(cx) + "," + std::to_string(cy));
        }

        if (action != NONE) {
            int v;
            if (action == CLOCKWISE) {
                v = st.soln(x, y) - 1;
                if (v == -2) v = +1;
            } else {
                v = st.soln(x, y) + 1;
                if (v == +2) v = -1;
            }
            char ch = (v == -1) ? '\\' : (v == +1) ? '/' : 'C';
            return MoveResult::move(std::string(1, ch) + std::to_string(x) + "," + std::to_string(y));
        }

        return MoveResult::unused();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move_sv) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.p.w, h = st.p.h;
        auto ret = std::make_unique<State>(st);
        std::string move_str(move_sv);
        const char *move = move_str.c_str();

        while (*move) {
            char c = *move;
            if (c == 'S') {
                ret->used_solve = true;
                ++move;
            } else if (c == '\\' || c == '/' || c == 'C') {
                ++move;
                int x = 0, y = 0, n = 0;
                if (std::sscanf(move, "%d,%d%n", &x, &y, &n) != 2 ||
                    x < 0 || y < 0 || x >= w || y >= h)
                    return nullptr;
                ret->soln(x, y) = (c == '\\') ? -1 : (c == '/') ? +1 : 0;
                move += n;
            } else {
                return nullptr;
            }

            if (*move == ';')
                ++move;
            else if (*move)
                return nullptr;
        }

        ret->completed = check_completion(*ret) || ret->completed;
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int border = tilesize;
        x = 2 * border + p.w * tilesize + 1;
        y = 2 * border + p.h * tilesize + 1;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_CURSOR, -1);

        ret[COL_FILLEDSQUARE] = ret[COL_BACKGROUND];
        ret[COL_GRID] = {
            ret[COL_BACKGROUND].r * 0.7f,
            ret[COL_BACKGROUND].g * 0.7f,
            ret[COL_BACKGROUND].b * 0.7f,
        };
        ret[COL_INK] = {0.0f, 0.0f, 0.0f};
        ret[COL_SLANT1] = {0.0f, 0.0f, 0.0f};
        ret[COL_SLANT2] = {0.0f, 0.0f, 0.0f};
        ret[COL_ERROR] = {1.0f, 0.0f, 0.0f};
        ret[COL_GROUNDED] = {
            ret[COL_BACKGROUND].r * 0.8f,
            ret[COL_BACKGROUND].g * 0.8f,
            ret[COL_BACKGROUND].b * 0.8f,
        };
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->grid.resize(st.p.w + 2, st.p.h + 2, -1);
        ds->todraw.resize(st.p.w + 2, st.p.h + 2, -1);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = st.p.w, h = st.p.h, W = w + 1, H = h + 1;

        bool flashing = (flashtime > 0.0f) &&
                        (static_cast<int>(flashtime * 3.0f / kFlashTime) != 1);

        for (int y = -1; y <= h; ++y) {
            for (int x = -1; x <= w; ++x) {
                ds.todraw(x + 1, y + 1) =
                    (x >= 0 && x < w && y >= 0 && y < h && flashing) ? FLASH : 0;
            }
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                bool err = (st.errors(x, y) & ERR_SQUARE) != 0;

                if (st.soln(x, y) < 0) {
                    ds.todraw(x + 1, y + 1) |= BACKSLASH;
                    ds.todraw(x + 1, y + 2) |= T_R;
                    ds.todraw(x + 2, y + 1) |= L_B;
                    ds.todraw(x + 2, y + 2) |= C_TL;
                    if (err) {
                        ds.todraw(x + 1, y + 1) |= ERRSLASH | ERR_T_L | ERR_L_T | ERR_C_TL;
                        ds.todraw(x + 1, y + 2) |= ERR_T_R;
                        ds.todraw(x + 2, y + 1) |= ERR_L_B;
                        ds.todraw(x + 2, y + 2) |= ERR_C_TL;
                    }
                } else if (st.soln(x, y) > 0) {
                    ds.todraw(x + 1, y + 1) |= FORWSLASH;
                    ds.todraw(x + 2, y + 1) |= L_T | C_TL;
                    ds.todraw(x + 1, y + 2) |= T_L | C_TL;
                    if (err) {
                        ds.todraw(x + 1, y + 1) |= ERRSLASH | ERR_L_B | ERR_T_R;
                        ds.todraw(x + 2, y + 1) |= ERR_L_T | ERR_C_TL;
                        ds.todraw(x + 1, y + 2) |= ERR_T_L | ERR_C_TL;
                    }
                }

                if (ui.cur_visible && ui.cur_x == x && ui.cur_y == y)
                    ds.todraw(x + 1, y + 1) |= CURSOR;
            }
        }

        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                if (st.errors(x, y) & ERR_VERTEX) {
                    ds.todraw(x, y) |= ERR_BR;
                    ds.todraw(x + 1, y) |= ERR_BL;
                    ds.todraw(x, y + 1) |= ERR_TR;
                    ds.todraw(x + 1, y + 1) |= ERR_TL;
                }
            }
        }

        if (ui.fade_grounded) {
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                    if (st.grounded(x, y))
                        ds.todraw(x + 1, y + 1) |= GROUNDED;
        }

        for (int y = -1; y <= h; ++y) {
            for (int x = -1; x <= w; ++x) {
                long td = ds.todraw(x + 1, y + 1);
                if (td != ds.grid(x + 1, y + 1)) {
                    draw_tile(dr, ds, *st.clues, x, y, td);
                    ds.grid(x + 1, y + 1) = td;
                }
            }
        }
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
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
        if (ui.cur_visible) {
            *x = ds.coord(ui.cur_x);
            *y = ds.coord(ui.cur_y);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *ui,
                    float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 600, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.p.w, h = st.p.h;
        int ink = print_mono_colour(dr.raw(), 0);
        int paper = print_mono_colour(dr.raw(), 1);

        DrawState ds;
        ds.tilesize = tilesize;

        // Border
        print_line_width(dr.raw(), tilesize / 16);
        dr.rect_outline(ds.coord(0), ds.coord(0), w * tilesize, h * tilesize, ink);

        // Grid
        print_line_width(dr.raw(), tilesize / 24);
        for (int x = 1; x < w; ++x)
            dr.line(ds.coord(x), ds.coord(0), ds.coord(x), ds.coord(h), ink);
        for (int y = 1; y < h; ++y)
            dr.line(ds.coord(0), ds.coord(y), ds.coord(w), ds.coord(y), ink);

        // Solution
        print_line_width(dr.raw(), tilesize / 12);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (st.soln(x, y)) {
                    auto clip_guard = dr.scoped_clip(ds.coord(x), ds.coord(y), tilesize, tilesize);
                    int ly = (st.soln(x, y) < 0) ? y - 1 : y + 2;
                    int ry = (st.soln(x, y) < 0) ? y + 2 : y - 1;
                    dr.line(ds.coord(x - 1), ds.coord(ly), ds.coord(x + 2), ds.coord(ry), ink);
                }
            }
        }

        // Clues
        print_line_width(dr.raw(), tilesize / 24);
        for (int y = 0; y <= h; ++y)
            for (int x = 0; x <= w; ++x)
                draw_clue(dr, ds, x, y, st.clues->clues(x, y), false, paper, ink);
    }
};

} // namespace puzzles::slant_game

PUZZLES_REGISTER_GAME(slant, puzzles::slant_game::SlantGame)

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::slant_game;
    SlantGame game;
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
    auto &p = static_cast<Params &>(*gp);
    game.decode_params(p, id);
    if (const char *err = game.validate_desc(p, desc)) {
        std::fprintf(stderr, "%s: %s\n", progname, err);
        return 1;
    }

    auto gs = game.new_game(nullptr, p, desc);
    auto &s = static_cast<State &>(*gs);
    SolverScratch sc(p.w, p.h);

    int ret = -1;
    int diff = 0;
    for (; diff < DIFFCOUNT; ++diff) {
        ret = slant_solve(p.w, p.h, s.clues->clues.data(), s.soln.data(), sc, diff);
        if (ret < 2)
            break;
    }

    if (diff == DIFFCOUNT) {
        if (grade)
            std::printf("Difficulty rating: harder than Hard, or ambiguous\n");
        else
            std::printf("Unable to find a unique solution\n");
    } else {
        if (grade) {
            if (ret == 0)
                std::printf("Difficulty rating: impossible (no solution exists)\n");
            else if (ret == 1)
                std::printf("Difficulty rating: %s\n", kDiffNames[diff]);
        } else {
            verbose = really_verbose;
            ret = slant_solve(p.w, p.h, s.clues->clues.data(), s.soln.data(), sc, diff);
            if (ret == 0) {
                std::printf("Puzzle is inconsistent\n");
            } else {
                std::string str = game.text_format(s);
                std::fputs(str.c_str(), stdout);
            }
        }
    }

    return 0;
}

#endif
