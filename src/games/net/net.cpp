/*
 * net.cpp: Net game.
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
#include <deque>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#ifdef STYLUS_BASED
#define USE_DRAGGING
#endif

namespace puzzles::net_game {

// Direction and other bitfields
constexpr int R      = 0x01;
constexpr int U      = 0x02;
constexpr int L      = 0x04;
constexpr int D      = 0x08;
constexpr int LOCKED = 0x10;
constexpr int ACTIVE = 0x20;
constexpr int err_bit(int dir) noexcept { return dir << 6; }

// Rotations: Anticlockwise, Clockwise, Flip, general rotate
constexpr int rot_a(int x) noexcept { return ((x & 0x07) << 1) | ((x & 0x08) >> 3); }
constexpr int rot_c(int x) noexcept { return ((x & 0x0E) >> 1) | ((x & 0x01) << 3); }
constexpr int rot_f(int x) noexcept { return ((x & 0x0C) >> 2) | ((x & 0x03) << 2); }
constexpr int rot_n(int x, int n) noexcept {
    switch (n & 3) {
        case 1:  return rot_a(x);
        case 2:  return rot_f(x);
        case 3:  return rot_c(x);
        default: return x;
    }
}

// X and Y displacements
constexpr int dir_x(int x) noexcept { return (x == R) ? +1 : (x == L) ? -1 : 0; }
constexpr int dir_y(int x) noexcept { return (x == D) ? +1 : (x == U) ? -1 : 0; }

// Bit count for 4-bit direction mask
constexpr int bit_count4(int x) noexcept {
    return ((x & 0x08) >> 3) + ((x & 0x04) >> 2) + ((x & 0x02) >> 1) + (x & 0x01);
}

constexpr int kPreferredTileSize = 32;
#ifdef SMALL_SCREEN
constexpr int kWindowOffset = 4;
#else
constexpr int kWindowOffset = 16;
#endif
constexpr float kRotateTime = 0.13f;
constexpr float kFlashFrame = 0.07f;

enum Colour {
    COL_BACKGROUND,
    COL_LOCKED,
    COL_BORDER,
    COL_WIRE,
    COL_ENDPOINT,
    COL_POWERED,
    COL_BARRIER,
    COL_ERR,
    NCOLOURS
};

enum PrefItem {
    PREF_UNLOCKED_LOOPS,
    N_PREF_ITEMS
};

// Flags describing the visible features of a tile
constexpr int TILE_BARRIER_SHIFT        = 0;  // 4 bits: R U L D
constexpr int TILE_BARRIER_CORNER_SHIFT = 4;  // 4 bits: RU UL LD DR
constexpr unsigned long TILE_KEYBOARD_CURSOR = 1UL << 8;
constexpr int TILE_WIRE_SHIFT           = 9;  // 8 bits: RR UU LL DD
constexpr int TILE_ENDPOINT_SHIFT       = 17; // 2 bits
constexpr int TILE_WIRE_ON_EDGE_SHIFT   = 19; // 8 bits: RR UU LL DD
constexpr unsigned long TILE_ROTATING   = 1UL << 27;
constexpr unsigned long TILE_LOCKED     = 1UL << 28;

struct Params : Cloneable<Params, GameParams> {
    int width = 5;
    int height = 5;
    bool wrapping = false;
    bool unique = true;
    float barrier_probability = 0.0f;

    Params() = default;
    Params(int w, int h, bool wrap, bool uniq, float bp)
        : width(w), height(h), wrapping(wrap), unique(uniq), barrier_probability(bp) {}
};

struct ImmutableState {
    Grid2D<unsigned char> barriers;
};

struct State : Cloneable<State, GameState> {
    int width = 0;
    int height = 0;
    bool wrapping = false;
    bool completed = false;
    int last_rotate_x = 0;
    int last_rotate_y = 0;
    int last_rotate_dir = 0;
    bool used_solve = false;
    Grid2D<unsigned char> tiles;
    std::shared_ptr<ImmutableState> imm;

    unsigned char &tile(int x, int y) noexcept { return tiles(x, y); }
    unsigned char tile(int x, int y) const noexcept { return tiles(x, y); }
    unsigned char &barrier(int x, int y) noexcept { return imm->barriers(x, y); }
    unsigned char barrier(int x, int y) const noexcept { return imm->barriers(x, y); }
};

struct RandomDeleter {
    void operator()(random_state *r) const noexcept {
        if (r) random_free(r);
    }
};

struct UI : GameUI {
    int org_x = 0, org_y = 0;
    int cx = 0, cy = 0;
    int cur_x = 0, cur_y = 0;
    bool cur_visible = false;
    std::unique_ptr<random_state, RandomDeleter> rs;
#ifdef USE_DRAGGING
    int dragtilex = -1, dragtiley = -1, dragstartx = -1, dragstarty = -1;
    bool dragged = false;
#endif
    bool unlocked_loops = true;
};

struct DrawState : GameDrawState {
    int width = 0;
    int height = 0;
    int tilesize = 0;
    Grid2D<unsigned long> visible;
    Grid2D<unsigned long> to_draw;

    int line_thick() const noexcept { return (tilesize + 47) / 48; }
    unsigned long &visible_at(int x, int y) noexcept { return visible(x + 1, y + 1); }
    unsigned long &todraw_at(int x, int y) noexcept { return to_draw(x + 1, y + 1); }
};

namespace {

struct PresetDef {
    int width, height;
    bool wrapping, unique;
    float barrier_probability;
};

constexpr PresetDef kPresets[] = {
    { 5,  5, false, true, 0.0f},
    { 7,  7, false, true, 0.0f},
    { 9,  9, false, true, 0.0f},
    {11, 11, false, true, 0.0f},
#ifndef SMALL_SCREEN
    {13, 11, false, true, 0.0f},
#endif
    { 5,  5, true,  true, 0.0f},
    { 7,  7, true,  true, 0.0f},
    { 9,  9, true,  true, 0.0f},
    {11, 11, true,  true, 0.0f},
#ifndef SMALL_SCREEN
    {13, 11, true,  true, 0.0f},
#endif
};

inline void offset_wh(int &x2, int &y2, int x1, int y1, int dir, int w, int h) noexcept {
    x2 = (x1 + w + dir_x(dir)) % w;
    y2 = (y1 + h + dir_y(dir)) % h;
}

struct XYD {
    int x = 0;
    int y = 0;
    int direction = 0;

    bool operator<(const XYD &o) const noexcept {
        return std::tie(x, y, direction) < std::tie(o.x, o.y, o.direction);
    }
    bool operator==(const XYD &o) const noexcept = default;
};

void sorted_insert(std::vector<XYD> &vec, XYD val) {
    auto it = std::lower_bound(vec.begin(), vec.end(), val);
    if (it == vec.end() || !(*it == val))
        vec.insert(it, val);
}

void sorted_erase(std::vector<XYD> &vec, XYD val) {
    auto it = std::lower_bound(vec.begin(), vec.end(), val);
    if (it != vec.end() && *it == val)
        vec.erase(it);
}

class TodoQueue {
public:
    explicit TodoQueue(int maxsize)
        : marked_(static_cast<std::size_t>(maxsize), false),
          buffer_(static_cast<std::size_t>(maxsize + 1), 0) {}

    void add(int index) {
        if (marked_[static_cast<std::size_t>(index)]) return;
        marked_[static_cast<std::size_t>(index)] = true;
        buffer_[static_cast<std::size_t>(tail_++)] = index;
        if (tail_ == static_cast<int>(buffer_.size())) tail_ = 0;
    }

    int get() {
        if (head_ == tail_) return -1;
        int ret = buffer_[static_cast<std::size_t>(head_++)];
        if (head_ == static_cast<int>(buffer_.size())) head_ = 0;
        marked_[static_cast<std::size_t>(ret)] = false;
        return ret;
    }

private:
    std::vector<bool> marked_;
    std::vector<int> buffer_;
    int head_ = 0;
    int tail_ = 0;
};

int net_solver(int w, int h, unsigned char *tiles,
               const unsigned char *barriers, bool wrapping) {
    std::vector<unsigned char> tilestate(static_cast<std::size_t>(w * h * 4));
    int area = 0;
    for (int i = 0; i < w * h; ++i) {
        tilestate[static_cast<std::size_t>(i * 4)] = tiles[i] & 0xF;
        for (int j = 1; j < 4; ++j) {
            unsigned char prev = tilestate[static_cast<std::size_t>(i * 4 + j - 1)];
            if (prev == 255 || rot_a(prev) == tilestate[static_cast<std::size_t>(i * 4)])
                tilestate[static_cast<std::size_t>(i * 4 + j)] = 255;
            else
                tilestate[static_cast<std::size_t>(i * 4 + j)] = static_cast<unsigned char>(rot_a(prev));
        }
        if (tiles[i] != 0) ++area;
    }

    std::size_t edge_sz = static_cast<std::size_t>((w * h - 1) * 5 + 9);
    std::vector<unsigned char> edgestate(edge_sz, 0);
    std::vector<int> deadends(edge_sz, area + 1);
    DisjointSet equivalence(w * h);

    if (!wrapping) {
        for (int i = 0; i < w; ++i) {
            edgestate[static_cast<std::size_t>(i * 5 + 2)] = 2;
            edgestate[static_cast<std::size_t>(((h - 1) * w + i) * 5 + 8)] = 2;
        }
        for (int i = 0; i < h; ++i) {
            edgestate[static_cast<std::size_t>((i * w + w - 1) * 5 + 1)] = 2;
            edgestate[static_cast<std::size_t>((i * w) * 5 + 4)] = 2;
        }
    }

    if (barriers) {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                for (int d = 1; d <= 8; d += d) {
                    if (barriers[y * w + x] & d) {
                        int x2, y2;
                        offset_wh(x2, y2, x, y, d, w, h);
                        edgestate[static_cast<std::size_t>((y * w + x) * 5 + d)] = 2;
                        edgestate[static_cast<std::size_t>((y2 * w + x2) * 5 + rot_f(d))] = 2;
                    }
                }
            }
        }
    }

    TodoQueue todo(w * h);
    bool done_something = true;

    while (true) {
        int idx = todo.get();
        if (idx == -1) {
            if (!done_something) break;
            for (int i = 0; i < w * h; ++i) todo.add(i);
            done_something = false;
            idx = todo.get();
        }

        int y = idx / w, x = idx % w;
        int ourclass = equivalence.canonify(idx);
        std::array<int, 9> deadendmax{};

        int i = 0, j = 0;
        for (; i < 4 && tilestate[static_cast<std::size_t>(idx * 4 + i)] != 255; ++i) {
            int val = tilestate[static_cast<std::size_t>(idx * 4 + i)];
            bool valid = true;
            int nnondeadends = 0, deadendtotal = 0;
            std::array<int, 4> nondeadends{};
            std::array<int, 5> equiv{};
            equiv[0] = ourclass;
            int nequiv = 1;

            for (int d = 1; d <= 8; d += d) {
                unsigned char es = edgestate[static_cast<std::size_t>(idx * 5 + d)];
                if ((es == 1 && !(val & d)) || (es == 2 && (val & d)))
                    valid = false;

                if (val & d) {
                    int de = deadends[static_cast<std::size_t>(idx * 5 + d)];
                    if (de <= area)
                        deadendtotal += de;
                    else
                        nondeadends[nnondeadends++] = d;

                    if (es == 0) {
                        int x2, y2;
                        offset_wh(x2, y2, x, y, d, w, h);
                        int c = equivalence.canonify(y2 * w + x2);
                        int k = 0;
                        for (; k < nequiv; ++k)
                            if (c == equiv[k]) break;
                        if (k == nequiv) equiv[nequiv++] = c;
                        else valid = false;
                    }
                }
            }

            if (nnondeadends == 0) {
                if (deadendtotal > 0 && deadendtotal + 1 < area)
                    valid = false;
            } else if (nnondeadends == 1) {
                ++deadendtotal;
                if (deadendmax[nondeadends[0]] < deadendtotal)
                    deadendmax[nondeadends[0]] = deadendtotal;
            } else {
                for (int k = 0; k < nnondeadends; ++k)
                    deadendmax[nondeadends[k]] = area + 1;
            }

            if (valid)
                tilestate[static_cast<std::size_t>(idx * 4 + j++)] = static_cast<unsigned char>(val);
        }

        if (j == 0) return -1;

        if (j < i) {
            done_something = true;
            while (j < 4)
                tilestate[static_cast<std::size_t>(idx * 4 + j++)] = 255;
        }

        int a = 0xF, o = 0;
        for (int k = 0; k < 4 && tilestate[static_cast<std::size_t>(idx * 4 + k)] != 255; ++k) {
            a &= tilestate[static_cast<std::size_t>(idx * 4 + k)];
            o |= tilestate[static_cast<std::size_t>(idx * 4 + k)];
        }
        for (int d = 1; d <= 8; d += d) {
            if (edgestate[static_cast<std::size_t>(idx * 5 + d)] == 0) {
                int x2, y2;
                offset_wh(x2, y2, x, y, d, w, h);
                int d2 = rot_f(d);
                if (a & d) {
                    edgestate[static_cast<std::size_t>(idx * 5 + d)] = 1;
                    edgestate[static_cast<std::size_t>((y2 * w + x2) * 5 + d2)] = 1;
                    equivalence.merge(idx, y2 * w + x2);
                    done_something = true;
                    todo.add(y2 * w + x2);
                } else if (!(o & d)) {
                    edgestate[static_cast<std::size_t>(idx * 5 + d)] = 2;
                    edgestate[static_cast<std::size_t>((y2 * w + x2) * 5 + d2)] = 2;
                    done_something = true;
                    todo.add(y2 * w + x2);
                }
            }
        }

        for (int d = 1; d <= 8; d += d) {
            int x2, y2;
            offset_wh(x2, y2, x, y, d, w, h);
            int d2 = rot_f(d);
            std::size_t didx = static_cast<std::size_t>((y2 * w + x2) * 5 + d2);
            if (deadendmax[d] > 0 && deadends[didx] > deadendmax[d]) {
                deadends[didx] = deadendmax[d];
                done_something = true;
                todo.add(y2 * w + x2);
            }
        }
    }

    int result = +1;
    for (int i = 0; i < w * h; ++i) {
        if (tilestate[static_cast<std::size_t>(i * 4 + 1)] == 255) {
            assert(tilestate[static_cast<std::size_t>(i * 4)] != 255);
            tiles[i] = static_cast<unsigned char>(tilestate[static_cast<std::size_t>(i * 4)] | LOCKED);
        } else {
            tiles[i] &= static_cast<unsigned char>(~LOCKED);
            result = 0;
        }
    }
    return result;
}

void perturb(int w, int h, unsigned char *tiles, bool wrapping,
             Random rs, int startx, int starty, int startd) {
    std::vector<XYD> perimeter;
    int x = startx, y = starty, d = startd;

    do {
        perimeter.push_back({x, y, d});
        int d2 = rot_a(d);
        int x2, y2;
        offset_wh(x2, y2, x, y, d2, w, h);
        if ((!wrapping && (std::abs(x2 - x) > 1 || std::abs(y2 - y) > 1)) ||
            (tiles[y2 * w + x2] & LOCKED)) {
            d = d2;
        } else {
            x = x2; y = y2;
            offset_wh(x2, y2, x, y, d, w, h);
            if ((wrapping || (std::abs(x2 - x) <= 1 && std::abs(y2 - y) <= 1)) &&
                !(tiles[y2 * w + x2] & LOCKED)) {
                x = x2; y = y2;
                d = rot_c(d);
            }
        }
    } while (x != startx || y != starty || d != startd);

    std::vector<XYD> perim2 = perimeter;
    rs.shuffle(std::span<XYD>(perim2));
    bool linked = false;
    for (const auto &pe : perim2) {
        x = pe.x; y = pe.y; d = pe.direction;
        int x2, y2;
        offset_wh(x2, y2, x, y, d, w, h);
        if (!wrapping && (std::abs(x2 - x) > 1 || std::abs(y2 - y) > 1))
            continue;
        if (tiles[y * w + x] & d)
            continue;
        if (((tiles[y * w + x] | d) & 15) == 15)
            continue;
        if (((tiles[y2 * w + x2] | rot_f(d)) & 15) == 15)
            continue;

        tiles[y * w + x] |= static_cast<unsigned char>(d);
        tiles[y2 * w + x2] |= static_cast<unsigned char>(rot_f(d));
        linked = true;
        break;
    }

    if (!linked) return;

    std::array<std::vector<XYD>, 2> loop;
    std::array<XYD, 2> looppos = {{{x, y, d}, {x, y, d}}};

    bool found = false;
    while (!found) {
        for (int i = 0; i < 2; ++i) {
            x = looppos[i].x;
            y = looppos[i].y;
            d = looppos[i].direction;
            int x2, y2;
            offset_wh(x2, y2, x, y, d, w, h);

            if (!loop[i].empty() &&
                loop[i].back().x == x2 &&
                loop[i].back().y == y2 &&
                loop[i].back().direction == rot_f(d)) {
                loop[i].pop_back();
            } else {
                loop[i].push_back(looppos[i]);
            }

            d = rot_f(d);
            int j = 0;
            for (; j < 4; ++j) {
                d = (i == 0) ? rot_a(d) : rot_c(d);
                if (tiles[y2 * w + x2] & d) {
                    looppos[i] = {x2, y2, d};
                    break;
                }
            }
            assert(j < 4);
            assert(!loop[i].empty());

            if (looppos[i] == loop[i][0]) {
                std::size_t cut = static_cast<std::size_t>(
                    rs.upto(static_cast<unsigned long>(loop[i].size() - 1))) + 1;
                x = loop[i][cut].x;
                y = loop[i][cut].y;
                d = loop[i][cut].direction;
                offset_wh(x2, y2, x, y, d, w, h);
                tiles[y * w + x] &= static_cast<unsigned char>(~d);
                tiles[y2 * w + x2] &= static_cast<unsigned char>(~rot_f(d));
                found = true;
                break;
            }
        }
    }

    std::sort(perimeter.begin(), perimeter.end());
    x = y = -1;
    std::size_t nperim = perimeter.size();
    for (std::size_t i = 0; i <= nperim; ++i) {
        if (i == nperim || perimeter[i].x > x) {
            if (x != -1) {
                while (y < h) {
                    tiles[y * w + x] |= LOCKED;
                    ++y;
                }
                x = y = -1;
            }
            if (i == nperim) break;
            x = perimeter[i].x;
            y = 0;
        }
        if (perimeter[i].direction == U) {
            x = perimeter[i].x;
            y = perimeter[i].y;
        } else if (perimeter[i].direction == D) {
            assert(x == perimeter[i].x && y <= perimeter[i].y);
            while (y <= perimeter[i].y) {
                tiles[y * w + x] |= LOCKED;
                ++y;
            }
            x = y = -1;
        }
    }
}

struct NetNeighbourCtx {
    int w = 0, h = 0;
    const unsigned char *tiles = nullptr;
    const unsigned char *barriers = nullptr;
    int i = 0, n = 0;
    std::array<int, 4> neighbours{};
    bool include_unlocked_squares = true;
};

int net_neighbour(int vertex, void *vctx) {
    auto *ctx = static_cast<NetNeighbourCtx *>(vctx);
    if (vertex >= 0) {
        int x = vertex % ctx->w, y = vertex / ctx->w;
        ctx->i = ctx->n = 0;

        int t = ctx->tiles[vertex];
        if (ctx->barriers) t &= ~ctx->barriers[vertex];

        for (int dir = 1; dir < 0x10; dir <<= 1) {
            if (!(t & dir)) continue;
            int x1, y1;
            offset_wh(x1, y1, x, y, dir, ctx->w, ctx->h);
            int v1 = y1 * ctx->w + x1;
            if (!ctx->include_unlocked_squares && !(t & ctx->tiles[v1] & LOCKED))
                continue;
            if (ctx->tiles[v1] & rot_f(dir))
                ctx->neighbours[ctx->n++] = v1;
        }
    }
    return (ctx->i < ctx->n) ? ctx->neighbours[ctx->i++] : -1;
}

std::vector<int> compute_loops_inner(int w, int h, const unsigned char *tiles,
                                     const unsigned char *barriers,
                                     bool include_unlocked_squares) {
    findloopstate *fls = findloop_new_state(w * h);
    NetNeighbourCtx ctx{w, h, tiles, barriers, 0, 0, {}, include_unlocked_squares};
    findloop_run(fls, w * h, net_neighbour, &ctx);

    std::vector<int> loops(static_cast<std::size_t>(w * h), 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int v = y * w + x;
            int flags = 0;
            for (int dir = 1; dir < 0x10; dir <<= 1) {
                if ((tiles[v] & dir) && !(barriers && (barriers[v] & dir))) {
                    int x1, y1;
                    offset_wh(x1, y1, x, y, dir, w, h);
                    int v1 = y1 * w + x1;
                    if (!include_unlocked_squares && !(tiles[v] & tiles[v1] & LOCKED))
                        continue;
                    if ((tiles[v1] & rot_f(dir)) && findloop_is_loop_edge(fls, v, v1))
                        flags |= err_bit(dir);
                }
            }
            loops[static_cast<std::size_t>(v)] = flags;
        }
    }

    findloop_free_state(fls);
    return loops;
}

std::vector<int> compute_loops(const State &st, bool include_unlocked_squares) {
    return compute_loops_inner(st.width, st.height, st.tiles.data(),
                               st.imm->barriers.data(), include_unlocked_squares);
}

Grid2D<unsigned char> compute_active(const State &st, int cx, int cy) {
    Grid2D<unsigned char> active(st.width, st.height, 0);
    assert(0 <= cx && cx < st.width);
    assert(0 <= cy && cy < st.height);

    std::deque<std::pair<int, int>> todo;
    active(cx, cy) = ACTIVE;
    todo.emplace_back(cx, cy);

    while (!todo.empty()) {
        auto [x1, y1] = todo.front();
        todo.pop_front();

        for (int d1 = 1; d1 < 0x10; d1 <<= 1) {
            int x2, y2;
            offset_wh(x2, y2, x1, y1, d1, st.width, st.height);
            int d2 = rot_f(d1);

            if ((st.tile(x1, y1) & d1) &&
                (st.tile(x2, y2) & d2) &&
                !(st.barrier(x1, y1) & d1) &&
                !active(x2, y2)) {
                active(x2, y2) = ACTIVE;
                todo.emplace_back(x2, y2);
            }
        }
    }
    return active;
}

void rotated_coords(float &ox, float &oy, const std::array<float, 4> &matrix,
                    float cx, float cy, float ix, float iy) noexcept {
    ox = matrix[0] * ix + matrix[2] * iy + cx;
    oy = matrix[1] * ix + matrix[3] * iy + cy;
}

void draw_wires(Drawing dr, int cx, int cy, int radius,
                unsigned long tile, int bitmap,
                int colour, int halfwidth, const std::array<float, 4> &matrix) {
    std::array<float, 12 * 2> fpoints{};
    std::array<int, 12 * 2> points{};
    int npoints = 0;
    bool any_wire_this_colour = false;

    for (int d = 1, dsh = 0; d < 16; d *= 2, ++dsh) {
        int wiretype = static_cast<int>((tile >> (TILE_WIRE_SHIFT + 2 * dsh)) & 3);

        fpoints[2 * npoints + 0] = static_cast<float>(halfwidth * (dir_x(d) + dir_x(rot_c(d))));
        fpoints[2 * npoints + 1] = static_cast<float>(halfwidth * (dir_y(d) + dir_y(rot_c(d))));
        ++npoints;

        if (bitmap & (1 << wiretype)) {
            fpoints[2 * npoints + 0] = static_cast<float>(radius * dir_x(d) + halfwidth * dir_x(rot_c(d)));
            fpoints[2 * npoints + 1] = static_cast<float>(radius * dir_y(d) + halfwidth * dir_y(rot_c(d)));
            ++npoints;
            fpoints[2 * npoints + 0] = static_cast<float>(radius * dir_x(d) + halfwidth * dir_x(rot_a(d)));
            fpoints[2 * npoints + 1] = static_cast<float>(radius * dir_y(d) + halfwidth * dir_y(rot_a(d)));
            ++npoints;
            any_wire_this_colour = true;
        }
    }

    if (!any_wire_this_colour) return;

    for (int i = 0; i < npoints; ++i) {
        float xf = 0.0f, yf = 0.0f;
        rotated_coords(xf, yf, matrix, static_cast<float>(cx), static_cast<float>(cy),
                       fpoints[2 * i], fpoints[2 * i + 1]);
        points[2 * i]     = static_cast<int>(0.5f + xf);
        points[2 * i + 1] = static_cast<int>(0.5f + yf);
    }

    dr.polygon(std::span<const int>(points.data(), static_cast<std::size_t>(npoints * 2)),
               colour, colour);
}

void draw_tile(Drawing dr, const DrawState &ds, int x, int y,
               unsigned long tile, float angle) {
    int ts = ds.tilesize;
    int lt = ds.line_thick();
    int border_br = lt / 2, border_tl = lt - border_br;
    int barrier_outline_thick = (lt + 1) / 2;

    int tx = kWindowOffset + ts * x + border_br;
    int ty = kWindowOffset + ts * y + border_br;

    int clipx = tx, clipX = tx + ts;
    int clipy = ty, clipY = ty + ts;
    if (x == -1)          clipx = clipX - border_br - barrier_outline_thick;
    else if (x == ds.width)  clipX = clipx + border_tl + barrier_outline_thick;
    if (y == -1)          clipy = clipY - border_br - barrier_outline_thick;
    else if (y == ds.height) clipY = clipy + border_tl + barrier_outline_thick;

    int clipw = clipX - clipx;
    int cliph = clipY - clipy;
    {
        auto clip_guard = dr.scoped_clip(clipx, clipy, clipw, cliph);

        int bg = (tile & TILE_LOCKED) ? COL_LOCKED : COL_BACKGROUND;
        dr.rect(clipx, clipy, clipw, cliph, bg);

        // Grid lines
        int gridl = (x == -1 ? tx + ts - border_br : tx);
        int gridr = (x == ds.width ? tx + border_tl : tx + ts);
        int gridu = (y == -1 ? ty + ts - border_br : ty);
        int gridd = (y == ds.height ? ty + border_tl : ty + ts);
        if (x >= 0)         dr.rect(tx, gridu, border_tl, gridd - gridu, COL_BORDER);
        if (y >= 0)         dr.rect(gridl, ty, gridr - gridl, border_tl, COL_BORDER);
        if (x < ds.width)   dr.rect(tx + ts - border_br, gridu, border_br, gridd - gridu, COL_BORDER);
        if (y < ds.height)  dr.rect(gridl, ty + ts - border_br, gridr - gridl, border_br, COL_BORDER);

        // Keyboard cursor
        if (tile & TILE_KEYBOARD_CURSOR) {
            int cursorcol = (tile & TILE_LOCKED) ? COL_BACKGROUND : COL_LOCKED;
            int inset_outer = ts / 8, inset_inner = inset_outer + lt;
            dr.rect(tx + inset_outer, ty + inset_outer,
                    ts - 2 * inset_outer, ts - 2 * inset_outer, cursorcol);
            dr.rect(tx + inset_inner, ty + inset_inner,
                    ts - 2 * inset_inner, ts - 2 * inset_inner, bg);
        }

        int radius = (ts + 1) / 2;
        int cx = tx + radius;
        int cy = ty + radius;
        ++radius;

        // Wire protrusions into cell edges
        for (int d = 1, dsh = 0; d < 16; d *= 2, ++dsh) {
            int edgetype = static_cast<int>((tile >> (TILE_WIRE_ON_EDGE_SHIFT + 2 * dsh)) & 3);
            if (edgetype == 0) continue;
            if (!(tile & TILE_ROTATING) &&
                ((tile >> (TILE_WIRE_SHIFT + 2 * dsh)) & 3) != 0)
                continue;

            for (int pass = 0; pass < 2; ++pass) {
                int col = (pass == 0 || edgetype == 1 ? COL_WIRE :
                           edgetype == 2 ? COL_POWERED : COL_ERR);
                int halfwidth = (pass == 0) ? (2 * lt - 1) : (lt - 1);

                int rx, ry, rw, rh;
                if (dir_x(d) < 0)      { rx = tx; rw = border_tl; }
                else if (dir_x(d) > 0) { rx = tx + ts - border_br; rw = border_br; }
                else                   { rx = cx - halfwidth; rw = 2 * halfwidth + 1; }

                if (dir_y(d) < 0)      { ry = ty; rh = border_tl; }
                else if (dir_y(d) > 0) { ry = ty + ts - border_br; rh = border_br; }
                else                   { ry = cy - halfwidth; rh = 2 * halfwidth + 1; }

                dr.rect(rx, ry, rw, rh, col);
            }
        }

        // Rotation matrix
        std::array<float, 4> matrix{};
        if (tile & TILE_ROTATING) {
            matrix[0] = std::cos(angle * static_cast<float>(PI) / 180.0f);
            matrix[2] = std::sin(angle * static_cast<float>(PI) / 180.0f);
        } else {
            matrix[0] = 1.0f;
            matrix[2] = 0.0f;
        }
        matrix[3] = matrix[0];
        matrix[1] = -matrix[2];

        // Wires
        draw_wires(dr, cx, cy, radius, tile, 0xE, COL_WIRE, 2 * lt - 1, matrix);
        draw_wires(dr, cx, cy, radius, tile, 0x4, COL_POWERED, lt - 1, matrix);
        draw_wires(dr, cx, cy, radius, tile, 0x8, COL_ERR, lt - 1, matrix);

        // Central box
        for (int pass = 0; pass < 2; ++pass) {
            int endtype = static_cast<int>((tile >> TILE_ENDPOINT_SHIFT) & 3);
            if (endtype) {
                float boxr = ts * 0.24f + (pass == 0 ? lt - 1 : 0);
                int col = (pass == 0 || endtype == 3 ? COL_WIRE :
                           endtype == 2 ? COL_POWERED : COL_ENDPOINT);

                std::array<int, 8> pts = {+1, +1, +1, -1, -1, -1, -1, +1};
                for (int i = 0; i < 8; i += 2) {
                    float px = 0.0f, py = 0.0f;
                    rotated_coords(px, py, matrix, static_cast<float>(cx), static_cast<float>(cy),
                                   boxr * pts[i], boxr * pts[i + 1]);
                    pts[i]     = static_cast<int>(px + 0.5f);
                    pts[i + 1] = static_cast<int>(py + 0.5f);
                }
                dr.polygon(pts, col, COL_WIRE);
            }
        }

        // Barriers along grid edges
        for (int pass = 0; pass < 2; ++pass) {
            int btl = border_tl, bbr = border_br, col = COL_BARRIER;
            if (pass == 0) {
                btl += barrier_outline_thick;
                bbr += barrier_outline_thick;
                col = COL_WIRE;
            }

            if (tile & (static_cast<unsigned long>(L) << TILE_BARRIER_SHIFT))
                dr.rect(tx, ty, btl, ts, col);
            if (tile & (static_cast<unsigned long>(R) << TILE_BARRIER_SHIFT))
                dr.rect(tx + ts - bbr, ty, bbr, ts, col);
            if (tile & (static_cast<unsigned long>(U) << TILE_BARRIER_SHIFT))
                dr.rect(tx, ty, ts, btl, col);
            if (tile & (static_cast<unsigned long>(D) << TILE_BARRIER_SHIFT))
                dr.rect(tx, ty + ts - bbr, ts, bbr, col);

            if (tile & (static_cast<unsigned long>(R) << TILE_BARRIER_CORNER_SHIFT))
                dr.rect(tx + ts - bbr, ty, bbr, btl, col);
            if (tile & (static_cast<unsigned long>(U) << TILE_BARRIER_CORNER_SHIFT))
                dr.rect(tx, ty, btl, btl, col);
            if (tile & (static_cast<unsigned long>(L) << TILE_BARRIER_CORNER_SHIFT))
                dr.rect(tx, ty + ts - bbr, btl, bbr, col);
            if (tile & (static_cast<unsigned long>(D) << TILE_BARRIER_CORNER_SHIFT))
                dr.rect(tx + ts - bbr, ty + ts - bbr, bbr, bbr, col);
        }
    }
    dr.update(clipx, clipy, clipw, cliph);
}

void draw_diagram(Drawing dr, int ts, int x, int y,
                  bool topleft, int v, bool drawlines, int ink) {
    int tx = kWindowOffset + ts * x;
    int ty = kWindowOffset + ts * y;
    int cx, cy, r, br;

    if (topleft) {
        cx = tx + ((v & L) ? ts / 4 : ts / 6);
        cy = ty + ((v & U) ? ts / 4 : ts / 6);
        r = ts / 8;
        br = ts / 32;
    } else {
        cx = tx + ts / 2;
        cy = ty + ts / 2;
        r = ts / 2;
        br = ts / 8;
    }
    int thick = r / 20;

    if (v == 1 || v == 2 || v == 4 || v == 8)
        dr.rect(cx - br, cy - br, br * 2, br * 2, ink);

    if (drawlines) {
        for (int k = 1; k < 16; k *= 2) {
            if (v & k) {
                int x1 = std::min(cx, cx + (r - thick) * dir_x(k));
                int x2 = std::max(cx, cx + (r - thick) * dir_x(k));
                int y1 = std::min(cy, cy + (r - thick) * dir_y(k));
                int y2 = std::max(cy, cy + (r - thick) * dir_y(k));
                dr.rect(x1 - thick, y1 - thick,
                        (x2 - x1) + 2 * thick, (y2 - y1) + 2 * thick, ink);
            }
        }
    }
}

} // namespace

class NetGame final : public Game {
public:
    const char *name() const override { return "Net"; }
    const char *winhelp_topic() const override { return "games.net"; }
    const char *htmlhelp_topic() const override { return "net"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool has_prefs() const override { return true; }
    bool has_encode_ui() const override { return true; }
    bool can_print() const override { return true; }
    bool wants_statusbar() const override { return true; }
    int flags() const override { return STYLUS_SUPPORT; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(5, 5, false, true, 0.0f);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        for (const auto &d : kPresets) {
            out.push_back({
                std::to_string(d.width) + "x" + std::to_string(d.height) +
                    (d.wrapping ? " wrapping" : ""),
                std::make_unique<Params>(d.width, d.height, d.wrapping, d.unique,
                                         d.barrier_probability)
            });
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();

        ret.width = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            ret.height = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        } else {
            ret.height = ret.width;
        }

        while (*p) {
            if (*p == 'w') {
                ++p;
                ret.wrapping = true;
            } else if (*p == 'b') {
                ++p;
                ret.barrier_probability = static_cast<float>(std::atof(p));
                while (*p && (*p == '.' || std::isdigit(static_cast<unsigned char>(*p)))) ++p;
            } else if (*p == 'a') {
                ++p;
                ret.unique = false;
            } else {
                ++p;
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.width) + "x" + std::to_string(p.height);
        if (p.wrapping) ret.push_back('w');
        if (full && p.barrier_probability != 0.0f) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "b%g", p.barrier_probability);
            ret += buf;
        }
        if (full && !p.unique) ret.push_back('a');
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        char bp_buf[64];
        std::snprintf(bp_buf, sizeof(bp_buf), "%g", p.barrier_probability);
        return {
            ConfigField::integer("Width", p.width),
            ConfigField::integer("Height", p.height),
            ConfigField::boolean("Walls wrap around", p.wrapping),
            ConfigField::text("Barrier probability", bp_buf),
            ConfigField::boolean("Ensure unique solution", p.unique),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[2].bval,
            cfg[4].bval,
            static_cast<float>(std::atof(cfg[3].sval.c_str())));
    }

    const char *validate_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.width <= 0 || p.height <= 0)
            return "Width and height must both be greater than zero";
        if (p.width <= 1 && p.height <= 1)
            return "At least one of width and height must be greater than one";
        if (p.width > INT_MAX / p.height)
            return "Width times height must not be unreasonably large";
        if (p.barrier_probability < 0.0f)
            return "Barrier probability may not be negative";
        if (p.barrier_probability > 1.0f)
            return "Barrier probability may not be greater than 1";
        if (full && p.unique && p.wrapping && (p.width == 2 || p.height == 2))
            return "No wrapping puzzle with a width or height of 2 can have a unique solution";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.width, h = p.height;
        int cx = w / 2, cy = h / 2;

        Grid2D<unsigned char> tiles(w, h, 0);
        Grid2D<unsigned char> barriers(w, h, 0);

        while (true) {
            tiles.fill(0);
            barriers.fill(0);

            std::vector<XYD> possibilities;
            if (cx + 1 < w) sorted_insert(possibilities, {cx, cy, R});
            if (cy - 1 >= 0) sorted_insert(possibilities, {cx, cy, U});
            if (cx - 1 >= 0) sorted_insert(possibilities, {cx, cy, L});
            if (cy + 1 < h) sorted_insert(possibilities, {cx, cy, D});

            while (!possibilities.empty()) {
                std::size_t idx = static_cast<std::size_t>(
                    rs.upto(static_cast<unsigned long>(possibilities.size())));
                XYD chosen = possibilities[idx];
                possibilities.erase(possibilities.begin() + static_cast<std::ptrdiff_t>(idx));

                int x1 = chosen.x, y1 = chosen.y, d1 = chosen.direction;
                int x2, y2;
                offset_wh(x2, y2, x1, y1, d1, w, h);
                int d2 = rot_f(d1);

                tiles(x1, y1) |= static_cast<unsigned char>(d1);
                assert(tiles(x2, y2) == 0);
                tiles(x2, y2) |= static_cast<unsigned char>(d2);

                if (bit_count4(tiles(x1, y1)) == 3) {
                    sorted_erase(possibilities, {x1, y1, 0x0F ^ tiles(x1, y1)});
                }

                for (int d = 1; d < 0x10; d <<= 1) {
                    int x3, y3;
                    offset_wh(x3, y3, x2, y2, d, w, h);
                    sorted_erase(possibilities, {x3, y3, rot_f(d)});
                }

                for (int d = 1; d < 0x10; d <<= 1) {
                    if (d == d2) continue;
                    if (!p.wrapping) {
                        if (d == U && y2 == 0) continue;
                        if (d == D && y2 == h - 1) continue;
                        if (d == L && x2 == 0) continue;
                        if (d == R && x2 == w - 1) continue;
                    }
                    int x3, y3;
                    offset_wh(x3, y3, x2, y2, d, w, h);
                    if (tiles(x3, y3)) continue;
                    sorted_insert(possibilities, {x2, y2, d});
                }
            }

            bool restart = false;
            if (p.unique) {
                int prevn = -1;
                while (net_solver(w, h, tiles.data(), nullptr, p.wrapping) != 1) {
                    int n = 0;
                    for (int y = 0; y < h; ++y) {
                        for (int x = 0; x < w; ++x) {
                            if (x + 1 < w && ((tiles(x, y) ^ tiles(x + 1, y)) & LOCKED)) {
                                ++n;
                                if (tiles(x, y) & LOCKED)
                                    perturb(w, h, tiles.data(), p.wrapping, rs, x + 1, y, L);
                                else
                                    perturb(w, h, tiles.data(), p.wrapping, rs, x, y, R);
                            }
                            if (y + 1 < h && ((tiles(x, y) ^ tiles(x, y + 1)) & LOCKED)) {
                                ++n;
                                if (tiles(x, y) & LOCKED)
                                    perturb(w, h, tiles.data(), p.wrapping, rs, x, y + 1, U);
                                else
                                    perturb(w, h, tiles.data(), p.wrapping, rs, x, y, D);
                            }
                        }
                    }
                    if (prevn != -1 && prevn <= n) {
                        restart = true;
                        break;
                    }
                    prevn = n;
                }
                if (restart) continue;

                for (auto &t : tiles)
                    t &= static_cast<unsigned char>(~LOCKED);
            }
            break;
        }

        std::vector<XYD> barriertree;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (!(tiles(x, y) & R) && (p.wrapping || x < w - 1))
                    barriertree.push_back({x, y, R});
                if (!(tiles(x, y) & D) && (p.wrapping || y < h - 1))
                    barriertree.push_back({x, y, D});
            }
        }
        std::sort(barriertree.begin(), barriertree.end());

        static constexpr char kHex[] = "0123456789abcdef";
        std::string solution;
        solution.reserve(static_cast<std::size_t>(w * h));
        for (int i = 0; i < w * h; ++i)
            solution.push_back(kHex[tiles[i] & 0xF]);
        aux = std::move(solution);

        while (true) {
            bool redo_shuffle = false;
            do {
                redo_shuffle = false;
                for (int y = 0; y < h; ++y) {
                    for (int x = 0; x < w; ++x) {
                        int orig = tiles(x, y);
                        int rot = static_cast<int>(rs.upto(4));
                        tiles(x, y) = static_cast<unsigned char>(rot_n(orig, rot));
                    }
                }

                int prev_loopsquares = w * h + 1;
                while (true) {
                    auto loops = compute_loops_inner(w, h, tiles.data(), nullptr, true);
                    int this_loopsquares = 0;
                    for (int i = 0; i < w * h; ++i) {
                        if (loops[static_cast<std::size_t>(i)]) {
                            int rot = static_cast<int>(rs.upto(4));
                            tiles[i] = static_cast<unsigned char>(rot_n(tiles[i], rot));
                            ++this_loopsquares;
                        }
                    }
                    if (this_loopsquares > prev_loopsquares) {
                        redo_shuffle = true;
                        break;
                    }
                    if (this_loopsquares == 0) break;
                    prev_loopsquares = this_loopsquares;
                }
            } while (redo_shuffle);

            int mismatches = 0;
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    if (x + 1 < w && ((rot_n(tiles(x, y), 2) ^ tiles(x + 1, y)) & L))
                        ++mismatches;
                    if (y + 1 < h && ((rot_n(tiles(x, y), 2) ^ tiles(x, y + 1)) & U))
                        ++mismatches;
                }
            }
            if (mismatches > 0) break;
        }

        int nbarriers = static_cast<int>(p.barrier_probability * static_cast<float>(barriertree.size()));
        assert(nbarriers >= 0 && nbarriers <= static_cast<int>(barriertree.size()));
        while (nbarriers > 0) {
            std::size_t idx = static_cast<std::size_t>(
                rs.upto(static_cast<unsigned long>(barriertree.size())));
            XYD b = barriertree[idx];
            barriertree.erase(barriertree.begin() + static_cast<std::ptrdiff_t>(idx));

            int x2, y2;
            offset_wh(x2, y2, b.x, b.y, b.direction, w, h);
            barriers(b.x, b.y) |= static_cast<unsigned char>(b.direction);
            barriers(x2, y2) |= static_cast<unsigned char>(rot_f(b.direction));
            --nbarriers;
        }

        std::string desc;
        desc.reserve(static_cast<std::size_t>(w * h * 3));
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                desc.push_back(kHex[tiles(x, y)]);
                if ((p.wrapping || x < w - 1) && (barriers(x, y) & R))
                    desc.push_back('v');
                if ((p.wrapping || y < h - 1) && (barriers(x, y) & D))
                    desc.push_back('h');
            }
        }
        return desc;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int wh = p.width * p.height;
        std::size_t pos = 0;

        for (int i = 0; i < wh; ++i) {
            if (pos >= desc.size())
                return "Game description shorter than expected";
            char c = desc[pos++];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
                return "Game description contained unexpected character";
            while (pos < desc.size() && (desc[pos] == 'h' || desc[pos] == 'v'))
                ++pos;
        }
        if (pos < desc.size())
            return "Game description longer than expected";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        assert(p.width > 0 && p.height > 0);
        assert(p.width > 1 || p.height > 1);

        auto st = std::make_unique<State>();
        st->width = p.width;
        st->height = p.height;
        st->wrapping = p.wrapping;
        st->tiles.resize(p.width, p.height, 0);
        st->imm = std::make_shared<ImmutableState>();
        st->imm->barriers.resize(p.width, p.height, 0);

        std::size_t pos = 0;
        for (int y = 0; y < p.height; ++y) {
            for (int x = 0; x < p.width; ++x) {
                if (pos < desc.size()) {
                    char c = desc[pos++];
                    if (c >= '0' && c <= '9')      st->tile(x, y) = static_cast<unsigned char>(c - '0');
                    else if (c >= 'a' && c <= 'f') st->tile(x, y) = static_cast<unsigned char>(c - 'a' + 10);
                    else if (c >= 'A' && c <= 'F') st->tile(x, y) = static_cast<unsigned char>(c - 'A' + 10);
                }
                while (pos < desc.size() && (desc[pos] == 'h' || desc[pos] == 'v')) {
                    int d1 = (desc[pos++] == 'v') ? R : D;
                    int x2, y2;
                    offset_wh(x2, y2, x, y, d1, st->width, st->height);
                    st->barrier(x, y) |= static_cast<unsigned char>(d1);
                    st->barrier(x2, y2) |= static_cast<unsigned char>(rot_f(d1));
                }
            }
        }

        if (!st->wrapping) {
            for (int x = 0; x < st->width; ++x) {
                st->barrier(x, 0) |= U;
                st->barrier(x, st->height - 1) |= D;
            }
            for (int y = 0; y < st->height; ++y) {
                st->barrier(0, y) |= L;
                st->barrier(st->width - 1, y) |= R;
            }
        } else {
            st->wrapping = false;
            for (int x = 0; x < st->width; ++x)
                if (!(st->barrier(x, 0) & U) || !(st->barrier(x, st->height - 1) & D))
                    st->wrapping = true;
            for (int y = 0; y < st->height; ++y)
                if (!(st->barrier(0, y) & L) || !(st->barrier(st->width - 1, y) & R))
                    st->wrapping = true;
        }
        return st;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &curr_gs,
                                     const char *aux, const char **error) const override {
        const auto &st = static_cast<const State &>(orig_gs);
        const auto &curr = static_cast<const State &>(curr_gs);
        int n = st.width * st.height;
        std::vector<unsigned char> tiles(static_cast<std::size_t>(n), 0);

        if (!aux) {
            std::copy(st.tiles.begin(), st.tiles.end(), tiles.begin());
            int solver_result = net_solver(st.width, st.height, tiles.data(),
                                           st.imm->barriers.data(), st.wrapping);
            if (solver_result < 0) {
                if (error) *error = "No solution exists for this puzzle";
                return std::nullopt;
            }
        } else {
            for (int i = 0; i < n; ++i) {
                int c = aux[i];
                if (c >= '0' && c <= '9')      tiles[static_cast<std::size_t>(i)] = static_cast<unsigned char>(c - '0');
                else if (c >= 'a' && c <= 'f') tiles[static_cast<std::size_t>(i)] = static_cast<unsigned char>(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') tiles[static_cast<std::size_t>(i)] = static_cast<unsigned char>(c - 'A' + 10);
                tiles[static_cast<std::size_t>(i)] |= LOCKED;
            }
        }

        std::string ret = "S";
        for (int i = 0; i < n; ++i) {
            int from = curr.tiles[i];
            int to = tiles[static_cast<std::size_t>(i)];
            if (from == to) continue;

            int ft = from & (R | L | U | D);
            int tt = to & (R | L | U | D);
            int x = i % st.width, y = i / st.width;

            if (from & LOCKED)
                ret += ";L" + std::to_string(x) + "," + std::to_string(y);

            char chr = '\0';
            if (tt == rot_a(ft))      chr = 'A';
            else if (tt == rot_c(ft)) chr = 'C';
            else if (tt == rot_f(ft)) chr = 'F';
            else assert(tt == ft);

            if (chr) {
                ret.push_back(';');
                ret.push_back(chr);
                ret += std::to_string(x) + "," + std::to_string(y);
            }
            if (to & LOCKED)
                ret += ";L" + std::to_string(x) + "," + std::to_string(y);
        }
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ui = std::make_unique<UI>();
        ui->unlocked_loops = true;
        ui->org_x = ui->org_y = 0;
        ui->cur_x = ui->cx = st.width / 2;
        ui->cur_y = ui->cy = st.height / 2;
        ui->cur_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);

        void *seed = nullptr;
        int seedsize = 0;
        get_random_seed(&seed, &seedsize);
        std::unique_ptr<void, decltype(&::sfree)> seed_guard(seed, &::sfree);
        ui->rs.reset(random_new(static_cast<const char *>(seed), seedsize));
        return ui;
    }

    std::optional<std::string> encode_ui(const GameUI &gui) const override {
        const auto &ui = static_cast<const UI &>(gui);
        return "O" + std::to_string(ui.org_x) + "," + std::to_string(ui.org_y) +
               ";C" + std::to_string(ui.cx) + "," + std::to_string(ui.cy);
    }

    void decode_ui(GameUI &gui, std::string_view encoding, const GameState &gs) const override {
        auto &ui = static_cast<UI &>(gui);
        const auto &st = static_cast<const State &>(gs);
        std::string enc(encoding);
        int org_x = 0, org_y = 0, cx = 0, cy = 0;
        if (std::sscanf(enc.c_str(), "O%d,%d;C%d,%d", &org_x, &org_y, &cx, &cy) == 4) {
            if (0 <= org_x && org_x < st.width && 0 <= org_y && org_y < st.height) {
                ui.org_x = org_x;
                ui.org_y = org_y;
            }
            if (0 <= cx && cx < st.width && 0 <= cy && cy < st.height) {
                ui.cx = cx;
                ui.cy = cy;
            }
        }
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        auto &ui = static_cast<UI &>(gui);
        return {
            ConfigField::boolean("Highlight loops involving unlocked squares",
                                 ui.unlocked_loops, "unlocked-loops"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        static_cast<UI &>(gui).unlocked_loops = cfg[PREF_UNLOCKED_LOOPS].bval;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &st = static_cast<const State &>(gs);
        if (st.tile(ui.cur_x, ui.cur_y) & LOCKED) {
            if (button == CURSOR_SELECT2) return "Unlock";
        } else {
            if (button == CURSOR_SELECT)  return "Rotate";
            if (button == CURSOR_SELECT2) return "Lock";
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        int tx = -1, ty = -1, dir = 0;
        bool shift = (button & MOD_SHFT) != 0;
        bool ctrl = (button & MOD_CTRL) != 0;
        bool stylus = (button & MOD_STYLUS) != 0;
        enum Action {
            NONE, ROTATE_LEFT, ROTATE_180, ROTATE_RIGHT, TOGGLE_LOCK, JUMBLE,
            MOVE_ORIGIN, MOVE_SOURCE, MOVE_ORIGIN_AND_SOURCE, MOVE_CURSOR,
            SET_SOURCE
        } action = NONE;

        button = STRIP_BUTTON_MODIFIERS(button);
        MoveResult nullret = MoveResult::none();
        int ts = ds.tilesize;
        int lt = ds.line_thick();

        if (button == LEFT_BUTTON ||
            button == MIDDLE_BUTTON ||
#ifdef USE_DRAGGING
            button == LEFT_DRAG ||
            button == LEFT_RELEASE ||
            button == RIGHT_DRAG ||
            button == RIGHT_RELEASE ||
#endif
            button == RIGHT_BUTTON) {

            if (ui.cur_visible) {
                ui.cur_visible = false;
                nullret = MoveResult::ui_update();
            }

            x -= kWindowOffset + lt;
            y -= kWindowOffset + lt;
            tx = x / ts;
            ty = y / ts;
            if (x < 0 || y < 0 || tx >= st.width || ty >= st.height) {
#ifdef USE_DRAGGING
                if (IS_MOUSE_DOWN(button)) {
                    ui.dragstartx = ui.dragstarty = ui.dragtilex = ui.dragtiley = -1;
                    return nullret;
                }
#else
                return nullret;
#endif
            }
            tx = (tx + ui.org_x) % st.width;
            ty = (ty + ui.org_y) % st.height;
            if (x % ts >= ts - lt || y % ts >= ts - lt)
                return nullret;

#ifdef USE_DRAGGING
            if (button == MIDDLE_BUTTON || (stylus && button == RIGHT_BUTTON)) {
                action = TOGGLE_LOCK;
            } else if (button == LEFT_BUTTON || (!stylus && button == RIGHT_BUTTON)) {
                ui.dragtilex = tx;
                ui.dragtiley = ty;
                ui.dragstartx = x % ts;
                ui.dragstarty = y % ts;
                ui.dragged = false;
                return nullret;
            } else if (button == LEFT_DRAG || (stylus && button == RIGHT_DRAG)) {
                if (ui.dragtilex < 0) return nullret;
                tx = ui.dragtilex;
                ty = ui.dragtiley;
                int mx = x - ui.dragtilex * ts;
                int my = y - ui.dragtiley * ts;

                int x0 = ui.dragstartx, y0 = ui.dragstarty;
                int xA = ui.dragstarty, yA = ts - 1 - ui.dragstartx;
                int xF = ts - 1 - ui.dragstartx, yF = ts - 1 - ui.dragstarty;
                int xC = ts - 1 - ui.dragstarty, yC = ui.dragstartx;

                int d0 = (mx - x0) * (mx - x0) + (my - y0) * (my - y0);
                int dA = (mx - xA) * (mx - xA) + (my - yA) * (my - yA);
                int dF = (mx - xF) * (mx - xF) + (my - yF) * (my - yF);
                int dC = (mx - xC) * (mx - xC) + (my - yC) * (my - yC);
                int dmin = std::min({d0, dA, dF, dC});

                if (d0 == dmin) {
                    return nullret;
                } else if (dF == dmin) {
                    action = ROTATE_180;
                    ui.dragstartx = xF; ui.dragstarty = yF; ui.dragged = true;
                } else if (dA == dmin) {
                    action = ROTATE_LEFT;
                    ui.dragstartx = xA; ui.dragstarty = yA; ui.dragged = true;
                } else {
                    action = ROTATE_RIGHT;
                    ui.dragstartx = xC; ui.dragstarty = yC; ui.dragged = true;
                }
            } else if (button == LEFT_RELEASE || (stylus && button == RIGHT_RELEASE)) {
                if (!ui.dragged && ui.dragtilex >= 0) {
                    tx = ui.dragtilex;
                    ty = ui.dragtiley;
                    action = (button == LEFT_RELEASE) ? ROTATE_LEFT : ROTATE_RIGHT;
                } else {
                    return nullret;
                }
            }
#else
            action = (button == LEFT_BUTTON ? ROTATE_LEFT :
                      stylus ? TOGGLE_LOCK :
                      button == RIGHT_BUTTON ? ROTATE_RIGHT : TOGGLE_LOCK);
#endif
        } else if (IS_CURSOR_MOVE(button)) {
            switch (button) {
                case CURSOR_UP:    dir = U; break;
                case CURSOR_DOWN:  dir = D; break;
                case CURSOR_LEFT:  dir = L; break;
                case CURSOR_RIGHT: dir = R; break;
                default:           return nullret;
            }
            if (shift && ctrl) action = MOVE_ORIGIN_AND_SOURCE;
            else if (shift)    action = MOVE_ORIGIN;
            else if (ctrl)     action = MOVE_SOURCE;
            else               action = MOVE_CURSOR;
        } else if (button == 'a' || button == 's' || button == 'd' ||
                   button == 'A' || button == 'S' || button == 'D' ||
                   button == 'f' || button == 'F' ||
                   IS_CURSOR_SELECT(button)) {
            tx = ui.cur_x;
            ty = ui.cur_y;
            if (button == 'a' || button == 'A' || button == CURSOR_SELECT)
                action = ROTATE_LEFT;
            else if (button == 's' || button == 'S' || button == CURSOR_SELECT2)
                action = TOGGLE_LOCK;
            else if (button == 'd' || button == 'D')
                action = ROTATE_RIGHT;
            else if (button == 'f' || button == 'F')
                action = ROTATE_180;
            ui.cur_visible = true;
        } else if (button == 'j' || button == 'J') {
            action = JUMBLE;
        } else if (button == 0x03) {
            action = SET_SOURCE;
        } else {
            return nullret;
        }

        if (action == TOGGLE_LOCK) {
            return MoveResult::move("L" + std::to_string(tx) + "," + std::to_string(ty));
        } else if (action == ROTATE_LEFT || action == ROTATE_RIGHT || action == ROTATE_180) {
            if (st.tile(tx, ty) & LOCKED) return nullret;
            char c = (action == ROTATE_LEFT ? 'A' : action == ROTATE_RIGHT ? 'C' : 'F');
            return MoveResult::move(std::string(1, c) + std::to_string(tx) + "," + std::to_string(ty));
        } else if (action == JUMBLE) {
            std::string ret = "J";
            for (int jy = 0; jy < st.height; ++jy) {
                for (int jx = 0; jx < st.width; ++jx) {
                    if (!(st.tile(jx, jy) & LOCKED)) {
                        int rot = static_cast<int>(random_upto(ui.rs.get(), 4));
                        if (rot) {
                            ret.push_back(';');
                            ret.push_back("AFC"[rot - 1]);
                            ret += std::to_string(jx) + "," + std::to_string(jy);
                        }
                    }
                }
            }
            return MoveResult::move(std::move(ret));
        } else if (action == MOVE_ORIGIN || action == MOVE_SOURCE ||
                   action == MOVE_ORIGIN_AND_SOURCE || action == MOVE_CURSOR) {
            assert(dir != 0);
            if (action == MOVE_ORIGIN || action == MOVE_ORIGIN_AND_SOURCE) {
                if (st.wrapping)
                    offset_wh(ui.org_x, ui.org_y, ui.org_x, ui.org_y, dir, st.width, st.height);
                else
                    return nullret;
            }
            if (action == MOVE_SOURCE || action == MOVE_ORIGIN_AND_SOURCE) {
                offset_wh(ui.cx, ui.cy, ui.cx, ui.cy, dir, st.width, st.height);
            }
            if (action == MOVE_CURSOR) {
                offset_wh(ui.cur_x, ui.cur_y, ui.cur_x, ui.cur_y, dir, st.width, st.height);
                ui.cur_visible = true;
            }
            return MoveResult::ui_update();
        } else if (action == SET_SOURCE) {
            x -= kWindowOffset + lt;
            y -= kWindowOffset + lt;
            if (x < 0 || y < 0) return nullret;
            tx = x / ts;
            ty = y / ts;
            if (tx >= st.width || ty >= st.height) return nullret;
            tx = (tx + ui.org_x) % st.width;
            ty = (ty + ui.org_y) % st.height;
            if (x % ts >= ts - lt || y % ts >= ts - lt) return nullret;
            ui.cx = tx;
            ui.cy = ty;
            return MoveResult::ui_update();
        }
        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        auto ret = std::make_unique<State>(from);
        std::string mstr(move);
        const char *p = mstr.c_str();

        bool noanim = false;
        if (p[0] == 'J' || p[0] == 'S') {
            if (p[0] == 'S') ret->used_solve = true;
            ++p;
            if (*p == ';') ++p;
            noanim = true;
        }

        ret->last_rotate_dir = 0;
        ret->last_rotate_x = ret->last_rotate_y = 0;

        int tx = -1, ty = -1;
        while (*p) {
            int n = 0;
            if ((p[0] == 'A' || p[0] == 'C' || p[0] == 'F' || p[0] == 'L') &&
                std::sscanf(p + 1, "%d,%d%n", &tx, &ty, &n) >= 2 &&
                tx >= 0 && tx < from.width && ty >= 0 && ty < from.height) {
                int orig = ret->tile(tx, ty);
                if (p[0] == 'A') {
                    ret->tile(tx, ty) = static_cast<unsigned char>(rot_a(orig));
                    if (!noanim) ret->last_rotate_dir = +1;
                } else if (p[0] == 'F') {
                    ret->tile(tx, ty) = static_cast<unsigned char>(rot_f(orig));
                    if (!noanim) ret->last_rotate_dir = +2;
                } else if (p[0] == 'C') {
                    ret->tile(tx, ty) = static_cast<unsigned char>(rot_c(orig));
                    if (!noanim) ret->last_rotate_dir = -1;
                } else {
                    ret->tile(tx, ty) ^= LOCKED;
                }
                p += 1 + n;
                if (*p == ';') ++p;
            } else {
                return nullptr;
            }
        }

        if (!noanim) {
            if (tx == -1 || ty == -1) return nullptr;
            ret->last_rotate_x = tx;
            ret->last_rotate_y = ty;
        }

        int n = ret->width * ret->height;
        int pos = 0;
        for (; pos < n; ++pos)
            if (ret->tiles[pos] & 0xF) break;

        bool complete = true;
        if (pos < n) {
            auto active = compute_active(*ret, pos % ret->width, pos / ret->width);
            for (int i = 0; i < n; ++i) {
                if ((ret->tiles[i] & 0xF) && !active[i]) {
                    complete = false;
                    break;
                }
            }
        }
        if (complete) ret->completed = true;
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->width = st.width;
        ds->height = st.height;
        ds->visible.resize(st.width + 2, st.height + 2, ~0UL);
        ds->to_draw.resize(st.width + 2, st.height + 2, 0UL);
        return ds;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *,
                      int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int lt = (tilesize + 47) / 48;
        x = kWindowOffset * 2 + tilesize * p.width + lt;
        y = kWindowOffset * 2 + tilesize * p.height + lt;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3] = {0.0f, 0.0f, 0.0f};
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_WIRE]       = {0.0f, 0.0f, 0.0f};
        ret[COL_POWERED]    = {0.0f, 1.0f, 1.0f};
        ret[COL_BARRIER]    = {1.0f, 0.0f, 0.0f};
        ret[COL_ERR]        = {1.0f, 0.0f, 0.0f};
        ret[COL_ENDPOINT]   = {0.0f, 0.0f, 1.0f};
        ret[COL_BORDER]     = {0.5f * bg[0], 0.5f * bg[1], 0.5f * bg[2]};
        ret[COL_LOCKED]     = {0.75f * bg[0], 0.75f * bg[1], 0.75f * bg[2]};
        return ret;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *old_gs, const GameState &new_gs,
                int dir, const GameUI *gui, float t, float ft) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto *oldst = static_cast<const State *>(old_gs);
        const auto *st = &static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        int tx = -1, ty = -1;
        float angle = 0.0f;
        int last_rotate_dir = (dir == -1 && oldst) ? oldst->last_rotate_dir : st->last_rotate_dir;
        if (oldst && t < kRotateTime && last_rotate_dir) {
            tx = (dir == -1) ? oldst->last_rotate_x : st->last_rotate_x;
            ty = (dir == -1) ? oldst->last_rotate_y : st->last_rotate_y;
            angle = static_cast<float>(last_rotate_dir * dir) * 90.0f * (t / kRotateTime);
            st = oldst;
        }

        int frame = (ft > 0.0f) ? static_cast<int>(ft / kFlashFrame) : 0;

        auto active = compute_active(*st, ui.cx, ui.cy);
        auto loops = compute_loops(*st, ui.unlocked_loops);

        ds.to_draw.fill(0UL);

        for (int dy = 0; dy < ds.height; ++dy) {
            int gy = (dy + ui.org_y) % ds.height;
            for (int dx = 0; dx < ds.width; ++dx) {
                int gx = (dx + ui.org_x) % ds.width;
                int tv = st->tile(gx, gy) |
                         loops[static_cast<std::size_t>(gy * st->width + gx)] |
                         active(gx, gy);

                for (int d = 1, dsh = 0; d < 16; d *= 2, ++dsh) {
                    if (st->barrier(gx, gy) & d) {
                        ds.todraw_at(dx, dy) |= static_cast<unsigned long>(d) << TILE_BARRIER_SHIFT;
                        ds.todraw_at(dx + dir_x(d), dy + dir_y(d)) |=
                            static_cast<unsigned long>(rot_f(d)) << TILE_BARRIER_SHIFT;
                        ds.todraw_at(dx + dir_x(rot_a(d)), dy + dir_y(rot_a(d))) |=
                            static_cast<unsigned long>(rot_c(d)) << TILE_BARRIER_CORNER_SHIFT;
                        ds.todraw_at(dx + dir_x(rot_a(d)) + dir_x(d),
                                     dy + dir_y(rot_a(d)) + dir_y(d)) |=
                            static_cast<unsigned long>(rot_f(d)) << TILE_BARRIER_CORNER_SHIFT;
                        ds.todraw_at(dx + dir_x(rot_c(d)), dy + dir_y(rot_c(d))) |=
                            static_cast<unsigned long>(d) << TILE_BARRIER_CORNER_SHIFT;
                        ds.todraw_at(dx + dir_x(rot_c(d)) + dir_x(d),
                                     dy + dir_y(rot_c(d)) + dir_y(d)) |=
                            static_cast<unsigned long>(rot_a(d)) << TILE_BARRIER_CORNER_SHIFT;
                    }

                    if (tv & d) {
                        if (tv & LOCKED) {
                            if (st->barrier(gx, gy) & d) {
                                tv |= err_bit(d);
                            } else {
                                int ox, oy;
                                offset_wh(ox, oy, gx, gy, d, st->width, st->height);
                                int t2 = st->tile(ox, oy);
                                if ((t2 & LOCKED) && !(t2 & rot_f(d)))
                                    tv |= err_bit(d);
                            }
                        }

                        unsigned long edgeval = (tv & err_bit(d) ? 3UL : tv & ACTIVE ? 2UL : 1UL);
                        ds.todraw_at(dx, dy) |= edgeval << (TILE_WIRE_SHIFT + dsh * 2);
                        if (!(gx == tx && gy == ty)) {
                            ds.todraw_at(dx + dir_x(d), dy + dir_y(d)) |=
                                edgeval << (TILE_WIRE_ON_EDGE_SHIFT + (dsh ^ 2) * 2);
                        }
                    }
                }

                if (ui.cur_visible && gx == ui.cur_x && gy == ui.cur_y)
                    ds.todraw_at(dx, dy) |= TILE_KEYBOARD_CURSOR;
                if (gx == tx && gy == ty)
                    ds.todraw_at(dx, dy) |= TILE_ROTATING;

                if (gx == ui.cx && gy == ui.cy) {
                    ds.todraw_at(dx, dy) |= 3UL << TILE_ENDPOINT_SHIFT;
                } else if ((tv & 0xF) != R && (tv & 0xF) != U &&
                           (tv & 0xF) != L && (tv & 0xF) != D) {
                    // not an endpoint
                } else if (tv & ACTIVE) {
                    ds.todraw_at(dx, dy) |= 2UL << TILE_ENDPOINT_SHIFT;
                } else {
                    ds.todraw_at(dx, dy) |= 1UL << TILE_ENDPOINT_SHIFT;
                }

                if (tv & LOCKED)
                    ds.todraw_at(dx, dy) |= TILE_LOCKED;

                if (frame >= 0) {
                    int rcx = (ui.cx + ds.width - ui.org_x) % ds.width;
                    int rcy = (ui.cy + ds.height - ui.org_y) % ds.height;
                    int dist = std::max(std::abs(dx - rcx), std::abs(dy - rcy));
                    if (frame >= dist && frame < dist + 4 && ((frame - dist) & 1))
                        ds.todraw_at(dx, dy) ^= TILE_LOCKED;
                }
            }
        }

        for (int dy = -1; dy < ds.height + 1; ++dy) {
            for (int dx = -1; dx < ds.width + 1; ++dx) {
                unsigned long prev = ds.visible_at(dx, dy);
                unsigned long curr = ds.todraw_at(dx, dy);
                if (prev != curr || ((prev | curr) & TILE_ROTATING) != 0) {
                    draw_tile(dr, ds, dx, dy, curr, angle);
                    ds.visible_at(dx, dy) = curr;
                }
            }
        }

        std::string statusbuf;
        bool complete = false;
        if (st->used_solve) {
            statusbuf += "Auto-solved. ";
            complete = true;
        } else if (st->completed) {
            statusbuf += "COMPLETED! ";
            complete = true;
        }

        if (st->tile(ui.cx, ui.cy) & 0xF) {
            int n = st->width * st->height;
            int a = 0, n2 = 0;
            for (int i = 0; i < n; ++i) {
                if (active[i]) ++a;
                if (st->tiles[i] & 0xF) ++n2;
            }
            if (!complete || a < n2)
                statusbuf += "Active: " + std::to_string(a) + "/" + std::to_string(n2);
        }
        dr.status_bar(statusbuf);
    }

    float anim_length(const GameState &old_gs, const GameState &new_gs,
                      int dir, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        int last_rotate_dir = (dir == -1) ? oldst.last_rotate_dir : newst.last_rotate_dir;
        return last_rotate_dir ? kRotateTime : 0.0f;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed && !oldst.used_solve && !newst.used_solve) {
            int size = std::max(newst.width, newst.height);
            return kFlashFrame * static_cast<float>(size + 4);
        }
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cur_visible) {
            *x = kWindowOffset + ds.tilesize * ui.cur_x;
            *y = kWindowOffset + ds.tilesize * ui.cur_y;
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *ui, float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 800, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int ts) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.width, h = st.height;
        int ink = print_mono_colour(dr.raw(), 0);

        print_line_width(dr.raw(), ts / (st.wrapping ? 128 : 12));
        dr.rect_outline(kWindowOffset, kWindowOffset, ts * w, ts * h, ink);

        print_line_width(dr.raw(), ts / 128);
        for (int x = 1; x < w; ++x)
            dr.line(kWindowOffset + ts * x, kWindowOffset,
                    kWindowOffset + ts * x, kWindowOffset + ts * h, ink);
        for (int y = 1; y < h; ++y)
            dr.line(kWindowOffset, kWindowOffset + ts * y,
                    kWindowOffset + ts * w, kWindowOffset + ts * y, ink);

        for (int y = 0; y <= h; ++y) {
            for (int x = 0; x <= w; ++x) {
                int b = st.barrier(x % w, y % h);
                if (x < w && (b & U))
                    dr.rect(kWindowOffset + ts * x - ts / 24,
                            kWindowOffset + ts * y - ts / 24,
                            ts + (ts / 24) * 2, (ts / 24) * 2, ink);
                if (y < h && (b & L))
                    dr.rect(kWindowOffset + ts * x - ts / 24,
                            kWindowOffset + ts * y - ts / 24,
                            (ts / 24) * 2, ts + (ts / 24) * 2, ink);
            }
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int v = st.tile(x, y);
                bool locked = (v & LOCKED) != 0;
                v &= 0xF;

                int vx = v;
                while (vx != 0 && vx != 15 && vx != 1 && vx != 9 && vx != 13 && vx != 5)
                    vx = rot_a(vx);

                draw_diagram(dr, ts, x, y, true, vx, true, ink);
                draw_diagram(dr, ts, x, y, false, v, locked, ink);
            }
        }
    }
};

} // namespace puzzles::net_game

PUZZLES_REGISTER_GAME(net, puzzles::net_game::NetGame)
