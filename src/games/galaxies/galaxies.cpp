/*
 * galaxies.cpp: implementation of 'Tentai Show' from Nikoli,
 *               also sometimes called 'Spiral Galaxies'.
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
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::galaxies_game {

#ifdef DEBUGGING
#define solvep debug
#elif defined STANDALONE_SOLVER
static bool solver_show_working = false;
#define solvep(x) do { if (solver_show_working) { std::printf x; } } while (0)
#else
#define solvep(x) ((void)0)
#endif

#ifdef STANDALONE_PICTURE_GENERATOR
static std::vector<int> picture;
#endif

enum Colour {
    COL_BACKGROUND,
    COL_WHITEBG,
    COL_BLACKBG,
    COL_WHITEDOT,
    COL_BLACKDOT,
    COL_GRID,
    COL_EDGE,
    COL_ARROW,
    COL_CURSOR,
    NCOLOURS
};

#define DIFFLIST(A)             \
    A(NORMAL,Normal,n)          \
    A(UNREASONABLE,Unreasonable,u)

#define ENUM(upper,title,lower) DIFF_ ## upper,
#define TITLE(upper,title,lower) #title,
#define ENCODE(upper,title,lower) #lower
#define CONFIG(upper,title,lower) ":" #title
enum { DIFFLIST(ENUM)
    DIFF_IMPOSSIBLE, DIFF_AMBIGUOUS, DIFF_UNFINISHED, DIFF_MAX };
static const char *const galaxies_diffnames[] = {
    DIFFLIST(TITLE) "Impossible", "Ambiguous", "Unfinished" };
static const char galaxies_diffchars[] = DIFFLIST(ENCODE);
#define DIFFCONFIG DIFFLIST(CONFIG)

struct Params : Cloneable<Params, GameParams> {
    int w = 7;
    int h = 7;
    int diff = DIFF_NORMAL;

    Params() = default;
    Params(int w_, int h_, int diff_) : w(w_), h(h_), diff(diff_) {}
};

enum SpaceType { s_tile, s_edge, s_vertex };

constexpr unsigned int F_DOT        = 1;
constexpr unsigned int F_EDGE_SET   = 2;
constexpr unsigned int F_TILE_ASSOC = 4;
constexpr unsigned int F_DOT_BLACK  = 8;
constexpr unsigned int F_MARK       = 16;
constexpr unsigned int F_REACHABLE  = 32;
constexpr unsigned int F_SCRATCH    = 64;
constexpr unsigned int F_MULTIPLE   = 128;
constexpr unsigned int F_DOT_HOLD   = 256;
constexpr unsigned int F_GOOD       = 512;

constexpr unsigned int IMPOSSIBLE_QUITS = 1;
constexpr unsigned int GP_DOTS          = 1;

constexpr float kFlashTime = 0.15f;
constexpr int kPreferredTileSize = 32;
constexpr int kGenerateTries = 10;
constexpr int kMaxRecurse = 5;

struct Space {
    int x = 0;
    int y = 0;
    int type = s_tile;
    unsigned int flags = 0;
    int dotx = 0;
    int doty = 0;
    int nassoc = 0;
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int sx = 0;
    int sy = 0;
    Grid2D<Space> grid;
    bool completed = false;
    bool used_solve = false;
    std::vector<int> dots;

    midend *me = nullptr;
    int cdiff = -1;

    bool in_grid(int x, int y) const noexcept {
        return x >= 0 && y >= 0 && x < sx && y < sy;
    }
    bool in_ui(int x, int y) const noexcept {
        return x > 0 && y > 0 && x < sx - 1 && y < sy - 1;
    }
    Space &space_at(int x, int y) noexcept { return grid(x, y); }
    const Space &space_at(int x, int y) const noexcept { return grid(x, y); }
    Space &dot_at(int i) noexcept { return grid[dots[static_cast<std::size_t>(i)]]; }
    const Space &dot_at(int i) const noexcept { return grid[dots[static_cast<std::size_t>(i)]]; }
    int ndots() const noexcept { return static_cast<int>(dots.size()); }
};

struct UI : GameUI {
    bool dragging = false;
    int dx = 0, dy = 0;
    int dotx = 0, doty = 0;
    int srcx = 0, srcy = 0;
    int cur_x = 1, cur_y = 1;
    bool cur_visible = false;
};

struct DrawState : GameDrawState {
    ::drawing *dr = nullptr;
    bool started = false;
    int w = 0, h = 0;
    int tilesize = 0;
    Grid2D<unsigned long> grid;
    Grid2D<int> dx;
    Grid2D<int> dy;
    blitter *bl = nullptr;
    blitter *blmirror = nullptr;

    bool dragging = false;
    int dragx = 0, dragy = 0, oppx = 0, oppy = 0;

    std::vector<int> colour_scratch;

    int cx = 0, cy = 0;
    bool cur_visible = false;
    blitter *cur_bl = nullptr;

    ~DrawState() override {
        if (cur_bl) blitter_free(dr, cur_bl);
        if (blmirror) blitter_free(dr, blmirror);
        if (bl) blitter_free(dr, bl);
    }

    int dot_size() const noexcept { return tilesize / 4; }
    int edge_thickness() const noexcept { return std::max(tilesize / 16, 2); }
    int border() const noexcept { return tilesize; }
    int coord(int c) const noexcept { return c * tilesize + border(); }
    int scoord(int c) const noexcept { return (c * tilesize) / 2 + border(); }
    int from_coord(int c) const noexcept { return (c - border()) / tilesize; }
    float from_coord_f(float c) const noexcept { return (c - static_cast<float>(border())) / static_cast<float>(tilesize); }
    int draw_width() const noexcept { return border() * 2 + w * tilesize; }
    int draw_height() const noexcept { return border() * 2 + h * tilesize; }
    int cursor_size() const noexcept { return dot_size(); }
};

namespace {

constexpr std::array<std::tuple<int, int, int>, 6> kPresets = {{
    { 7,  7, DIFF_NORMAL },
    { 7,  7, DIFF_UNREASONABLE },
    { 10, 10, DIFF_NORMAL },
    { 10, 10, DIFF_UNREASONABLE },
    { 15, 15, DIFF_NORMAL },
    { 15, 15, DIFF_UNREASONABLE },
}};

constexpr bool is_vertical_edge(int x) noexcept { return (x % 2) == 0; }

bool check_complete(const State &state, DisjointSet *dsf, int *colours);
int solver_state_inner(State &state, int maxdiff, int depth);
int solver_state(State &state, int maxdiff);
int solver_obvious(State &state);
int solver_obvious_dot(State &state, Space &dot);
const Space *space_opposite_dot(const State &state, const Space &sp, const Space &dot);
Space *space_opposite_dot(State &state, const Space &sp, const Space &dot);
const Space *tile_opposite(const State &state, const Space &sp);
Space *tile_opposite(State &state, const Space &sp);
std::string format_state_text(const State &state);
std::string encode_game(const State &state);
std::string encode_params_str(const Params &p, bool full);

void add_dot(Space &sp) {
    assert(!(sp.flags & F_DOT));
    sp.flags |= F_DOT;
    sp.nassoc = 0;
}

void remove_dot(Space &sp) {
    assert(sp.flags & F_DOT);
    sp.flags &= ~F_DOT;
}

void remove_assoc(State &state, Space &tile) {
    if (tile.flags & F_TILE_ASSOC) {
        state.space_at(tile.dotx, tile.doty).nassoc--;
        tile.flags &= ~F_TILE_ASSOC;
        tile.dotx = -1;
        tile.doty = -1;
    }
}

void remove_assoc_with_opposite(State &state, Space &tile) {
    if (!(tile.flags & F_TILE_ASSOC))
        return;

    Space *opposite = tile_opposite(state, tile);
    remove_assoc(state, tile);

    if (opposite != nullptr && opposite != &tile) {
        remove_assoc(state, *opposite);
    }
}

void add_assoc(State &state, Space &tile, Space &dot) {
    remove_assoc(state, tile);

#ifdef STANDALONE_PICTURE_GENERATOR
    if (!picture.empty())
        assert(!picture[static_cast<std::size_t>((tile.y / 2) * state.w + (tile.x / 2))] ==
               !(dot.flags & F_DOT_BLACK));
#endif
    tile.flags |= F_TILE_ASSOC;
    tile.dotx = dot.x;
    tile.doty = dot.y;
    dot.nassoc++;
}

bool ok_to_add_assoc_with_opposite_internal(const State &state, const Space &tile,
                                            const Space *opposite) {
    if (tile.type != s_tile) return false;
    if (tile.flags & F_DOT) return false;
    if (opposite == nullptr) return false;
    if (opposite->flags & F_DOT) return false;

    std::vector<int> colors(static_cast<std::size_t>(state.w * state.h));
    check_complete(state, nullptr, colors.data());

    if (colors[static_cast<std::size_t>((tile.y - 1) / 2 * state.w + (tile.x - 1) / 2)])
        return false;
    if (colors[static_cast<std::size_t>((opposite->y - 1) / 2 * state.w + (opposite->x - 1) / 2)])
        return false;

    return true;
}

#ifndef EDITOR
bool ok_to_add_assoc_with_opposite(const State &state, const Space &tile, const Space &dot) {
    const Space *opposite = space_opposite_dot(state, tile, dot);
    return ok_to_add_assoc_with_opposite_internal(state, tile, opposite);
}
#endif

void add_assoc_with_opposite(State &state, Space &tile, Space &dot) {
    Space *opposite = space_opposite_dot(state, tile, dot);
    if (opposite && ok_to_add_assoc_with_opposite_internal(state, tile, opposite)) {
        remove_assoc_with_opposite(state, tile);
        add_assoc(state, tile, dot);
        remove_assoc_with_opposite(state, *opposite);
        add_assoc(state, *opposite, dot);
    }
}

#ifndef EDITOR
const Space *sp2dot(const State &state, int x, int y) {
    const Space &sp = state.space_at(x, y);
    if (!(sp.flags & F_TILE_ASSOC)) return nullptr;
    return &state.space_at(sp.dotx, sp.doty);
}
#endif

std::string encode_params_str(const Params &p, bool full) {
    std::string ret = std::to_string(p.w) + "x" + std::to_string(p.h);
    if (full) {
        ret.push_back('d');
        ret.push_back(galaxies_diffchars[p.diff]);
    }
    return ret;
}

std::string format_state_text(const State &state) {
#ifdef EDITOR
    Params par(state.w, state.h, DIFF_MAX);
    return encode_params_str(par, false) + ":" + encode_game(state);
#else
    std::string ret;
    ret.reserve(static_cast<std::size_t>((state.sx + 1) * state.sy));

    for (int y = 0; y < state.sy; ++y) {
        for (int x = 0; x < state.sx; ++x) {
            const Space &sp = state.space_at(x, y);
            if (sp.flags & F_DOT) {
                ret.push_back('o');
            } else {
                switch (sp.type) {
                    case s_tile:
                        if (sp.flags & F_TILE_ASSOC) {
                            const Space *dot = sp2dot(state, sp.x, sp.y);
                            if (dot && (dot->flags & F_DOT))
                                ret.push_back((dot->flags & F_DOT_BLACK) ? 'B' : 'W');
                            else
                                ret.push_back('?');
                        } else {
                            ret.push_back(' ');
                        }
                        break;
                    case s_vertex:
                        ret.push_back('+');
                        break;
                    case s_edge:
                        if (sp.flags & F_EDGE_SET)
                            ret.push_back(is_vertical_edge(x) ? '|' : '-');
                        else
                            ret.push_back(' ');
                        break;
                    default:
                        assert(!"shouldn't get here!");
                }
            }
        }
        ret.push_back('\n');
    }
    return ret;
#endif
}

void dbg_state(const State &state) {
#ifdef DEBUGGING
    std::string temp = format_state_text(state);
    debug(("%s\n", temp.c_str()));
#else
    (void)state;
#endif
}

template <typename Fn>
int foreach_sub(State &state, Fn &&cb, unsigned int f, int startx, int starty) {
    bool progress = false, impossible = false;
    for (int y = starty; y < state.sy; y += 2) {
        for (int x = startx; x < state.sx; x += 2) {
            int ret = cb(state, state.space_at(x, y));
            if (ret == -1) {
                if (f & IMPOSSIBLE_QUITS) return -1;
                impossible = true;
            } else if (ret == 1) {
                progress = true;
            }
        }
    }
    return impossible ? -1 : progress ? 1 : 0;
}

template <typename Fn>
int foreach_tile(State &state, Fn &&cb, unsigned int f) {
    return foreach_sub(state, std::forward<Fn>(cb), f, 1, 1);
}

template <typename Fn>
int foreach_edge(State &state, Fn &&cb, unsigned int f) {
    int ret1 = foreach_sub(state, cb, f, 0, 1);
    int ret2 = foreach_sub(state, cb, f, 1, 0);
    if (ret1 == -1 || ret2 == -1) return -1;
    return (ret1 || ret2) ? 1 : 0;
}

const Space *space_opposite_dot(const State &state, const Space &sp, const Space &dot) {
    int dx = sp.x - dot.x;
    int dy = sp.y - dot.y;
    int tx = dot.x - dx;
    int ty = dot.y - dy;
    if (!state.in_grid(tx, ty)) return nullptr;
    const Space &sp2 = state.space_at(tx, ty);
    assert(sp2.type == sp.type);
    return &sp2;
}

Space *space_opposite_dot(State &state, const Space &sp, const Space &dot) {
    int dx = sp.x - dot.x;
    int dy = sp.y - dot.y;
    int tx = dot.x - dx;
    int ty = dot.y - dy;
    if (!state.in_grid(tx, ty)) return nullptr;
    Space &sp2 = state.space_at(tx, ty);
    assert(sp2.type == sp.type);
    return &sp2;
}

const Space *tile_opposite(const State &state, const Space &sp) {
    assert(sp.flags & F_TILE_ASSOC);
    const Space &dot = state.space_at(sp.dotx, sp.doty);
    return space_opposite_dot(state, sp, dot);
}

Space *tile_opposite(State &state, const Space &sp) {
    assert(sp.flags & F_TILE_ASSOC);
    const Space &dot = state.space_at(sp.dotx, sp.doty);
    return space_opposite_dot(state, sp, dot);
}

bool dotfortile(const State &state, const Space &tile, const Space &dot) {
    const Space *tile_opp = space_opposite_dot(state, tile, dot);
    if (!tile_opp) return false;
    if ((tile_opp->flags & F_TILE_ASSOC) &&
        (tile_opp->dotx != dot.x || tile_opp->doty != dot.y))
        return false;
    return true;
}

void adjacencies(State &state, const Space &sp,
                 std::array<Space *, 4> &a1s, std::array<Space *, 4> &a2s) {
    static constexpr std::array<int, 4> dxs = {-1, 1, 0, 0};
    static constexpr std::array<int, 4> dys = {0, 0, -1, 1};

    for (int n = 0; n < 4; ++n) {
        int x = sp.x + dxs[n];
        int y = sp.y + dys[n];
        if (state.in_grid(x, y)) {
            a1s[n] = &state.space_at(x, y);
            x += dxs[n];
            y += dys[n];
            a2s[n] = state.in_grid(x, y) ? &state.space_at(x, y) : nullptr;
        } else {
            a1s[n] = a2s[n] = nullptr;
        }
    }
}

bool outline_tile_fordot(State &state, Space &tile, bool mark) {
    std::array<Space *, 4> tadj{}, eadj{};
    bool didsth = false;

    assert(tile.type == s_tile);
    adjacencies(state, tile, eadj, tadj);
    for (int i = 0; i < 4; ++i) {
        if (!eadj[i]) continue;

        bool edge = (eadj[i]->flags & F_EDGE_SET) != 0;
        bool same = false;
        if (tadj[i]) {
            if (!(tile.flags & F_TILE_ASSOC))
                same = !(tadj[i]->flags & F_TILE_ASSOC);
            else
                same = ((tadj[i]->flags & F_TILE_ASSOC) &&
                        tile.dotx == tadj[i]->dotx &&
                        tile.doty == tadj[i]->doty);
        }

        if (!edge && !same) {
            if (mark) eadj[i]->flags |= F_EDGE_SET;
            didsth = true;
        } else if (edge && same) {
            if (mark) eadj[i]->flags &= ~F_EDGE_SET;
            didsth = true;
        }
    }
    return didsth;
}

void tiles_from_edge(State &state, const Space &sp, Space *ts[2]) {
    int xs[2], ys[2];
    if (is_vertical_edge(sp.x)) {
        xs[0] = sp.x - 1; ys[0] = sp.y;
        xs[1] = sp.x + 1; ys[1] = sp.y;
    } else {
        xs[0] = sp.x; ys[0] = sp.y - 1;
        xs[1] = sp.x; ys[1] = sp.y + 1;
    }
    ts[0] = state.in_grid(xs[0], ys[0]) ? &state.space_at(xs[0], ys[0]) : nullptr;
    ts[1] = state.in_grid(xs[1], ys[1]) ? &state.space_at(xs[1], ys[1]) : nullptr;
}

std::string diff_game(const State &src, const State &dest, bool issolve, int set_cdiff) {
    std::string move;
    const char *sep = "";
    char achar = issolve ? 'a' : 'A';

    assert(src.sx == dest.sx && src.sy == dest.sy);

    if (issolve) {
        move.push_back('S');
        sep = ";";
    }
#ifdef EDITOR
    if (set_cdiff >= 0) {
        move += sep;
        switch (set_cdiff) {
            case DIFF_IMPOSSIBLE: move += "II"; break;
            case DIFF_AMBIGUOUS:  move += "IA"; break;
            case DIFF_UNFINISHED: move += "IU"; break;
            default:
                move.push_back('i');
                move.push_back(galaxies_diffchars[set_cdiff]);
                break;
        }
        sep = ";";
    }
#else
    (void)set_cdiff;
#endif

    for (int x = 0; x < src.sx; ++x) {
        for (int y = 0; y < src.sy; ++y) {
            const Space &sps = src.space_at(x, y);
            const Space &spd = dest.space_at(x, y);
            assert(sps.type == spd.type);

            std::string entry;
            if (sps.type == s_tile) {
                if ((sps.flags & F_TILE_ASSOC) && (spd.flags & F_TILE_ASSOC)) {
                    if (sps.dotx != spd.dotx || sps.doty != spd.doty) {
                        entry = std::string(sep) + achar + std::to_string(x) + "," +
                                std::to_string(y) + "," + std::to_string(spd.dotx) + "," +
                                std::to_string(spd.doty);
                    }
                } else if (sps.flags & F_TILE_ASSOC) {
                    entry = std::string(sep) + "U" + std::to_string(x) + "," + std::to_string(y);
                } else if (spd.flags & F_TILE_ASSOC) {
                    entry = std::string(sep) + achar + std::to_string(x) + "," +
                            std::to_string(y) + "," + std::to_string(spd.dotx) + "," +
                            std::to_string(spd.doty);
                }
            } else if (sps.type == s_edge) {
                if ((sps.flags & F_EDGE_SET) != (spd.flags & F_EDGE_SET)) {
                    entry = std::string(sep) + "E" + std::to_string(x) + "," + std::to_string(y);
                }
            }
            if (!entry.empty()) {
                move += entry;
                sep = ";";
            }
        }
    }
    debug(("diff_game src then dest:\n"));
    dbg_state(src);
    dbg_state(dest);
    debug(("diff string %s\n", move.c_str()));
    return move;
}

bool dot_is_possible(const State &state, const Space &sp, bool allow_assoc) {
    int bx = 0, by = 0;
#ifdef STANDALONE_PICTURE_GENERATOR
    int col = -1;
#endif

    switch (sp.type) {
        case s_tile:
            bx = by = 1;
            break;
        case s_edge:
            if (is_vertical_edge(sp.x)) {
                bx = 2; by = 1;
            } else {
                bx = 1; by = 2;
            }
            break;
        case s_vertex:
            bx = by = 2;
            break;
    }

    for (int dx = -bx; dx <= bx; ++dx) {
        for (int dy = -by; dy <= by; ++dy) {
            if (!state.in_grid(sp.x + dx, sp.y + dy)) continue;
            const Space &adj = state.space_at(sp.x + dx, sp.y + dy);

#ifdef STANDALONE_PICTURE_GENERATOR
            if (!picture.empty()) {
                if (adj.type == s_tile) {
                    int c = picture[static_cast<std::size_t>((adj.y / 2) * state.w + (adj.x / 2))];
                    if (col < 0) col = c;
                    if (c != col) return false;
                }
            }
#endif

            if (!allow_assoc && (adj.flags & F_TILE_ASSOC))
                return false;

            if (dx != 0 || dy != 0) {
                if (adj.flags & F_DOT)
                    return false;
            }

            if (std::abs(dx) < bx && std::abs(dy) < by && (adj.flags & F_EDGE_SET))
                return false;
        }
    }
    return true;
}

State blank_game(int w, int h) {
    State state;
    state.w = w;
    state.h = h;
    state.sx = w * 2 + 1;
    state.sy = h * 2 + 1;
    state.grid.resize(state.sx, state.sy);

    for (int x = 0; x < state.sx; ++x) {
        for (int y = 0; y < state.sy; ++y) {
            Space &sp = state.space_at(x, y);
            sp = Space{};
            sp.x = x;
            sp.y = y;
            if ((x % 2) == 0 && (y % 2) == 0) {
                sp.type = s_vertex;
            } else if ((x % 2) == 0 || (y % 2) == 0) {
                sp.type = s_edge;
                if (x == 0 || y == 0 || x == state.sx - 1 || y == state.sy - 1)
                    sp.flags |= F_EDGE_SET;
            } else {
                sp.type = s_tile;
            }
        }
    }
    return state;
}

void game_update_dots(State &state) {
    int sz = state.sx * state.sy;
    state.dots.clear();
    for (int i = 0; i < sz; ++i) {
        if (state.grid[i].flags & F_DOT)
            state.dots.push_back(i);
    }
}

void clear_game(State &state, bool cleardots) {
    for (int x = 1; x < state.sx - 1; ++x) {
        for (int y = 1; y < state.sy - 1; ++y) {
            if (cleardots)
                state.space_at(x, y).flags = 0;
            else
                state.space_at(x, y).flags &= (F_DOT | F_DOT_BLACK);
        }
    }
    if (cleardots) game_update_dots(state);
}

std::string encode_game(const State &state) {
    std::string desc;
    int run = 0;
    for (int y = 1; y < state.sy - 1; ++y) {
        for (int x = 1; x < state.sx - 1; ++x) {
            unsigned int f = state.space_at(x, y).flags;
            if (!(f & F_DOT)) {
                ++run;
            } else {
                while (run > 24) {
                    desc.push_back('z');
                    run -= 25;
                }
                desc.push_back(static_cast<char>(((f & F_DOT_BLACK) ? 'A' : 'a') + run));
                run = 0;
            }
        }
    }
    return desc;
}

bool dot_expand_or_move(State &state, Space &dot, std::span<Space *> toadd) {
    int nadd = static_cast<int>(toadd.size());
    debug(("dot_expand_or_move: %d tiles for dot %d,%d\n", nadd, dot.x, dot.y));
    for (int i = 0; i < nadd; ++i)
        debug(("dot_expand_or_move:   dot %d,%d\n", toadd[i]->x, toadd[i]->y));
    assert(dot.flags & F_DOT);

#ifdef STANDALONE_PICTURE_GENERATOR
    if (!picture.empty()) {
        for (int i = 0; i < nadd; ++i) {
            if (!(picture[static_cast<std::size_t>((toadd[i]->y / 2) * state.w + (toadd[i]->x / 2))]) ^
                !(dot.flags & F_DOT_BLACK))
                return false;
        }
    }
#endif

    bool can_expand = true;
    for (int i = 0; i < nadd; ++i) {
        Space *tileopp = space_opposite_dot(state, *toadd[i], dot);
        if (!tileopp || (tileopp->flags & F_TILE_ASSOC)) {
            can_expand = false;
            break;
        }
#ifdef STANDALONE_PICTURE_GENERATOR
        if (!picture.empty()) {
            if (!(picture[static_cast<std::size_t>((tileopp->y / 2) * state.w + (tileopp->x / 2))]) ^
                !(dot.flags & F_DOT_BLACK)) {
                can_expand = false;
                break;
            }
        }
#endif
    }

    if (can_expand) {
        for (int i = 0; i < nadd; ++i) {
            Space *tileopp = space_opposite_dot(state, *toadd[i], dot);
            add_assoc(state, *toadd[i], dot);
            add_assoc(state, *tileopp, dot);
            debug(("Added associations %d,%d and %d,%d --> %d,%d\n",
                   toadd[i]->x, toadd[i]->y, tileopp->x, tileopp->y, dot.x, dot.y));
            dbg_state(state);
        }
        return true;
    }

    int nnew = dot.nassoc + nadd;
    int cx = dot.x * dot.nassoc;
    int cy = dot.y * dot.nassoc;
    for (int i = 0; i < nadd; ++i) {
        cx += toadd[i]->x;
        cy += toadd[i]->y;
    }
    if ((cx % nnew) != 0 || (cy % nnew) != 0) {
        debug(("Unable to move dot %d,%d, CoG not whole number.\n", dot.x, dot.y));
        return false;
    }
    cx /= nnew;
    cy /= nnew;

    Space &newdot = state.space_at(cx, cy);
    int ret = foreach_tile(state, [&](State &st, Space &tile) -> int {
        assert(tile.type == s_tile);
        if (!(tile.flags & F_TILE_ASSOC)) return 0;
        if (tile.dotx != dot.x || tile.doty != dot.y) return 0;

        Space *newopp = space_opposite_dot(st, tile, newdot);
        if (!newopp) return -1;
        if (newopp->flags & F_TILE_ASSOC) {
            if (newopp->dotx != dot.x || newopp->doty != dot.y)
                return -1;
        }
#ifdef STANDALONE_PICTURE_GENERATOR
        if (!picture.empty()) {
            if (!(picture[static_cast<std::size_t>((tile.y / 2) * st.w + (tile.x / 2))]) ^
                !(newdot.flags & F_DOT_BLACK))
                return -1;
            if (!(picture[static_cast<std::size_t>((newopp->y / 2) * st.w + (newopp->x / 2))]) ^
                !(newdot.flags & F_DOT_BLACK))
                return -1;
        }
#endif
        return 0;
    }, IMPOSSIBLE_QUITS);

    if (ret == -1) {
        debug(("Unable to move dot %d,%d, new dot not symmetrical.\n", dot.x, dot.y));
        return false;
    }

    for (int i = 0; i < nadd; ++i) {
        Space *tileopp = space_opposite_dot(state, *toadd[i], newdot);
        if (tileopp && (tileopp->flags & F_TILE_ASSOC) &&
            (tileopp->dotx != dot.x || tileopp->doty != dot.y)) {
            tileopp = nullptr;
        }
        if (!tileopp) {
            debug(("Unable to move dot %d,%d, new dot not symmetrical.\n", dot.x, dot.y));
            return false;
        }
#ifdef STANDALONE_PICTURE_GENERATOR
        if (!picture.empty()) {
            if (!(picture[static_cast<std::size_t>((tileopp->y / 2) * state.w + (tileopp->x / 2))]) ^
                !(dot.flags & F_DOT_BLACK))
                return false;
        }
#endif
    }

    for (int i = 0; i < nadd; ++i) {
        debug(("Associating to-add %d,%d with old dot %d,%d.\n",
               toadd[i]->x, toadd[i]->y, dot.x, dot.y));
        add_assoc(state, *toadd[i], dot);
    }

    debug(("Moving dot at %d,%d to %d,%d\n", dot.x, dot.y, newdot.x, newdot.y));
    {
#ifdef STANDALONE_PICTURE_GENERATOR
        unsigned int f = dot.flags & F_DOT_BLACK;
#endif
        remove_dot(dot);
        add_dot(newdot);
#ifdef STANDALONE_PICTURE_GENERATOR
        newdot.flags |= f;
#endif
    }

    ret = foreach_tile(state, [&](State &st, Space &tile) -> int {
        assert(tile.type == s_tile);
        if (!(tile.flags & F_TILE_ASSOC)) return 0;
        if (tile.dotx != dot.x || tile.doty != dot.y) return 0;

        Space *newopp = space_opposite_dot(st, tile, newdot);
        assert(newopp);
        debug(("Associating %d,%d and %d,%d with new dot %d,%d.\n",
               tile.x, tile.y, newopp->x, newopp->y, newdot.x, newdot.y));
        add_assoc(st, tile, newdot);
        add_assoc(st, *newopp, newdot);
        return 1;
    }, 0);
    assert(ret == 1);
    dbg_state(state);

    return true;
}

constexpr int kMaxToAdd = 4;
constexpr int kMaxOutside = 8;

bool generate_try_block(State &state, Random rs, int x1, int y1, int x2, int y2) {
    if (!state.in_grid(x1, y1) || !state.in_grid(x2, y2)) return false;

    int maxsz = static_cast<int>(std::sqrt(static_cast<double>(state.w * state.h))) * 2;
    debug(("generate_try_block, maxsz %d\n", maxsz));

    std::array<Space *, kMaxToAdd> toadd{};
    int nadd = 0;
    for (int x = x1; x <= x2; x += 2) {
        for (int y = y1; y <= y2; y += 2) {
            assert(nadd < kMaxToAdd);
            Space &sp = state.space_at(x, y);
            assert(sp.type == s_tile);
            if (sp.flags & F_TILE_ASSOC) return false;
            toadd[static_cast<std::size_t>(nadd++)] = &sp;
        }
    }

    std::array<Space *, kMaxOutside> outside{};
    int nout = 0;
    auto push_outside = [&](int ox, int oy) {
        if (state.in_grid(ox, oy)) {
            assert(nout < kMaxOutside);
            outside[static_cast<std::size_t>(nout++)] = &state.space_at(ox, oy);
        }
    };
    for (int x = x1; x <= x2; x += 2) {
        push_outside(x, y1 - 2);
        push_outside(x, y2 + 2);
    }
    for (int y = y1; y <= y2; y += 2) {
        push_outside(x1 - 2, y);
        push_outside(x2 + 2, y);
    }
    rs.shuffle(std::span<Space *>(outside.data(), static_cast<std::size_t>(nout)));

    for (int i = 0; i < nout; ++i) {
        Space *osp = outside[static_cast<std::size_t>(i)];
        if (!(osp->flags & F_TILE_ASSOC)) continue;
        Space &dot = state.space_at(osp->dotx, osp->doty);
        if (dot.nassoc >= maxsz) {
            debug(("Not adding to dot %d,%d, large enough (%d) already.\n",
                   dot.x, dot.y, dot.nassoc));
            continue;
        }
        if (dot_expand_or_move(state, dot, std::span<Space *>(toadd.data(), static_cast<std::size_t>(nadd))))
            return true;
    }
    return false;
}

#ifdef STANDALONE_SOLVER
static bool one_try = false;
#endif

void generate_pass(State &state, Random rs, std::vector<int> &scratch,
                   int perc, unsigned int flags) {
    int sz = state.sx * state.sy;
    for (int i = 0; i < sz; ++i) scratch[static_cast<std::size_t>(i)] = i;
    rs.shuffle(std::span<int>(scratch));

    int nspc = static_cast<int>((static_cast<long>(perc) * static_cast<long>(sz)) / 100L);
    debug(("generate_pass: %d%% (%d of %dx%d) squares, flags 0x%x\n",
           perc, nspc, state.sx, state.sy, flags));

    for (int i = 0; i < nspc; ++i) {
        Space &sp = state.grid[scratch[static_cast<std::size_t>(i)]];
        int x1 = sp.x, y1 = sp.y, x2 = sp.x, y2 = sp.y;

        if (sp.type == s_edge) {
            if (is_vertical_edge(sp.x)) {
                --x1; ++x2;
            } else {
                --y1; ++y2;
            }
        }
        if (sp.type != s_vertex) {
            if (generate_try_block(state, rs, x1, y1, x2, y2))
                continue;
        }

        if (!(flags & GP_DOTS)) continue;

        if (sp.type == s_edge && (i % 2)) {
            debug(("Omitting edge %d,%d as half-of.\n", sp.x, sp.y));
            continue;
        }

        if (dot_is_possible(state, sp, false)) {
            add_dot(sp);
#ifdef STANDALONE_PICTURE_GENERATOR
            if (!picture.empty()) {
                if (picture[static_cast<std::size_t>((sp.y / 2) * state.w + (sp.x / 2))])
                    sp.flags |= F_DOT_BLACK;
            }
#endif
            int ret = solver_obvious_dot(state, sp);
            assert(ret != -1);
            debug(("Added dot (and obvious associations) at %d,%d\n", sp.x, sp.y));
            dbg_state(state);
        }
    }
    dbg_state(state);
}

bool is_wiggle(const State &state, int x, int y, int dx, int dy) {
    int x1 = x + 2 * dx, y1 = y + 2 * dy;
    int x2 = x - 2 * dy, y2 = y + 2 * dx;
    if (!state.in_grid(x1, y1) || !state.in_grid(x2, y2))
        return false;
    const Space &t = state.space_at(x, y);
    const Space &t1 = state.space_at(x1, y1);
    const Space &t2 = state.space_at(x2, y2);
    return (t1.dotx == t2.dotx && t1.doty == t2.doty) &&
           !(t1.dotx == t.dotx && t1.doty == t.doty);
}

int measure_wiggliness(const State &state) {
    int nwiggles = 0;
    for (int y = 1; y < state.sy; y += 2) {
        for (int x = 1; x < state.sx; x += 2) {
            if (y + 2 < state.sy) {
                nwiggles += is_wiggle(state, x, y, 0, +1);
                nwiggles += is_wiggle(state, x, y, 0, -1);
                nwiggles += is_wiggle(state, x, y, +1, 0);
                nwiggles += is_wiggle(state, x, y, -1, 0);
            }
        }
    }
    return nwiggles;
}

bool dots_too_close(const State &state) {
    State tmp = state;
    return solver_obvious(tmp) == -1;
}

std::unique_ptr<State> load_game(const Params &params, std::string_view desc,
                                 const char **why_r) {
    auto state = std::make_unique<State>(blank_game(params.w, params.h));
    const char *why = nullptr;
    int i = 0;

    for (char ch : desc) {
        unsigned int df = 0;
        if (ch == 'z') {
            i += 25;
            continue;
        }
        if (ch >= 'a' && ch <= 'y') {
            i += ch - 'a';
            df = 0;
        } else if (ch >= 'A' && ch <= 'Y') {
            i += ch - 'A';
            df = F_DOT_BLACK;
        } else {
            why = "Invalid characters in game description";
            if (why_r) *why_r = why;
            return nullptr;
        }
        int y = (i / (state->sx - 2)) + 1;
        int x = (i % (state->sx - 2)) + 1;
        if (!state->in_ui(x, y)) {
            why = "Too much data to fit in grid";
            if (why_r) *why_r = why;
            return nullptr;
        }
        add_dot(state->space_at(x, y));
        state->space_at(x, y).flags |= df;
        ++i;
    }
    game_update_dots(*state);

    if (dots_too_close(*state)) {
        why = "Dots too close together";
        if (why_r) *why_r = why;
        return nullptr;
    }

    return state;
}

/* ----------------------------------------------------------
 * Solver and all its little wizards.
 */

#if defined DEBUGGING || defined STANDALONE_SOLVER
static int solver_recurse_depth = 0;
#define STATIC_RECURSION_DEPTH
#endif

struct SolverCtx {
    int sz = 0;
    std::vector<Space *> scratch;
    DisjointSet dsf;
    std::vector<int> iscratch;

    explicit SolverCtx(const State &state)
        : sz(state.sx * state.sy),
          scratch(static_cast<std::size_t>(sz), nullptr),
          dsf(sz),
          iscratch(static_cast<std::size_t>(sz), 0) {}
};

int solver_add_assoc(State &state, Space &tile, int dx, int dy, const char *why) {
    Space &dot = state.space_at(dx, dy);
    Space *tile_opp = space_opposite_dot(state, tile, dot);

    assert(tile.type == s_tile);
    if (tile.flags & F_TILE_ASSOC) {
        if (tile.dotx != dx || tile.doty != dy) {
            solvep(("%*sSet %d,%d --> %d,%d (%s) impossible; already --> %d,%d.\n",
                    solver_recurse_depth * 4, "",
                    tile.x, tile.y, dx, dy, why, tile.dotx, tile.doty));
            return -1;
        }
        return 0;
    }
    if (!tile_opp) {
        solvep(("%*s%d,%d --> %d,%d impossible, no opposite tile.\n",
                solver_recurse_depth * 4, "", tile.x, tile.y, dx, dy));
        return -1;
    }
    if ((tile_opp->flags & F_TILE_ASSOC) &&
        (tile_opp->dotx != dx || tile_opp->doty != dy)) {
        solvep(("%*sSet %d,%d --> %d,%d (%s) impossible; opposite already --> %d,%d.\n",
                solver_recurse_depth * 4, "",
                tile.x, tile.y, dx, dy, why, tile_opp->dotx, tile_opp->doty));
        return -1;
    }

    add_assoc(state, tile, dot);
    add_assoc(state, *tile_opp, dot);
    solvep(("%*sSetting %d,%d --> %d,%d (%s).\n",
            solver_recurse_depth * 4, "", tile.x, tile.y, dx, dy, why));
    solvep(("%*sSetting %d,%d --> %d,%d (%s, opposite).\n",
            solver_recurse_depth * 4, "", tile_opp->x, tile_opp->y, dx, dy, why));
    (void)why;
    return 1;
}

int solver_obvious_dot(State &state, Space &dot) {
    int didsth = 0;
    debug(("%*ssolver_obvious_dot for %d,%d.\n",
           solver_recurse_depth * 4, "", dot.x, dot.y));
    assert(dot.flags & F_DOT);

    for (int dx = -1; dx <= 1; ++dx) {
        for (int dy = -1; dy <= 1; ++dy) {
            if (!state.in_grid(dot.x + dx, dot.y + dy)) continue;
            Space &tile = state.space_at(dot.x + dx, dot.y + dy);
            if (tile.type == s_tile) {
                int ret = solver_add_assoc(state, tile, dot.x, dot.y, "next to dot");
                if (ret < 0) return -1;
                if (ret > 0) didsth = 1;
            }
        }
    }
    return didsth;
}

int solver_obvious(State &state) {
    int didsth = 0;
    debug(("%*ssolver_obvious.\n", solver_recurse_depth * 4, ""));
    for (int i = 0; i < state.ndots(); ++i) {
        int ret = solver_obvious_dot(state, state.dot_at(i));
        if (ret < 0) return -1;
        if (ret > 0) didsth = 1;
    }
    return didsth;
}

int solver_lines_opposite_cb(State &state, Space &edge) {
    int didsth = 0;
    Space *tiles[2];

    assert(edge.type == s_edge);
    tiles_from_edge(state, edge, tiles);

    if (!(edge.flags & F_EDGE_SET) &&
        tiles[0] && tiles[1] &&
        (tiles[0]->flags & F_TILE_ASSOC) &&
        (tiles[1]->flags & F_TILE_ASSOC) &&
        (tiles[0]->dotx != tiles[1]->dotx || tiles[0]->doty != tiles[1]->doty)) {
        solvep(("%*sSetting edge %d,%d - tiles different dots.\n",
                solver_recurse_depth * 4, "", edge.x, edge.y));
        edge.flags |= F_EDGE_SET;
        didsth = 1;
    }

    if (!(edge.flags & F_EDGE_SET)) return didsth;
    for (int n = 0; n < 2; ++n) {
        if (!tiles[n]) continue;
        assert(tiles[n]->type == s_tile);
        if (!(tiles[n]->flags & F_TILE_ASSOC)) continue;

        Space *tile_opp = tile_opposite(state, *tiles[n]);
        if (!tile_opp) {
            solvep(("%*simpossible: edge %d,%d has assoc. tile %d,%d with no opposite.\n",
                    solver_recurse_depth * 4, "", edge.x, edge.y, tiles[n]->x, tiles[n]->y));
            return -1;
        }

        int dx = tiles[n]->x - edge.x;
        int dy = tiles[n]->y - edge.y;
        assert(state.in_grid(tile_opp->x + dx, tile_opp->y + dy));
        Space &edge_opp = state.space_at(tile_opp->x + dx, tile_opp->y + dy);
        if (!(edge_opp.flags & F_EDGE_SET)) {
            solvep(("%*sSetting edge %d,%d as opposite %d,%d\n",
                    solver_recurse_depth * 4, "",
                    tile_opp->x + dx, tile_opp->y + dy, edge.x, edge.y));
            edge_opp.flags |= F_EDGE_SET;
            didsth = 1;
        }
    }
    return didsth;
}

int solver_spaces_oneposs_cb(State &state, Space &tile) {
    assert(tile.type == s_tile);
    if (tile.flags & F_TILE_ASSOC) return 0;

    std::array<Space *, 4> edgeadj{}, tileadj{};
    adjacencies(state, tile, edgeadj, tileadj);

    int eset = 0, dotx = -1, doty = -1;
    for (int n = 0; n < 4; ++n) {
        assert(edgeadj[n]);
        assert(edgeadj[n]->type == s_edge);
        if (edgeadj[n]->flags & F_EDGE_SET) {
            ++eset;
        } else {
            assert(tileadj[n]);
            assert(tileadj[n]->type == s_tile);
            if (!(tileadj[n]->flags & F_TILE_ASSOC))
                return 0;
            if (dotx != -1 && doty != -1 &&
                (tileadj[n]->dotx != dotx || tileadj[n]->doty != doty))
                return 0;
            dotx = tileadj[n]->dotx;
            doty = tileadj[n]->doty;
        }
    }
    if (eset == 4) {
        solvep(("%*simpossible: empty tile %d,%d has 4 edges\n",
                solver_recurse_depth * 4, "", tile.x, tile.y));
        return -1;
    }
    assert(dotx != -1 && doty != -1);

    int ret = solver_add_assoc(state, tile, dotx, doty, "rest are edges");
    if (ret == -1) return -1;
    assert(ret != 0);
    return 1;
}

bool solver_expand_checkdot(const Space &tile, const Space &dot) {
    if (!(tile.flags & F_TILE_ASSOC)) return true;
    return tile.dotx == dot.x && tile.doty == dot.y;
}

void solver_expand_fromdot(State &state, Space &dot, SolverCtx &sctx) {
    for (int y = 1; y < state.sy; y += 2) {
        for (int x = 1; x < state.sx; x += 2)
            state.space_at(x, y).flags &= ~F_MARK;
    }

    if (dot.type == s_tile) {
        sctx.scratch[0] = sctx.scratch[1] = &dot;
    } else if (dot.type == s_edge) {
        tiles_from_edge(state, dot, sctx.scratch.data());
    } else if (dot.type == s_vertex) {
        sctx.scratch[0] = &state.space_at(dot.x - 1, dot.y - 1);
        sctx.scratch[1] = &state.space_at(dot.x + 1, dot.y + 1);
    }
    assert(sctx.scratch[0]->flags & F_TILE_ASSOC);
    assert(sctx.scratch[1]->flags & F_TILE_ASSOC);

    sctx.scratch[0]->flags |= F_MARK;
    sctx.scratch[1]->flags |= F_MARK;

    debug(("%*sexpand from dot %d,%d seeded with %d,%d and %d,%d.\n",
           solver_recurse_depth * 4, "", dot.x, dot.y,
           sctx.scratch[0]->x, sctx.scratch[0]->y,
           sctx.scratch[1]->x, sctx.scratch[1]->y));

    int start = 0, end = 2, next = 2;
    while (true) {
        debug(("%*sexpand: start %d, end %d, next %d\n",
               solver_recurse_depth * 4, "", start, end, next));
        for (int i = start; i < end; i += 2) {
            Space *t1 = sctx.scratch[static_cast<std::size_t>(i)];
            std::array<Space *, 4> edges{}, tileadj{};
            adjacencies(state, *t1, edges, tileadj);

            for (int j = 0; j < 4; ++j) {
                assert(edges[j]);
                if (edges[j]->flags & F_EDGE_SET) continue;
                assert(tileadj[j]);
                if (tileadj[j]->flags & F_MARK) continue;

                Space *tileadj2 = space_opposite_dot(state, *tileadj[j], dot);
                if (!tileadj2) {
                    debug(("%*sMarking %d,%d, no opposite.\n",
                           solver_recurse_depth * 4, "", tileadj[j]->x, tileadj[j]->y));
                    tileadj[j]->flags |= F_MARK;
                    continue;
                }
                assert(!(tileadj2->flags & F_MARK));

                if (solver_expand_checkdot(*tileadj[j], dot) &&
                    solver_expand_checkdot(*tileadj2, dot)) {
                    debug(("%*sAdding %d,%d and %d,%d to possibles list.\n",
                           solver_recurse_depth * 4, "",
                           tileadj[j]->x, tileadj[j]->y, tileadj2->x, tileadj2->y));
                    sctx.scratch[static_cast<std::size_t>(next++)] = tileadj[j];
                    sctx.scratch[static_cast<std::size_t>(next++)] = tileadj2;
                }
                debug(("%*sMarking %d,%d and %d,%d.\n",
                       solver_recurse_depth * 4, "",
                       tileadj[j]->x, tileadj[j]->y, tileadj2->x, tileadj2->y));
                tileadj[j]->flags |= F_MARK;
                tileadj2->flags |= F_MARK;
            }
        }
        if (next > end) {
            start = end;
            end = next;
        } else {
            break;
        }
    }

    for (int i = 0; i < end; ++i) {
        Space *sp = sctx.scratch[static_cast<std::size_t>(i)];
        if (sp->flags & F_TILE_ASSOC) continue;
        if (sp->flags & F_REACHABLE) {
            debug(("%*sempty tile %d,%d could assoc. other dot %d,%d\n",
                   solver_recurse_depth * 4, "", sp->x, sp->y, dot.x, dot.y));
            sp->flags |= F_MULTIPLE;
        } else {
            debug(("%*sempty tile %d,%d could assoc. 1st dot %d,%d\n",
                   solver_recurse_depth * 4, "", sp->x, sp->y, dot.x, dot.y));
            sp->flags |= F_REACHABLE;
            sp->dotx = dot.x;
            sp->doty = dot.y;
        }
    }
    dbg_state(state);
}

int solver_expand_postcb(State &state, Space &tile) {
    assert(tile.type == s_tile);
    if (tile.flags & F_TILE_ASSOC) return 0;

    if (!(tile.flags & F_REACHABLE)) {
        solvep(("%*simpossible: space (%d,%d) can reach no dots.\n",
                solver_recurse_depth * 4, "", tile.x, tile.y));
        return -1;
    }
    if (tile.flags & F_MULTIPLE) return 0;

    return solver_add_assoc(state, tile, tile.dotx, tile.doty,
                            "single possible dot after expansion");
}

int solver_expand_dots(State &state, SolverCtx &sctx) {
    for (int i = 0; i < sctx.sz; ++i)
        state.grid[i].flags &= ~(F_REACHABLE | F_MULTIPLE);

    for (int i = 0; i < state.ndots(); ++i)
        solver_expand_fromdot(state, state.dot_at(i), sctx);

    return foreach_tile(state, solver_expand_postcb, IMPOSSIBLE_QUITS);
}

int solver_extend_exclaves(State &state, SolverCtx &sctx) {
    int done_something = 0;

    sctx.dsf.reinit();
    for (int x = 1; x < state.sx; x += 2) {
        for (int y = 1; y < state.sy; y += 2) {
            const Space &tile = state.space_at(x, y);
            if (!(tile.flags & F_TILE_ASSOC)) continue;
            int dotx = tile.dotx, doty = tile.doty;

            if (state.in_grid(x + 2, y)) {
                const Space &othertile = state.space_at(x + 2, y);
                if ((othertile.flags & F_TILE_ASSOC) &&
                    othertile.dotx == dotx && othertile.doty == doty)
                    sctx.dsf.merge(y * state.sx + x, y * state.sx + (x + 2));
            }
            if (state.in_grid(x, y + 2)) {
                const Space &othertile = state.space_at(x, y + 2);
                if ((othertile.flags & F_TILE_ASSOC) &&
                    othertile.dotx == dotx && othertile.doty == doty)
                    sctx.dsf.merge(y * state.sx + x, (y + 2) * state.sx + x);
            }
        }
    }

    for (int x = 1; x < state.sx; x += 2) {
        for (int y = 1; y < state.sy; y += 2) {
            int index = y * state.sx + x;
            if (!(state.space_at(x, y).flags & F_TILE_ASSOC) ||
                sctx.dsf.canonify(index) != index) {
                sctx.iscratch[static_cast<std::size_t>(index)] = -1;
            } else {
                sctx.iscratch[static_cast<std::size_t>(index)] = 0;
                sctx.iscratch[static_cast<std::size_t>(index - 1)] = 0;
            }
        }
    }

    for (int x = 1; x < state.sx; x += 2) {
        for (int y = 1; y < state.sy; y += 2) {
            if (state.space_at(x, y).flags & F_TILE_ASSOC) continue;

            std::array<int, 4> ni{};
            int nn = 0;
            for (int dx = -1; dx <= 1; ++dx) {
                for (int dy = -1; dy <= 1; ++dy) {
                    if (dx != 0 && dy != 0) continue;
                    if (dx == 0 && dy == 0) continue;

                    if (state.in_grid(x + 2 * dx, y + 2 * dy) &&
                        (state.space_at(x + 2 * dx, y + 2 * dy).flags & F_TILE_ASSOC)) {
                        int nindex = sctx.dsf.canonify((y + 2 * dy) * state.sx + (x + 2 * dx));
                        int i = 0;
                        for (; i < nn; ++i)
                            if (ni[static_cast<std::size_t>(i)] == nindex)
                                break;
                        if (i == nn) {
                            sctx.iscratch[static_cast<std::size_t>(nindex)]++;
                            assert(nindex > 0);
                            sctx.iscratch[static_cast<std::size_t>(nindex - 1)] = y * state.sx + x;
                            ni[static_cast<std::size_t>(nn++)] = nindex;
                        }
                    }
                }
            }
        }
    }

    for (int x = 1; x < state.sx; x += 2) {
        for (int y = 1; y < state.sy; y += 2) {
            int index = y * state.sx + x;
            if (sctx.iscratch[static_cast<std::size_t>(index)] == -1) continue;

            Space &tile = state.space_at(x, y);
            if (!(tile.flags & F_TILE_ASSOC)) continue;
            int dotx = tile.dotx, doty = tile.doty;

            if (index == sctx.dsf.canonify((doty | 1) * state.sx + (dotx | 1)))
                continue;

            if (sctx.iscratch[static_cast<std::size_t>(index)] == 0) {
                solvep(("%*sExclave at %d,%d has no liberties!\n",
                        solver_recurse_depth * 4, "", x, y));
                return -1;
            }
            if (sctx.iscratch[static_cast<std::size_t>(index)] != 1)
                continue;

            int lib = sctx.iscratch[static_cast<std::size_t>(index - 1)];
            assert(lib != 0);
            int ex = lib % state.sx;
            int ey = lib / state.sx;
            Space &libtile = state.space_at(ex, ey);
            if (libtile.flags & F_TILE_ASSOC) continue;

            int added = solver_add_assoc(state, libtile, dotx, doty, "to connect exclave");
            if (added < 0) return -1;
            if (added > 0) done_something = 1;
        }
    }

    return done_something;
}

int solver_recurse(State &state, int maxdiff, int depth) {
    if (depth >= kMaxRecurse) {
        solvep(("Limiting recursion to %d, returning.\n", kMaxRecurse));
        return DIFF_UNFINISHED;
    }

    int best_idx = -1;
    int bestn = 0;
    foreach_tile(state, [&](State &st, Space &tile) -> int {
        assert(tile.type == s_tile);
        if (tile.flags & F_TILE_ASSOC) return 0;
        int n = 0;
        for (int i = 0; i < st.ndots(); ++i) {
            if (dotfortile(st, tile, st.dot_at(i)))
                ++n;
        }
        if (n > bestn) {
            bestn = n;
            best_idx = tile.y * st.sx + tile.x;
        }
        return 0;
    }, 0);

    if (bestn == 0) return DIFF_IMPOSSIBLE;
    assert(best_idx >= 0);

    solvep(("%*sRecursing around %d,%d, with %d possible dots.\n",
            solver_recurse_depth * 4, "",
            state.grid[best_idx].x, state.grid[best_idx].y, bestn));

    Grid2D<Space> ingrid = state.grid;
    std::optional<Grid2D<Space>> outgrid;
    int diff = DIFF_IMPOSSIBLE;

    for (int n = 0; n < state.ndots(); ++n) {
        state.grid = ingrid;
        Space &best = state.grid[best_idx];
        Space &dot = state.dot_at(n);

        if (!dotfortile(state, best, dot)) continue;

        solver_add_assoc(state, best, dot.x, dot.y, "Attempting for recursion");

        int ret = solver_state_inner(state, maxdiff, depth + 1);

#ifdef STATIC_RECURSION_DEPTH
        solver_recurse_depth = depth;
#endif

        if (diff == DIFF_IMPOSSIBLE && ret != DIFF_IMPOSSIBLE) {
            assert(!outgrid);
            outgrid = state.grid;
        }

        Space *bestopp = tile_opposite(state, state.grid[best_idx]);
        assert(bestopp && (bestopp->flags & F_TILE_ASSOC));
        remove_assoc(state, state.grid[best_idx]);
        remove_assoc(state, *bestopp);

        if (ret == DIFF_AMBIGUOUS || ret == DIFF_UNFINISHED) {
            diff = ret;
        } else if (ret != DIFF_IMPOSSIBLE) {
            diff = (diff == DIFF_IMPOSSIBLE) ? DIFF_UNREASONABLE : DIFF_AMBIGUOUS;
        }

        if (diff == DIFF_AMBIGUOUS || diff == DIFF_UNFINISHED)
            break;
    }

    if (outgrid)
        state.grid = std::move(*outgrid);
    return diff;
}

int solver_state_inner(State &state, int maxdiff, int depth) {
    SolverCtx sctx(state);
    int diff = DIFF_NORMAL;

#ifdef STANDALONE_PICTURE_GENERATOR
    struct PicGuard {
        std::vector<int> saved;
        PicGuard() { saved.swap(picture); }
        ~PicGuard() { picture.swap(saved); }
    } pic_guard;
#endif

#ifdef STATIC_RECURSION_DEPTH
    solver_recurse_depth = depth;
#endif

    int ret = solver_obvious(state);
    if (ret < 0) {
        diff = DIFF_IMPOSSIBLE;
    } else {
        while (true) {
            ret = foreach_edge(state, solver_lines_opposite_cb, IMPOSSIBLE_QUITS);
            if (ret < 0) { diff = DIFF_IMPOSSIBLE; break; }
            if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_NORMAL)); continue; }

            ret = foreach_tile(state, solver_spaces_oneposs_cb, IMPOSSIBLE_QUITS);
            if (ret < 0) { diff = DIFF_IMPOSSIBLE; break; }
            if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_NORMAL)); continue; }

            ret = solver_expand_dots(state, sctx);
            if (ret < 0) { diff = DIFF_IMPOSSIBLE; break; }
            if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_NORMAL)); continue; }

            ret = solver_extend_exclaves(state, sctx);
            if (ret < 0) { diff = DIFF_IMPOSSIBLE; break; }
            if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_NORMAL)); continue; }

            if (maxdiff <= DIFF_NORMAL)
                break;

            break;
        }

        if (diff != DIFF_IMPOSSIBLE && !check_complete(state, nullptr, nullptr)) {
            diff = (maxdiff >= DIFF_UNREASONABLE) ?
                solver_recurse(state, maxdiff, depth) : DIFF_UNFINISHED;
        }
    }

#ifndef STANDALONE_SOLVER
    debug(("solver_state ends, diff %s:\n", galaxies_diffnames[diff]));
    dbg_state(state);
#endif

    return diff;
}

int solver_state(State &state, int maxdiff) {
    return solver_state_inner(state, maxdiff, 0);
}

#ifndef EDITOR
void coord_round_to_edge(float x, float y, int &xr, int &yr) {
    float xs = std::floor(x) + 0.5f;
    float ys = std::floor(y) + 0.5f;
    float xv = std::floor(x + 0.5f);
    float yv = std::floor(y + 0.5f);
    float dx = std::fabs(x - xs);
    float dy = std::fabs(y - ys);

    if (dx > dy) {
        xr = 2 * static_cast<int>(xv);
        yr = 1 + 2 * static_cast<int>(std::floor(ys));
    } else {
        xr = 1 + 2 * static_cast<int>(std::floor(xs));
        yr = 2 * static_cast<int>(yv);
    }
}

bool edge_placement_legal(const State &state, int x, int y) {
    const Space &sp = state.space_at(x, y);
    if (sp.type != s_edge) return false;
    unsigned int flags = (state.space_at(x, y).flags |
                          state.space_at(static_cast<int>(x & ~1U), static_cast<int>(y & ~1U)).flags |
                          state.space_at(static_cast<int>((x + 1) & ~1U), static_cast<int>((y + 1) & ~1U)).flags);
    return (flags & F_DOT) == 0;
}
#endif

bool check_complete(const State &state, DisjointSet *dsf_in, int *colours) {
    int w = state.w, h = state.h;
    std::optional<DisjointSet> local_dsf;
    DisjointSet *dsf = dsf_in;
    if (!dsf) {
        local_dsf.emplace(w * h);
        dsf = &*local_dsf;
    } else {
        dsf->reinit();
    }

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (y + 1 < h && !(state.space_at(2 * x + 1, 2 * y + 2).flags & F_EDGE_SET))
                dsf->merge(y * w + x, (y + 1) * w + x);
            if (x + 1 < w && !(state.space_at(2 * x + 2, 2 * y + 1).flags & F_EDGE_SET))
                dsf->merge(y * w + x, y * w + (x + 1));
        }
    }

    struct SqData {
        int minx = 0, miny = 0, maxx = -1, maxy = -1;
        int cx = 0, cy = 0;
        bool valid = false;
        int colour = 0;
    };
    std::vector<SqData> sqdata(static_cast<std::size_t>(w * h));
    for (int i = 0; i < w * h; ++i) {
        sqdata[static_cast<std::size_t>(i)].minx = w + 1;
        sqdata[static_cast<std::size_t>(i)].miny = h + 1;
    }

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i = dsf->canonify(y * w + x);
            auto &sd = sqdata[static_cast<std::size_t>(i)];
            if (sd.minx > x) sd.minx = x;
            if (sd.maxx < x) sd.maxx = x;
            if (sd.miny > y) sd.miny = y;
            if (sd.maxy < y) sd.maxy = y;
            sd.valid = true;
        }
    }

    for (int i = 0; i < w * h; ++i) {
        auto &sd = sqdata[static_cast<std::size_t>(i)];
        if (sd.valid) {
            int cx = sd.cx = sd.minx + sd.maxx + 1;
            int cy = sd.cy = sd.miny + sd.maxy + 1;
            if (!(state.space_at(cx, cy).flags & F_DOT))
                sd.valid = false;
            if (dsf->canonify((cy - 1) / 2 * w + (cx - 1) / 2) != i ||
                dsf->canonify((cy) / 2 * w + (cx - 1) / 2) != i ||
                dsf->canonify((cy - 1) / 2 * w + (cx) / 2) != i ||
                dsf->canonify((cy) / 2 * w + (cx) / 2) != i)
                sd.valid = false;
            sd.colour = (state.space_at(cx, cy).flags & F_DOT_BLACK) ? 2 : 1;
        }
    }

    for (int y = 1; y < state.sy - 1; ++y) {
        for (int x = 1; x < state.sx - 1; ++x) {
            const Space &sp = state.space_at(x, y);
            if (sp.flags & F_DOT) {
                for (int cy = (y - 1) >> 1; cy <= (y >> 1); ++cy) {
                    for (int cx = (x - 1) >> 1; cx <= (x >> 1); ++cx) {
                        int i = dsf->canonify(cy * w + cx);
                        auto &sd = sqdata[static_cast<std::size_t>(i)];
                        if (x != sd.cx || y != sd.cy)
                            sd.valid = false;
                    }
                }
            }
            if (sp.flags & F_EDGE_SET) {
                int cx1 = (x - 1) >> 1, cx2 = x >> 1;
                int cy1 = (y - 1) >> 1, cy2 = y >> 1;
                assert((cx1 == cx2) ^ (cy1 == cy2));
                int i = dsf->canonify(cy1 * w + cx1);
                if (i == dsf->canonify(cy2 * w + cx2))
                    sqdata[static_cast<std::size_t>(i)].valid = false;
            }
        }
    }

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i = dsf->canonify(y * w + x);
            auto &sd = sqdata[static_cast<std::size_t>(i)];
            int x2 = sd.cx - 1 - x;
            int y2 = sd.cy - 1 - y;
            if (i != dsf->canonify(y2 * w + x2))
                sd.valid = false;
        }
    }

    bool ret = true;
    for (int i = 0; i < w * h; ++i) {
        int ci = dsf->canonify(i);
        bool thisok = sqdata[static_cast<std::size_t>(ci)].valid;
        if (colours)
            colours[i] = thisok ? sqdata[static_cast<std::size_t>(ci)].colour : 0;
        ret = ret && thisok;
    }
    return ret;
}

constexpr unsigned long DRAW_EDGE_L    = 0x0001;
constexpr unsigned long DRAW_EDGE_R    = 0x0002;
constexpr unsigned long DRAW_EDGE_U    = 0x0004;
constexpr unsigned long DRAW_EDGE_D    = 0x0008;
constexpr unsigned long DRAW_CORNER_UL = 0x0010;
constexpr unsigned long DRAW_CORNER_UR = 0x0020;
constexpr unsigned long DRAW_CORNER_DL = 0x0040;
constexpr unsigned long DRAW_CORNER_DR = 0x0080;
constexpr unsigned long DRAW_WHITE     = 0x0100;
constexpr unsigned long DRAW_BLACK     = 0x0200;
constexpr unsigned long DRAW_ARROW     = 0x0400;
constexpr unsigned long DRAW_CURSOR    = 0x0800;
constexpr int DOT_SHIFT_C              = 12;
constexpr int DOT_SHIFT_M              = 2;
constexpr unsigned long DOT_WHITE      = 1UL;
constexpr unsigned long DOT_BLACK      = 2UL;

void draw_arrow(Drawing dr, const DrawState &ds,
                int cx, int cy, int ddx, int ddy, int col) {
    int sqdist = ddx * ddx + ddy * ddy;
    if (sqdist == 0) return;
    float vlen = std::sqrt(static_cast<float>(sqdist));
    float xdx = ddx / vlen, xdy = ddy / vlen;
    float ydx = -xdy, ydy = xdx;
    int ts = ds.tilesize;
    int e1x = cx + static_cast<int>(xdx * ts / 3), e1y = cy + static_cast<int>(xdy * ts / 3);
    int e2x = cx - static_cast<int>(xdx * ts / 3), e2y = cy - static_cast<int>(xdy * ts / 3);
    int adx = static_cast<int>((ydx - xdx) * ts / 8), ady = static_cast<int>((ydy - xdy) * ts / 8);
    int adx2 = static_cast<int>((-ydx - xdx) * ts / 8), ady2 = static_cast<int>((-ydy - xdy) * ts / 8);

    dr.line(e1x, e1y, e2x, e2y, col);
    dr.line(e1x, e1y, e1x + adx, e1y + ady, col);
    dr.line(e1x, e1y, e1x + adx2, e1y + ady2, col);
}

void draw_square(Drawing dr, const DrawState &ds, int x, int y,
                 unsigned long flags, int ddx, int ddy) {
    int ts = ds.tilesize;
    int et = ds.edge_thickness();
    int lx = ds.coord(x), ly = ds.coord(y);

    {
        auto clip_guard = dr.scoped_clip(lx, ly, ts, ts);

        dr.rect(lx, ly, ts, ts,
                (flags & DRAW_WHITE ? COL_WHITEBG :
                 flags & DRAW_BLACK ? COL_BLACKBG : COL_BACKGROUND));

        int gridcol = (flags & DRAW_BLACK) ? COL_BLACKDOT : COL_GRID;
        dr.rect(lx, ly, 1, ts, gridcol);
        dr.rect(lx, ly, ts, 1, gridcol);

        if (flags & DRAW_ARROW) {
            draw_arrow(dr, ds, lx + ts / 2, ly + ts / 2, ddx, ddy,
                       (flags & DRAW_CURSOR) ? COL_CURSOR : COL_ARROW);
        } else if (flags & DRAW_CURSOR) {
            int cs = ds.cursor_size();
            dr.rect_outline(lx + ts / 2 - cs, ly + ts / 2 - cs,
                            2 * cs + 1, 2 * cs + 1, COL_CURSOR);
        }

        if (flags & DRAW_EDGE_L)
            dr.rect(lx, ly, et, ts, COL_EDGE);
        if (flags & DRAW_EDGE_R)
            dr.rect(lx + ts - et + 1, ly, et - 1, ts, COL_EDGE);
        if (flags & DRAW_EDGE_U)
            dr.rect(lx, ly, ts, et, COL_EDGE);
        if (flags & DRAW_EDGE_D)
            dr.rect(lx, ly + ts - et + 1, ts, et - 1, COL_EDGE);
        if (flags & DRAW_CORNER_UL)
            dr.rect(lx, ly, et, et, COL_EDGE);
        if (flags & DRAW_CORNER_UR)
            dr.rect(lx + ts - et + 1, ly, et - 1, et, COL_EDGE);
        if (flags & DRAW_CORNER_DL)
            dr.rect(lx, ly + ts - et + 1, et, et - 1, COL_EDGE);
        if (flags & DRAW_CORNER_DR)
            dr.rect(lx + ts - et + 1, ly + ts - et + 1, et - 1, et - 1, COL_EDGE);

        for (int dy = 0; dy < 3; ++dy) {
            for (int dx = 0; dx < 3; ++dx) {
                int dotval = static_cast<int>((flags >> (DOT_SHIFT_C + DOT_SHIFT_M * (dy * 3 + dx))) &
                                              ((1UL << DOT_SHIFT_M) - 1));
                if (dotval) {
                    dr.circle(lx + dx * ts / 2, ly + dy * ts / 2, ds.dot_size(),
                              (dotval == 1 ? COL_WHITEDOT : COL_BLACKDOT), COL_BLACKDOT);
                }
            }
        }
    }
    dr.update(lx, ly, ts, ts);
}

void calculate_opposite_point(const UI &ui, const DrawState &ds,
                              int x, int y, int &oppositex, int &oppositey) {
    oppositex = 2 * ds.scoord(ui.dotx) - x;
    oppositey = 2 * ds.scoord(ui.doty) - y;
}

} // namespace

class GalaxiesGame final : public Game {
public:
    const char *name() const override { return "Galaxies"; }
    const char *winhelp_topic() const override { return "games.galaxies"; }
    const char *htmlhelp_topic() const override { return "galaxies"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
#ifdef EDITOR
    bool can_solve() const override { return false; }
    bool can_print() const override { return false; }
    bool wants_statusbar() const override { return true; }
#else
    bool can_solve() const override { return true; }
    bool can_print() const override { return true; }
    bool wants_statusbar() const override { return false; }
#endif
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        const auto &[w, h, diff] = kPresets[0];
        return std::make_unique<Params>(w, h, diff);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &[w, h, diff] : kPresets) {
            std::string title = std::to_string(w) + "x" + std::to_string(h) +
                                " " + galaxies_diffnames[diff];
            out.push_back({std::move(title), std::make_unique<Params>(w, h, diff)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();
        params.h = params.w = std::atoi(p);
        params.diff = DIFF_NORMAL;
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            params.h = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        }
        if (*p == 'd') {
            ++p;
            for (int i = 0; i <= DIFF_UNREASONABLE; ++i)
                if (*p == galaxies_diffchars[i])
                    params.diff = i;
            if (*p) ++p;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        return encode_params_str(static_cast<const Params &>(gp), full);
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::choices("Difficulty", DIFFCONFIG, p.diff),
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
        if (p.w < 3 || p.h < 3)
            return "Width and height must both be at least 3";
        if (p.w > INT_MAX / 2 || p.h > INT_MAX / 2 ||
            p.w > (INT_MAX - p.w * 2 - p.h * 2 - 1) / 4 / p.h)
            return "Width times height must not be unreasonably large";
        assert(p.diff <= DIFF_UNREASONABLE);
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        State state = blank_game(params.w, params.h);
        int sz = state.sx * state.sy;
        std::vector<int> scratch(static_cast<std::size_t>(sz));
        int diff = DIFF_NORMAL;

        while (true) {
            int best_wiggliness = -1;
            std::optional<State> best_state;

            for (int i = 0; i < kGenerateTries; ++i) {
                do {
                    clear_game(state, true);
                    generate_pass(state, rs, scratch, 100, GP_DOTS);
                    game_update_dots(state);
                } while (state.ndots() == 1);

                int this_wiggliness = measure_wiggliness(state);
                debug(("Grid gen #%d: wiggliness=%d", i, this_wiggliness));
                if (this_wiggliness > best_wiggliness) {
                    best_wiggliness = this_wiggliness;
                    best_state = state;
                    debug((" new best"));
                }
                debug(("\n"));
            }
            assert(best_state);
            state = std::move(*best_state);

#ifdef DEBUGGING
            {
                std::string tmp = encode_game(state);
                debug(("new_game_desc state %dx%d:%s\n", params.w, params.h, tmp.c_str()));
            }
#endif

            for (int i = 0; i < sz; ++i)
                if (state.grid[i].type == s_tile)
                    outline_tile_fordot(state, state.grid[i], true);
            bool cc = check_complete(state, nullptr, nullptr);
            assert(cc);

            State copy = state;
            clear_game(copy, false);
            dbg_state(copy);
            diff = solver_state(copy, params.diff);

            assert(diff != DIFF_IMPOSSIBLE);
            if (diff == params.diff)
                break;
#ifdef STANDALONE_SOLVER
            if (one_try)
                break;
#endif
        }

#ifdef STANDALONE_PICTURE_GENERATOR
        {
            int nposns = params.w * (params.h + 1) + params.h * (params.w + 1);
            std::vector<int> posns;
            posns.reserve(static_cast<std::size_t>(nposns));
            for (int i = 0; i < sz; ++i)
                if (state.grid[i].type == s_edge)
                    posns.push_back(i);
            assert(static_cast<int>(posns.size()) == nposns);

            rs.shuffle(std::span<int>(posns));

            for (int i = 0; i < nposns; ++i) {
                int x = posns[static_cast<std::size_t>(i)] % state.sx;
                int y = posns[static_cast<std::size_t>(i)] / state.sx;

                int x0 = ((x + 1) & ~1) - 1;
                int y0 = ((y + 1) & ~1) - 1;
                int x1 = 2 * x - x0;
                int y1 = 2 * y - y0;

                if (!state.in_grid(x0, y0) || !state.in_grid(x1, y1))
                    continue;
                Space &s0 = state.space_at(x0, y0);
                Space &s1 = state.space_at(x1, y1);
                assert(s0.type == s_tile && s1.type == s_tile);

                if (s0.dotx == s1.dotx && s0.doty == s1.doty)
                    continue;

                Space &d0 = state.space_at(s0.dotx, s0.doty);
                Space &d1 = state.space_at(s1.dotx, s1.doty);
                if ((d0.flags ^ d1.flags) & F_DOT_BLACK)
                    continue;

                int cx = d0.nassoc * d0.x + d1.nassoc * d1.x;
                int cy = d0.nassoc * d0.y + d1.nassoc * d1.y;
                int cn = d0.nassoc + d1.nassoc;
                if (cx % cn || cy % cn)
                    continue;
                cx /= cn;
                cy /= cn;
                assert(state.in_ui(cx, cy));

                int cx0 = ((cx + 1) & ~1) - 1;
                int cy0 = ((cy + 1) & ~1) - 1;
                int cx1 = 2 * cx - cx0;
                int cy1 = 2 * cy - cy0;
                bool ok = true;
                for (int ty = cy0; ty <= cy1; ty += 2) {
                    for (int tx = cx0; tx <= cx1; tx += 2) {
                        const Space &ts = state.space_at(tx, ty);
                        assert(ts.type == s_tile);
                        if ((ts.dotx != d0.x || ts.doty != d0.y) &&
                            (ts.dotx != d1.x || ts.doty != d1.y))
                            ok = false;
                    }
                }
                if (!ok) continue;

                for (int ty = 1; ty < state.sy && ok; ty += 2) {
                    for (int tx = 1; tx < state.sx; tx += 2) {
                        const Space &ts = state.space_at(tx, ty);
                        assert(ts.type == s_tile);
                        if ((ts.dotx != d0.x || ts.doty != d0.y) &&
                            (ts.dotx != d1.x || ts.doty != d1.y))
                            continue;
                        int tx1 = 2 * cx - tx;
                        int ty1 = 2 * cy - ty;
                        if (!state.in_grid(tx1, ty1)) {
                            ok = false;
                            break;
                        }
                        const Space &ts2 = state.space_at(tx1, ty1);
                        if ((ts2.dotx != d0.x || ts2.doty != d0.y) &&
                            (ts2.dotx != d1.x || ts2.doty != d1.y)) {
                            ok = false;
                            break;
                        }
                    }
                }
                if (!ok) continue;

                State copy2 = state;

                int d0x = d0.x, d0y = d0.y, d1x = d1.x, d1y = d1.y;
                unsigned int black_flag = d0.flags & F_DOT_BLACK;
                remove_dot(state.space_at(d0x, d0y));
                remove_dot(state.space_at(d1x, d1y));
                Space &dn = state.space_at(cx, cy);
                add_dot(dn);
                dn.flags |= black_flag;
                for (int ty = 1; ty < state.sy; ty += 2) {
                    for (int tx = 1; tx < state.sx; tx += 2) {
                        Space &ts = state.space_at(tx, ty);
                        assert(ts.type == s_tile);
                        if ((ts.dotx != d0x || ts.doty != d0y) &&
                            (ts.dotx != d1x || ts.doty != d1y))
                            continue;
                        add_assoc(state, ts, dn);
                    }
                }

                State copy = state;
                clear_game(copy, false);
                dbg_state(copy);
                int newdiff = solver_state(copy, params.diff);
                if (diff != newdiff) {
                    state = std::move(copy2);
                }
            }
        }
#endif

        std::string desc = encode_game(state);
#ifndef STANDALONE_SOLVER
        debug(("new_game_desc generated: \n"));
        dbg_state(state);
#endif

        State blank = blank_game(params.w, params.h);
        aux = diff_game(blank, state, true, -1);
        return desc;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        const char *why = nullptr;
        auto dummy = load_game(p, desc, &why);
        if (dummy) {
            assert(!why);
        } else {
            assert(why);
        }
        return why;
    }

    std::unique_ptr<GameState> new_game(midend *me, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto state = load_game(p, desc, nullptr);
        if (!state) {
            assert("Unable to load ?validated game.");
            return nullptr;
        }
#ifdef EDITOR
        state->me = me;
#else
        (void)me;
#endif
        return state;
    }

#ifndef EDITOR
    std::optional<std::string> solve(const GameState &orig_gs, const GameState &curr_gs,
                                     const char *aux, const char **) const override {
        const auto &state = static_cast<const State &>(orig_gs);
        const auto &currstate = static_cast<const State &>(curr_gs);
        std::unique_ptr<State> tosolve;

        if (aux) {
            auto moved = execute_move(state, aux);
            tosolve.reset(static_cast<State *>(moved.release()));
        } else {
            auto try_curr = std::make_unique<State>(currstate);
            int diff = solver_state(*try_curr, DIFF_UNREASONABLE);
            if (diff != DIFF_UNFINISHED && diff != DIFF_IMPOSSIBLE) {
                debug(("solve_game solved with current state.\n"));
                tosolve = std::move(try_curr);
            } else {
                auto try_orig = std::make_unique<State>(state);
                diff = solver_state(*try_orig, DIFF_UNREASONABLE);
                if (diff != DIFF_UNFINISHED && diff != DIFF_IMPOSSIBLE) {
                    debug(("solve_game solved with original state.\n"));
                    tosolve = std::move(try_orig);
                }
            }
        }

        if (!tosolve) return std::nullopt;

        int sz = tosolve->sx * tosolve->sy;
        for (int i = 0; i < sz; ++i)
            tosolve->grid[i].flags &= ~F_TILE_ASSOC;
        return diff_game(currstate, *tosolve, true, -1);
    }
#endif

    std::string text_format(const GameState &gs) const override {
        return format_state_text(static_cast<const State &>(gs));
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cur_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

#ifndef EDITOR
    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &state = static_cast<const State &>(gs);
        if (IS_CURSOR_SELECT(button) && ui.cur_visible) {
            const Space &sp = state.space_at(ui.cur_x, ui.cur_y);
            if (ui.dragging) {
                if (ui.cur_x == ui.srcx && ui.cur_y == ui.srcy)
                    return "Cancel";
                if (ok_to_add_assoc_with_opposite(
                        state, state.space_at(ui.cur_x, ui.cur_y),
                        state.space_at(ui.dotx, ui.doty)))
                    return "Place";
                return (ui.srcx == ui.dotx && ui.srcy == ui.doty) ? "Cancel" : "Remove";
            } else if (sp.flags & F_DOT) {
                return "New arrow";
            } else if (sp.flags & F_TILE_ASSOC) {
                return "Move arrow";
            } else if (sp.type == s_edge && edge_placement_legal(state, ui.cur_x, ui.cur_y)) {
                return (sp.flags & F_EDGE_SET) ? "Clear" : "Edge";
            }
        }
        return "";
    }
#endif

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

#ifdef EDITOR
        (void)ui;
        int px = static_cast<int>(2 * ds.from_coord_f(static_cast<float>(x)) + 0.5f);
        int py = static_cast<int>(2 * ds.from_coord_f(static_cast<float>(y)) + 0.5f);

        if (button == 'C' || button == 'c')
            return MoveResult::move("C");

        if (button == 'S' || button == 's') {
            State tmp = state;
            int cdiff = solver_state(tmp, DIFF_UNREASONABLE - 1);
            return MoveResult::move(diff_game(state, tmp, false, cdiff));
        }

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            if (!state.in_ui(px, py)) return MoveResult::unused();
            const Space &sp = state.space_at(px, py);
            if (!dot_is_possible(state, sp, true)) return MoveResult::no_effect();
            char ch = (button == LEFT_BUTTON) ? 'D' : 'd';
            return MoveResult::move(std::string(1, ch) + std::to_string(px) + "," + std::to_string(py));
        }

        return MoveResult::unused();
#else
        if (button == 'H' || button == 'h') {
            State tmp = state;
            solver_obvious(tmp);
            return MoveResult::move(diff_game(state, tmp, false, -1));
        }

        auto finish_drop = [&](int px, int py) -> MoveResult {
            ui.dragging = false;
            if (px == ui.srcx && py == ui.srcy)
                return MoveResult::ui_update();

            std::string buf;
            const char *sep = "";
            if ((ui.srcx != ui.dotx || ui.srcy != ui.doty) &&
                (state.space_at(ui.srcx, ui.srcy).flags & F_TILE_ASSOC)) {
                buf += std::string(sep) + "U" + std::to_string(ui.srcx) + "," + std::to_string(ui.srcy);
                sep = ";";
            }

            if (state.in_ui(px, py)) {
                const Space &sp = state.space_at(px, py);
                const Space &dot = state.space_at(ui.dotx, ui.doty);
                if (ok_to_add_assoc_with_opposite(state, sp, dot)) {
                    buf += std::string(sep) + "A" + std::to_string(px) + "," + std::to_string(py) +
                           "," + std::to_string(ui.dotx) + "," + std::to_string(ui.doty);
                }
            }

            if (!buf.empty())
                return MoveResult::move(std::move(buf));
            return MoveResult::ui_update();
        };

        if (button == LEFT_BUTTON) {
            ui.cur_visible = false;
            int px = 0, py = 0;
            coord_round_to_edge(ds.from_coord_f(static_cast<float>(x)),
                                ds.from_coord_f(static_cast<float>(y)), px, py);
            if (!state.in_ui(px, py)) return MoveResult::unused();
            if (!edge_placement_legal(state, px, py)) return MoveResult::no_effect();
            return MoveResult::move("E" + std::to_string(px) + "," + std::to_string(py));
        } else if (button == RIGHT_BUTTON) {
            ui.cur_visible = false;
            int px = static_cast<int>(2 * ds.from_coord_f(static_cast<float>(x)) + 0.5f);
            int py = static_cast<int>(2 * ds.from_coord_f(static_cast<float>(y)) + 0.5f);

            const Space *dot = nullptr;
            for (int py1 = py - 1; py1 <= py + 1 && !dot; ++py1) {
                for (int px1 = px - 1; px1 <= px + 1 && !dot; ++px1) {
                    if (px1 >= 0 && px1 < state.sx &&
                        py1 >= 0 && py1 < state.sy &&
                        x >= ds.scoord(px1 - 1) && x < ds.scoord(px1 + 1) &&
                        y >= ds.scoord(py1 - 1) && y < ds.scoord(py1 + 1) &&
                        (state.space_at(px1, py1).flags & F_DOT)) {
                        dot = &state.space_at(px1, py1);
                        ui.srcx = px1;
                        ui.srcy = py1;
                    }
                }
            }

            if (!dot) {
                px = 2 * ds.from_coord(x + ds.tilesize) - 1;
                py = 2 * ds.from_coord(y + ds.tilesize) - 1;
                if (px >= 0 && px < state.sx && py >= 0 && py < state.sy) {
                    const Space &sp = state.space_at(px, py);
                    if (sp.flags & F_TILE_ASSOC) {
                        dot = &state.space_at(sp.dotx, sp.doty);
                        ui.srcx = px;
                        ui.srcy = py;
                    }
                }
            }

            if (dot) {
                ui.dragging = true;
                ui.dx = x;
                ui.dy = y;
                ui.dotx = dot->x;
                ui.doty = dot->y;
                return MoveResult::ui_update();
            }
            return MoveResult::no_effect();
        } else if (button == RIGHT_DRAG && ui.dragging) {
            ui.dx = x;
            ui.dy = y;
            return MoveResult::ui_update();
        } else if (button == RIGHT_RELEASE && ui.dragging) {
            int px = 2 * ds.from_coord(x + ds.tilesize) - 1;
            int py = 2 * ds.from_coord(y + ds.tilesize) - 1;
            return finish_drop(px, py);
        } else if (IS_CURSOR_MOVE(button)) {
            int cx = ui.cur_x - 1, cy = ui.cur_y - 1;
            char *ret = move_cursor(button, &cx, &cy, state.sx - 2, state.sy - 2,
                                    false, &ui.cur_visible);
            ui.cur_x = cx + 1;
            ui.cur_y = cy + 1;
            if (ui.dragging) {
                ui.dx = ds.scoord(ui.cur_x);
                ui.dy = ds.scoord(ui.cur_y);
            }
            if (ret == MOVE_UI_UPDATE) return MoveResult::ui_update();
            if (ret == MOVE_NO_EFFECT) return MoveResult::no_effect();
            return MoveResult::unused();
        } else if (IS_CURSOR_SELECT(button)) {
            if (!ui.cur_visible) {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
            const Space &sp = state.space_at(ui.cur_x, ui.cur_y);
            if (ui.dragging) {
                return finish_drop(ui.cur_x, ui.cur_y);
            } else if (sp.flags & F_DOT) {
                ui.dragging = true;
                ui.dx = ds.scoord(ui.cur_x);
                ui.dy = ds.scoord(ui.cur_y);
                ui.dotx = ui.srcx = ui.cur_x;
                ui.doty = ui.srcy = ui.cur_y;
                return MoveResult::ui_update();
            } else if (sp.flags & F_TILE_ASSOC) {
                assert(sp.type == s_tile);
                ui.dragging = true;
                ui.dx = ds.scoord(ui.cur_x);
                ui.dy = ds.scoord(ui.cur_y);
                ui.dotx = sp.dotx;
                ui.doty = sp.doty;
                ui.srcx = ui.cur_x;
                ui.srcy = ui.cur_y;
                return MoveResult::ui_update();
            } else if (sp.type == s_edge && edge_placement_legal(state, ui.cur_x, ui.cur_y)) {
                return MoveResult::move("E" + std::to_string(ui.cur_x) + "," + std::to_string(ui.cur_y));
            }
        }

        return MoveResult::unused();
#endif
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move_sv) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ret = std::make_unique<State>(state);
        bool currently_solving = false;

        std::string move_str(move_sv);
        const char *move = move_str.c_str();
        debug(("%s\n", move));

        while (*move) {
            char c = *move;
            if (c == 'E' || c == 'U' || c == 'M'
#ifdef EDITOR
                || c == 'D' || c == 'd'
#endif
                ) {
                ++move;
                int x = 0, y = 0, n = 0;
                if (std::sscanf(move, "%d,%d%n", &x, &y, &n) != 2 || !ret->in_ui(x, y))
                    return nullptr;

                Space &sp = ret->space_at(x, y);
#ifdef EDITOR
                if (c == 'D' || c == 'd') {
                    if (!dot_is_possible(*ret, sp, true)) return nullptr;
                    unsigned int newf = F_DOT | (c == 'd' ? F_DOT_BLACK : 0);
                    unsigned int currf = sp.flags;
                    unsigned int maskf = F_DOT | F_DOT_BLACK;
                    if (currf & maskf) {
                        sp.flags &= ~maskf;
                        if ((currf & maskf) != newf)
                            sp.flags |= newf;
                    } else {
                        sp.flags |= newf;
                    }
                    sp.nassoc = 0;
                    game_update_dots(*ret);
                } else
#endif
                if (c == 'E') {
                    if (sp.type != s_edge) return nullptr;
                    sp.flags ^= F_EDGE_SET;
                } else if (c == 'U') {
                    if (sp.type != s_tile || !(sp.flags & F_TILE_ASSOC))
                        return nullptr;
                    if (currently_solving)
                        remove_assoc(*ret, sp);
                    else
                        remove_assoc_with_opposite(*ret, sp);
                } else if (c == 'M') {
                    if (!(sp.flags & F_DOT)) return nullptr;
                    sp.flags ^= F_DOT_HOLD;
                }
                move += n;
            } else if (c == 'A' || c == 'a') {
                ++move;
                int x = 0, y = 0, ax = 0, ay = 0, n = 0;
                if (std::sscanf(move, "%d,%d,%d,%d%n", &x, &y, &ax, &ay, &n) != 4 ||
                    x < 1 || y < 1 || x >= ret->sx - 1 || y >= ret->sy - 1 ||
                    ax < 1 || ay < 1 || ax >= ret->sx - 1 || ay >= ret->sy - 1)
                    return nullptr;

                Space &dot = ret->space_at(ax, ay);
                if (!(dot.flags & F_DOT)) return nullptr;
                if (dot.flags & F_DOT_HOLD) return nullptr;

                for (int dx = -1; dx <= 1; ++dx) {
                    for (int dy = -1; dy <= 1; ++dy) {
                        Space &sp = ret->space_at(x + dx, y + dy);
                        if (sp.type != s_tile) continue;
                        if (sp.flags & F_TILE_ASSOC) {
                            const Space &existing_dot = ret->space_at(sp.dotx, sp.doty);
                            if (existing_dot.flags & F_DOT_HOLD) continue;
                        }
                        if (currently_solving)
                            add_assoc(*ret, sp, dot);
                        else
                            add_assoc_with_opposite(*ret, sp, dot);
                    }
                }
                move += n;
#ifdef EDITOR
            } else if (c == 'C') {
                ++move;
                clear_game(*ret, true);
            } else if (c == 'i') {
                ++move;
                int diff = 0;
                for (; diff <= DIFF_UNREASONABLE; ++diff)
                    if (*move == galaxies_diffchars[diff])
                        break;
                if (diff > DIFF_UNREASONABLE) return nullptr;
                ret->cdiff = diff;
                ++move;
            } else if (c == 'I') {
                ++move;
                int diff = -1;
                switch (*move) {
                    case 'A': diff = DIFF_AMBIGUOUS; break;
                    case 'I': diff = DIFF_IMPOSSIBLE; break;
                    case 'U': diff = DIFF_UNFINISHED; break;
                    default: return nullptr;
                }
                ret->cdiff = diff;
                ++move;
#endif
            } else if (c == 'S') {
                ++move;
                ret->used_solve = true;
                currently_solving = true;
            } else {
                return nullptr;
            }

            if (*move == ';')
                ++move;
            else if (*move)
                return nullptr;
        }

        if (check_complete(*ret, nullptr, nullptr))
            ret->completed = true;
        return ret;
    }

    void compute_size(const GameParams &gp, int sz, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int border = sz;
        x = border * 2 + p.w * sz;
        y = border * 2 + p.h * sz;
    }

    void set_size(Drawing dr, GameDrawState &gds, const GameParams &, int sz) const override {
        auto &ds = static_cast<DrawState &>(gds);
        ds.tilesize = sz;
        assert(sz > 0);
        ds.dr = dr.raw();

        assert(!ds.bl);
        ds.bl = blitter_new(dr.raw(), sz, sz);
        assert(!ds.blmirror);
        ds.blmirror = blitter_new(dr.raw(), sz, sz);
        assert(!ds.cur_bl);
        ds.cur_bl = blitter_new(dr.raw(), sz, sz);
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_WHITEBG, COL_BLACKBG);

        ret[COL_WHITEDOT] = {1.0f, 1.0f, 1.0f};
        ret[COL_WHITEBG]  = {1.0f, 1.0f, 1.0f};
        ret[COL_BLACKDOT] = {0.0f, 0.0f, 0.0f};
        ret[COL_BLACKBG]  = {ret[COL_BACKGROUND].r * 0.3f,
                             ret[COL_BACKGROUND].g * 0.3f,
                             ret[COL_BACKGROUND].b * 0.3f};
        ret[COL_GRID]     = {ret[COL_BACKGROUND].r * 0.8f,
                             ret[COL_BACKGROUND].g * 0.8f,
                             ret[COL_BACKGROUND].b * 0.8f};
        ret[COL_EDGE]     = {0.0f, 0.0f, 0.0f};
        ret[COL_ARROW]    = {0.0f, 0.0f, 0.0f};

#ifdef EDITOR
        ret[COL_BACKGROUND].r = ret[COL_BACKGROUND].r * 0.8f;
        ret[COL_BACKGROUND].g = ret[COL_BACKGROUND].r * 0.8f;
        ret[COL_BACKGROUND].b = std::min(ret[COL_BACKGROUND].r * 1.4f, 1.0f);
#endif

        ret[COL_CURSOR] = {
            std::min(ret[COL_BACKGROUND].r * 1.4f, 1.0f),
            ret[COL_BACKGROUND].r * 0.8f,
            ret[COL_BACKGROUND].r * 0.8f
        };
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing dr, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->dr = dr.raw();
        ds->w = state.w;
        ds->h = state.h;
        ds->grid.resize(state.w, state.h, 0xFFFFFFFFUL);
        ds->dx.resize(state.w, state.h, 0);
        ds->dy.resize(state.w, state.h, 0);
        ds->colour_scratch.assign(static_cast<std::size_t>(state.w * state.h), 0);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = ds.w, h = ds.h;
        int ts = ds.tilesize;
        int et = ds.edge_thickness();
        int cs = ds.cursor_size();
        bool flashing = false;

        if (flashtime > 0.0f) {
            int frame = static_cast<int>(flashtime / kFlashTime);
            flashing = (frame % 2 == 0);
        }

        if (ds.dragging) {
            assert(ds.bl);
            assert(ds.blmirror);
            blitter_load(dr.raw(), ds.blmirror, ds.oppx, ds.oppy);
            dr.update(ds.oppx, ds.oppy, ts, ts);
            blitter_load(dr.raw(), ds.bl, ds.dragx, ds.dragy);
            dr.update(ds.dragx, ds.dragy, ts, ts);
            ds.dragging = false;
        }
        if (ds.cur_visible) {
            assert(ds.cur_bl);
            blitter_load(dr.raw(), ds.cur_bl, ds.cx, ds.cy);
            dr.update(ds.cx, ds.cy, cs * 2 + 1, cs * 2 + 1);
            ds.cur_visible = false;
        }

        if (!ds.started) {
            dr.rect(ds.border() - et + 1, ds.border() - et + 1,
                    w * ts + et * 2 - 1, h * ts + et * 2 - 1, COL_EDGE);
            dr.update(0, 0, ds.draw_width(), ds.draw_height());
            ds.started = true;
        }

        check_complete(state, nullptr, ds.colour_scratch.data());

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                unsigned long flags = 0;
                int ddx = 0, ddy = 0;

                if (state.space_at(x * 2, y * 2 + 1).flags & F_EDGE_SET) flags |= DRAW_EDGE_L;
                if (state.space_at(x * 2 + 2, y * 2 + 1).flags & F_EDGE_SET) flags |= DRAW_EDGE_R;
                if (state.space_at(x * 2 + 1, y * 2).flags & F_EDGE_SET) flags |= DRAW_EDGE_U;
                if (state.space_at(x * 2 + 1, y * 2 + 2).flags & F_EDGE_SET) flags |= DRAW_EDGE_D;

                if ((x > 0 && (state.space_at(x * 2 - 1, y * 2).flags & F_EDGE_SET)) ||
                    (y > 0 && (state.space_at(x * 2, y * 2 - 1).flags & F_EDGE_SET)))
                    flags |= DRAW_CORNER_UL;
                if ((x + 1 < w && (state.space_at(x * 2 + 3, y * 2).flags & F_EDGE_SET)) ||
                    (y > 0 && (state.space_at(x * 2 + 2, y * 2 - 1).flags & F_EDGE_SET)))
                    flags |= DRAW_CORNER_UR;
                if ((x > 0 && (state.space_at(x * 2 - 1, y * 2 + 2).flags & F_EDGE_SET)) ||
                    (y + 1 < h && (state.space_at(x * 2, y * 2 + 3).flags & F_EDGE_SET)))
                    flags |= DRAW_CORNER_DL;
                if ((x + 1 < w && (state.space_at(x * 2 + 3, y * 2 + 2).flags & F_EDGE_SET)) ||
                    (y + 1 < h && (state.space_at(x * 2 + 2, y * 2 + 3).flags & F_EDGE_SET)))
                    flags |= DRAW_CORNER_DR;

                const Space &sp = state.space_at(x * 2 + 1, y * 2 + 1);
                const Space *opp = (sp.flags & F_TILE_ASSOC) ? tile_opposite(state, sp) : nullptr;
                int col_val = ds.colour_scratch[static_cast<std::size_t>(y * w + x)];
                if (col_val && !flashing) {
                    flags |= (col_val == 2 ? DRAW_BLACK : DRAW_WHITE);
                }

                if ((sp.flags & F_TILE_ASSOC) && !col_val) {
                    if (ui.dragging && ui.srcx == x * 2 + 1 && ui.srcy == y * 2 + 1) {
                        // source tile
                    } else if (ui.dragging && opp && ui.srcx == opp->x && ui.srcy == opp->y) {
                        // opposite of source tile
                    } else if (sp.doty != y * 2 + 1 || sp.dotx != x * 2 + 1) {
                        flags |= DRAW_ARROW;
                        ddy = sp.doty - (y * 2 + 1);
                        ddx = sp.dotx - (x * 2 + 1);
                    }
                }

                for (int dy = 0; dy < 3; ++dy) {
                    for (int dx = 0; dx < 3; ++dx) {
                        const Space &dsp = state.space_at(x * 2 + dx, y * 2 + dy);
                        if (dsp.flags & F_DOT) {
                            unsigned long dotval = (dsp.flags & F_DOT_BLACK) ? DOT_BLACK : DOT_WHITE;
                            flags |= dotval << (DOT_SHIFT_C + DOT_SHIFT_M * (dy * 3 + dx));
                        }
                    }
                }

                if (ui.cur_visible &&
                    ui.cur_x == x * 2 + 1 && ui.cur_y == y * 2 + 1 &&
                    !(state.space_at(x * 2 + 1, y * 2 + 1).flags & F_DOT))
                    flags |= DRAW_CURSOR;

                if (ds.grid(x, y) != flags || ds.dx(x, y) != ddx || ds.dy(x, y) != ddy) {
                    draw_square(dr, ds, x, y, flags, ddx, ddy);
                    ds.grid(x, y) = flags;
                    ds.dx(x, y) = ddx;
                    ds.dy(x, y) = ddy;
                }
            }
        }

        if (ui.cur_visible) {
            const Space &sp = state.space_at(ui.cur_x, ui.cur_y);
            ds.cur_visible = true;
            ds.cx = ds.scoord(ui.cur_x) - cs;
            ds.cy = ds.scoord(ui.cur_y) - cs;
            blitter_save(dr.raw(), ds.cur_bl, ds.cx, ds.cy);
            if (sp.flags & F_DOT) {
                dr.circle(ds.scoord(ui.cur_x), ds.scoord(ui.cur_y),
                          ds.dot_size(), COL_CURSOR, COL_BLACKDOT);
            } else if (sp.type != s_tile) {
                int dx = (ui.cur_x % 2) ? cs : cs / 3;
                int dy = (ui.cur_y % 2) ? cs : cs / 3;
                int x1 = ds.scoord(ui.cur_x) - dx, y1 = ds.scoord(ui.cur_y) - dy;
                dr.rect(x1, y1, dx * 2 + 1, dy * 2 + 1, COL_CURSOR);
            }
            dr.update(ds.cx, ds.cy, cs * 2 + 1, cs * 2 + 1);
        }

        if (ui.dragging) {
            int oppx = 0, oppy = 0;
            ds.dragging = true;
            ds.dragx = ui.dx - ts / 2;
            ds.dragy = ui.dy - ts / 2;
            calculate_opposite_point(ui, ds, ui.dx, ui.dy, oppx, oppy);
            ds.oppx = oppx - ts / 2;
            ds.oppy = oppy - ts / 2;

            blitter_save(dr.raw(), ds.bl, ds.dragx, ds.dragy);
            {
                auto cg = dr.scoped_clip(ds.dragx, ds.dragy, ts, ts);
                draw_arrow(dr, ds, ui.dx, ui.dy, ds.scoord(ui.dotx) - ui.dx,
                           ds.scoord(ui.doty) - ui.dy, COL_ARROW);
            }
            dr.update(ds.dragx, ds.dragy, ts, ts);

            blitter_save(dr.raw(), ds.blmirror, ds.oppx, ds.oppy);
            {
                auto cg = dr.scoped_clip(ds.oppx, ds.oppy, ts, ts);
                draw_arrow(dr, ds, oppx, oppy, ds.scoord(ui.dotx) - oppx,
                           ds.scoord(ui.doty) - oppy, COL_ARROW);
            }
            dr.update(ds.oppx, ds.oppy, ts, ts);
        }

#ifdef EDITOR
        if (state.cdiff != -1)
            dr.status_bar(std::string("Puzzle is ") + galaxies_diffnames[state.cdiff] + ".");
        else
            dr.status_bar("");
#endif
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs, int, GameUI *) const override {
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        if (!oldstate.completed && newstate.completed && !newstate.used_solve)
            return 3.0f * kFlashTime;
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &gs, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        const auto &state = static_cast<const State &>(gs);
        if (ui.cur_visible) {
            const Space &sp = state.space_at(ui.cur_x, ui.cur_y);
            int cs = ds.cursor_size();
            if (sp.flags & F_DOT) {
                int dot_sz = ds.dot_size();
                *x = ds.scoord(ui.cur_x) - dot_sz;
                *y = ds.scoord(ui.cur_y) - dot_sz;
                *w = *h = 2 * dot_sz + 1;
            } else if (sp.type != s_tile) {
                int dx = (ui.cur_x % 2) ? cs : cs / 3;
                int dy = (ui.cur_y % 2) ? cs : cs / 3;
                *x = ds.scoord(ui.cur_x) - dx;
                *y = ds.scoord(ui.cur_y) - dy;
                *w = dx * 2 + 1;
                *h = dy * 2 + 1;
            } else {
                *x = ds.scoord(ui.cur_x) - cs;
                *y = ds.scoord(ui.cur_y) - cs;
                *w = *h = 2 * cs + 1;
            }
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

#ifndef EDITOR
    void print_size(const GameParams &gp, const GameUI *ui, float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 800, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int sz) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.w, h = state.h;
        DrawState ds;
        ds.tilesize = sz;
        int ts = ds.tilesize;
        int et = ds.edge_thickness();

        int white = print_mono_colour(dr.raw(), 1);
        int black = print_mono_colour(dr.raw(), 0);
        int blackish = print_hatched_colour(dr.raw(), HATCH_X);

        DisjointSet dsf(w * h);
        std::vector<int> colours(static_cast<std::size_t>(w * h));
        check_complete(state, &dsf, colours.data());

        print_line_width(dr.raw(), ts / 64);
        for (int x = 1; x < w; ++x)
            dr.line(ds.coord(x), ds.coord(0), ds.coord(x), ds.coord(h), black);
        for (int y = 1; y < h; ++y)
            dr.line(ds.coord(0), ds.coord(y), ds.coord(w), ds.coord(y), black);

        std::vector<int> coords;
        for (int i = 0; i < w * h; ++i) {
            int j = dsf.canonify(i);
            if (colours[static_cast<std::size_t>(j)] != 0) {
                int x = i % w;
                int y = i / w;
                int dx = -1, dy = 0;
                coords.clear();
                while (true) {
                    if (!coords.empty() && x == i % w && y == i / w && dx == -1 && dy == 0)
                        break;

                    coords.push_back(ds.coord((2 * x + 1 + dx + dy) / 2));
                    coords.push_back(ds.coord((2 * y + 1 + dy - dx) / 2));

                    if (x - dy < 0 || x - dy >= w || y + dx < 0 || y + dx >= h ||
                        dsf.canonify((y + dx) * w + (x - dy)) != j) {
                        int t = dx;
                        dx = -dy;
                        dy = t;
                    } else if (x + dx - dy >= 0 && x + dx - dy < w &&
                               y + dy + dx >= 0 && y + dy + dx < h &&
                               dsf.canonify((y + dy + dx) * w + (x + dx - dy)) == j) {
                        x += dx;
                        y += dy;
                        int t = dx;
                        dx = dy;
                        dy = -t;
                        x -= dx;
                        y -= dy;
                    } else {
                        x -= dy;
                        y += dx;
                    }
                }

                dr.polygon(coords, colours[static_cast<std::size_t>(j)] == 2 ? blackish : -1, black);
                colours[static_cast<std::size_t>(j)] = 0;
            }
        }

        for (int y = 0; y <= h; ++y) {
            for (int x = 0; x <= w; ++x) {
                if (x < w && (state.space_at(x * 2 + 1, y * 2).flags & F_EDGE_SET))
                    dr.rect(ds.coord(x) - et, ds.coord(y) - et, et * 2 + ts, et * 2, black);
                if (y < h && (state.space_at(x * 2, y * 2 + 1).flags & F_EDGE_SET))
                    dr.rect(ds.coord(x) - et, ds.coord(y) - et, et * 2, et * 2 + ts, black);
            }
        }

        for (int y = 0; y <= 2 * h; ++y) {
            for (int x = 0; x <= 2 * w; ++x) {
                if (state.space_at(x, y).flags & F_DOT) {
                    int cx = static_cast<int>((x / 2.0) * ts + ds.border());
                    int cy = static_cast<int>((y / 2.0) * ts + ds.border());
                    dr.circle(cx, cy, ds.dot_size(),
                              (state.space_at(x, y).flags & F_DOT_BLACK) ? black : white, black);
                }
            }
        }
    }
#endif
};

} // namespace puzzles::galaxies_game

PUZZLES_REGISTER_GAME(galaxies, puzzles::galaxies_game::GalaxiesGame)

#ifdef STANDALONE_SOLVER

namespace {

const char *quis = nullptr;

[[noreturn]] void usage_exit(const char *msg) {
    if (msg)
        std::fprintf(stderr, "%s: %s\n", quis, msg);
    std::fprintf(stderr, "Usage: %s [--seed SEED] --soak <params> | [game_id [game_id ...]]\n", quis);
    std::exit(1);
}

void dump_state(const puzzles::galaxies_game::State &state) {
    std::string temp = puzzles::galaxies_game::format_state_text(state);
    std::printf("%s\n", temp.c_str());
}

int gen(const puzzles::galaxies_game::GalaxiesGame &game,
        const puzzles::galaxies_game::Params &p, puzzles::Random rs, bool show_debug) {
    using namespace puzzles::galaxies_game;
#ifndef DEBUGGING
    solver_show_working = show_debug;
#else
    (void)show_debug;
#endif
    std::printf("Generating a %dx%d %s puzzle.\n",
                p.w, p.h, galaxies_diffnames[p.diff]);

    std::optional<std::string> aux;
    std::string desc = game.new_desc(p, rs, aux, false);
    auto gs = game.new_game(nullptr, p, desc);
    auto &state = static_cast<State &>(*gs);
    dump_state(state);

    int diff = solver_state(state, DIFF_UNREASONABLE);
    std::printf("Generated %s game %dx%d:%s\n",
                galaxies_diffnames[diff], p.w, p.h, desc.c_str());
    dump_state(state);

    return diff;
}

void soak(const puzzles::galaxies_game::GalaxiesGame &game,
          const puzzles::galaxies_game::Params &p, puzzles::Random rs) {
    using namespace puzzles::galaxies_game;
#ifndef DEBUGGING
    solver_show_working = false;
#endif
    std::time_t tt_start = std::time(nullptr), tt_now = tt_start;
    std::array<int, DIFF_MAX> diffs{};
    int n = 0, ndots = 0, nspaces = 0;
    one_try = true;

    std::printf("Soak-generating a %dx%d grid, max. diff %s.\n",
                p.w, p.h, galaxies_diffnames[p.diff]);
    std::printf("   [");
    for (int i = 0; i < DIFF_MAX; ++i)
        std::printf("%s%s", (i == 0) ? "" : ", ", galaxies_diffnames[i]);
    std::printf("]\n");

    while (true) {
        std::optional<std::string> aux;
        std::string desc = game.new_desc(p, rs, aux, false);
        auto gs = game.new_game(nullptr, p, desc);
        auto &st = static_cast<State &>(*gs);
        int diff = solver_state(st, p.diff);
        nspaces += st.w * st.h;
        for (int i = 0; i < st.sx * st.sy; ++i)
            if (st.grid[i].flags & F_DOT) ++ndots;

        diffs[static_cast<std::size_t>(diff)]++;
        ++n;
        std::time_t tt_last = std::time(nullptr);
        if (tt_last > tt_now) {
            tt_now = tt_last;
            std::printf("%d total, %3.1f/s, [",
                        n, static_cast<double>(n) / (static_cast<double>(tt_now - tt_start)));
            for (int i = 0; i < DIFF_MAX; ++i)
                std::printf("%s%.1f%%", (i == 0) ? "" : ", ",
                            100.0 * (static_cast<double>(diffs[static_cast<std::size_t>(i)]) / static_cast<double>(n)));
            std::printf("], %.1f%% dots\n",
                        100.0 * (static_cast<double>(ndots) / static_cast<double>(nspaces)));
        }
    }
}

} // namespace

int main(int argc, char **argv) {
    using namespace puzzles::galaxies_game;
    GalaxiesGame game;
    char *id = nullptr;
    bool do_soak = false, verbose = false;
    std::time_t seed = std::time(nullptr);

    quis = argv[0];
    while (--argc > 0) {
        char *arg = *++argv;
        if (std::strcmp(arg, "-v") == 0) {
            verbose = true;
        } else if (std::strcmp(arg, "--seed") == 0) {
            if (argc == 0) usage_exit("--seed needs an argument");
            seed = static_cast<std::time_t>(std::atoi(*++argv));
            --argc;
        } else if (std::strcmp(arg, "--soak") == 0) {
            do_soak = true;
        } else if (*arg == '-') {
            usage_exit("unrecognised option");
        } else {
            id = arg;
        }
    }

    auto gp = game.default_params();
    auto &p = static_cast<Params &>(*gp);
    random_state *raw_rs = random_new(reinterpret_cast<const char *>(&seed), sizeof(std::time_t));
    puzzles::Random rs(raw_rs);

    if (do_soak) {
        if (!id) usage_exit("need one argument for --soak");
        game.decode_params(p, *argv);
        soak(game, p, rs);
        random_free(raw_rs);
        return 0;
    }

    if (!id) {
        while (true) {
            p.w = static_cast<int>(rs.upto(15)) + 3;
            p.h = static_cast<int>(rs.upto(15)) + 3;
            p.diff = static_cast<int>(rs.upto(DIFF_UNREASONABLE));
            gen(game, p, rs, false);
        }
    }

    char *desc = std::strchr(id, ':');
    if (!desc) {
        game.decode_params(p, id);
        gen(game, p, rs, verbose);
    } else {
#ifndef DEBUGGING
        solver_show_working = true;
#endif
        *desc++ = '\0';
        game.decode_params(p, id);
        if (const char *err = game.validate_desc(p, desc)) {
            std::fprintf(stderr, "%s: %s\n", argv[0], err);
            random_free(raw_rs);
            return 1;
        }
        auto gs = game.new_game(nullptr, p, desc);
        auto &s = static_cast<State &>(*gs);
        int diff = solver_state(s, DIFF_UNREASONABLE);
        dump_state(s);
        std::printf("Puzzle is %s.\n", galaxies_diffnames[diff]);
    }

    random_free(raw_rs);
    return 0;
}

#endif

#ifdef STANDALONE_PICTURE_GENERATOR

int main(int argc, char **argv) {
    using namespace puzzles::galaxies_game;
    GalaxiesGame game;
    std::time_t seed = std::time(nullptr);
    char buf[4096];

    auto gp = game.default_params();
    auto &par = static_cast<Params &>(*gp);
    if (argc > 1)
        game.decode_params(par, argv[1]);
    par.w = par.h = -1;

    picture.clear();
    int x = 0, y = 0;
    while (std::fgets(buf, sizeof(buf), stdin)) {
        buf[std::strcspn(buf, "\r\n")] = '\0';
        if (std::strncmp(buf, "#define", 7) == 0) {
            char *num = buf + std::strlen(buf);
            while (num > buf && std::isdigit(static_cast<unsigned char>(num[-1])))
                --num;
            char *symend = num;
            while (symend > buf && std::isspace(static_cast<unsigned char>(symend[-1])))
                --symend;

            if (symend - 5 >= buf && std::strncmp(symend - 5, "width", 5) == 0)
                par.w = std::atoi(num);
            else if (symend - 6 >= buf && std::strncmp(symend - 6, "height", 6) == 0)
                par.h = std::atoi(num);
        } else {
            if (picture.empty()) {
                if (par.w < 0 || par.h < 0) {
                    std::printf("failed to read width and height\n");
                    return 1;
                }
                picture.assign(static_cast<std::size_t>(par.w * par.h), -1);
            }

            char *p = buf;
            while (*p) {
                while (*p && (*p == ',' || std::isspace(static_cast<unsigned char>(*p))))
                    ++p;
                char *wordstart = p;
                while (*p && !(*p == ',' || *p == '}' || std::isspace(static_cast<unsigned char>(*p))))
                    ++p;
                if (*p) *p++ = '\0';

                if (wordstart[0] == '0' &&
                    (wordstart[1] == 'x' || wordstart[1] == 'X') &&
                    !wordstart[2 + std::strspn(wordstart + 2, "0123456789abcdefABCDEF")]) {
                    unsigned long byte = std::strtoul(wordstart + 2, nullptr, 16);
                    for (int i = 0; i < 8; ++i) {
                        int bit = static_cast<int>((byte >> i) & 1);
                        if (y < par.h && x < par.w)
                            picture[static_cast<std::size_t>(y * par.w + x)] = bit;
                        ++x;
                    }
                    if (x >= par.w) {
                        x = 0;
                        ++y;
                    }
                }
            }
        }
    }

    for (int i = 0; i < par.w * par.h; ++i) {
        if (picture[static_cast<std::size_t>(i)] < 0) {
            std::fprintf(stderr, "failed to read enough bitmap data\n");
            return 1;
        }
    }

    random_state *raw_rs = random_new(reinterpret_cast<const char *>(&seed), sizeof(std::time_t));
    puzzles::Random rs(raw_rs);

    std::optional<std::string> aux;
    std::string desc = game.new_desc(par, rs, aux, false);
    std::string params = game.encode_params(par, false);
    std::printf("%s:%s\n", params.c_str(), desc.c_str());

    random_free(raw_rs);
    return 0;
}

#endif
