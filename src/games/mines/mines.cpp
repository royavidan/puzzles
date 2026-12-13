/*
 * mines.cpp: Minesweeper clone with sophisticated grid generation.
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
#include <deque>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

namespace puzzles::mines_game {

constexpr int kPreferredTileSize = 20;
constexpr float kFlashFrame = 0.13f;

enum Colour {
    COL_BACKGROUND, COL_BACKGROUND2,
    COL_1, COL_2, COL_3, COL_4, COL_5, COL_6, COL_7, COL_8,
    COL_MINE, COL_BANG, COL_CROSS, COL_FLAG, COL_FLAGBASE, COL_QUERY,
    COL_HIGHLIGHT, COL_LOWLIGHT,
    COL_WRONGNUMBER,
    COL_CURSOR,
    NCOLOURS
};

struct Params : Cloneable<Params, GameParams> {
    int w = 9;
    int h = 9;
    int n = 10;
    bool unique = true;

    /* For non-interactive generation, override the randomised first-click location. */
    int first_click_x = -1;
    int first_click_y = -1;

    Params() = default;
    Params(int w_, int h_, int n_, bool unique_ = true, int fx = -1, int fy = -1)
        : w(w_), h(h_), n(n_), unique(unique_), first_click_x(fx), first_click_y(fy) {}
};

struct MineLayout {
    std::vector<std::uint8_t> mines;
    int n = 0;
    bool unique = false;
    random_state *rs = nullptr;
    midend *me = nullptr;
    int startx = -1;
    int starty = -1;

    MineLayout() = default;
    ~MineLayout() {
        if (rs)
            random_free(rs);
    }
    MineLayout(const MineLayout &) = delete;
    MineLayout &operator=(const MineLayout &) = delete;
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int n = 0;
    bool dead = false;
    bool won = false;
    bool used_solve = false;
    std::shared_ptr<MineLayout> layout;
    /*
     * Grid cell values:
     *   0..8: open square with surrounding mine count
     *   -1:   marked as a mine
     *   -2:   unknown
     *   -3:   question mark
     *   64:   mine revealed on loss
     *   65:   mine that killed the player
     *   66:   crossed-out incorrect mine marker
     */
    Grid2D<signed char> grid;
};

struct UI : GameUI {
    int hx = -1;
    int hy = -1;
    int hradius = 0;
    int validradius = 0;
    bool flash_is_death = false;
    int deaths = 0;
    bool completed = false;
    int cur_x = 0;
    int cur_y = 0;
    bool cur_visible = false;
};

struct DrawState : GameDrawState {
    int w = 0;
    int h = 0;
    int tilesize = 0;
    int bg = -1;
    bool started = false;
    Grid2D<signed char> grid;
    int cur_x = -1;
    int cur_y = -1;

    static int border_for(int ts) noexcept {
#ifdef SMALL_SCREEN
        (void)ts;
        return 8;
#else
        return ts * 3 / 2;
#endif
    }
    int border() const noexcept { return border_for(tilesize); }
    int highlight_w() const noexcept { return tilesize / 10 ? tilesize / 10 : 1; }
    int outer_highlight_w() const noexcept { int b = border(); return b / 10 ? b / 10 : 1; }
    int coord(int x) const noexcept { return x * tilesize + border(); }
    int from_coord(int x) const noexcept { return (x - border() + tilesize) / tilesize - 1; }
};

namespace {

MoveResult from_c_move_sentinel(char *r) {
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    return MoveResult::none();
}

int bitcount16(int inword) noexcept {
    unsigned int word = static_cast<unsigned int>(inword);
    word = ((word & 0xAAAAu) >> 1) + (word & 0x5555u);
    word = ((word & 0xCCCCu) >> 2) + (word & 0x3333u);
    word = ((word & 0xF0F0u) >> 4) + (word & 0x0F0Fu);
    word = ((word & 0xFF00u) >> 8) + (word & 0x00FFu);
    return static_cast<int>(word);
}

/* ----------------------------------------------------------------------
 * Minesweeper solver, used to ensure generated grids are solvable
 * without having to take risks.
 */

struct SetKey {
    short y = 0;
    short x = 0;
    short mask = 0;

    bool operator<(const SetKey &o) const noexcept {
        return std::tie(y, x, mask) < std::tie(o.y, o.x, o.mask);
    }
};

struct SetNode {
    short x = 0;
    short y = 0;
    short mask = 0;
    short mines = 0;
    bool todo = false;
    std::list<SetNode *>::iterator todo_it;
};

int setmunge(int x1, int y1, int mask1, int x2, int y2, int mask2, bool diff) noexcept {
    if (std::abs(x2 - x1) >= 3 || std::abs(y2 - y1) >= 3) {
        mask2 = 0;
    } else {
        while (x2 > x1) {
            mask2 &= ~(4 | 32 | 256);
            mask2 <<= 1;
            --x2;
        }
        while (x2 < x1) {
            mask2 &= ~(1 | 8 | 64);
            mask2 >>= 1;
            ++x2;
        }
        while (y2 > y1) {
            mask2 &= ~(64 | 128 | 256);
            mask2 <<= 3;
            --y2;
        }
        while (y2 < y1) {
            mask2 &= ~(1 | 2 | 4);
            mask2 >>= 3;
            ++y2;
        }
    }
    if (diff)
        mask2 ^= 511;
    return mask1 & mask2;
}

class SetStore {
public:
    void add_todo(SetNode *s) {
        if (s->todo)
            return;
        todo_.push_back(s);
        s->todo_it = std::prev(todo_.end());
        s->todo = true;
    }

    void add(int x, int y, int mask, int mines) {
        assert(mask != 0);
        while (!(mask & (1 | 8 | 64))) {
            mask >>= 1;
            ++x;
        }
        while (!(mask & (1 | 2 | 4))) {
            mask >>= 3;
            ++y;
        }
        assert(SHRT_MIN <= x && x <= SHRT_MAX);
        assert(SHRT_MIN <= y && y <= SHRT_MAX);

        SetKey key{static_cast<short>(y), static_cast<short>(x), static_cast<short>(mask)};
        auto [it, inserted] = sets_.try_emplace(key);
        if (!inserted)
            return;

        SetNode &node = it->second;
        node.x = static_cast<short>(x);
        node.y = static_cast<short>(y);
        node.mask = static_cast<short>(mask);
        node.mines = static_cast<short>(mines);
        node.todo = false;
        add_todo(&node);
    }

    void remove(SetNode *s) {
        if (s->todo) {
            todo_.erase(s->todo_it);
            s->todo = false;
        }
        sets_.erase(SetKey{s->y, s->x, s->mask});
    }

    std::vector<SetNode *> overlap(int x, int y, int mask) {
        std::vector<SetNode *> ret;
        for (int xx = x - 3; xx < x + 3; ++xx) {
            for (int yy = y - 3; yy < y + 3; ++yy) {
                assert(SHRT_MIN <= xx && xx <= SHRT_MAX);
                assert(SHRT_MIN <= yy && yy <= SHRT_MAX);
                auto it = sets_.lower_bound(SetKey{static_cast<short>(yy), static_cast<short>(xx), 0});
                while (it != sets_.end() && it->first.x == xx && it->first.y == yy) {
                    SetNode &s = it->second;
                    if (setmunge(x, y, mask, s.x, s.y, s.mask, false))
                        ret.push_back(&s);
                    ++it;
                }
            }
        }
        return ret;
    }

    SetNode *pop_todo() {
        if (todo_.empty())
            return nullptr;
        SetNode *ret = todo_.front();
        todo_.pop_front();
        ret->todo = false;
        return ret;
    }

    int count() const noexcept { return static_cast<int>(sets_.size()); }
    bool empty() const noexcept { return sets_.empty(); }

    SetNode *at_index(int idx) {
        auto it = std::next(sets_.begin(), idx);
        return &it->second;
    }

    auto begin() noexcept { return sets_.begin(); }
    auto end() noexcept { return sets_.end(); }

private:
    std::map<SetKey, SetNode> sets_;
    std::list<SetNode *> todo_;
};

struct Perturbation {
    int x = 0;
    int y = 0;
    int delta = 0; // +1 == become a mine; -1 == cleared
};

struct MineCtx {
    std::vector<std::uint8_t> *grid = nullptr;
    std::vector<std::uint8_t> *opened = nullptr;
    int w = 0;
    int h = 0;
    int sx = 0;
    int sy = 0;
    bool allow_big_perturbs = false;
    int nperturbs_since_last_new_open = 0;
    Random rs;

    explicit MineCtx(Random rs_) : rs(rs_) {}
};

int mineopen(MineCtx &ctx, int x, int y) {
    assert(x >= 0 && x < ctx.w && y >= 0 && y < ctx.h);
    if ((*ctx.grid)[y * ctx.w + x])
        return -1; // *bang*

    if (!(*ctx.opened)[y * ctx.w + x]) {
        (*ctx.opened)[y * ctx.w + x] = 1;
        ctx.nperturbs_since_last_new_open = 0;
    }

    int n = 0;
    for (int i = -1; i <= +1; ++i) {
        if (x + i < 0 || x + i >= ctx.w)
            continue;
        for (int j = -1; j <= +1; ++j) {
            if (y + j < 0 || y + j >= ctx.h)
                continue;
            if (i == 0 && j == 0)
                continue;
            if ((*ctx.grid)[(y + j) * ctx.w + (x + i)])
                ++n;
        }
    }
    return n;
}

void known_squares(int w, std::deque<int> &std_q, std::vector<signed char> &grid,
                   MineCtx &ctx, int x, int y, int mask, bool mine) {
    int bit = 1;
    for (int yy = 0; yy < 3; ++yy) {
        for (int xx = 0; xx < 3; ++xx) {
            if (mask & bit) {
                int i = (y + yy) * w + (x + xx);
                if (grid[i] == -2) {
                    if (mine) {
                        grid[i] = -1;
                    } else {
                        grid[i] = static_cast<signed char>(mineopen(ctx, x + xx, y + yy));
                        assert(grid[i] != -1);
                    }
                    std_q.push_back(i);
                }
            }
            bit <<= 1;
        }
    }
}

struct Square {
    int x = 0;
    int y = 0;
    int type = 0;
    int random = 0;
};

std::vector<Perturbation> mineperturb(MineCtx &ctx, std::vector<signed char> &grid,
                                      int setx, int sety, int mask) {
    if (!mask && !ctx.allow_big_perturbs)
        return {};

    if (ctx.nperturbs_since_last_new_open++ > ctx.w ||
        ctx.nperturbs_since_last_new_open++ > ctx.h)
        return {};

    std::vector<Square> sqlist;
    sqlist.reserve(static_cast<std::size_t>(ctx.w * ctx.h));

    for (int y = 0; y < ctx.h; ++y) {
        for (int x = 0; x < ctx.w; ++x) {
            if (std::abs(y - ctx.sy) <= 1 && std::abs(x - ctx.sx) <= 1)
                continue;
            if ((mask == 0 && grid[y * ctx.w + x] == -2) ||
                (x >= setx && x < setx + 3 && y >= sety && y < sety + 3 &&
                 (mask & (1 << ((y - sety) * 3 + (x - setx))))))
                continue;

            Square sq;
            sq.x = x;
            sq.y = y;
            if (grid[y * ctx.w + x] != -2) {
                sq.type = 3;
            } else {
                sq.type = 2;
                for (int dy = -1; dy <= +1; ++dy) {
                    for (int dx = -1; dx <= +1; ++dx) {
                        if (x + dx >= 0 && x + dx < ctx.w &&
                            y + dy >= 0 && y + dy < ctx.h &&
                            grid[(y + dy) * ctx.w + (x + dx)] != -2) {
                            sq.type = 1;
                            break;
                        }
                    }
                }
            }
            sq.random = static_cast<int>(ctx.rs.bits(31));
            sqlist.push_back(sq);
        }
    }

    std::sort(sqlist.begin(), sqlist.end(), [](const Square &a, const Square &b) {
        return std::tie(a.type, a.random, a.y, a.x) < std::tie(b.type, b.random, b.y, b.x);
    });

    int nfull = 0, nempty = 0;
    if (mask) {
        for (int dy = 0; dy < 3; ++dy)
            for (int dx = 0; dx < 3; ++dx)
                if (mask & (1 << (dy * 3 + dx))) {
                    assert(setx + dx <= ctx.w);
                    assert(sety + dy <= ctx.h);
                    if ((*ctx.grid)[(sety + dy) * ctx.w + (setx + dx)])
                        ++nfull;
                    else
                        ++nempty;
                }
    } else {
        for (int y = 0; y < ctx.h; ++y)
            for (int x = 0; x < ctx.w; ++x)
                if (grid[y * ctx.w + x] == -2) {
                    if ((*ctx.grid)[y * ctx.w + x])
                        ++nfull;
                    else
                        ++nempty;
                }
    }

    std::vector<const Square *> tofill;
    std::vector<const Square *> toempty;
    for (const auto &sq : sqlist) {
        if ((*ctx.grid)[sq.y * ctx.w + sq.x])
            toempty.push_back(&sq);
        else
            tofill.push_back(&sq);
        if (static_cast<int>(tofill.size()) == nfull ||
            static_cast<int>(toempty.size()) == nempty)
            break;
    }

    std::vector<int> setlist;
    bool use_setlist = false;
    if (static_cast<int>(tofill.size()) != nfull &&
        static_cast<int>(toempty.size()) != nempty) {
        int ntoempty = static_cast<int>(toempty.size());
        assert(ntoempty != 0);
        use_setlist = true;

        if (mask) {
            for (int dy = 0; dy < 3; ++dy)
                for (int dx = 0; dx < 3; ++dx)
                    if (mask & (1 << (dy * 3 + dx))) {
                        assert(setx + dx <= ctx.w);
                        assert(sety + dy <= ctx.h);
                        if (!(*ctx.grid)[(sety + dy) * ctx.w + (setx + dx)])
                            setlist.push_back((sety + dy) * ctx.w + (setx + dx));
                    }
        } else {
            for (int y = 0; y < ctx.h; ++y)
                for (int x = 0; x < ctx.w; ++x)
                    if (grid[y * ctx.w + x] == -2 && !(*ctx.grid)[y * ctx.w + x])
                        setlist.push_back(y * ctx.w + x);
        }
        int sz = static_cast<int>(setlist.size());
        assert(sz > ntoempty);
        for (int k = 0; k < ntoempty; ++k) {
            int index = k + static_cast<int>(ctx.rs.upto(static_cast<unsigned long>(sz - k)));
            std::swap(setlist[k], setlist[index]);
        }
    }

    const auto &todo = (static_cast<int>(tofill.size()) == nfull) ? tofill : toempty;
    int dtodo = (static_cast<int>(tofill.size()) == nfull) ? +1 : -1;
    int dset = -dtodo;
    int ntodo = static_cast<int>(todo.size());

    std::vector<Perturbation> changes;
    changes.reserve(static_cast<std::size_t>(2 * ntodo));
    for (int i = 0; i < ntodo; ++i)
        changes.push_back({todo[i]->x, todo[i]->y, dtodo});

    if (use_setlist) {
        assert(&todo == &toempty);
        for (int j = 0; j < static_cast<int>(toempty.size()); ++j)
            changes.push_back({setlist[j] % ctx.w, setlist[j] / ctx.w, dset});
    } else if (mask) {
        for (int dy = 0; dy < 3; ++dy)
            for (int dx = 0; dx < 3; ++dx)
                if (mask & (1 << (dy * 3 + dx))) {
                    int currval = (*ctx.grid)[(sety + dy) * ctx.w + (setx + dx)] ? +1 : -1;
                    if (dset == -currval)
                        changes.push_back({setx + dx, sety + dy, dset});
                }
    } else {
        for (int y = 0; y < ctx.h; ++y)
            for (int x = 0; x < ctx.w; ++x)
                if (grid[y * ctx.w + x] == -2) {
                    int currval = (*ctx.grid)[y * ctx.w + x] ? +1 : -1;
                    if (dset == -currval)
                        changes.push_back({x, y, dset});
                }
    }
    assert(static_cast<int>(changes.size()) == 2 * ntodo);

    for (const auto &ch : changes) {
        int x = ch.x, y = ch.y, delta = ch.delta;
        assert((delta < 0) ^ ((*ctx.grid)[y * ctx.w + x] == 0));
        (*ctx.grid)[y * ctx.w + x] = (delta > 0) ? 1 : 0;

        for (int dy = -1; dy <= +1; ++dy) {
            for (int dx = -1; dx <= +1; ++dx) {
                if (x + dx >= 0 && x + dx < ctx.w &&
                    y + dy >= 0 && y + dy < ctx.h &&
                    grid[(y + dy) * ctx.w + (x + dx)] != -2) {
                    if (dx == 0 && dy == 0) {
                        if (delta > 0) {
                            grid[y * ctx.w + x] = -1;
                        } else {
                            int minecount = 0;
                            for (int dy2 = -1; dy2 <= +1; ++dy2)
                                for (int dx2 = -1; dx2 <= +1; ++dx2)
                                    if (x + dx2 >= 0 && x + dx2 < ctx.w &&
                                        y + dy2 >= 0 && y + dy2 < ctx.h &&
                                        (*ctx.grid)[(y + dy2) * ctx.w + (x + dx2)])
                                        ++minecount;
                            grid[y * ctx.w + x] = static_cast<signed char>(minecount);
                        }
                    } else if (grid[(y + dy) * ctx.w + (x + dx)] >= 0) {
                        grid[(y + dy) * ctx.w + (x + dx)] =
                            static_cast<signed char>(grid[(y + dy) * ctx.w + (x + dx)] + delta);
                    }
                }
            }
        }
    }

    return changes;
}

int minesolve(int w, int h, int n, std::vector<signed char> &grid,
              MineCtx &ctx, Random rs) {
    SetStore ss;
    std::deque<int> std_q;
    int nperturbs = 0;

    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (grid[y * w + x] != -2)
                std_q.push_back(y * w + x);

    while (true) {
        bool done_something = false;

        while (!std_q.empty()) {
            int i = std_q.front();
            std_q.pop_front();

            int x = i % w;
            int y = i / w;

            if (grid[i] >= 0) {
                int mines = grid[i];
                int bit = 1;
                int val = 0;
                for (int dy = -1; dy <= +1; ++dy) {
                    for (int dx = -1; dx <= +1; ++dx) {
                        if (x + dx >= 0 && x + dx < w && y + dy >= 0 && y + dy < h) {
                            if (grid[i + dy * w + dx] == -1)
                                --mines;
                            else if (grid[i + dy * w + dx] == -2)
                                val |= bit;
                        }
                        bit <<= 1;
                    }
                }
                if (val)
                    ss.add(x - 1, y - 1, val, mines);
            }

            auto list = ss.overlap(x, y, 1);
            for (SetNode *s : list) {
                int newmask = setmunge(s->x, s->y, s->mask, x, y, 1, true);
                int newmines = s->mines - (grid[i] == -1 ? 1 : 0);
                if (newmask)
                    ss.add(s->x, s->y, newmask, newmines);
                ss.remove(s);
            }
            done_something = true;
        }

        if (SetNode *s = ss.pop_todo()) {
            if (s->mines == 0 || s->mines == bitcount16(s->mask)) {
                known_squares(w, std_q, grid, ctx, s->x, s->y, s->mask, s->mines != 0);
                continue;
            }

            auto list = ss.overlap(s->x, s->y, s->mask);
            for (SetNode *s2 : list) {
                int swing = setmunge(s->x, s->y, s->mask, s2->x, s2->y, s2->mask, true);
                int s2wing = setmunge(s2->x, s2->y, s2->mask, s->x, s->y, s->mask, true);
                int swc = bitcount16(swing);
                int s2wc = bitcount16(s2wing);

                if (swc == s->mines - s2->mines || s2wc == s2->mines - s->mines) {
                    known_squares(w, std_q, grid, ctx, s->x, s->y, swing,
                                  swc == s->mines - s2->mines);
                    known_squares(w, std_q, grid, ctx, s2->x, s2->y, s2wing,
                                  s2wc == s2->mines - s->mines);
                    continue;
                }

                if (swc == 0 && s2wc != 0) {
                    assert(s2->mines > s->mines);
                    ss.add(s2->x, s2->y, s2wing, s2->mines - s->mines);
                } else if (s2wc == 0 && swc != 0) {
                    assert(s->mines > s2->mines);
                    ss.add(s->x, s->y, swing, s->mines - s2->mines);
                }
            }
            done_something = true;
        } else if (n >= 0) {
            int squaresleft = 0;
            int minesleft = n;
            for (int i = 0; i < w * h; ++i) {
                if (grid[i] == -1)
                    --minesleft;
                else if (grid[i] == -2)
                    ++squaresleft;
            }

            if (squaresleft == 0) {
                assert(minesleft == 0);
                break;
            }

            if (minesleft == 0 || minesleft == squaresleft) {
                for (int i = 0; i < w * h; ++i)
                    if (grid[i] == -2)
                        known_squares(w, std_q, grid, ctx, i % w, i / w, 1, minesleft != 0);
                continue;
            }

            constexpr int kMaxGlobalSets = 10;
            int nsets = ss.count();
            if (nsets <= kMaxGlobalSets) {
                std::array<bool, kMaxGlobalSets> setused{};
                std::array<SetNode *, kMaxGlobalSets> sets{};
                int idx = 0;
                for (auto &[k, node] : ss)
                    sets[idx++] = &node;

                int cursor = 0;
                while (true) {
                    if (cursor < nsets) {
                        bool ok = true;
                        for (int i = 0; i < cursor; ++i) {
                            if (setused[i] &&
                                setmunge(sets[cursor]->x, sets[cursor]->y, sets[cursor]->mask,
                                         sets[i]->x, sets[i]->y, sets[i]->mask, false)) {
                                ok = false;
                                break;
                            }
                        }
                        if (ok) {
                            minesleft -= sets[cursor]->mines;
                            squaresleft -= bitcount16(sets[cursor]->mask);
                        }
                        setused[cursor++] = ok;
                    } else {
                        if (squaresleft > 0 && (minesleft == 0 || minesleft == squaresleft)) {
                            for (int i = 0; i < w * h; ++i) {
                                if (grid[i] == -2) {
                                    bool outside = true;
                                    int gx = i % w, gy = i / w;
                                    for (int j = 0; j < nsets; ++j) {
                                        if (setused[j] &&
                                            setmunge(sets[j]->x, sets[j]->y, sets[j]->mask,
                                                     gx, gy, 1, false)) {
                                            outside = false;
                                            break;
                                        }
                                    }
                                    if (outside)
                                        known_squares(w, std_q, grid, ctx, gx, gy, 1, minesleft != 0);
                                }
                            }
                            done_something = true;
                            break;
                        }

                        while (--cursor >= 0 && !setused[cursor]) {}
                        if (cursor >= 0) {
                            assert(setused[cursor]);
                            minesleft += sets[cursor]->mines;
                            squaresleft += bitcount16(sets[cursor]->mask);
                            setused[cursor++] = false;
                        } else {
                            break;
                        }
                    }
                }
            }
        }

        if (done_something)
            continue;

        ++nperturbs;
        std::vector<Perturbation> changes;
        if (ss.empty()) {
            changes = mineperturb(ctx, grid, 0, 0, 0);
        } else {
            SetNode *s = ss.at_index(static_cast<int>(rs.upto(static_cast<unsigned long>(ss.count()))));
            changes = mineperturb(ctx, grid, s->x, s->y, s->mask);
        }

        if (!changes.empty()) {
            for (const auto &ch : changes) {
                if (ch.delta < 0 && grid[ch.y * w + ch.x] != -2)
                    std_q.push_back(ch.y * w + ch.x);

                auto list = ss.overlap(ch.x, ch.y, 1);
                for (SetNode *s : list) {
                    s->mines = static_cast<short>(s->mines + ch.delta);
                    ss.add_todo(s);
                }
            }
            continue;
        }

        break;
    }

    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (grid[y * w + x] == -2) {
                nperturbs = -1;
                break;
            }

    return nperturbs;
}

std::vector<std::uint8_t> minegen(int w, int h, int n, int x, int y, bool unique, Random rs) {
    std::vector<std::uint8_t> ret(static_cast<std::size_t>(w * h), 0);
    bool success = false;
    int ntries = 0;

    do {
        success = false;
        ++ntries;
        std::fill(ret.begin(), ret.end(), 0);

        {
            std::vector<int> tmp;
            tmp.reserve(static_cast<std::size_t>(w * h));
            for (int i = 0; i < h; ++i)
                for (int j = 0; j < w; ++j)
                    if (std::abs(i - y) > 1 || std::abs(j - x) > 1)
                        tmp.push_back(i * w + j);

            int k = static_cast<int>(tmp.size());
            int nn = n;
            while (nn-- > 0) {
                int i = static_cast<int>(rs.upto(static_cast<unsigned long>(k)));
                ret[tmp[i]] = 1;
                tmp[i] = tmp[--k];
            }
        }

        if (unique) {
            std::vector<signed char> solvegrid(static_cast<std::size_t>(w * h));
            std::vector<std::uint8_t> opened(static_cast<std::size_t>(w * h), 0);
            MineCtx ctx(rs);
            ctx.grid = &ret;
            ctx.opened = &opened;
            ctx.w = w;
            ctx.h = h;
            ctx.sx = x;
            ctx.sy = y;
            ctx.allow_big_perturbs = (ntries > 100);
            ctx.nperturbs_since_last_new_open = 0;

            int prevret = -2;
            while (true) {
                std::fill(solvegrid.begin(), solvegrid.end(), static_cast<signed char>(-2));
                solvegrid[y * w + x] = static_cast<signed char>(mineopen(ctx, x, y));
                assert(solvegrid[y * w + x] == 0);

                int solveret = minesolve(w, h, n, solvegrid, ctx, rs);
                if (solveret < 0 || (prevret >= 0 && solveret >= prevret)) {
                    success = false;
                    break;
                } else if (solveret == 0) {
                    success = true;
                    break;
                }
            }
        } else {
            success = true;
        }
    } while (!success);

    return ret;
}

std::string describe_layout(const std::vector<std::uint8_t> &grid, int area,
                            int x, int y, bool obfuscate) {
    std::vector<unsigned char> bmp(static_cast<std::size_t>((area + 7) / 8), 0);
    for (int i = 0; i < area; ++i) {
        if (grid[i])
            bmp[i / 8] |= static_cast<unsigned char>(0x80 >> (i % 8));
    }
    if (obfuscate)
        obfuscate_bitmap(bmp.data(), area, false);

    std::string ret = std::to_string(x) + "," + std::to_string(y) + (obfuscate ? ",m" : ",u");
    ret.reserve(ret.size() + static_cast<std::size_t>((area + 3) / 4));
    for (int i = 0; i < (area + 3) / 4; ++i) {
        int v = bmp[i / 2];
        if (i % 2 == 0)
            v >>= 4;
        ret.push_back("0123456789abcdef"[v & 0xF]);
    }
    return ret;
}

std::vector<std::uint8_t> new_mine_layout(int w, int h, int n, int x, int y, bool unique,
                                          Random rs, std::string *game_desc) {
    auto grid = minegen(w, h, n, x, y, unique, rs);
    if (game_desc)
        *game_desc = describe_layout(grid, w * h, x, y, true);
    return grid;
}

int open_square(State &state, int x, int y) {
    int w = state.w, h = state.h;

    if (state.layout->mines.empty()) {
        std::string desc;
        state.layout->mines = new_mine_layout(w, h, state.layout->n,
                                              x, y, state.layout->unique,
                                              Random(state.layout->rs), &desc);
        state.layout->startx = x;
        state.layout->starty = y;

        const char *privdesc = desc.c_str();
        while (*privdesc && std::isdigit(static_cast<unsigned char>(*privdesc))) ++privdesc;
        if (*privdesc == ',') ++privdesc;
        while (*privdesc && std::isdigit(static_cast<unsigned char>(*privdesc))) ++privdesc;
        if (*privdesc == ',') ++privdesc;
        assert(*privdesc == 'm');
        midend_supersede_game_desc(state.layout->me, desc.c_str(), privdesc);
        random_free(state.layout->rs);
        state.layout->rs = nullptr;
    }

    if (state.layout->mines[y * w + x]) {
        state.dead = true;
        state.grid(x, y) = 65;
        return -1;
    }

    state.grid(x, y) = -10;

    while (true) {
        bool done_something = false;
        for (int yy = 0; yy < h; ++yy) {
            for (int xx = 0; xx < w; ++xx) {
                if (state.grid(xx, yy) == -10) {
                    assert(!state.layout->mines[yy * w + xx]);
                    int v = 0;
                    for (int dx = -1; dx <= +1; ++dx)
                        for (int dy = -1; dy <= +1; ++dy)
                            if (xx + dx >= 0 && xx + dx < w &&
                                yy + dy >= 0 && yy + dy < h &&
                                state.layout->mines[(yy + dy) * w + (xx + dx)])
                                ++v;
                    state.grid(xx, yy) = static_cast<signed char>(v);
                    if (v == 0) {
                        for (int dx = -1; dx <= +1; ++dx)
                            for (int dy = -1; dy <= +1; ++dy)
                                if (xx + dx >= 0 && xx + dx < w &&
                                    yy + dy >= 0 && yy + dy < h &&
                                    state.grid(xx + dx, yy + dy) == -2)
                                    state.grid(xx + dx, yy + dy) = -10;
                    }
                    done_something = true;
                }
            }
        }
        if (!done_something)
            break;
    }

    if (state.dead)
        return 0;

    int nmines = 0, ncovered = 0;
    for (int yy = 0; yy < h; ++yy) {
        for (int xx = 0; xx < w; ++xx) {
            if (state.grid(xx, yy) < 0)
                ++ncovered;
            if (state.layout->mines[yy * w + xx])
                ++nmines;
        }
    }
    assert(ncovered >= nmines);
    if (ncovered == nmines) {
        for (int yy = 0; yy < h; ++yy)
            for (int xx = 0; xx < w; ++xx)
                if (state.grid(xx, yy) < 0)
                    state.grid(xx, yy) = -1;
        state.won = true;
    }

    return 0;
}

void draw_tile(Drawing dr, const DrawState &ds, int x, int y, int v, int bg) {
    int ts = ds.tilesize;
    int hw = ds.highlight_w();

    if (v < 0) {
        if (v == -22 || v == -23 || v == -24) {
            v += 20;
            dr.rect(x, y, ts, ts, bg == COL_BACKGROUND ? COL_BACKGROUND2 : bg);
            dr.line(x, y, x + ts - 1, y, COL_LOWLIGHT);
            dr.line(x, y, x, y + ts - 1, COL_LOWLIGHT);
        } else {
            std::array<int, 6> coords = {
                x + ts - 1, y + ts - 1,
                x + ts - 1, y,
                x, y + ts - 1
            };
            dr.polygon(coords, COL_LOWLIGHT, COL_LOWLIGHT);
            coords[0] = x;
            coords[1] = y;
            dr.polygon(coords, COL_HIGHLIGHT, COL_HIGHLIGHT);
            dr.rect(x + hw, y + hw, ts - 2 * hw, ts - 2 * hw, bg);
        }

        if (v == -1) {
            auto pt = [&](float dx, float dy) -> std::pair<int, int> {
                return {x + static_cast<int>(ts * dx), y + static_cast<int>(ts * dy)};
            };
            auto [p0x, p0y] = pt(0.6f, 0.35f);
            auto [p1x, p1y] = pt(0.6f, 0.7f);
            auto [p2x, p2y] = pt(0.8f, 0.8f);
            auto [p3x, p3y] = pt(0.25f, 0.8f);
            auto [p4x, p4y] = pt(0.55f, 0.7f);
            auto [p5x, p5y] = pt(0.55f, 0.35f);
            std::array<int, 12> base = {p0x, p0y, p1x, p1y, p2x, p2y, p3x, p3y, p4x, p4y, p5x, p5y};
            dr.polygon(base, COL_FLAGBASE, COL_FLAGBASE);

            auto [f0x, f0y] = pt(0.6f, 0.2f);
            auto [f1x, f1y] = pt(0.6f, 0.5f);
            auto [f2x, f2y] = pt(0.2f, 0.35f);
            std::array<int, 6> flag = {f0x, f0y, f1x, f1y, f2x, f2y};
            dr.polygon(flag, COL_FLAG, COL_FLAG);
        } else if (v == -3) {
            dr.text(x + ts / 2, y + ts / 2, FONT_VARIABLE, ts * 6 / 8,
                    ALIGN_VCENTRE | ALIGN_HCENTRE, COL_QUERY, "?");
        } else if (v == -4) {
            int c0 = ts / 4, c1 = ts - 1 - c0;
            dr.line(x + c0, y + c0, x + c1, y + c1, COL_MINE);
            dr.line(x + c0, y + c1, x + c1, y + c0, COL_MINE);
        }
    } else {
        if (v & 32) {
            bg = COL_WRONGNUMBER;
            v &= ~32;
        }
        dr.rect(x, y, ts, ts,
                (v == 65 ? COL_BANG : bg == COL_BACKGROUND ? COL_BACKGROUND2 : bg));
        dr.line(x, y, x + ts - 1, y, COL_LOWLIGHT);
        dr.line(x, y, x, y + ts - 1, COL_LOWLIGHT);

        if (v > 0 && v <= 8) {
            char str[2] = {static_cast<char>(v + '0'), '\0'};
            dr.text(x + ts / 2, y + ts / 2, FONT_VARIABLE, ts * 7 / 8,
                    ALIGN_VCENTRE | ALIGN_HCENTRE, (COL_1 - 1) + v, str);
        } else if (v >= 64) {
            int cx = x + ts / 2;
            int cy = y + ts / 2;
            int r = ts / 2 - 3;

            dr.circle(cx, cy, 5 * r / 6, COL_MINE, COL_MINE);
            dr.rect(cx - r / 6, cy - r, 2 * (r / 6) + 1, 2 * r + 1, COL_MINE);
            dr.rect(cx - r, cy - r / 6, 2 * r + 1, 2 * (r / 6) + 1, COL_MINE);
            dr.rect(cx - r / 3, cy - r / 3, r / 3, r / 4, COL_HIGHLIGHT);

            if (v == 66) {
                for (int dx = -1; dx <= +1; ++dx) {
                    dr.line(x + 3 + dx, y + 2, x + ts - 3 + dx, y + ts - 2, COL_CROSS);
                    dr.line(x + ts - 3 + dx, y + 2, x + 3 + dx, y + ts - 2, COL_CROSS);
                }
            }
        }
    }

    dr.update(x, y, ts, ts);
}

} // namespace

class MinesGame final : public Game {
public:
    const char *name() const override { return "Mines"; }
    const char *winhelp_topic() const override { return "games.mines"; }
    const char *htmlhelp_topic() const override { return "mines"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_public_desc() const override { return true; }
    bool has_encode_ui() const override { return true; }
    bool wants_statusbar() const override { return true; }
    bool is_timed() const override { return true; }
    int flags() const override {
        return BUTTON_BEATS(LEFT_BUTTON, RIGHT_BUTTON) | REQUIRE_RBUTTON;
    }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(9, 9, 10, true, -1, -1);
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<std::tuple<int, int, int>,
#ifndef SMALL_SCREEN
            6
#else
            4
#endif
        > kPresets = {{
            {9, 9, 10},
            {9, 9, 35},
            {16, 16, 40},
            {16, 16, 99},
#ifndef SMALL_SCREEN
            {30, 16, 99},
            {30, 16, 170},
#endif
        }};

        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (auto [w, h, n] : kPresets) {
            std::string title = std::to_string(w) + "x" + std::to_string(h) + ", " +
                                std::to_string(n) + " mines";
            out.push_back({std::move(title), std::make_unique<Params>(w, h, n, true, -1, -1)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string str(sv);
        const char *p = str.c_str();

        params.w = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            params.h = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        } else {
            params.h = params.w;
        }
        if (*p == 'n') {
            ++p;
            params.n = std::atoi(p);
            while (*p && (*p == '.' || std::isdigit(static_cast<unsigned char>(*p)))) ++p;
        } else {
            if (params.h > 0 && params.w > 0 && params.w <= INT_MAX / params.h)
                params.n = params.w * params.h / 10;
        }

        while (*p) {
            if (*p == 'a') {
                ++p;
                params.unique = false;
            } else if (*p == 'X') {
                ++p;
                params.first_click_x = std::atoi(p);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
            } else if (*p == 'Y') {
                ++p;
                params.first_click_y = std::atoi(p);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
            } else {
                ++p;
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (full)
            ret += "n" + std::to_string(p.n);
        if (full && !p.unique)
            ret.push_back('a');
        if (full && p.first_click_x >= 0)
            ret += "X" + std::to_string(p.first_click_x);
        if (full && p.first_click_y >= 0)
            ret += "Y" + std::to_string(p.first_click_y);
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::integer("Mines", p.n),
            ConfigField::boolean("Ensure solubility", p.unique),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        auto ret = std::make_unique<Params>();
        ret->w = std::atoi(cfg[0].sval.c_str());
        ret->h = std::atoi(cfg[1].sval.c_str());
        ret->n = std::atoi(cfg[2].sval.c_str());
        if (cfg[2].sval.find('%') != std::string::npos)
            ret->n = ret->n * (ret->w * ret->h) / 100;
        ret->unique = cfg[3].bval;
        ret->first_click_x = ret->first_click_y = -1;
        return ret;
    }

    const char *validate_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (full && p.unique && (p.w <= 2 || p.h <= 2))
            return "Width and height must both be greater than two";
        if (p.w < 1 || p.h < 1)
            return "Width and height must both be at least one";
        if (p.w > SHRT_MAX || p.h > SHRT_MAX)
            return "Neither width nor height may be unreasonably large";
#if (1 << 28) - 1 < INT_MAX
        if (p.w > ((1 << 28) - 1) / p.h)
#else
        if (p.w > INT_MAX / p.h)
#endif
            return "Width times height must not be unreasonably large";
        if (p.n < 0)
            return "Mine count may not be negative";
        if (p.n < 1)
            return "Number of mines must be greater than zero";
        if (p.n > p.w * p.h - 9)
            return "Too many mines for grid size";
        if (p.first_click_x >= p.w)
            return "First-click x coordinate must be inside the grid";
        if (p.first_click_y >= p.h)
            return "First-click y coordinate must be inside the grid";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool interactive) const override {
        const auto &p = static_cast<const Params &>(gp);
        int x = static_cast<int>(rs.upto(static_cast<unsigned long>(p.w)));
        int y = static_cast<int>(rs.upto(static_cast<unsigned long>(p.h)));

        if (p.first_click_x >= 0) x = p.first_click_x;
        if (p.first_click_y >= 0) y = p.first_click_y;

        if (!interactive) {
            std::string desc;
            (void)new_mine_layout(p.w, p.h, p.n, x, y, p.unique, rs, &desc);
            return desc;
        } else {
            std::unique_ptr<char, decltype(&::sfree)> rsdesc(random_state_encode(rs.raw()), &::sfree);
            return "r" + std::to_string(p.n) + "," + (p.unique ? "u" : "a") + "," + rsdesc.get();
        }
    }

    const char *validate_desc(const GameParams &gp, std::string_view sv) const override {
        const auto &p = static_cast<const Params &>(gp);
        int wh = p.w * p.h;
        std::string dstr(sv);
        const char *desc = dstr.c_str();

        if (*desc == 'r') {
            ++desc;
            if (!*desc || !std::isdigit(static_cast<unsigned char>(*desc)))
                return "No initial mine count in game description";
            if (std::atoi(desc) > wh - 9)
                return "Too many mines for grid size";
            while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
            if (*desc != ',')
                return "No ',' after initial x-coordinate in game description";
            ++desc;
            if (*desc != 'u' && *desc != 'a')
                return "No uniqueness specifier in game description";
            ++desc;
            if (*desc != ',')
                return "No ',' after uniqueness specifier in game description";
        } else {
            if (*desc && std::isdigit(static_cast<unsigned char>(*desc))) {
                int x = std::atoi(desc);
                if (x < 0 || x >= p.w)
                    return "Initial x-coordinate was out of range";
                while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
                if (*desc != ',')
                    return "No ',' after initial x-coordinate in game description";
                ++desc;
                if (!*desc || !std::isdigit(static_cast<unsigned char>(*desc)))
                    return "No initial y-coordinate in game description";
                int y = std::atoi(desc);
                if (y < 0 || y >= p.h)
                    return "Initial y-coordinate was out of range";
                while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
                if (*desc != ',')
                    return "No ',' after initial y-coordinate in game description";
                ++desc;
            }
            if (*desc == 'm' || *desc == 'u')
                ++desc;
            if (static_cast<int>(std::strlen(desc)) != (wh + 3) / 4)
                return "Game description is wrong length";
        }
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *me, const GameParams &gp,
                                        std::string_view sv) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto st = std::make_unique<State>();
        st->w = p.w;
        st->h = p.h;
        st->n = p.n;
        st->layout = std::make_shared<MineLayout>();
        st->grid.resize(p.w, p.h, static_cast<signed char>(-2));

        int wh = p.w * p.h;
        std::string dstr(sv);
        const char *desc = dstr.c_str();

        if (*desc == 'r') {
            ++desc;
            st->layout->n = std::atoi(desc);
            while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
            if (*desc) ++desc;
            st->layout->unique = (*desc != 'a');
            ++desc;
            if (*desc) ++desc;
            st->layout->rs = random_state_decode(desc);
            st->layout->me = me;
        } else {
            int x = -1, y = -1;
            if (*desc && std::isdigit(static_cast<unsigned char>(*desc))) {
                x = std::atoi(desc);
                while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
                if (*desc) ++desc;
                y = std::atoi(desc);
                while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
                if (*desc) ++desc;
            }

            bool masked = false;
            if (*desc == 'm') {
                masked = true;
                ++desc;
            } else if (*desc == 'u') {
                ++desc;
            }

            std::vector<unsigned char> bmp(static_cast<std::size_t>((wh + 7) / 8), 0);
            for (int i = 0; i < (wh + 3) / 4; ++i) {
                int c = desc[i];
                assert(c != 0);
                int v = 0;
                if (c >= '0' && c <= '9') v = c - '0';
                else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
                else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
                bmp[i / 2] |= static_cast<unsigned char>(v << (4 * (1 - (i % 2))));
            }

            if (masked)
                obfuscate_bitmap(bmp.data(), wh, true);

            st->layout->mines.assign(static_cast<std::size_t>(wh), 0);
            for (int i = 0; i < wh; ++i) {
                if (bmp[i / 8] & (0x80 >> (i % 8)))
                    st->layout->mines[i] = 1;
            }

            if (x >= 0 && y >= 0)
                open_square(*st, x, y);
        }

        return st;
    }

    void set_public_desc(GameState &gs, std::string_view sv) const override {
        auto &st = static_cast<State &>(gs);
        std::string pstr(sv);
        const char *pubdesc = pstr.c_str();
        int x = -1, y = -1;

        if (*pubdesc && std::isdigit(static_cast<unsigned char>(*pubdesc))) {
            x = std::atoi(pubdesc);
            while (*pubdesc && std::isdigit(static_cast<unsigned char>(*pubdesc))) ++pubdesc;
            if (*pubdesc) ++pubdesc;
            y = std::atoi(pubdesc);
        }

        if (x >= 0 && y >= 0 && x < st.w && y < st.h) {
            st.layout->startx = x;
            st.layout->starty = y;
        }
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *, const char **error) const override {
        const auto &st = static_cast<const State &>(gs);
        if (st.layout->mines.empty()) {
            if (error) *error = "Game has not been started yet";
            return std::nullopt;
        }
        return std::string("S");
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        std::string ret;
        ret.reserve(static_cast<std::size_t>((st.w + 1) * st.h));
        for (int y = 0; y < st.h; ++y) {
            for (int x = 0; x < st.w; ++x) {
                int v = st.grid(x, y);
                char ch = '?';
                if (v == 0) ch = '-';
                else if (v >= 1 && v <= 8) ch = static_cast<char>('0' + v);
                else if (v == -1) ch = '*';
                else if (v == -2 || v == -3) ch = '?';
                else if (v >= 64) ch = '!';
                ret.push_back(ch);
            }
            ret.push_back('\n');
        }
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cur_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    std::optional<std::string> encode_ui(const GameUI &gui) const override {
        const auto &ui = static_cast<const UI &>(gui);
        std::string ret = "D" + std::to_string(ui.deaths);
        if (ui.completed)
            ret.push_back('C');
        return ret;
    }

    void decode_ui(GameUI &gui, std::string_view sv, const GameState &) const override {
        auto &ui = static_cast<UI &>(gui);
        std::string enc(sv);
        int p = 0;
        std::sscanf(enc.c_str(), "D%d%n", &ui.deaths, &p);
        if (enc[p] == 'C')
            ui.completed = true;
    }

    void changed_state(GameUI &gui, const GameState &, const GameState &new_gs) const override {
        if (static_cast<const State &>(new_gs).won)
            static_cast<UI &>(gui).completed = true;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &st = static_cast<const State &>(gs);
        int cx = ui.cur_x, cy = ui.cur_y;
        int v = st.grid(cx, cy);

        if (st.dead || st.won || !ui.cur_visible) return "";
        if (button == CURSOR_SELECT2) {
            if (v == -2) return "Mark";
            if (v == -1) return "Unmark";
            return "";
        }
        if (button == CURSOR_SELECT) {
            if (v == -2 || v == -3) return "Uncover";
            if (v == 0) return "";
            int n = 0;
            for (int dy = -1; dy <= +1; ++dy)
                for (int dx = -1; dx <= +1; ++dx)
                    if (cx + dx >= 0 && cx + dx < st.w && cy + dy >= 0 && cy + dy < st.h &&
                        st.grid(cx + dx, cy + dy) == -1)
                        ++n;
            if (n == v) return "Clear";
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &from = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        if (from.dead || from.won)
            return MoveResult::none();

        int cx = ds.from_coord(x);
        int cy = ds.from_coord(y);

        auto try_uncover = [&]() -> MoveResult {
            if (from.grid(cx, cy) > 0 && ui.validradius == 1) {
                int n = 0;
                for (int dy = -1; dy <= +1; ++dy)
                    for (int dx = -1; dx <= +1; ++dx)
                        if (cx + dx >= 0 && cx + dx < from.w &&
                            cy + dy >= 0 && cy + dy < from.h &&
                            from.grid(cx + dx, cy + dy) == -1)
                            ++n;

                if (n == from.grid(cx, cy)) {
                    std::string buf;
                    for (int dy = -1; dy <= +1; ++dy) {
                        for (int dx = -1; dx <= +1; ++dx) {
                            if (cx + dx >= 0 && cx + dx < from.w &&
                                cy + dy >= 0 && cy + dy < from.h &&
                                from.grid(cx + dx, cy + dy) != -1 &&
                                !from.layout->mines.empty() &&
                                from.layout->mines[(cy + dy) * from.w + (cx + dx)]) {
                                if (!buf.empty()) buf.push_back(';');
                                buf += "O" + std::to_string(cx + dx) + "," + std::to_string(cy + dy);
                            }
                        }
                    }

                    if (!buf.empty()) {
                        ui.deaths++;
                        return MoveResult::move(std::move(buf));
                    }
                    return MoveResult::move("C" + std::to_string(cx) + "," + std::to_string(cy));
                }
            }
            return MoveResult::ui_update();
        };

        if (IS_CURSOR_MOVE(button))
            return from_c_move_sentinel(
                move_cursor(button, &ui.cur_x, &ui.cur_y, from.w, from.h, false, &ui.cur_visible));

        if (IS_CURSOR_SELECT(button)) {
            int v = from.grid(ui.cur_x, ui.cur_y);
            if (!ui.cur_visible) {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
            if (button == CURSOR_SELECT2) {
                if (v != -2 && v != -1)
                    return MoveResult::no_effect();
                return MoveResult::move("F" + std::to_string(ui.cur_x) + "," + std::to_string(ui.cur_y));
            }
            if (v == -2 || v == -3) {
                if (!from.layout->mines.empty() && from.layout->mines[ui.cur_y * from.w + ui.cur_x])
                    ui.deaths++;
                return MoveResult::move("O" + std::to_string(ui.cur_x) + "," + std::to_string(ui.cur_y));
            }
            cx = ui.cur_x;
            cy = ui.cur_y;
            ui.validradius = 1;
            return try_uncover();
        }

        if (button == LEFT_BUTTON || button == LEFT_DRAG ||
            button == MIDDLE_BUTTON || button == MIDDLE_DRAG) {
            if (cx < 0 || cx >= from.w || cy < 0 || cy >= from.h)
                return MoveResult::unused();
            ui.hx = cx;
            ui.hy = cy;
            ui.hradius = (from.grid(cx, cy) >= 0 ? 1 : 0);
            if (button == LEFT_BUTTON)
                ui.validradius = ui.hradius;
            else if (button == MIDDLE_BUTTON)
                ui.validradius = 1;
            ui.cur_visible = false;
            return MoveResult::ui_update();
        }

        if (button == RIGHT_BUTTON) {
            if (cx < 0 || cx >= from.w || cy < 0 || cy >= from.h)
                return MoveResult::unused();
            if (from.grid(cx, cy) != -2 && from.grid(cx, cy) != -1)
                return MoveResult::no_effect();
            return MoveResult::move("F" + std::to_string(cx) + "," + std::to_string(cy));
        }

        if (button == LEFT_RELEASE || button == MIDDLE_RELEASE) {
            ui.hx = ui.hy = -1;
            ui.hradius = 0;

            if (cx < 0 || cx >= from.w || cy < 0 || cy >= from.h)
                return MoveResult::ui_update();

            if (button == LEFT_RELEASE &&
                (from.grid(cx, cy) == -2 || from.grid(cx, cy) == -3) &&
                ui.validradius == 0) {
                if (!from.layout->mines.empty() && from.layout->mines[cy * from.w + cx])
                    ui.deaths++;
                return MoveResult::move("O" + std::to_string(cx) + "," + std::to_string(cy));
            }
            return try_uncover();
        }

        return MoveResult::unused();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view sv) const override {
        const auto &from = static_cast<const State &>(gs);
        if (sv == "S") {
            if (from.layout->mines.empty())
                return nullptr;
            auto ret = std::make_unique<State>(from);
            if (!ret->dead) {
                for (int yy = 0; yy < ret->h; ++yy) {
                    for (int xx = 0; xx < ret->w; ++xx) {
                        if (ret->layout->mines[yy * ret->w + xx]) {
                            ret->grid(xx, yy) = -1;
                        } else {
                            int v = 0;
                            for (int dx = -1; dx <= +1; ++dx)
                                for (int dy = -1; dy <= +1; ++dy)
                                    if (xx + dx >= 0 && xx + dx < ret->w &&
                                        yy + dy >= 0 && yy + dy < ret->h &&
                                        ret->layout->mines[(yy + dy) * ret->w + (xx + dx)])
                                        ++v;
                            ret->grid(xx, yy) = static_cast<signed char>(v);
                        }
                    }
                }
            } else {
                for (int yy = 0; yy < ret->h; ++yy) {
                    for (int xx = 0; xx < ret->w; ++xx) {
                        int pos = yy * ret->w + xx;
                        if ((ret->grid[pos] == -2 || ret->grid[pos] == -3) &&
                            ret->layout->mines[pos]) {
                            ret->grid[pos] = 64;
                        } else if (ret->grid[pos] == -1 && !ret->layout->mines[pos]) {
                            ret->grid[pos] = 66;
                        }
                    }
                }
            }
            ret->used_solve = true;
            return ret;
        }

        if (from.dead)
            return nullptr;
        auto ret = std::make_unique<State>(from);
        std::string mstr(sv);
        const char *move = mstr.c_str();
        int cx = 0, cy = 0;

        while (*move) {
            if (move[0] == 'F' &&
                std::sscanf(move + 1, "%d,%d", &cx, &cy) == 2 &&
                cx >= 0 && cx < from.w && cy >= 0 && cy < from.h &&
                (ret->grid(cx, cy) == -1 || ret->grid(cx, cy) == -2)) {
                ret->grid(cx, cy) = static_cast<signed char>(ret->grid(cx, cy) ^ (-2 ^ -1));
            } else if (move[0] == 'O' &&
                       std::sscanf(move + 1, "%d,%d", &cx, &cy) == 2 &&
                       cx >= 0 && cx < from.w && cy >= 0 && cy < from.h) {
                open_square(*ret, cx, cy);
            } else if (move[0] == 'C' &&
                       std::sscanf(move + 1, "%d,%d", &cx, &cy) == 2 &&
                       cx >= 0 && cx < from.w && cy >= 0 && cy < from.h) {
                for (int dy = -1; dy <= +1; ++dy)
                    for (int dx = -1; dx <= +1; ++dx)
                        if (cx + dx >= 0 && cx + dx < ret->w &&
                            cy + dy >= 0 && cy + dy < ret->h &&
                            (ret->grid(cx + dx, cy + dy) == -2 ||
                             ret->grid(cx + dx, cy + dy) == -3))
                            open_square(*ret, cx + dx, cy + dy);
            } else {
                return nullptr;
            }

            while (*move && *move != ';') ++move;
            if (*move) ++move;
        }
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int border = DrawState::border_for(tilesize);
        x = border * 2 + tilesize * p.w;
        y = border * 2 + tilesize * p.h;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3];
        frontend_default_colour(fe, bg);

        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_BACKGROUND2] = {bg[0] * 19.0f / 20.0f, bg[1] * 19.0f / 20.0f, bg[2] * 19.0f / 20.0f};
        ret[COL_1] = {0.0f, 0.0f, 1.0f};
        ret[COL_2] = {0.0f, 0.5f, 0.0f};
        ret[COL_3] = {1.0f, 0.0f, 0.0f};
        ret[COL_4] = {0.0f, 0.0f, 0.5f};
        ret[COL_5] = {0.5f, 0.0f, 0.0f};
        ret[COL_6] = {0.0f, 0.5f, 0.5f};
        ret[COL_7] = {0.0f, 0.0f, 0.0f};
        ret[COL_8] = {0.5f, 0.5f, 0.5f};
        ret[COL_MINE] = {0.0f, 0.0f, 0.0f};
        ret[COL_BANG] = {1.0f, 0.0f, 0.0f};
        ret[COL_CROSS] = {1.0f, 0.0f, 0.0f};
        ret[COL_FLAG] = {1.0f, 0.0f, 0.0f};
        ret[COL_FLAGBASE] = {0.0f, 0.0f, 0.0f};
        ret[COL_QUERY] = {0.0f, 0.0f, 0.0f};
        ret[COL_HIGHLIGHT] = {1.0f, 1.0f, 1.0f};
        ret[COL_LOWLIGHT] = {bg[0] * 2.0f / 3.0f, bg[1] * 2.0f / 3.0f, bg[2] * 2.0f / 3.0f};
        ret[COL_WRONGNUMBER] = {1.0f, 0.6f, 0.6f};
        ret[COL_CURSOR] = {ret[COL_HIGHLIGHT].r, ret[COL_HIGHLIGHT].r / 2.0f, ret[COL_HIGHLIGHT].r / 2.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = st.w;
        ds->h = st.h;
        ds->grid.resize(st.w, st.h, static_cast<signed char>(-99));
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        int bg = COL_BACKGROUND;
        if (flashtime > 0.0f) {
            int frame = static_cast<int>(flashtime / kFlashFrame);
            if (frame % 2)
                bg = ui.flash_is_death ? COL_BACKGROUND : COL_LOWLIGHT;
            else
                bg = ui.flash_is_death ? COL_BANG : COL_HIGHLIGHT;
        }

        if (!ds.started) {
            int ohw = ds.outer_highlight_w();
            int ts = ds.tilesize;
            std::array<int, 10> coords = {
                ds.coord(st.w) + ohw - 1, ds.coord(st.h) + ohw - 1,
                ds.coord(st.w) + ohw - 1, ds.coord(0) - ohw,
                ds.coord(st.w) + ohw - 1 - ts, ds.coord(0) - ohw + ts,
                ds.coord(0) - ohw + ts, ds.coord(st.h) + ohw - 1 - ts,
                ds.coord(0) - ohw, ds.coord(st.h) + ohw - 1
            };
            dr.polygon(coords, COL_HIGHLIGHT, COL_HIGHLIGHT);
            coords[0] = ds.coord(0) - ohw;
            coords[1] = ds.coord(0) - ohw;
            dr.polygon(coords, COL_LOWLIGHT, COL_LOWLIGHT);
            ds.started = true;
        }

        int cx = ui.cur_visible ? ui.cur_x : -1;
        int cy = ui.cur_visible ? ui.cur_y : -1;
        bool cmoved = (cx != ds.cur_x || cy != ds.cur_y);

        int mines = 0, markers = 0, closed = 0;
        for (int y = 0; y < ds.h; ++y) {
            for (int x = 0; x < ds.w; ++x) {
                int v = st.grid(x, y);
                bool cc = false;

                if (v < 0) ++closed;
                if (v == -1) ++markers;
                if (!st.layout->mines.empty() && st.layout->mines[y * ds.w + x])
                    ++mines;

                if (v >= 0 && v <= 8) {
                    int flags = 0;
                    for (int dy = -1; dy <= +1; ++dy)
                        for (int dx = -1; dx <= +1; ++dx) {
                            int nx = x + dx, ny = y + dy;
                            if (nx >= 0 && nx < ds.w && ny >= 0 && ny < ds.h &&
                                st.grid(nx, ny) == -1)
                                ++flags;
                        }
                    if (flags > v)
                        v |= 32;
                }

                if (v == -2 && x == st.layout->startx && y == st.layout->starty)
                    v = -4;

                if ((v == -2 || v == -3 || v == -4) &&
                    std::abs(x - ui.hx) <= ui.hradius && std::abs(y - ui.hy) <= ui.hradius)
                    v -= 20;

                if (cmoved && ((x == cx && y == cy) || (x == ds.cur_x && y == ds.cur_y)))
                    cc = true;

                if (ds.grid(x, y) != v || bg != ds.bg || cc) {
                    draw_tile(dr, ds, ds.coord(x), ds.coord(y), v,
                              (x == cx && y == cy) ? COL_CURSOR : bg);
                    ds.grid(x, y) = static_cast<signed char>(v);
                }
            }
        }
        ds.bg = bg;
        ds.cur_x = cx;
        ds.cur_y = cy;

        if (st.layout->mines.empty())
            mines = st.layout->n;

        std::string statusbar;
        if (st.dead) {
            statusbar = "DEAD!";
        } else if (st.won) {
            statusbar = st.used_solve ? "Auto-solved." : "COMPLETED!";
        } else {
            int safe_closed = closed - mines;
            statusbar = "Marked: " + std::to_string(markers) + " / " + std::to_string(mines);
            if (safe_closed > 0 && safe_closed <= 9) {
                if (safe_closed == 1)
                    statusbar += " (1 safe square remains)";
                else
                    statusbar += " (" + std::to_string(safe_closed) + " safe squares remain)";
            }
        }
        if (ui.deaths)
            statusbar += "  Deaths: " + std::to_string(ui.deaths);
        dr.status_bar(statusbar);
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int dir, GameUI *gui) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        auto &ui = *static_cast<UI *>(gui);

        if (oldst.used_solve || newst.used_solve)
            return 0.0f;
        if (dir > 0 && !oldst.dead && !oldst.won) {
            if (newst.dead) {
                ui.flash_is_death = true;
                return 3.0f * kFlashFrame;
            }
            if (newst.won) {
                ui.flash_is_death = false;
                return 2.0f * kFlashFrame;
            }
        }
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
        const auto &st = static_cast<const State &>(gs);
        return st.won ? (st.used_solve ? -1 : +1) : 0;
    }

    bool timing_state(const GameState &gs, GameUI *gui) const override {
        const auto &st = static_cast<const State &>(gs);
        const auto &ui = *static_cast<const UI *>(gui);
        return !(st.dead || st.won || ui.completed || st.layout->mines.empty());
    }
};

} // namespace puzzles::mines_game

PUZZLES_REGISTER_GAME(mines, puzzles::mines_game::MinesGame)

#ifdef STANDALONE_OBFUSCATOR

int main(int argc, char **argv) {
    using namespace puzzles::mines_game;
    MinesGame game;
    const char *progname = argv[0];
    char *id = nullptr;

    while (--argc > 0) {
        char *p = *++argv;
        if (*p == '-') {
            std::fprintf(stderr, "%s: unrecognised option `%s'\n", progname, p);
            return 1;
        } else {
            id = p;
        }
    }

    if (!id) {
        std::fprintf(stderr, "usage: %s <game_id>\n", progname);
        return 1;
    }

    char *desc = std::strchr(id, ':');
    if (!desc) {
        std::fprintf(stderr, "%s: game id expects a colon in it\n", progname);
        return 1;
    }
    *desc++ = '\0';

    auto gp = game.default_params();
    game.decode_params(*gp, id);
    if (const char *err = game.validate_desc(*gp, desc)) {
        std::fprintf(stderr, "%s: %s\n", progname, err);
        return 1;
    }

    auto gs = game.new_game(nullptr, *gp, desc);
    const auto &p = static_cast<const Params &>(*gp);
    const auto &s = static_cast<const State &>(*gs);

    int x = std::atoi(desc);
    while (*desc && *desc != ',') ++desc;
    if (*desc) ++desc;
    int y = std::atoi(desc);
    while (*desc && *desc != ',') ++desc;
    if (*desc) ++desc;

    std::string out = describe_layout(s.layout->mines, p.w * p.h, x, y, (*desc != 'm'));
    std::printf("%s:%s\n", id, out.c_str());
    return 0;
}

#endif
