/*
 * flip.cpp: Puzzle involving lighting up all the squares on a grid,
 * where each click toggles an overlapping set of lights.
 */

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"
#include "tree234.h"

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

namespace puzzles::flip_game {

enum Colour {
    COL_BACKGROUND,
    COL_WRONG,
    COL_RIGHT,
    COL_GRID,
    COL_DIAG,
    COL_HINT,
    COL_CURSOR,
    NCOLOURS
};

enum MatrixType { CROSSES = 0, RANDOM = 1 };

constexpr int kPreferredTileSize = 48;
constexpr float kAnimTime = 0.25f;
constexpr float kFlashFrame = 0.07f;

struct Params : Cloneable<Params, GameParams> {
    int w = 5;
    int h = 5;
    int matrix_type = CROSSES;

    Params() = default;
    Params(int w_, int h_, int mt_) : w(w_), h(h_), matrix_type(mt_) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int moves = 0;
    bool completed = false;
    bool cheated = false;
    bool hints_active = false;
    Grid2D<unsigned char> grid;
    std::shared_ptr<const std::vector<unsigned char>> matrix;
};

struct UI : GameUI {
    int cx = 0;
    int cy = 0;
    bool cdraw = false;
};

struct DrawState : GameDrawState {
    int w = 0;
    int h = 0;
    bool started = false;
    Grid2D<unsigned char> tiles;
    int tilesize = 0;

    int border() const noexcept { return tilesize / 2; }
    int coord(int c) const noexcept { return c * tilesize + border(); }
    int from_coord(int c) const noexcept { return (c - border() + tilesize) / tilesize - 1; }
};

namespace {

std::string encode_bitmap(const std::vector<unsigned char> &bmp) {
    int len = static_cast<int>(bmp.size());
    int slen = (len + 3) / 4;
    std::string ret(static_cast<std::size_t>(slen), '0');
    for (int i = 0; i < slen; ++i) {
        int v = 0;
        for (int j = 0; j < 4; ++j)
            if (i * 4 + j < len && bmp[static_cast<std::size_t>(i * 4 + j)])
                v |= 8 >> j;
        ret[static_cast<std::size_t>(i)] = "0123456789abcdef"[v];
    }
    return ret;
}

void decode_bitmap(unsigned char *bmp, int len, std::string_view hex) {
    int slen = (len + 3) / 4;
    for (int i = 0; i < slen; ++i) {
        char c = (static_cast<std::size_t>(i) < hex.size()) ? hex[static_cast<std::size_t>(i)] : '0';
        int v = 0;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        for (int j = 0; j < 4; ++j) {
            if (i * 4 + j < len)
                bmp[i * 4 + j] = (v & (8 >> j)) ? 1 : 0;
        }
    }
}

struct Sq {
    int cx, cy;
    int x, y;
    int coverage;
    int ominosize;
};

int cmp_fields(int a, int b) { return (a < b) ? -1 : (a > b ? 1 : 0); }

int sqcmp_pick(void *av, void *bv) {
    auto *a = static_cast<Sq *>(av), *b = static_cast<Sq *>(bv);
    for (int d : {cmp_fields(a->coverage, b->coverage), cmp_fields(a->ominosize, b->ominosize),
                  cmp_fields(a->cy, b->cy), cmp_fields(a->cx, b->cx),
                  cmp_fields(a->y, b->y), cmp_fields(a->x, b->x)})
        if (d != 0) return d;
    return 0;
}

int sqcmp_cov(void *av, void *bv) {
    auto *a = static_cast<Sq *>(av), *b = static_cast<Sq *>(bv);
    for (int d : {cmp_fields(a->coverage, b->coverage), cmp_fields(a->y, b->y),
                  cmp_fields(a->x, b->x), cmp_fields(a->ominosize, b->ominosize),
                  cmp_fields(a->cy, b->cy), cmp_fields(a->cx, b->cx)})
        if (d != 0) return d;
    return 0;
}

int sqcmp_osize(void *av, void *bv) {
    auto *a = static_cast<Sq *>(av), *b = static_cast<Sq *>(bv);
    for (int d : {cmp_fields(a->ominosize, b->ominosize), cmp_fields(a->cy, b->cy),
                  cmp_fields(a->cx, b->cx), cmp_fields(a->coverage, b->coverage),
                  cmp_fields(a->y, b->y), cmp_fields(a->x, b->x)})
        if (d != 0) return d;
    return 0;
}

struct TreeDeleter {
    void operator()(tree234 *t) const { if (t) freetree234(t); }
};
using UniqueTree = std::unique_ptr<tree234, TreeDeleter>;

void addsq(tree234 *t, int w, int h, int cx, int cy, int x, int y,
           const std::vector<unsigned char> &matrix) {
    int wh = w * h;
    if (x < 0 || x >= w || y < 0 || y >= h) return;
    if (std::abs(x - cx) > 1 || std::abs(y - cy) > 1) return;
    if (matrix[(cy * w + cx) * wh + y * w + x]) return;

    auto sq = std::make_unique<Sq>(Sq{cx, cy, x, y, 0, 0});
    for (int i = 0; i < wh; ++i) {
        if (matrix[i * wh + y * w + x]) sq->coverage++;
        if (matrix[(cy * w + cx) * wh + i]) sq->ominosize++;
    }
    if (add234(t, sq.get()) == sq.get())
        sq.release(); // owned by tree until removed
}

void addneighbours(tree234 *t, int w, int h, int cx, int cy, int x, int y,
                   const std::vector<unsigned char> &matrix) {
    addsq(t, w, h, cx, cy, x - 1, y, matrix);
    addsq(t, w, h, cx, cy, x + 1, y, matrix);
    addsq(t, w, h, cx, cy, x, y - 1, matrix);
    addsq(t, w, h, cx, cy, x, y + 1, matrix);
}

void rowxor(unsigned char *row1, const unsigned char *row2, int len) {
    for (int i = 0; i < len; ++i)
        row1[i] ^= row2[i];
}

void draw_tile(Drawing dr, const DrawState &ds, const State &state,
               int x, int y, int tile, bool anim, float animtime) {
    int w = ds.w, h = ds.h, wh = w * h;
    int ts = ds.tilesize;
    int bx = ds.coord(x), by = ds.coord(y);
    int dcol = (tile & 4) ? COL_CURSOR : COL_DIAG;

    {
        auto clip_guard = dr.scoped_clip(bx + 1, by + 1, ts - 1, ts - 1);

        dr.rect(bx + 1, by + 1, ts - 1, ts - 1,
                anim ? COL_BACKGROUND : (tile & 1) ? COL_WRONG : COL_RIGHT);
        if (anim) {
            int offset = static_cast<int>(static_cast<float>(ts) * animtime);
            std::array<int, 8> coords = {
                bx + ts, by,
                bx + offset, by + offset,
                bx, by + ts,
                bx + ts - offset, by + ts - offset
            };
            int colour = (tile & 1) ? COL_WRONG : COL_RIGHT;
            if (animtime < 0.5f)
                colour = COL_WRONG + COL_RIGHT - colour;
            dr.polygon(coords, colour, COL_GRID);
        }

        const auto &mat = *state.matrix;
        for (int i = 0; i < h; ++i) {
            for (int j = 0; j < w; ++j) {
                if (mat[(y * w + x) * wh + i * w + j]) {
                    int ox = j - x, oy = i - y;
                    int td = (ts / 16) ? (ts / 16) : 1;
                    int cx = (bx + ts / 2) + (2 * ox - 1) * td;
                    int cy = (by + ts / 2) + (2 * oy - 1) * td;
                    if (ox == 0 && oy == 0) {
                        dr.rect(cx, cy, 2 * td + 1, 2 * td + 1, dcol);
                    } else {
                        dr.line(cx, cy, cx + 2 * td, cy, dcol);
                        dr.line(cx, cy + 2 * td, cx + 2 * td, cy + 2 * td, dcol);
                        dr.line(cx, cy, cx, cy + 2 * td, dcol);
                        dr.line(cx + 2 * td, cy, cx + 2 * td, cy + 2 * td, dcol);
                    }
                }
            }
        }

        if (tile & 2) {
            int x1 = bx + ts / 20, x2 = bx + ts - ts / 20;
            int y1 = by + ts / 20, y2 = by + ts - ts / 20;
            for (int k = 0; k < 3; ++k) {
                dr.line(x1, y1, x2, y1, COL_HINT);
                dr.line(x1, y2, x2, y2, COL_HINT);
                dr.line(x1, y1, x1, y2, COL_HINT);
                dr.line(x2, y1, x2, y2, COL_HINT);
                ++x1; ++y1; --x2; --y2;
            }
        }
    }

    dr.update(bx + 1, by + 1, ts - 1, ts - 1);
}

} // namespace

class FlipGame final : public Game {
public:
    const char *name() const override { return "Flip"; }
    const char *winhelp_topic() const override { return "games.flip"; }
    const char *htmlhelp_topic() const override { return "flip"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool wants_statusbar() const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(5, 5, CROSSES);
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<std::tuple<int, int, int>, 6> kPresets = {{
            {3, 3, CROSSES}, {4, 4, CROSSES}, {5, 5, CROSSES},
            {3, 3, RANDOM},  {4, 4, RANDOM},  {5, 5, RANDOM},
        }};
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (auto [w, h, mt] : kPresets) {
            std::string title = std::to_string(w) + "x" + std::to_string(h) + " " +
                                (mt == CROSSES ? "Crosses" : "Random");
            out.push_back({std::move(title), std::make_unique<Params>(w, h, mt)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        const char *s = sv.data();
        const char *end = s + sv.size();
        ret.w = ret.h = std::atoi(s);
        while (s < end && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        if (s < end && *s == 'x') {
            ++s;
            ret.h = std::atoi(s);
            while (s < end && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        }
        if (s < end && *s == 'r') ret.matrix_type = RANDOM;
        else if (s < end && *s == 'c') ret.matrix_type = CROSSES;
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string s = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (full) s += (p.matrix_type == CROSSES ? 'c' : 'r');
        return s;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::choices("Shape type", ":Crosses:Random", p.matrix_type),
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
        if (p.w <= 0 || p.h <= 0)
            return "Width and height must both be greater than zero";
        if (p.w > (INT_MAX - 3) / p.h)
            return "Width times height must not be unreasonably large";
        int wh = p.w * p.h;
        if (wh > (INT_MAX - 3) / wh)
            return "Width times height is too large";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.w, h = params.h, wh = w * h;
        std::vector<unsigned char> matrix(static_cast<std::size_t>(wh * wh), 0);
        std::vector<unsigned char> grid(static_cast<std::size_t>(wh), 0);

        if (params.matrix_type == CROSSES) {
            for (int i = 0; i < wh; ++i) {
                int ix = i % w, iy = i / w;
                for (int j = 0; j < wh; ++j) {
                    int jx = j % w, jy = j / w;
                    matrix[i * wh + j] = (std::abs(jx - ix) + std::abs(jy - iy) <= 1) ? 1 : 0;
                }
            }
        } else {
            while (true) {
                UniqueTree pick(newtree234(sqcmp_pick));
                UniqueTree cov(newtree234(sqcmp_cov));
                UniqueTree osize(newtree234(sqcmp_osize));

                std::fill(matrix.begin(), matrix.end(), 0);
                for (int i = 0; i < wh; ++i)
                    matrix[i * wh + i] = 1;

                for (int i = 0; i < wh; ++i) {
                    int ix = i % w, iy = i / w;
                    addneighbours(pick.get(), w, h, ix, iy, ix, iy, matrix);
                    addneighbours(cov.get(), w, h, ix, iy, ix, iy, matrix);
                    addneighbours(osize.get(), w, h, ix, iy, ix, iy, matrix);
                }

                int limit = 4 * wh - 2 * (w + h);
                while (limit-- > 0) {
                    auto *sq = static_cast<Sq *>(index234(pick.get(), 0));
                    Sq sqlocal = *sq;
                    sqlocal.cx = sqlocal.cy = sqlocal.x = sqlocal.y = wh;
                    int k = 0;
                    sq = static_cast<Sq *>(findrelpos234(pick.get(), &sqlocal, nullptr, REL234_LT, &k));
                    assert(sq != nullptr);

                    k = static_cast<int>(rs.upto(static_cast<unsigned long>(k + 1)));
                    std::unique_ptr<Sq> picked(static_cast<Sq *>(delpos234(pick.get(), k)));
                    del234(cov.get(), picked.get());
                    del234(osize.get(), picked.get());

                    matrix[(picked->cy * w + picked->cx) * wh + (picked->y * w + picked->x)] = 1;

                    sqlocal = *picked;
                    sqlocal.cx = sqlocal.cy = sqlocal.ominosize = -1;
                    Sq *sq2 = nullptr;
                    while ((sq2 = static_cast<Sq *>(findrel234(cov.get(), &sqlocal, nullptr, REL234_GT))) != nullptr &&
                           sq2->coverage == picked->coverage &&
                           sq2->x == picked->x && sq2->y == picked->y) {
                        del234(pick.get(), sq2);
                        del234(cov.get(), sq2);
                        del234(osize.get(), sq2);
                        sq2->coverage++;
                        add234(pick.get(), sq2);
                        add234(cov.get(), sq2);
                        add234(osize.get(), sq2);
                    }

                    sqlocal = *picked;
                    sqlocal.x = sqlocal.y = sqlocal.coverage = -1;
                    while ((sq2 = static_cast<Sq *>(findrel234(osize.get(), &sqlocal, nullptr, REL234_GT))) != nullptr &&
                           sq2->ominosize == picked->ominosize &&
                           sq2->cx == picked->cx && sq2->cy == picked->cy) {
                        del234(pick.get(), sq2);
                        del234(cov.get(), sq2);
                        del234(osize.get(), sq2);
                        sq2->ominosize++;
                        add234(pick.get(), sq2);
                        add234(cov.get(), sq2);
                        add234(osize.get(), sq2);
                    }

                    addneighbours(pick.get(), w, h, picked->cx, picked->cy, picked->x, picked->y, matrix);
                    addneighbours(cov.get(), w, h, picked->cx, picked->cy, picked->x, picked->y, matrix);
                    addneighbours(osize.get(), w, h, picked->cx, picked->cy, picked->x, picked->y, matrix);
                }

                while (auto *rem = static_cast<Sq *>(delpos234(pick.get(), 0)))
                    delete rem;

                bool duplicate_row = false;
                for (int i = 0; i < wh && !duplicate_row; ++i)
                    for (int j = 0; j < wh; ++j)
                        if (i != j && std::memcmp(&matrix[i * wh], &matrix[j * wh], wh) == 0) {
                            duplicate_row = true;
                            break;
                        }
                if (!duplicate_row) break;
            }
        }

        while (true) {
            std::fill(grid.begin(), grid.end(), 0);
            for (int i = 0; i < wh; ++i) {
                if (rs.upto(2)) {
                    for (int j = 0; j < wh; ++j)
                        grid[j] ^= matrix[i * wh + j];
                }
            }
            if (std::any_of(grid.begin(), grid.end(), [](unsigned char v) { return v != 0; }))
                break;
        }

        return encode_bitmap(matrix) + "," + encode_bitmap(grid);
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int wh = p.w * p.h;
        int mlen = (wh * wh + 3) / 4, glen = (wh + 3) / 4;
        auto is_hex = [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        };
        int i = 0;
        while (static_cast<std::size_t>(i) < desc.size() && is_hex(desc[i])) ++i;
        if (i != mlen) return "Matrix description is wrong length";
        if (static_cast<std::size_t>(mlen) >= desc.size() || desc[mlen] != ',')
            return "Expected comma after matrix description";
        int j = 0;
        while (static_cast<std::size_t>(mlen + 1 + j) < desc.size() && is_hex(desc[mlen + 1 + j])) ++j;
        if (j != glen) return "Grid description is wrong length";
        if (static_cast<std::size_t>(mlen + 1 + glen) != desc.size())
            return "Unexpected data after grid description";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h, wh = w * h;
        int mlen = (wh * wh + 3) / 4;

        auto st = std::make_unique<State>();
        st->w = w;
        st->h = h;
        auto mat = std::make_shared<std::vector<unsigned char>>(static_cast<std::size_t>(wh * wh), 0);
        decode_bitmap(mat->data(), wh * wh, desc.substr(0, mlen));
        st->matrix = std::move(mat);
        st->grid.resize(w, h, 0);
        decode_bitmap(st->grid.data(), wh, desc.substr(mlen + 1));
        return st;
    }

    std::optional<std::string> solve(const GameState &, const GameState &curr_gs,
                                     const char *, const char **error) const override {
        const auto &curr = static_cast<const State &>(curr_gs);
        int wh = curr.w * curr.h;
        const auto &mat = *curr.matrix;

        std::vector<unsigned char> equations(static_cast<std::size_t>((wh + 1) * wh), 0);
        for (int i = 0; i < wh; ++i) {
            for (int j = 0; j < wh; ++j)
                equations[i * (wh + 1) + j] = mat[j * wh + i];
            equations[i * (wh + 1) + wh] = curr.grid[i] & 1;
        }

        int rowsdone = 0, colsdone = 0;
        std::vector<int> und;
        do {
            int i, j = -1;
            for (i = colsdone; i < wh; ++i) {
                for (j = rowsdone; j < wh; ++j)
                    if (equations[j * (wh + 1) + i]) break;
                if (j < wh) break;
                und.push_back(i);
            }
            if (i == wh) {
                for (j = rowsdone; j < wh; ++j) {
                    if (equations[j * (wh + 1) + wh]) {
                        *error = "No solution exists for this position";
                        return std::nullopt;
                    }
                }
                break;
            }
            assert(j != -1);
            if (j > rowsdone)
                rowxor(&equations[rowsdone * (wh + 1)], &equations[j * (wh + 1)], wh + 1);
            for (j = rowsdone + 1; j < wh; ++j)
                if (equations[j * (wh + 1) + i])
                    rowxor(&equations[j * (wh + 1)], &equations[rowsdone * (wh + 1)], wh + 1);
            ++rowsdone;
            colsdone = i + 1;
        } while (rowsdone < wh);

        std::vector<unsigned char> solution(static_cast<std::size_t>(wh), 0);
        std::vector<unsigned char> shortest(static_cast<std::size_t>(wh), 0);
        int bestlen = wh + 1;

        while (true) {
            for (int j = rowsdone; j-- > 0;) {
                int i = 0;
                while (i < wh && !equations[j * (wh + 1) + i]) ++i;
                assert(i < wh);
                int v = equations[j * (wh + 1) + wh];
                for (int k = i + 1; k < wh; ++k)
                    if (equations[j * (wh + 1) + k])
                        v ^= solution[k];
                solution[i] = static_cast<unsigned char>(v);
            }

            int len = static_cast<int>(std::count_if(solution.begin(), solution.end(),
                                                     [](unsigned char v) { return v != 0; }));
            if (len < bestlen) {
                bestlen = len;
                shortest = solution;
            }

            std::size_t u = 0;
            for (; u < und.size(); ++u) {
                solution[und[u]] = !solution[und[u]];
                if (solution[und[u]]) break;
            }
            if (u == und.size()) break;
        }

        std::string ret;
        ret.reserve(static_cast<std::size_t>(wh + 1));
        ret.push_back('S');
        for (int i = 0; i < wh; ++i)
            ret.push_back(shortest[i] ? '1' : '0');
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.w, h = st.h, wh = w * h;
        int cw = 4, ch = 4, gw = w * cw + 2, gh = h * ch + 1, len = gw * gh;
        std::string board(static_cast<std::size_t>(len), ' ');
        const auto &mat = *st.matrix;

        for (int r = 0; r < h; ++r) {
            for (int c = 0; c < w; ++c) {
                int cell = r * ch * gw + c * cw;
                int center = cell + (ch / 2) * gw + cw / 2;
                char flip = (st.grid(c, r) & 1) ? '#' : '.';
                for (int dy = -1 + (r == 0); dy <= 1 - (r == h - 1); ++dy)
                    for (int dx = -1 + (c == 0); dx <= 1 - (c == w - 1); ++dx)
                        if (mat[(r * w + c) * wh + ((r + dy) * w + c + dx)])
                            board[center + dy * gw + dx] = flip;
                board[cell] = '+';
                for (int dx = 1; dx < cw; ++dx) board[cell + dx] = '-';
                for (int dy = 1; dy < ch; ++dy) board[cell + dy * gw] = '|';
            }
            board[r * ch * gw + gw - 2] = '+';
            board[r * ch * gw + gw - 1] = '\n';
            for (int dy = 1; dy < ch; ++dy) {
                board[r * ch * gw + gw - 2 + dy * gw] = '|';
                board[r * ch * gw + gw - 1 + dy * gw] = '\n';
            }
        }
        std::fill(board.begin() + (len - gw), board.begin() + (len - 2), '-');
        for (int c = 0; c <= w; ++c) board[len - gw + cw * c] = '+';
        board[len - 1] = '\n';
        return board;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cdraw = getenv_bool("PUZZLES_SHOW_CURSOR", false) != 0;
        return ui;
    }

    const char *current_key_label(const GameUI &, const GameState &, int button) const override {
        return IS_CURSOR_SELECT(button) ? "Flip" : "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int w = st.w, h = st.h, wh = w * h;

        if (button == LEFT_BUTTON || IS_CURSOR_SELECT(button)) {
            int tx, ty;
            if (button == LEFT_BUTTON) {
                tx = ds.from_coord(x);
                ty = ds.from_coord(y);
                ui.cdraw = false;
            } else {
                tx = ui.cx;
                ty = ui.cy;
                ui.cdraw = true;
            }
            if (tx >= 0 && tx < w && ty >= 0 && ty < h) {
                int i = ty * w + tx;
                const auto &mat = *st.matrix;
                bool makemove = std::any_of(mat.begin() + i * wh, mat.begin() + (i + 1) * wh,
                                            [](unsigned char v) { return v != 0; });
                if (makemove)
                    return MoveResult::move("M" + std::to_string(tx) + "," + std::to_string(ty));
                return MoveResult::no_effect();
            }
            return MoveResult::ui_update();
        }
        if (IS_CURSOR_MOVE(button)) {
            char *r = move_cursor(button, &ui.cx, &ui.cy, w, h, false, &ui.cdraw);
            if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
            if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
            return MoveResult::unused();
        }
        return MoveResult::unused();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        int w = from.w, h = from.h, wh = w * h;

        if (!move.empty() && move[0] == 'S' && static_cast<int>(move.size()) == wh + 1) {
            auto ret = std::make_unique<State>(from);
            ret->hints_active = true;
            ret->cheated = true;
            for (int i = 0; i < wh; ++i) {
                ret->grid[i] &= static_cast<unsigned char>(~2);
                if (move[i + 1] != '0') ret->grid[i] |= 2;
            }
            return ret;
        }
        int x = 0, y = 0;
        std::string mstr(move);
        if (!mstr.empty() && mstr[0] == 'M' &&
            std::sscanf(mstr.c_str() + 1, "%d,%d", &x, &y) == 2 &&
            x >= 0 && x < w && y >= 0 && y < h) {
            auto ret = std::make_unique<State>(from);
            if (!ret->completed) ret->moves++;
            int i = y * w + x;
            const auto &mat = *ret->matrix;
            bool done = true;
            for (int j = 0; j < wh; ++j) {
                ret->grid[j] ^= mat[i * wh + j];
                if (ret->grid[j] & 1) done = false;
            }
            ret->grid[i] ^= 2;
            if (done) {
                ret->completed = true;
                ret->hints_active = false;
            }
            return ret;
        }
        return nullptr;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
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
        float bg[3];
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_WRONG]      = {bg[0] / 3.0f, bg[1] / 3.0f, bg[2] / 3.0f};
        ret[COL_RIGHT]      = {1.0f, 1.0f, 1.0f};
        ret[COL_GRID]       = {bg[0] / 1.5f, bg[1] / 1.5f, bg[2] / 1.5f};
        ret[COL_DIAG]       = ret[COL_GRID];
        ret[COL_HINT]       = {1.0f, 0.0f, 0.0f};
        ret[COL_CURSOR]     = {0.8f, 0.0f, 0.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = st.w;
        ds->h = st.h;
        ds->tiles.resize(st.w, st.h, 255);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *old_gs, const GameState &new_gs,
                int, const GameUI *gui,
                float animtime, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);
        const auto *oldst = static_cast<const State *>(old_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = ds.w, h = ds.h, wh = w * h;

        if (!ds.started) {
            int b = ds.border(), ts = ds.tilesize;
            for (int i = 0; i <= w; ++i)
                dr.line(i * ts + b, b, i * ts + b, h * ts + b, COL_GRID);
            for (int i = 0; i <= h; ++i)
                dr.line(b, i * ts + b, w * ts + b, i * ts + b, COL_GRID);
            dr.update(0, 0, ts * w + 2 * b, ts * h + 2 * b);
            ds.started = true;
        }

        int flashframe = flashtime ? static_cast<int>(flashtime / kFlashFrame) : -1;
        animtime /= kAnimTime;

        for (int i = 0; i < wh; ++i) {
            int x = i % w, y = i / w;
            int v = st.grid[i];

            if (flashframe >= 0) {
                int fx = (w + 1) / 2 - std::min(x + 1, w - x);
                int fy = (h + 1) / 2 - std::min(y + 1, h - y);
                int fd = std::max(fx, fy);
                if (fd == flashframe) v |= 1;
                else if (fd == flashframe - 1) v &= ~1;
            }
            if (!st.hints_active) v &= ~2;
            if (ui.cdraw && ui.cx == x && ui.cy == y) v |= 4;

            unsigned char vv = (oldst && ((st.grid[i] ^ oldst->grid[i]) & ~2))
                                   ? 255
                                   : static_cast<unsigned char>(v);

            if (ds.tiles[i] == 255 || vv == 255 || ds.tiles[i] != vv) {
                draw_tile(dr, ds, st, x, y, v, vv == 255, animtime);
                ds.tiles[i] = vv;
            }
        }

        std::string status_str;
        if (st.completed)
            status_str = st.cheated ? "Auto-solved. " : "COMPLETED! ";
        else if (st.cheated)
            status_str = "Auto-solver used. ";
        status_str += "Moves: " + std::to_string(st.moves);
        dr.status_bar(status_str);
    }

    float anim_length(const GameState &, const GameState &, int, GameUI *) const override {
        return kAnimTime;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs, int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed)
            return kFlashFrame * (std::max((newst.w + 1) / 2, (newst.h + 1) / 2) + 1);
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cdraw) {
            *x = ds.coord(ui.cx);
            *y = ds.coord(ui.cy);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }
};

} // namespace puzzles::flip_game

PUZZLES_REGISTER_GAME(flip, puzzles::flip_game::FlipGame)
