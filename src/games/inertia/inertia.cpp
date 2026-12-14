/*
 * inertia.cpp: Game involving navigating round a grid picking up gems.
 *
 * Game rules and basic generator design by Ben Olmstead.
 * This re-implementation was written by Simon Tatham.
 */

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace puzzles::inertia_game {

constexpr char kBlank   = 'b';
constexpr char kGem     = 'g';
constexpr char kMine    = 'm';
constexpr char kStop    = 's';
constexpr char kWall    = 'w';
constexpr char kStart   = 'S';
constexpr char kPossGem = 'G';
constexpr uint16_t kUndrawn = '?';

constexpr int kDirections = 8;
constexpr int kDP1 = kDirections + 1;

constexpr int kPreferredTileSize = 32;
constexpr float kBaseAnimLength = 0.1f;
constexpr float kFlashLength = 0.3f;

constexpr uint16_t kFlashDead = 0x100;
constexpr uint16_t kFlashWin  = 0x200;
constexpr uint16_t kFlashMask = 0x300;

constexpr int dir_dx(int dir) noexcept {
    return (dir & 3) ? (((dir & 7) > 4) ? -1 : +1) : 0;
}

constexpr int dir_dy(int dir) noexcept {
    return dir_dx(dir + 6);
}

enum Colour {
    COL_BACKGROUND,
    COL_OUTLINE,
    COL_HIGHLIGHT,
    COL_LOWLIGHT,
    COL_PLAYER,
    COL_DEAD_PLAYER,
    COL_MINE,
    COL_GEM,
    COL_WALL,
    COL_HINT,
    NCOLOURS
};

struct Params : Cloneable<Params, GameParams> {
    int w = 10;
#ifdef PORTRAIT_SCREEN
    int h = 10;
#else
    int h = 8;
#endif

    Params() = default;
    Params(int w_, int h_) : w(w_), h(h_) {}
};

struct State : Cloneable<State, GameState> {
    Params p;
    int px = -1;
    int py = -1;
    int gems = 0;
    Grid2D<char> grid;
    int distance_moved = 0;
    bool dead = false;
    bool cheated = false;
    int solnpos = 0;
    std::shared_ptr<const std::vector<uint8_t>> soln;

    State() = default;
    State(const State &other)
        : p(other.p),
          px(other.px),
          py(other.py),
          gems(other.gems),
          grid(other.grid),
          distance_moved(other.distance_moved),
          dead(false),
          cheated(other.cheated),
          solnpos(other.solnpos),
          soln(other.soln) {}
    State &operator=(const State &) = default;

    char at(int x, int y) const noexcept {
        return grid.in_bounds(x, y) ? grid(x, y) : kWall;
    }
};

struct UI : GameUI {
    float anim_length = 0.0f;
    uint16_t flashtype = 0;
    int deaths = 0;
    bool just_made_move = false;
    bool just_died = false;
};

struct DrawState : GameDrawState {
    Params p;
    int tilesize = 0;
    bool started = false;
    Grid2D<uint16_t> grid;
    ::drawing *dr_raw = nullptr;
    blitter *player_background = nullptr;
    bool player_bg_saved = false;
    int pbgx = -1;
    int pbgy = -1;

    ~DrawState() override {
        if (player_background)
            blitter_free(dr_raw, player_background);
    }

    static int border_for(int ts) noexcept {
#ifdef SMALL_SCREEN
        return ts / 4;
#else
        return ts;
#endif
    }
    int border() const noexcept { return border_for(tilesize); }
    int highlight_w() const noexcept { return tilesize / 10; }
    int coord(int c) const noexcept { return c * tilesize + border(); }
    int from_coord(int c) const noexcept { return (c - border() + tilesize) / tilesize - 1; }
};

namespace {

constexpr std::array<std::pair<int, int>, 3> kPresets = {{
#ifdef PORTRAIT_SCREEN
    {10, 10},
    {12, 12},
    {16, 16},
#else
    {10, 8},
    {15, 12},
    {20, 16},
#endif
}};

struct SolverScratch {
    std::vector<uint8_t> reachable_from;
    std::vector<uint8_t> reachable_to;
    std::vector<int> positions;

    SolverScratch(int w, int h)
        : reachable_from(static_cast<std::size_t>(w) * h * kDirections, 0),
          reachable_to(static_cast<std::size_t>(w) * h * kDirections, 0),
          positions(static_cast<std::size_t>(w) * h * kDirections, 0) {}
};

char grid_at(int w, int h, const std::string &grid, int x, int y) noexcept {
    if (x < 0 || x >= w || y < 0 || y >= h) return kWall;
    return grid[static_cast<std::size_t>(y * w + x)];
}

bool can_go(int w, int h, const std::string &grid,
            int x1, int y1, int dir1, int x2, int y2, int dir2) noexcept {
    char c1 = grid_at(w, h, grid, x1, y1);
    if (c1 == kWall || c1 == kMine)
        return false;

    if (x2 == x1 && y2 == y1 &&
        (c1 == kStop || c1 == kStart ||
         grid_at(w, h, grid, x1 + dir_dx(dir1), y1 + dir_dy(dir1)) == kWall))
        return true;

    if (x2 == x1 + dir_dx(dir1) && y2 == y1 + dir_dy(dir1) && dir1 == dir2) {
        char c2 = grid_at(w, h, grid, x2, y2);
        if (c2 == kBlank || c2 == kGem || c2 == kStop || c2 == kStart)
            return true;
    }

    return false;
}

int find_gem_candidates(int w, int h, std::string &grid, SolverScratch &sc) {
    std::fill(sc.reachable_from.begin(), sc.reachable_from.end(), 0);
    std::fill(sc.reachable_to.begin(), sc.reachable_to.end(), 0);

    int sx = -1, sy = 0;
    for (sy = 0; sy < h; ++sy) {
        for (sx = 0; sx < w; ++sx)
            if (grid_at(w, h, grid, sx, sy) == kStart)
                break;
        if (sx < w)
            break;
    }
    assert(sy < h);

    for (int pass = 0; pass < 2; ++pass) {
        auto &reachable = (pass == 0) ? sc.reachable_from : sc.reachable_to;
        int sign = (pass == 0) ? +1 : -1;
        int head = 0, tail = 0;

        for (int dir = 0; dir < kDirections; ++dir) {
            int index = (sy * w + sx) * kDirections + dir;
            sc.positions[tail++] = index;
            reachable[index] = 1;
        }

        while (head < tail) {
            int index = sc.positions[head++];
            int dir = index % kDirections;
            int x = (index / kDirections) % w;
            int y = index / (w * kDirections);

            for (int n = -1; n < kDirections; ++n) {
                int x2 = (n < 0) ? x + sign * dir_dx(dir) : x;
                int y2 = (n < 0) ? y + sign * dir_dy(dir) : y;
                int d2 = (n < 0) ? dir : n;

                if (x2 >= 0 && x2 < w && y2 >= 0 && y2 < h) {
                    int i2 = (y2 * w + x2) * kDirections + d2;
                    if (!reachable[i2]) {
                        bool ok = (pass == 0)
                            ? can_go(w, h, grid, x, y, dir, x2, y2, d2)
                            : can_go(w, h, grid, x2, y2, d2, x, y, dir);
                        if (ok) {
                            sc.positions[tail++] = i2;
                            reachable[i2] = 1;
                        }
                    }
                }
            }
        }
    }

    int possgems = 0;
    for (int gy = 0; gy < h; ++gy) {
        for (int gx = 0; gx < w; ++gx) {
            if (grid_at(w, h, grid, gx, gy) == kBlank) {
                for (int gd = 0; gd < kDirections; ++gd) {
                    int index = (gy * w + gx) * kDirections + gd;
                    if (sc.reachable_from[index] && sc.reachable_to[index]) {
                        grid[static_cast<std::size_t>(gy * w + gx)] = kPossGem;
                        ++possgems;
                        break;
                    }
                }
            }
        }
    }

    return possgems;
}

std::string gengrid(int w, int h, Random rs) {
    int wh = w * h;
    std::string grid(static_cast<std::size_t>(wh), kBlank);
    SolverScratch sc(w, h);
    int maxdist_threshold = 2;
    int tries = 0;

    while (true) {
        int i = 0;
        for (int j = 0; j < wh / 5; ++j) grid[i++] = kWall;
        for (int j = 0; j < wh / 5; ++j) grid[i++] = kStop;
        for (int j = 0; j < wh / 5; ++j) grid[i++] = kMine;
        assert(i < wh);
        grid[i++] = kStart;
        while (i < wh) grid[i++] = kBlank;
        rs.shuffle(std::span<char>(grid.data(), grid.size()));

        int possgems = find_gem_candidates(w, h, grid, sc);
        if (possgems < wh / 5)
            continue;

        int *dist = sc.positions.data();
        int *list = sc.positions.data() + wh;
        for (int k = 0; k < wh; ++k)
            dist[k] = -1;
        int head = 0, tail = 0;
        for (int k = 0; k < wh; ++k) {
            if (grid[k] == kPossGem) {
                dist[k] = 0;
                list[tail++] = k;
            }
        }
        int maxdist = 0;
        while (head < tail) {
            int pos = list[head++];
            if (maxdist < dist[pos])
                maxdist = dist[pos];

            int x = pos % w, y = pos / w;
            for (int d = 0; d < kDirections; ++d) {
                int x2 = x + dir_dx(d), y2 = y + dir_dy(d);
                if (x2 >= 0 && x2 < w && y2 >= 0 && y2 < h) {
                    int p2 = y2 * w + x2;
                    if (dist[p2] < 0) {
                        dist[p2] = dist[pos] + 1;
                        list[tail++] = p2;
                    }
                }
            }
        }
        assert(head == wh && tail == wh);

        if (maxdist > maxdist_threshold) {
            if (++tries == 50) {
                ++maxdist_threshold;
                tries = 0;
            }
            continue;
        }

        int j = 0;
        for (int k = 0; k < wh; ++k)
            if (grid[k] == kPossGem)
                list[j++] = k;
        rs.shuffle(std::span<int>(list, static_cast<std::size_t>(j)));
        for (int k = 0; k < j; ++k)
            grid[list[k]] = (k < wh / 5 ? kGem : kBlank);
        break;
    }

    return grid;
}

int move_goes_to(const State &st, int x, int y, int d) noexcept {
    int dr = -1;
    while (true) {
        if (st.at(x + dir_dx(d), y + dir_dy(d)) == kWall) {
            dr = kDirections;
            break;
        }
        x += dir_dx(d);
        y += dir_dy(d);
        char c = st.at(x, y);
        if (c == kStop) {
            dr = kDirections;
            break;
        }
        if (c == kGem) {
            dr = d;
            break;
        }
        if (c == kMine)
            return -1;
    }
    assert(dr >= 0);
    return (y * st.p.w + x) * kDP1 + dr;
}

std::optional<std::string> solve_state(const State &currstate, const char **error) {
    int w = currstate.p.w, h = currstate.p.h, wh = w * h;

    bool has_gem = false;
    for (int i = 0; i < wh; ++i) {
        if (currstate.grid[i] == kGem) {
            has_gem = true;
            break;
        }
    }
    if (!has_gem) {
        if (error) *error = "Game is already solved";
        return std::nullopt;
    }

    std::vector<int> nodeindex(static_cast<std::size_t>(kDP1 * wh), -1);
    std::vector<int> nodes(static_cast<std::size_t>(kDP1 * wh), 0);
    int head = 0, tail = 0;

    nodes[tail] = (currstate.py * w + currstate.px) * kDP1 + kDirections;
    nodeindex[nodes[0]] = tail++;

    while (head < tail) {
        int nc = nodes[head++];
        int d = nc % kDP1;
        int x = (nc / kDP1) % w;
        int y = (nc / kDP1) / w;

        for (int dd = 0; dd < kDirections; ++dd) {
            if (d < kDirections && d != dd)
                continue;
            int nnc = move_goes_to(currstate, x, y, dd);
            if (nnc >= 0 && nnc != nc && nodeindex[nnc] < 0) {
                nodes[tail] = nnc;
                nodeindex[nnc] = tail++;
            }
        }
    }
    int n = head;

    std::vector<int> edges;
    edges.reserve(static_cast<std::size_t>(kDirections * n));
    std::vector<int> edgei(static_cast<std::size_t>(n + 1), 0);

    for (int i = 0; i < n; ++i) {
        int nc = nodes[i];
        edgei[i] = static_cast<int>(edges.size());
        int d = nc % kDP1;
        int x = (nc / kDP1) % w;
        int y = (nc / kDP1) / w;

        for (int dd = 0; dd < kDirections; ++dd) {
            if (d >= kDirections || d == dd) {
                int nnc = move_goes_to(currstate, x, y, dd);
                if (nnc >= 0 && nnc != nc)
                    edges.push_back(nodeindex[nnc]);
            }
        }
    }
    int nedges = static_cast<int>(edges.size());
    edgei[n] = nedges;

    std::vector<int> backedges(static_cast<std::size_t>(nedges));
    std::vector<int> backedgei(static_cast<std::size_t>(n + 1), 0);
    for (int i = 0, j = 0; i < nedges; ++i) {
        while (j + 1 < n && i >= edgei[j + 1])
            ++j;
        backedges[i] = edges[i] * n + j;
    }
    std::sort(backedges.begin(), backedges.end());
    backedgei[0] = 0;
    for (int i = 0, j = 0; i < nedges; ++i) {
        int k = backedges[i] / n;
        backedges[i] %= n;
        while (j < k)
            backedgei[++j] = i;
    }
    backedgei[n] = nedges;

    std::vector<int> circuit;
    circuit.reserve(256);
    circuit.push_back(0);

    std::vector<int> unvisited(static_cast<std::size_t>(wh), 0);
    for (int i = 0; i < wh; ++i)
        if (currstate.grid[i] == kGem)
            unvisited[i] = 1;

    std::vector<int> dist(static_cast<std::size_t>(n));
    std::vector<int> dist2(static_cast<std::size_t>(n));
    std::vector<int> list(static_cast<std::size_t>(n));
    const char *err = nullptr;

    while (true) {
        for (int pass = 0; pass < 2; ++pass) {
            const auto &ep = (pass == 0) ? edges : backedges;
            const auto &ei = (pass == 0) ? edgei : backedgei;
            auto &dp = (pass == 0) ? dist : dist2;
            head = tail = 0;
            std::fill(dp.begin(), dp.end(), -1);
            for (int ni : circuit) {
                if (dp[ni] < 0) {
                    dp[ni] = 0;
                    list[tail++] = ni;
                }
            }
            while (head < tail) {
                int ni = list[head++];
                for (int i = ei[ni]; i < ei[ni + 1]; ++i) {
                    int ti = ep[i];
                    if (ti >= 0 && dp[ti] < 0) {
                        dp[ti] = dp[ni] + 1;
                        list[tail++] = ti;
                    }
                }
            }
        }

        int bestdist = -1, target = -1;
        for (int i = 0; i < n; ++i) {
            if (unvisited[nodes[i] / kDP1] && dist[i] >= 0 && dist2[i] >= 0) {
                int thisdist = dist[i] + dist2[i];
                if (bestdist < 0 || bestdist > thisdist) {
                    bestdist = thisdist;
                    target = i;
                }
            }
        }
        if (target < 0)
            break;

        for (int pass = 0; pass < 2; ++pass) {
            const auto &ep = (pass == 0) ? edges : backedges;
            const auto &ei = (pass == 0) ? edgei : backedgei;
            auto &dp = (pass == 0) ? dist : dist2;
            std::fill(dp.begin(), dp.end(), -1);
            head = tail = 0;
            dp[target] = 0;
            list[tail++] = target;
            while (head < tail) {
                int ni = list[head++];
                for (int i = ei[ni]; i < ei[ni + 1]; ++i) {
                    int ti = ep[i];
                    if (ti >= 0 && dp[ti] < 0) {
                        dp[ti] = dp[ni] + 1;
                        list[tail++] = ti;
                    }
                }
            }
        }

        int n1 = -1, n2 = -1;
        bestdist = -1;
        int circuitlen = static_cast<int>(circuit.size());
        for (int i = 0; i < circuitlen; ++i) {
            if (dist[circuit[i]] >= 0 && dist2[circuit[i]] >= 0) {
                int thisdist = dist[circuit[i]] + dist2[circuit[i]];
                if (bestdist < 0 || thisdist < bestdist) {
                    bestdist = thisdist;
                    n1 = n2 = i;
                }
            }
            if (i + 1 < circuitlen && dist2[circuit[i]] >= 0 && dist[circuit[i + 1]] >= 0) {
                int thisdist = dist2[circuit[i]] + dist[circuit[i + 1]];
                if (bestdist < 0 || thisdist < bestdist) {
                    bestdist = thisdist;
                    n1 = i;
                    n2 = i + 1;
                }
            }
        }
        if (bestdist < 0) {
            err = "Unable to find a solution from this starting point";
            break;
        }

        int extralen = dist2[circuit[n1]] + dist[circuit[n2]];
        if (n1 != n2)
            --extralen;
        circuit.insert(circuit.begin() + n2, static_cast<std::size_t>(extralen), 0);
        n2 += extralen;

        for (int pass = 0; pass < 2; ++pass) {
            int dir = (pass == 0) ? -1 : +1;
            const auto &ep = (pass == 0) ? backedges : edges;
            const auto &ei = (pass == 0) ? backedgei : edgei;
            const auto &dp = (pass == 0) ? dist : dist2;
            int nn = (pass == 0) ? n2 : n1;
            int ni = circuit[nn];
            int dest = nn;

            while (true) {
                circuit[dest] = ni;
                if (dp[ni] == 0)
                    break;
                dest += dir;
                int ti = -1;
                int i = ei[ni];
                for (; i < ei[ni + 1]; ++i) {
                    ti = ep[i];
                    if (ti >= 0 && dp[ti] == dp[ni] - 1)
                        break;
                }
                assert(i < ei[ni + 1] && ti >= 0);
                ni = ti;
            }
        }

        for (int i = n1; i <= n2; ++i) {
            int pos = nodes[circuit[i]] / kDP1;
            assert(pos >= 0 && pos < wh);
            unvisited[pos] = 0;
        }
    }

    while (true) {
        int oldlen = static_cast<int>(circuit.size());

        for (int dir = +1; dir >= -1; dir -= 2) {
            std::fill(unvisited.begin(), unvisited.end(), 0);
            for (int ni : circuit) {
                int xy = nodes[ni] / kDP1;
                if (currstate.grid[xy] == kGem)
                    unvisited[xy]++;
            }

            bool missing = false;
            for (int i = 0; i < wh; ++i) {
                if (currstate.grid[i] == kGem && unvisited[i] == 0) {
                    err = "Unable to find a solution from this starting point";
                    missing = true;
                    break;
                }
            }
            if (missing)
                break;

            int j = (dir > 0) ? 0 : static_cast<int>(circuit.size()) - 1;
            for (int i = j; i < static_cast<int>(circuit.size()) && i >= 0; i += dir) {
                int xy = nodes[circuit[i]] / kDP1;
                if (currstate.grid[xy] == kGem && unvisited[xy] > 1) {
                    unvisited[xy]--;
                } else if (currstate.grid[xy] == kGem || i == static_cast<int>(circuit.size()) - 1) {
                    int p = std::min(i, j);
                    int q = std::max(i, j);

                    std::fill(dist.begin(), dist.end(), -1);
                    head = tail = 0;
                    dist[circuit[p]] = 0;
                    list[tail++] = circuit[p];

                    while (head < tail && dist[circuit[q]] < 0) {
                        int ni = list[head++];
                        for (int k = edgei[ni]; k < edgei[ni + 1]; ++k) {
                            int ti = edges[k];
                            if (ti >= 0 && dist[ti] < 0) {
                                dist[ti] = dist[ni] + 1;
                                list[tail++] = ti;
                            }
                        }
                    }

                    int thisdist = dist[circuit[q]];
                    assert(thisdist >= 0 && thisdist <= q - p);

                    if (p + thisdist < q)
                        circuit.erase(circuit.begin() + p + thisdist, circuit.begin() + q);
                    q = p + thisdist;
                    if (dir > 0)
                        i = q;

                    int dest = q;
                    int ni = circuit[q];
                    while (true) {
                        circuit[dest] = ni;
                        if (dist[ni] == 0)
                            break;
                        --dest;
                        int ti = -1;
                        int k = backedgei[ni];
                        for (; k < backedgei[ni + 1]; ++k) {
                            ti = backedges[k];
                            if (ti >= 0 && dist[ti] == dist[ni] - 1)
                                break;
                        }
                        assert(k < backedgei[ni + 1] && ti >= 0);
                        ni = ti;
                    }

                    for (int m = p + 1; m < q; ++m) {
                        int mxy = nodes[circuit[m]] / kDP1;
                        if (currstate.grid[mxy] == kGem)
                            unvisited[mxy]++;
                    }

                    j = i;
                }
            }
        }

        if (static_cast<int>(circuit.size()) == oldlen)
            break;
    }

    if (err) {
        if (error) *error = err;
        return std::nullopt;
    }

    std::string soln;
    soln.reserve(circuit.size() + 1);
    soln.push_back('S');
    int x = nodes[circuit[0]] / kDP1 % w;
    int y = nodes[circuit[0]] / kDP1 / w;
    for (std::size_t i = 1; i < circuit.size(); ++i) {
        if (nodes[circuit[i]] % kDP1 != kDirections)
            continue;
        int x2 = nodes[circuit[i]] / kDP1 % w;
        int y2 = nodes[circuit[i]] / kDP1 / w;
        int dx = (x2 > x ? +1 : x2 < x ? -1 : 0);
        int dy = (y2 > y ? +1 : y2 < y ? -1 : 0);
        int d = 0;
        for (; d < kDirections; ++d) {
            if (dir_dx(d) == dx && dir_dy(d) == dy) {
                soln.push_back(static_cast<char>('0' + d));
                break;
            }
        }
        assert(d < kDirections);
        x = x2;
        y = y2;
    }

    return soln;
}

void install_new_solution(State &ret, std::string_view move) {
    assert(!move.empty() && move[0] == 'S');
    move.remove_prefix(1);
    auto list = std::make_shared<std::vector<uint8_t>>(move.size());
    for (std::size_t i = 0; i < move.size(); ++i)
        (*list)[i] = static_cast<uint8_t>(move[i] - '0');
    ret.soln = std::move(list);
    ret.cheated = true;
    ret.solnpos = 0;
}

void discard_solution(State &ret) {
    ret.soln.reset();
    ret.solnpos = 0;
}

void draw_player(Drawing dr, const DrawState &ds, int x, int y, bool dead, int hintdir) {
    int ts = ds.tilesize;
    if (dead) {
        std::array<int, kDirections * 4> coords{};
        for (int d = 0; d < kDirections; ++d) {
            float x1 = static_cast<float>(dir_dx(d));
            float y1 = static_cast<float>(dir_dy(d));
            float len = std::sqrt(x1 * x1 + y1 * y1);
            x1 /= len;
            y1 /= len;

            float x3 = static_cast<float>(dir_dx(d + 1));
            float y3 = static_cast<float>(dir_dy(d + 1));
            len = std::sqrt(x3 * x3 + y3 * y3);
            x3 /= len;
            y3 /= len;

            float x2 = (x1 + x3) / 4.0f;
            float y2 = (y1 + y3) / 4.0f;

            coords[d * 4 + 0] = x + ts / 2 + static_cast<int>((ts * 3 / 7) * x1);
            coords[d * 4 + 1] = y + ts / 2 + static_cast<int>((ts * 3 / 7) * y1);
            coords[d * 4 + 2] = x + ts / 2 + static_cast<int>((ts * 3 / 7) * x2);
            coords[d * 4 + 3] = y + ts / 2 + static_cast<int>((ts * 3 / 7) * y2);
        }
        dr.polygon(coords, COL_DEAD_PLAYER, COL_OUTLINE);
    } else {
        dr.circle(x + ts / 2, y + ts / 2, ts / 3, COL_PLAYER, COL_OUTLINE);
    }

    if (!dead && hintdir >= 0) {
        float scale = (dir_dx(hintdir) && dir_dy(hintdir)) ? 0.8f : 1.0f;
        int ax = static_cast<int>((ts * 2 / 5) * scale * dir_dx(hintdir));
        int ay = static_cast<int>((ts * 2 / 5) * scale * dir_dy(hintdir));
        int px = -ay, py = ax;
        int ox = x + ts / 2, oy = y + ts / 2;

        std::array<int, 14> coords = {
            ox + px / 9,               oy + py / 9,
            ox + px / 9 + ax * 2 / 3,  oy + py / 9 + ay * 2 / 3,
            ox + px / 3 + ax * 2 / 3,  oy + py / 3 + ay * 2 / 3,
            ox + ax,                   oy + ay,
            ox - px / 3 + ax * 2 / 3,  oy - py / 3 + ay * 2 / 3,
            ox - px / 9 + ax * 2 / 3,  oy - py / 9 + ay * 2 / 3,
            ox - px / 9,               oy - py / 9
        };
        dr.polygon(coords, COL_HINT, COL_OUTLINE);
    }

    dr.update(x, y, ts, ts);
}

void draw_tile(Drawing dr, const DrawState &ds, int x, int y, uint16_t v) {
    int tx = ds.coord(x), ty = ds.coord(y);
    int ts = ds.tilesize;
    int hw = ds.highlight_w();
    int bg = (v & kFlashDead) ? COL_DEAD_PLAYER :
             (v & kFlashWin)  ? COL_HIGHLIGHT   : COL_BACKGROUND;

    v &= ~kFlashMask;

    {
        auto clip_guard = dr.scoped_clip(tx + 1, ty + 1, ts - 1, ts - 1);
        dr.rect(tx + 1, ty + 1, ts - 1, ts - 1, bg);

        if (v == kWall) {
            std::array<int, 6> coords = {
                tx + ts, ty + ts,
                tx + ts, ty + 1,
                tx + 1, ty + ts
            };
            dr.polygon(coords, COL_LOWLIGHT, COL_LOWLIGHT);
            coords[0] = tx + 1;
            coords[1] = ty + 1;
            dr.polygon(coords, COL_HIGHLIGHT, COL_HIGHLIGHT);
            dr.rect(tx + 1 + hw, ty + 1 + hw, ts - 2 * hw, ts - 2 * hw, COL_WALL);
        } else if (v == kMine) {
            int cx = tx + ts / 2;
            int cy = ty + ts / 2;
            int r = ts / 2 - 3;
            dr.circle(cx, cy, 5 * r / 6, COL_MINE, COL_MINE);
            dr.rect(cx - r / 6, cy - r, 2 * (r / 6) + 1, 2 * r + 1, COL_MINE);
            dr.rect(cx - r, cy - r / 6, 2 * r + 1, 2 * (r / 6) + 1, COL_MINE);
            dr.rect(cx - r / 3, cy - r / 3, r / 3, r / 4, COL_HIGHLIGHT);
        } else if (v == kStop) {
            dr.circle(tx + ts / 2, ty + ts / 2, ts * 3 / 7, -1, COL_OUTLINE);
            dr.rect(tx + ts * 3 / 7, ty + 1, ts - 2 * (ts * 3 / 7) + 1, ts - 1, bg);
            dr.rect(tx + 1, ty + ts * 3 / 7, ts - 1, ts - 2 * (ts * 3 / 7) + 1, bg);
        } else if (v == kGem) {
            int r = ts * 5 / 14;
            int cx = tx + ts / 2, cy = ty + ts / 2;
            std::array<int, 8> coords = {
                cx,     cy - r,
                cx - r, cy,
                cx,     cy + r,
                cx + r, cy
            };
            dr.polygon(coords, COL_GEM, COL_OUTLINE);
        }
    }

    dr.update(tx, ty, ts, ts);
}

} // namespace

class InertiaGame final : public Game {
public:
    const char *name() const override { return "Inertia"; }
    const char *winhelp_topic() const override { return "games.inertia"; }
    const char *htmlhelp_topic() const override { return "inertia"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_encode_ui() const override { return true; }
    bool wants_statusbar() const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>();
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &[w, h] : kPresets) {
            out.push_back({std::to_string(w) + "x" + std::to_string(h),
                           std::make_unique<Params>(w, h)});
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
        }
    }

    std::string encode_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        return std::to_string(p.w) + "x" + std::to_string(p.h);
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()));
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 2 || p.h < 2)
            return "Width and height must both be at least two";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";
        if (p.w * p.h < 6)
            return "Grid area must be at least six squares";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        return gengrid(p.w, p.h, rs);
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::size_t wh = static_cast<std::size_t>(p.w) * p.h;
        int starts = 0, gems = 0;

        if (desc.size() < wh) return "Not enough data to fill grid";
        for (std::size_t i = 0; i < wh; ++i) {
            char c = desc[i];
            if (c != kWall && c != kStart && c != kStop &&
                c != kGem && c != kMine && c != kBlank)
                return "Unrecognised character in game description";
            if (c == kStart) ++starts;
            if (c == kGem) ++gems;
        }
        if (desc.size() > wh) return "Too much data to fill grid";
        if (starts < 1) return "No starting square specified";
        if (starts > 1) return "More than one starting square specified";
        if (gems < 1) return "No gems specified";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h, wh = w * h;
        assert(static_cast<int>(desc.size()) == wh);

        auto st = std::make_unique<State>();
        st->p = p;
        st->grid.resize(w, h, kBlank);
        for (int i = 0; i < wh; ++i) {
            char c = desc[static_cast<std::size_t>(i)];
            if (c == kStart) {
                st->grid[i] = kStop;
                st->px = i % w;
                st->py = i / w;
            } else {
                st->grid[i] = c;
                if (c == kGem) ++st->gems;
            }
        }
        assert(st->gems > 0);
        assert(st->px >= 0 && st->py >= 0);
        return st;
    }

    std::optional<std::string> solve(const GameState &, const GameState &curr_gs,
                                     const char *, const char **error) const override {
        return solve_state(static_cast<const State &>(curr_gs), error);
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.p.w, h = st.p.h;
        int cw = 4, ch = 2, gw = cw * w + 2, gh = ch * h + 1, len = gw * gh;
        std::string board(static_cast<std::size_t>(len), ' ');
        board[len - 2] = '+';
        board[len - 1] = '\n';

        for (int r = 0; r < h; ++r) {
            for (int c = 0; c < w; ++c) {
                int cell = r * ch * gw + cw * c;
                int center = cell + gw * ch / 2 + cw / 2;
                switch (st.grid(c, r)) {
                    case kBlank: break;
                    case kGem:   board[center] = 'o'; break;
                    case kMine:  board[center] = 'M'; break;
                    case kStop:  board[center - 1] = '('; board[center + 1] = ')'; break;
                    case kWall:  board.replace(static_cast<std::size_t>(center - 1), 3, 3, 'X'); break;
                }
                if (r == st.py && c == st.px) {
                    if (!st.dead) board[center] = '@';
                    else board.replace(static_cast<std::size_t>(center - 1), 3, ":-(");
                }
                board[cell] = '+';
                board.replace(static_cast<std::size_t>(cell + 1), static_cast<std::size_t>(cw - 1),
                              static_cast<std::size_t>(cw - 1), '-');
                for (int i = 1; i < ch; ++i)
                    board[cell + i * gw] = '|';
            }
            for (int c = 0; c < ch; ++c) {
                board[(r * ch + c) * gw + gw - 2] = "|+"[!c];
                board[(r * ch + c) * gw + gw - 1] = '\n';
            }
        }
        board.replace(static_cast<std::size_t>(len - gw), static_cast<std::size_t>(gw - 2),
                      static_cast<std::size_t>(gw - 2), '-');
        for (int c = 0; c < w; ++c)
            board[len - gw + cw * c] = '+';
        return board;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        return std::make_unique<UI>();
    }

    std::optional<std::string> encode_ui(const GameUI &gui) const override {
        const auto &ui = static_cast<const UI &>(gui);
        return "D" + std::to_string(ui.deaths);
    }

    void decode_ui(GameUI &gui, std::string_view encoding, const GameState &) const override {
        auto &ui = static_cast<UI &>(gui);
        std::string buf(encoding);
        int p = 0;
        std::sscanf(buf.c_str(), "D%d%n", &ui.deaths, &p);
    }

    void changed_state(GameUI &gui, const GameState &old_gs, const GameState &new_gs) const override {
        auto &ui = static_cast<UI &>(gui);
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.dead && newst.dead && ui.just_made_move && oldst.gems) {
            ++ui.deaths;
            ui.just_died = true;
        } else {
            ui.just_died = false;
        }
        ui.just_made_move = false;
    }

    const char *current_key_label(const GameUI &, const GameState &gs, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        if (IS_CURSOR_SELECT(button) && st.soln &&
            st.solnpos < static_cast<int>(st.soln->size()))
            return "Advance";
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui, const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int dir = -1;

        if (button == LEFT_BUTTON) {
            if (ds.from_coord(x) != st.px || ds.from_coord(y) != st.py) {
                int dx = ds.from_coord(x) - st.px;
                int dy = ds.from_coord(y) - st.py;
                float angle = static_cast<float>(std::atan2(dx, -dy));
                angle = (angle + static_cast<float>(PI / 8)) / static_cast<float>(PI / 4);
                assert(angle > -16.0f);
                dir = static_cast<int>(angle + 16.0f) & 7;
            }
        } else if (button == CURSOR_UP || button == (MOD_NUM_KEYPAD | '8')) {
            dir = 0;
        } else if (button == CURSOR_DOWN || button == (MOD_NUM_KEYPAD | '2')) {
            dir = 4;
        } else if (button == CURSOR_LEFT || button == (MOD_NUM_KEYPAD | '4')) {
            dir = 6;
        } else if (button == CURSOR_RIGHT || button == (MOD_NUM_KEYPAD | '6')) {
            dir = 2;
        } else if (button == (MOD_NUM_KEYPAD | '7')) {
            dir = 7;
        } else if (button == (MOD_NUM_KEYPAD | '1')) {
            dir = 5;
        } else if (button == (MOD_NUM_KEYPAD | '9')) {
            dir = 1;
        } else if (button == (MOD_NUM_KEYPAD | '3')) {
            dir = 3;
        } else if (IS_CURSOR_SELECT(button) && st.soln &&
                   st.solnpos < static_cast<int>(st.soln->size())) {
            dir = (*st.soln)[st.solnpos];
        }

        if (dir < 0)
            return MoveResult::unused();
        if (st.at(st.px + dir_dx(dir), st.py + dir_dy(dir)) == kWall)
            return MoveResult::no_effect();
        if (st.dead)
            return MoveResult::no_effect();

        ui.just_made_move = true;
        return MoveResult::move(std::to_string(dir));
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &st = static_cast<const State &>(gs);
        if (move.empty())
            return nullptr;

        if (move[0] == 'S') {
            if (move.size() < 2)
                return nullptr;
            auto ret = std::make_unique<State>(st);
            install_new_solution(*ret, move);
            return ret;
        }

        std::string mstr(move);
        int dir = std::atoi(mstr.c_str());
        if (dir < 0 || dir >= kDirections)
            return nullptr;
        if (st.dead)
            return nullptr;
        if (st.at(st.px + dir_dx(dir), st.py + dir_dy(dir)) == kWall)
            return nullptr;

        auto ret = std::make_unique<State>(st);
        ret->distance_moved = 0;
        while (true) {
            ret->px += dir_dx(dir);
            ret->py += dir_dy(dir);
            ++ret->distance_moved;

            char c = ret->at(ret->px, ret->py);
            if (c == kGem) {
                ret->grid(ret->px, ret->py) = kBlank;
                --ret->gems;
            }
            if (c == kMine) {
                ret->dead = true;
                break;
            }
            if (c == kStop || ret->at(ret->px + dir_dx(dir), ret->py + dir_dy(dir)) == kWall)
                break;
        }

        if (ret->soln) {
            if (ret->dead || ret->gems == 0) {
                discard_solution(*ret);
            } else if ((*ret->soln)[ret->solnpos] == dir &&
                       ret->solnpos + 1 < static_cast<int>(ret->soln->size())) {
                ++ret->solnpos;
            } else {
                const char *error = nullptr;
                auto sol = solve_state(*ret, &error);
                if (sol && !error)
                    install_new_solution(*ret, *sol);
                else
                    discard_solution(*ret);
            }
        }

        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int b = DrawState::border_for(tilesize);
        x = 2 * b + 1 + p.w * tilesize;
        y = 2 * b + 1 + p.h * tilesize;
    }

    void set_size(Drawing dr, GameDrawState &gds, const GameParams &, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        ds.tilesize = tilesize;
        assert(!ds.player_background);
        assert(!ds.player_bg_saved);
        ds.dr_raw = dr.raw();
        ds.player_background = blitter_new(dr.raw(), tilesize, tilesize);
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);
        ret[COL_OUTLINE]     = {0.0f, 0.0f, 0.0f};
        ret[COL_PLAYER]      = {0.0f, 1.0f, 0.0f};
        ret[COL_DEAD_PLAYER] = {1.0f, 0.0f, 0.0f};
        ret[COL_MINE]        = {0.0f, 0.0f, 0.0f};
        ret[COL_GEM]         = {0.6f, 1.0f, 1.0f};
        ret[COL_WALL]        = {
            (3.0f * ret[COL_BACKGROUND].r + ret[COL_HIGHLIGHT].r) / 4.0f,
            (3.0f * ret[COL_BACKGROUND].g + ret[COL_HIGHLIGHT].g) / 4.0f,
            (3.0f * ret[COL_BACKGROUND].b + ret[COL_HIGHLIGHT].b) / 4.0f
        };
        ret[COL_HINT]        = {1.0f, 1.0f, 0.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing dr, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->p = st.p;
        ds->dr_raw = dr.raw();
        ds->grid.resize(st.p.w, st.p.h, kUndrawn);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds, const GameState *old_gs, const GameState &gs,
                int dir, const GameUI *gui, float animtime, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(gs);
        const auto *oldst = static_cast<const State *>(old_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = st.p.w, h = st.p.h;

        uint16_t flashtype = (flashtime > 0.0f && !(static_cast<int>(flashtime * 3 / kFlashLength) % 2))
            ? ui.flashtype : 0;

        if (ds.player_bg_saved) {
            assert(ds.player_background);
            blitter_load(dr.raw(), ds.player_background, ds.pbgx, ds.pbgy);
            dr.update(ds.pbgx, ds.pbgy, ds.tilesize, ds.tilesize);
            ds.player_bg_saved = false;
        }

        if (!ds.started) {
            for (int y = 0; y <= h; ++y)
                dr.line(ds.coord(0), ds.coord(y), ds.coord(w), ds.coord(y), COL_LOWLIGHT);
            for (int x = 0; x <= w; ++x)
                dr.line(ds.coord(x), ds.coord(0), ds.coord(x), ds.coord(h), COL_LOWLIGHT);
            ds.started = true;
        }

        float ap = 0.0f;
        int player_dist = 0;
        if (oldst) {
            ap = animtime / ui.anim_length;
            player_dist = static_cast<int>(ap * (dir > 0 ? st : *oldst).distance_moved);
        }

        int gems = 0;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                uint16_t v = static_cast<uint8_t>(st.grid(x, y));

                if (oldst && oldst->grid(x, y) != st.grid(x, y)) {
                    int dist = std::max(std::abs(x - oldst->px), std::abs(y - oldst->py));
                    v = static_cast<uint8_t>((player_dist < dist) ? oldst->grid(x, y) : st.grid(x, y));
                }

                if (v == kMine && !oldst && st.dead && x == st.px && y == st.py)
                    v = kBlank;

                if (v == kGem)
                    ++gems;

                v |= flashtype;

                if (ds.grid(x, y) != v) {
                    draw_tile(dr, ds, x, y, v);
                    ds.grid(x, y) = v;
                }
            }
        }

        std::string status;
        if (st.dead && (!oldst || oldst->dead)) {
            status = "DEAD!";
        } else if (st.gems || (oldst && oldst->gems)) {
            if (st.cheated) status = "Auto-solver used. ";
            status += "Gems: " + std::to_string(gems);
        } else if (st.cheated) {
            status = "Auto-solved.";
        } else {
            status = "COMPLETED!";
        }

        int deaths = ui.deaths;
        if (oldst && ui.just_died) {
            assert(deaths > 0);
            --deaths;
        }
        if (deaths)
            status += "   Deaths: " + std::to_string(deaths);
        dr.status_bar(status);

        assert(!ds.player_bg_saved);
        assert(ds.player_background);
        int nx = ds.coord(st.px), ny = ds.coord(st.py);
        int ox = oldst ? ds.coord(oldst->px) : nx;
        int oy = oldst ? ds.coord(oldst->py) : ny;
        ds.pbgx = ox + static_cast<int>(ap * (nx - ox));
        ds.pbgy = oy + static_cast<int>(ap * (ny - oy));

        blitter_save(dr.raw(), ds.player_background, ds.pbgx, ds.pbgy);
        draw_player(dr, ds, ds.pbgx, ds.pbgy,
                    (st.dead && !oldst),
                    (!oldst && st.soln) ? static_cast<int>((*st.soln)[st.solnpos]) : -1);
        ds.player_bg_saved = true;
    }

    float anim_length(const GameState &old_gs, const GameState &new_gs,
                      int dir, GameUI *gui) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        auto &ui = *static_cast<UI *>(gui);
        int dist = (dir > 0) ? newst.distance_moved : oldst.distance_moved;
        ui.anim_length = std::sqrt(static_cast<float>(dist)) * kBaseAnimLength;
        return ui.anim_length;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *gui) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        auto &ui = *static_cast<UI *>(gui);
        if (!oldst.dead && newst.dead) {
            ui.flashtype = kFlashDead;
            return kFlashLength;
        }
        if (oldst.gems && !newst.gems) {
            ui.flashtype = kFlashWin;
            return kFlashLength;
        }
        return 0.0f;
    }

    void get_cursor_location(const GameUI &, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ds = static_cast<const DrawState &>(gds);
        *x = ds.pbgx;
        *y = ds.pbgy;
        *w = *h = ds.tilesize;
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).gems == 0 ? +1 : 0;
    }
};

} // namespace puzzles::inertia_game

PUZZLES_REGISTER_GAME(inertia, puzzles::inertia_game::InertiaGame)
