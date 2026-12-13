/*
 * rect.cpp: Puzzle from nikoli.co.jp. You have a square grid with
 * numbers in some squares; you must divide the square grid up into
 * variously sized rectangles, such that every rectangle contains
 * exactly one numbered square and the area of each rectangle is
 * equal to the number contained in it.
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
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace puzzles::rect_game {

constexpr int kPreferredTileSize = 24;
constexpr float kCornerTolerance = 0.15f;
constexpr float kCentreTolerance = 0.15f;
constexpr float kFlashTime = 0.13f;

constexpr unsigned long kFlagCorrect = 1UL << 16;
constexpr unsigned long kFlagCursor  = 1UL << 17;

enum Colour {
    COL_BACKGROUND,
    COL_CORRECT,
    COL_LINE,
    COL_TEXT,
    COL_GRID,
    COL_DRAG,
    COL_DRAGERASE,
    COL_CURSOR,
    NCOLOURS
};

struct Params : Cloneable<Params, GameParams> {
    int w = 7;
    int h = 7;
    float expandfactor = 0.0f;
    bool unique = true;

    Params() = default;
    Params(int w_, int h_, float ef_ = 0.0f, bool u_ = true)
        : w(w_), h(h_), expandfactor(ef_), unique(u_) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    Grid2D<int> grid;               // contains the numbers
    Grid2D<unsigned char> vedge;    // w x h (valid for x >= 1)
    Grid2D<unsigned char> hedge;    // w x h (valid for y >= 1)
    bool completed = false;
    bool cheated = false;
    Grid2D<unsigned char> correct;

    bool in_range(int x, int y) const noexcept {
        return x >= 0 && x < w && y >= 0 && y < h;
    }
    bool in_hrange(int x, int y) const noexcept {
        return x >= 0 && x < w && y >= 1 && y < h;
    }
    bool in_vrange(int x, int y) const noexcept {
        return x >= 1 && x < w && y >= 0 && y < h;
    }
};

struct UI : GameUI {
    int drag_start_x = -1;
    int drag_start_y = -1;
    int drag_end_x = -1;
    int drag_end_y = -1;
    bool dragged = false;
    bool erasing = false;
    int x1 = -1;
    int y1 = -1;
    int x2 = -1;
    int y2 = -1;
    int cur_x = 0;
    int cur_y = 0;
    bool cur_visible = false;
    bool cur_dragging = false;

    void reset_drag() noexcept {
        drag_start_x = -1;
        drag_start_y = -1;
        drag_end_x = -1;
        drag_end_y = -1;
        x1 = -1;
        y1 = -1;
        x2 = -1;
        y2 = -1;
        dragged = false;
    }
};

struct DrawState : GameDrawState {
    bool started = false;
    int w = 0;
    int h = 0;
    int tilesize = 0;
    Grid2D<unsigned long> visible;

    static int border_for(int ts) noexcept {
#ifdef SMALL_SCREEN
        (void)ts;
        return 2;
#else
        return ts * 3 / 4;
#endif
    }
    int border() const noexcept { return border_for(tilesize); }
    int coord(int c) const noexcept { return c * tilesize + border(); }
    float from_coord(float c) const noexcept {
        return (c - static_cast<float>(border())) / static_cast<float>(tilesize);
    }
};

namespace {

struct Point {
    int x = 0;
    int y = 0;
};

struct Rect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

struct NumberData {
    int area = 0;
    std::vector<Point> points;
};

int edge_colour(int k) noexcept {
    return (k == 1) ? COL_LINE : (k == 2) ? COL_DRAG : COL_DRAGERASE;
}

MoveResult from_cursor_ret(char *r) noexcept {
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    return MoveResult::none();
}

/* ----------------------------------------------------------------------
 * Solver for Rectangles games.
 */

void remove_rect_placement(int w, int h,
                           std::vector<std::vector<Rect>> &rectpositions,
                           std::vector<int> &overlaps,
                           int rectnum, int placement) {
    const Rect &r = rectpositions[rectnum][placement];
#ifdef SOLVER_DIAGNOSTICS
    std::printf("ruling out rect %d placement at %d,%d w=%d h=%d\n",
                rectnum, r.x, r.y, r.w, r.h);
#endif
    for (int yy = 0; yy < r.h; ++yy) {
        int y = yy + r.y;
        for (int xx = 0; xx < r.w; ++xx) {
            int x = xx + r.x;
            int &ov = overlaps[(rectnum * h + y) * w + x];
            assert(ov != 0);
            if (ov > 0) --ov;
        }
    }

    auto &list = rectpositions[rectnum];
    if (placement < static_cast<int>(list.size()) - 1)
        list[placement] = list.back();
    list.pop_back();
}

void remove_number_placement(NumberData &number, int idx, Grid2D<int> &rectbyplace) {
    rectbyplace(number.points[idx].x, number.points[idx].y) = -1;
    if (idx < static_cast<int>(number.points.size()) - 1)
        number.points[idx] = number.points.back();
    number.points.pop_back();
}

/*
 * Returns 0 for failure to solve due to inconsistency; 1 for
 * success; 2 for failure to complete a solution due to either
 * ambiguity or it being too difficult.
 */
int rect_solver(int w, int h, std::vector<NumberData> &numbers,
                Grid2D<unsigned char> *hedge, Grid2D<unsigned char> *vedge,
                Random *rs) {
    const int nrects = static_cast<int>(numbers.size());
    std::vector<std::vector<Rect>> rectpositions(static_cast<std::size_t>(nrects));

    for (int i = 0; i < nrects; ++i) {
        int area = numbers[i].area;
        int minx = w, miny = h, maxx = -1, maxy = -1;
        for (const auto &pt : numbers[i].points) {
            minx = std::min(minx, pt.x);
            miny = std::min(miny, pt.y);
            maxx = std::max(maxx, pt.x);
            maxy = std::max(maxy, pt.y);
        }

        for (int rw = 1; rw <= area && rw <= w; ++rw) {
            if (area % rw) continue;
            int rh = area / rw;
            if (rh > h) continue;

            for (int y = miny - rh + 1; y <= maxy; ++y) {
                if (y < 0 || y + rh > h) continue;
                for (int x = minx - rw + 1; x <= maxx; ++x) {
                    if (x < 0 || x + rw > w) continue;

                    bool found = false;
                    for (const auto &pt : numbers[i].points) {
                        if (pt.x >= x && pt.x < x + rw &&
                            pt.y >= y && pt.y < y + rh) {
                            found = true;
                            break;
                        }
                    }
                    if (found) {
                        rectpositions[i].push_back({x, y, rw, rh});
#ifdef SOLVER_DIAGNOSTICS
                        std::printf("rect %d [area %d]: candidate position at %d,%d w=%d h=%d\n",
                                    i, area, x, y, rw, rh);
#endif
                    }
                }
            }
        }
    }

    std::vector<int> overlaps(static_cast<std::size_t>(nrects) * static_cast<std::size_t>(w) *
                              static_cast<std::size_t>(h), 0);
    for (int i = 0; i < nrects; ++i) {
        for (const auto &r : rectpositions[i]) {
            for (int yy = 0; yy < r.h; ++yy)
                for (int xx = 0; xx < r.w; ++xx)
                    overlaps[(i * h + yy + r.y) * w + xx + r.x]++;
        }
    }

    Grid2D<int> rectbyplace(w, h, -1);
    for (int i = 0; i < nrects; ++i) {
        for (const auto &pt : numbers[i].points) {
            assert(rectbyplace(pt.x, pt.y) == -1);
            rectbyplace(pt.x, pt.y) = i;
        }
    }

    std::vector<int> workspace(static_cast<std::size_t>(nrects), 0);

    bool stop_inconsistent = false;
    while (!stop_inconsistent) {
        bool done_something = false;

        // Housekeeping: rectangles whose number has only one candidate position left.
        for (int i = 0; i < nrects && !stop_inconsistent; ++i) {
            if (numbers[i].points.size() == 1) {
                int x = numbers[i].points[0].x;
                int y = numbers[i].points[0].y;
                if (overlaps[(i * h + y) * w + x] >= -1) {
                    if (overlaps[(i * h + y) * w + x] <= 0) {
                        stop_inconsistent = true;
                        break;
                    }
                    for (int j = 0; j < nrects; ++j)
                        overlaps[(j * h + y) * w + x] = -1;
                    overlaps[(i * h + y) * w + x] = -2;
                }
            }
        }
        if (stop_inconsistent) break;

        // Intersection of all possible placements for each rectangle.
        for (int i = 0; i < nrects && !stop_inconsistent; ++i) {
            int minx = 0, miny = 0, maxx = w, maxy = h;
            for (const auto &r : rectpositions[i]) {
                minx = std::max(minx, r.x);
                miny = std::max(miny, r.y);
                maxx = std::min(maxx, r.x + r.w);
                maxy = std::min(maxy, r.y + r.h);
            }
            for (int yy = miny; yy < maxy && !stop_inconsistent; ++yy) {
                for (int xx = minx; xx < maxx; ++xx) {
                    if (overlaps[(i * h + yy) * w + xx] >= -1) {
                        if (overlaps[(i * h + yy) * w + xx] <= 0) {
                            stop_inconsistent = true;
                            break;
                        }
                        for (int j = 0; j < nrects; ++j)
                            overlaps[(j * h + yy) * w + xx] = -1;
                        overlaps[(i * h + yy) * w + xx] = -2;
                    }
                }
            }
        }
        if (stop_inconsistent) break;

        // Rectangle-focused deduction.
        for (int i = 0; i < nrects; ++i) {
            for (int j = 0; j < static_cast<int>(rectpositions[i].size()); ++j) {
                bool del = false;
                std::fill(workspace.begin(), workspace.end(), 0);
                const Rect &r = rectpositions[i][j];

                for (int yy = 0; yy < r.h; ++yy) {
                    int y = yy + r.y;
                    for (int xx = 0; xx < r.w; ++xx) {
                        int x = xx + r.x;
                        if (overlaps[(i * h + y) * w + x] == -1)
                            del = true;
                        int rp = rectbyplace(x, y);
                        if (rp != -1)
                            workspace[rp]++;
                    }
                }

                if (!del) {
                    for (int k = 0; k < nrects; ++k) {
                        if (k != i && workspace[k] == static_cast<int>(numbers[k].points.size())) {
                            del = true;
                            break;
                        }
                    }
                    if (!del && workspace[i] == 0)
                        del = true;
                }

                if (del) {
                    remove_rect_placement(w, h, rectpositions, overlaps, i, j);
                    --j;
                    done_something = true;
                }
            }
        }

        // Square-focused deduction.
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (overlaps[y * w + x] < 0) continue;

                int n = 0, idx = -1;
                for (int i = 0; i < nrects; ++i) {
                    if (overlaps[(i * h + y) * w + x] > 0) {
                        ++n;
                        idx = i;
                    }
                }

                if (n == 1) {
                    for (int j = 0; j < static_cast<int>(rectpositions[idx].size()); ++j) {
                        const Rect &r = rectpositions[idx][j];
                        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
                            continue;
                        remove_rect_placement(w, h, rectpositions, overlaps, idx, j);
                        --j;
                        done_something = true;
                    }
                }
            }
        }

        if (done_something) continue;

        // Winnow number placements when generating a puzzle.
        if (rs) {
            struct Rpn { int rect; int placement; int number; };
            std::vector<Rpn> rpns;

            for (int i = 0; i < nrects; ++i) {
                for (int j = 0; j < static_cast<int>(rectpositions[i].size()); ++j) {
                    const Rect &r = rectpositions[i][j];
                    for (int yy = 0; yy < r.h; ++yy) {
                        int y = yy + r.y;
                        for (int xx = 0; xx < r.w; ++xx) {
                            int x = xx + r.x;
                            int rp = rectbyplace(x, y);
                            if (rp >= 0 && rp != i)
                                rpns.push_back({i, j, rp});
                        }
                    }
                }
            }

            if (!rpns.empty()) {
                int chosen = static_cast<int>(rs->upto(static_cast<unsigned long>(rpns.size())));
                Rpn rpn = rpns[chosen];
                Rect r = rectpositions[rpn.rect][rpn.placement];
                int k = rpn.number;

                for (int m = 0; m < static_cast<int>(numbers[k].points.size()); ++m) {
                    int x = numbers[k].points[m].x;
                    int y = numbers[k].points[m].y;
                    if (x < r.x || x >= r.x + r.w || y < r.y || y >= r.y + r.h) {
                        remove_number_placement(numbers[k], m, rectbyplace);
                        --m;
                        done_something = true;
                    }
                }
            }
        }

        if (!done_something) break;
    }

    int ret = 1;
    for (int i = 0; i < nrects; ++i) {
        if (rectpositions[i].empty()) {
            ret = 0;
        } else if (rectpositions[i].size() > 1) {
            ret = 2;
        } else if (hedge && vedge) {
            const Rect &r = rectpositions[i][0];
            for (int y = 0; y < r.h; ++y) {
                if (r.x > 0)
                    (*vedge)(r.x, r.y + y) = 1;
                if (r.x + r.w < w)
                    (*vedge)(r.x + r.w, r.y + y) = 1;
            }
            for (int x = 0; x < r.w; ++x) {
                if (r.y > 0)
                    (*hedge)(r.x + x, r.y) = 1;
                if (r.y + r.h < h)
                    (*hedge)(r.x + x, r.y + r.h) = 1;
            }
        }
    }

    return ret;
}

/* ----------------------------------------------------------------------
 * Grid generation helpers.
 */

void enum_rects(int pw, int ph, const Grid2D<int> &grid, Rect *r, int &n,
                int sx, int sy, std::vector<int> &scratch) {
    int maxarea = std::max(pw * ph / 6, 2);

    int *top = scratch.data();
    int *bottom = scratch.data() + pw;
    for (int dy = -1; dy <= +1; dy += 2) {
        int *arr = (dy == -1 ? top : bottom);
        for (int dx = -1; dx <= +1; dx += 2) {
            for (int x = sx; x >= 0 && x < pw; x += dx) {
                arr[x] = -2 * ph * dy;
                for (int y = sy; y >= 0 && y < ph; y += dy) {
                    if (grid(x, y) == -1 && (x == sx || dy * y <= dy * arr[x - dx]))
                        arr[x] = y;
                    else
                        break;
                }
            }
        }
    }

    int realmaxarea = 0;
    for (int x = 0; x < pw; ++x) {
        int rh = bottom[x] - top[x] + 1;
        if (rh <= 0) continue;

        int dx = (x > sx ? -1 : +1);
        int x2 = x;
        for (; x2 >= 0 && x2 < pw; x2 += dx)
            if (bottom[x2] < bottom[x] || top[x2] > top[x])
                break;

        int rw = std::abs(x2 - x);
        realmaxarea = std::max(realmaxarea, rw * rh);
    }
    realmaxarea = std::min(realmaxarea, maxarea);

    int mw = pw - 1;
    if (mw < 3) ++mw;
    int mh = ph - 1;
    if (mh < 3) ++mh;

    int index = 0;
    for (int rw = 1; rw <= mw; ++rw) {
        for (int rh = 1; rh <= mh; ++rh) {
            if (rw * rh > realmaxarea || rw * rh == 1) continue;
            for (int x = std::max(sx - rw + 1, 0); x <= std::min(sx, pw - rw); ++x) {
                for (int y = std::max(sy - rh + 1, 0); y <= std::min(sy, ph - rh); ++y) {
                    if (top[x] <= y && top[x + rw - 1] <= y &&
                        bottom[x] >= y + rh - 1 && bottom[x + rw - 1] >= y + rh - 1) {
                        if (r && index == n) {
                            *r = {x, y, rw, rh};
                            return;
                        }
                        ++index;
                    }
                }
            }
        }
    }

    assert(!r);
    n = index;
}

void place_rect(Grid2D<int> &grid, Rect r) {
    int idx = r.y * grid.width() + r.x;
    for (int x = r.x; x < r.x + r.w; ++x)
        for (int y = r.y; y < r.y + r.h; ++y)
            grid(x, y) = idx;
}

Rect find_rect(const Grid2D<int> &grid, int x, int y) {
    int idx = grid(x, y);
    if (idx < 0) return {x, y, 1, 1};

    int pw = grid.width(), ph = grid.height();
    y = idx / pw;
    x = idx % pw;

    int w = 1;
    while (x + w < pw && grid(x + w, y) == idx) ++w;
    int h = 1;
    while (y + h < ph && grid(x, y + h) == idx) ++h;
    return {x, y, w, h};
}

Grid2D<unsigned char> get_correct(const State &st) {
    Grid2D<unsigned char> ret(st.w, st.h, 0xFF);

    for (int x = 0; x < st.w; ++x) {
        for (int y = 0; y < st.h; ++y) {
            if (ret(x, y) != 0xFF) continue;

            int rw = 1;
            while (x + rw < st.w && !st.vedge(x + rw, y)) ++rw;
            int rh = 1;
            while (y + rh < st.h && !st.hedge(x, y + rh)) ++rh;

            bool valid = true;
            for (int xx = x; xx < x + rw; ++xx) {
                for (int yy = y; yy <= y + rh; ++yy) {
                    bool e = !st.in_hrange(xx, yy) || st.hedge(xx, yy) != 0;
                    bool ec = (yy == y || yy == y + rh);
                    if (e != ec) valid = false;
                }
            }
            for (int yy = y; yy < y + rh; ++yy) {
                for (int xx = x; xx <= x + rw; ++xx) {
                    bool e = !st.in_vrange(xx, yy) || st.vedge(xx, yy) != 0;
                    bool ec = (xx == x || xx == x + rw);
                    if (e != ec) valid = false;
                }
            }

            if (!valid) {
                ret(x, y) = 0;
                continue;
            }

            int num = 0, area = 0;
            for (int xx = x; xx < x + rw; ++xx) {
                for (int yy = y; yy < y + rh; ++yy) {
                    ++area;
                    if (st.grid(xx, yy)) {
                        if (num > 0) valid = false;
                        num = st.grid(xx, yy);
                    }
                }
            }
            if (num != area) valid = false;

            for (int xx = x; xx < x + rw; ++xx)
                for (int yy = y; yy < y + rh; ++yy)
                    ret(xx, yy) = valid ? 1 : 0;
        }
    }

    return ret;
}

void coord_round(float x, float y, int &xr, int &yr) {
    float xs = std::floor(x) + 0.5f;
    float ys = std::floor(y) + 0.5f;
    float xv = std::floor(x + 0.5f);
    float yv = std::floor(y + 0.5f);

    float dx = std::fabs(x - xv);
    float dy = std::fabs(y - yv);
    float dist = std::max(dx, dy);
    if (dist < kCornerTolerance) {
        xr = 2 * static_cast<int>(xv);
        yr = 2 * static_cast<int>(yv);
    } else {
        dx = std::fabs(x - xs);
        dy = std::fabs(y - ys);
        dist = std::max(dx, dy);
        if (dist < kCentreTolerance) {
            xr = 1 + 2 * static_cast<int>(xs);
            yr = 1 + 2 * static_cast<int>(ys);
        } else if (dx > dy) {
            xr = 2 * static_cast<int>(xv);
            yr = 1 + 2 * static_cast<int>(std::floor(ys));
        } else {
            xr = 1 + 2 * static_cast<int>(std::floor(xs));
            yr = 2 * static_cast<int>(yv);
        }
    }
}

bool grid_draw_rect(const State &st,
                    Grid2D<unsigned char> &hedge, Grid2D<unsigned char> &vedge,
                    unsigned char c, bool really, bool outline,
                    int x1, int y1, int x2, int y2) {
    bool changed = false;

    for (int x = x1; x < x2; ++x) {
        for (int y = y1; y <= y2; ++y) {
            if (st.in_hrange(x, y)) {
                unsigned char val = hedge(x, y);
                if (y == y1 || y == y2) {
                    if (!outline) continue;
                    val = c;
                } else if (c == 1) {
                    val = 0;
                }
                if (hedge(x, y) != val) changed = true;
                if (really) hedge(x, y) = val;
            }
        }
    }

    for (int y = y1; y < y2; ++y) {
        for (int x = x1; x <= x2; ++x) {
            if (st.in_vrange(x, y)) {
                unsigned char val = vedge(x, y);
                if (x == x1 || x == x2) {
                    if (!outline) continue;
                    val = c;
                } else if (c == 1) {
                    val = 0;
                }
                if (vedge(x, y) != val) changed = true;
                if (really) vedge(x, y) = val;
            }
        }
    }

    return changed;
}

bool grid_would_draw_rect(const State &st,
                          const Grid2D<unsigned char> &hedge,
                          const Grid2D<unsigned char> &vedge,
                          unsigned char c, bool outline,
                          int x1, int y1, int x2, int y2) {
    for (int x = x1; x < x2; ++x) {
        for (int y = y1; y <= y2; ++y) {
            if (st.in_hrange(x, y)) {
                unsigned char val = hedge(x, y);
                if (y == y1 || y == y2) {
                    if (!outline) continue;
                    val = c;
                } else if (c == 1) {
                    val = 0;
                }
                if (hedge(x, y) != val) return true;
            }
        }
    }
    for (int y = y1; y < y2; ++y) {
        for (int x = x1; x <= x2; ++x) {
            if (st.in_vrange(x, y)) {
                unsigned char val = vedge(x, y);
                if (x == x1 || x == x2) {
                    if (!outline) continue;
                    val = c;
                } else if (c == 1) {
                    val = 0;
                }
                if (vedge(x, y) != val) return true;
            }
        }
    }
    return false;
}

void draw_tile(Drawing dr, const DrawState &ds, const State &st,
               int x, int y,
               const Grid2D<unsigned char> &hedge,
               const Grid2D<unsigned char> &vedge,
               const Grid2D<unsigned char> &corners,
               unsigned long bgflags) {
    int ts = ds.tilesize;
    int cx = ds.coord(x), cy = ds.coord(y);

    dr.rect(cx, cy, ts + 1, ts + 1, COL_GRID);
    dr.rect(cx + 1, cy + 1, ts - 1, ts - 1,
            (bgflags & kFlagCursor) ? COL_CURSOR :
            (bgflags & kFlagCorrect) ? COL_CORRECT : COL_BACKGROUND);

    if (st.grid(x, y)) {
        dr.text(cx + ts / 2, cy + ts / 2, FONT_VARIABLE, ts / 2,
                ALIGN_HCENTRE | ALIGN_VCENTRE, COL_TEXT,
                std::to_string(st.grid(x, y)));
    }

    if (!st.in_hrange(x, y) || hedge(x, y))
        dr.rect(cx, cy, ts + 1, 2,
                st.in_hrange(x, y) ? edge_colour(hedge(x, y)) : COL_LINE);
    if (!st.in_hrange(x, y + 1) || hedge(x, y + 1))
        dr.rect(cx, cy + ts - 1, ts + 1, 2,
                st.in_hrange(x, y + 1) ? edge_colour(hedge(x, y + 1)) : COL_LINE);
    if (!st.in_vrange(x, y) || vedge(x, y))
        dr.rect(cx, cy, 2, ts + 1,
                st.in_vrange(x, y) ? edge_colour(vedge(x, y)) : COL_LINE);
    if (!st.in_vrange(x + 1, y) || vedge(x + 1, y))
        dr.rect(cx + ts - 1, cy, 2, ts + 1,
                st.in_vrange(x + 1, y) ? edge_colour(vedge(x + 1, y)) : COL_LINE);

    if (corners(x, y))
        dr.rect(cx, cy, 2, 2, edge_colour(corners(x, y)));
    if (x + 1 < st.w && corners(x + 1, y))
        dr.rect(cx + ts - 1, cy, 2, 2, edge_colour(corners(x + 1, y)));
    if (y + 1 < st.h && corners(x, y + 1))
        dr.rect(cx, cy + ts - 1, 2, 2, edge_colour(corners(x, y + 1)));
    if (x + 1 < st.w && y + 1 < st.h && corners(x + 1, y + 1))
        dr.rect(cx + ts - 1, cy + ts - 1, 2, 2, edge_colour(corners(x + 1, y + 1)));

    dr.update(cx, cy, ts + 1, ts + 1);
}

} // namespace

class RectGame final : public Game {
public:
    const char *name() const override { return "Rectangles"; }
    const char *winhelp_topic() const override { return "games.rectangles"; }
    const char *htmlhelp_topic() const override { return "rect"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool can_print() const override { return true; }
    bool wants_statusbar() const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(7, 7, 0.0f, true);
    }

    std::vector<Preset> presets() const override {
        static constexpr int kSizes[] = {
            7, 9, 11, 13, 15,
#ifndef SMALL_SCREEN
            17, 19,
#endif
        };
        std::vector<Preset> out;
        for (int s : kSizes) {
            out.push_back({std::to_string(s) + "x" + std::to_string(s),
                           std::make_unique<Params>(s, s, 0.0f, true)});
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
            while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        }
        if (*s == 'e') {
            ++s;
            ret.expandfactor = static_cast<float>(std::atof(s));
            while (*s && (*s == '.' || std::isdigit(static_cast<unsigned char>(*s)))) ++s;
        }
        if (*s == 'a') {
            ++s;
            ret.unique = false;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        char data[256];
        std::snprintf(data, sizeof(data), "%dx%d", p.w, p.h);
        if (full && p.expandfactor)
            std::snprintf(data + std::strlen(data), sizeof(data) - std::strlen(data),
                          "e%g", p.expandfactor);
        if (full && !p.unique)
            std::strcat(data, "a");
        return data;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        char buf[80];
        std::snprintf(buf, sizeof(buf), "%g", p.expandfactor);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::text("Expansion factor", buf),
            ConfigField::boolean("Ensure unique solution", p.unique),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            static_cast<float>(std::atof(cfg[2].sval.c_str())),
            cfg[3].bval);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w <= 0 || p.h <= 0)
            return "Width and height must both be greater than zero";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";
        if (p.w * p.h < 2)
            return "Grid area must be greater than one";
        if (p.expandfactor < 0.0f)
            return "Expansion factor may not be negative";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        Params params = static_cast<const Params &>(gp);
        Grid2D<int> grid;
        Grid2D<int> numbers;

        while (true) {
            int p2w = static_cast<int>(static_cast<float>(params.w) / (1.0f + params.expandfactor));
            if (p2w < 2 && params.w >= 2) p2w = 2;
            int p2h = static_cast<int>(static_cast<float>(params.h) / (1.0f + params.expandfactor));
            if (p2h < 2 && params.h >= 2) p2h = 2;

            grid.resize(p2w, p2h, -1);
            std::vector<int> enum_rects_scratch(static_cast<std::size_t>(2 * p2w));
            int nsquares = p2w * p2h;

            while (nsquares > 0) {
                int square = static_cast<int>(rs.upto(static_cast<unsigned long>(nsquares)));
                int x = p2w, y = p2h;
                for (y = 0; y < p2h; ++y) {
                    for (x = 0; x < p2w; ++x) {
                        if (grid(x, y) == -1 && square-- == 0) break;
                    }
                    if (x < p2w) break;
                }
                assert(x < p2w && y < p2h);

                int n = 0;
                enum_rects(p2w, p2h, grid, nullptr, n, x, y, enum_rects_scratch);

                if (!n) {
                    grid(x, y) = -2;
                    --nsquares;
                } else {
                    n = static_cast<int>(rs.upto(static_cast<unsigned long>(n)));
                    Rect r;
                    enum_rects(p2w, p2h, grid, &r, n, x, y, enum_rects_scratch);
                    place_rect(grid, r);
                    nsquares -= r.w * r.h;
                }
            }

            // Deal with singleton spaces remaining in the grid, one by one.
            for (int x = 0; x < p2w; ++x) {
                for (int y = 0; y < p2h; ++y) {
                    if (grid(x, y) >= 0) continue;

                    std::array<int, 4> dirs{};
                    int ndirs = 0;
                    if (x < p2w - 1) {
                        Rect r = find_rect(grid, x + 1, y);
                        if ((r.w * r.h > 2 && (r.y == y || r.y + r.h - 1 == y)) || r.h == 1)
                            dirs[ndirs++] = 1;
                    }
                    if (y > 0) {
                        Rect r = find_rect(grid, x, y - 1);
                        if ((r.w * r.h > 2 && (r.x == x || r.x + r.w - 1 == x)) || r.w == 1)
                            dirs[ndirs++] = 2;
                    }
                    if (x > 0) {
                        Rect r = find_rect(grid, x - 1, y);
                        if ((r.w * r.h > 2 && (r.y == y || r.y + r.h - 1 == y)) || r.h == 1)
                            dirs[ndirs++] = 4;
                    }
                    if (y < p2h - 1) {
                        Rect r = find_rect(grid, x, y + 1);
                        if ((r.w * r.h > 2 && (r.x == x || r.x + r.w - 1 == x)) || r.w == 1)
                            dirs[ndirs++] = 8;
                    }

                    if (ndirs > 0) {
                        int dir = dirs[rs.upto(static_cast<unsigned long>(ndirs))];
                        Rect r1{}, r2{};
                        switch (dir) {
                            case 1: // right
                                r1 = find_rect(grid, x + 1, y);
                                r2 = {x, y, 1 + r1.w, 1};
                                if (r1.y == y) ++r1.y;
                                --r1.h;
                                break;
                            case 2: // up
                                r1 = find_rect(grid, x, y - 1);
                                r2 = {x, r1.y, 1, 1 + r1.h};
                                if (r1.x == x) ++r1.x;
                                --r1.w;
                                break;
                            case 4: // left
                                r1 = find_rect(grid, x - 1, y);
                                r2 = {r1.x, y, 1 + r1.w, 1};
                                if (r1.y == y) ++r1.y;
                                --r1.h;
                                break;
                            case 8: // down
                                r1 = find_rect(grid, x, y + 1);
                                r2 = {x, y, 1, 1 + r1.h};
                                if (r1.x == x) ++r1.x;
                                --r1.w;
                                break;
                            default:
                                assert(!"invalid direction");
                        }
                        if (r1.h > 0 && r1.w > 0)
                            place_rect(grid, r1);
                        place_rect(grid, r2);
                    } else {
                        place_rect(grid, {x - 1, y - 1, 3, 3});
                    }
                }
            }

            // Expand in two passes (vertical + transpose, twice).
            for (int pass = 0; pass < 2; ++pass) {
                int p3w = p2w, p3h = params.h;
                Grid2D<int> grid2(p3w, p3h, 0);
                std::vector<int> expand(static_cast<std::size_t>(std::max(p2h - 1, 0)), 0);
                std::vector<int> where(static_cast<std::size_t>(p2w), 0);

                for (int y = p2h; y < params.h; ++y) {
                    int rx = static_cast<int>(rs.upto(static_cast<unsigned long>(p2h - 1)));
                    expand[rx]++;
                }

                for (int y = 0, y2 = 0, y2last = 0; y < p2h; ++y) {
                    for (int x = 0; x < p2w; ++x) {
                        int val = grid(x, y);
                        if (val / p2w == y &&
                            (y2 == 0 || grid2(x, y2 - 1) / p3w < y2last))
                            grid2(x, y2) = y2 * p3w + (val % p2w);
                        else
                            grid2(x, y2) = grid2(x, y2 - 1);
                    }
                    if (++y2 == p3h) break;
                    y2last = y2;

                    int yx = -1;
                    for (int x = 0; x < p2w; ++x) {
                        if (grid(x, y) != grid(x, y + 1)) {
                            if (x == 0 || (grid(x - 1, y) != grid(x, y) &&
                                           grid(x - 1, y + 1) != grid(x, y + 1))) {
                                yx = static_cast<int>(rs.upto(static_cast<unsigned long>(expand[y] + 1)));
                            }
                        } else {
                            yx = -1;
                        }
                        where[x] = yx;
                    }

                    for (yx = 0; yx < expand[y]; ++yx) {
                        for (int x = 0; x < p2w; ++x) {
                            if (yx == where[x]) {
                                int val = grid(x, y + 1) % p2w;
                                grid2(x, y2) = y2 * p3w + val;
                            } else {
                                grid2(x, y2) = grid2(x, y2 - 1);
                            }
                        }
                        ++y2;
                    }
                }

                // Transpose.
                p2w = p3h;
                p2h = p3w;
                grid.resize(p2w, p2h, 0);
                for (int x = 0; x < p2w; ++x) {
                    for (int y = 0; y < p2h; ++y) {
                        int tmp = grid2(y, x);
                        grid(x, y) = (tmp % p3w) * p2w + (tmp / p3w);
                    }
                }
                std::swap(params.w, params.h);
            }

            // Run the solver to narrow down possible number placements.
            std::vector<NumberData> nd;
            for (int y = 0; y < params.h; ++y) {
                for (int x = 0; x < params.w; ++x) {
                    if (grid(x, y) == y * params.w + x) {
                        Rect r = find_rect(grid, x, y);
                        NumberData entry;
                        entry.area = r.w * r.h;
                        entry.points.reserve(static_cast<std::size_t>(entry.area));
                        for (int j = 0; j < r.h; ++j)
                            for (int k = 0; k < r.w; ++k)
                                entry.points.push_back({k + r.x, j + r.y});
                        nd.push_back(std::move(entry));
                    }
                }
            }

            int ret = params.unique
                ? rect_solver(params.w, params.h, nd, nullptr, nullptr, &rs)
                : 1;

            if (ret == 1) {
                numbers.resize(params.w, params.h, 0);
                for (const auto &entry : nd) {
                    int idx = static_cast<int>(rs.upto(static_cast<unsigned long>(entry.points.size())));
                    numbers(entry.points[idx].x, entry.points[idx].y) = entry.area;
                }
                break;
            }
        }

        // Store the solution in aux.
        std::string ai;
        ai.reserve(static_cast<std::size_t>(1 + (params.w - 1) * params.h + (params.h - 1) * params.w));
        ai.push_back('S');
        for (int y = 0; y < params.h; ++y)
            for (int x = 1; x < params.w; ++x)
                ai.push_back(grid(x, y) != grid(x - 1, y) ? '1' : '0');
        for (int y = 1; y < params.h; ++y)
            for (int x = 0; x < params.w; ++x)
                ai.push_back(grid(x, y) != grid(x, y - 1) ? '1' : '0');
        aux = std::move(ai);

        // Encode description.
        std::string desc;
        int run = 0;
        int area = params.w * params.h;
        for (int i = 0; i <= area; ++i) {
            int n = (i < area ? numbers[i] : -1);
            if (!n) {
                ++run;
            } else {
                if (run) {
                    while (run > 0) {
                        int c = (run > 26) ? 'z' : ('a' - 1 + run);
                        desc.push_back(static_cast<char>(c));
                        run -= c - ('a' - 1);
                    }
                } else if (!desc.empty() && n > 0) {
                    desc.push_back('_');
                }
                if (n > 0) desc += std::to_string(n);
                run = 0;
            }
        }
        return desc;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int area = p.w * p.h;
        int squares = 0;
        std::size_t pos = 0;

        while (pos < desc.size()) {
            char c = desc[pos++];
            if (c >= 'a' && c <= 'z') {
                squares += c - 'a' + 1;
            } else if (c == '_') {
                // do nothing
            } else if (c > '0' && c <= '9') {
                ++squares;
                while (pos < desc.size() && desc[pos] >= '0' && desc[pos] <= '9') ++pos;
            } else {
                return "Invalid character in game description";
            }
        }

        if (squares < area) return "Not enough data to fill grid";
        if (squares > area) return "Too much data to fit in grid";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto st = std::make_unique<State>();
        st->w = p.w;
        st->h = p.h;
        int area = st->w * st->h;
        st->grid.resize(st->w, st->h, 0);
        st->vedge.resize(st->w, st->h, 0);
        st->hedge.resize(st->w, st->h, 0);

        std::string dstr(desc);
        const char *q = dstr.c_str();
        int i = 0;
        while (*q) {
            int n = *q++;
            if (n >= 'a' && n <= 'z') {
                int run = n - 'a' + 1;
                assert(i + run <= area);
                while (run-- > 0) st->grid[i++] = 0;
            } else if (n == '_') {
                // do nothing
            } else if (n > '0' && n <= '9') {
                assert(i < area);
                st->grid[i++] = std::atoi(q - 1);
                while (*q >= '0' && *q <= '9') ++q;
            } else {
                assert(!"We can't get here");
            }
        }
        assert(i == area);
        st->correct = get_correct(*st);
        return st;
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *ai, const char **) const override {
        if (ai) return std::string(ai);

        const auto &st = static_cast<const State &>(gs);
        std::vector<NumberData> nd;
        for (int i = 0; i < st.w * st.h; ++i) {
            if (st.grid[i]) {
                NumberData entry;
                entry.area = st.grid[i];
                entry.points.push_back({i % st.w, i / st.w});
                nd.push_back(std::move(entry));
            }
        }

        Grid2D<unsigned char> vedge(st.w, st.h, 0);
        Grid2D<unsigned char> hedge(st.w, st.h, 0);
        rect_solver(st.w, st.h, nd, &hedge, &vedge, nullptr);

        std::string ret;
        ret.reserve(static_cast<std::size_t>(1 + (st.w - 1) * st.h + (st.h - 1) * st.w));
        ret.push_back('S');
        for (int y = 0; y < st.h; ++y)
            for (int x = 1; x < st.w; ++x)
                ret.push_back(vedge(x, y) ? '1' : '0');
        for (int y = 1; y < st.h; ++y)
            for (int x = 0; x < st.w; ++x)
                ret.push_back(hedge(x, y) ? '1' : '0');
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int col = 2;
        for (int i = 0; i < st.w * st.h; ++i)
            col = std::max(col, static_cast<int>(std::to_string(st.grid[i]).size()));

        std::string ret;
        ret.reserve(static_cast<std::size_t>((2 * st.h + 1) * (st.w * (col + 1) + 2)));

        for (int y = 0; y <= 2 * st.h; ++y) {
            for (int x = 0; x <= 2 * st.w; ++x) {
                if (x & y & 1) {
                    int v = st.grid(x / 2, y / 2);
                    std::string cell = v ? std::to_string(v) : "";
                    if (static_cast<int>(cell.size()) < col)
                        ret.append(static_cast<std::size_t>(col - static_cast<int>(cell.size())), ' ');
                    ret += cell;
                } else if (x & 1) {
                    bool h = (y == 0 || y == 2 * st.h) ||
                             (st.in_hrange(x / 2, y / 2) && st.hedge(x / 2, y / 2));
                    ret.append(static_cast<std::size_t>(col), h ? '-' : ' ');
                } else if (y & 1) {
                    bool v = (x == 0 || x == 2 * st.w) ||
                             (st.in_vrange(x / 2, y / 2) && st.vedge(x / 2, y / 2));
                    ret.push_back(v ? '|' : ' ');
                } else {
                    bool hl = (y == 0 || y == 2 * st.h) ||
                              (st.in_hrange((x - 1) / 2, y / 2) && st.hedge((x - 1) / 2, y / 2));
                    bool hr = (y == 0 || y == 2 * st.h) ||
                              (st.in_hrange((x + 1) / 2, y / 2) && st.hedge((x + 1) / 2, y / 2));
                    bool vu = (x == 0 || x == 2 * st.w) ||
                              (st.in_vrange(x / 2, (y - 1) / 2) && st.vedge(x / 2, (y - 1) / 2));
                    bool vd = (x == 0 || x == 2 * st.w) ||
                              (st.in_vrange(x / 2, (y + 1) / 2) && st.vedge(x / 2, (y + 1) / 2));
                    if (!hl && !hr && !vu && !vd) ret.push_back(' ');
                    else if (hl && hr && !vu && !vd) ret.push_back('-');
                    else if (!hl && !hr && vu && vd) ret.push_back('|');
                    else ret.push_back('+');
                }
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

    const char *current_key_label(const GameUI &gui, const GameState &, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        if (IS_CURSOR_SELECT(button) && ui.cur_visible &&
            !(ui.drag_start_x >= 0 && !ui.cur_dragging)) {
            if (ui.cur_dragging) {
                if (!ui.dragged) return "Cancel";
                if ((button == CURSOR_SELECT2) == ui.erasing) return "Done";
                return "Cancel";
            }
            return button == CURSOR_SELECT ? "Mark" : "Erase";
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &from = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        int xc = 0, yc = 0;
        bool startdrag = false, enddrag = false, active = false, erasing = false;

        button = STRIP_BUTTON_MODIFIERS(button);
        coord_round(ds.from_coord(static_cast<float>(x)),
                    ds.from_coord(static_cast<float>(y)), xc, yc);

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            if (ui.drag_start_x >= 0 && ui.cur_dragging)
                ui.reset_drag();
            startdrag = true;
            ui.cur_visible = ui.cur_dragging = false;
            active = true;
            erasing = (button == RIGHT_BUTTON);
        } else if (button == LEFT_RELEASE || button == RIGHT_RELEASE) {
            if (ui.cur_visible) {
                ui.cur_visible = false;
                active = true;
            }
            assert(!ui.cur_dragging);
            enddrag = true;
            erasing = (button == RIGHT_RELEASE);
        } else if (IS_CURSOR_MOVE(button)) {
            char *r = move_cursor(button, &ui.cur_x, &ui.cur_y, from.w, from.h,
                                  false, &ui.cur_visible);
            active = true;
            if (!ui.cur_dragging || r != MOVE_UI_UPDATE)
                return from_cursor_ret(r);
            coord_round(static_cast<float>(ui.cur_x) + 0.5f,
                        static_cast<float>(ui.cur_y) + 0.5f, xc, yc);
        } else if (IS_CURSOR_SELECT(button)) {
            if (ui.drag_start_x >= 0 && !ui.cur_dragging)
                return MoveResult::none();
            if (!ui.cur_visible) {
                assert(!ui.cur_dragging);
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
            coord_round(static_cast<float>(ui.cur_x) + 0.5f,
                        static_cast<float>(ui.cur_y) + 0.5f, xc, yc);
            erasing = (button == CURSOR_SELECT2);
            if (ui.cur_dragging) {
                ui.cur_dragging = false;
                enddrag = true;
                active = true;
            } else {
                ui.cur_dragging = true;
                startdrag = true;
                active = true;
            }
        } else if (button == '\b' || button == 27) {
            if (!ui.cur_dragging) {
                ui.cur_visible = false;
            } else {
                assert(ui.cur_visible);
                ui.reset_drag();
                ui.cur_dragging = false;
            }
            return MoveResult::ui_update();
        } else if (button != LEFT_DRAG && button != RIGHT_DRAG) {
            return MoveResult::none();
        }

        if (startdrag && xc >= 0 && xc <= 2 * from.w && yc >= 0 && yc <= 2 * from.h) {
            ui.drag_start_x = xc;
            ui.drag_start_y = yc;
            ui.drag_end_x = -1;
            ui.drag_end_y = -1;
            ui.dragged = false;
            ui.erasing = erasing;
            active = true;
        }

        if (ui.drag_start_x >= 0 && (xc != ui.drag_end_x || yc != ui.drag_end_y)) {
            if (ui.drag_end_x != -1 && ui.drag_end_y != -1)
                ui.dragged = true;
            ui.drag_end_x = xc;
            ui.drag_end_y = yc;
            active = true;

            if (xc >= 0 && xc <= 2 * from.w && yc >= 0 && yc <= 2 * from.h) {
                ui.x1 = std::min(ui.drag_start_x, ui.drag_end_x) / 2;
                ui.x2 = (std::max(ui.drag_start_x, ui.drag_end_x) + 1) / 2;
                ui.y1 = std::min(ui.drag_start_y, ui.drag_end_y) / 2;
                ui.y2 = (std::max(ui.drag_start_y, ui.drag_end_y) + 1) / 2;
            } else {
                ui.x1 = ui.y1 = ui.x2 = ui.y2 = -1;
            }
        }

        std::optional<std::string> move;
        if (enddrag && ui.drag_start_x >= 0) {
            if (xc >= 0 && xc <= 2 * from.w && yc >= 0 && yc <= 2 * from.h &&
                erasing == ui.erasing) {
                if (ui.dragged) {
                    if (grid_would_draw_rect(from, from.hedge, from.vedge, 1, !ui.erasing,
                                             ui.x1, ui.y1, ui.x2, ui.y2)) {
                        move = std::string(1, ui.erasing ? 'E' : 'R') +
                               std::to_string(ui.x1) + "," + std::to_string(ui.y1) + "," +
                               std::to_string(ui.x2 - ui.x1) + "," + std::to_string(ui.y2 - ui.y1);
                    }
                } else {
                    if ((xc & 1) && !(yc & 1) && from.in_hrange(xc / 2, yc / 2))
                        move = "H" + std::to_string(xc / 2) + "," + std::to_string(yc / 2);
                    if ((yc & 1) && !(xc & 1) && from.in_vrange(xc / 2, yc / 2))
                        move = "V" + std::to_string(xc / 2) + "," + std::to_string(yc / 2);
                }
            }
            ui.reset_drag();
            active = true;
        }

        if (move) return MoveResult::move(std::move(*move));
        if (active) return MoveResult::ui_update();
        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        if (move.empty()) return nullptr;

        if (move[0] == 'S') {
            auto ret = std::make_unique<State>(from);
            ret->cheated = true;
            std::size_t pos = 1;
            for (int y = 0; y < ret->h; ++y) {
                for (int x = 1; x < ret->w; ++x) {
                    ret->vedge(x, y) = (pos < move.size() && move[pos] == '1') ? 1 : 0;
                    if (pos < move.size()) ++pos;
                }
            }
            for (int y = 1; y < ret->h; ++y) {
                for (int x = 0; x < ret->w; ++x) {
                    ret->hedge(x, y) = (pos < move.size() && move[pos] == '1') ? 1 : 0;
                    if (pos < move.size()) ++pos;
                }
            }
            ret->correct = get_correct(*ret);
            return ret;
        }

        std::string mstr(move);
        int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
        char mode = mstr[0];

        if ((mode == 'R' || mode == 'E') &&
            std::sscanf(mstr.c_str() + 1, "%d,%d,%d,%d", &x1, &y1, &x2, &y2) == 4 &&
            x1 >= 0 && x2 >= 0 && x1 + x2 <= from.w &&
            y1 >= 0 && y2 >= 0 && y1 + y2 <= from.h) {
            x2 += x1;
            y2 += y1;
        } else if ((mode == 'H' || mode == 'V') &&
                   std::sscanf(mstr.c_str() + 1, "%d,%d", &x1, &y1) == 2 &&
                   (mode == 'H' ? from.in_hrange(x1, y1) : from.in_vrange(x1, y1))) {
            // valid edge toggle
        } else {
            return nullptr;
        }

        auto ret = std::make_unique<State>(from);
        if (mode == 'R' || mode == 'E') {
            grid_draw_rect(*ret, ret->hedge, ret->vedge, 1, true, mode == 'R', x1, y1, x2, y2);
        } else if (mode == 'H') {
            ret->hedge(x1, y1) = ret->hedge(x1, y1) ? 0 : 1;
        } else if (mode == 'V') {
            ret->vedge(x1, y1) = ret->vedge(x1, y1) ? 0 : 1;
        }

        ret->correct = get_correct(*ret);
        if (!ret->completed) {
            bool ok = true;
            for (int x = 0; x < ret->w && ok; ++x)
                for (int y = 0; y < ret->h && ok; ++y)
                    if (!ret->correct(x, y)) ok = false;
            if (ok) ret->completed = true;
        }
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int border = DrawState::border_for(tilesize);
        x = p.w * tilesize + 2 * border + 1;
        y = p.h * tilesize + 2 * border + 1;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3];
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_GRID]       = {0.5f * bg[0], 0.5f * bg[1], 0.5f * bg[2]};
        ret[COL_DRAG]       = {1.0f, 0.0f, 0.0f};
        ret[COL_DRAGERASE]  = {0.2f, 0.2f, 1.0f};
        ret[COL_CORRECT]    = {0.75f * bg[0], 0.75f * bg[1], 0.75f * bg[2]};
        ret[COL_LINE]       = {0.0f, 0.0f, 0.0f};
        ret[COL_TEXT]       = {0.0f, 0.0f, 0.0f};
        ret[COL_CURSOR]     = {1.0f, 0.5f, 0.5f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = st.w;
        ds->h = st.h;
        ds->visible.resize(st.w, st.h, 0xFFFF);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(gs);
        const auto &ui = *static_cast<const UI *>(gui);

        Grid2D<unsigned char> hedge_tmp, vedge_tmp;
        const Grid2D<unsigned char> *hedge = &st.hedge;
        const Grid2D<unsigned char> *vedge = &st.vedge;
        if (ui.dragged) {
            hedge_tmp = st.hedge;
            vedge_tmp = st.vedge;
            grid_draw_rect(st, hedge_tmp, vedge_tmp, ui.erasing ? 3 : 2, true, true,
                           ui.x1, ui.y1, ui.x2, ui.y2);
            hedge = &hedge_tmp;
            vedge = &vedge_tmp;
        }

        Grid2D<unsigned char> corners(st.w, st.h, 0);
        for (int x = 0; x < st.w; ++x) {
            for (int y = 0; y < st.h; ++y) {
                if (x > 0) {
                    unsigned char e = (*vedge)(x, y);
                    corners(x, y) = std::max(corners(x, y), e);
                    if (y + 1 < st.h)
                        corners(x, y + 1) = std::max(corners(x, y + 1), e);
                }
                if (y > 0) {
                    unsigned char e = (*hedge)(x, y);
                    corners(x, y) = std::max(corners(x, y), e);
                    if (x + 1 < st.w)
                        corners(x + 1, y) = std::max(corners(x + 1, y), e);
                }
            }
        }

        if (!ds.started) {
            dr.rect(ds.coord(0) - 1, ds.coord(0) - 1,
                    ds.w * ds.tilesize + 3, ds.h * ds.tilesize + 3, COL_LINE);
            ds.started = true;
            dr.update(0, 0,
                      st.w * ds.tilesize + 2 * ds.border() + 1,
                      st.h * ds.tilesize + 2 * ds.border() + 1);
        }

        for (int x = 0; x < st.w; ++x) {
            for (int y = 0; y < st.h; ++y) {
                unsigned long c = 0;
                if (st.in_hrange(x, y)) c |= (*hedge)(x, y);
                if (st.in_hrange(x, y + 1)) c |= static_cast<unsigned long>((*hedge)(x, y + 1)) << 2;
                if (st.in_vrange(x, y)) c |= static_cast<unsigned long>((*vedge)(x, y)) << 4;
                if (st.in_vrange(x + 1, y)) c |= static_cast<unsigned long>((*vedge)(x + 1, y)) << 6;
                c |= static_cast<unsigned long>(corners(x, y)) << 8;
                if (x + 1 < st.w) c |= static_cast<unsigned long>(corners(x + 1, y)) << 10;
                if (y + 1 < st.h) c |= static_cast<unsigned long>(corners(x, y + 1)) << 12;
                if (x + 1 < st.w && y + 1 < st.h)
                    c |= static_cast<unsigned long>(corners(x + 1, y + 1)) << 14;
                if (st.correct(x, y) && !flashtime) c |= kFlagCorrect;
                if (ui.cur_visible && ui.cur_x == x && ui.cur_y == y) c |= kFlagCursor;

                if (ds.visible(x, y) != c) {
                    draw_tile(dr, ds, st, x, y, *hedge, *vedge, corners,
                              c & (kFlagCorrect | kFlagCursor));
                    ds.visible(x, y) = c;
                }
            }
        }

        std::string statusbuf;
        if (ui.dragged && ui.x1 >= 0 && ui.y1 >= 0 && ui.x2 >= 0 && ui.y2 >= 0) {
            statusbuf = std::to_string(ui.x2 - ui.x1) + "x" +
                        std::to_string(ui.y2 - ui.y1) + " ";
        }
        if (st.cheated) statusbuf += "Auto-solved.";
        else if (st.completed) statusbuf += "COMPLETED!";
        dr.status_bar(statusbuf);
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs, int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed && !oldst.cheated && !newst.cheated)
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

    void print_size(const GameParams &gp, const GameUI *gui, float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 500, gui, pw, ph);
        *x = static_cast<float>(pw) / 100.0f;
        *y = static_cast<float>(ph) / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.w, h = st.h;
        int ink = print_mono_colour(dr.raw(), 0);
        DrawState ds;
        ds.tilesize = tilesize;

        print_line_width(dr.raw(), tilesize / 10);
        dr.rect_outline(ds.coord(0), ds.coord(0), w * tilesize, h * tilesize, ink);

        print_line_width(dr.raw(), tilesize / 256);
        for (int x = 1; x < w; ++x)
            dr.line(ds.coord(x), ds.coord(0), ds.coord(x), ds.coord(h), ink);
        for (int y = 1; y < h; ++y)
            dr.line(ds.coord(0), ds.coord(y), ds.coord(w), ds.coord(y), ink);

        print_line_width(dr.raw(), tilesize / 10);
        for (int y = 0; y <= h; ++y) {
            for (int x = 0; x <= w; ++x) {
                if (st.in_hrange(x, y) && st.hedge(x, y))
                    dr.line(ds.coord(x), ds.coord(y), ds.coord(x + 1), ds.coord(y), ink);
                if (st.in_vrange(x, y) && st.vedge(x, y))
                    dr.line(ds.coord(x), ds.coord(y), ds.coord(x), ds.coord(y + 1), ink);
            }
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (st.grid(x, y)) {
                    dr.text(ds.coord(x) + tilesize / 2, ds.coord(y) + tilesize / 2,
                            FONT_VARIABLE, tilesize / 2,
                            ALIGN_HCENTRE | ALIGN_VCENTRE, ink,
                            std::to_string(st.grid(x, y)));
                }
            }
        }
    }
};

} // namespace puzzles::rect_game

PUZZLES_REGISTER_GAME(rect, puzzles::rect_game::RectGame)
