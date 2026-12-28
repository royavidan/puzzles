/*
 * slide.cpp: Implementation of the block-sliding puzzle `Klotski'.
 */

#include "puzzles/dsf.hpp"
#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace puzzles::slide_game {

constexpr int kPreferredTileSize = 32;
constexpr float kFlashInterval = 0.10f;
constexpr float kFlashTime = 3.0f * kFlashInterval;

enum Colour {
    /*
     * Every base colour is directly followed by its highlight colour and
     * then its lowlight colour. Do not break this, or draw_tile() will get
     * confused.
     */
    COL_BACKGROUND,
    COL_HIGHLIGHT,
    COL_LOWLIGHT,
    COL_DRAGGING,
    COL_DRAGGING_HIGHLIGHT,
    COL_DRAGGING_LOWLIGHT,
    COL_MAIN,
    COL_MAIN_HIGHLIGHT,
    COL_MAIN_LOWLIGHT,
    COL_MAIN_DRAGGING,
    COL_MAIN_DRAGGING_HIGHLIGHT,
    COL_MAIN_DRAGGING_LOWLIGHT,
    COL_TARGET,
    COL_TARGET_HIGHLIGHT,
    COL_TARGET_LOWLIGHT,
    NCOLOURS
};

/*
 * Board layout is an array of bytes. Each byte holds:
 *  - kAnchor: top-left-most square of some piece
 *  - kMainAnchor: anchor of the main piece
 *  - kEmpty: empty square
 *  - kWall: immovable wall
 *  - 1..kMaxDist: distance back to previous square of same block
 */
constexpr unsigned char kAnchor     = 255;
constexpr unsigned char kMainAnchor = 254;
constexpr unsigned char kEmpty      = 253;
constexpr unsigned char kWall       = 252;
constexpr unsigned char kMaxDist    = 251;
constexpr int kMaxWid = kMaxDist;

constexpr bool is_dist(unsigned char x) noexcept {
    return static_cast<unsigned char>(x - 1) <= kMaxDist - 1;
}
constexpr unsigned char dist_val(int x) noexcept {
    return static_cast<unsigned char>(x);
}
constexpr bool is_anchor(unsigned char x) noexcept {
    return x == kAnchor || x == kMainAnchor;
}
constexpr bool is_block(unsigned char x) noexcept {
    return is_anchor(x) || is_dist(x);
}

constexpr unsigned long BG_NORMAL      = 0x00000001UL;
constexpr unsigned long BG_TARGET      = 0x00000002UL;
constexpr unsigned long BG_FORCEFIELD  = 0x00000004UL;
constexpr unsigned long FLASH_LOW      = 0x00000008UL;
constexpr unsigned long FLASH_HIGH     = 0x00000010UL;
constexpr unsigned long FG_WALL        = 0x00000020UL;
constexpr unsigned long FG_MAIN        = 0x00000040UL;
constexpr unsigned long FG_NORMAL      = 0x00000080UL;
constexpr unsigned long FG_DRAGGING    = 0x00000100UL;
constexpr unsigned long FG_SHADOW      = 0x00000200UL;
constexpr unsigned long FG_SOLVEPIECE  = 0x00000400UL;
constexpr int FG_MAINPIECESH = 11;
constexpr int FG_SHADOWSH    = 19;

constexpr unsigned long PIECE_LBORDER  = 0x00000001UL;
constexpr unsigned long PIECE_TBORDER  = 0x00000002UL;
constexpr unsigned long PIECE_RBORDER  = 0x00000004UL;
constexpr unsigned long PIECE_BBORDER  = 0x00000008UL;
constexpr unsigned long PIECE_TLCORNER = 0x00000010UL;
constexpr unsigned long PIECE_TRCORNER = 0x00000020UL;
constexpr unsigned long PIECE_BLCORNER = 0x00000040UL;
constexpr unsigned long PIECE_BRCORNER = 0x00000080UL;
constexpr unsigned long PIECE_MASK     = 0x000000FFUL;

constexpr int TYPE_MASK   = 0xF000;
constexpr int COL_MASK    = 0x0FFF;
constexpr int TYPE_RECT   = 0x0000;
constexpr int TYPE_TLCIRC = 0x4000;
constexpr int TYPE_TRCIRC = 0x5000;
constexpr int TYPE_BLCIRC = 0x6000;
constexpr int TYPE_BRCIRC = 0x7000;

struct Params : Cloneable<Params, GameParams> {
    int w = 7;
    int h = 6;
    int maxmoves = 40;

    Params() = default;
    Params(int w_, int h_, int maxmoves_) : w(w_), h(h_), maxmoves(maxmoves_) {}
};

struct ImmutableState {
    std::vector<uint8_t> forcefield;
};

struct Solution {
    std::vector<int> moves; // pairs of (from, to)

    int nmoves() const noexcept { return static_cast<int>(moves.size() / 2); }
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    std::vector<unsigned char> board;
    int tx = 0;
    int ty = 0;
    int minmoves = -1;
    int lastmoved = -1;
    int lastmoved_pos = -1;
    int movecount = 0;
    int completed = -1;
    bool cheated = false;
    std::shared_ptr<const ImmutableState> imm;
    std::shared_ptr<const Solution> soln;
    int soln_index = -1;
};

struct UI : GameUI {
    bool dragging = false;
    int drag_anchor = -1;
    int drag_offset_x = -1;
    int drag_offset_y = -1;
    int drag_currpos = -1;
    std::vector<uint8_t> reachable;
    std::vector<int> bfs_queue;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    int w = 0;
    int h = 0;
    Grid2D<unsigned long> grid;

    int border() const noexcept { return tilesize / 2; }
    int coord(int c) const noexcept { return c * tilesize + border(); }
    int from_coord(int c) const noexcept { return (c - border() + tilesize) / tilesize - 1; }
    int border_width() const noexcept { return 1 + tilesize / 20; }
    int highlight_width() const noexcept { return 1 + tilesize / 16; }
};

namespace {

constexpr std::array<std::tuple<int, int, int>, 3> kPresets = {{
    {7, 6, 25},
    {7, 6, -1},
    {8, 6, -1},
}};

std::string board_text_format(int w, int h, const unsigned char *data,
                              const uint8_t *) {
    int wh = w * h;
    DisjointSet dsf(wh);
    for (int i = 0; i < wh; ++i)
        if (is_dist(data[i]))
            dsf.merge(i - data[i], i);

    auto dtype = [&](int idx) -> int {
        return is_block(data[idx]) ? dsf.canonify(idx) : static_cast<int>(data[idx]);
    };
    auto dchar = [&](int t) -> char {
        return t == kEmpty ? ' ' : t == kWall ? '#' :
               data[t] == kMainAnchor ? '*' : '%';
    };

    std::string ret;
    ret.reserve(static_cast<std::size_t>((w * 2 + 2) * (h * 2 + 1)));

    for (int y = 0; y < 2 * h + 1; ++y) {
        for (int x = 0; x < 2 * w + 1; ++x) {
            int i = (y / 2) * w + (x / 2);
            char v;

            if ((y % 2) && (x % 2)) {
                v = dchar(dtype(i));
            } else if ((y % 2) && !(x % 2)) {
                int j1 = (x > 0 ? dtype(i - 1) : -1);
                int j2 = (x < 2 * w ? dtype(i) : -1);
                v = (j1 != j2) ? '|' : dchar(j1);
            } else if (!(y % 2) && (x % 2)) {
                int j1 = (y > 0 ? dtype(i - w) : -1);
                int j2 = (y < 2 * h ? dtype(i) : -1);
                v = (j1 != j2) ? '-' : dchar(j1);
            } else {
                int j1 = (x > 0 && y > 0 ? dtype(i - w - 1) : -1);
                int j2 = (x > 0 && y < 2 * h ? dtype(i - 1) : -1);
                int j3 = (x < 2 * w && y > 0 ? dtype(i - w) : -1);
                int j4 = (x < 2 * w && y < 2 * h ? dtype(i) : -1);
                if (j1 == j2 && j2 == j3 && j3 == j4)
                    v = dchar(j1);
                else if (j1 == j2 && j3 == j4)
                    v = '|';
                else if (j1 == j3 && j2 == j4)
                    v = '-';
                else
                    v = '+';
            }
            ret.push_back(v);
        }
        ret.push_back('\n');
    }
    return ret;
}

/* ----------------------------------------------------------------------
 * Solver.
 */

struct BoardNode {
    std::vector<unsigned char> data;
    int dist = -1;
    int prev = -1;
};

struct VecHash {
    std::size_t operator()(const std::vector<unsigned char> &v) const noexcept {
        std::size_t h = 14695981039346656037ULL;
        for (unsigned char c : v) {
            h ^= c;
            h *= 1099511628211ULL;
        }
        return h;
    }
};

int solve_board(int w, int h, const unsigned char *board,
                const uint8_t *forcefield, int tx, int ty,
                int movelimit, std::vector<int> *moveout) {
    int wh = w * h;

    std::deque<BoardNode> nodes;
    std::unordered_set<std::vector<unsigned char>, VecHash> visited;

    {
        std::vector<unsigned char> init(board, board + wh);
        visited.insert(init);
        nodes.push_back({std::move(init), 0, -1});
    }

    std::vector<int> next(wh);
    std::vector<uint8_t> anchors(wh);
    std::vector<int> which(wh);
    std::vector<uint8_t> movereached(wh);
    std::vector<int> movequeue(wh);
    std::vector<unsigned char> cand(wh);

    int solved_idx = -1;
    int lastdist = -1;

    for (std::size_t qhead = 0; qhead < nodes.size(); ++qhead) {
        const BoardNode &cur = nodes[qhead];
        if (movelimit >= 0 && cur.dist >= movelimit) {
            solved_idx = -1;
            break;
        }
        if (cur.dist != lastdist)
            lastdist = cur.dist;

        /*
         * Find all the anchors and form a linked list of the squares within
         * each block.
         */
        for (int i = 0; i < wh; ++i) {
            next[i] = -1;
            anchors[i] = 0;
            which[i] = -1;
            if (is_anchor(cur.data[i])) {
                anchors[i] = 1;
                which[i] = i;
            } else if (is_dist(cur.data[i])) {
                int j = i - cur.data[i];
                next[j] = i;
                which[i] = which[j];
            }
        }

        /*
         * For each anchor, do an array-based BFS to find all the places we
         * can slide it to.
         */
        for (int i = 0; i < wh && solved_idx < 0; ++i) {
            if (!anchors[i])
                continue;

            int mqhead = 0, mqtail = 0;
            std::fill(movereached.begin(), movereached.end(), 0);
            movequeue[mqtail++] = i;

            while (mqhead < mqtail && solved_idx < 0) {
                int pos = movequeue[mqhead++];

                for (int dir = 0; dir < 4; ++dir) {
                    int dx = (dir == 0 ? -1 : dir == 1 ? +1 : 0);
                    int dy = (dir == 2 ? -1 : dir == 3 ? +1 : 0);
                    int offset = dy * w + dx;
                    int newpos = pos + offset;
                    int d = newpos - i;

                    int j = i;
                    for (; j >= 0; j = next[j]) {
                        int jy = (pos + j - i) / w + dy;
                        int jx = (pos + j - i) % w + dx;
                        if (jy >= 0 && jy < h && jx >= 0 && jx < w &&
                            (cur.data[j + d] == kEmpty || which[j + d] == i) &&
                            (cur.data[i] == kMainAnchor || !forcefield[j + d])) {
                            /* ok */
                        } else {
                            break;
                        }
                    }
                    if (j >= 0)
                        continue;

                    if (movereached[newpos])
                        continue;
                    movereached[newpos] = 1;
                    movequeue[mqtail++] = newpos;

                    cand = cur.data;
                    for (j = i; j >= 0; j = next[j])
                        cand[j] = kEmpty;
                    for (j = i; j >= 0; j = next[j])
                        cand[j + d] = cur.data[j];

                    auto [it, inserted] = visited.insert(cand);
                    if (inserted) {
                        int new_idx = static_cast<int>(nodes.size());
                        nodes.push_back({cand, cur.dist + 1, static_cast<int>(qhead)});
                        if (cand[ty * w + tx] == kMainAnchor) {
                            solved_idx = new_idx;
                            break;
                        }
                    }
                }
            }
        }
        if (solved_idx >= 0)
            break;
    }

    if (solved_idx >= 0) {
        int ret = nodes[solved_idx].dist;
        if (moveout) {
            moveout->resize(static_cast<std::size_t>(ret) * 2);
            int j = ret * 2;
            int idx = solved_idx;
            while (nodes[idx].prev >= 0) {
                int pidx = nodes[idx].prev;
                int from = -1, to = -1;
                for (int i = 0; i < wh; ++i) {
                    if (is_anchor(nodes[pidx].data[i]) && !is_anchor(nodes[idx].data[i])) {
                        assert(from == -1);
                        from = i;
                    } else if (!is_anchor(nodes[pidx].data[i]) && is_anchor(nodes[idx].data[i])) {
                        assert(to == -1);
                        to = i;
                    }
                }
                assert(from >= 0 && to >= 0);
                assert(j >= 2);
                (*moveout)[--j] = to;
                (*moveout)[--j] = from;
                idx = pidx;
            }
            assert(j == 0);
        }
        return ret;
    }

    if (moveout)
        moveout->clear();
    return -1;
}

/* ----------------------------------------------------------------------
 * Random board generation.
 */

void generate_board(int w, int h, int &rtx, int &rty, int &minmoves,
                    Random rs, std::vector<unsigned char> &rboard,
                    std::vector<uint8_t> &rforcefield, int movelimit) {
    int wh = w * h;
    std::vector<unsigned char> board(wh, kAnchor);
    std::vector<uint8_t> forcefield(wh, 0);
    std::vector<unsigned char> board2(wh);

    for (int i = 0; i < w; ++i)
        board[i] = board[i + w * (h - 1)] = kWall;
    for (int i = 0; i < h; ++i)
        board[i * w] = board[i * w + (w - 1)] = kWall;

    std::vector<uint8_t> tried_merge(static_cast<std::size_t>(wh) * wh, 0);
    DisjointSet dsf(wh);

    /*
     * Invent a main piece at one extreme.
     */
    board[w + 1] = kMainAnchor;
    board[w + 2] = dist_val(1);
    board[w * 2 + 1] = dist_val(w - 1);
    board[w * 2 + 2] = dist_val(1);

    /*
     * Invent a target position.
     */
    int tx = w - 2;
    int ty = h - 3;
    forcefield[ty * w + tx + 1] = 1;
    forcefield[(ty + 1) * w + tx + 1] = 1;
    board[ty * w + tx + 1] = board[(ty + 1) * w + tx + 1] = kEmpty;

    /*
     * Gradually remove singletons until the game becomes soluble.
     */
    int moves = 0;
    bool soluble = false;
    for (int j = w; j-- > 0 && !soluble;) {
        for (int i = h; i-- > 0 && !soluble;) {
            if (board[i * w + j] == kAnchor) {
                moves = solve_board(w, h, board.data(), forcefield.data(),
                                    tx, ty, movelimit, nullptr);
                if (moves >= 0) {
                    soluble = true;
                    break;
                }
                board[i * w + j] = kEmpty;
            }
        }
    }
    assert(soluble);

    /*
     * Make a list of all the inter-block edges on the board.
     */
    std::vector<int> list;
    list.reserve(static_cast<std::size_t>(wh) * 2);
    for (int i = 0; i + 1 < w; ++i)
        for (int j = 0; j < h; ++j)
            list.push_back((j * w + i) * 2 + 0);
    for (int j = 0; j + 1 < h; ++j)
        for (int i = 0; i < w; ++i)
            list.push_back((j * w + i) * 2 + 1);

    /*
     * Go through that list in random order, trying to merge the blocks on
     * each side of each edge.
     */
    rs.shuffle<int>(list);
    int nlist = static_cast<int>(list.size());
    while (nlist > 0) {
        int pos = list[--nlist];
        int y1 = pos / (w * 2);
        int y2 = y1;
        int x1 = (pos / 2) % w;
        int x2 = x1;
        if (pos % 2)
            ++y2;
        else
            ++x2;
        int p1 = y1 * w + x1;
        int p2 = y2 * w + x2;

        int c1 = dsf.canonify(p1);
        int c2 = dsf.canonify(p2);
        if (tried_merge[static_cast<std::size_t>(c1) * wh + c2])
            continue;

        if (!is_block(board[p1]) || !is_block(board[p2]))
            continue;
        while (is_dist(board[p1]))
            p1 -= board[p1];
        while (is_dist(board[p2]))
            p2 -= board[p2];
        if (board[p1] == kMainAnchor || board[p2] == kMainAnchor || p1 == p2)
            continue;

        board2 = board;
        int j = -1;
        while (p1 < wh || p2 < wh) {
            int i = std::min(p1, p2);
            if (j < 0) {
                board[i] = kAnchor;
            } else {
                assert(i - j <= kMaxDist);
                board[i] = dist_val(i - j);
            }
            j = i;

            if (i == p1) {
                do {
                    ++p1;
                } while (p1 < wh && board[p1] != dist_val(p1 - i));
            } else {
                do {
                    ++p2;
                } while (p2 < wh && board[p2] != dist_val(p2 - i));
            }
        }
        int res = solve_board(w, h, board.data(), forcefield.data(),
                              tx, ty, movelimit, nullptr);
        if (res < 0) {
            board = board2;
            tried_merge[static_cast<std::size_t>(c1) * wh + c2] = 1;
            tried_merge[static_cast<std::size_t>(c2) * wh + c1] = 1;
        } else {
            moves = res;
            dsf.merge(c1, c2);
            int c = dsf.canonify(c1);
            for (int i = 0; i < wh; ++i)
                tried_merge[static_cast<std::size_t>(c) * wh + i] =
                    (tried_merge[static_cast<std::size_t>(c1) * wh + i] ||
                     tried_merge[static_cast<std::size_t>(c2) * wh + i]) ? 1 : 0;
            for (int i = 0; i < wh; ++i)
                tried_merge[static_cast<std::size_t>(i) * wh + c] =
                    (tried_merge[static_cast<std::size_t>(i) * wh + c1] ||
                     tried_merge[static_cast<std::size_t>(i) * wh + c2]) ? 1 : 0;
        }
    }

    rtx = tx;
    rty = ty;
    rboard = std::move(board);
    rforcefield = std::move(forcefield);
    minmoves = moves;
}

bool move_piece(int w, int h, const unsigned char *src,
                unsigned char *dst, const uint8_t *ff, int from, int to) {
    int wh = w * h;

    if (!is_anchor(dst[from]))
        return false;

    int i = from;
    for (int j = from; j < wh; ++j)
        if (src[j] == dist_val(j - i))
            i = j;

    for (int j = i; j >= 0; j = (is_dist(src[j]) ? j - src[j] : -1))
        dst[j] = kEmpty;

    for (int j = i; j >= 0; j = (is_dist(src[j]) ? j - src[j] : -1)) {
        int jn = j + to - from;
        if (jn < 0 || jn >= wh)
            return false;
        if (dst[jn] == kEmpty && (!ff[jn] || src[from] == kMainAnchor))
            dst[jn] = src[j];
        else
            return false;
    }

    return true;
}

/* ----------------------------------------------------------------------
 * Drawing helpers.
 */

RGB raise_colour(const RGB &src, const RGB &limit) noexcept {
    return {
        (2.0f * src.r + limit.r) / 3.0f,
        (2.0f * src.g + limit.g) / 3.0f,
        (2.0f * src.b + limit.b) / 3.0f,
    };
}

void fill_highlight_specific(frontend *fe, std::vector<RGB> &cols,
                             int base, int hi, int lo) {
    std::vector<float> flat(cols.size() * 3, 0.0f);
    for (std::size_t i = 0; i < cols.size(); ++i) {
        flat[i * 3 + 0] = cols[i].r;
        flat[i * 3 + 1] = cols[i].g;
        flat[i * 3 + 2] = cols[i].b;
    }
    game_mkhighlight_specific(fe, flat.data(), base, hi, lo);
    for (std::size_t i = 0; i < cols.size(); ++i)
        cols[i] = {flat[i * 3 + 0], flat[i * 3 + 1], flat[i * 3 + 2]};
}

void maybe_rect(Drawing dr, int x, int y, int w, int h,
                int coltype, int col2) {
    int colour = coltype & COL_MASK;
    int type = coltype & TYPE_MASK;

    if (colour > NCOLOURS)
        return;
    if (type == TYPE_RECT) {
        dr.rect(x, y, w, h, colour);
    } else {
        auto guard = dr.scoped_clip(x, y, w, h);

        int cx = x;
        int cy = y;
        int r = w - 1;
        if (type & 0x1000)
            cx += r;
        if (type & 0x2000)
            cy += r;

        if (col2 == -1 || col2 == coltype) {
            assert(w == h);
            dr.circle(cx, cy, r, colour, colour);
        } else {
            int xm = (type & 0x1000 ? -1 : +1);
            int ym = (type & 0x2000 ? -1 : +1);

            int by = r;
            int bx = 0;
            int bd = 0;
            while (by >= bx) {
                int x1 = cx + xm * bx, y1 = cy + ym * bx;
                int x2 = cx + xm * by, y2 = y1;
                dr.rect(std::min(x1, x2), std::min(y1, y2),
                        std::abs(x1 - x2) + 1, std::abs(y1 - y2) + 1, colour);
                x2 = x1;
                y2 = cy + ym * by;
                dr.rect(std::min(x1, x2), std::min(y1, y2),
                        std::abs(x1 - x2) + 1, std::abs(y1 - y2) + 1, col2);

                bd += 2 * bx + 1;
                int bd2 = bd - (2 * by - 1);
                if (std::abs(bd2) < std::abs(bd)) {
                    bd = bd2;
                    --by;
                }
                ++bx;
            }
        }
    }
}

void draw_wallpart(Drawing dr, const DrawState &ds,
                   int tx, int ty, unsigned long val,
                   int cl, int cc, int ch) {
    int ts = ds.tilesize;
    int hw = ds.highlight_width();

    dr.rect(tx, ty, ts, ts, cc);
    if (val & PIECE_LBORDER)
        dr.rect(tx, ty, hw, ts, ch);
    if (val & PIECE_RBORDER)
        dr.rect(tx + ts - hw, ty, hw, ts, cl);
    if (val & PIECE_TBORDER)
        dr.rect(tx, ty, ts, hw, ch);
    if (val & PIECE_BBORDER)
        dr.rect(tx, ty + ts - hw, ts, hw, cl);

    if (!((PIECE_BBORDER | PIECE_LBORDER) & ~val)) {
        dr.rect(tx, ty + ts - hw, hw, hw, cl);
        auto guard = dr.scoped_clip(tx, ty + ts - hw, hw, hw);
        std::array<int, 6> coords = {
            tx - 1, ty + ts - hw - 1,
            tx + hw, ty + ts - hw - 1,
            tx - 1, ty + ts
        };
        dr.polygon(coords, ch, ch);
    } else if (val & PIECE_BLCORNER) {
        dr.rect(tx, ty + ts - hw, hw, hw, ch);
        auto guard = dr.scoped_clip(tx, ty + ts - hw, hw, hw);
        std::array<int, 6> coords = {
            tx - 1, ty + ts - hw - 1,
            tx + hw, ty + ts - hw - 1,
            tx - 1, ty + ts
        };
        dr.polygon(coords, cl, cl);
    }

    if (!((PIECE_TBORDER | PIECE_RBORDER) & ~val)) {
        dr.rect(tx + ts - hw, ty, hw, hw, cl);
        auto guard = dr.scoped_clip(tx + ts - hw, ty, hw, hw);
        std::array<int, 6> coords = {
            tx + ts - hw - 1, ty - 1,
            tx + ts, ty - 1,
            tx + ts - hw - 1, ty + hw
        };
        dr.polygon(coords, ch, ch);
    } else if (val & PIECE_TRCORNER) {
        dr.rect(tx + ts - hw, ty, hw, hw, ch);
        auto guard = dr.scoped_clip(tx + ts - hw, ty, hw, hw);
        std::array<int, 6> coords = {
            tx + ts - hw - 1, ty - 1,
            tx + ts, ty - 1,
            tx + ts - hw - 1, ty + hw
        };
        dr.polygon(coords, cl, cl);
    }

    if (val & PIECE_TLCORNER)
        dr.rect(tx, ty, hw, hw, ch);
    if (val & PIECE_BRCORNER)
        dr.rect(tx + ts - hw, ty + ts - hw, hw, hw, cl);
}

void draw_piecepart(Drawing dr, const DrawState &ds,
                    int tx, int ty, unsigned long val,
                    int cl, int cc, int ch) {
    int ts = ds.tilesize;
    int bw = ds.border_width();
    int hw = ds.highlight_width();

    std::array<int, 6> x, y;
    x[0] = tx;
    x[1] = x[0] + bw;
    x[2] = x[1] + hw;
    x[5] = tx + ts;
    x[4] = x[5] - bw;
    x[3] = x[4] - hw;

    y[0] = ty;
    y[1] = y[0] + bw;
    y[2] = y[1] + hw;
    y[5] = ty + ts;
    y[4] = y[5] - bw;
    y[3] = y[4] - hw;

    auto mrect = [&](int p, int q, int coltype, int col2) {
        maybe_rect(dr, x[p], y[q], x[p + 1] - x[p], y[q + 1] - y[q], coltype, col2);
    };

    mrect(0, 0, (val & (PIECE_TLCORNER | PIECE_TBORDER | PIECE_LBORDER)) ? -1 : cc, -1);
    mrect(1, 0, (val & PIECE_TLCORNER) ? ch : (val & PIECE_TBORDER) ? -1 :
                (val & PIECE_LBORDER) ? ch : cc, -1);
    mrect(2, 0, (val & PIECE_TBORDER) ? -1 : cc, -1);
    mrect(3, 0, (val & PIECE_TRCORNER) ? cl : (val & PIECE_TBORDER) ? -1 :
                (val & PIECE_RBORDER) ? cl : cc, -1);
    mrect(4, 0, (val & (PIECE_TRCORNER | PIECE_TBORDER | PIECE_RBORDER)) ? -1 : cc, -1);
    mrect(0, 1, (val & PIECE_TLCORNER) ? ch : (val & PIECE_LBORDER) ? -1 :
                (val & PIECE_TBORDER) ? ch : cc, -1);
    mrect(1, 1, (val & PIECE_TLCORNER) ? cc : -1, -1);
    mrect(1, 1, (val & PIECE_TLCORNER) ? (ch | TYPE_TLCIRC) :
                !((PIECE_TBORDER | PIECE_LBORDER) & ~val) ? (ch | TYPE_BRCIRC) :
                (val & (PIECE_TBORDER | PIECE_LBORDER)) ? ch : cc, -1);
    mrect(2, 1, (val & PIECE_TBORDER) ? ch : cc, -1);
    mrect(3, 1, (val & PIECE_TRCORNER) ? cc : -1, -1);
    mrect(3, 1, (val & (PIECE_TBORDER | PIECE_RBORDER)) == PIECE_TBORDER ? ch :
                (val & (PIECE_TBORDER | PIECE_RBORDER)) == PIECE_RBORDER ? cl :
                !((PIECE_TBORDER | PIECE_RBORDER) & ~val) ? (cl | TYPE_BLCIRC) :
                (val & PIECE_TRCORNER) ? (cl | TYPE_TRCIRC) : cc, ch);
    mrect(4, 1, (val & PIECE_TRCORNER) ? ch : (val & PIECE_RBORDER) ? -1 :
                (val & PIECE_TBORDER) ? ch : cc, -1);
    mrect(0, 2, (val & PIECE_LBORDER) ? -1 : cc, -1);
    mrect(1, 2, (val & PIECE_LBORDER) ? ch : cc, -1);
    mrect(2, 2, cc, -1);
    mrect(3, 2, (val & PIECE_RBORDER) ? cl : cc, -1);
    mrect(4, 2, (val & PIECE_RBORDER) ? -1 : cc, -1);
    mrect(0, 3, (val & PIECE_BLCORNER) ? cl : (val & PIECE_LBORDER) ? -1 :
                (val & PIECE_BBORDER) ? cl : cc, -1);
    mrect(1, 3, (val & PIECE_BLCORNER) ? cc : -1, -1);
    mrect(1, 3, (val & (PIECE_BBORDER | PIECE_LBORDER)) == PIECE_BBORDER ? cl :
                (val & (PIECE_BBORDER | PIECE_LBORDER)) == PIECE_LBORDER ? ch :
                !((PIECE_BBORDER | PIECE_LBORDER) & ~val) ? (ch | TYPE_TRCIRC) :
                (val & PIECE_BLCORNER) ? (ch | TYPE_BLCIRC) : cc, cl);
    mrect(2, 3, (val & PIECE_BBORDER) ? cl : cc, -1);
    mrect(3, 3, (val & PIECE_BRCORNER) ? cc : -1, -1);
    mrect(3, 3, (val & PIECE_BRCORNER) ? (cl | TYPE_BRCIRC) :
                !((PIECE_BBORDER | PIECE_RBORDER) & ~val) ? (cl | TYPE_TLCIRC) :
                (val & (PIECE_BBORDER | PIECE_RBORDER)) ? cl : cc, -1);
    mrect(4, 3, (val & PIECE_BRCORNER) ? cl : (val & PIECE_RBORDER) ? -1 :
                (val & PIECE_BBORDER) ? cl : cc, -1);
    mrect(0, 4, (val & (PIECE_BLCORNER | PIECE_BBORDER | PIECE_LBORDER)) ? -1 : cc, -1);
    mrect(1, 4, (val & PIECE_BLCORNER) ? ch : (val & PIECE_BBORDER) ? -1 :
                (val & PIECE_LBORDER) ? ch : cc, -1);
    mrect(2, 4, (val & PIECE_BBORDER) ? -1 : cc, -1);
    mrect(3, 4, (val & PIECE_BRCORNER) ? cl : (val & PIECE_BBORDER) ? -1 :
                (val & PIECE_RBORDER) ? cl : cc, -1);
    mrect(4, 4, (val & (PIECE_BRCORNER | PIECE_BBORDER | PIECE_RBORDER)) ? -1 : cc, -1);
}

void draw_tile(Drawing dr, const DrawState &ds, int x, int y, unsigned long val) {
    int tx = ds.coord(x), ty = ds.coord(y);
    int ts = ds.tilesize;
    int hw = ds.highlight_width();

    int cc = (val & BG_TARGET) ? COL_TARGET : COL_BACKGROUND;
    int ch = cc + 1;
    int cl = cc + 2;
    if (val & FLASH_LOW)
        cc = cl;
    else if (val & FLASH_HIGH)
        cc = ch;

    dr.rect(tx, ty, ts, ts, cc);
    if (val & BG_FORCEFIELD) {
        int n = 3 * (ts / (3 * hw));
        for (int i = 1; i < n; i += 3) {
            dr.rect(tx, ty + (ts * i / n), ts, hw, cl);
            dr.rect(tx + (ts * i / n), ty, hw, ts, cl);
        }
    }

    if (val & FG_SHADOW) {
        draw_piecepart(dr, ds, tx, ty, (val >> FG_SHADOWSH) & PIECE_MASK,
                       cl, cl, cl);
    }

    if (val & FG_WALL) {
        cc = COL_BACKGROUND;
        ch = cc + 1;
        cl = cc + 2;
        if (val & FLASH_LOW)
            cc = cl;
        else if (val & FLASH_HIGH)
            cc = ch;

        draw_wallpart(dr, ds, tx, ty, (val >> FG_MAINPIECESH) & PIECE_MASK,
                      cl, cc, ch);
    } else if (val & (FG_MAIN | FG_NORMAL)) {
        if (val & FG_DRAGGING)
            cc = (val & FG_MAIN) ? COL_MAIN_DRAGGING : COL_DRAGGING;
        else
            cc = (val & FG_MAIN) ? COL_MAIN : COL_BACKGROUND;
        ch = cc + 1;
        cl = cc + 2;

        if (val & FLASH_LOW)
            cc = cl;
        else if (val & (FLASH_HIGH | FG_SOLVEPIECE))
            cc = ch;

        draw_piecepart(dr, ds, tx, ty, (val >> FG_MAINPIECESH) & PIECE_MASK,
                       cl, cc, ch);
    }

    dr.update(tx, ty, ts, ts);
}

unsigned long find_piecepart(int w, int h, DisjointSet &dsf, int x, int y) {
    int i = y * w + x;
    int canon = dsf.canonify(i);
    unsigned long val = 0;

    if (x == 0 || canon != dsf.canonify(i - 1))
        val |= PIECE_LBORDER;
    if (y == 0 || canon != dsf.canonify(i - w))
        val |= PIECE_TBORDER;
    if (x == w - 1 || canon != dsf.canonify(i + 1))
        val |= PIECE_RBORDER;
    if (y == h - 1 || canon != dsf.canonify(i + w))
        val |= PIECE_BBORDER;
    if (!(val & (PIECE_TBORDER | PIECE_LBORDER)) && canon != dsf.canonify(i - 1 - w))
        val |= PIECE_TLCORNER;
    if (!(val & (PIECE_TBORDER | PIECE_RBORDER)) && canon != dsf.canonify(i + 1 - w))
        val |= PIECE_TRCORNER;
    if (!(val & (PIECE_BBORDER | PIECE_LBORDER)) && canon != dsf.canonify(i - 1 + w))
        val |= PIECE_BLCORNER;
    if (!(val & (PIECE_BBORDER | PIECE_RBORDER)) && canon != dsf.canonify(i + 1 + w))
        val |= PIECE_BRCORNER;
    return val;
}

} // namespace

class SlideGame final : public Game {
public:
    const char *name() const override { return "Slide"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool wants_statusbar() const override { return true; }
    bool timing_state(const GameState &, GameUI *) const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(7, 6, 40);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &[w, h, maxmoves] : kPresets) {
            std::string title = std::to_string(w) + "x" + std::to_string(h);
            if (maxmoves >= 0)
                title += ", max " + std::to_string(maxmoves) + " moves";
            else
                title += ", no move limit";
            out.push_back({std::move(title), std::make_unique<Params>(w, h, maxmoves)});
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
        if (*s == 'm') {
            ++s;
            ret.maxmoves = std::atoi(s);
            while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        } else if (*s == 'u') {
            ++s;
            ret.maxmoves = -1;
        }
    }

    std::string encode_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (p.maxmoves >= 0)
            ret += "m" + std::to_string(p.maxmoves);
        else
            ret += "u";
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::integer("Solution length limit", p.maxmoves),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            std::atoi(cfg[2].sval.c_str()));
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w > kMaxWid)
            return "Width must be at most 251";
        if (p.w < 5)
            return "Width must be at least 5";
        if (p.h < 4)
            return "Height must be at least 4";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int wh = p.w * p.h;
        int tx = 0, ty = 0, minmoves = 0;
        std::vector<unsigned char> board;
        std::vector<uint8_t> forcefield;

        generate_board(p.w, p.h, tx, ty, minmoves, rs, board, forcefield, p.maxmoves);

        std::string ret;
        int i = 0;
        while (i < wh) {
            if (is_dist(board[i])) {
                ret.push_back('d');
                ret += std::to_string(board[i]);
                ++i;
            } else {
                int count = 1;
                unsigned char b = board[i];
                uint8_t f = forcefield[i];
                char c = (b == kAnchor ? 'a' :
                          b == kMainAnchor ? 'm' :
                          b == kEmpty ? 'e' : 'w');
                if (f) ret.push_back('f');
                ret.push_back(c);
                ++i;
                while (i < wh && board[i] == b && forcefield[i] == f) {
                    ++i;
                    ++count;
                }
                if (count > 1)
                    ret += std::to_string(count);
            }
        }
        ret += "," + std::to_string(tx) + "," + std::to_string(ty) + "," + std::to_string(minmoves);
        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc_sv) const override {
        const auto &p = static_cast<const Params &>(gp);
        int wh = p.w * p.h;
        std::vector<uint8_t> active(wh, 0);
        std::vector<int> link(wh, -1);
        int mains = 0;
        int i = 0;

        std::string dstr(desc_sv);
        const char *desc = dstr.c_str();

        while (*desc && *desc != ',') {
            if (i >= wh)
                return "Too much data in game description";
            link[i] = -1;
            active[i] = 0;
            if (*desc == 'f' || *desc == 'F') {
                ++desc;
                if (!*desc)
                    return "Expected another character after 'f' in game description";
            }

            if (*desc == 'd' || *desc == 'D') {
                ++desc;
                if (!std::isdigit(static_cast<unsigned char>(*desc)))
                    return "Expected a number after 'd' in game description";
                int dist = std::atoi(desc);
                while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;

                if (dist <= 0 || dist > i)
                    return "Out-of-range number after 'd' in game description";
                if (!active[i - dist])
                    return "Invalid back-reference in game description";

                link[i] = i - dist;
                active[i] = 1;
                active[link[i]] = 0;
                ++i;
            } else {
                char c = *desc++;
                int count = 1;
                if (!std::strchr("aAmMeEwW", c))
                    return "Invalid character in game description";
                if (std::isdigit(static_cast<unsigned char>(*desc))) {
                    count = std::atoi(desc);
                    while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
                }
                if (i + count > wh)
                    return "Too much data in game description";
                while (count-- > 0) {
                    active[i] = (std::strchr("aAmM", c) != nullptr) ? 1 : 0;
                    link[i] = -1;
                    if (std::strchr("mM", c) != nullptr)
                        ++mains;
                    ++i;
                }
            }
        }

        if (mains != 1) {
            return mains == 0 ? "No main piece specified in game description"
                              : "More than one main piece specified in game description";
        }
        if (i < wh)
            return "Not enough data in game description";

        int tx = 0, ty = 0, minmoves = 0;
        if (std::sscanf(desc, ",%d,%d,%d", &tx, &ty, &minmoves) < 2)
            return "No target coordinates specified";

        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc_sv) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h, wh = w * h;
        auto st = std::make_unique<State>();
        st->w = w;
        st->h = h;
        st->board.resize(wh);
        auto imm = std::make_shared<ImmutableState>();
        imm->forcefield.assign(wh, 0);

        std::string dstr(desc_sv);
        const char *desc = dstr.c_str();
        int i = 0;

        while (*desc && *desc != ',') {
            uint8_t f = 0;
            assert(i < wh);
            if (*desc == 'f') {
                f = 1;
                ++desc;
                assert(*desc);
            }

            if (*desc == 'd' || *desc == 'D') {
                ++desc;
                int dist = std::atoi(desc);
                while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
                st->board[i] = dist_val(dist);
                imm->forcefield[i] = f;
                ++i;
            } else {
                char ch = *desc++;
                int count = 1;
                if (std::isdigit(static_cast<unsigned char>(*desc))) {
                    count = std::atoi(desc);
                    while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
                }
                assert(i + count <= wh);

                unsigned char c = (ch == 'a' || ch == 'A') ? kAnchor :
                                  (ch == 'm' || ch == 'M') ? kMainAnchor :
                                  (ch == 'e' || ch == 'E') ? kEmpty : kWall;
                while (count-- > 0) {
                    st->board[i] = c;
                    imm->forcefield[i] = f;
                    ++i;
                }
            }
        }

        st->imm = std::move(imm);
        st->tx = st->ty = 0;
        st->minmoves = -1;
        std::sscanf(desc, ",%d,%d,%d", &st->tx, &st->ty, &st->minmoves);

        if (st->board[st->ty * w + st->tx] == kMainAnchor)
            st->completed = 0;
        else
            st->completed = -1;

        return st;
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *, const char **error) const override {
        const auto &st = static_cast<const State &>(gs);
        std::vector<int> moves;
        int nmoves = solve_board(st.w, st.h, st.board.data(),
                                 st.imm->forcefield.data(), st.tx, st.ty,
                                 -1, &moves);
        if (nmoves < 0) {
            if (error) *error = "Unable to find a solution to this puzzle";
            return std::nullopt;
        }
        if (nmoves == 0) {
            if (error) *error = "Puzzle is already solved";
            return std::nullopt;
        }

        std::string ret;
        char sep = 'S';
        for (int i = 0; i < nmoves; ++i) {
            ret.push_back(sep);
            ret += std::to_string(moves[i * 2]) + "-" + std::to_string(moves[i * 2 + 1]);
            sep = ',';
        }
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        return board_text_format(st.w, st.h, st.board.data(), st.imm->forcefield.data());
    }

    std::unique_ptr<GameUI> new_ui(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int wh = st.w * st.h;
        auto ui = std::make_unique<UI>();
        ui->reachable.assign(wh, 0);
        ui->bfs_queue.resize(wh);
        return ui;
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int w = st.w, h = st.h, wh = w * h;

        if (button == LEFT_BUTTON) {
            int tx = ds.from_coord(x);
            int ty = ds.from_coord(y);

            if (tx < 0 || tx >= w || ty < 0 || ty >= h ||
                !is_block(st.board[ty * w + tx]))
                return MoveResult::none();

            int i = ty * w + tx;
            while (is_dist(st.board[i]))
                i -= st.board[i];
            assert(i >= 0 && i < wh);

            ui.dragging = true;
            ui.drag_anchor = i;
            ui.drag_offset_x = tx - (i % w);
            ui.drag_offset_y = ty - (i / w);
            ui.drag_currpos = i;

            std::fill(ui.reachable.begin(), ui.reachable.end(), 0);
            int qhead = 0, qtail = 0;
            ui.reachable[i] = 1;
            ui.bfs_queue[qtail++] = i;
            for (int j = i; j < wh; ++j)
                if (st.board[j] == dist_val(j - i))
                    i = j;

            while (qhead < qtail) {
                int pos = ui.bfs_queue[qhead++];
                int px = pos % w, py = pos / w;

                for (int dir = 0; dir < 4; ++dir) {
                    int dx = (dir == 0 ? -1 : dir == 1 ? +1 : 0);
                    int dy = (dir == 2 ? -1 : dir == 3 ? +1 : 0);

                    if (px + dx < 0 || px + dx >= w ||
                        py + dy < 0 || py + dy >= h)
                        continue;

                    int newpos = pos + dy * w + dx;
                    if (ui.reachable[newpos])
                        continue;

                    int j = i;
                    for (; j >= 0; j = (is_dist(st.board[j]) ? j - st.board[j] : -1)) {
                        int jx = (j + pos - ui.drag_anchor) % w;
                        int jy = (j + pos - ui.drag_anchor) / w;

                        if (jx + dx < 0 || jx + dx >= w ||
                            jy + dy < 0 || jy + dy >= h)
                            break;

                        int j2 = (j + pos - ui.drag_anchor) + dy * w + dx;
                        if (st.board[j2] == kEmpty &&
                            (!st.imm->forcefield[j2] ||
                             st.board[ui.drag_anchor] == kMainAnchor))
                            continue;
                        while (is_dist(st.board[j2]))
                            j2 -= st.board[j2];
                        assert(j2 >= 0 && j2 < wh);
                        if (j2 == ui.drag_anchor)
                            continue;
                        break;
                    }

                    if (j < 0) {
                        ui.reachable[newpos] = 1;
                        ui.bfs_queue[qtail++] = newpos;
                    }
                }
            }

            return MoveResult::ui_update();
        } else if (button == LEFT_DRAG && ui.dragging) {
            int tx = ds.from_coord(x) - ui.drag_offset_x;
            int ty = ds.from_coord(y) - ui.drag_offset_y;

            int distlimit = std::max({w + tx, h + ty, tx, ty});
            for (int dist = 0; dist <= distlimit; ++dist) {
                for (int dx = -dist; dx <= dist; ++dx) {
                    for (int s = -1; s <= +1; s += 2) {
                        int dy = s * (dist - std::abs(dx));
                        int px = tx + dx;
                        int py = ty + dy;
                        if (px >= 0 && px < w && py >= 0 && py < h &&
                            ui.reachable[py * w + px]) {
                            ui.drag_currpos = py * w + px;
                            return MoveResult::ui_update();
                        }
                    }
                }
            }
            return MoveResult::none();
        } else if (button == LEFT_RELEASE && ui.dragging) {
            MoveResult res = (ui.drag_anchor != ui.drag_currpos)
                ? MoveResult::move("M" + std::to_string(ui.drag_anchor) + "-" +
                                   std::to_string(ui.drag_currpos))
                : MoveResult::ui_update();

            ui.dragging = false;
            ui.drag_anchor = ui.drag_currpos = -1;
            ui.drag_offset_x = ui.drag_offset_y = -1;
            std::fill(ui.reachable.begin(), ui.reachable.end(), 0);
            return res;
        } else if (button == ' ' && st.soln) {
            int a1 = st.soln->moves[st.soln_index * 2];
            int a2 = st.soln->moves[st.soln_index * 2 + 1];
            if (a1 == st.lastmoved_pos)
                a1 = st.lastmoved;
            return MoveResult::move("M" + std::to_string(a1) + "-" + std::to_string(a2));
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move_sv) const override {
        const auto &from = static_cast<const State &>(gs);
        auto ret = std::make_unique<State>(from);
        int w = from.w, h = from.h;

        std::string mstr(move_sv);
        const char *move = mstr.c_str();

        while (*move) {
            char c = *move;
            if (c == 'S') {
                auto soln = std::make_shared<Solution>();
                ret->soln_index = 0;
                ret->cheated = true;

                ++move;
                while (true) {
                    int a1 = 0, a2 = 0, n = 0;
                    if (std::sscanf(move, "%d-%d%n", &a1, &a2, &n) != 2)
                        return nullptr;
                    if (soln->moves.empty() && a1 == ret->lastmoved)
                        a1 = ret->lastmoved_pos;
                    soln->moves.push_back(a1);
                    soln->moves.push_back(a2);
                    move += n;
                    if (*move != ',')
                        break;
                    ++move;
                }
                ret->soln = std::move(soln);
            } else if (c == 'M') {
                int a1 = 0, a2 = 0, n = 0;
                ++move;
                if (std::sscanf(move, "%d-%d%n", &a1, &a2, &n) != 2 ||
                    !move_piece(w, h, from.board.data(), ret->board.data(),
                                from.imm->forcefield.data(), a1, a2))
                    return nullptr;

                if (a1 == ret->lastmoved) {
                    if (a2 == ret->lastmoved_pos) {
                        --ret->movecount;
                        ret->lastmoved = ret->lastmoved_pos = -1;
                    } else {
                        ret->lastmoved = a2;
                    }
                } else {
                    ret->lastmoved = a2;
                    ret->lastmoved_pos = a1;
                    ++ret->movecount;
                }

                if (ret->soln && ret->lastmoved_pos >= 0) {
                    if (ret->lastmoved_pos != ret->soln->moves[ret->soln_index * 2]) {
                        ret->soln.reset();
                        ret->soln_index = -1;
                    } else if (ret->lastmoved == ret->soln->moves[ret->soln_index * 2 + 1]) {
                        ++ret->soln_index;
                        if (ret->soln_index >= ret->soln->nmoves()) {
                            ret->soln.reset();
                            ret->soln_index = -1;
                        }
                    }
                }

                if (ret->board[a2] == kMainAnchor &&
                    a2 == ret->ty * w + ret->tx && ret->completed < 0)
                    ret->completed = ret->movecount;
                move += n;
            } else {
                return nullptr;
            }

            if (*move == ';')
                ++move;
            else if (*move)
                return nullptr;
        }

        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int border = tilesize / 2;
        x = p.w * tilesize + 2 * border;
        y = p.h * tilesize + 2 * border;
    }

    void set_size(Drawing, GameDrawState &gds,
                  const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);

        ret[COL_DRAGGING] = raise_colour(ret[COL_BACKGROUND], ret[COL_HIGHLIGHT]);
        ret[COL_DRAGGING_HIGHLIGHT] = raise_colour(ret[COL_HIGHLIGHT], ret[COL_HIGHLIGHT]);
        ret[COL_DRAGGING_LOWLIGHT] = raise_colour(ret[COL_LOWLIGHT], ret[COL_HIGHLIGHT]);

        ret[COL_MAIN] = {ret[COL_BACKGROUND].r, ret[COL_BACKGROUND].g, ret[COL_HIGHLIGHT].b};
        fill_highlight_specific(fe, ret, COL_MAIN, COL_MAIN_HIGHLIGHT, COL_MAIN_LOWLIGHT);

        ret[COL_MAIN_DRAGGING] = raise_colour(ret[COL_MAIN], ret[COL_MAIN_HIGHLIGHT]);
        ret[COL_MAIN_DRAGGING_HIGHLIGHT] = raise_colour(ret[COL_MAIN_HIGHLIGHT], ret[COL_MAIN_HIGHLIGHT]);
        ret[COL_MAIN_DRAGGING_LOWLIGHT] = raise_colour(ret[COL_MAIN_LOWLIGHT], ret[COL_MAIN_HIGHLIGHT]);

        ret[COL_TARGET] = {ret[COL_BACKGROUND].r, ret[COL_HIGHLIGHT].g, ret[COL_BACKGROUND].b};
        fill_highlight_specific(fe, ret, COL_TARGET, COL_TARGET_HIGHLIGHT, COL_TARGET_LOWLIGHT);

        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = st.w;
        ds->h = st.h;
        ds->grid.resize(st.w, st.h, ~0UL);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = st.w, h = st.h, wh = w * h;

        std::vector<unsigned char> board = st.board;
        if (ui.dragging) {
            bool mpret = move_piece(w, h, st.board.data(), board.data(),
                                    st.imm->forcefield.data(),
                                    ui.drag_anchor, ui.drag_currpos);
            assert(mpret);
            (void)mpret;
        }

        int solvesrc = -1, solvedst = -1;
        if (st.soln) {
            solvesrc = st.soln->moves[st.soln_index * 2];
            solvedst = st.soln->moves[st.soln_index * 2 + 1];
            if (solvesrc == st.lastmoved_pos)
                solvesrc = st.lastmoved;
            if (solvesrc == ui.drag_anchor)
                solvesrc = ui.drag_currpos;
        }

        DisjointSet dsf(wh);
        int mainanchor = -1;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int i = y * w + x;
                if (is_dist(board[i]))
                    dsf.merge(i, i - board[i]);
                if (board[i] == kMainAnchor)
                    mainanchor = i;
                if (board[i] == kWall) {
                    if (x > 0 && board[i - 1] == kWall)
                        dsf.merge(i, i - 1);
                    if (y > 0 && board[i - w] == kWall)
                        dsf.merge(i, i - w);
                }
            }
        }
        assert(mainanchor >= 0);
        int mainpos = dsf.canonify(mainanchor);
        int dragpos = ui.drag_currpos > 0 ? dsf.canonify(ui.drag_currpos) : -1;
        int solvepos = solvesrc >= 0 ? dsf.canonify(solvesrc) : -1;

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int i = y * w + x;
                int j = i + mainanchor - (st.ty * w + st.tx);
                while (j >= 0 && j < wh && is_dist(board[j]))
                    j -= board[j];
                unsigned long val = (j == mainanchor) ? BG_TARGET : BG_NORMAL;

                if (st.imm->forcefield[i])
                    val |= BG_FORCEFIELD;

                if (flashtime > 0.0f) {
                    int flashtype = static_cast<int>(flashtime / kFlashInterval) & 1;
                    val |= flashtype ? FLASH_LOW : FLASH_HIGH;
                }

                if (board[i] != kEmpty) {
                    int canon = dsf.canonify(i);
                    if (board[i] == kWall)
                        val |= FG_WALL;
                    else if (canon == mainpos)
                        val |= FG_MAIN;
                    else
                        val |= FG_NORMAL;
                    if (canon == dragpos)
                        val |= FG_DRAGGING;
                    if (canon == solvepos)
                        val |= FG_SOLVEPIECE;
                    val |= find_piecepart(w, h, dsf, x, y) << FG_MAINPIECESH;
                }

                if (solvepos >= 0) {
                    int si = i - solvedst + solvesrc;
                    if (si >= 0 && si < wh && dsf.canonify(si) == solvepos) {
                        val |= find_piecepart(w, h, dsf, si % w, si / w) << FG_SHADOWSH;
                        val |= FG_SHADOW;
                    }
                }

                if (val != ds.grid(x, y)) {
                    draw_tile(dr, ds, x, y, val);
                    ds.grid(x, y) = val;
                }
            }
        }

        std::string statusbuf;
        if (st.completed >= 0)
            statusbuf = st.cheated ? "Auto-solved. " : "COMPLETED! ";
        else if (st.cheated)
            statusbuf = "Auto-solver used. ";
        statusbuf += "Moves: " + std::to_string(st.completed >= 0 ? st.completed : st.movecount);
        if (st.minmoves >= 0)
            statusbuf += " (min " + std::to_string(st.minmoves) + ")";
        dr.status_bar(statusbuf);
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (oldst.completed < 0 && newst.completed >= 0)
            return kFlashTime;
        return 0.0f;
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }
};

} // namespace puzzles::slide_game

PUZZLES_REGISTER_GAME(slide, puzzles::slide_game::SlideGame)

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::slide_game;
    SlideGame game;
    const char *progname = argv[0];
    char *id = nullptr;
    bool count = false;

    while (--argc > 0) {
        char *p = *++argv;
        if (std::strcmp(p, "-c") == 0) {
            count = true;
        } else if (*p == '-') {
            std::fprintf(stderr, "%s: unrecognised option `%s'\n", progname, p);
            return 1;
        } else {
            id = p;
        }
    }

    if (!id) {
        std::fprintf(stderr, "usage: %s [-c | -v] <game_id>\n", progname);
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
    auto *st = static_cast<State *>(gs.get());

    std::vector<int> moves;
    int ret = solve_board(st->w, st->h, st->board.data(), st->imm->forcefield.data(),
                          st->tx, st->ty, -1, &moves);
    if (ret < 0) {
        std::printf("No solution found\n");
    } else {
        if (count) {
            std::printf("%d moves required\n", ret);
            return 0;
        }
        int index = 0;
        while (true) {
            std::string text = board_text_format(st->w, st->h, st->board.data(),
                                                 st->imm->forcefield.data());
            std::printf("position %d:\n%s", index, text.c_str());

            if (index >= ret)
                break;

            auto s2 = std::make_unique<State>(*st);
            bool moveret = move_piece(st->w, st->h, st->board.data(),
                                      s2->board.data(), st->imm->forcefield.data(),
                                      moves[index * 2], moves[index * 2 + 1]);
            assert(moveret);
            (void)moveret;

            gs = std::move(s2);
            st = static_cast<State *>(gs.get());
            ++index;
        }
    }

    return 0;
}

#endif
