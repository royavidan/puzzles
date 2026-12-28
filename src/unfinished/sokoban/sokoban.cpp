/*
 * sokoban.cpp: An implementation of the well-known Sokoban barrel-
 * pushing game.
 */

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace puzzles::sokoban_game {

constexpr int kPreferredTileSize = 32;
constexpr float kFlashLength = 0.3f;

/*
 * Various subsets of these constants are used during game generation,
 * game play, game IDs and the DrawState.
 */
constexpr unsigned char kInitial      = 'i'; // used only in game generation
constexpr unsigned char kSpace        = 's';
constexpr unsigned char kWall         = 'w';
constexpr unsigned char kPit          = 'p';
constexpr unsigned char kDeepPit      = 'd';
constexpr unsigned char kTarget       = 't';
constexpr unsigned char kBarrel       = 'b';
constexpr unsigned char kBarrelTarget = 'f'; // target is 'f'illed
constexpr unsigned char kPlayer       = 'u'; // yo'u'; used in game IDs
constexpr unsigned char kPlayerTarget = 'v'; // v is to u as t is to s
constexpr unsigned char kInvalid      = '!'; // used in drawstate to force redraw

constexpr bool is_player(int c) noexcept {
    return c == kPlayer || c == kPlayerTarget;
}
constexpr bool is_barrel(int c) noexcept {
    return c == kBarrel || c == kBarrelTarget ||
           (c >= 'A' && c <= 'Z') || (c >= 1 && c <= 26);
}
constexpr bool is_on_target(int c) noexcept {
    return c == kTarget || c == kBarrelTarget ||
           c == kPlayerTarget || (c >= 1 && c <= 26);
}
constexpr unsigned char targetise(int b) noexcept {
    return static_cast<unsigned char>(b == kBarrel ? kBarrelTarget : b - ('A' - 1));
}
constexpr unsigned char detargetise(int b) noexcept {
    return static_cast<unsigned char>(b == kBarrelTarget ? kBarrel : b + ('A' - 1));
}
constexpr char barrel_label(int b) noexcept {
    return (b >= 'A' && b <= 'Z') ? static_cast<char>(b) :
           (b >= 1 && b <= 26) ? static_cast<char>(b + ('A' - 1)) : '\0';
}

constexpr int dx_of(int d) noexcept { return d == 0 ? -1 : d == 2 ? +1 : 0; }
constexpr int dy_of(int d) noexcept { return d == 1 ? -1 : d == 3 ? +1 : 0; }

enum Colour {
    COL_BACKGROUND,
    COL_TARGET,
    COL_PIT,
    COL_DEEP_PIT,
    COL_BARREL,
    COL_PLAYER,
    COL_TEXT,
    COL_GRID,
    COL_OUTLINE,
    COL_HIGHLIGHT,
    COL_LOWLIGHT,
    COL_WALL,
    NCOLOURS
};

struct Params : Cloneable<Params, GameParams> {
    int w = 12;
    int h = 10;

    Params() = default;
    Params(int w_, int h_) : w(w_), h(h_) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    Grid2D<unsigned char> grid;
    int px = -1;
    int py = -1;
    bool completed = false;
};

struct DrawState : GameDrawState {
    int w = 0;
    int h = 0;
    int tilesize = 0;
    bool started = false;
    Grid2D<unsigned short> grid;

    int border() const noexcept { return tilesize; }
    int highlight_w() const noexcept { return tilesize / 10; }
    int coord(int c) const noexcept { return c * tilesize + border(); }
    int from_coord(int c) const noexcept { return (c - border() + tilesize) / tilesize - 1; }
};

namespace {

constexpr std::array<std::pair<int, int>, 3> kPresets = {{
    {12, 10},
    {16, 12},
    {20, 16},
}};

void sokoban_generate(int w, int h, Grid2D<unsigned char> &grid, int moves,
                      bool nethack, Random rs) {
    struct Pull {
        int ox, oy, nx, ny, score;
    };

    std::vector<Pull> pulls;
    pulls.reserve(static_cast<std::size_t>(w) * h * 4);
    std::vector<int> dist(static_cast<std::size_t>(w) * h);
    std::vector<int> prev(static_cast<std::size_t>(w) * h);
    std::vector<int> heap(static_cast<std::size_t>(w) * h);

    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            grid(x, y) = (x == 0 || y == 0 || x == w - 1 || y == h - 1) ? kWall : kInitial;
    if (nethack)
        grid[1] = kDeepPit;

    int start = static_cast<int>(rs.upto(static_cast<unsigned long>((w - 2) * (h - 2))));
    int px = 1 + start % (w - 2);
    int py = 1 + start / (w - 2);
    grid(px, py) = kSpace;

    while (moves-- >= 0) {
        pulls.clear();
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                for (int d = 0; d < 4; ++d) {
                    int dx = dx_of(d);
                    int dy = dy_of(d);
                    int nx = x + dx, ny = y + dy;
                    int npx = nx + dx, npy = ny + dy;
                    int score = 0;

                    if (npx < 0 || npx >= w || npy < 0 || npy >= h)
                        continue;

                    switch (grid(x, y)) {
                        case kBarrel:
                        case kBarrelTarget:
                            break;
                        case kInitial:
                            if (nethack) continue;
                            score += 10;
                            break;
                        case kDeepPit:
                            if (!nethack) continue;
                            break;
                        default:
                            continue;
                    }

                    switch (grid(nx, ny)) {
                        case kSpace:
                        case kTarget:
                            break;
                        case kInitial:
                            score += 3;
                            break;
                        default:
                            continue;
                    }

                    switch (grid(npx, npy)) {
                        case kSpace:
                        case kTarget:
                            break;
                        case kInitial:
                            score += 3;
                            break;
                        default:
                            continue;
                    }

                    pulls.push_back({x, y, nx, ny, score});
                }
            }
        }

        if (pulls.empty())
            break;

        std::fill(dist.begin(), dist.end(), -1);
        std::fill(prev.begin(), prev.end(), -1);

        heap[0] = py * w + px;
        int heapsize = 1;
        dist[py * w + px] = 0;

        while (heapsize > 0) {
            int y = heap[0] / w;
            int x = heap[0] % w;

            --heapsize;
            heap[0] = heap[heapsize];

            int i = 0;
            while (true) {
                int lc = 2 * i + 1;
                int rc = 2 * i + 2;
                if (lc >= heapsize)
                    break;
                if (rc >= heapsize) {
                    if (dist[heap[i]] > dist[heap[lc]])
                        std::swap(heap[i], heap[lc]);
                    break;
                }
                if (dist[heap[i]] > dist[heap[lc]] || dist[heap[i]] > dist[heap[rc]]) {
                    if (dist[heap[lc]] > dist[heap[rc]]) {
                        std::swap(heap[i], heap[rc]);
                        i = rc;
                    } else {
                        std::swap(heap[i], heap[lc]);
                        i = lc;
                    }
                } else {
                    break;
                }
            }

            for (int d = 0; d < 4; ++d) {
                int nx = x + dx_of(d);
                int ny = y + dy_of(d);
                if (nx < 0 || nx >= w || ny < 0 || ny >= h)
                    continue;
                unsigned char cell = grid(nx, ny);
                if (cell != kSpace && cell != kTarget && cell != kInitial)
                    continue;
                int nidx = ny * w + nx;
                if (dist[nidx] == -1) {
                    dist[nidx] = dist[y * w + x] + (cell == kInitial ? 1 : 0);
                    prev[nidx] = y * w + x;

                    int hi = heapsize;
                    heap[heapsize++] = nidx;
                    while (hi > 0) {
                        int p = (hi - 1) / 2;
                        if (dist[heap[p]] > dist[heap[hi]]) {
                            std::swap(heap[p], heap[hi]);
                            hi = p;
                        } else {
                            break;
                        }
                    }
                }
            }
        }

        std::size_t out = 0;
        for (std::size_t i = 0; i < pulls.size(); ++i) {
            int nx = pulls[i].nx, ny = pulls[i].ny;
            if (dist[ny * w + nx] < 0)
                continue;
            if (prev[ny * w + nx] == pulls[i].oy * w + pulls[i].ox)
                continue;
            pulls[out] = pulls[i];
            pulls[out].score += dist[ny * w + nx] * 3;
            ++out;
        }
        pulls.resize(out);

        if (pulls.empty())
            break;

        const Pull &chosen = pulls[rs.upto(static_cast<unsigned long>(pulls.size()))];

        int cx = chosen.nx;
        int cy = chosen.ny;
        while (prev[cy * w + cx] >= 0) {
            if (grid(cx, cy) == kInitial)
                grid(cx, cy) = kSpace;
            int p = prev[cy * w + cx];
            cy = p / w;
            cx = p % w;
        }
        px = 2 * chosen.nx - chosen.ox;
        py = 2 * chosen.ny - chosen.oy;
        if (grid(px, py) == kInitial)
            grid(px, py) = kSpace;
        if (grid(chosen.nx, chosen.ny) == kTarget)
            grid(chosen.nx, chosen.ny) = kBarrelTarget;
        else
            grid(chosen.nx, chosen.ny) = kBarrel;
        if (grid(chosen.ox, chosen.oy) == kBarrel)
            grid(chosen.ox, chosen.oy) = kSpace;
        else if (grid(chosen.ox, chosen.oy) != kDeepPit)
            grid(chosen.ox, chosen.oy) = kTarget;
    }

    grid(px, py) = (grid(px, py) == kTarget) ? kPlayerTarget : kPlayer;
}

/*
 * Returns -1 for an illegal move, 0 for a movement, and 1 for a push.
 */
int move_type(const State &st, int dx, int dy) {
    assert(dx >= -1 && dx <= +1);
    assert(dy >= -1 && dy <= +1);
    assert(dx || dy);

    int nx = st.px + dx;
    int ny = st.py + dy;
    if (!st.grid.in_bounds(nx, ny))
        return -1;

    unsigned char target = st.grid(nx, ny);
    if (target == kWall || target == kPit || target == kDeepPit)
        return -1;

    if (is_barrel(target)) {
        if (dy && dx)
            return -1;
        int nbx = nx + dx;
        int nby = ny + dy;
        if (!st.grid.in_bounds(nbx, nby))
            return -1;

        unsigned char behind = st.grid(nbx, nby);
        if (behind == kSpace || behind == kTarget ||
            behind == kPit || behind == kDeepPit)
            return 1;
        return -1;
    }

    if (dx && dy &&
        st.grid(st.px, st.py + dy) != kSpace &&
        st.grid(st.px, st.py + dy) != kTarget &&
        st.grid(st.px + dx, st.py) != kSpace &&
        st.grid(st.px + dx, st.py) != kTarget)
        return -1;

    return 0;
}

void draw_tile(Drawing dr, const DrawState &ds, int x, int y, int v) {
    int tx = ds.coord(x), ty = ds.coord(y);
    int ts = ds.tilesize;
    int hw = ds.highlight_w();
    int bg = (v & 0x100) ? COL_HIGHLIGHT : COL_BACKGROUND;
    v &= 0xFF;

    {
        auto guard = dr.scoped_clip(tx + 1, ty + 1, ts - 1, ts - 1);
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
        } else if (v == kPit) {
            dr.circle(tx + ts / 2, ty + ts / 2, ts * 3 / 7, COL_PIT, COL_OUTLINE);
        } else if (v == kDeepPit) {
            dr.circle(tx + ts / 2, ty + ts / 2, ts * 3 / 7, COL_DEEP_PIT, COL_OUTLINE);
        } else {
            if (is_on_target(v)) {
                dr.circle(tx + ts / 2, ty + ts / 2, ts * 3 / 7, COL_TARGET, COL_OUTLINE);
            }
            if (is_player(v)) {
                dr.circle(tx + ts / 2, ty + ts / 2, ts / 3, COL_PLAYER, COL_OUTLINE);
            } else if (is_barrel(v)) {
                dr.circle(tx + ts / 2, ty + ts / 2, ts / 3, COL_BARREL, COL_OUTLINE);
                char lbl = barrel_label(v);
                if (lbl) {
                    char str[2] = {lbl, '\0'};
                    dr.text(tx + ts / 2, ty + ts / 2, FONT_VARIABLE, ts / 2,
                            ALIGN_VCENTRE | ALIGN_HCENTRE, COL_TEXT, str);
                }
            }
        }
    }

    dr.update(tx, ty, ts, ts);
}

} // namespace

class SokobanGame final : public Game {
public:
    const char *name() const override { return "Sokoban"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool timing_state(const GameState &, GameUI *) const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(12, 10);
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
        std::string str(sv);
        const char *s = str.c_str();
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
        if (p.w < 4 || p.h < 4)
            return "Width and height must both be at least 4";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        Grid2D<unsigned char> grid(p.w, p.h);
        sokoban_generate(p.w, p.h, grid, p.w * p.h, false, rs);

        std::string desc;
        int prev = -1;
        int count = 0;
        std::size_t descpos = 0;

        for (int i = 0; i < grid.size(); ++i) {
            char j = '?';
            switch (grid[i]) {
                case kInitial:      j = 'w'; break;
                case kSpace:        j = 's'; break;
                case kWall:         j = 'w'; break;
                case kTarget:       j = 't'; break;
                case kBarrel:       j = 'b'; break;
                case kBarrelTarget: j = 'f'; break;
                case kDeepPit:      j = 'd'; break;
                case kPlayer:       j = 'u'; break;
                case kPlayerTarget: j = 'v'; break;
                default:            j = '?'; break;
            }
            assert(j != '?');
            if (j != prev) {
                desc.push_back(j);
                descpos = desc.size();
                prev = j;
                count = 1;
            } else {
                ++count;
                desc.resize(descpos);
                desc += std::to_string(count);
            }
        }
        return desc;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc_sv) const override {
        const auto &p = static_cast<const Params &>(gp);
        int area = 0;
        int nplayers = 0;

        std::string dstr(desc_sv);
        const char *desc = dstr.c_str();

        while (*desc) {
            unsigned char c = static_cast<unsigned char>(*desc++);
            int n = 1;
            if (*desc && std::isdigit(static_cast<unsigned char>(*desc))) {
                n = std::atoi(desc);
                while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
            }

            area += n;
            if (c == kPlayer || c == kPlayerTarget)
                nplayers += n;
            else if (c == kInitial || c == kSpace || c == kWall || c == kTarget ||
                     c == kPit || c == kDeepPit || is_barrel(c)) {
                /* ok */
            } else {
                return "Invalid character in game description";
            }
        }

        if (area > p.w * p.h)
            return "Too much data in game description";
        if (area < p.w * p.h)
            return "Too little data in game description";
        if (nplayers < 1)
            return "No starting player position specified";
        if (nplayers > 1)
            return "More than one starting player position specified";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc_sv) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto st = std::make_unique<State>();
        st->w = p.w;
        st->h = p.h;
        st->grid.resize(p.w, p.h);

        std::string dstr(desc_sv);
        const char *desc = dstr.c_str();
        int i = 0;

        while (*desc) {
            unsigned char c = static_cast<unsigned char>(*desc++);
            int n = 1;
            if (*desc && std::isdigit(static_cast<unsigned char>(*desc))) {
                n = std::atoi(desc);
                while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
            }

            if (c == kPlayer || c == kPlayerTarget) {
                st->py = i / p.w;
                st->px = i % p.w;
                c = is_on_target(c) ? kTarget : kSpace;
            }

            while (n-- > 0)
                st->grid[i++] = c;
        }

        assert(i == p.w * p.h);
        assert(st->px != -1 && st->py != -1);
        return st;
    }

    MoveResult interpret_move(const GameState &gs, GameUI *,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        const auto &ds = static_cast<const DrawState &>(gds);
        int dx = 0, dy = 0;

        if (button == CURSOR_UP || button == (MOD_NUM_KEYPAD | '8'))
            dy = -1;
        else if (button == CURSOR_DOWN || button == (MOD_NUM_KEYPAD | '2'))
            dy = +1;
        else if (button == CURSOR_LEFT || button == (MOD_NUM_KEYPAD | '4'))
            dx = -1;
        else if (button == CURSOR_RIGHT || button == (MOD_NUM_KEYPAD | '6'))
            dx = +1;
        else if (button == (MOD_NUM_KEYPAD | '7'))
            dx = -1, dy = -1;
        else if (button == (MOD_NUM_KEYPAD | '9'))
            dx = +1, dy = -1;
        else if (button == (MOD_NUM_KEYPAD | '1'))
            dx = -1, dy = +1;
        else if (button == (MOD_NUM_KEYPAD | '3'))
            dx = +1, dy = +1;
        else if (button == LEFT_BUTTON) {
            if (x < ds.coord(st.px))
                dx = -1;
            else if (x > ds.coord(st.px + 1))
                dx = +1;
            if (y < ds.coord(st.py))
                dy = -1;
            else if (y > ds.coord(st.py + 1))
                dy = +1;
        } else {
            return MoveResult::none();
        }

        if (dx == 0 && dy == 0)
            return MoveResult::none();
        if (move_type(st, dx, dy) < 0)
            return MoveResult::none();

        char c = static_cast<char>('5' - 3 * dy + dx);
        return MoveResult::move(std::string(1, c));
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        if (move.size() != 1 || move[0] < '1' || move[0] == '5' || move[0] > '9')
            return nullptr;

        int m = move[0] - '0';
        int dx = (m + 2) % 3 - 1;
        int dy = 2 - (m + 2) / 3;
        int type = move_type(from, dx, dy);
        if (type < 0)
            return nullptr;

        auto ret = std::make_unique<State>(from);
        int nx = from.px + dx;
        int ny = from.py + dy;
        int nbx = nx + dx;
        int nby = ny + dy;

        if (type) {
            unsigned char b = ret->grid(nx, ny);
            if (is_on_target(b)) {
                ret->grid(nx, ny) = kTarget;
                b = detargetise(b);
            } else {
                ret->grid(nx, ny) = kSpace;
            }

            if (ret->grid(nbx, nby) == kPit)
                ret->grid(nbx, nby) = kSpace;
            else if (ret->grid(nbx, nby) == kDeepPit)
                /* the pit eats the barrel and remains there */;
            else if (ret->grid(nbx, nby) == kTarget)
                ret->grid(nbx, nby) = targetise(b);
            else
                ret->grid(nbx, nby) = b;
        }

        ret->px = nx;
        ret->py = ny;

        if (!ret->completed) {
            bool freebarrels = false;
            bool freetargets = false;
            for (int i = 0; i < ret->grid.size(); ++i) {
                unsigned char v = ret->grid[i];
                if (is_barrel(v) && !is_on_target(v))
                    freebarrels = true;
                if (v == kDeepPit || v == kPit || (!is_barrel(v) && is_on_target(v)))
                    freetargets = true;
            }
            if (!freebarrels || !freetargets)
                ret->completed = true;
        }

        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int border = tilesize;
        x = 2 * border + 1 + p.w * tilesize;
        y = 2 * border + 1 + p.h * tilesize;
    }

    void set_size(Drawing, GameDrawState &gds,
                  const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);

        ret[COL_OUTLINE] = {0.0f, 0.0f, 0.0f};
        ret[COL_PLAYER]  = {0.0f, 1.0f, 0.0f};
        ret[COL_BARREL]  = {0.6f, 0.3f, 0.0f};
        ret[COL_TARGET]  = ret[COL_LOWLIGHT];
        ret[COL_PIT]     = {ret[COL_LOWLIGHT].r / 2.0f,
                            ret[COL_LOWLIGHT].g / 2.0f,
                            ret[COL_LOWLIGHT].b / 2.0f};
        ret[COL_DEEP_PIT] = {0.0f, 0.0f, 0.0f};
        ret[COL_TEXT]     = {1.0f, 1.0f, 1.0f};
        ret[COL_GRID]     = ret[COL_LOWLIGHT];
        ret[COL_WALL]     = {
            (3.0f * ret[COL_BACKGROUND].r + ret[COL_HIGHLIGHT].r) / 4.0f,
            (3.0f * ret[COL_BACKGROUND].g + ret[COL_HIGHLIGHT].g) / 4.0f,
            (3.0f * ret[COL_BACKGROUND].b + ret[COL_HIGHLIGHT].b) / 4.0f,
        };
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = st.w;
        ds->h = st.h;
        ds->grid.resize(st.w, st.h, kInvalid);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);

        int flashtype = (flashtime > 0.0f &&
                         !(static_cast<int>(flashtime * 3.0f / kFlashLength) % 2))
                            ? 0x100 : 0;

        if (!ds.started) {
            for (int y = 0; y <= st.h; ++y)
                dr.line(ds.coord(0), ds.coord(y), ds.coord(st.w), ds.coord(y), COL_LOWLIGHT);
            for (int x = 0; x <= st.w; ++x)
                dr.line(ds.coord(x), ds.coord(0), ds.coord(x), ds.coord(st.h), COL_LOWLIGHT);
            ds.started = true;
        }

        for (int y = 0; y < st.h; ++y) {
            for (int x = 0; x < st.w; ++x) {
                int v = st.grid(x, y);
                if (y == st.py && x == st.px) {
                    if (v == kTarget)
                        v = kPlayerTarget;
                    else {
                        assert(v == kSpace);
                        v = kPlayer;
                    }
                }
                v |= flashtype;
                if (ds.grid(x, y) != v) {
                    draw_tile(dr, ds, x, y, v);
                    ds.grid(x, y) = static_cast<unsigned short>(v);
                }
            }
        }
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed)
            return kFlashLength;
        return 0.0f;
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }
};

} // namespace puzzles::sokoban_game

PUZZLES_REGISTER_GAME(sokoban, puzzles::sokoban_game::SokobanGame)
