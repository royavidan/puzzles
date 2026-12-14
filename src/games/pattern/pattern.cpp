/*
 * pattern.cpp: the pattern-reconstruction game known as `nonograms'.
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
#include <ctime>
#include <memory>
#include <numeric>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::pattern_game {

enum Colour {
    COL_BACKGROUND,
    COL_EMPTY,
    COL_FULL,
    COL_TEXT,
    COL_UNKNOWN,
    COL_GRID,
    COL_CURSOR,
    COL_ERROR,
    COL_CURSOR_GUIDE,
    NCOLOURS
};

constexpr int kPreferredTileSize = 24;
constexpr float kFlashTime = 0.13f;

constexpr unsigned char GRID_UNKNOWN = 2;
constexpr unsigned char GRID_FULL = 1;
constexpr unsigned char GRID_EMPTY = 0;

constexpr unsigned char UNKNOWN = 0;
constexpr unsigned char BLOCK = 1;
constexpr unsigned char DOT = 2;
constexpr unsigned char STILL_UNKNOWN = 3;

constexpr int border_for(int ts) noexcept { return 3 * ts / 4; }
constexpr int tlborder_for(int d) noexcept { return d / 5 + 2; }
constexpr int gutter_for(int ts) noexcept { return ts / 2; }
constexpr int size_for(int ts, int d) noexcept {
    return 2 * border_for(ts) + gutter_for(ts) + ts * (tlborder_for(d) + d);
}
constexpr int to_coord(int ts, int d, int x) noexcept {
    return border_for(ts) + gutter_for(ts) + ts * (tlborder_for(d) + x);
}
constexpr int from_coord(int ts, int d, int x) noexcept {
    return (x - (border_for(ts) + gutter_for(ts) + ts * (tlborder_for(d) - 1))) / ts - 1;
}

struct Params : Cloneable<Params, GameParams> {
    int w = 15;
    int h = 15;

    Params() = default;
    Params(int w_, int h_) : w(w_), h(h_) {}
};

enum class FontSize { Small, Large };

struct StateCommon {
    int w = 0;
    int h = 0;
    int rowsize = 0;
    std::vector<int> rowdata;
    std::vector<int> rowlen;
    std::vector<std::uint8_t> immutable;
    FontSize fontsize = FontSize::Large;
};

struct State : Cloneable<State, GameState> {
    std::shared_ptr<StateCommon> common;
    Grid2D<unsigned char> grid;
    bool completed = false;
    bool cheated = false;
};

struct UI : GameUI {
    bool dragging = false;
    int drag_start_x = 0;
    int drag_start_y = 0;
    int drag_end_x = 0;
    int drag_end_y = 0;
    int drag = 0;
    int release = 0;
    int state = GRID_UNKNOWN;
    int cur_x = 0;
    int cur_y = 0;
    bool cur_visible = false;
};

struct DrawState : GameDrawState {
    bool started = false;
    int w = 0;
    int h = 0;
    int tilesize = 0;
    Grid2D<unsigned char> visible;
    std::vector<unsigned char> numcolours;
    int cur_x = 0;
    int cur_y = 0;
};

namespace {

struct PresetSpec {
    int w, h;
};

constexpr PresetSpec kPresets[] = {
    {10, 10},
    {15, 15},
    {20, 20},
#ifndef SLOW_SYSTEM
    {25, 25},
    {30, 30},
#endif
};

MoveResult from_c_move_result(const char *r) {
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    return MoveResult::none();
}

#ifdef STANDALONE_SOLVER
bool g_verbose = false;
#endif

#ifdef STANDALONE_PICTURE_GENERATOR
std::vector<unsigned char> g_picture;
#endif

#ifndef STANDALONE_PICTURE_GENERATOR
void generate(Random rs, int w, int h, Grid2D<unsigned char> &retgrid) {
    std::vector<float> fgrid(static_cast<std::size_t>(w * h));
    for (int i = 0; i < h; ++i) {
        for (int j = 0; j < w; ++j) {
            fgrid[static_cast<std::size_t>(i * w + j)] =
                static_cast<float>(rs.upto(100000000UL)) / 100000000.0f;
        }
    }

    for (int step = 0; step < 1; ++step) {
        std::vector<float> fgrid2(static_cast<std::size_t>(w * h));
        for (int i = 0; i < h; ++i) {
            for (int j = 0; j < w; ++j) {
                int n = 0;
                float sx = 0.0f;
                for (int p = -1; p <= +1; ++p) {
                    for (int q = -1; q <= +1; ++q) {
                        if (i + p < 0 || i + p >= h || j + q < 0 || j + q >= w)
                            continue;
                        if ((h == 2 && p != 0) || (w == 2 && q != 0))
                            continue;
                        ++n;
                        sx += fgrid[static_cast<std::size_t>((i + p) * w + (j + q))];
                    }
                }
                fgrid2[static_cast<std::size_t>(i * w + j)] = sx / static_cast<float>(n);
            }
        }
        fgrid = std::move(fgrid2);
    }

    std::vector<float> sorted = fgrid;
    std::sort(sorted.begin(), sorted.end());

    int index = (w * h) / 2;
    if ((w & h & 1) != 0)
        index += static_cast<int>(rs.upto(2));
    float threshold = (index < w * h)
                          ? sorted[static_cast<std::size_t>(index)]
                          : sorted[static_cast<std::size_t>(w * h - 1)] + 1.0f;

    for (int i = 0; i < h; ++i) {
        for (int j = 0; j < w; ++j) {
            retgrid(j, i) = (fgrid[static_cast<std::size_t>(i * w + j)] >= threshold)
                                ? GRID_FULL
                                : GRID_EMPTY;
        }
    }
}
#endif

int compute_rowdata(int *ret, const unsigned char *start, int len, int step) {
    int n = 0;
    for (int i = 0; i < len; ++i) {
        if (start[i * step] == GRID_FULL) {
            int runlen = 1;
            while (i + runlen < len && start[(i + runlen) * step] == GRID_FULL)
                ++runlen;
            ret[n++] = runlen;
            i += runlen;
        }
        if (i < len && start[i * step] == GRID_UNKNOWN)
            return -1;
    }
    return n;
}

bool do_recurse(unsigned char *known, unsigned char *deduced,
                unsigned char *row,
                unsigned char *minpos_done, unsigned char *maxpos_done,
                unsigned char *minpos_ok, unsigned char *maxpos_ok,
                int *data, int len,
                int freespace, int ndone, int lowest) {
    if (data[ndone]) {
        if (lowest >= minpos_done[ndone] && lowest <= maxpos_done[ndone]) {
            if (lowest >= minpos_ok[ndone] && lowest <= maxpos_ok[ndone]) {
                for (int i = 0; i < lowest; ++i)
                    deduced[i] |= row[i];
            }
            return lowest >= minpos_ok[ndone] && lowest <= maxpos_ok[ndone];
        } else {
            if (lowest < minpos_done[ndone]) minpos_done[ndone] = static_cast<unsigned char>(lowest);
            if (lowest > maxpos_done[ndone]) maxpos_done[ndone] = static_cast<unsigned char>(lowest);
        }
        for (int i = 0; i <= freespace; ++i) {
            int j = lowest;
            bool ok = true;
            for (int k = 0; k < i; ++k) {
                if (known[j] == BLOCK) { ok = false; break; }
                row[j++] = DOT;
            }
            if (ok) {
                for (int k = 0; k < data[ndone]; ++k) {
                    if (known[j] == DOT) { ok = false; break; }
                    row[j++] = BLOCK;
                }
            }
            if (ok && j < len) {
                if (known[j] == BLOCK) { ok = false; }
                else { row[j++] = DOT; }
            }
            if (ok && do_recurse(known, deduced, row, minpos_done, maxpos_done,
                                 minpos_ok, maxpos_ok, data, len,
                                 freespace - i, ndone + 1, j)) {
                if (lowest < minpos_ok[ndone])
                    minpos_ok[ndone] = static_cast<unsigned char>(lowest);
                if (lowest + i > maxpos_ok[ndone])
                    maxpos_ok[ndone] = static_cast<unsigned char>(lowest + i);
                if (lowest + i > maxpos_done[ndone])
                    maxpos_done[ndone] = static_cast<unsigned char>(lowest + i);
            }
        }
        return lowest >= minpos_ok[ndone] && lowest <= maxpos_ok[ndone];
    } else {
        for (int i = lowest; i < len; ++i) {
            if (known[i] == BLOCK) return false;
            row[i] = DOT;
        }
        for (int i = 0; i < len; ++i)
            deduced[i] |= row[i];
        return true;
    }
}

bool do_row(unsigned char *known, unsigned char *deduced,
            unsigned char *row,
            unsigned char *minpos_done, unsigned char *maxpos_done,
            unsigned char *minpos_ok, unsigned char *maxpos_ok,
            unsigned char *start, int len, int step, int *data,
            unsigned int *changed
#ifdef STANDALONE_SOLVER
            , const char *rowcol, int index, int cluewid
#endif
) {
    assert(len >= 0);

    int freespace = len + 1;
    int rowlen = 0;
    for (; data[rowlen]; ++rowlen) {
        minpos_done[rowlen] = minpos_ok[rowlen] = static_cast<unsigned char>(len - 1);
        maxpos_done[rowlen] = maxpos_ok[rowlen] = 0;
        freespace -= data[rowlen] + 1;
    }

    for (int i = 0; i < len; ++i) {
        known[i] = start[i * step];
        deduced[i] = 0;
    }
    for (int i = len - 1; i >= 0 && known[i] == DOT; --i)
        --freespace;

    if (rowlen == 0) {
        std::memset(deduced, DOT, static_cast<std::size_t>(len));
    } else if (rowlen == 1 && data[0] == len) {
        std::memset(deduced, BLOCK, static_cast<std::size_t>(len));
    } else {
        do_recurse(known, deduced, row, minpos_done, maxpos_done,
                   minpos_ok, maxpos_ok, data, len, freespace, 0, 0);
    }

    bool done_any = false;
    for (int i = 0; i < len; ++i) {
        if (deduced[i] && deduced[i] != STILL_UNKNOWN && !known[i]) {
            start[i * step] = deduced[i];
            if (changed) ++changed[i];
            done_any = true;
        }
    }
#ifdef STANDALONE_SOLVER
    if (g_verbose && done_any) {
        char buf[80];
        int thiscluewid = -1;
        std::printf("%s %2d: [", rowcol, index);
        for (int i = 0; data[i]; ++i)
            thiscluewid += std::sprintf(buf, " %d", data[i]);
        std::printf("%*s", cluewid - thiscluewid, "");
        for (int i = 0; data[i]; ++i)
            std::printf(" %d", data[i]);
        std::printf(" ] ");
        for (int i = 0; i < len; ++i)
            std::putchar(known[i] == BLOCK ? '#' : known[i] == DOT ? '.' : '?');
        std::printf(" -> ");
        for (int i = 0; i < len; ++i)
            std::putchar(start[i * step] == BLOCK ? '#' : start[i * step] == DOT ? '.' : '?');
        std::putchar('\n');
    }
#endif
    return done_any;
}

bool solve_puzzle(const State *state, const unsigned char *grid,
                  int w, int h,
                  std::vector<unsigned char> &matrix,
                  std::vector<unsigned char> &workspace,
                  std::vector<unsigned int> &changed_h,
                  std::vector<unsigned int> &changed_w,
                  std::vector<int> &rowdata,
                  int cluewid) {
#ifndef STANDALONE_SOLVER
    (void)cluewid;
#endif
    bool has_rowdata = (state != nullptr && !state->common->rowdata.empty());
    assert(has_rowdata ^ (grid != nullptr));

    int maxdim = std::max(w, h);
    std::fill(matrix.begin(), matrix.begin() + w * h, static_cast<unsigned char>(0));
    if (state) {
        for (int i = 0; i < w * h; ++i) {
            if (state->common->immutable[static_cast<std::size_t>(i)])
                matrix[static_cast<std::size_t>(i)] = state->grid[i];
        }
    }

    for (int i = 0; i < h; ++i) {
        int rowlen;
        if (has_rowdata) {
            std::memcpy(rowdata.data(),
                        state->common->rowdata.data() + state->common->rowsize * (w + i),
                        static_cast<std::size_t>(maxdim) * sizeof(int));
            rowlen = state->common->rowlen[static_cast<std::size_t>(w + i)];
        } else {
            rowlen = compute_rowdata(rowdata.data(), grid + i * w, w, 1);
        }
        rowdata[static_cast<std::size_t>(rowlen)] = 0;
        if (rowlen == 0) {
            changed_h[static_cast<std::size_t>(i)] = static_cast<unsigned int>(w);
        } else {
            int freespace = w + 1;
            for (int j = 0; rowdata[static_cast<std::size_t>(j)]; ++j)
                freespace -= rowdata[static_cast<std::size_t>(j)] + 1;
            changed_h[static_cast<std::size_t>(i)] = 0;
            for (int j = 0; rowdata[static_cast<std::size_t>(j)]; ++j) {
                if (rowdata[static_cast<std::size_t>(j)] > freespace)
                    changed_h[static_cast<std::size_t>(i)] +=
                        static_cast<unsigned int>(rowdata[static_cast<std::size_t>(j)] - freespace);
            }
        }
        for (int j = 0; j < w; ++j)
            if (matrix[static_cast<std::size_t>(i * w + j)])
                ++changed_h[static_cast<std::size_t>(i)];
    }

    unsigned int max_h = 0;
    for (int i = 0; i < h; ++i)
        max_h = std::max(max_h, changed_h[static_cast<std::size_t>(i)]);

    for (int i = 0; i < w; ++i) {
        int rowlen;
        if (has_rowdata) {
            std::memcpy(rowdata.data(),
                        state->common->rowdata.data() + state->common->rowsize * i,
                        static_cast<std::size_t>(maxdim) * sizeof(int));
            rowlen = state->common->rowlen[static_cast<std::size_t>(i)];
        } else {
            rowlen = compute_rowdata(rowdata.data(), grid + i, h, w);
        }
        rowdata[static_cast<std::size_t>(rowlen)] = 0;
        if (rowlen == 0) {
            changed_w[static_cast<std::size_t>(i)] = static_cast<unsigned int>(h);
        } else {
            int freespace = h + 1;
            for (int j = 0; rowdata[static_cast<std::size_t>(j)]; ++j)
                freespace -= rowdata[static_cast<std::size_t>(j)] + 1;
            changed_w[static_cast<std::size_t>(i)] = 0;
            for (int j = 0; rowdata[static_cast<std::size_t>(j)]; ++j) {
                if (rowdata[static_cast<std::size_t>(j)] > freespace)
                    changed_w[static_cast<std::size_t>(i)] +=
                        static_cast<unsigned int>(rowdata[static_cast<std::size_t>(j)] - freespace);
            }
        }
        for (int j = 0; j < h; ++j)
            if (matrix[static_cast<std::size_t>(j * w + i)])
                ++changed_w[static_cast<std::size_t>(i)];
    }

    unsigned int max_w = 0;
    for (int i = 0; i < w; ++i)
        max_w = std::max(max_w, changed_w[static_cast<std::size_t>(i)]);

    unsigned char *ws = workspace.data();
    do {
        for (; max_h && max_h >= max_w; --max_h) {
            for (int i = 0; i < h; ++i) {
                if (changed_h[static_cast<std::size_t>(i)] >= max_h) {
                    if (has_rowdata) {
                        std::memcpy(rowdata.data(),
                                    state->common->rowdata.data() + state->common->rowsize * (w + i),
                                    static_cast<std::size_t>(maxdim) * sizeof(int));
                        rowdata[static_cast<std::size_t>(state->common->rowlen[static_cast<std::size_t>(w + i)])] = 0;
                    } else {
                        int rl = compute_rowdata(rowdata.data(), grid + i * w, w, 1);
                        rowdata[static_cast<std::size_t>(rl)] = 0;
                    }
                    do_row(ws, ws + maxdim, ws + 2 * maxdim,
                           ws + 3 * maxdim, ws + 4 * maxdim,
                           ws + 5 * maxdim, ws + 6 * maxdim,
                           matrix.data() + i * w, w, 1, rowdata.data(), changed_w.data()
#ifdef STANDALONE_SOLVER
                           , "row", i + 1, cluewid
#endif
                    );
                    changed_h[static_cast<std::size_t>(i)] = 0;
                }
            }
            max_w = 0;
            for (int i = 0; i < w; ++i)
                max_w = std::max(max_w, changed_w[static_cast<std::size_t>(i)]);
        }
        for (; max_w && max_w >= max_h; --max_w) {
            for (int i = 0; i < w; ++i) {
                if (changed_w[static_cast<std::size_t>(i)] >= max_w) {
                    if (has_rowdata) {
                        std::memcpy(rowdata.data(),
                                    state->common->rowdata.data() + state->common->rowsize * i,
                                    static_cast<std::size_t>(maxdim) * sizeof(int));
                        rowdata[static_cast<std::size_t>(state->common->rowlen[static_cast<std::size_t>(i)])] = 0;
                    } else {
                        int rl = compute_rowdata(rowdata.data(), grid + i, h, w);
                        rowdata[static_cast<std::size_t>(rl)] = 0;
                    }
                    do_row(ws, ws + maxdim, ws + 2 * maxdim,
                           ws + 3 * maxdim, ws + 4 * maxdim,
                           ws + 5 * maxdim, ws + 6 * maxdim,
                           matrix.data() + i, h, w, rowdata.data(), changed_h.data()
#ifdef STANDALONE_SOLVER
                           , "col", i + 1, cluewid
#endif
                    );
                    changed_w[static_cast<std::size_t>(i)] = 0;
                }
            }
            max_h = 0;
            for (int i = 0; i < h; ++i)
                max_h = std::max(max_h, changed_h[static_cast<std::size_t>(i)]);
        }
    } while (max_h > 0 || max_w > 0);

    for (int i = 0; i < w * h; ++i) {
        if (matrix[static_cast<std::size_t>(i)] == UNKNOWN)
            return false;
    }
    return true;
}

#ifndef STANDALONE_PICTURE_GENERATOR
Grid2D<unsigned char> generate_soluble(Random rs, int w, int h) {
    int maxdim = std::max(w, h);
    Grid2D<unsigned char> grid(w, h, GRID_EMPTY);
    std::vector<unsigned char> matrix(static_cast<std::size_t>(w * h));
    std::vector<unsigned char> workspace(static_cast<std::size_t>(maxdim * 7));
    std::vector<unsigned int> changed_h(static_cast<std::size_t>(maxdim + 1));
    std::vector<unsigned int> changed_w(static_cast<std::size_t>(maxdim + 1));
    std::vector<int> rowdata(static_cast<std::size_t>(maxdim + 1));

    bool ok = false;
    do {
        generate(rs, w, h, grid);
        ok = solve_puzzle(nullptr, grid.data(), w, h, matrix, workspace,
                          changed_h, changed_w, rowdata, 0);
    } while (!ok);

    return grid;
}
#endif

/* ----------------------------------------------------------------------
 * Error-checking during gameplay.
 */

struct ErrCheckState {
    const int *rowdata = nullptr;
    int rowlen = 0;
    int rowpos = 0;
    int ncontig = 0;

    int at(int k) const noexcept {
        return (k < 0 || k >= rowlen) ? 0 : rowdata[k];
    }
};

bool errcheck_found_run(ErrCheckState &es, int r) {
    for (int newpos = es.rowpos; newpos <= es.rowlen; ++newpos) {
        if (es.at(newpos) != r)
            continue;
        bool match = true;
        for (int i = 1; i <= es.ncontig; ++i) {
            if (es.at(newpos - i) != es.at(es.rowpos - i)) {
                match = false;
                break;
            }
        }
        if (match) {
            es.rowpos = newpos + 1;
            ++es.ncontig;
            return true;
        }
    }
    return false;
}

bool check_errors(const State &state, int i) {
    ErrCheckState es;
    es.rowlen = state.common->rowlen[static_cast<std::size_t>(i)];
    es.rowdata = state.common->rowdata.data() + state.common->rowsize * i;
    es.ncontig = 1;
    es.rowpos = 0;

    int start, step, end;
    if (i < state.common->w) {
        start = i;
        step = state.common->w;
        end = start + step * state.common->h;
    } else {
        start = (i - state.common->w) * state.common->w;
        step = 1;
        end = start + step * state.common->w;
    }

    int runlen = -1;
    for (int j = start - step; j <= end; j += step) {
        int val = (j < start || j == end) ? GRID_EMPTY : state.grid[j];
        if (val == GRID_UNKNOWN) {
            runlen = -1;
            es.ncontig = 0;
        } else if (val == GRID_FULL) {
            if (runlen >= 0)
                ++runlen;
        } else if (val == GRID_EMPTY) {
            if (runlen > 0) {
                if (!errcheck_found_run(es, runlen))
                    return true;
            }
            runlen = 0;
        }
    }

    if (!errcheck_found_run(es, 0))
        return true;

    return false;
}

/* ----------------------------------------------------------------------
 * Drawing helpers.
 */

void grid_square(Drawing dr, const DrawState &ds, int y, int x, int sq_state, bool cur) {
    int ts = ds.tilesize;
    dr.rect(to_coord(ts, ds.w, x), to_coord(ts, ds.h, y), ts, ts, COL_GRID);

    int xl = (x % 5 == 0) ? 1 : 0;
    int yt = (y % 5 == 0) ? 1 : 0;
    int xr = (x % 5 == 4 || x == ds.w - 1) ? 1 : 0;
    int yb = (y % 5 == 4 || y == ds.h - 1) ? 1 : 0;

    int dx = to_coord(ts, ds.w, x) + 1 + xl;
    int dy = to_coord(ts, ds.h, y) + 1 + yt;
    int dw = ts - xl - xr - 1;
    int dh = ts - yt - yb - 1;

    dr.rect(dx, dy, dw, dh,
            sq_state == GRID_FULL ? COL_FULL :
            sq_state == GRID_EMPTY ? COL_EMPTY : COL_UNKNOWN);
    if (cur) {
        dr.rect_outline(dx, dy, dw, dh, COL_CURSOR);
        dr.rect_outline(dx + 1, dy + 1, dw - 2, dh - 2, COL_CURSOR);
    }

    dr.update(to_coord(ts, ds.w, x), to_coord(ts, ds.h, y), ts, ts);
}

void draw_numbers(Drawing dr, const DrawState &ds, const State &state,
                  int i, bool erase, int colour) {
    int ts = ds.tilesize;
    int rowlen = state.common->rowlen[static_cast<std::size_t>(i)];
    const int *rowdata = state.common->rowdata.data() + state.common->rowsize * i;

    int rx, ry, rw, rh;
    if (i < state.common->w) {
        rx = to_coord(ts, state.common->w, i);
        ry = 0;
        rw = ts;
        rh = border_for(ts) + tlborder_for(state.common->h) * ts;
    } else {
        rx = 0;
        ry = to_coord(ts, state.common->h, i - state.common->w);
        rw = border_for(ts) + tlborder_for(state.common->w) * ts;
        rh = ts;
    }

    {
        auto clip_guard = dr.scoped_clip(rx, ry, rw, rh);
        if (erase)
            dr.rect(rx, ry, rw, rh, COL_BACKGROUND);

        int fontsize = static_cast<int>(
            (static_cast<float>(ts) + 0.5f) /
            (state.common->fontsize == FontSize::Large ? 1.2f : 1.8f));

        int nfit = (i < state.common->w) ? tlborder_for(state.common->h)
                                         : tlborder_for(state.common->w);
        nfit = std::max(rowlen, nfit) - 1;
        assert(nfit > 0);

        if (i < state.common->w) {
            for (int j = 0; j < rowlen; ++j) {
                int x = rx;
                int y = border_for(ts) + ts * (tlborder_for(state.common->h) - 1);
                y -= ((rowlen - j - 1) * ts) * (tlborder_for(state.common->h) - 1) / nfit;
                dr.text(x + ts / 2, y + ts / 2, FONT_VARIABLE, fontsize,
                        ALIGN_HCENTRE | ALIGN_VCENTRE, colour, std::to_string(rowdata[j]));
            }
        } else {
            const char *spaces = (rowlen > tlborder_for(state.common->w)) ? " " : "  ";
            std::string str;
            for (int j = 0; j < rowlen; ++j) {
                if (j > 0) str += spaces;
                str += std::to_string(rowdata[j]);
            }
            int x = border_for(ts) + ts * (tlborder_for(state.common->w) - 1);
            int y = ry;
            dr.text(x + ts, y + ts / 2, FONT_VARIABLE, fontsize,
                    ALIGN_HRIGHT | ALIGN_VCENTRE, colour, str);
        }
    }

    dr.update(rx, ry, rw, rh);
}

} // namespace

class PatternGame final : public Game {
public:
    const char *name() const override { return "Pattern"; }
    const char *winhelp_topic() const override { return "games.pattern"; }
    const char *htmlhelp_topic() const override { return "pattern"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    bool wants_statusbar() const override { return false; }
    bool is_timed() const override { return false; }
    int flags() const override { return REQUIRE_RBUTTON | STYLUS_SUPPORT; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(15, 15);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        for (const auto &p : kPresets) {
            out.push_back({std::to_string(p.w) + "x" + std::to_string(p.h),
                           std::make_unique<Params>(p.w, p.h)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();

        ret.w = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            ret.h = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        } else {
            ret.h = ret.w;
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
        if (p.w <= 0 || p.h <= 0)
            return "Width and height must both be greater than zero";
        if (p.w > INT_MAX - 1 || p.h > INT_MAX - 1 || p.w > INT_MAX / p.h)
            return "Puzzle must not be unreasonably large";
        if (p.w * p.h < 2)
            return "Grid must contain at least two squares";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.w;
        int h = params.h;
        int maxdim = std::max(w, h);

#ifdef STANDALONE_PICTURE_GENERATOR
        Grid2D<unsigned char> grid(w, h, GRID_EMPTY);
        std::memcpy(grid.data(), g_picture.data(), static_cast<std::size_t>(w * h));

        State state;
        state.grid = grid;
        state.common = std::make_shared<StateCommon>();
        state.common->immutable.assign(static_cast<std::size_t>(w * h), 1);

        std::vector<int> index(static_cast<std::size_t>(w * h));
        std::iota(index.begin(), index.end(), 0);
        rs.shuffle(std::span<int>(index));

        {
            std::vector<unsigned char> matrix(static_cast<std::size_t>(w * h));
            std::vector<unsigned char> workspace(static_cast<std::size_t>(maxdim * 7));
            std::vector<unsigned int> changed_h(static_cast<std::size_t>(maxdim + 1));
            std::vector<unsigned int> changed_w(static_cast<std::size_t>(maxdim + 1));
            std::vector<int> rdata(static_cast<std::size_t>(maxdim + 1));
            for (int i = 0; i < w * h; ++i) {
                std::size_t idx = static_cast<std::size_t>(index[static_cast<std::size_t>(i)]);
                state.common->immutable[idx] = 0;
                if (!solve_puzzle(&state, grid.data(), w, h,
                                  matrix, workspace, changed_h, changed_w, rdata, 0)) {
                    state.common->immutable[idx] = 1;
                }
            }
        }
#else
        Grid2D<unsigned char> grid = generate_soluble(rs, w, h);
#endif

        {
            std::string ai;
            ai.reserve(static_cast<std::size_t>(w * h + 1));
            ai.push_back('S');
            for (int i = 0; i < w * h; ++i)
                ai.push_back(grid[i] ? '1' : '0');
            aux = std::move(ai);
        }

        std::vector<int> rowdata(static_cast<std::size_t>(maxdim));
        std::string desc;
        for (int i = 0; i < w + h; ++i) {
            if (i > 0) desc.push_back('/');
            int rowlen = (i < w)
                             ? compute_rowdata(rowdata.data(), grid.data() + i, h, w)
                             : compute_rowdata(rowdata.data(), grid.data() + (i - w) * w, w, 1);
            for (int j = 0; j < rowlen; ++j) {
                if (j > 0) desc.push_back('.');
                desc += std::to_string(rowdata[static_cast<std::size_t>(j)]);
            }
        }

#ifdef STANDALONE_PICTURE_GENERATOR
        bool any_immutable = false;
        for (int i = 0; i < w * h; ++i) {
            if (state.common->immutable[static_cast<std::size_t>(i)]) {
                any_immutable = true;
                break;
            }
        }
        if (any_immutable) {
            desc.push_back(',');
            int run = 0;
            for (int i = 0; i < w * h; ++i) {
                if (!state.common->immutable[static_cast<std::size_t>(i)]) {
                    ++run;
                    if (run == 25) {
                        desc.push_back('z');
                        run = 0;
                    }
                } else {
                    desc.push_back(static_cast<char>(run + (grid[i] == GRID_FULL ? 'A' : 'a')));
                    run = 0;
                }
            }
            if (run > 0)
                desc.push_back(static_cast<char>(run + 'a'));
        }
#endif

        return desc;
    }

    const char *validate_desc(const GameParams &gp, std::string_view sv) const override {
        const auto &params = static_cast<const Params &>(gp);
        std::string dstr(sv);
        const char *desc = dstr.c_str();

        for (int i = 0; i < params.w + params.h; ++i) {
            int rowspace = (i < params.w) ? params.h + 1 : params.w + 1;

            if (*desc && std::isdigit(static_cast<unsigned char>(*desc))) {
                do {
                    const char *p = desc;
                    while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
                    int n = std::atoi(p);
                    if (n <= 0)
                        return "all clues must be positive";
                    if (n > INT_MAX - 1)
                        return "at least one clue is grossly excessive";
                    rowspace -= n + 1;

                    if (rowspace < 0) {
                        if (i < params.w)
                            return "at least one column contains more numbers than will fit";
                        else
                            return "at least one row contains more numbers than will fit";
                    }
                } while (*desc++ == '.');
            } else {
                ++desc;
            }

            if (desc[-1] == '/') {
                if (i + 1 == params.w + params.h)
                    return "too many row/column specifications";
            } else if (desc[-1] == '\0' || desc[-1] == ',') {
                if (i + 1 < params.w + params.h)
                    return "too few row/column specifications";
            } else {
                return "unrecognised character in game specification";
            }
        }

        if (desc[-1] == ',') {
            int i = 0;
            while (i < params.w * params.h) {
                int c = static_cast<unsigned char>(*desc++);
                if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
                    int len = std::tolower(c) - 'a';
                    i += len;
                    if (len < 25 && i < params.w * params.h)
                        ++i;
                    if (i > params.w * params.h)
                        return "too much data in clue-squares section";
                } else if (!c) {
                    return "too little data in clue-squares section";
                } else {
                    return "unrecognised character in clue-squares section";
                }
            }
            if (*desc)
                return "too much data in clue-squares section";
        }

        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view sv) const override {
        const auto &params = static_cast<const Params &>(gp);
        std::string dstr(sv);
        const char *desc = dstr.c_str();

        auto state = std::make_unique<State>();
        state->common = std::make_shared<StateCommon>();
        auto &common = *state->common;
        common.w = params.w;
        common.h = params.h;
        common.rowsize = std::max(common.w, common.h);
        common.rowdata.assign(static_cast<std::size_t>(common.rowsize * (common.w + common.h)), 0);
        common.rowlen.assign(static_cast<std::size_t>(common.w + common.h), 0);
        common.immutable.assign(static_cast<std::size_t>(common.w * common.h), 0);

        state->grid.resize(common.w, common.h, GRID_UNKNOWN);

        for (int i = 0; i < params.w + params.h; ++i) {
            common.rowlen[static_cast<std::size_t>(i)] = 0;
            if (*desc && std::isdigit(static_cast<unsigned char>(*desc))) {
                do {
                    const char *p = desc;
                    while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
                    int idx = common.rowsize * i + common.rowlen[static_cast<std::size_t>(i)]++;
                    common.rowdata[static_cast<std::size_t>(idx)] = std::atoi(p);
                } while (*desc++ == '.');
            } else {
                ++desc;
            }
        }

        common.fontsize = FontSize::Large;
        for (int i = 0; i < params.w; ++i) {
            for (int j = 0; j < common.rowlen[static_cast<std::size_t>(i)]; ++j) {
                if (common.rowdata[static_cast<std::size_t>(common.rowsize * i + j)] >= 10)
                    common.fontsize = FontSize::Small;
            }
        }
        for (int i = params.w; i < params.w + params.h; ++i) {
            if ((common.rowlen[static_cast<std::size_t>(i)] * 3 - 2) > tlborder_for(common.w) * 2)
                common.fontsize = FontSize::Small;
        }

        if (desc[-1] == ',') {
            int i = 0;
            while (i < params.w * params.h) {
                int c = static_cast<unsigned char>(*desc++);
                bool full = std::isupper(c) != 0;
                int len = std::tolower(c) - 'a';
                i += len;
                if (len < 25 && i < params.w * params.h) {
                    state->grid[i] = full ? GRID_FULL : GRID_EMPTY;
                    common.immutable[static_cast<std::size_t>(i)] = 1;
                    ++i;
                }
            }
        }

        return state;
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *ai, const char **error) const override {
        if (ai)
            return std::string(ai);

        const auto &state = static_cast<const State &>(gs);
        int w = state.common->w;
        int h = state.common->h;
        int maxdim = std::max(w, h);

        std::vector<unsigned char> matrix(static_cast<std::size_t>(w * h));
        std::vector<unsigned char> workspace(static_cast<std::size_t>(maxdim * 7));
        std::vector<unsigned int> changed_h(static_cast<std::size_t>(maxdim + 1));
        std::vector<unsigned int> changed_w(static_cast<std::size_t>(maxdim + 1));
        std::vector<int> rowdata(static_cast<std::size_t>(maxdim + 1));

        bool ok = solve_puzzle(&state, nullptr, w, h, matrix, workspace,
                               changed_h, changed_w, rowdata, 0);
        if (!ok) {
            if (error) *error = "Solving algorithm cannot complete this puzzle";
            return std::nullopt;
        }

        std::string ret;
        ret.reserve(static_cast<std::size_t>(w * h + 1));
        ret.push_back('S');
        for (int i = 0; i < w * h; ++i) {
            assert(matrix[static_cast<std::size_t>(i)] == BLOCK ||
                   matrix[static_cast<std::size_t>(i)] == DOT);
            ret.push_back(matrix[static_cast<std::size_t>(i)] == BLOCK ? '1' : '0');
        }
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.common->w;
        int h = state.common->h;
        int left_gap = 0, top_gap = 0, ch = 2, cw = 1, limit = 1;

        for (int i = 0; i < w; ++i) {
            top_gap = std::max(top_gap, state.common->rowlen[static_cast<std::size_t>(i)]);
            for (int j = 0; j < state.common->rowlen[static_cast<std::size_t>(i)]; ++j) {
                while (state.common->rowdata[static_cast<std::size_t>(i * state.common->rowsize + j)] >= limit) {
                    ++cw;
                    limit *= 10;
                }
            }
        }
        for (int i = 0; i < h; ++i) {
            int rlen = 0;
            bool predecessors = false;
            for (int j = 0; j < state.common->rowlen[static_cast<std::size_t>(i + w)]; ++j) {
                int copy = state.common->rowdata[static_cast<std::size_t>((i + w) * state.common->rowsize + j)];
                rlen += predecessors ? 1 : 0;
                predecessors = true;
                do { ++rlen; } while (copy /= 10);
            }
            left_gap = std::max(left_gap, rlen);
        }

        cw = std::max(cw, 3);
        int gw = w * cw + 2;
        int gh = h * ch + 1;
        int lw = gw + left_gap;
        int lh = gh + top_gap;
        int len = lw * lh;
        int topleft = lw * top_gap + left_gap;

        std::string board(static_cast<std::size_t>(len), ' ');

        for (int i = 0; i < lh; ++i) {
            board[static_cast<std::size_t>(lw - 1 + i * lw)] = '\n';
            if (i < top_gap) continue;
            board[static_cast<std::size_t>(lw - 2 + i * lw)] = ((i - top_gap) % ch) ? '|' : '+';
        }

        for (int i = 0; i < w; ++i) {
            int rl = state.common->rowlen[static_cast<std::size_t>(i)];
            for (int j = 0; j < rl; ++j) {
                int cell = topleft + i * cw + 1 + lw * (j - rl);
                std::string num = std::to_string(
                    state.common->rowdata[static_cast<std::size_t>(i * state.common->rowsize + j)]);
                int pad = (cw - 1) - static_cast<int>(num.size());
                std::copy(num.begin(), num.end(), board.begin() + cell + std::max(0, pad));
            }
        }

        for (int i = 0; i < h; ++i) {
            std::string rowstr;
            for (int j = 0; j < state.common->rowlen[static_cast<std::size_t>(i + w)]; ++j) {
                if (!rowstr.empty()) rowstr.push_back(' ');
                rowstr += std::to_string(
                    state.common->rowdata[static_cast<std::size_t>((i + w) * state.common->rowsize + j)]);
            }
            int start = top_gap * lw + left_gap + (i * ch + 1) * lw;
            std::copy(rowstr.begin(), rowstr.end(), board.begin() + start - static_cast<int>(rowstr.size()));
        }

        for (int i = 0; i < h; ++i) {
            for (int j = 0; j < w; ++j) {
                int cell = topleft + j * cw + i * ch * lw;
                board[static_cast<std::size_t>(cell)] = '+';
                for (int dx = 1; dx < cw; ++dx)
                    board[static_cast<std::size_t>(cell + dx)] = '-';
                for (int dy = 1; dy < ch; ++dy)
                    board[static_cast<std::size_t>(cell + dy * lw)] = '|';
                if (state.grid(j, i) == GRID_UNKNOWN) continue;
                char fill = (state.grid(j, i) == GRID_FULL) ? '#' : '.';
                for (int dx = 1; dx < cw; ++dx)
                    for (int dy = 1; dy < ch; ++dy)
                        board[static_cast<std::size_t>(cell + dx + dy * lw)] = fill;
            }
        }

        std::copy_n(board.begin() + topleft, gw - 1, board.begin() + topleft + h * ch * lw);
        return board;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cur_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &state = static_cast<const State &>(gs);
        if (IS_CURSOR_SELECT(button)) {
            if (!ui.cur_visible) return "";
            switch (state.grid(ui.cur_x, ui.cur_y)) {
                case GRID_UNKNOWN:
                    return (button == CURSOR_SELECT) ? "Black" : "White";
                case GRID_FULL:
                    return (button == CURSOR_SELECT) ? "White" : "Grey";
                case GRID_EMPTY:
                    return (button == CURSOR_SELECT) ? "Grey" : "Black";
            }
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        bool control = (button & MOD_CTRL) != 0;
        bool shift = (button & MOD_SHFT) != 0;
        bool stylus = (button & MOD_STYLUS) != 0;

        button = STRIP_BUTTON_MODIFIERS(button);

        x = from_coord(ds.tilesize, state.common->w, x);
        y = from_coord(ds.tilesize, state.common->h, y);

        if (x >= 0 && x < state.common->w && y >= 0 && y < state.common->h &&
            (button == LEFT_BUTTON || button == RIGHT_BUTTON || button == MIDDLE_BUTTON)) {
            int currstate = state.grid(x, y);
            ui.dragging = true;

            if (button == LEFT_BUTTON) {
                ui.drag = LEFT_DRAG;
                ui.release = LEFT_RELEASE;
                ui.state = stylus ? (currstate + 2) % 3 : GRID_FULL;
            } else if (button == RIGHT_BUTTON) {
                ui.drag = RIGHT_DRAG;
                ui.release = RIGHT_RELEASE;
                ui.state = stylus ? (currstate + 1) % 3 : GRID_EMPTY;
            } else {
                ui.drag = MIDDLE_DRAG;
                ui.release = MIDDLE_RELEASE;
                ui.state = GRID_UNKNOWN;
            }

            ui.drag_start_x = ui.drag_end_x = x;
            ui.drag_start_y = ui.drag_end_y = y;
            ui.cur_visible = false;
            return MoveResult::ui_update();
        }

        if (ui.dragging && button == ui.drag) {
            if (ui.state != GRID_UNKNOWN) {
                if (std::abs(x - ui.drag_start_x) > std::abs(y - ui.drag_start_y))
                    y = ui.drag_start_y;
                else
                    x = ui.drag_start_x;
            }

            x = std::clamp(x, 0, state.common->w - 1);
            y = std::clamp(y, 0, state.common->h - 1);
            ui.drag_end_x = x;
            ui.drag_end_y = y;
            return MoveResult::ui_update();
        }

        if (ui.dragging && button == ui.release) {
            int x1 = std::min(ui.drag_start_x, ui.drag_end_x);
            int x2 = std::max(ui.drag_start_x, ui.drag_end_x);
            int y1 = std::min(ui.drag_start_y, ui.drag_end_y);
            int y2 = std::max(ui.drag_start_y, ui.drag_end_y);

            bool move_needed = false;
            for (int yy = y1; yy <= y2; ++yy) {
                for (int xx = x1; xx <= x2; ++xx) {
                    if (!state.common->immutable[static_cast<std::size_t>(yy * state.common->w + xx)] &&
                        state.grid(xx, yy) != ui.state) {
                        move_needed = true;
                    }
                }
            }

            ui.dragging = false;
            if (move_needed) {
                char ch = (ui.state == GRID_FULL) ? 'F' : (ui.state == GRID_EMPTY) ? 'E' : 'U';
                return MoveResult::move(std::string(1, ch) + std::to_string(x1) + "," +
                                        std::to_string(y1) + "," + std::to_string(x2 - x1 + 1) +
                                        "," + std::to_string(y2 - y1 + 1));
            }
            return MoveResult::ui_update();
        }

        if (IS_CURSOR_MOVE(button)) {
            int ox = ui.cur_x, oy = ui.cur_y;
            const char *ret = move_cursor(button, &ui.cur_x, &ui.cur_y,
                                          state.common->w, state.common->h, false,
                                          &ui.cur_visible);
            if (!control && !shift)
                return from_c_move_result(ret);

            int newstate = control ? (shift ? GRID_UNKNOWN : GRID_FULL) : GRID_EMPTY;
            if (state.grid(ox, oy) == newstate && state.grid(ui.cur_x, ui.cur_y) == newstate)
                return from_c_move_result(ret);

            char ch = control ? (shift ? 'U' : 'F') : 'E';
            return MoveResult::move(std::string(1, ch) +
                                    std::to_string(std::min(ox, ui.cur_x)) + "," +
                                    std::to_string(std::min(oy, ui.cur_y)) + "," +
                                    std::to_string(std::abs(ox - ui.cur_x) + 1) + "," +
                                    std::to_string(std::abs(oy - ui.cur_y) + 1));
        }

        if (IS_CURSOR_SELECT(button)) {
            int currstate = state.grid(ui.cur_x, ui.cur_y);
            if (!ui.cur_visible) {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }

            int newstate;
            if (button == CURSOR_SELECT2) {
                newstate = (currstate == GRID_UNKNOWN) ? GRID_EMPTY :
                           (currstate == GRID_EMPTY) ? GRID_FULL : GRID_UNKNOWN;
            } else {
                newstate = (currstate == GRID_UNKNOWN) ? GRID_FULL :
                           (currstate == GRID_FULL) ? GRID_EMPTY : GRID_UNKNOWN;
            }

            char ch = (newstate == GRID_FULL) ? 'F' : (newstate == GRID_EMPTY) ? 'E' : 'U';
            return MoveResult::move(std::string(1, ch) + std::to_string(ui.cur_x) + "," +
                                    std::to_string(ui.cur_y) + ",1,1");
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        std::string mstr(move);
        if (mstr.empty())
            return nullptr;

        int w = from.common->w;
        int h = from.common->h;

        if (mstr[0] == 'S' && mstr.size() == static_cast<std::size_t>(w * h + 1)) {
            auto ret = std::make_unique<State>(from);
            for (int i = 0; i < w * h; ++i)
                ret->grid[i] = (mstr[static_cast<std::size_t>(i + 1)] == '1') ? GRID_FULL : GRID_EMPTY;
            ret->completed = ret->cheated = true;
            return ret;
        }

        int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
        if ((mstr[0] == 'F' || mstr[0] == 'E' || mstr[0] == 'U') &&
            std::sscanf(mstr.c_str() + 1, "%d,%d,%d,%d", &x1, &y1, &x2, &y2) == 4 &&
            x1 >= 0 && x2 >= 0 && x1 + x2 <= w &&
            y1 >= 0 && y2 >= 0 && y1 + y2 <= h) {
            x2 += x1;
            y2 += y1;
            unsigned char val = (mstr[0] == 'F') ? GRID_FULL :
                                (mstr[0] == 'E') ? GRID_EMPTY : GRID_UNKNOWN;

            auto ret = std::make_unique<State>(from);
            for (int yy = y1; yy < y2; ++yy) {
                for (int xx = x1; xx < x2; ++xx) {
                    if (!ret->common->immutable[static_cast<std::size_t>(yy * w + xx)])
                        ret->grid(xx, yy) = val;
                }
            }

            if (!ret->completed) {
                std::vector<int> rowdata(static_cast<std::size_t>(ret->common->rowsize));
                ret->completed = true;

                for (int i = 0; i < w; ++i) {
                    int len = compute_rowdata(rowdata.data(), ret->grid.data() + i, h, w);
                    if (len != ret->common->rowlen[static_cast<std::size_t>(i)] ||
                        std::memcmp(ret->common->rowdata.data() + i * ret->common->rowsize,
                                    rowdata.data(),
                                    static_cast<std::size_t>(len) * sizeof(int)) != 0) {
                        ret->completed = false;
                        break;
                    }
                }
                if (ret->completed) {
                    for (int i = 0; i < h; ++i) {
                        int len = compute_rowdata(rowdata.data(), ret->grid.data() + i * w, w, 1);
                        if (len != ret->common->rowlen[static_cast<std::size_t>(i + w)] ||
                            std::memcmp(ret->common->rowdata.data() + (i + w) * ret->common->rowsize,
                                        rowdata.data(),
                                        static_cast<std::size_t>(len) * sizeof(int)) != 0) {
                            ret->completed = false;
                            break;
                        }
                    }
                }
            }

            return ret;
        }

        return nullptr;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        x = size_for(tilesize, p.w);
        y = size_for(tilesize, p.h);
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3];
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND]   = {bg[0], bg[1], bg[2]};
        ret[COL_GRID]         = {0.3f, 0.3f, 0.3f};
        ret[COL_UNKNOWN]      = {0.5f, 0.5f, 0.5f};
        ret[COL_TEXT]         = {0.0f, 0.0f, 0.0f};
        ret[COL_FULL]         = {0.0f, 0.0f, 0.0f};
        ret[COL_EMPTY]        = {1.0f, 1.0f, 1.0f};
        ret[COL_CURSOR_GUIDE] = {0.5f, 0.5f, 0.5f};
        ret[COL_CURSOR]       = {1.0f, 0.25f, 0.25f};
        ret[COL_ERROR]        = {1.0f, 0.0f, 0.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = state.common->w;
        ds->h = state.common->h;
        ds->visible.resize(ds->w, ds->h, 255);
        ds->numcolours.assign(static_cast<std::size_t>(ds->w + ds->h), 255);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int ts = ds.tilesize;

        if (!ds.started) {
            dr.rect(to_coord(ts, ds.w, 0) - 1, to_coord(ts, ds.h, 0) - 1,
                    ds.w * ts + 3, ds.h * ts + 3, COL_GRID);
            ds.started = true;
            dr.update(0, 0, size_for(ts, ds.w), size_for(ts, ds.h));
        }

        int x1 = -1, x2 = -1, y1 = -1, y2 = -1;
        if (ui.dragging) {
            x1 = std::min(ui.drag_start_x, ui.drag_end_x);
            x2 = std::max(ui.drag_start_x, ui.drag_end_x);
            y1 = std::min(ui.drag_start_y, ui.drag_end_y);
            y2 = std::max(ui.drag_start_y, ui.drag_end_y);
        }

        int cx = ui.cur_visible ? ui.cur_x : -1;
        int cy = ui.cur_visible ? ui.cur_y : -1;
        bool cmoved = (cx != ds.cur_x || cy != ds.cur_y);

        for (int i = 0; i < ds.h; ++i) {
            for (int j = 0; j < ds.w; ++j) {
                int val;
                if (ui.dragging && x1 <= j && j <= x2 && y1 <= i && i <= y2 &&
                    !state.common->immutable[static_cast<std::size_t>(i * state.common->w + j)]) {
                    val = ui.state;
                } else {
                    val = state.grid(j, i);
                }

                bool cc = false;
                if (cmoved) {
                    if (j == cx && i == cy) cc = true;
                    if (j == ds.cur_x && i == ds.cur_y) cc = true;
                }

                if (flashtime > 0.0f &&
                    (flashtime <= kFlashTime / 3.0f || flashtime >= kFlashTime * 2.0f / 3.0f) &&
                    val != GRID_UNKNOWN) {
                    val = (GRID_FULL ^ GRID_EMPTY) ^ val;
                }

                if (ds.visible(j, i) != val || cc) {
                    grid_square(dr, ds, i, j, val, (j == cx && i == cy));
                    ds.visible(j, i) = static_cast<unsigned char>(val);
                }
            }
        }
        ds.cur_x = cx;
        ds.cur_y = cy;

        for (int i = 0; i < state.common->w + state.common->h; ++i) {
            int colour = check_errors(state, i) ? COL_ERROR : COL_TEXT;
            if (colour == COL_TEXT && ((cx >= 0 && i == cx) || (cy >= 0 && i == cy + ds.w))) {
                colour = COL_CURSOR_GUIDE;
            }
            if (ds.numcolours[static_cast<std::size_t>(i)] != colour) {
                draw_numbers(dr, ds, state, i, true, colour);
                ds.numcolours[static_cast<std::size_t>(i)] = static_cast<unsigned char>(colour);
            }
        }
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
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
            *x = to_coord(ds.tilesize, ds.w, ui.cur_x);
            *y = to_coord(ds.tilesize, ds.h, ui.cur_y);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *ui, float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 500, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.common->w;
        int h = state.common->h;
        int ink = print_mono_colour(dr.raw(), 0);

        DrawState ds;
        ds.w = w;
        ds.h = h;
        ds.tilesize = tilesize;

        print_line_width(dr.raw(), tilesize / 16);
        dr.rect_outline(to_coord(tilesize, w, 0), to_coord(tilesize, h, 0),
                        w * tilesize, h * tilesize, ink);

        for (int x = 1; x < w; ++x) {
            print_line_width(dr.raw(), tilesize / (x % 5 ? 128 : 24));
            dr.line(to_coord(tilesize, w, x), to_coord(tilesize, h, 0),
                    to_coord(tilesize, w, x), to_coord(tilesize, h, h), ink);
        }
        for (int y = 1; y < h; ++y) {
            print_line_width(dr.raw(), tilesize / (y % 5 ? 128 : 24));
            dr.line(to_coord(tilesize, w, 0), to_coord(tilesize, h, y),
                    to_coord(tilesize, w, w), to_coord(tilesize, h, y), ink);
        }

        for (int i = 0; i < w + h; ++i)
            draw_numbers(dr, ds, state, i, false, ink);

        print_line_width(dr.raw(), tilesize / 128);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (state.grid(x, y) == GRID_FULL) {
                    dr.rect(to_coord(tilesize, w, x), to_coord(tilesize, h, y),
                            tilesize, tilesize, ink);
                } else if (state.grid(x, y) == GRID_EMPTY) {
                    dr.circle(to_coord(tilesize, w, x) + tilesize / 2,
                              to_coord(tilesize, h, y) + tilesize / 2,
                              tilesize / 12, ink, ink);
                }
            }
        }
    }
};

} // namespace puzzles::pattern_game

PUZZLES_REGISTER_GAME(pattern, puzzles::pattern_game::PatternGame)

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::pattern_game;
    PatternGame game;
    const char *progname = argv[0];
    char *id = nullptr;

    while (--argc > 0) {
        char *p = *++argv;
        if (*p == '-') {
            if (std::strcmp(p, "-v") == 0) {
                g_verbose = true;
            } else {
                std::fprintf(stderr, "%s: unrecognised option `%s'\n", progname, p);
                return 1;
            }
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

    int w = p.w, h = p.h;
    int maxdim = std::max(w, h);
    int cluewid = 0;

    std::vector<unsigned char> matrix(static_cast<std::size_t>(w * h));
    std::vector<unsigned char> workspace(static_cast<std::size_t>(maxdim * 7));
    std::vector<unsigned int> changed_h(static_cast<std::size_t>(maxdim + 1));
    std::vector<unsigned int> changed_w(static_cast<std::size_t>(maxdim + 1));
    std::vector<int> rowdata(static_cast<std::size_t>(maxdim + 1));

    if (g_verbose) {
        for (int i = 0; i < w + h; ++i) {
            char buf[80];
            int thiswid = -1;
            for (int j = 0; j < s.common->rowlen[static_cast<std::size_t>(i)]; ++j) {
                thiswid += std::sprintf(
                    buf, " %d",
                    s.common->rowdata[static_cast<std::size_t>(s.common->rowsize * i + j)]);
            }
            if (cluewid < thiswid)
                cluewid = thiswid;
        }
    }

    solve_puzzle(&s, nullptr, w, h, matrix, workspace,
                 changed_h, changed_w, rowdata, cluewid);

    for (int i = 0; i < h; ++i) {
        for (int j = 0; j < w; ++j) {
            unsigned char v = matrix[static_cast<std::size_t>(i * w + j)];
            int c = (v == UNKNOWN ? '?' : v == BLOCK ? '#' : v == DOT ? '.' : '!');
            std::putchar(c);
        }
        std::printf("\n");
    }

    return 0;
}

#endif

#ifdef STANDALONE_PICTURE_GENERATOR

int main(int argc, char **argv) {
    using namespace puzzles::pattern_game;
    PatternGame game;

    auto gp = game.default_params();
    if (argc > 1)
        game.decode_params(*gp, argv[1]);
    auto &par = static_cast<Params &>(*gp);
    par.w = par.h = -1;

    g_picture.clear();
    int x = 0, y = 0;
    char buf[4096];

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
            if (g_picture.empty()) {
                if (par.w < 0 || par.h < 0) {
                    std::printf("failed to read width and height\n");
                    return 1;
                }
                g_picture.assign(static_cast<std::size_t>(par.w * par.h), GRID_UNKNOWN);
            }

            char *p = buf;
            while (*p) {
                while (*p && (*p == ',' || std::isspace(static_cast<unsigned char>(*p))))
                    ++p;
                char *wordstart = p;
                while (*p && !(*p == ',' || *p == '}' ||
                               std::isspace(static_cast<unsigned char>(*p))))
                    ++p;
                if (*p)
                    *p++ = '\0';

                if (wordstart[0] == '0' &&
                    (wordstart[1] == 'x' || wordstart[1] == 'X') &&
                    !wordstart[2 + std::strspn(wordstart + 2, "0123456789abcdefABCDEF")]) {
                    unsigned long byte = std::strtoul(wordstart + 2, nullptr, 16);
                    for (int i = 0; i < 8; ++i) {
                        int bit = static_cast<int>((byte >> i) & 1);
                        if (y < par.h && x < par.w) {
                            g_picture[static_cast<std::size_t>(y * par.w + x)] =
                                bit ? GRID_FULL : GRID_EMPTY;
                        }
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
        if (g_picture[static_cast<std::size_t>(i)] == GRID_UNKNOWN) {
            std::fprintf(stderr, "failed to read enough bitmap data\n");
            return 1;
        }
    }

    std::time_t seed = std::time(nullptr);
    random_state *rs = random_new(reinterpret_cast<const char *>(&seed), sizeof(std::time_t));

    std::optional<std::string> aux;
    std::string desc = game.new_desc(par, puzzles::Random(rs), aux, false);
    std::string params = game.encode_params(par, false);
    std::printf("%s:%s\n", params.c_str(), desc.c_str());

    random_free(rs);
    return 0;
}

#endif
