/*
 * bridges.cpp: Implementation of the Nikoli game 'Bridges'.
 */

#include "puzzles/dsf.hpp"
#include "puzzles/findloop.hpp"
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
#include <string>
#include <vector>

namespace puzzles::bridges_game {

constexpr int kMaxBridges = 4;
constexpr int kPreferredTileSize = 24;
constexpr float kFlashTime = 0.50f;
constexpr int kMaxNewIslandTries = 50;
constexpr int kMinSensibleIslands = 3;

enum Colour {
    COL_BACKGROUND,
    COL_FOREGROUND,
    COL_HIGHLIGHT, COL_LOWLIGHT,
    COL_SELECTED, COL_MARK,
    COL_HINT, COL_GRID,
    COL_WARNING,
    COL_CURSOR,
    NCOLOURS
};

enum PrefItem {
    PREF_SHOW_HINTS,
    N_PREF_ITEMS
};

struct Params : Cloneable<Params, GameParams> {
    int w = 7;
    int h = 7;
    int maxb = 2;
    int islands = 30;      // %age of island squares
    int expansion = 10;    // %age chance of expansion
    bool allowloops = true;
    int difficulty = 0;

    Params() = default;
    Params(int w_, int h_, int maxb_, int islands_, int expansion_,
           bool allowloops_, int difficulty_)
        : w(w_), h(h_), maxb(maxb_), islands(islands_), expansion(expansion_),
          allowloops(allowloops_), difficulty(difficulty_) {}
};

// General flags used by all structs
constexpr unsigned int G_ISLAND  = 0x0001;
constexpr unsigned int G_LINEV   = 0x0002; // contains a vert. line
constexpr unsigned int G_LINEH   = 0x0004; // contains a horiz. line (mutex with LINEV)
constexpr unsigned int G_LINE    = (G_LINEV | G_LINEH);
constexpr unsigned int G_MARKV   = 0x0008;
constexpr unsigned int G_MARKH   = 0x0010;
constexpr unsigned int G_MARK    = (G_MARKV | G_MARKH);
constexpr unsigned int G_NOLINEV = 0x0020;
constexpr unsigned int G_NOLINEH = 0x0040;
constexpr unsigned int G_NOLINE  = (G_NOLINEV | G_NOLINEH);

// Flags used by the error checker
constexpr unsigned int G_WARN    = 0x0080;

// Flags used by the solver etc.
constexpr unsigned int G_SWEEP   = 0x1000;

using GridType = unsigned int;

struct SolverState {
    DisjointSet dsf;
    DisjointSet tmpdsf;

    explicit SolverState(int wh) : dsf(wh), tmpdsf(wh) {}
};

struct SurroundPoint {
    int x = 0, y = 0, dx = 0, dy = 0, off = 0;
};

struct Surrounds {
    std::array<SurroundPoint, 4> points{};
    int npoints = 0;
    int nislands = 0;
};

struct Island {
    int x = 0;
    int y = 0;
    int count = 0;
    Surrounds adj{};

    int orth_x(int j) const noexcept { return x + adj.points[j].off * adj.points[j].dx; }
    int orth_y(int j) const noexcept { return y + adj.points[j].off * adj.points[j].dy; }
};

struct UI;
struct DrawState;

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int maxb = 0;
    bool completed = false;
    bool solved = false;
    bool allowloops = true;
    Params params; // used by the aux solver

    Grid2D<GridType> grid;
    Grid2D<signed char> possv;
    Grid2D<signed char> possh;
    Grid2D<signed char> lines;
    Grid2D<signed char> maxv;
    Grid2D<signed char> maxh;
    std::vector<Island> islands;
    Grid2D<int> gridi; // -1 if no island, else index into islands
    std::shared_ptr<SolverState> solver;

    bool in_grid(int x, int y) const noexcept { return x >= 0 && x < w && y >= 0 && y < h; }
    int dindex(int x, int y) const noexcept { return y * w + x; }

    int possibles(int dx, int x, int y) const noexcept {
        return dx ? possh(x, y) : possv(x, y);
    }
    int maximum(int dx, int x, int y) const noexcept {
        return dx ? maxh(x, y) : maxv(x, y);
    }
    int grid_count(int x, int y, GridType f) const noexcept {
        return (grid(x, y) & f) ? lines(x, y) : 0;
    }

    Island *island_at(int x, int y) noexcept {
        int idx = gridi(x, y);
        return idx >= 0 ? &islands[idx] : nullptr;
    }
    const Island *island_at(int x, int y) const noexcept {
        int idx = gridi(x, y);
        return idx >= 0 ? &islands[idx] : nullptr;
    }

    std::string format_state_text() const;
    void island_set_surrounds(Island &is) const;
    void island_find_orthogonal(Island &is) const;
    bool island_hasbridge(const Island &is, int direction) const noexcept;
    const Island *island_find_connection(const Island &is, int adjpt) const noexcept;
    int island_add(int x, int y, int count);
    void island_join(const Island &i1, const Island &i2, int n, bool is_max);
    int island_countbridges(const Island &is) const noexcept;
    int island_adjspace(const Island &is, bool marks, int missing, int direction) const noexcept;
    int island_countspaces(const Island &is, bool marks) const noexcept;
    int island_isadj(const Island &is, int direction) const noexcept;
    int island_countadj(const Island &is) const noexcept;
    void island_togglemark(const Island &is);
    bool island_impossible(const Island &is, bool strict) const noexcept;
    std::string encode_game() const;
    std::string game_state_diff(const State &dest) const;
    void map_update_possibles();
    void map_count();
    void map_find_orthogonal();
    bool map_hasloops(bool mark);
    void map_group();
    bool map_group_check(int canon, bool warn, int *nislands_r);
    bool map_group_full(int &ngroups_r);
    bool map_check();
    void map_clear();
    void solve_join(const Island &is, int direction, int n, bool is_max);
    int solve_fillone(const Island &is);
    int solve_fill(const Island &is);
    bool solve_island_stage1(const Island &is, bool &didsth_r);
    bool solve_island_checkloop(const Island &is, int direction);
    bool solve_island_stage2(const Island &is, bool &didsth_r);
    bool solve_island_subgroup(const Island &is, int direction);
    bool solve_island_impossible() const;
    bool solve_island_stage3(const Island &is, bool &didsth_r);
    int solve_sub(int difficulty);
    void solve_for_hint();
    int solve_from_scratch(int difficulty);
    MoveResult update_drag_dst(UI &ui, const DrawState &ds, int nx, int ny) const;
    bool between_island(int sx, int sy, int dx, int dy) const noexcept;
    void lines_lvlh(const UI &ui, int x, int y, GridType v, int &lv_r, int &lh_r) const noexcept;
};

struct UI : GameUI {
    int dragx_src = -1, dragy_src = -1; // source; -1 means no drag
    int dragx_dst = -1, dragy_dst = -1; // src's closest orth island
    GridType todraw = 0;
    bool dragging = false;
    bool drag_is_noline = false;
    int nlines = 0;

    int cur_x = 0, cur_y = 0; // cursor position
    bool cur_visible = false;
    bool show_hints = false;

    MoveResult cancel_drag() noexcept {
        dragx_src = dragy_src = -1;
        dragx_dst = dragy_dst = -1;
        dragging = false;
        return MoveResult::ui_update();
    }
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    int w = 0, h = 0;
    Grid2D<unsigned long> grid;
    Grid2D<unsigned long> newgrid;
    bool started = false;
    bool dragging = false;

    int border() const noexcept { return tilesize / 2; }
    int coord(int c) const noexcept { return c * tilesize + border(); }
    int from_coord(int c) const noexcept { return (c - border() + tilesize) / tilesize - 1; }
    int line_width() const noexcept { return tilesize / 8; }
    int ts8(int x) const noexcept { return (x * tilesize) / 8; }
    int offset(int thing) const noexcept { return (tilesize / 2) - (thing / 2); }
    int island_radius() const noexcept { return (tilesize * 12) / 20; }
    int island_numsize(int clue) const noexcept {
        return (clue < 10) ? (tilesize * 7) / 10 : (tilesize * 5) / 10;
    }
};

// Drawing bitfield constants
constexpr unsigned long DL_COUNTMASK    = 0x07;
constexpr unsigned long DL_COUNT_CROSS  = 0x06;
constexpr unsigned long DL_COUNT_HINT   = 0x07;
constexpr unsigned long DL_COLMASK      = 0x18;
constexpr unsigned long DL_COL_NORMAL   = 0x00;
constexpr unsigned long DL_COL_WARNING  = 0x08;
constexpr unsigned long DL_COL_FLASH    = 0x10;
constexpr unsigned long DL_COL_SELECTED = 0x18;
constexpr unsigned long DL_LOCK         = 0x20;
constexpr unsigned long DL_MASK         = 0x3F;

constexpr unsigned long DI_COLMASK      = 0x03;
constexpr unsigned long DI_COL_NORMAL   = 0x00;
constexpr unsigned long DI_COL_FLASH    = 0x01;
constexpr unsigned long DI_COL_WARNING  = 0x02;
constexpr unsigned long DI_COL_SELECTED = 0x03;
constexpr unsigned long DI_BGMASK       = 0x0C;
constexpr unsigned long DI_BG_NO_ISLAND = 0x00;
constexpr unsigned long DI_BG_NORMAL    = 0x04;
constexpr unsigned long DI_BG_MARK      = 0x08;
constexpr unsigned long DI_BG_CURSOR    = 0x0C;
constexpr unsigned long DI_MASK         = 0x0F;

constexpr int D_I_ISLAND_SHIFT   = 0;
constexpr int D_I_LINE_SHIFT_L   = 4;
constexpr int D_I_LINE_SHIFT_R   = 10;
constexpr int D_I_LINE_SHIFT_U   = 16;
constexpr int D_I_LINE_SHIFT_D   = 24;

constexpr int D_L_ISLAND_SHIFT_L = 0;
constexpr int D_L_ISLAND_SHIFT_R = 4;
constexpr int D_L_ISLAND_SHIFT_U = 8;
constexpr int D_L_ISLAND_SHIFT_D = 12;
constexpr int D_L_LINE_SHIFT_H   = 16;
constexpr int D_L_LINE_SHIFT_V   = 22;

namespace {

struct PresetDef {
    int w, h, maxb, islands, expansion;
    bool allowloops;
    int difficulty;
};

constexpr std::array<PresetDef, 9> kPresets = {{
    { 7,  7, 2, 30, 10, true, 0},
    { 7,  7, 2, 30, 10, true, 1},
    { 7,  7, 2, 30, 10, true, 2},
    {10, 10, 2, 30, 10, true, 0},
    {10, 10, 2, 30, 10, true, 1},
    {10, 10, 2, 30, 10, true, 2},
    {15, 15, 2, 30, 10, true, 0},
    {15, 15, 2, 30, 10, true, 1},
    {15, 15, 2, 30, 10, true, 2},
}};

Params make_params(const PresetDef &d) {
    return Params(d.w, d.h, d.maxb, d.islands, d.expansion, d.allowloops, d.difficulty);
}

bool within(int x, int a, int b) noexcept {
    return (a > b) ? (x >= b && x <= a) : (x >= a && x <= b);
}

} // namespace

std::string State::format_state_text() const {
    std::string ret;
    ret.reserve(static_cast<std::size_t>(h) * static_cast<std::size_t>(w + 1));

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            GridType g = grid(x, y);
            int nl = lines(x, y);
            const Island *is = island_at(x, y);
            if (is) {
                ret.push_back(static_cast<char>('0' + is->count));
            } else if (g & G_LINEV) {
                ret.push_back((nl > 1) ? '"' : (nl == 1) ? '|' : '!');
            } else if (g & G_LINEH) {
                ret.push_back((nl > 1) ? '=' : (nl == 1) ? '-' : '~');
            } else {
                ret.push_back('.');
            }
        }
        ret.push_back('\n');
    }
    return ret;
}

void State::island_set_surrounds(Island &is) const {
    assert(in_grid(is.x, is.y));
    is.adj.npoints = is.adj.nislands = 0;
    auto add_point = [&](bool cond, int ddx, int ddy) {
        if (cond) {
            auto &pt = is.adj.points[is.adj.npoints++];
            pt = {is.x + ddx, is.y + ddy, ddx, ddy, 0};
        }
    };
    add_point(is.x > 0, -1, 0);
    add_point(is.x < w - 1, +1, 0);
    add_point(is.y > 0, 0, -1);
    add_point(is.y < h - 1, 0, +1);
}

void State::island_find_orthogonal(Island &is) const {
    is.adj.nislands = 0;
    for (int i = 0; i < is.adj.npoints; ++i) {
        int dx = is.adj.points[i].dx;
        int dy = is.adj.points[i].dy;
        int x = is.x + dx;
        int y = is.y + dy;
        int off = 1;
        is.adj.points[i].off = 0;
        while (in_grid(x, y)) {
            if (grid(x, y) & G_ISLAND) {
                is.adj.points[i].off = off;
                is.adj.nislands++;
                break;
            }
            ++off;
            x += dx;
            y += dy;
        }
    }
}

bool State::island_hasbridge(const Island &is, int direction) const noexcept {
    int x = is.adj.points[direction].x;
    int y = is.adj.points[direction].y;
    GridType gline = is.adj.points[direction].dx ? G_LINEH : G_LINEV;
    return (grid(x, y) & gline) != 0;
}

const Island *State::island_find_connection(const Island &is, int adjpt) const noexcept {
    assert(adjpt < is.adj.npoints);
    if (!is.adj.points[adjpt].off) return nullptr;
    if (!island_hasbridge(is, adjpt)) return nullptr;
    const Island *is_r = island_at(is.orth_x(adjpt), is.orth_y(adjpt));
    assert(is_r);
    return is_r;
}

int State::island_add(int x, int y, int count) {
    assert(!(grid(x, y) & G_ISLAND));
    grid(x, y) |= G_ISLAND;

    int idx = static_cast<int>(islands.size());
    Island is;
    is.x = x;
    is.y = y;
    is.count = count;
    island_set_surrounds(is);
    islands.push_back(is);
    gridi(x, y) = idx;
    return idx;
}

// n = -1 means 'flip NOLINE flags [and set line to 0].'
void State::island_join(const Island &i1, const Island &i2, int n, bool is_max) {
    assert(n >= -1 && n <= maxb);

    if (i1.x == i2.x) {
        int x = i1.x;
        int s = std::min(i1.y, i2.y) + 1;
        int e = std::max(i1.y, i2.y) - 1;
        for (int y = s; y <= e; ++y) {
            if (is_max) {
                maxv(x, y) = static_cast<signed char>(n);
            } else if (n < 0) {
                grid(x, y) ^= G_NOLINEV;
            } else if (n == 0) {
                grid(x, y) &= ~G_LINEV;
            } else {
                grid(x, y) |= G_LINEV;
                lines(x, y) = static_cast<signed char>(n);
            }
        }
    } else if (i1.y == i2.y) {
        int y = i1.y;
        int s = std::min(i1.x, i2.x) + 1;
        int e = std::max(i1.x, i2.x) - 1;
        for (int x = s; x <= e; ++x) {
            if (is_max) {
                maxh(x, y) = static_cast<signed char>(n);
            } else if (n < 0) {
                grid(x, y) ^= G_NOLINEH;
            } else if (n == 0) {
                grid(x, y) &= ~G_LINEH;
            } else {
                grid(x, y) |= G_LINEH;
                lines(x, y) = static_cast<signed char>(n);
            }
        }
    } else {
        assert(!"island_join: islands not orthogonal.");
    }
}

int State::island_countbridges(const Island &is) const noexcept {
    int c = 0;
    for (int i = 0; i < is.adj.npoints; ++i) {
        c += grid_count(is.adj.points[i].x, is.adj.points[i].y,
                        is.adj.points[i].dx ? G_LINEH : G_LINEV);
    }
    return c;
}

int State::island_adjspace(const Island &is, bool marks, int missing, int direction) const noexcept {
    int x = is.adj.points[direction].x;
    int y = is.adj.points[direction].y;
    int dx = is.adj.points[direction].dx;
    GridType gline = dx ? G_LINEH : G_LINEV;

    if (marks) {
        GridType mline = dx ? G_MARKH : G_MARKV;
        if (grid(x, y) & mline) return 0;
    }
    int poss = std::min(possibles(dx, x, y), missing);
    int curr = grid_count(x, y, gline);
    poss = std::min(poss, maximum(dx, x, y) - curr);
    return poss;
}

int State::island_countspaces(const Island &is, bool marks) const noexcept {
    int missing = is.count - island_countbridges(is);
    if (missing < 0) return 0;

    int c = 0;
    for (int i = 0; i < is.adj.npoints; ++i)
        c += island_adjspace(is, marks, missing, i);
    return c;
}

int State::island_isadj(const Island &is, int direction) const noexcept {
    int x = is.adj.points[direction].x;
    int y = is.adj.points[direction].y;
    int dx = is.adj.points[direction].dx;
    GridType mline = dx ? G_MARKH : G_MARKV;
    GridType gline = dx ? G_LINEH : G_LINEV;

    if (grid(x, y) & mline) {
        return grid_count(x, y, gline);
    }
    return possibles(dx, x, y);
}

int State::island_countadj(const Island &is) const noexcept {
    int nadj = 0;
    for (int i = 0; i < is.adj.npoints; ++i)
        if (island_isadj(is, i)) ++nadj;
    return nadj;
}

void State::island_togglemark(const Island &is) {
    grid(is.x, is.y) ^= G_MARK;

    for (int x = 0; x < w; ++x)
        for (int y = 0; y < h; ++y)
            if (!(grid(x, y) & G_ISLAND))
                grid(x, y) &= ~G_MARK;

    for (const auto &isl : islands) {
        if (!(grid(isl.x, isl.y) & G_MARK))
            continue;
        for (int j = 0; j < isl.adj.npoints; ++j) {
            if (!isl.adj.points[j].off) continue;
            assert(isl.adj.points[j].off > 1);
            GridType flag = isl.adj.points[j].dy ? G_MARKV : G_MARKH;
            for (int o = 1; o < isl.adj.points[j].off; ++o) {
                grid(isl.x + isl.adj.points[j].dx * o,
                     isl.y + isl.adj.points[j].dy * o) |= flag;
            }
        }
    }
}

bool State::island_impossible(const Island &is, bool strict) const noexcept {
    int curr = island_countbridges(is);
    int nspc = is.count - curr;

    if (nspc < 0)
        return true;
    if (curr + island_countspaces(is, false) < is.count)
        return true;
    if (strict && curr < is.count)
        return true;

    int nsurrspc = 0;
    for (int i = 0; i < is.adj.npoints; ++i) {
        int dx = is.adj.points[i].dx;
        if (!is.adj.points[i].off) continue;
        if (possibles(dx, is.adj.points[i].x, is.adj.points[i].y) == 0) continue;

        const Island *is_orth = island_at(is.orth_x(i), is.orth_y(i));
        assert(is_orth);

        int ifree = is_orth->count - island_countbridges(*is_orth);
        if (ifree > 0) {
            int bmax = maximum(dx, is.adj.points[i].x, is.adj.points[i].y);
            int bcurr = grid_count(is.adj.points[i].x, is.adj.points[i].y,
                                   dx ? G_LINEH : G_LINEV);
            assert(bcurr <= bmax);
            nsurrspc += std::min(ifree, bmax - bcurr);
        }
    }
    return nsurrspc < nspc;
}

std::string State::encode_game() const {
    std::string ret;
    ret.reserve(static_cast<std::size_t>(w * h));
    int run = 0;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const Island *is = island_at(x, y);
            if (is) {
                if (run) {
                    ret.push_back(static_cast<char>(('a' - 1) + run));
                    run = 0;
                }
                if (is->count < 10)
                    ret.push_back(static_cast<char>('0' + is->count));
                else
                    ret.push_back(static_cast<char>('A' + (is->count - 10)));
            } else {
                if (run == 26) {
                    ret.push_back(static_cast<char>(('a' - 1) + run));
                    run = 0;
                }
                ++run;
            }
        }
    }
    if (run)
        ret.push_back(static_cast<char>(('a' - 1) + run));
    return ret;
}

std::string State::game_state_diff(const State &dest) const {
    std::string move = "S";
    assert(islands.size() == dest.islands.size());

    for (std::size_t i = 0; i < islands.size(); ++i) {
        const Island &is_s = islands[i];
        const Island &is_d = dest.islands[i];
        assert(is_s.x == is_d.x && is_s.y == is_d.y);
        assert(is_s.adj.npoints == is_d.adj.npoints);

        for (int d = 0; d < is_s.adj.npoints; ++d) {
            if (is_s.adj.points[d].dx == -1 || is_s.adj.points[d].dy == -1)
                continue;

            int x = is_s.adj.points[d].x;
            int y = is_s.adj.points[d].y;
            GridType gline = is_s.adj.points[d].dx ? G_LINEH : G_LINEV;
            GridType nline = is_s.adj.points[d].dx ? G_NOLINEH : G_NOLINEV;
            const Island *is_orth = dest.island_at(is_d.orth_x(d), is_d.orth_y(d));

            int dest_cnt = dest.grid_count(x, y, gline);
            if (grid_count(x, y, gline) != dest_cnt) {
                assert(is_orth);
                move += ";L" + std::to_string(is_s.x) + "," + std::to_string(is_s.y) +
                        "," + std::to_string(is_orth->x) + "," + std::to_string(is_orth->y) +
                        "," + std::to_string(dest_cnt);
            }
            if ((grid(x, y) & nline) != (dest.grid(x, y) & nline)) {
                assert(is_orth);
                move += ";N" + std::to_string(is_s.x) + "," + std::to_string(is_s.y) +
                        "," + std::to_string(is_orth->x) + "," + std::to_string(is_orth->y);
            }
        }
        if ((grid(is_s.x, is_s.y) & G_MARK) != (dest.grid(is_d.x, is_d.y) & G_MARK)) {
            move += ";M" + std::to_string(is_s.x) + "," + std::to_string(is_s.y);
        }
    }
    return move;
}

void State::map_update_possibles() {
    // Vertical stripes [un]setting possv
    for (int x = 0; x < w; ++x) {
        int idx = x;
        int s = -1, e = -1;
        bool bl = false;
        int mb = params.maxb;
        const Island *is_s = nullptr;

        int y = 0;
        for (; y < h; ++y) {
            int gi = gridi[idx];
            if (gi >= 0) {
                is_s = &islands[gi];
                mb = is_s->count;
                break;
            }
            possv[idx] = 0;
            idx += w;
        }
        for (; y < h; ++y) {
            mb = std::min(mb, static_cast<int>(maxv[idx]));
            int gi = gridi[idx];
            if (gi >= 0) {
                assert(is_s);
                const Island *is_f = &islands[gi];
                int np = std::min(mb, is_f->count);
                if (s != -1) {
                    signed char val = static_cast<signed char>(bl ? 0 : np);
                    for (int i = s; i <= e; ++i)
                        possv(x, i) = val;
                }
                s = y + 1;
                bl = false;
                is_s = is_f;
                mb = is_s->count;
            } else {
                e = y;
                if (grid[idx] & (G_LINEH | G_NOLINEV)) bl = true;
            }
            idx += w;
        }
        if (s != -1) {
            for (int i = s; i <= e; ++i)
                possv(x, i) = 0;
        }
    }

    // Horizontal stripes [un]setting possh
    for (int y = 0; y < h; ++y) {
        int idx = y * w;
        int s = -1, e = -1;
        bool bl = false;
        int mb = params.maxb;
        const Island *is_s = nullptr;

        int x = 0;
        for (; x < w; ++x) {
            int gi = gridi[idx];
            if (gi >= 0) {
                is_s = &islands[gi];
                mb = is_s->count;
                break;
            }
            possh[idx] = 0;
            ++idx;
        }
        for (; x < w; ++x) {
            mb = std::min(mb, static_cast<int>(maxh[idx]));
            int gi = gridi[idx];
            if (gi >= 0) {
                assert(is_s);
                const Island *is_f = &islands[gi];
                int np = std::min(mb, is_f->count);
                if (s != -1) {
                    signed char val = static_cast<signed char>(bl ? 0 : np);
                    for (int i = s; i <= e; ++i)
                        possh(i, y) = val;
                }
                s = x + 1;
                bl = false;
                is_s = is_f;
                mb = is_s->count;
            } else {
                e = x;
                if (grid[idx] & (G_LINEV | G_NOLINEH)) bl = true;
            }
            ++idx;
        }
        if (s != -1) {
            for (int i = s; i <= e; ++i)
                possh(i, y) = 0;
        }
    }
}

void State::map_count() {
    for (auto &is : islands) {
        is.count = 0;
        for (int n = 0; n < is.adj.npoints; ++n) {
            int ax = is.adj.points[n].x;
            int ay = is.adj.points[n].y;
            GridType flag = (ax == is.x) ? G_LINEV : G_LINEH;
            if (grid(ax, ay) & flag)
                is.count += lines(ax, ay);
        }
    }
}

void State::map_find_orthogonal() {
    for (auto &is : islands)
        island_find_orthogonal(is);
}

namespace {

struct NeighbourCtx {
    State *state = nullptr;
    int i = 0, n = 0;
    std::array<int, 4> neighbours{};
};

int bridges_neighbour(int vertex, void *vctx) {
    auto *ctx = static_cast<NeighbourCtx *>(vctx);
    if (vertex >= 0) {
        State &st = *ctx->state;
        int w = st.w, x = vertex % w, y = vertex / w;
        GridType g = st.grid(x, y), gline = g & G_LINE;
        ctx->i = ctx->n = 0;

        if (const Island *is = st.island_at(x, y)) {
            for (int i = 0; i < is->adj.npoints; ++i) {
                GridType dirline = is->adj.points[i].dx ? G_LINEH : G_LINEV;
                if (st.grid(is->adj.points[i].x, is->adj.points[i].y) & dirline) {
                    ctx->neighbours[ctx->n++] =
                        is->adj.points[i].y * w + is->adj.points[i].x;
                }
            }
        } else if (gline) {
            int x1, y1, x2, y2;
            if (gline & G_LINEV) {
                x1 = x2 = x;
                y1 = y - 1; y2 = y + 1;
            } else {
                x1 = x - 1; x2 = x + 1;
                y1 = y2 = y;
            }
            assert(st.in_grid(x1, y1));
            assert(st.in_grid(x2, y2));
            if (st.grid(x1, y1) & (gline | G_ISLAND))
                ctx->neighbours[ctx->n++] = y1 * w + x1;
            if (st.grid(x2, y2) & (gline | G_ISLAND))
                ctx->neighbours[ctx->n++] = y2 * w + x2;
        }
    }

    return (ctx->i < ctx->n) ? ctx->neighbours[ctx->i++] : -1;
}

} // namespace

bool State::map_hasloops(bool mark) {
    LoopFinder fls(w * h);
    NeighbourCtx ctx{this, 0, 0, {}};
    bool ret = fls.run(w * h, [&](int v) { return bridges_neighbour(v, &ctx); });

    if (mark) {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int u = y * w + x;
                for (int v = bridges_neighbour(u, &ctx); v >= 0;
                     v = bridges_neighbour(-1, &ctx)) {
                    if (fls.is_loop_edge(u, v))
                        grid(x, y) |= G_WARN;
                }
            }
        }
    }

    return ret;
}

void State::map_group() {
    DisjointSet &dsf = solver->dsf;
    dsf.reinit();

    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            grid(x, y) &= ~(G_SWEEP | G_WARN);

            const Island *is = island_at(x, y);
            if (!is) continue;
            int d1 = dindex(x, y);
            for (int i = 0; i < is->adj.npoints; ++i) {
                if (is->adj.points[i].dx == -1 || is->adj.points[i].dy == -1)
                    continue;
                const Island *is_join = island_find_connection(*is, i);
                if (!is_join) continue;

                for (int x2 = x; x2 <= is_join->x; ++x2) {
                    for (int y2 = y; y2 <= is_join->y; ++y2) {
                        int d2 = dindex(x2, y2);
                        if (d1 != d2) dsf.merge(d1, d2);
                    }
                }
            }
        }
    }
}

bool State::map_group_check(int canon, bool warn, int *nislands_r) {
    DisjointSet &dsf = solver->dsf;
    int nislands = 0;
    bool allfull = true;

    for (const auto &is : islands) {
        if (dsf.canonify(dindex(is.x, is.y)) != canon) continue;
        grid(is.x, is.y) |= G_SWEEP;
        ++nislands;
        if (island_countbridges(is) != is.count)
            allfull = false;
    }
    if (warn && allfull && nislands != static_cast<int>(islands.size())) {
        for (int x = 0; x < w; ++x)
            for (int y = 0; y < h; ++y)
                if (dsf.canonify(dindex(x, y)) == canon)
                    grid(x, y) |= G_WARN;
    }
    if (nislands_r) *nislands_r = nislands;
    return allfull;
}

bool State::map_group_full(int &ngroups_r) {
    DisjointSet &dsf = solver->dsf;
    int ngroups = 0;
    bool anyfull = false;

    for (const auto &is : islands) {
        if (grid(is.x, is.y) & G_SWEEP) continue;
        ++ngroups;
        if (map_group_check(dsf.canonify(dindex(is.x, is.y)), true, nullptr))
            anyfull = true;
    }

    ngroups_r = ngroups;
    return anyfull;
}

bool State::map_check() {
    if (!allowloops) {
        if (map_hasloops(true))
            return false;
    }

    map_group();
    int ngroups = 0;
    if (map_group_full(ngroups)) {
        if (ngroups == 1) return true;
    }
    return false;
}

void State::map_clear() {
    for (auto &cell : grid)
        cell &= G_ISLAND;
}

void State::solve_join(const Island &is, int direction, int n, bool is_max) {
    const Island *is_orth = island_at(is.orth_x(direction), is.orth_y(direction));
    assert(is_orth);
    island_join(is, *is_orth, n, is_max);

    if (n > 0 && !is_max) {
        int d1 = dindex(is.x, is.y);
        int d2 = dindex(is_orth->x, is_orth->y);
        if (!solver->dsf.equivalent(d1, d2))
            solver->dsf.merge(d1, d2);
    }
}

int State::solve_fillone(const Island &is) {
    int nadded = 0;
    for (int i = 0; i < is.adj.npoints; ++i) {
        if (island_isadj(is, i) && !island_hasbridge(is, i)) {
            solve_join(is, i, 1, false);
            ++nadded;
        }
    }
    return nadded;
}

int State::solve_fill(const Island &is) {
    int missing = is.count - island_countbridges(is);
    if (missing < 0) return 0;

    int nadded = 0;
    for (int i = 0; i < is.adj.npoints; ++i) {
        int nnew = island_adjspace(is, true, missing, i);
        if (nnew) {
            int ncurr = grid_count(is.adj.points[i].x, is.adj.points[i].y,
                                   is.adj.points[i].dx ? G_LINEH : G_LINEV);
            solve_join(is, i, nnew + ncurr, false);
            nadded += nnew;
        }
    }
    return nadded;
}

bool State::solve_island_stage1(const Island &is, bool &didsth_r) {
    int bridges = island_countbridges(is);
    int nspaces = island_countspaces(is, true);
    int nadj = island_countadj(is);
    bool didsth = false;

    if (bridges > is.count) {
        return false;
    } else if (bridges == is.count) {
        if (!(grid(is.x, is.y) & G_MARK)) {
            island_togglemark(is);
            didsth = true;
        }
    } else if (grid(is.x, is.y) & G_MARK) {
        return false;
    } else {
        if (is.count == bridges + nspaces) {
            if (solve_fill(is) > 0) didsth = true;
        } else if (is.count > (nadj - 1) * maxb) {
            if (solve_fillone(is) > 0) didsth = true;
        }
    }

    if (didsth) {
        map_update_possibles();
        didsth_r = true;
    }
    return true;
}

bool State::solve_island_checkloop(const Island &is, int direction) {
    if (allowloops) return false;
    if (island_hasbridge(is, direction)) return false;
    if (island_isadj(is, direction) == 0) return false;

    const Island *is_orth = island_at(is.orth_x(direction), is.orth_y(direction));
    if (!is_orth) return false;

    int d1 = dindex(is.x, is.y);
    int d2 = dindex(is_orth->x, is_orth->y);
    return solver->dsf.equivalent(d1, d2);
}

bool State::solve_island_stage2(const Island &is, bool &didsth_r) {
    int navail = 0;
    bool added = false, removed = false;

    for (int i = 0; i < is.adj.npoints; ++i) {
        if (solve_island_checkloop(is, i)) {
            solve_join(is, i, -1, false);
            map_update_possibles();
            removed = true;
        } else {
            navail += island_isadj(is, i);
        }
    }

    for (int i = 0; i < is.adj.npoints; ++i) {
        if (!island_hasbridge(is, i)) {
            int nadj = island_isadj(is, i);
            if (nadj > 0 && (navail - nadj) < is.count) {
                solve_join(is, i, 1, false);
                added = true;
            }
        }
    }
    if (added) map_update_possibles();
    if (added || removed) didsth_r = true;
    return true;
}

bool State::solve_island_subgroup(const Island &is, int direction) {
    if (island_countbridges(is) < is.count)
        return false;

    if (direction >= 0) {
        const Island *is_join = island_at(is.orth_x(direction), is.orth_y(direction));
        assert(is_join);
        if (island_countbridges(*is_join) < is_join->count)
            return false;
    }

    int nislands = 0;
    if (map_group_check(solver->dsf.canonify(dindex(is.x, is.y)),
                        false, &nislands)) {
        if (nislands < static_cast<int>(islands.size()))
            return true;
    }
    return false;
}

bool State::solve_island_impossible() const {
    for (const auto &is : islands)
        if (island_impossible(is, false))
            return true;
    return false;
}

bool State::solve_island_stage3(const Island &is, bool &didsth_r) {
    int missing = is.count - island_countbridges(is);
    if (missing <= 0) return true;

    bool didsth = false;
    auto &ss = *solver;

    for (int i = 0; i < is.adj.npoints; ++i) {
        int x = is.adj.points[i].x;
        int y = is.adj.points[i].y;
        int spc = island_adjspace(is, true, missing, i);
        if (spc == 0) continue;

        int curr = grid_count(x, y, is.adj.points[i].dx ? G_LINEH : G_LINEV);
        int mb = -1;
        ss.tmpdsf = ss.dsf;
        for (int n = curr + 1; n <= curr + spc; ++n) {
            solve_join(is, i, n, false);
            map_update_possibles();

            if (solve_island_subgroup(is, i) || solve_island_impossible()) {
                mb = n - 1;
                break;
            }
        }
        solve_join(is, i, curr, false);
        ss.dsf = ss.tmpdsf;

        if (mb != -1) {
            if (mb == 0)
                solve_join(is, i, -1, false);
            else
                solve_join(is, i, mb, true);
            didsth = true;
        }
        map_update_possibles();
    }

    for (int i = 0; i < is.adj.npoints; ++i) {
        int spc = island_adjspace(is, true, missing, i);
        if (spc == 0) continue;

        std::array<int, 4> before{};
        for (int j = 0; j < is.adj.npoints; ++j) {
            before[j] = grid_count(is.adj.points[j].x, is.adj.points[j].y,
                                   is.adj.points[j].dx ? G_LINEH : G_LINEV);
        }
        if (before[i] != 0) continue;

        ss.tmpdsf = ss.dsf;
        for (int j = 0; j < is.adj.npoints; ++j) {
            int jspc = island_adjspace(is, true, missing, j);
            if (jspc == 0 || j == i) continue;
            solve_join(is, j, before[j] + jspc, false);
        }
        map_update_possibles();

        bool got = solve_island_subgroup(is, -1);

        for (int j = 0; j < is.adj.npoints; ++j)
            solve_join(is, j, before[j], false);
        ss.dsf = ss.tmpdsf;

        if (got) {
            solve_join(is, i, 1, false);
            didsth = true;
        }
        map_update_possibles();
    }

    if (didsth) didsth_r = true;
    return true;
}

int State::solve_sub(int difficulty) {
    while (true) {
        bool didsth = false;

        for (const auto &is : islands)
            if (!solve_island_stage1(is, didsth)) return 0;
        if (didsth) continue;
        if (difficulty < 1) break;

        for (const auto &is : islands) {
            if (grid(is.x, is.y) & G_MARK) continue;
            if (!solve_island_stage2(is, didsth)) return 0;
        }
        if (didsth) continue;
        if (difficulty < 2) break;

        for (const auto &is : islands)
            if (!solve_island_stage3(is, didsth)) return 0;
        if (didsth) continue;
        if (difficulty < 3) break;

        break;
    }
    return map_check() ? 1 : 0;
}

void State::solve_for_hint() {
    map_group();
    solve_sub(10);
}

int State::solve_from_scratch(int difficulty) {
    map_clear();
    map_group();
    map_update_possibles();
    return solve_sub(difficulty);
}

namespace {

std::unique_ptr<State> make_empty_state(const Params &p) {
    auto ret = std::make_unique<State>();
    int wh = p.w * p.h;

    ret->w = p.w;
    ret->h = p.h;
    ret->allowloops = p.allowloops;
    ret->maxb = p.maxb;
    ret->params = p;

    ret->grid.resize(p.w, p.h, 0);
    ret->possv.resize(p.w, p.h, 0);
    ret->possh.resize(p.w, p.h, 0);
    ret->lines.resize(p.w, p.h, 0);
    ret->maxv.resize(p.w, p.h, static_cast<signed char>(p.maxb));
    ret->maxh.resize(p.w, p.h, static_cast<signed char>(p.maxb));
    ret->gridi.resize(p.w, p.h, -1);
    ret->solver = std::make_shared<SolverState>(wh);

    return ret;
}

} // namespace

MoveResult State::update_drag_dst(UI &ui, const DrawState &ds, int nx, int ny) const {
    if (ui.dragx_src == -1 || ui.dragy_src == -1)
        return MoveResult::none();

    ui.dragx_dst = -1;
    ui.dragy_dst = -1;

    int ox = ds.coord(ui.dragx_src) + ds.tilesize / 2;
    int oy = ds.coord(ui.dragy_src) + ds.tilesize / 2;
    int dx = 0, dy = 0;
    GridType gtype = 0, ntype = 0, mtype = 0;
    int mb = 0;

    if (std::abs(nx - ox) < std::abs(ny - oy)) {
        dx = 0;
        dy = (ny - oy) < 0 ? -1 : 1;
        if (!in_grid(ui.dragx_src + dx, ui.dragy_src + dy))
            return MoveResult::ui_update();
        gtype = G_LINEV; ntype = G_NOLINEV; mtype = G_MARKV;
        mb = maxv(ui.dragx_src + dx, ui.dragy_src + dy);
    } else {
        dy = 0;
        dx = (nx - ox) < 0 ? -1 : 1;
        if (!in_grid(ui.dragx_src + dx, ui.dragy_src + dy))
            return MoveResult::ui_update();
        gtype = G_LINEH; ntype = G_NOLINEH; mtype = G_MARKH;
        mb = maxh(ui.dragx_src + dx, ui.dragy_src + dy);
    }

    if (ui.drag_is_noline) {
        ui.todraw = ntype;
    } else {
        GridType curr = grid(ui.dragx_src + dx, ui.dragy_src + dy);
        int currl = lines(ui.dragx_src + dx, ui.dragy_src + dy);
        if (curr & gtype) {
            if (currl == mb) {
                ui.todraw = 0;
                ui.nlines = 0;
            } else {
                ui.todraw = gtype;
                ui.nlines = currl + 1;
            }
        } else {
            ui.todraw = gtype;
            ui.nlines = 1;
        }
    }

    const Island *is = island_at(ui.dragx_src, ui.dragy_src);
    for (int i = 0; i < is->adj.npoints; ++i) {
        if (is->adj.points[i].off == 0) continue;
        GridType curr = grid(is->x + dx, is->y + dy);
        if (curr & mtype) continue;
        if (ui.drag_is_noline) {
            if (curr & gtype) continue;
        } else {
            if (possibles(dx, is->x + dx, is->y + dy) == 0) continue;
            if (curr & ntype) continue;
        }
        if (is->adj.points[i].dx == dx && is->adj.points[i].dy == dy) {
            ui.dragx_dst = is->orth_x(i);
            ui.dragy_dst = is->orth_y(i);
        }
    }
    return MoveResult::ui_update();
}

namespace {

MoveResult finish_drag(UI &ui) {
    if (ui.dragx_src == -1 || ui.dragy_src == -1)
        return MoveResult::none();
    if (ui.dragx_dst == -1 || ui.dragy_dst == -1)
        return ui.cancel_drag();

    std::string move;
    if (ui.drag_is_noline) {
        move = "N" + std::to_string(ui.dragx_src) + "," + std::to_string(ui.dragy_src) +
               "," + std::to_string(ui.dragx_dst) + "," + std::to_string(ui.dragy_dst);
    } else {
        move = "L" + std::to_string(ui.dragx_src) + "," + std::to_string(ui.dragy_src) +
               "," + std::to_string(ui.dragx_dst) + "," + std::to_string(ui.dragy_dst) +
               "," + std::to_string(ui.nlines);
    }

    ui.cancel_drag();
    return MoveResult::move(std::move(move));
}

} // namespace

bool State::between_island(int sx, int sy, int dx, int dy) const noexcept {
    int x = sx - dx, y = sy - dy;
    bool found_before = false;
    while (in_grid(x, y)) {
        if (grid(x, y) & G_ISLAND) { found_before = true; break; }
        x -= dx; y -= dy;
    }
    if (!found_before) return false;

    x = sx + dx; y = sy + dy;
    while (in_grid(x, y)) {
        if (grid(x, y) & G_ISLAND) return true;
        x += dx; y += dy;
    }
    return false;
}

void State::lines_lvlh(const UI &ui, int x, int y, GridType v,
                       int &lv_r, int &lh_r) const noexcept {
    int lv = (v & G_LINEV) ? lines(x, y) : 0;
    int lh = (v & G_LINEH) ? lines(x, y) : 0;

    if (ui.show_hints) {
        if (between_island(x, y, 0, 1) && !lv) lv = 1;
        if (between_island(x, y, 1, 0) && !lh) lh = 1;
    }
    lv_r = lv;
    lh_r = lh;
}

namespace {

void draw_cross(Drawing dr, const DrawState &ds, int ox, int oy, int col) {
    int off = ds.ts8(2);
    dr.line(ox, oy, ox + off, oy + off, col);
    dr.line(ox + off, oy, ox, oy + off, col);
}

void draw_general_line(Drawing dr, const DrawState &ds,
                       int ox, int oy, int fx, int fy, int ax, int ay,
                       int len, unsigned long ldata, int which) {
    int fg = ((ldata & DL_COUNTMASK) == DL_COUNT_HINT ? COL_HINT :
              (ldata & DL_COLMASK) == DL_COL_SELECTED ? COL_SELECTED :
              (ldata & DL_COLMASK) == DL_COL_FLASH ? COL_HIGHLIGHT :
              (ldata & DL_COLMASK) == DL_COL_WARNING ? COL_WARNING :
              COL_FOREGROUND);

    if ((ldata & DL_COUNTMASK) == DL_COUNT_CROSS) {
        draw_cross(dr, ds, ox + ds.ts8(1) * fx + ds.ts8(3) * ax,
                   oy + ds.ts8(1) * fy + ds.ts8(3) * ay, fg);
        draw_cross(dr, ds, ox + ds.ts8(5) * fx + ds.ts8(3) * ax,
                   oy + ds.ts8(5) * fy + ds.ts8(3) * ay, fg);
    } else if ((ldata & DL_COUNTMASK) != 0) {
        int lh = static_cast<int>(ldata & DL_COUNTMASK);
        if (lh == static_cast<int>(DL_COUNT_HINT)) lh = 1;

        int lw = ds.line_width(), gw = lw, bw = 0;
        while ((bw = lw * lh + gw * (lh + 1)) > ds.tilesize)
            --gw;

        int loff = ds.offset(bw);
        if (which & 1) {
            if ((ldata & DL_LOCK) && fg != COL_HINT) {
                dr.rect(ox + loff * ax, oy + loff * ay,
                        len * fx + bw * ax, len * fy + bw * ay, COL_MARK);
            }
        }
        if (which & 2) {
            for (int i = 0; i < lh; ++i, loff += lw + gw) {
                dr.rect(ox + (loff + gw) * ax, oy + (loff + gw) * ay,
                        len * fx + lw * ax, len * fy + lw * ay, fg);
            }
        }
    }
}

void draw_hline(Drawing dr, const DrawState &ds, int ox, int oy, int w,
                unsigned long vdata, int which) {
    draw_general_line(dr, ds, ox, oy, 1, 0, 0, 1, w, vdata, which);
}

void draw_vline(Drawing dr, const DrawState &ds, int ox, int oy, int h,
                unsigned long vdata, int which) {
    draw_general_line(dr, ds, ox, oy, 0, 1, 1, 0, h, vdata, which);
}

void draw_island(Drawing dr, const DrawState &ds, int ox, int oy, int clue,
                 unsigned long idata) {
    if ((idata & DI_BGMASK) == DI_BG_NO_ISLAND)
        return;

    int half = ds.tilesize / 2;
    int orad = ds.island_radius();
    int irad = orad - ds.line_width();
    int fg = ((idata & DI_COLMASK) == DI_COL_SELECTED ? COL_SELECTED :
              (idata & DI_COLMASK) == DI_COL_WARNING ? COL_WARNING :
              (idata & DI_COLMASK) == DI_COL_FLASH ? COL_HIGHLIGHT :
              COL_FOREGROUND);
    int bg = ((idata & DI_BGMASK) == DI_BG_CURSOR ? COL_CURSOR :
              (idata & DI_BGMASK) == DI_BG_MARK ? COL_MARK :
              COL_BACKGROUND);

    dr.circle(ox + half, oy + half, orad, fg, fg);
    dr.circle(ox + half, oy + half, irad, bg, bg);

    if (clue > 0) {
        int textcolour = (fg == COL_SELECTED ? COL_FOREGROUND : fg);
        dr.text(ox + half, oy + half, FONT_VARIABLE, ds.island_numsize(clue),
                ALIGN_VCENTRE | ALIGN_HCENTRE, textcolour, std::to_string(clue));
    }
}

void draw_island_tile(Drawing dr, const DrawState &ds, int x, int y,
                      int clue, unsigned long data) {
    int ox = ds.coord(x), oy = ds.coord(y), ts = ds.tilesize;
    {
        auto clip_guard = dr.scoped_clip(ox, oy, ts, ts);
        dr.rect(ox, oy, ts, ts, COL_BACKGROUND);

        for (int which = 1; which <= 2; which <<= 1) {
            draw_hline(dr, ds, ox, oy, ts / 2,
                       (data >> D_I_LINE_SHIFT_L) & DL_MASK, which);
            draw_hline(dr, ds, ox + ts - ts / 2, oy, ts / 2,
                       (data >> D_I_LINE_SHIFT_R) & DL_MASK, which);
            draw_vline(dr, ds, ox, oy, ts / 2,
                       (data >> D_I_LINE_SHIFT_U) & DL_MASK, which);
            draw_vline(dr, ds, ox, oy + ts - ts / 2, ts / 2,
                       (data >> D_I_LINE_SHIFT_D) & DL_MASK, which);
        }
        draw_island(dr, ds, ox, oy, clue, (data >> D_I_ISLAND_SHIFT) & DI_MASK);
    }
    dr.update(ox, oy, ts, ts);
}

void draw_line_tile(Drawing dr, const DrawState &ds, int x, int y, unsigned long data) {
    int ox = ds.coord(x), oy = ds.coord(y), ts = ds.tilesize;
    {
        auto clip_guard = dr.scoped_clip(ox, oy, ts, ts);
        dr.rect(ox, oy, ts, ts, COL_BACKGROUND);

        unsigned long hdata = (data >> D_L_LINE_SHIFT_H) & DL_MASK;
        unsigned long vdata = (data >> D_L_LINE_SHIFT_V) & DL_MASK;
        if ((hdata & DL_COUNTMASK) > (vdata & DL_COUNTMASK)) {
            draw_hline(dr, ds, ox, oy, ts, hdata, 3);
            draw_vline(dr, ds, ox, oy, ts, vdata, 3);
        } else {
            draw_vline(dr, ds, ox, oy, ts, vdata, 3);
            draw_hline(dr, ds, ox, oy, ts, hdata, 3);
        }

        draw_island(dr, ds, ox - ts, oy, -1, (data >> D_L_ISLAND_SHIFT_L) & DI_MASK);
        draw_island(dr, ds, ox + ts, oy, -1, (data >> D_L_ISLAND_SHIFT_R) & DI_MASK);
        draw_island(dr, ds, ox, oy - ts, -1, (data >> D_L_ISLAND_SHIFT_U) & DI_MASK);
        draw_island(dr, ds, ox, oy + ts, -1, (data >> D_L_ISLAND_SHIFT_D) & DI_MASK);
    }
    dr.update(ox, oy, ts, ts);
}

void draw_edge_tile(Drawing dr, const DrawState &ds, int x, int y,
                    int dx, int dy, unsigned long data) {
    int ox = ds.coord(x), oy = ds.coord(y), ts = ds.tilesize;
    int cx = ox, cy = oy, cw = ts, ch = ts;

    if (dy) {
        if (dy > 0) cy += ts / 2;
        ch -= ts / 2;
    } else {
        if (dx > 0) cx += ts / 2;
        cw -= ts / 2;
    }
    {
        auto clip_guard = dr.scoped_clip(cx, cy, cw, ch);
        dr.rect(cx, cy, cw, ch, COL_BACKGROUND);
        draw_island(dr, ds, ox + ts * dx, oy + ts * dy, -1,
                    (data >> D_I_ISLAND_SHIFT) & DI_MASK);
    }
    dr.update(cx, cy, cw, ch);
}

} // namespace

class BridgesGame final : public Game {
public:
    const char *name() const override { return "Bridges"; }
    const char *winhelp_topic() const override { return "games.bridges"; }
    const char *htmlhelp_topic() const override { return "bridges"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_prefs() const override { return true; }
    bool can_print() const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(make_params(kPresets[0]));
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &p : kPresets) {
            const char *diff = (p.difficulty == 0) ? "easy" :
                               (p.difficulty == 1) ? "medium" : "hard";
            out.push_back({
                std::to_string(p.w) + "x" + std::to_string(p.h) + " " + diff,
                std::make_unique<Params>(make_params(p))
            });
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &p = static_cast<Params &>(gp);
        std::string s(sv);
        const char *q = s.c_str();
        auto eat_num = [&](int &out) {
            out = std::atoi(q);
            while (*q && std::isdigit(static_cast<unsigned char>(*q))) ++q;
        };

        eat_num(p.w);
        p.h = p.w;
        if (*q == 'x') { ++q; eat_num(p.h); }
        if (*q == 'i') { ++q; eat_num(p.islands); }
        if (*q == 'e') { ++q; eat_num(p.expansion); }
        if (*q == 'm') { ++q; eat_num(p.maxb); }
        p.allowloops = true;
        if (*q == 'L') { ++q; p.allowloops = false; }
        if (*q == 'd') { ++q; eat_num(p.difficulty); }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (full) {
            return std::to_string(p.w) + "x" + std::to_string(p.h) +
                   "i" + std::to_string(p.islands) +
                   "e" + std::to_string(p.expansion) +
                   "m" + std::to_string(p.maxb) +
                   (p.allowloops ? "" : "L") +
                   "d" + std::to_string(p.difficulty);
        }
        return std::to_string(p.w) + "x" + std::to_string(p.h) +
               "m" + std::to_string(p.maxb) +
               (p.allowloops ? "" : "L");
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::choices("Difficulty", ":Easy:Medium:Hard", p.difficulty),
            ConfigField::boolean("Allow loops", p.allowloops),
            ConfigField::choices("Max. bridges per direction", ":1:2:3:4", p.maxb - 1),
            ConfigField::choices("%age of island squares", ":5%:10%:15%:20%:25%:30%",
                                 (p.islands / 5) - 1),
            ConfigField::choices("Expansion factor (%age)",
                                 ":0%:10%:20%:30%:40%:50%:60%:70%:80%:90%:100%",
                                 p.expansion / 10),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[4].selected + 1,
            (cfg[5].selected + 1) * 5,
            cfg[6].selected * 10,
            cfg[3].bval,
            cfg[2].selected);
    }

    const char *validate_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 3 || p.h < 3)
            return "Width and height must be at least 3";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";
        if (p.maxb < 1 || p.maxb > kMaxBridges)
            return "Too many bridges.";
        if (full) {
            if (p.islands <= 0 || p.islands > 30)
                return "%age of island squares must be between 1% and 30%";
            if (p.expansion < 0 || p.expansion > 100)
                return "Expansion factor must be between 0 and 100";
        }
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int wh = p.w * p.h;
        int ni_req = std::max((p.islands * wh) / 100, kMinSensibleIslands);

        while (true) {
            auto tobuild = make_empty_state(p);

            int x = static_cast<int>(rs.upto(static_cast<unsigned long>(p.w)));
            int y = static_cast<int>(rs.upto(static_cast<unsigned long>(p.h)));
            tobuild->island_add(x, y, 0);
            int ni_curr = 1;
            int ni_bad = 0;

            while (ni_curr < ni_req) {
                int i = static_cast<int>(rs.upto(static_cast<unsigned long>(tobuild->islands.size())));
                const Island &is = tobuild->islands[i];

                int j = static_cast<int>(rs.upto(static_cast<unsigned long>(is.adj.npoints)));
                int dx = is.adj.points[j].x - is.x;
                int dy = is.adj.points[j].y - is.y;

                int joinx = -1, joiny = -1;
                int minx = is.x + 2 * dx, miny = is.y + 2 * dy;
                x = is.x + dx;
                y = is.y + dy;

                bool bad = false;
                int maxx = 0, maxy = 0;
                if (tobuild->grid(x, y) & (G_LINEV | G_LINEH)) {
                    bad = true;
                } else {
                    while (true) {
                        if (x < 0 || x >= p.w || y < 0 || y >= p.h) {
                            maxx = x - dx; maxy = y - dy;
                            break;
                        }
                        if (tobuild->grid(x, y) & G_ISLAND) {
                            joinx = x; joiny = y;
                            maxx = x - 2 * dx; maxy = y - 2 * dy;
                            break;
                        }
                        if (tobuild->grid(x, y) & (G_LINEV | G_LINEH)) {
                            maxx = x - dx; maxy = y - dy;
                            break;
                        }
                        x += dx; y += dy;
                    }
                }

                int idx2 = -1;
                if (!bad) {
                    if (p.allowloops && joinx != -1 && joiny != -1 &&
                        rs.upto(100) < static_cast<unsigned long>(p.expansion)) {
                        idx2 = tobuild->gridi(joinx, joiny);
                    } else {
                        int diffx = (maxx - minx) * dx;
                        int diffy = (maxy - miny) * dy;
                        if (diffx < 0 || diffy < 0) {
                            bad = true;
                        } else {
                            int newx = 0, newy = 0;
                            if (rs.upto(100) < static_cast<unsigned long>(p.expansion)) {
                                newx = maxx; newy = maxy;
                            } else {
                                newx = minx + static_cast<int>(rs.upto(static_cast<unsigned long>(diffx + 1))) * dx;
                                newy = miny + static_cast<int>(rs.upto(static_cast<unsigned long>(diffy + 1))) * dy;
                            }
                            if ((tobuild->in_grid(newx + dy, newy + dx) &&
                                 (tobuild->grid(newx + dy, newy + dx) & G_ISLAND)) ||
                                (tobuild->in_grid(newx - dy, newy - dx) &&
                                 (tobuild->grid(newx - dy, newy - dx) & G_ISLAND))) {
                                bad = true;
                            } else {
                                idx2 = tobuild->island_add(newx, newy, 0);
                                ++ni_curr;
                                ni_bad = 0;
                            }
                        }
                    }
                }

                if (!bad) {
                    int nbridges = static_cast<int>(rs.upto(static_cast<unsigned long>(tobuild->maxb))) + 1;
                    tobuild->island_join(tobuild->islands[i], tobuild->islands[idx2], nbridges, false);
                } else {
                    ++ni_bad;
                    if (ni_bad > kMaxNewIslandTries)
                        break;
                }
            }

            if (ni_curr == 1) continue;

            unsigned int echeck = 0;
            for (int ex = 0; ex < p.w; ++ex) {
                if (tobuild->gridi(ex, 0) >= 0)       echeck |= 1;
                if (tobuild->gridi(ex, p.h - 1) >= 0) echeck |= 2;
            }
            for (int ey = 0; ey < p.h; ++ey) {
                if (tobuild->gridi(0, ey) >= 0)       echeck |= 4;
                if (tobuild->gridi(p.w - 1, ey) >= 0) echeck |= 8;
            }
            if (echeck != 15) continue;

            tobuild->map_count();
            tobuild->map_find_orthogonal();

            if (p.difficulty > 0 && ni_curr > kMinSensibleIslands &&
                tobuild->solve_from_scratch(p.difficulty - 1) > 0) {
                continue;
            }
            if (tobuild->solve_from_scratch(p.difficulty) == 0) {
                continue;
            }

            std::string ret = tobuild->encode_game();
            State clean = *tobuild;
            clean.map_clear();
            clean.map_update_possibles();
            aux = clean.game_state_diff(*tobuild);
            return ret;
        }
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int wh = p.w * p.h;
        int nislands = 0;
        std::vector<bool> last_row(static_cast<std::size_t>(p.w), false);
        std::size_t pos = 0;
        int i = 0;

        for (; i < wh; ++i) {
            if (pos >= desc.size())
                return "Game description shorter than expected";
            char c = desc[pos++];
            if ((c >= '1' && c <= '9') || (c >= 'A' && c <= 'G')) {
                ++nislands;
                if ((i % p.w > 0 && last_row[static_cast<std::size_t>(i % p.w - 1)]) ||
                    last_row[static_cast<std::size_t>(i % p.w)]) {
                    return "Game description contains joined islands";
                }
                last_row[static_cast<std::size_t>(i % p.w)] = true;
            } else if (c >= 'a' && c <= 'z') {
                for (int j = 0; j < c - 'a' + 1; ++j)
                    last_row[static_cast<std::size_t>((i + j) % p.w)] = false;
                i += c - 'a';
            } else {
                return "Game description contains unexpected character";
            }
        }
        if (pos < desc.size() || i > wh)
            return "Game description longer than expected";
        if (nislands < 2)
            return "Game description has too few islands";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto st = make_empty_state(p);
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

                if (c >= '1' && c <= '9') {
                    st->island_add(x, y, c - '0');
                } else if (c >= 'A' && c <= 'G') {
                    st->island_add(x, y, (c - 'A') + 10);
                } else if (c == 'S') {
                    // empty square
                } else {
                    assert(!"Malformed desc.");
                }
            }
        }
        assert(pos == desc.size());

        st->map_find_orthogonal();
        st->map_update_possibles();
        return st;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &curr_gs,
                                     const char *aux, const char **error) const override {
        const auto &orig = static_cast<const State &>(orig_gs);
        const auto &curr = static_cast<const State &>(curr_gs);
        std::unique_ptr<State> solved;

        if (aux) {
            auto moved = execute_move(orig, aux);
            if (!moved) {
                if (error) *error = "Generated aux string is not a valid move (!).";
                return std::nullopt;
            }
            solved.reset(static_cast<State *>(moved.release()));
        } else {
            solved = std::make_unique<State>(orig);
            if (solved->solve_from_scratch(10) == 0) {
                if (error) *error = "Game does not have a (non-recursive) solution.";
                return std::nullopt;
            }
        }
        return curr.game_state_diff(*solved);
    }

    std::string text_format(const GameState &gs) const override {
        return static_cast<const State &>(gs).format_state_text();
    }

    std::unique_ptr<GameUI> new_ui(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ui = std::make_unique<UI>();
        ui->cancel_drag();
        if (!st.islands.empty()) {
            ui->cur_x = st.islands[0].x;
            ui->cur_y = st.islands[0].y;
        }
        ui->cur_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        ui->show_hints = false;
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        auto &ui = static_cast<UI &>(gui);
        return {
            ConfigField::boolean("Show possible bridge locations", ui.show_hints, "show-hints"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        static_cast<UI &>(gui).show_hints = cfg[PREF_SHOW_HINTS].bval;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &st = static_cast<const State &>(gs);
        if (IS_CURSOR_SELECT(button)) {
            if (!ui.cur_visible)
                return "";
            if (ui.dragging || button == CURSOR_SELECT2)
                return "Finished";
            if (st.grid(ui.cur_x, ui.cur_y) & G_ISLAND)
                return "Select";
        }
        return "";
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

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        int gx = ds.from_coord(x), gy = ds.from_coord(y);
        GridType ggrid = st.in_grid(gx, gy) ? st.grid(gx, gy) : 0;
        bool shift = (button & MOD_SHFT) != 0;
        bool control = (button & MOD_CTRL) != 0;
        button = STRIP_BUTTON_MODIFIERS(button);

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            if (!st.in_grid(gx, gy)) return MoveResult::unused();
            ui.cur_visible = false;
            if (ggrid & G_ISLAND) {
                ui.dragx_src = gx;
                ui.dragy_src = gy;
                return MoveResult::ui_update();
            }
            return ui.cancel_drag();
        } else if (button == LEFT_DRAG || button == RIGHT_DRAG) {
            if (st.in_grid(ui.dragx_src, ui.dragy_src) &&
                (gx != ui.dragx_src || gy != ui.dragy_src) &&
                !(st.grid(ui.dragx_src, ui.dragy_src) & G_MARK)) {
                ui.dragging = true;
                ui.drag_is_noline = (button == RIGHT_DRAG);
                return st.update_drag_dst(ui, ds, x, y);
            }
            ui.dragx_dst = -1;
            ui.dragy_dst = -1;
            return MoveResult::ui_update();
        } else if (button == LEFT_RELEASE || button == RIGHT_RELEASE) {
            if (ui.dragging)
                return finish_drag(ui);
            if (!st.in_grid(ui.dragx_src, ui.dragy_src) ||
                gx != ui.dragx_src || gy != ui.dragy_src) {
                return ui.cancel_drag();
            }
            ui.cancel_drag();
            if (!st.in_grid(gx, gy)) return MoveResult::unused();
            if (!(st.grid(gx, gy) & G_ISLAND)) return MoveResult::no_effect();
            return MoveResult::move("M" + std::to_string(gx) + "," + std::to_string(gy));
        } else if (button == 'h' || button == 'H') {
            State solved = st;
            solved.solve_for_hint();
            return MoveResult::move(st.game_state_diff(solved));
        } else if (IS_CURSOR_MOVE(button)) {
            ui.cur_visible = true;
            if (control || shift) {
                ui.dragx_src = ui.cur_x;
                ui.dragy_src = ui.cur_y;
                ui.dragging = true;
                ui.drag_is_noline = !control;
            }
            if (ui.dragging) {
                int nx = ui.cur_x, ny = ui.cur_y;
                move_cursor(button, &nx, &ny, st.w, st.h, false, nullptr);
                if (nx == ui.cur_x && ny == ui.cur_y)
                    return MoveResult::no_effect();
                st.update_drag_dst(ui, ds,
                                   ds.coord(nx) + ds.tilesize / 2,
                                   ds.coord(ny) + ds.tilesize / 2);
                return finish_drag(ui);
            } else {
                int dx = (button == CURSOR_RIGHT) ? +1 : (button == CURSOR_LEFT) ? -1 : 0;
                int dy = (button == CURSOR_DOWN)  ? +1 : (button == CURSOR_UP)   ? -1 : 0;
                int dorthx = 1 - std::abs(dx), dorthy = 1 - std::abs(dy);
                int orthorder = (button == CURSOR_LEFT || button == CURSOR_UP) ? 1 : -1;

                assert(st.grid(ui.cur_x, ui.cur_y) & G_ISLAND);
                for (int orth = 0; ; ++orth) {
                    bool oingrid = false;
                    for (int dir = 1; ; ++dir) {
                        bool dingrid = false;
                        if (orth > dir) continue;

                        int nx = ui.cur_x + dir * dx + orth * dorthx * orthorder;
                        int ny = ui.cur_y + dir * dy + orth * dorthy * orthorder;
                        if (st.in_grid(nx, ny)) {
                            dingrid = oingrid = true;
                            if (st.grid(nx, ny) & G_ISLAND) {
                                ui.cur_x = nx; ui.cur_y = ny;
                                return MoveResult::ui_update();
                            }
                        }

                        nx = ui.cur_x + dir * dx - orth * dorthx * orthorder;
                        ny = ui.cur_y + dir * dy - orth * dorthy * orthorder;
                        if (st.in_grid(nx, ny)) {
                            dingrid = oingrid = true;
                            if (st.grid(nx, ny) & G_ISLAND) {
                                ui.cur_x = nx; ui.cur_y = ny;
                                return MoveResult::ui_update();
                            }
                        }

                        if (!dingrid) break;
                    }
                    if (!oingrid) return MoveResult::ui_update();
                }
            }
        } else if (IS_CURSOR_SELECT(button)) {
            if (!ui.cur_visible) {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
            if (ui.dragging || button == CURSOR_SELECT2) {
                ui.cancel_drag();
                if (ui.dragx_dst == -1 && ui.dragy_dst == -1) {
                    return MoveResult::move("M" + std::to_string(ui.cur_x) + "," +
                                            std::to_string(ui.cur_y));
                }
                return MoveResult::ui_update();
            }
            if (st.grid(ui.cur_x, ui.cur_y) & G_ISLAND) {
                ui.dragging = true;
                ui.dragx_src = ui.cur_x;
                ui.dragy_src = ui.cur_y;
                ui.dragx_dst = ui.dragy_dst = -1;
                ui.drag_is_noline = (button == CURSOR_SELECT2);
                return MoveResult::ui_update();
            }
        } else if ((button >= '0' && button <= '9') ||
                   (button >= 'a' && button <= 'f') ||
                   (button >= 'A' && button <= 'F')) {
            int number = -1;
            if (button >= '0' && button <= '9')
                number = (button == '0') ? 16 : (button - '0');
            else if (button >= 'a' && button <= 'f')
                number = 10 + button - 'a';
            else
                number = 10 + button - 'A';

            if (!ui.cur_visible) {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }

            int best_x = -1, best_y = -1, best_sqdist = -1;
            for (const auto &is : st.islands) {
                if (is.count != number) continue;
                if (is.x == ui.cur_x && is.y == ui.cur_y) continue;
                int dx = is.x - ui.cur_x, dy = is.y - ui.cur_y;
                int sqdist = dx * dx + dy * dy;
                if (best_sqdist == -1 || sqdist < best_sqdist) {
                    best_x = is.x;
                    best_y = is.y;
                    best_sqdist = sqdist;
                }
            }
            if (best_x != -1 && best_y != -1) {
                ui.cur_x = best_x;
                ui.cur_y = best_y;
                return MoveResult::ui_update();
            }
            return MoveResult::no_effect();
        } else if (button == 'g' || button == 'G') {
            ui.show_hints = !ui.show_hints;
            return MoveResult::ui_update();
        }

        return MoveResult::unused();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        if (move.empty()) return nullptr;

        auto ret = std::make_unique<State>(from);
        std::string mstr(move);
        const char *p = mstr.c_str();

        while (*p) {
            char c = *p++;
            int x1 = 0, y1 = 0, x2 = 0, y2 = 0, nl = 0, n = 0;

            if (c == 'S') {
                ret->solved = true;
                n = 0;
            } else if (c == 'L') {
                if (std::sscanf(p, "%d,%d,%d,%d,%d%n", &x1, &y1, &x2, &y2, &nl, &n) != 5)
                    return nullptr;
                if (!ret->in_grid(x1, y1) || !ret->in_grid(x2, y2))
                    return nullptr;
                if ((x1 != x2) + (y1 != y2) != 1)
                    return nullptr;
                const Island *is1 = ret->island_at(x1, y1);
                const Island *is2 = ret->island_at(x2, y2);
                if (!is1 || !is2 || nl < 0 || nl > from.maxb)
                    return nullptr;
                ret->island_join(*is1, *is2, nl, false);
            } else if (c == 'N') {
                if (std::sscanf(p, "%d,%d,%d,%d%n", &x1, &y1, &x2, &y2, &n) != 4)
                    return nullptr;
                if (!ret->in_grid(x1, y1) || !ret->in_grid(x2, y2))
                    return nullptr;
                if ((x1 != x2) + (y1 != y2) != 1)
                    return nullptr;
                const Island *is1 = ret->island_at(x1, y1);
                const Island *is2 = ret->island_at(x2, y2);
                if (!is1 || !is2)
                    return nullptr;
                ret->island_join(*is1, *is2, -1, false);
            } else if (c == 'M') {
                if (std::sscanf(p, "%d,%d%n", &x1, &y1, &n) != 2)
                    return nullptr;
                if (!ret->in_grid(x1, y1))
                    return nullptr;
                const Island *is1 = ret->island_at(x1, y1);
                if (!is1)
                    return nullptr;
                ret->island_togglemark(*is1);
            } else {
                return nullptr;
            }

            p += n;
            if (*p == ';')
                ++p;
            else if (*p)
                return nullptr;
        }

        ret->map_update_possibles();
        if (ret->map_check())
            ret->completed = true;
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *,
                      int &x, int &y) const override {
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
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);

        ret[COL_FOREGROUND] = {0.0f, 0.0f, 0.0f};
        ret[COL_HINT] = ret[COL_LOWLIGHT];
        ret[COL_GRID] = {
            (ret[COL_HINT].r + ret[COL_BACKGROUND].r) * 0.5f,
            (ret[COL_HINT].g + ret[COL_BACKGROUND].g) * 0.5f,
            (ret[COL_HINT].b + ret[COL_BACKGROUND].b) * 0.5f
        };
        ret[COL_MARK] = ret[COL_HIGHLIGHT];
        ret[COL_WARNING] = {1.0f, 0.25f, 0.25f};
        ret[COL_SELECTED] = {0.25f, 1.0f, 0.25f};
        ret[COL_CURSOR] = {
            std::min(ret[COL_BACKGROUND].r * 1.4f, 1.0f),
            ret[COL_BACKGROUND].g * 0.8f,
            ret[COL_BACKGROUND].b * 0.8f
        };
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = st.w;
        ds->h = st.h;
        ds->grid.resize(st.w, st.h, ~0UL);
        ds->newgrid.resize(st.w, st.h, 0UL);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        bool flash = false;
        if (flashtime > 0.0f) {
            int f = static_cast<int>(flashtime * 5 / kFlashTime);
            if (f == 1 || f == 3) flash = true;
        }

        if (!ds.started) {
            dr.update(0, 0,
                      ds.tilesize * ds.w + 2 * ds.border(),
                      ds.tilesize * ds.h + 2 * ds.border());
            ds.started = true;
        }

        const Island *is_drag_src = nullptr;
        const Island *is_drag_dst = nullptr;
        if (ui.dragx_src != -1 && ui.dragy_src != -1) {
            ds.dragging = true;
            is_drag_src = st.island_at(ui.dragx_src, ui.dragy_src);
            assert(is_drag_src);
            if (ui.dragx_dst != -1 && ui.dragy_dst != -1) {
                is_drag_dst = st.island_at(ui.dragx_dst, ui.dragy_dst);
                assert(is_drag_dst);
            }
        } else {
            ds.dragging = false;
        }

        ds.newgrid.fill(0UL);

        for (int x = 0; x < ds.w; ++x) {
            for (int y = 0; y < ds.h; ++y) {
                GridType v = st.grid(x, y);
                if (v & G_ISLAND) {
                    unsigned long idata = 0;
                    const Island *is = st.island_at(x, y);

                    if (flash)
                        idata |= DI_COL_FLASH;
                    if (is_drag_src && (is == is_drag_src ||
                                        (is_drag_dst && is == is_drag_dst)))
                        idata |= DI_COL_SELECTED;
                    else if (st.island_impossible(*is, (v & G_MARK) != 0) || (v & G_WARN))
                        idata |= DI_COL_WARNING;
                    else
                        idata |= DI_COL_NORMAL;

                    if (ui.cur_visible && ui.cur_x == is->x && ui.cur_y == is->y)
                        idata |= DI_BG_CURSOR;
                    else if (v & G_MARK)
                        idata |= DI_BG_MARK;
                    else
                        idata |= DI_BG_NORMAL;

                    ds.newgrid(x, y) |= idata << D_I_ISLAND_SHIFT;
                    if (x > 0 && !(st.grid(x - 1, y) & G_ISLAND))
                        ds.newgrid(x - 1, y) |= idata << D_L_ISLAND_SHIFT_R;
                    if (x + 1 < st.w && !(st.grid(x + 1, y) & G_ISLAND))
                        ds.newgrid(x + 1, y) |= idata << D_L_ISLAND_SHIFT_L;
                    if (y > 0 && !(st.grid(x, y - 1) & G_ISLAND))
                        ds.newgrid(x, y - 1) |= idata << D_L_ISLAND_SHIFT_D;
                    if (y + 1 < st.h && !(st.grid(x, y + 1) & G_ISLAND))
                        ds.newgrid(x, y + 1) |= idata << D_L_ISLAND_SHIFT_U;
                } else {
                    bool selh = false, selv = false;
                    if (is_drag_dst &&
                        within(x, is_drag_src->x, is_drag_dst->x) &&
                        within(y, is_drag_src->y, is_drag_dst->y)) {
                        if (is_drag_src->x != is_drag_dst->x) selh = true;
                        else selv = true;
                    }
                    int lv = 0, lh = 0;
                    st.lines_lvlh(ui, x, y, v, lv, lh);

                    unsigned long hdata = (v & G_NOLINEH ? DL_COUNT_CROSS :
                                           v & G_LINEH ? static_cast<unsigned long>(lh) :
                                           (ui.show_hints && st.between_island(x, y, 1, 0))
                                               ? DL_COUNT_HINT : 0UL);
                    unsigned long vdata = (v & G_NOLINEV ? DL_COUNT_CROSS :
                                           v & G_LINEV ? static_cast<unsigned long>(lv) :
                                           (ui.show_hints && st.between_island(x, y, 0, 1))
                                               ? DL_COUNT_HINT : 0UL);

                    hdata |= (flash ? DL_COL_FLASH :
                              v & G_WARN ? DL_COL_WARNING :
                              selh ? DL_COL_SELECTED : DL_COL_NORMAL);
                    vdata |= (flash ? DL_COL_FLASH :
                              v & G_WARN ? DL_COL_WARNING :
                              selv ? DL_COL_SELECTED : DL_COL_NORMAL);

                    if (v & G_MARKH) hdata |= DL_LOCK;
                    if (v & G_MARKV) vdata |= DL_LOCK;

                    ds.newgrid(x, y) |= hdata << D_L_LINE_SHIFT_H;
                    ds.newgrid(x, y) |= vdata << D_L_LINE_SHIFT_V;
                    if (x > 0 && (st.grid(x - 1, y) & G_ISLAND))
                        ds.newgrid(x - 1, y) |= hdata << D_I_LINE_SHIFT_R;
                    if (x + 1 < st.w && (st.grid(x + 1, y) & G_ISLAND))
                        ds.newgrid(x + 1, y) |= hdata << D_I_LINE_SHIFT_L;
                    if (y > 0 && (st.grid(x, y - 1) & G_ISLAND))
                        ds.newgrid(x, y - 1) |= vdata << D_I_LINE_SHIFT_D;
                    if (y + 1 < st.h && (st.grid(x, y + 1) & G_ISLAND))
                        ds.newgrid(x, y + 1) |= vdata << D_I_LINE_SHIFT_U;
                }
            }
        }

        for (int x = 0; x < ds.w; ++x) {
            for (int y = 0; y < ds.h; ++y) {
                unsigned long newval = ds.newgrid(x, y);
                if (ds.grid(x, y) != newval) {
                    if (st.grid(x, y) & G_ISLAND) {
                        const Island *is = st.island_at(x, y);
                        draw_island_tile(dr, ds, x, y, is->count, newval);
                        if (x == 0)        draw_edge_tile(dr, ds, x - 1, y, +1, 0, newval);
                        if (y == 0)        draw_edge_tile(dr, ds, x, y - 1, 0, +1, newval);
                        if (x == st.w - 1) draw_edge_tile(dr, ds, x + 1, y, -1, 0, newval);
                        if (y == st.h - 1) draw_edge_tile(dr, ds, x, y + 1, 0, -1, newval);
                    } else {
                        draw_line_tile(dr, ds, x, y, newval);
                    }
                    ds.grid(x, y) = newval;
                }
            }
        }
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed && !oldst.solved && !newst.solved)
            return kFlashTime;
        return 0.0f;
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *ui, float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 1000, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int ts) const override {
        const auto &st = static_cast<const State &>(gs);
        int ink = dr.print_mono_colour( 0);
        int paper = dr.print_mono_colour( 1);
        DrawState ds;
        ds.tilesize = ts;

        int loff = (st.params.maxb > 1)
            ? static_cast<int>(ts / (8.0 * std::sqrt(static_cast<double>(st.params.maxb - 1))))
            : 0;
        dr.print_line_width( ts / 12);

        for (int x = 0; x < st.w; ++x) {
            for (int y = 0; y < st.h; ++y) {
                int cx = ds.coord(x), cy = ds.coord(y);
                GridType g = st.grid(x, y);
                int nl = st.lines(x, y);
                if (g & G_ISLAND) continue;

                if (g & G_LINEV) {
                    for (int i = 0; i < nl; ++i)
                        dr.line(cx + ts / 2 + (2 * i - nl + 1) * loff, cy,
                                cx + ts / 2 + (2 * i - nl + 1) * loff, cy + ts, ink);
                }
                if (g & G_LINEH) {
                    for (int i = 0; i < nl; ++i)
                        dr.line(cx, cy + ts / 2 + (2 * i - nl + 1) * loff,
                                cx + ts, cy + ts / 2 + (2 * i - nl + 1) * loff, ink);
                }
            }
        }

        for (const auto &is : st.islands) {
            int cx = ds.coord(is.x) + ts / 2;
            int cy = ds.coord(is.y) + ts / 2;
            dr.circle(cx, cy, ds.island_radius(), paper, ink);
            dr.text(cx, cy, FONT_VARIABLE, ds.island_numsize(is.count),
                    ALIGN_VCENTRE | ALIGN_HCENTRE, ink, std::to_string(is.count));
        }
    }
};

} // namespace puzzles::bridges_game

PUZZLES_REGISTER_GAME(bridges, puzzles::bridges_game::BridgesGame)
