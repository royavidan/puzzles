/*
 * lightup.cpp: Implementation of the Nikoli game 'Light Up'.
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
#include <numeric>
#include <string>
#include <string_view>
#include <vector>

#if defined STANDALONE_SOLVER
#define SOLVER_DIAGNOSTICS
static int verbose = 0;
#undef debug
#define debug(x) std::printf x
#elif defined SOLVER_DIAGNOSTICS
#define verbose 2
#endif

namespace puzzles::lightup_game {

constexpr int kPreferredTileSize = 32;
constexpr float kFlashTime = 0.30f;
constexpr int kDiffCount = 2;
constexpr int kMaxRecurse = 5;
constexpr int kMaxGridGenTries = 20;

enum Colour {
    COL_BACKGROUND,
    COL_GRID,
    COL_BLACK,
    COL_LIGHT,
    COL_LIT,
    COL_ERROR,
    COL_CURSOR,
    NCOLOURS
};

enum Symmetry {
    SYMM_NONE,
    SYMM_REF2,
    SYMM_ROT2,
    SYMM_REF4,
    SYMM_ROT4,
    SYMM_MAX
};

enum : unsigned int {
    F_BLACK      = 1u << 0,
    F_NUMBERED   = 1u << 1, // black square with a number attached
    F_NUMBERUSED = 1u << 2, // number was useful for solving
    F_IMPOSSIBLE = 1u << 3, // non-black square: can't put a light here
    F_LIGHT      = 1u << 4,
    F_MARK       = 1u << 5,
};

enum : unsigned int {
    DF_BLACK       = 1u << 0,
    DF_NUMBERED    = 1u << 1,
    DF_LIT         = 1u << 2,
    DF_LIGHT       = 1u << 3,
    DF_OVERLAP     = 1u << 4,
    DF_CURSOR      = 1u << 5,
    DF_NUMBERWRONG = 1u << 6,
    DF_FLASH       = 1u << 7,
    DF_IMPOSSIBLE  = 1u << 8,
};

enum : unsigned int {
    F_SOLVE_FORCEUNIQUE  = 1u << 0,
    F_SOLVE_DISCOUNTSETS = 1u << 1,
    F_SOLVE_ALLOWRECURSE = 1u << 2,
};

struct Params : Cloneable<Params, GameParams> {
    int w = 7;
    int h = 7;
    int blackpc = 20;
    int symm = SYMM_ROT4;
    int difficulty = 0;

    Params() = default;
    Params(int w_, int h_, int blackpc_, int symm_, int difficulty_)
        : w(w_), h(h_), blackpc(blackpc_), symm(symm_), difficulty(difficulty_) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int nlights = 0;
    Grid2D<int> lights;          // black: clue count; white: illumination count
    Grid2D<unsigned int> flags;
    bool completed = false;
    bool used_solve = false;

    State() = default;
    explicit State(const Params &p)
        : w(p.w), h(p.h), lights(p.w, p.h, 0), flags(p.w, p.h, 0u) {}
};

struct UI : GameUI {
    int cur_x = 0;
    int cur_y = 0;
    bool cur_visible = false;
    bool draw_blobs_when_lit = true;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    int crad = 0;
    int w = 0;
    int h = 0;
    Grid2D<unsigned int> flags;
    bool started = false;

    int border() const noexcept { return tilesize / 2; }
    int coord(int c) const noexcept { return c * tilesize + border(); }
    int from_coord(int c) const noexcept { return (c - border() + tilesize) / tilesize - 1; }
};

namespace {

struct PresetDef {
    int w, h, blackpc, symm, difficulty;
};

constexpr PresetDef kPresets[] = {
    { 7,  7, 20, SYMM_ROT4, 0 },
    { 7,  7, 20, SYMM_ROT4, 1 },
    { 7,  7, 20, SYMM_ROT4, 2 },
    { 10, 10, 20, SYMM_ROT2, 0 },
    { 10, 10, 20, SYMM_ROT2, 1 },
#ifdef SLOW_SYSTEM
    { 12, 12, 20, SYMM_ROT2, 0 },
    { 12, 12, 20, SYMM_ROT2, 1 },
#else
    { 10, 10, 20, SYMM_ROT2, 2 },
    { 14, 14, 20, SYMM_ROT2, 0 },
    { 14, 14, 20, SYMM_ROT2, 1 },
    { 14, 14, 20, SYMM_ROT2, 2 },
#endif
};

struct LitLine {
    int ox = 0, oy = 0;
    int minx = 0, maxx = 0, miny = 0, maxy = 0;
    bool include_origin = false;

    template <typename Fn>
    void for_each(Fn &&fn) const {
        for (int lx = minx; lx <= maxx; ++lx) {
            if (lx == ox) continue;
            fn(lx, oy);
        }
        for (int ly = miny; ly <= maxy; ++ly) {
            if (!include_origin && ly == oy) continue;
            fn(ox, ly);
        }
    }

    template <typename Pred>
    bool any_of(Pred &&pred) const {
        for (int lx = minx; lx <= maxx; ++lx) {
            if (lx == ox) continue;
            if (pred(lx, oy)) return true;
        }
        for (int ly = miny; ly <= maxy; ++ly) {
            if (!include_origin && ly == oy) continue;
            if (pred(ox, ly)) return true;
        }
        return false;
    }
};

struct Surrounds {
    struct Point {
        int x = 0;
        int y = 0;
        unsigned int f = 0;
    };
    std::array<Point, 4> points{};
    int npoints = 0;
};

Surrounds get_surrounds(const State &state, int ox, int oy) {
    assert(ox >= 0 && ox < state.w && oy >= 0 && oy < state.h);
    Surrounds s;
    auto add = [&](bool cond, int nx, int ny) {
        if (cond) {
            s.points[s.npoints++] = {nx, ny, 0u};
        }
    };
    add(ox > 0,            ox - 1, oy);
    add(ox < state.w - 1,  ox + 1, oy);
    add(oy > 0,            ox,     oy - 1);
    add(oy < state.h - 1,  ox,     oy + 1);
    return s;
}

int eat_num(const char *&s) {
    int v = std::atoi(s);
    while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
    return v;
}

void debug_state(const State &state) {
    char c = '?';
    (void)c;

    for (int y = 0; y < state.h; ++y) {
        for (int x = 0; x < state.w; ++x) {
            c = '.';
            unsigned int f = state.flags(x, y);
            if (f & F_BLACK) {
                c = (f & F_NUMBERED) ? static_cast<char>(state.lights(x, y) + '0') : '#';
            } else {
                if (f & F_LIGHT)
                    c = 'O';
                else if (f & F_IMPOSSIBLE)
                    c = 'X';
            }
            debug(("%c", static_cast<int>(c)));
        }
        debug(("     "));
        for (int x = 0; x < state.w; ++x) {
            unsigned int f = state.flags(x, y);
            if (f & F_BLACK)
                c = '#';
            else
                c = static_cast<char>(((f & F_LIGHT) ? 'A' : 'a') + state.lights(x, y));
            debug(("%c", static_cast<int>(c)));
        }
        debug(("\n"));
    }
}

bool grid_lit(const State &state) {
    for (int x = 0; x < state.w; ++x) {
        for (int y = 0; y < state.h; ++y) {
            if (state.flags(x, y) & F_BLACK) continue;
            if (state.lights(x, y) == 0) return false;
        }
    }
    return true;
}

bool grid_overlap(const State &state) {
    for (int x = 0; x < state.w; ++x) {
        for (int y = 0; y < state.h; ++y) {
            if (!(state.flags(x, y) & F_LIGHT)) continue;
            if (state.lights(x, y) > 1) return true;
        }
    }
    return false;
}

bool number_wrong(const State &state, int x, int y) {
    assert(state.flags(x, y) & F_NUMBERED);
    int lights = state.lights(x, y);
    Surrounds s = get_surrounds(state, x, y);

    int n = 0, empty = 0;
    for (int i = 0; i < s.npoints; ++i) {
        int px = s.points[i].x, py = s.points[i].y;
        unsigned int f = state.flags(px, py);
        if (f & F_LIGHT) {
            ++n;
            continue;
        }
        if (f & (F_BLACK | F_IMPOSSIBLE)) continue;
        if (state.lights(px, py)) continue;
        ++empty;
    }
    return (n > lights || (n + empty < lights));
}

bool number_correct(const State &state, int x, int y) {
    assert(state.flags(x, y) & F_NUMBERED);
    Surrounds s = get_surrounds(state, x, y);
    int n = 0;
    for (int i = 0; i < s.npoints; ++i) {
        if (state.flags(s.points[i].x, s.points[i].y) & F_LIGHT)
            ++n;
    }
    return n == state.lights(x, y);
}

bool grid_addsup(const State &state) {
    for (int x = 0; x < state.w; ++x) {
        for (int y = 0; y < state.h; ++y) {
            if (!(state.flags(x, y) & F_NUMBERED)) continue;
            if (!number_correct(state, x, y)) return false;
        }
    }
    return true;
}

bool grid_correct(const State &state) {
    return grid_lit(state) && !grid_overlap(state) && grid_addsup(state);
}

void clean_board(State &state, bool leave_blacks) {
    for (int x = 0; x < state.w; ++x) {
        for (int y = 0; y < state.h; ++y) {
            if (leave_blacks)
                state.flags(x, y) &= F_BLACK;
            else
                state.flags(x, y) = 0;
            state.lights(x, y) = 0;
        }
    }
    state.nlights = 0;
}

void set_blacks(State &state, const Params &params, Random rs) {
    int degree = 0;
    bool rotate = false;
    int wodd = (state.w % 2) ? 1 : 0;
    int hodd = (state.h % 2) ? 1 : 0;

    switch (params.symm) {
        case SYMM_NONE: degree = 1; rotate = false; break;
        case SYMM_ROT2: degree = 2; rotate = true;  break;
        case SYMM_REF2: degree = 2; rotate = false; break;
        case SYMM_ROT4: degree = 4; rotate = true;  break;
        case SYMM_REF4: degree = 4; rotate = false; break;
        default: assert(!"Unknown symmetry type");
    }
    if (params.symm == SYMM_ROT4 && state.h != state.w)
        assert(!"4-fold symmetry unavailable without square grid");

    int rw = 0, rh = 0;
    if (degree == 4) {
        rw = state.w / 2;
        rh = state.h / 2;
        if (!rotate) rw += wodd;
        rh += hodd;
    } else if (degree == 2) {
        rw = state.w;
        rh = state.h / 2 + hodd;
    } else {
        rw = state.w;
        rh = state.h;
    }

    clean_board(state, false);
    int nblack = (rw * rh * params.blackpc) / 100;
    for (int i = 0; i < nblack; ++i) {
        int x, y;
        do {
            x = static_cast<int>(rs.upto(static_cast<unsigned long>(rw)));
            y = static_cast<int>(rs.upto(static_cast<unsigned long>(rh)));
        } while (state.flags(x, y) & F_BLACK);
        state.flags(x, y) |= F_BLACK;
    }

    if (params.symm == SYMM_NONE) return;

    std::array<int, 4> xs{}, ys{};
    for (int x = 0; x < rw; ++x) {
        for (int y = 0; y < rh; ++y) {
            if (degree == 4) {
                xs[0] = x;
                ys[0] = y;
                xs[1] = state.w - 1 - (rotate ? y : x);
                ys[1] = rotate ? x : y;
                xs[2] = rotate ? (state.w - 1 - x) : x;
                ys[2] = state.h - 1 - y;
                xs[3] = rotate ? y : (state.w - 1 - x);
                ys[3] = state.h - 1 - (rotate ? x : y);
            } else {
                xs[0] = x;
                ys[0] = y;
                xs[1] = rotate ? (state.w - 1 - x) : x;
                ys[1] = state.h - 1 - y;
            }
            for (int i = 1; i < degree; ++i)
                state.flags(xs[i], ys[i]) = state.flags(xs[0], ys[0]);
        }
    }

    if (degree == 4 && rotate && wodd &&
        rs.upto(100) <= static_cast<unsigned long>(params.blackpc)) {
        state.flags(state.w / 2 + wodd - 1, state.h / 2 + hodd - 1) |= F_BLACK;
    }

#ifdef SOLVER_DIAGNOSTICS
    if (verbose) debug_state(state);
#endif
}

LitLine list_lights(const State &state, int ox, int oy, bool origin) {
    LitLine lld{ox, oy, ox, ox, oy, oy, origin};

    for (int x = ox - 1; x >= 0; --x) {
        if (state.flags(x, oy) & F_BLACK) break;
        if (x < lld.minx) lld.minx = x;
    }
    for (int x = ox + 1; x < state.w; ++x) {
        if (state.flags(x, oy) & F_BLACK) break;
        if (x > lld.maxx) lld.maxx = x;
    }
    for (int y = oy - 1; y >= 0; --y) {
        if (state.flags(ox, y) & F_BLACK) break;
        if (y < lld.miny) lld.miny = y;
    }
    for (int y = oy + 1; y < state.h; ++y) {
        if (state.flags(ox, y) & F_BLACK) break;
        if (y > lld.maxy) lld.maxy = y;
    }
    return lld;
}

void set_light(State &state, int ox, int oy, bool on) {
    assert(!(state.flags(ox, oy) & F_BLACK));
    int diff = 0;

    if (!on && (state.flags(ox, oy) & F_LIGHT)) {
        diff = -1;
        state.flags(ox, oy) &= ~F_LIGHT;
        --state.nlights;
    } else if (on && !(state.flags(ox, oy) & F_LIGHT)) {
        diff = 1;
        state.flags(ox, oy) |= F_LIGHT;
        ++state.nlights;
    }

    if (diff != 0) {
        LitLine lld = list_lights(state, ox, oy, true);
        lld.for_each([&](int lx, int ly) { state.lights(lx, ly) += diff; });
    }
}

bool check_dark(const State &state, int x, int y) {
    LitLine lld = list_lights(state, x, y, true);
    return lld.any_of([&](int lx, int ly) { return state.lights(lx, ly) == 1; });
}

void place_lights(State &state, Random rs) {
    int wh = state.w * state.h;
    std::vector<int> numindices(static_cast<std::size_t>(wh));
    std::iota(numindices.begin(), numindices.end(), 0);
    rs.shuffle(std::span<int>(numindices));

    for (int x = 0; x < state.w; ++x) {
        for (int y = 0; y < state.h; ++y) {
            state.flags(x, y) &= ~F_MARK;
            if (state.flags(x, y) & F_BLACK) continue;
            set_light(state, x, y, true);
        }
    }

    for (int i = 0; i < wh; ++i) {
        int y = numindices[i] / state.w;
        int x = numindices[i] % state.w;
        if (!(state.flags(x, y) & F_LIGHT)) continue;
        if (state.flags(x, y) & F_MARK) continue;

        LitLine lld = list_lights(state, x, y, false);

        int n = 0;
        lld.for_each([&](int lx, int ly) {
            if (state.flags(lx, ly) & F_LIGHT) ++n;
        });
        if (n == 0) continue;

        n = 0;
        lld.for_each([&](int lx, int ly) {
            if ((state.flags(lx, ly) & F_LIGHT) && check_dark(state, lx, ly)) ++n;
        });
        if (n == 0) {
            lld.for_each([&](int lx, int ly) { set_light(state, lx, ly, false); });
            state.flags(x, y) |= F_MARK;
        }

        if (!grid_overlap(state)) return;
        assert(grid_lit(state));
    }

    if (grid_overlap(state)) {
        debug_state(state);
        assert(!"place_lights failed to resolve overlapping lights!");
    }
}

void place_numbers(State &state) {
    for (int x = 0; x < state.w; ++x) {
        for (int y = 0; y < state.h; ++y) {
            if (!(state.flags(x, y) & F_BLACK)) continue;
            Surrounds s = get_surrounds(state, x, y);
            int n = 0;
            for (int i = 0; i < s.npoints; ++i) {
                if (state.flags(s.points[i].x, s.points[i].y) & F_LIGHT)
                    ++n;
            }
            state.flags(x, y) |= F_NUMBERED;
            state.lights(x, y) = n;
        }
    }
}

bool could_place_light(unsigned int flags, int lights) noexcept {
    if (flags & (F_BLACK | F_IMPOSSIBLE)) return false;
    return !(lights > 0);
}

bool could_place_light_xy(const State &state, int x, int y) noexcept {
    return could_place_light(state.flags(x, y), state.lights(x, y));
}

bool try_solve_light(State &state, int ox, int oy, unsigned int flags, int lights) {
    if (lights > 0 || (flags & F_BLACK)) return false;

    int sx = 0, sy = 0, n = 0;
    LitLine lld = list_lights(state, ox, oy, true);
    lld.for_each([&](int lx, int ly) {
        if (state.flags(lx, ly) & F_IMPOSSIBLE) return;
        if (state.lights(lx, ly) > 0) return;
        sx = lx;
        sy = ly;
        ++n;
    });

    if (n == 1) {
        set_light(state, sx, sy, true);
#ifdef SOLVER_DIAGNOSTICS
        debug(("(%d,%d) can only be lit from (%d,%d); setting to LIGHT\n",
               ox, oy, sx, sy));
        if (verbose) debug_state(state);
#endif
        return true;
    }
    return false;
}

bool try_solve_number(State &state, int nx, int ny, unsigned int nflags, int nlights) {
    if (!(nflags & F_NUMBERED)) return false;

    int nl = nlights;
    Surrounds s = get_surrounds(state, nx, ny);
    int ns = s.npoints;

    for (int i = 0; i < s.npoints; ++i) {
        int x = s.points[i].x, y = s.points[i].y;
        unsigned int flags = state.flags(x, y);
        int lights = state.lights(x, y);
        if (flags & F_LIGHT) {
            --nl;
            --ns;
            s.points[i].f |= F_MARK;
        } else if (!could_place_light(flags, lights)) {
            --ns;
            s.points[i].f |= F_MARK;
        }
    }
    if (ns == 0) return false;

    bool ret = false;
    if (nl == 0) {
        state.flags(nx, ny) |= F_NUMBERUSED;
        for (int i = 0; i < s.npoints; ++i) {
            if (!(s.points[i].f & F_MARK)) {
                state.flags(s.points[i].x, s.points[i].y) |= F_IMPOSSIBLE;
                ret = true;
            }
        }
#ifdef SOLVER_DIAGNOSTICS
        std::printf("Clue at (%d,%d) full; setting unlit to IMPOSSIBLE.\n", nx, ny);
        if (verbose) debug_state(state);
#endif
    } else if (nl == ns) {
        state.flags(nx, ny) |= F_NUMBERUSED;
        for (int i = 0; i < s.npoints; ++i) {
            if (!(s.points[i].f & F_MARK)) {
                set_light(state, s.points[i].x, s.points[i].y, true);
                ret = true;
            }
        }
#ifdef SOLVER_DIAGNOSTICS
        std::printf("Clue at (%d,%d) trivial; setting unlit to LIGHT.\n", nx, ny);
        if (verbose) debug_state(state);
#endif
    }
    return ret;
}

struct SetScratch {
    int x = 0;
    int y = 0;
    int n = 0;
};

template <typename Fn>
void try_rule_out(const State &state, int x, int y, Fn &&cb) {
    LitLine lld = list_lights(state, x, y, false);
    lld.for_each([&](int lx, int ly) {
        if (could_place_light_xy(state, lx, ly))
            cb(lx, ly);
    });

    Surrounds s = get_surrounds(state, x, y);
    for (int i = 0; i < s.npoints; ++i) {
        int sx = s.points[i].x, sy = s.points[i].y;
        if (!(state.flags(sx, sy) & F_NUMBERED)) continue;

        Surrounds ss = get_surrounds(state, sx, sy);
        int curr_lights = 0;
        for (int j = 0; j < ss.npoints; ++j) {
            if (state.flags(ss.points[j].x, ss.points[j].y) & F_LIGHT)
                ++curr_lights;
        }
        int tot_lights = state.lights(sx, sy);
        if (curr_lights + 1 == tot_lights) {
            for (int j = 0; j < ss.npoints; ++j) {
                int lx = ss.points[j].x, ly = ss.points[j].y;
                if (lx == x && ly == y) continue;
                if (could_place_light_xy(state, lx, ly))
                    cb(lx, ly);
            }
        }
    }
}

#ifdef SOLVER_DIAGNOSTICS
void debug_scratch(const char *msg, const std::vector<SetScratch> &scratch) {
    debug(("%s scratch (%d elements):\n", msg, static_cast<int>(scratch.size())));
    for (const auto &el : scratch)
        debug(("  (%d,%d) n%d\n", el.x, el.y, el.n));
}
#endif

bool discount_set(State &state, std::vector<SetScratch> &scratch) {
#ifdef SOLVER_DIAGNOSTICS
    if (verbose > 1) debug_scratch("discount_set", scratch);
#endif
    if (scratch.empty()) return false;

    for (auto &el : scratch) {
        try_rule_out(state, el.x, el.y, [&](int, int) { ++el.n; });
    }
#ifdef SOLVER_DIAGNOSTICS
    if (verbose > 1) debug_scratch("discount_set after count", scratch);
#endif

    int besti = -1;
    int bestn = INT_MAX;
    for (int i = 0; i < static_cast<int>(scratch.size()); ++i) {
        if (scratch[i].n < bestn) {
            bestn = scratch[i].n;
            besti = i;
        }
    }
#ifdef SOLVER_DIAGNOSTICS
    if (verbose > 1)
        debug(("best square (%d,%d) with n%d.\n",
               scratch[besti].x, scratch[besti].y, scratch[besti].n));
#endif

    bool didsth = false;
    try_rule_out(state, scratch[besti].x, scratch[besti].y, [&](int dx, int dy) {
        if (state.flags(dx, dy) & F_IMPOSSIBLE) {
#ifdef SOLVER_DIAGNOSTICS
            debug(("Square at (%d,%d) already impossible.\n", dx, dy));
#endif
            return;
        }
#ifdef SOLVER_DIAGNOSTICS
        if (verbose)
            debug(("Checking whether light at (%d,%d) rules out everything in scratch.\n", dx, dy));
#endif
        for (auto &el : scratch) el.n = 0;
        try_rule_out(state, dx, dy, [&](int rx, int ry) {
#ifdef SOLVER_DIAGNOSTICS
            if (verbose) debug(("discount cb: light at (%d,%d)\n", rx, ry));
#endif
            for (auto &el : scratch) {
                if (rx == el.x && ry == el.y) {
                    el.n = 1;
                    return;
                }
            }
        });
        for (const auto &el : scratch) {
            if (el.n == 0) return;
        }
        state.flags(dx, dy) |= F_IMPOSSIBLE;
#ifdef SOLVER_DIAGNOSTICS
        debug(("Set reduction discounted square at (%d,%d):\n", dx, dy));
        if (verbose) debug_state(state);
#endif
        didsth = true;
    });

#ifdef SOLVER_DIAGNOSTICS
    if (didsth)
        debug((" [from square (%d,%d)]\n", scratch[besti].x, scratch[besti].y));
#endif
    return didsth;
}

bool discount_unlit(State &state, int x, int y, std::vector<SetScratch> &scratch) {
#ifdef SOLVER_DIAGNOSTICS
    if (verbose) debug(("Trying to discount for unlit square at (%d,%d).\n", x, y));
    if (verbose > 1) debug_state(state);
#endif
    scratch.clear();
    LitLine lld = list_lights(state, x, y, true);
    lld.for_each([&](int lx, int ly) {
        if (could_place_light_xy(state, lx, ly))
            scratch.push_back({lx, ly, 0});
    });

    bool didsth = discount_set(state, scratch);
#ifdef SOLVER_DIAGNOSTICS
    if (didsth) debug(("  [from unlit square at (%d,%d)].\n", x, y));
#endif
    return didsth;
}

bool discount_clue(State &state, int x, int y, std::vector<SetScratch> &scratch) {
    int m = state.lights(x, y);
    if (m == 0) return false;

#ifdef SOLVER_DIAGNOSTICS
    if (verbose) debug(("Trying to discount for sets at clue (%d,%d).\n", x, y));
    if (verbose > 1) debug_state(state);
#endif

    Surrounds s = get_surrounds(state, x, y);
    Surrounds sempty;
    for (int i = 0; i < s.npoints; ++i) {
        int lx = s.points[i].x, ly = s.points[i].y;
        unsigned int flags = state.flags(lx, ly);
        int lights = state.lights(lx, ly);
        if (flags & F_LIGHT) --m;
        if (could_place_light(flags, lights)) {
            sempty.points[sempty.npoints++] = {lx, ly, 0u};
        }
    }
    int n = sempty.npoints;
    if (n == 0 || m < 0 || m > n) return false;

    bool didsth = false;
    std::unique_ptr<combi_ctx, decltype(&free_combi)> combi(
        new_combi(n - m + 1, n), &free_combi);
    while (next_combi(combi.get())) {
        scratch.clear();
        for (int i = 0; i < combi->r; ++i) {
            const auto &pt = sempty.points[combi->a[i]];
            scratch.push_back({pt.x, pt.y, 0});
        }
        if (discount_set(state, scratch)) didsth = true;
    }
#ifdef SOLVER_DIAGNOSTICS
    if (didsth) debug(("  [from clue at (%d,%d)].\n", x, y));
#endif
    return didsth;
}

unsigned int flags_from_difficulty(int difficulty) noexcept {
    unsigned int sflags = F_SOLVE_FORCEUNIQUE;
    assert(difficulty <= kDiffCount);
    if (difficulty >= 1) sflags |= F_SOLVE_DISCOUNTSETS;
    if (difficulty >= 2) sflags |= F_SOLVE_ALLOWRECURSE;
    return sflags;
}

int solve_sub(State &state, unsigned int solve_flags, int depth, int *maxdepth) {
#ifdef SOLVER_DIAGNOSTICS
    std::printf("solve_sub: depth = %d\n", depth);
#endif
    if (maxdepth && *maxdepth < depth) *maxdepth = depth;
    int maxrecurse = (solve_flags & F_SOLVE_ALLOWRECURSE) ? kMaxRecurse : 0;

    std::vector<SetScratch> sscratch;
    int ret = 0;

    while (true) {
        if (grid_overlap(state)) {
            ret = 0;
            break;
        }
        if (grid_correct(state)) {
            ret = 1;
            break;
        }

        int ncanplace = 0;
        bool didstuff = false;
        for (int x = 0; x < state.w; ++x) {
            for (int y = 0; y < state.h; ++y) {
                unsigned int flags = state.flags(x, y);
                int lights = state.lights(x, y);
                ncanplace += could_place_light(flags, lights) ? 1 : 0;

                if (try_solve_light(state, x, y, flags, lights))
                    didstuff = true;
                if (try_solve_number(state, x, y, flags, lights))
                    didstuff = true;
            }
        }
        if (didstuff) continue;
        if (!ncanplace) {
            ret = 0;
            break;
        }

        if (solve_flags & F_SOLVE_DISCOUNTSETS) {
            sscratch.reserve(static_cast<std::size_t>(state.w + state.h));
            for (int x = 0; x < state.w && !didstuff; ++x) {
                for (int y = 0; y < state.h && !didstuff; ++y) {
                    unsigned int flags = state.flags(x, y);
                    int lights = state.lights(x, y);
                    if (!(flags & F_BLACK) && lights == 0) {
                        if (discount_unlit(state, x, y, sscratch))
                            didstuff = true;
                    } else if (flags & F_NUMBERED) {
                        if (discount_clue(state, x, y, sscratch))
                            didstuff = true;
                    }
                }
            }
        }
        if (didstuff) continue;

        if (depth >= maxrecurse) {
            ret = -1;
            break;
        }

        int bestn = 0, bestx = -1, besty = -1;
        for (int x = 0; x < state.w; ++x) {
            for (int y = 0; y < state.h; ++y) {
                if (!could_place_light(state.flags(x, y), state.lights(x, y)))
                    continue;
                int n = 0;
                LitLine lld = list_lights(state, x, y, true);
                lld.for_each([&](int lx, int ly) {
                    if (state.lights(lx, ly) == 0) ++n;
                });
                if (n > bestn) {
                    bestn = n;
                    bestx = x;
                    besty = y;
                }
            }
        }
        assert(bestn > 0);
        assert(bestx >= 0 && besty >= 0);

        State scopy = state;
#ifdef SOLVER_DIAGNOSTICS
        debug(("Recursing #1: trying (%d,%d) as IMPOSSIBLE\n", bestx, besty));
#endif
        state.flags(bestx, besty) |= F_IMPOSSIBLE;
        int self_soluble = solve_sub(state, solve_flags, depth + 1, maxdepth);

        if (!(solve_flags & F_SOLVE_FORCEUNIQUE) && self_soluble > 0) {
            ret = self_soluble;
            break;
        }

#ifdef SOLVER_DIAGNOSTICS
        debug(("Recursing #2: trying (%d,%d) as LIGHT\n", bestx, besty));
#endif
        set_light(scopy, bestx, besty, true);
        int copy_soluble = solve_sub(scopy, solve_flags, depth + 1, maxdepth);

        if ((solve_flags & F_SOLVE_FORCEUNIQUE) &&
            (copy_soluble < 0 || self_soluble < 0)) {
            ret = -1;
        } else if (copy_soluble <= 0) {
            ret = self_soluble;
        } else if (self_soluble <= 0) {
            state.lights = std::move(scopy.lights);
            state.flags = std::move(scopy.flags);
            ret = copy_soluble;
        } else {
            ret = copy_soluble + self_soluble;
        }
        break;
    }

#ifdef SOLVER_DIAGNOSTICS
    if (ret < 0)
        debug(("solve_sub: depth = %d returning, ran out of recursion.\n", depth));
    else
        debug(("solve_sub: depth = %d returning, %d solutions.\n", depth, ret));
#endif
    return ret;
}

int dosolve(State &state, unsigned int solve_flags, int *maxdepth) {
    for (int x = 0; x < state.w; ++x)
        for (int y = 0; y < state.h; ++y)
            state.flags(x, y) &= ~F_NUMBERUSED;
    return solve_sub(state, solve_flags, 0, maxdepth);
}

int strip_unused_nums(State &state) {
    int n = 0;
    for (int x = 0; x < state.w; ++x) {
        for (int y = 0; y < state.h; ++y) {
            unsigned int f = state.flags(x, y);
            if ((f & F_NUMBERED) && !(f & F_NUMBERUSED)) {
                state.flags(x, y) &= ~F_NUMBERED;
                state.lights(x, y) = 0;
                ++n;
            }
        }
    }
    debug(("Stripped %d unused numbers.\n", n));
    return n;
}

void unplace_lights(State &state) {
    for (int x = 0; x < state.w; ++x) {
        for (int y = 0; y < state.h; ++y) {
            if (state.flags(x, y) & F_LIGHT)
                set_light(state, x, y, false);
            state.flags(x, y) &= ~(F_IMPOSSIBLE | F_NUMBERUSED);
        }
    }
}

bool puzzle_is_good(State &state, int difficulty) {
    int mdepth = 0;
    unsigned int sflags = flags_from_difficulty(difficulty);

    unplace_lights(state);
#ifdef SOLVER_DIAGNOSTICS
    debug(("Trying to solve with difficulty %d (0x%x):\n", difficulty, sflags));
    if (verbose) debug_state(state);
#endif

    int nsol = dosolve(state, sflags, &mdepth);
    if (!(sflags & F_SOLVE_ALLOWRECURSE) && mdepth > 0) {
        debug(("Ignoring recursive puzzle.\n"));
        return false;
    }

    debug(("%d solutions found.\n", nsol));
    return nsol == 1;
}

void legacy_prefs_override(UI &ui_out) {
    static bool initialised = false;
    static int draw_blobs_when_lit = -1;

    if (!initialised) {
        initialised = true;
        draw_blobs_when_lit = getenv_bool("LIGHTUP_LIT_BLOBS", -1);
    }
    if (draw_blobs_when_lit != -1)
        ui_out.draw_blobs_when_lit = (draw_blobs_when_lit != 0);
}

unsigned int tile_flags(const State &state, const UI *ui,
                        int x, int y, bool flashing) {
    unsigned int flags = state.flags(x, y);
    int lights = state.lights(x, y);
    unsigned int ret = 0;

    if (flashing) ret |= DF_FLASH;
    if (ui && ui->cur_visible && x == ui->cur_x && y == ui->cur_y)
        ret |= DF_CURSOR;

    if (flags & F_BLACK) {
        ret |= DF_BLACK;
        if (flags & F_NUMBERED) {
            if (number_wrong(state, x, y))
                ret |= DF_NUMBERWRONG;
            ret |= DF_NUMBERED;
        }
    } else {
        if (lights > 0) ret |= DF_LIT;
        if (flags & F_LIGHT) {
            ret |= DF_LIGHT;
            if (lights > 1) ret |= DF_OVERLAP;
        }
        if (flags & F_IMPOSSIBLE) ret |= DF_IMPOSSIBLE;
    }
    return ret;
}

void tile_redraw(Drawing dr, const DrawState &ds, const UI *ui,
                 const State &state, int x, int y) {
    unsigned int ds_flags = ds.flags(x, y);
    int dx = ds.coord(x), dy = ds.coord(y);
    int ts = ds.tilesize;
    int lit = (ds_flags & DF_FLASH) ? COL_GRID : COL_LIT;

    if (ds_flags & DF_BLACK) {
        dr.rect(dx, dy, ts, ts, COL_BLACK);
        if (ds_flags & DF_NUMBERED) {
            int ccol = (ds_flags & DF_NUMBERWRONG) ? COL_ERROR : COL_LIGHT;
            dr.text(dx + ts / 2, dy + ts / 2, FONT_VARIABLE, ts * 3 / 5,
                    ALIGN_VCENTRE | ALIGN_HCENTRE, ccol,
                    std::to_string(state.lights(x, y)));
        }
    } else {
        dr.rect(dx, dy, ts, ts, (ds_flags & DF_LIT) ? lit : COL_BACKGROUND);
        dr.rect_outline(dx, dy, ts, ts, COL_GRID);
        if (ds_flags & DF_LIGHT) {
            int lcol = (ds_flags & DF_OVERLAP) ? COL_ERROR : COL_LIGHT;
            dr.circle(dx + ts / 2, dy + ts / 2, ds.crad, lcol, COL_BLACK);
        } else if (ds_flags & DF_IMPOSSIBLE) {
            if (!(ds_flags & DF_LIT) || ui->draw_blobs_when_lit) {
                int rlen = ts / 4;
                dr.rect(dx + ts / 2 - rlen / 2, dy + ts / 2 - rlen / 2,
                        rlen, rlen, COL_BLACK);
            }
        }
    }

    if (ds_flags & DF_CURSOR) {
        int coff = ts / 8;
        dr.rect_outline(dx + coff, dy + coff, ts - coff * 2, ts - coff * 2, COL_CURSOR);
    }

    dr.update(dx, dy, ts, ts);
}

MoveResult from_cursor_ret(char *r) noexcept {
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    return MoveResult::no_effect();
}

} // namespace

class LightUpGame final : public Game {
public:
    const char *name() const override { return "Light Up"; }
    const char *winhelp_topic() const override { return "games.lightup"; }
    const char *htmlhelp_topic() const override { return "lightup"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_prefs() const override { return true; }
    bool can_print() const override { return true; }
    int flags() const override { return STYLUS_SUPPORT; }

    std::unique_ptr<GameParams> default_params() const override {
        const auto &p = kPresets[0];
        return std::make_unique<Params>(p.w, p.h, p.blackpc, p.symm, p.difficulty);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        for (const auto &p : kPresets) {
            const char *diff = (p.difficulty == 2) ? "hard" :
                               (p.difficulty == 1) ? "tricky" : "easy";
            out.push_back({
                std::to_string(p.w) + "x" + std::to_string(p.h) + " " + diff,
                std::make_unique<Params>(p.w, p.h, p.blackpc, p.symm, p.difficulty)
            });
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();

        params.w = eat_num(p);
        if (*p == 'x') {
            ++p;
            params.h = eat_num(p);
        }
        if (*p == 'b') {
            ++p;
            params.blackpc = eat_num(p);
        }
        if (*p == 's') {
            ++p;
            params.symm = eat_num(p);
        } else {
            if (params.symm == SYMM_ROT4 && params.w != params.h)
                params.symm = SYMM_ROT2;
        }
        params.difficulty = 0;
        if (*p == 'r') {
            params.difficulty = 2;
            ++p;
        }
        if (*p == 'd') {
            ++p;
            params.difficulty = eat_num(p);
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (full) {
            return std::to_string(p.w) + "x" + std::to_string(p.h) +
                   "b" + std::to_string(p.blackpc) +
                   "s" + std::to_string(p.symm) +
                   "d" + std::to_string(p.difficulty);
        }
        return std::to_string(p.w) + "x" + std::to_string(p.h);
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::integer("%age of black squares", p.blackpc),
            ConfigField::choices("Symmetry",
                ":None:2-way mirror:2-way rotational:4-way mirror:4-way rotational",
                p.symm),
            ConfigField::choices("Difficulty", ":Easy:Tricky:Hard", p.difficulty),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            std::atoi(cfg[2].sval.c_str()),
            cfg[3].selected,
            cfg[4].selected);
    }

    const char *validate_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 2 || p.h < 2)
            return "Width and height must be at least 2";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";
        if (full) {
            if (p.blackpc < 5 || p.blackpc > 100)
                return "Percentage of black squares must be between 5% and 100%";
            if (p.w != p.h && p.symm == SYMM_ROT4)
                return "4-fold symmetry is only available with square grids";
            if ((p.symm == SYMM_ROT4 || p.symm == SYMM_REF4) && p.w < 3 && p.h < 3)
                return "Width or height must be at least 3 for 4-way symmetry";
            if (p.symm < 0 || p.symm >= SYMM_MAX)
                return "Unknown symmetry type";
            if (p.difficulty < 0 || p.difficulty > kDiffCount)
                return "Unknown difficulty level";
        }
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        Params params = static_cast<const Params &>(gp);
        State news(params);
        int wh = params.w * params.h;

        std::vector<int> numindices(static_cast<std::size_t>(wh));
        std::iota(numindices.begin(), numindices.end(), 0);
        rs.shuffle(std::span<int>(numindices));

        bool found = false;
        while (!found) {
            for (int i = 0; i < kMaxGridGenTries; ++i) {
                set_blacks(news, params, rs);
                place_lights(news, rs);
                debug(("Generating initial grid.\n"));
                place_numbers(news);
                if (!puzzle_is_good(news, params.difficulty)) continue;

                State copys = news;
                strip_unused_nums(copys);
                if (puzzle_is_good(copys, params.difficulty)) {
                    news = std::move(copys);
                } else {
                    debug(("Stripped grid is not good, reverting.\n"));
                }

                for (int j = 0; j < wh; ++j) {
                    int y = numindices[j] / params.w;
                    int x = numindices[j] % params.w;
                    if (!(news.flags(x, y) & F_NUMBERED)) continue;
                    int num = news.lights(x, y);
                    news.lights(x, y) = 0;
                    news.flags(x, y) &= ~F_NUMBERED;
                    if (!puzzle_is_good(news, params.difficulty)) {
                        news.lights(x, y) = num;
                        news.flags(x, y) |= F_NUMBERED;
                    } else {
                        debug(("Removed (%d,%d) still soluble.\n", x, y));
                    }
                }

                if (params.difficulty > 0 && puzzle_is_good(news, params.difficulty - 1)) {
                    debug(("Maximally-hard puzzle still not hard enough, skipping.\n"));
                    continue;
                }

                found = true;
                break;
            }
            if (!found) {
                if (params.blackpc < 90) params.blackpc += 5;
                debug(("New black layout %d%%.\n", params.blackpc));
            }
        }

        std::string ret;
        ret.reserve(static_cast<std::size_t>(wh));
        int run = 0;
        for (int y = 0; y < params.h; ++y) {
            for (int x = 0; x < params.w; ++x) {
                if (news.flags(x, y) & F_BLACK) {
                    if (run) {
                        ret.push_back(static_cast<char>(('a' - 1) + run));
                        run = 0;
                    }
                    if (news.flags(x, y) & F_NUMBERED)
                        ret.push_back(static_cast<char>('0' + news.lights(x, y)));
                    else
                        ret.push_back('B');
                } else {
                    if (run == 26) {
                        ret.push_back(static_cast<char>(('a' - 1) + run));
                        run = 0;
                    }
                    ++run;
                }
            }
        }
        if (run) ret.push_back(static_cast<char>(('a' - 1) + run));
        assert(static_cast<int>(ret.size()) <= wh);
        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::size_t pos = 0;
        int i = 0;
        for (; i < p.w * p.h; ++i) {
            if (pos >= desc.size())
                return "Game description shorter than expected";
            char c = desc[pos++];
            if (c >= '0' && c <= '4') {
                // OK
            } else if (c == 'B') {
                // OK
            } else if (c >= 'a' && c <= 'z') {
                i += c - 'a';
            } else {
                return "Game description contained unexpected character";
            }
        }
        if (pos < desc.size() || i > p.w * p.h)
            return "Game description longer than expected";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto ret = std::make_unique<State>(p);
        std::size_t pos = 0;
        int run = 0;

        for (int y = 0; y < p.h; ++y) {
            for (int x = 0; x < p.w; ++x) {
                char c = '\0';
                if (run == 0) {
                    assert(pos < desc.size());
                    c = desc[pos++];
                    assert(c != 'S');
                    if (c >= 'a' && c <= 'z')
                        run = c - 'a' + 1;
                }
                if (run > 0) {
                    c = 'S';
                    --run;
                }
                switch (c) {
                    case '0': case '1': case '2': case '3': case '4':
                        ret->flags(x, y) |= F_NUMBERED;
                        ret->lights(x, y) = c - '0';
                        [[fallthrough]];
                    case 'B':
                        ret->flags(x, y) |= F_BLACK;
                        break;
                    case 'S':
                        break;
                    default:
                        assert(!"Malformed desc.");
                        break;
                }
            }
        }
        assert(pos == desc.size());
        return ret;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &curr_gs,
                                     const char *, const char **error) const override {
        const auto &orig = static_cast<const State &>(orig_gs);
        const auto &curr = static_cast<const State &>(curr_gs);
        unsigned int sflags = F_SOLVE_ALLOWRECURSE | F_SOLVE_DISCOUNTSETS;

        State solved = curr;
        if (dosolve(solved, sflags, nullptr) <= 0) {
            solved = orig;
            if (dosolve(solved, sflags, nullptr) <= 0) {
                if (error) *error = "Unable to find a solution to this puzzle.";
                return std::nullopt;
            }
        }

        std::string move = "S";
        for (int x = 0; x < curr.w; ++x) {
            for (int y = 0; y < curr.h; ++y) {
                unsigned int oldflags = curr.flags(x, y);
                unsigned int solvedflags = solved.flags(x, y);
                if ((oldflags & F_LIGHT) != (solvedflags & F_LIGHT))
                    move += ";L" + std::to_string(x) + "," + std::to_string(y);
                else if ((oldflags & F_IMPOSSIBLE) != (solvedflags & F_IMPOSSIBLE))
                    move += ";I" + std::to_string(x) + "," + std::to_string(y);
            }
        }
        return move;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.w, h = st.h, W = w + 1, H = h + 1;
        std::string ret;
        ret.reserve(static_cast<std::size_t>((h + H) * (w + W + 1)));

        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                ret.push_back('+');
                if (x < w) ret.push_back('-');
            }
            ret.push_back('\n');
            if (y < h) {
                for (int x = 0; x < W; ++x) {
                    ret.push_back('|');
                    if (x < w) {
                        unsigned int f = st.flags(x, y);
                        int lights = st.lights(x, y);
                        if (f & F_BLACK) {
                            ret.push_back((f & F_NUMBERED) ? static_cast<char>('0' + lights) : '#');
                        } else if (f & F_LIGHT) {
                            ret.push_back('L');
                        } else if (f & F_IMPOSSIBLE) {
                            ret.push_back('x');
                        } else if (lights > 0) {
                            ret.push_back('.');
                        } else {
                            ret.push_back(' ');
                        }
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
        ui->draw_blobs_when_lit = true;
        legacy_prefs_override(*ui);
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        const auto &ui = static_cast<const UI &>(gui);
        return {
            ConfigField::boolean("Draw non-light marks even when lit",
                                 ui.draw_blobs_when_lit, "show-lit-blobs"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        static_cast<UI &>(gui).draw_blobs_when_lit = cfg[0].bval;
    }

    void changed_state(GameUI &gui, const GameState &, const GameState &new_gs) const override {
        if (static_cast<const State &>(new_gs).completed)
            static_cast<UI &>(gui).cur_visible = false;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs,
                                  int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &st = static_cast<const State &>(gs);
        if (!ui.cur_visible) return "";
        unsigned int flags = st.flags(ui.cur_x, ui.cur_y);
        if (button == CURSOR_SELECT) {
            if (flags & (F_BLACK | F_IMPOSSIBLE)) return "";
            return (flags & F_LIGHT) ? "Clear" : "Light";
        }
        if (button == CURSOR_SELECT2) {
            if (flags & (F_BLACK | F_LIGHT)) return "";
            return (flags & F_IMPOSSIBLE) ? "Clear" : "Mark";
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        enum { NONE, FLIP_LIGHT, FLIP_IMPOSSIBLE } action = NONE;
        int cx = -1, cy = -1;
        MoveResult nullret = MoveResult::no_effect();
        bool stylus = (button & MOD_STYLUS) != 0;

        button = STRIP_BUTTON_MODIFIERS(button);

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            if (ui.cur_visible) nullret = MoveResult::ui_update();
            ui.cur_visible = false;
            cx = ds.from_coord(x);
            cy = ds.from_coord(y);
            action = (button == LEFT_BUTTON) ? FLIP_LIGHT : FLIP_IMPOSSIBLE;
        } else if (IS_CURSOR_SELECT(button) || button == 'i' || button == 'I') {
            if (ui.cur_visible) {
                cx = ui.cur_x;
                cy = ui.cur_y;
                action = (button == 'i' || button == 'I' || button == CURSOR_SELECT2)
                         ? FLIP_IMPOSSIBLE : FLIP_LIGHT;
            }
            ui.cur_visible = true;
        } else if (IS_CURSOR_MOVE(button)) {
            nullret = from_cursor_ret(
                move_cursor(button, &ui.cur_x, &ui.cur_y, st.w, st.h, false, &ui.cur_visible));
        } else {
            return MoveResult::unused();
        }

        if (action == NONE) return nullret;

        if (cx < 0 || cy < 0 || cx >= st.w || cy >= st.h)
            return nullret;
        unsigned int flags = st.flags(cx, cy);
        if (flags & F_BLACK)
            return nullret;

        char c = '\0';
        if (action == FLIP_LIGHT) {
            if (stylus) {
                c = (flags & (F_IMPOSSIBLE | F_LIGHT)) ? 'I' : 'L';
            } else {
                if (flags & F_IMPOSSIBLE) return nullret;
                c = 'L';
            }
        } else {
            if (stylus) {
                c = (flags & (F_IMPOSSIBLE | F_LIGHT)) ? 'L' : 'I';
            } else {
                if (flags & F_LIGHT) return nullret;
                c = 'I';
            }
        }
        return MoveResult::move(std::string(1, c) + std::to_string(cx) + "," + std::to_string(cy));
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move) const override {
        if (move.empty()) return nullptr;

        auto ret = std::make_unique<State>(static_cast<const State &>(gs));
        std::string mstr(move);
        const char *p = mstr.c_str();

        while (*p) {
            char c = *p;
            if (c == 'S') {
                ret->used_solve = true;
                ++p;
            } else if (c == 'L' || c == 'I') {
                ++p;
                int x = 0, y = 0, n = 0;
                if (std::sscanf(p, "%d,%d%n", &x, &y, &n) != 2 ||
                    x < 0 || y < 0 || x >= ret->w || y >= ret->h)
                    return nullptr;

                unsigned int flags = ret->flags(x, y);
                if (flags & F_BLACK) return nullptr;

                if (c == 'L') {
                    ret->flags(x, y) &= ~F_IMPOSSIBLE;
                    set_light(*ret, x, y, !(flags & F_LIGHT));
                } else {
                    set_light(*ret, x, y, false);
                    ret->flags(x, y) ^= F_IMPOSSIBLE;
                }
                p += n;
            } else {
                return nullptr;
            }

            if (*p == ';')
                ++p;
            else if (*p)
                return nullptr;
        }
        if (grid_correct(*ret)) ret->completed = true;
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *,
                      int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int border = tilesize / 2;
        x = tilesize * p.w + 2 * border;
        y = tilesize * p.h + 2 * border;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &,
                  int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        ds.tilesize = tilesize;
        ds.crad = 3 * (tilesize - 1) / 8;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3] = {0.0f, 0.0f, 0.0f};
        frontend_default_colour(fe, bg);

        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_BLACK]      = {0.0f, 0.0f, 0.0f};
        ret[COL_LIGHT]      = {1.0f, 1.0f, 1.0f};
        ret[COL_CURSOR]     = {bg[0] / 2.0f, bg[1] / 2.0f, bg[2] / 2.0f};
        ret[COL_GRID]       = {bg[0] / 1.5f, bg[1] / 1.5f, bg[2] / 1.5f};
        ret[COL_ERROR]      = {1.0f, 0.25f, 0.25f};
        ret[COL_LIT]        = {1.0f, 1.0f, 0.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = st.w;
        ds->h = st.h;
        ds->flags.resize(st.w, st.h, ~0u);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);
        const auto *ui = static_cast<const UI *>(gui);

        bool flashing = flashtime != 0.0f &&
                        static_cast<int>(flashtime * 3 / kFlashTime) != 1;

        if (!ds.started) {
            dr.rect_outline(ds.coord(0) - 1, ds.coord(0) - 1,
                            ds.tilesize * ds.w + 2, ds.tilesize * ds.h + 2,
                            COL_GRID);
            dr.update(0, 0,
                      ds.tilesize * ds.w + 2 * ds.border(),
                      ds.tilesize * ds.h + 2 * ds.border());
            ds.started = true;
        }

        for (int x = 0; x < ds.w; ++x) {
            for (int y = 0; y < ds.h; ++y) {
                unsigned int df = tile_flags(st, ui, x, y, flashing);
                if (df != ds.flags(x, y)) {
                    ds.flags(x, y) = df;
                    tile_redraw(dr, ds, ui, st, x, y);
                }
            }
        }
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed &&
            !oldst.used_solve && !newst.used_solve)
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

    void print(Drawing dr, const GameState &gs, const GameUI *,
               int tilesize) const override {
        const auto &st = static_cast<const State &>(gs);
        int ink = print_mono_colour(dr.raw(), 0);
        int paper = print_mono_colour(dr.raw(), 1);

        DrawState ds;
        ds.tilesize = tilesize;
        ds.crad = 3 * (tilesize - 1) / 8;

        print_line_width(dr.raw(), tilesize / 16);
        dr.rect_outline(ds.coord(0), ds.coord(0), tilesize * st.w, tilesize * st.h, ink);

        print_line_width(dr.raw(), tilesize / 24);
        for (int x = 1; x < st.w; ++x)
            dr.line(ds.coord(x), ds.coord(0), ds.coord(x), ds.coord(st.h), ink);
        for (int y = 1; y < st.h; ++y)
            dr.line(ds.coord(0), ds.coord(y), ds.coord(st.w), ds.coord(y), ink);

        for (int y = 0; y < st.h; ++y) {
            for (int x = 0; x < st.w; ++x) {
                unsigned int df = tile_flags(st, nullptr, x, y, false);
                int dx = ds.coord(x), dy = ds.coord(y);
                if (df & DF_BLACK) {
                    dr.rect(dx, dy, tilesize, tilesize, ink);
                    if (df & DF_NUMBERED) {
                        dr.text(dx + tilesize / 2, dy + tilesize / 2,
                                FONT_VARIABLE, tilesize * 3 / 5,
                                ALIGN_VCENTRE | ALIGN_HCENTRE, paper,
                                std::to_string(st.lights(x, y)));
                    }
                } else if (df & DF_LIGHT) {
                    dr.circle(dx + tilesize / 2, dy + tilesize / 2, ds.crad, -1, ink);
                }
            }
        }
    }
};

} // namespace puzzles::lightup_game

PUZZLES_REGISTER_GAME(lightup, puzzles::lightup_game::LightUpGame)

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::lightup_game;
    LightUpGame game;
    const char *progname = argv[0];
    char *id = nullptr;
    int really_verbose = 0;

    while (--argc > 0) {
        char *p = *++argv;
        if (std::strcmp(p, "-v") == 0) {
            ++really_verbose;
        } else if (*p == '-') {
            std::fprintf(stderr, "%s: unrecognised option `%s'\n", progname, p);
            return 1;
        } else {
            id = p;
        }
    }

    if (!id) {
        std::fprintf(stderr, "usage: %s [-v] <game_id>\n", progname);
        return 1;
    }

    char *desc = std::strchr(id, ':');
    if (!desc) {
        std::fprintf(stderr, "%s: game id expects a colon in it\n", progname);
        return 1;
    }
    *desc++ = '\0';

    auto params = game.default_params();
    game.decode_params(*params, id);
    if (const char *err = game.validate_desc(*params, desc)) {
        std::fprintf(stderr, "%s: %s\n", progname, err);
        return 1;
    }

    auto gs = game.new_game(nullptr, *params, desc);
    auto &st = *static_cast<State *>(gs.get());

    int nsol = 0, diff = 0;
    unsigned int sflags = 0;
    for (diff = 0; diff <= kDiffCount; ++diff) {
        std::printf("\nSolving with difficulty %d.\n", diff);
        sflags = flags_from_difficulty(diff);
        unplace_lights(st);
        nsol = dosolve(st, sflags, nullptr);
        if (nsol == 1) break;
    }

    std::printf("\n");
    if (nsol == 0) {
        std::printf("Puzzle has no solution.\n");
    } else if (nsol < 0) {
        std::printf("Unable to find a unique solution.\n");
    } else if (nsol > 1) {
        std::printf("Puzzle has multiple solutions.\n");
    } else {
        verbose = really_verbose;
        unplace_lights(st);
        std::printf("Puzzle has difficulty %d: solving...\n", diff);
        dosolve(st, sflags, nullptr);
        std::printf("%s", game.text_format(st).c_str());
    }

    return 0;
}

#endif
