/*
 * filling.cpp: An implementation of the Nikoli game fillomino.
 * Copyright (C) 2007 Jonas Kölker.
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
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::filling_game {

#ifdef STANDALONE_SOLVER
static bool verbose = false;
#define printv(...) do { if (verbose) std::printf(__VA_ARGS__); } while (0)
#else
#define printv(...) do {} while (0)
#endif

constexpr int EMPTY = 0;
constexpr int kPreferredTileSize = 32;
constexpr float kFlashTime = 0.4f;

constexpr std::array<int, 4> kDx = {-1, 1, 0, 0};
constexpr std::array<int, 4> kDy = {0, 0, -1, 1};

enum Colour {
    COL_BACKGROUND,
    COL_GRID,
    COL_HIGHLIGHT,
    COL_CORRECT,
    COL_ERROR,
    COL_USER,
    COL_CURSOR,
    NCOLOURS
};
constexpr int COL_CLUE = COL_GRID;

constexpr int BORDER_U   = 0x001;
constexpr int BORDER_D   = 0x002;
constexpr int BORDER_L   = 0x004;
constexpr int BORDER_R   = 0x008;
constexpr int BORDER_UR  = 0x010;
constexpr int BORDER_DR  = 0x020;
constexpr int BORDER_UL  = 0x040;
constexpr int BORDER_DL  = 0x080;
constexpr int HIGH_BG    = 0x100;
constexpr int CORRECT_BG = 0x200;
constexpr int ERROR_BG   = 0x400;
constexpr int USER_COL   = 0x800;
constexpr int CURSOR_SQ  = 0x1000;

struct Params : Cloneable<Params, GameParams> {
    int w = 13;
    int h = 9;

    Params() = default;
    Params(int w_, int h_) : w(w_), h(h_) {}
};

struct SharedState {
    Params params;
    std::vector<int> clues;
};

struct State : Cloneable<State, GameState> {
    Grid2D<int> board;
    std::shared_ptr<SharedState> shared;
    bool completed = false;
    bool cheated = false;
};

struct UI : GameUI {
    std::vector<std::uint8_t> sel; // empty when no selection, else w*h
    int cur_x = 0;
    int cur_y = 0;
    bool cur_visible = false;
    bool keydragging = false;

    void ensure_sel(int sz) {
        if (sel.empty())
            sel.assign(static_cast<std::size_t>(sz), 0);
    }
    void clear_sel() { sel.clear(); }
};

struct DrawState : GameDrawState {
    Params params;
    int tilesize = kPreferredTileSize;
    bool started = false;
    std::vector<int> v;
    std::vector<int> flags;
    DisjointSet dsf_scratch;
    std::vector<int> border_scratch;

    explicit DrawState(const Params &p)
        : params(p),
          v(static_cast<std::size_t>(p.w * p.h), -1),
          flags(static_cast<std::size_t>(p.w * p.h), -1),
          dsf_scratch(p.w * p.h, DisjointSet::Mode::TrackMin),
          border_scratch(static_cast<std::size_t>(p.w * p.h), 0) {}

    int border() const noexcept { return tilesize / 2; }
    int border_width() const noexcept { return std::max(tilesize / 32, 1); }
};

namespace {

std::string board_to_string(const int *board, int w, int h) {
    const int sz = w * h;
    const int chw = 4 * w + 2;
    const int chh = 2 * h + 1;
    std::string repr(static_cast<std::size_t>(chw * chh), ' ');

    for (int i = 0; i < w; ++i) {
        repr[4 * i + 0] = '+';
        repr[4 * i + 1] = '-';
        repr[4 * i + 2] = '-';
        repr[4 * i + 3] = '-';
    }
    repr[4 * w + 0] = '+';
    repr[4 * w + 1] = '\n';

    for (int i = 0; i < h; ++i)
        std::memcpy(repr.data() + (2 * i + 2) * chw, repr.data(), static_cast<std::size_t>(chw));

    for (int i = 0; i < w; ++i) {
        repr[chw + 4 * i + 0] = '|';
        repr[chw + 4 * i + 1] = ' ';
        repr[chw + 4 * i + 2] = ' ';
        repr[chw + 4 * i + 3] = ' ';
    }
    repr[chw + 4 * w + 0] = '|';
    repr[chw + 4 * w + 1] = '\n';

    for (int i = 1; i < h; ++i)
        std::memcpy(repr.data() + (2 * i + 1) * chw, repr.data() + chw, static_cast<std::size_t>(chw));

    for (int i = 0; i < sz; ++i) {
        if (board[i] == EMPTY) continue;
        int x = i % w, y = i / w;
        repr[static_cast<std::size_t>(chw * (2 * y + 1) + (4 * x + 2))] = static_cast<char>(board[i] + '0');
    }
    return repr;
}

void print_board(const int *board, int w, int h) {
#ifdef STANDALONE_SOLVER
    if (verbose) {
        std::string repr = board_to_string(board, w, h);
        printv("%s\n", repr.c_str());
    }
#else
    (void)board;
    (void)w;
    (void)h;
#endif
}

struct SolverState {
    DisjointSet dsf;
    std::vector<int> board;
    std::vector<int> connected;
    int nempty = 0;

    std::vector<int> bm;
    std::vector<int> bmminsize;
    DisjointSet bmdsf;

    SolverState(const int *orig, int sz)
        : dsf(sz),
          board(orig, orig + sz),
          connected(static_cast<std::size_t>(sz), 0),
          bm(static_cast<std::size_t>(sz), 0),
          bmminsize(static_cast<std::size_t>(sz), 0),
          bmdsf(sz) {}
};

bool mark_region(int *board, int w, int h, int i, int n, int m) {
    board[i] = -1;
    for (int j = 0; j < 4; ++j) {
        int x = (i % w) + kDx[j], y = (i / w) + kDy[j];
        if (x < 0 || x >= w || y < 0 || y >= h) continue;
        int ii = w * y + x;
        if (board[ii] == m) return false;
        if (board[ii] != n) continue;
        if (!mark_region(board, w, h, ii, n, m)) return false;
    }
    return true;
}

int region_size(int *board, int w, int h, int i) {
    const int sz = w * h;
    if (board[i] == 0) return 0;
    int copy = board[i];
    mark_region(board, w, h, i, board[i], sz + 1);
    int size = 0;
    for (int j = 0; j < sz; ++j) {
        if (board[j] != -1) continue;
        ++size;
        board[j] = copy;
    }
    return size;
}

void merge_ones(int *board, int w, int h) {
    const int sz = w * h;
    const int maxsize = std::min(std::max(std::max(w, h), 3), 9);
    bool change = false;
    do {
        change = false;
        for (int i = 0; i < sz; ++i) {
            if (board[i] != 1) continue;

            int j = 0;
            for (; j < 4; ++j, board[i] = 1) {
                int x = (i % w) + kDx[j], y = (i / w) + kDy[j];
                if (x < 0 || x >= w || y < 0 || y >= h) continue;
                int ii = w * y + x;
                if (board[ii] == maxsize) continue;

                int oldsize = board[ii];
                board[i] = oldsize;
                int newsize = region_size(board, w, h, i);
                if (newsize > maxsize) continue;

                bool ok = mark_region(board, w, h, i, oldsize, newsize);
                for (int k = 0; k < sz; ++k)
                    if (board[k] == -1)
                        board[k] = ok ? newsize : oldsize;

                if (ok) break;
            }
            if (j < 4) change = true;
        }
    } while (change);
}

void make_board(std::vector<int> &board, int w, int h, Random rs) {
    const int sz = w * h;
    const int sentinel = sz + 1;
    const int maxsize = std::min(std::max(std::max(w, h), 3), 9);

    assert(w >= 1 && h >= 1);
    for (int i = 0; i < sz; ++i) board[static_cast<std::size_t>(i)] = i;

    DisjointSet dsf(sz);
    while (true) {
        dsf.reinit();
        rs.shuffle(std::span<int>(board));

        bool retry = false;
        bool change = false;
        do {
            change = false;
            for (int i = 0; i < sz; ++i) {
                int cell = board[static_cast<std::size_t>(i)];
                int square = dsf.canonify(cell);
                int size = dsf.component_size(square);
                int merge_target = sentinel;
                int min_sz = maxsize - size + 1;
                bool error = false;

                std::array<int, 4> directions = {0, 1, 2, 3};
                rs.shuffle(std::span<int>(directions));

                for (int d : directions) {
                    int x = (cell % w) + kDx[d];
                    int y = (cell / w) + kDy[d];
                    if (x < 0 || x >= w || y < 0 || y >= h) continue;

                    int neighbour = dsf.canonify(w * y + x);
                    if (square == neighbour) continue;

                    int neighbour_size = dsf.component_size(neighbour);
                    if (size == neighbour_size) error = true;

                    if (neighbour_size < min_sz && rs.upto(10)) {
                        min_sz = neighbour_size;
                        merge_target = neighbour;
                    }
                }

                if (!error) continue;
                if (merge_target == sentinel) {
                    retry = true;
                    break;
                }
                dsf.merge(square, merge_target);
                change = true;
            }
        } while (change && !retry);

        if (!retry) break;
    }

    for (int i = 0; i < sz; ++i)
        board[static_cast<std::size_t>(i)] = dsf.component_size(i);
    merge_ones(board.data(), w, h);
}

void merge_cc(DisjointSet &dsf, std::vector<int> &connected, int a, int b) {
    a = dsf.canonify(a);
    b = dsf.canonify(b);
    if (a == b) return;
    dsf.merge(a, b);
    std::swap(connected[static_cast<std::size_t>(a)],
              connected[static_cast<std::size_t>(b)]);
}

void expand(SolverState &s, int w, int h, int t, int f) {
    assert(s.board[static_cast<std::size_t>(t)] == EMPTY);
    assert(s.board[static_cast<std::size_t>(f)] != EMPTY);
    printv("learn: expanding %d from (%d, %d) into (%d, %d)\n",
           s.board[static_cast<std::size_t>(f)], f % w, f / w, t % w, t / w);
    s.board[static_cast<std::size_t>(t)] = s.board[static_cast<std::size_t>(f)];
    for (int j = 0; j < 4; ++j) {
        int x = (t % w) + kDx[j], y = (t / w) + kDy[j];
        if (x < 0 || x >= w || y < 0 || y >= h) continue;
        int idx = w * y + x;
        if (s.board[static_cast<std::size_t>(idx)] != s.board[static_cast<std::size_t>(t)])
            continue;
        merge_cc(s.dsf, s.connected, t, idx);
    }
    --s.nempty;
}

void clear_count(std::vector<int> &board, int sz) {
    const int sentinel = sz + 1;
    for (int i = 0; i < sz; ++i) {
        int &v = board[static_cast<std::size_t>(i)];
        if (v >= 0) continue;
        if (v == -sentinel) v = EMPTY;
        else v = -v;
    }
}

void flood_count(std::vector<int> &board, int w, int h, int i, int n, int &c) {
    const int sentinel = w * h + 1;
    int &v = board[static_cast<std::size_t>(i)];
    if (v == EMPTY) v = -sentinel;
    else if (v == n) v = -v;
    else return;

    if (--c == 0) return;

    for (int k = 0; k < 4; ++k) {
        int x = (i % w) + kDx[k], y = (i / w) + kDy[k];
        if (x < 0 || x >= w || y < 0 || y >= h) continue;
        flood_count(board, w, h, w * y + x, n, c);
        if (c == 0) return;
    }
}

bool check_capacity(std::vector<int> &board, int w, int h, int i) {
    int n = board[static_cast<std::size_t>(i)];
    flood_count(board, w, h, i, n, n);
    clear_count(board, w * h);
    return n == 0;
}

int expandsize(const std::vector<int> &board, DisjointSet &dsf, int w, int h, int i, int n) {
    int nhits = 0;
    std::array<int, 4> hits{};
    int size = 1;
    for (int j = 0; j < 4; ++j) {
        int x = (i % w) + kDx[j], y = (i / w) + kDy[j];
        if (x < 0 || x >= w || y < 0 || y >= h) continue;
        int idx = w * y + x;
        if (board[static_cast<std::size_t>(idx)] != n) continue;
        int root = dsf.canonify(idx);
        bool seen = false;
        for (int m = 0; m < nhits; ++m) {
            if (root == hits[m]) { seen = true; break; }
        }
        if (seen) continue;
        printv("\t  (%d, %d) contrib %d to size\n", x, y, dsf.component_size(root));
        int comp_sz = dsf.component_size(root);
        assert(comp_sz >= 1);
        size += comp_sz;
        hits[nhits++] = root;
    }
    return size;
}

void filled_square(SolverState &s, int w, int h, int i) {
    for (int j = 0; j < 4; ++j) {
        int x = (i % w) + kDx[j], y = (i / w) + kDy[j];
        if (x < 0 || x >= w || y < 0 || y >= h) continue;
        int idx = w * y + x;
        if (s.board[static_cast<std::size_t>(i)] == s.board[static_cast<std::size_t>(idx)])
            merge_cc(s.dsf, s.connected, i, idx);
    }
}

void init_solver_state(SolverState &s, int w, int h) {
    const int sz = w * h;
    s.nempty = 0;
    for (int i = 0; i < sz; ++i) s.connected[static_cast<std::size_t>(i)] = i;
    for (int i = 0; i < sz; ++i) {
        if (s.board[static_cast<std::size_t>(i)] == EMPTY) ++s.nempty;
        else filled_square(s, w, h, i);
    }
}

bool learn_expand_or_one(SolverState &s, int w, int h) {
    const int sz = w * h;
    const int sentinel = sz + 1;
    bool learn = false;

    for (int i = 0; i < sz; ++i) {
        if (s.board[static_cast<std::size_t>(i)] != EMPTY) continue;
        bool one = true;
        int j = 0;

        for (; j < 4; ++j) {
            int x = (i % w) + kDx[j], y = (i / w) + kDy[j];
            if (x < 0 || x >= w || y < 0 || y >= h) continue;
            int idx = w * y + x;
            int val = s.board[static_cast<std::size_t>(idx)];
            if (val == EMPTY) {
                one = false;
                continue;
            }
            if (one && (val == 1 || val >= expandsize(s.board, s.dsf, w, h, i, val)))
                one = false;
            if (s.dsf.component_size(idx) == val) continue;

            assert(s.board[static_cast<std::size_t>(i)] == EMPTY);
            s.board[static_cast<std::size_t>(i)] = -sentinel;
            if (check_capacity(s.board, w, h, idx)) continue;
            assert(s.board[static_cast<std::size_t>(i)] == EMPTY);
            printv("learn: expanding in one\n");
            expand(s, w, h, i, idx);
            learn = true;
            break;
        }

        if (j == 4 && one) {
            printv("learn: one at (%d, %d)\n", i % w, i / w);
            assert(s.board[static_cast<std::size_t>(i)] == EMPTY);
            s.board[static_cast<std::size_t>(i)] = 1;
            assert(s.nempty > 0);
            --s.nempty;
            learn = true;
        }
    }
    return learn;
}

bool learn_blocked_expansion(SolverState &s, int w, int h) {
    const int sz = w * h;
    const int sentinel = sz + 1;
    bool learn = false;

    for (int i = 0; i < sz; ++i) {
        if (s.board[static_cast<std::size_t>(i)] == EMPTY) continue;
        int j = s.dsf.canonify(i);
        if (i != j) continue;
        if (s.dsf.component_size(j) == s.board[static_cast<std::size_t>(j)]) continue;

        int exp = sentinel;
        bool multiple = false;

        do {
            printv("  looking at (%d, %d)\n", j % w, j / w);
            for (int k = 0; k < 4; ++k) {
                int x = (j % w) + kDx[k], y = (j / w) + kDy[k];
                if (x < 0 || x >= w || y < 0 || y >= h) continue;
                int idx = w * y + x;
                if (s.board[static_cast<std::size_t>(idx)] != EMPTY) continue;
                if (exp == idx) continue;
                printv("\ttrying to expand onto (%d, %d)\n", x, y);

                int size = expandsize(s.board, s.dsf, w, h, idx, s.board[static_cast<std::size_t>(j)]);
                printv("\tthat would give a size of %d\n", size);
                if (size > s.board[static_cast<std::size_t>(j)]) continue;
                if (exp != sentinel) {
                    multiple = true;
                    break;
                }
                exp = idx;
            }
            if (multiple) break;
            j = s.connected[static_cast<std::size_t>(j)];
            assert(s.board[static_cast<std::size_t>(i)] == s.board[static_cast<std::size_t>(j)]);
        } while (j != i);

        if (multiple || exp == sentinel) continue;
        printv("learning to expand\n");
        expand(s, w, h, exp, i);
        learn = true;
    }
    return learn;
}

bool learn_critical_square(SolverState &s, int w, int h) {
    const int sz = w * h;
    const int sentinel = sz + 1;
    bool learn = false;

    for (int i = 0; i < sz; ++i) {
        if (s.board[static_cast<std::size_t>(i)] == EMPTY) continue;
        if (i != s.dsf.canonify(i)) continue;
        int slack = s.board[static_cast<std::size_t>(i)] - s.dsf.component_size(i);
        if (slack == 0) continue;
        assert(s.board[static_cast<std::size_t>(i)] != 1);

        for (int j = 0; j < sz; ++j) {
            if (s.board[static_cast<std::size_t>(j)] != EMPTY) continue;
            int k = i, jx = j % w, jy = j / w;
            do {
                int kx = k % w, ky = k / w;
                if (std::abs(kx - jx) + std::abs(ky - jy) <= slack) break;
                k = s.connected[static_cast<std::size_t>(k)];
            } while (i != k);
            if (i == k) continue;

            s.board[static_cast<std::size_t>(j)] = -sentinel;
            if (check_capacity(s.board, w, h, i)) continue;
            assert(s.nempty > 0);
            printv("learn: ds %d at (%d, %d) blocking (%d, %d)\n",
                   s.board[static_cast<std::size_t>(i)], j % w, j / w, i % w, i / w);
            --s.nempty;
            s.board[static_cast<std::size_t>(j)] = s.board[static_cast<std::size_t>(i)];
            filled_square(s, w, h, j);
            learn = true;
        }
    }
    return learn;
}

bool learn_bitmap_deductions(SolverState &s, int w, int h) {
    const int sz = w * h;
    auto &bm = s.bm;
    auto &dsf = s.bmdsf;
    auto &minsize = s.bmminsize;
    bool learn = false;

    std::fill(bm.begin(), bm.end(), (1 << 10) - (1 << 1));

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i = y * w + x;
            int n = s.board[static_cast<std::size_t>(i)];
            if (n != EMPTY) {
                bm[static_cast<std::size_t>(i)] = 0;
                if (x > 0)     bm[static_cast<std::size_t>(i - 1)] &= ~(1 << n);
                if (x + 1 < w) bm[static_cast<std::size_t>(i + 1)] &= ~(1 << n);
                if (y > 0)     bm[static_cast<std::size_t>(i - w)] &= ~(1 << n);
                if (y + 1 < h) bm[static_cast<std::size_t>(i + w)] &= ~(1 << n);
            }
        }
    }

    for (int n = 1; n <= 9; ++n) {
        dsf.reinit();
        int bit = 1 << n;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x + 1 < w; ++x)
                if (bm[static_cast<std::size_t>(y * w + x)] &
                    bm[static_cast<std::size_t>(y * w + x + 1)] & bit)
                    dsf.merge(y * w + x, y * w + x + 1);
        for (int y = 0; y + 1 < h; ++y)
            for (int x = 0; x < w; ++x)
                if (bm[static_cast<std::size_t>(y * w + x)] &
                    bm[static_cast<std::size_t>((y + 1) * w + x)] & bit)
                    dsf.merge(y * w + x, (y + 1) * w + x);

        for (int i = 0; i < sz; ++i)
            if ((bm[static_cast<std::size_t>(i)] & bit) && dsf.component_size(i) < n)
                bm[static_cast<std::size_t>(i)] &= ~bit;
    }

    for (int n = 1; n <= 9; ++n) {
        for (int i = 0; i < sz; ++i) {
            minsize[static_cast<std::size_t>(i)] =
                (s.board[static_cast<std::size_t>(i)] == n) ? s.dsf.component_size(i) : n + 1;
        }

        for (int j = 1; j < n; ++j) {
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    int i = y * w + x;
                    if (minsize[static_cast<std::size_t>(i)] == j) {
                        if (x > 0     && minsize[static_cast<std::size_t>(i - 1)] > j + 1) minsize[static_cast<std::size_t>(i - 1)] = j + 1;
                        if (x + 1 < w && minsize[static_cast<std::size_t>(i + 1)] > j + 1) minsize[static_cast<std::size_t>(i + 1)] = j + 1;
                        if (y > 0     && minsize[static_cast<std::size_t>(i - w)] > j + 1) minsize[static_cast<std::size_t>(i - w)] = j + 1;
                        if (y + 1 < h && minsize[static_cast<std::size_t>(i + w)] > j + 1) minsize[static_cast<std::size_t>(i + w)] = j + 1;
                    }
                }
            }
        }

        for (int i = 0; i < sz; ++i)
            if (minsize[static_cast<std::size_t>(i)] <= n)
                bm[static_cast<std::size_t>(i)] |= (1 << n);
    }

    for (int i = 0; i < sz; ++i) {
        int val = bm[static_cast<std::size_t>(i)];
        if (val && !(val & (val - 1))) {
            int n = 0;
            if (val >> 8) { val >>= 8; n += 8; }
            if (val >> 4) { val >>= 4; n += 4; }
            if (val >> 2) { val >>= 2; n += 2; }
            if (val >> 1) { val >>= 1; n += 1; }

            assert(1 <= n && n <= 9);
            assert(bm[static_cast<std::size_t>(i)] == (1 << n));

            if (s.board[static_cast<std::size_t>(i)] == EMPTY) {
                printv("learn: %d is only possibility at (%d, %d)\n", n, i % w, i / w);
                s.board[static_cast<std::size_t>(i)] = n;
                filled_square(s, w, h, i);
                assert(s.nempty > 0);
                --s.nempty;
                learn = true;
            }
        }
    }
    return learn;
}

bool solver(const int *orig, int w, int h, std::string *solution) {
    const int sz = w * h;
    SolverState ss(orig, sz);

    printv("trying to solve this:\n");
    print_board(ss.board.data(), w, h);

    init_solver_state(ss, w, h);
    do {
        if (learn_blocked_expansion(ss, w, h)) continue;
        if (learn_expand_or_one(ss, w, h)) continue;
        if (learn_critical_square(ss, w, h)) continue;
        if (learn_bitmap_deductions(ss, w, h)) continue;
        break;
    } while (ss.nempty);

    printv("best guess:\n");
    print_board(ss.board.data(), w, h);

    if (solution) {
        solution->clear();
        solution->reserve(static_cast<std::size_t>(sz + 1));
        solution->push_back('s');
        for (int i = 0; i < sz; ++i)
            solution->push_back(static_cast<char>(ss.board[static_cast<std::size_t>(i)] + '0'));
    }

    return ss.nempty == 0;
}

void build_dsf(DisjointSet &dsf, const int *board, int w, int h) {
    const int sz = w * h;
    dsf.reinit();
    for (int i = 0; i < sz; ++i) {
        for (int j = 0; j < 4; ++j) {
            int x = (i % w) + kDx[j], y = (i / w) + kDy[j];
            if (x < 0 || x >= w || y < 0 || y >= h) continue;
            int k = w * y + x;
            if (board[i] == board[k]) dsf.merge(i, k);
        }
    }
}

void minimize_clue_set(std::vector<int> &board, int w, int h, Random rs) {
    const int sz = w * h;
    std::vector<int> shuf(static_cast<std::size_t>(sz));
    for (int i = 0; i < sz; ++i) shuf[static_cast<std::size_t>(i)] = i;
    rs.shuffle(std::span<int>(shuf));

    DisjointSet dsf(sz, DisjointSet::Mode::TrackMin);
    build_dsf(dsf, board.data(), w, h);

    std::vector<int> next(static_cast<std::size_t>(sz));
    for (int i = 0; i < sz; ++i) {
        int j = dsf.minimal(i);
        if (i == j) {
            next[static_cast<std::size_t>(i)] = -1;
        } else {
            assert(j < i);
            next[static_cast<std::size_t>(i)] = next[static_cast<std::size_t>(j)];
            next[static_cast<std::size_t>(j)] = i;
        }
    }

    for (int i = 0; i < sz; ++i) {
        int j = dsf.minimal(shuf[static_cast<std::size_t>(i)]);
        if (next[static_cast<std::size_t>(j)] != -2) {
            int tmp = board[static_cast<std::size_t>(j)];
            for (int k = j; k >= 0; k = next[static_cast<std::size_t>(k)])
                board[static_cast<std::size_t>(k)] = EMPTY;

            if (!solver(board.data(), w, h, nullptr)) {
                for (int k = j; k >= 0; k = next[static_cast<std::size_t>(k)])
                    board[static_cast<std::size_t>(k)] = tmp;
            }
            next[static_cast<std::size_t>(j)] = -2;
        }
    }

    for (int i = 0; i < sz; ++i) {
        int idx = shuf[static_cast<std::size_t>(i)];
        int tmp = board[static_cast<std::size_t>(idx)];
        board[static_cast<std::size_t>(idx)] = EMPTY;
        if (!solver(board.data(), w, h, nullptr))
            board[static_cast<std::size_t>(idx)] = tmp;
    }
}

void encode_run(std::string &out, int run) {
    for (; run > 26; run -= 26)
        out.push_back('z');
    if (run > 0)
        out.push_back(static_cast<char>('a' - 1 + run));
}

void draw_square(Drawing dr, const DrawState &ds, int x, int y, int n, int flags) {
    int ts = ds.tilesize;
    int border = ds.border();
    int bw = ds.border_width();
    int bx = border + x * ts;
    int by = border + y * ts;

    {
        auto clip = dr.scoped_clip(bx, by, ts, ts);

        int bg = (flags & HIGH_BG) ? COL_HIGHLIGHT
               : (flags & ERROR_BG) ? COL_ERROR
               : (flags & CORRECT_BG) ? COL_CORRECT
               : COL_BACKGROUND;
        dr.rect(bx, by, ts, ts, bg);

        dr.line(bx, by, bx + ts, by, COL_GRID);
        dr.line(bx, by, bx, by + ts, COL_GRID);

        if (n) {
            char buf[2] = {static_cast<char>(n + '0'), '\0'};
            dr.text((x + 1) * ts, (y + 1) * ts, FONT_VARIABLE, ts / 2,
                    ALIGN_VCENTRE | ALIGN_HCENTRE,
                    (flags & USER_COL) ? COL_USER : COL_CLUE, buf);
        }

        if (flags & BORDER_L)  dr.rect(bx + 1,      by + 1,      bw,     ts - 1, COL_GRID);
        if (flags & BORDER_U)  dr.rect(bx + 1,      by + 1,      ts - 1, bw,     COL_GRID);
        if (flags & BORDER_R)  dr.rect(bx + ts - bw, by + 1,     bw,     ts - 1, COL_GRID);
        if (flags & BORDER_D)  dr.rect(bx + 1,      by + ts - bw, ts - 1, bw,    COL_GRID);
        if (flags & BORDER_UL) dr.rect(bx + 1,      by + 1,      bw,     bw,     COL_GRID);
        if (flags & BORDER_UR) dr.rect(bx + ts - bw, by + 1,     bw,     bw,     COL_GRID);
        if (flags & BORDER_DL) dr.rect(bx + 1,      by + ts - bw, bw,    bw,     COL_GRID);
        if (flags & BORDER_DR) dr.rect(bx + ts - bw, by + ts - bw, bw,   bw,     COL_GRID);

        if (flags & CURSOR_SQ) {
            int coff = ts / 8;
            dr.rect_outline(bx + coff, by + coff, ts - coff * 2, ts - coff * 2, COL_CURSOR);
        }
    }

    dr.update(bx, by, ts, ts);
}

void draw_grid(Drawing dr, DrawState &ds, const State &state,
               const UI *ui, bool flashy, bool borders, bool shading) {
    const int w = state.shared->params.w;
    const int h = state.shared->params.h;

    build_dsf(ds.dsf_scratch, state.board.data(), w, h);
    std::fill(ds.border_scratch.begin(), ds.border_scratch.end(), 0);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            for (int dx = 0; dx <= 1; ++dx) {
                int dy = 1 - dx;
                if (x + dx >= w || y + dy >= h) continue;

                int i1 = y * w + x;
                int i2 = (y + dy) * w + (x + dx);
                int v1 = state.board[i1], v2 = state.board[i2];
                int s1 = ds.dsf_scratch.component_size(i1);
                int s2 = ds.dsf_scratch.component_size(i2);

                bool border = false;
                if (v1 != v2) {
                    if (v1 && v2) border = true;
                    if (v1 && s1 >= v1) border = true;
                    if (v2 && s2 >= v2) border = true;
                }
                if (border)
                    ds.border_scratch[static_cast<std::size_t>(i1)] |= (dx ? 1 : 2);
            }
        }
    }

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i = y * w + x;
            auto ui_i = static_cast<std::size_t>(i);
            int v = state.board[i];
            int flags = 0;

            if (flashy || !shading) {
                // no background shading
            } else if (ui && !ui->sel.empty() && ui->sel[ui_i]) {
                flags |= HIGH_BG;
            } else if (v) {
                int size = ds.dsf_scratch.component_size(i);
                if (size == v) {
                    flags |= CORRECT_BG;
                } else if (size > v) {
                    flags |= ERROR_BG;
                } else {
                    int rt = ds.dsf_scratch.canonify(i);
                    bool has_empty_adj = false;
                    for (int j = 0; j < w * h && !has_empty_adj; ++j) {
                        if (ds.dsf_scratch.canonify(j) != rt) continue;
                        for (int k = 0; k < 4; ++k) {
                            int xx = j % w + kDx[k], yy = j / w + kDy[k];
                            if (xx >= 0 && xx < w && yy >= 0 && yy < h &&
                                state.board[yy * w + xx] == EMPTY) {
                                has_empty_adj = true;
                                break;
                            }
                        }
                    }
                    if (!has_empty_adj)
                        flags |= ERROR_BG;
                }
            }

            if (ui && ui->cur_visible && x == ui->cur_x && y == ui->cur_y)
                flags |= CURSOR_SQ;

            if (x == 0)     flags |= BORDER_L;
            if (y == 0)     flags |= BORDER_U;
            if (x == w - 1) flags |= BORDER_R;
            if (y == h - 1) flags |= BORDER_D;

            if (borders) {
                auto bs = [&](int bx, int by) -> int {
                    return ds.border_scratch[static_cast<std::size_t>(by * w + bx)];
                };
                if (x == 0     || (bs(x - 1, y) & 1)) flags |= BORDER_L;
                if (y == 0     || (bs(x, y - 1) & 2)) flags |= BORDER_U;
                if (x == w - 1 || (bs(x, y) & 1))     flags |= BORDER_R;
                if (y == h - 1 || (bs(x, y) & 2))     flags |= BORDER_D;

                if (y > 0 && x > 0 && bs(x - 1, y - 1))
                    flags |= BORDER_UL;
                if (y > 0 && x < w - 1 && ((bs(x, y - 1) & 1) || (bs(x + 1, y - 1) & 2)))
                    flags |= BORDER_UR;
                if (y < h - 1 && x > 0 && ((bs(x - 1, y) & 2) || (bs(x - 1, y + 1) & 1)))
                    flags |= BORDER_DL;
                if (y < h - 1 && x < w - 1 && ((bs(x + 1, y) & 2) || (bs(x, y + 1) & 1)))
                    flags |= BORDER_DR;
            }

            if (!state.shared->clues[ui_i])
                flags |= USER_COL;

            if (ds.v[ui_i] != v || ds.flags[ui_i] != flags) {
                draw_square(dr, ds, x, y, v, flags);
                ds.v[ui_i] = v;
                ds.flags[ui_i] = flags;
            }
        }
    }
}

} // namespace

class FillingGame final : public Game {
public:
    const char *name() const override { return "Filling"; }
    const char *winhelp_topic() const override { return "games.filling"; }
    const char *htmlhelp_topic() const override { return "filling"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_request_keys() const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    bool wants_statusbar() const override { return false; }
    int flags() const override { return REQUIRE_NUMPAD; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(13, 9);
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<std::pair<int, int>, 3> kPresets = {{{9, 7}, {13, 9}, {17, 13}}};
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (auto [w, h] : kPresets)
            out.push_back({std::to_string(w) + "x" + std::to_string(h),
                           std::make_unique<Params>(w, h)});
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string tmp(sv);
        const char *s = tmp.c_str();
        ret.w = ret.h = std::atoi(s);
        while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        if (*s == 'x') ret.h = std::atoi(++s);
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
        if (p.w < 1) return "Width must be at least one";
        if (p.h < 1) return "Height must be at least one";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        const int w = p.w, h = p.h, sz = w * h;
        std::vector<int> board(static_cast<std::size_t>(sz), 0);

        make_board(board, w, h, rs);
        minimize_clue_set(board, w, h, rs);

        std::string description;
        description.reserve(static_cast<std::size_t>(sz));
        int run = 0;
        for (int i = 0; i < sz; ++i) {
            int v = board[static_cast<std::size_t>(i)];
            assert(v >= 0 && v < 10);
            if (v == 0) {
                ++run;
            } else {
                encode_run(description, run);
                run = 0;
                description.push_back(static_cast<char>(v + '0'));
            }
        }
        encode_run(description, run);
        return description;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        const int sz = p.w * p.h;
        const char m = static_cast<char>('0' + std::max(std::max(p.w, p.h), 3));
        int area = 0;

        for (char c : desc) {
            if (c >= 'a' && c <= 'z') area += c - 'a' + 1;
            else if (c >= '0' && c <= m) ++area;
            else {
                static char s[] = "Invalid character ' ' in game description";
                std::snprintf(s, sizeof(s), "Invalid character '%1c' in game description", c);
                return s;
            }
            if (area > sz) return "Too much data to fit in grid";
        }
        return (area < sz) ? "Not enough data to fill grid" : nullptr;
    }

    std::vector<KeyLabel> request_keys(const GameParams &) const override {
        std::vector<KeyLabel> keys;
        keys.reserve(10);
        for (int i = 0; i < 9; ++i)
            keys.push_back({std::nullopt, '1' + i});
        keys.push_back({std::nullopt, '\b'});
        return keys;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        const int sz = p.w * p.h;

        auto shared = std::make_shared<SharedState>();
        shared->params = p;
        shared->clues.assign(static_cast<std::size_t>(sz), 0);

        int i = 0;
        for (char c : desc) {
            if (c >= 'a' && c <= 'z') {
                int j = c - 'a' + 1;
                assert(i + j <= sz);
                for (; j; --j) shared->clues[static_cast<std::size_t>(i++)] = 0;
            } else {
                shared->clues[static_cast<std::size_t>(i++)] = c - '0';
            }
        }

        auto state = std::make_unique<State>();
        state->shared = std::move(shared);
        state->board.resize(p.w, p.h, 0);
        for (int k = 0; k < sz; ++k)
            state->board[k] = state->shared->clues[static_cast<std::size_t>(k)];
        return state;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &,
                                     const char *aux, const char **error) const override {
        if (aux == nullptr) {
            const auto &st = static_cast<const State &>(orig_gs);
            const int w = st.shared->params.w;
            const int h = st.shared->params.h;
            std::string new_aux;
            if (!solver(st.board.data(), w, h, &new_aux))
                *error = "Sorry, I couldn't find a solution";
            return new_aux;
        }
        return std::string(aux);
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        return board_to_string(st.board.data(), st.shared->params.w, st.shared->params.h);
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cur_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    void changed_state(GameUI &gui, const GameState &, const GameState &) const override {
        auto &ui = static_cast<UI &>(gui);
        ui.clear_sel();
        ui.keydragging = false;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs,
                                  int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &state = static_cast<const State &>(gs);
        const int w = state.shared->params.w;

        if (IS_CURSOR_SELECT(button) && ui.cur_visible) {
            if (button == CURSOR_SELECT)
                return ui.keydragging ? "Stop" : "Multiselect";
            auto idx = static_cast<std::size_t>(w * ui.cur_y + ui.cur_x);
            if (button == CURSOR_SELECT2 && !state.shared->clues[idx])
                return (!ui.sel.empty() && ui.sel[idx]) ? "Deselect" : "Select";
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        const int w = state.shared->params.w;
        const int h = state.shared->params.h;
        const int ts = ds.tilesize;
        const int border = ds.border();
        const int tx = (x + ts - border) / ts - 1;
        const int ty = (y + ts - border) / ts - 1;

        button = STRIP_BUTTON_MODIFIERS(button);

        if (button == LEFT_BUTTON || button == LEFT_DRAG) {
            if (button == LEFT_BUTTON) ui.clear_sel();
            if (tx >= 0 && tx < w && ty >= 0 && ty < h) {
                ui.ensure_sel(w * h);
                auto idx = static_cast<std::size_t>(w * ty + tx);
                if (!state.shared->clues[idx])
                    ui.sel[idx] = 1;
            }
            ui.cur_visible = false;
            return MoveResult::ui_update();
        }

        auto select_cursor_square = [&]() {
            ui.ensure_sel(w * h);
            auto idx = static_cast<std::size_t>(w * ui.cur_y + ui.cur_x);
            if (!state.shared->clues[idx])
                ui.sel[idx] = 1;
        };

        if (IS_CURSOR_MOVE(button)) {
            ui.cur_visible = true;
            move_cursor(button, &ui.cur_x, &ui.cur_y, w, h, false, nullptr);
            if (ui.keydragging) select_cursor_square();
            return MoveResult::ui_update();
        }

        if (button == CURSOR_SELECT) {
            if (!ui.cur_visible) {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
            ui.keydragging = !ui.keydragging;
            if (ui.keydragging) select_cursor_square();
            return MoveResult::ui_update();
        }

        if (button == CURSOR_SELECT2) {
            if (!ui.cur_visible) {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
            ui.ensure_sel(w * h);
            ui.keydragging = false;
            auto idx = static_cast<std::size_t>(w * ui.cur_y + ui.cur_x);
            if (!state.shared->clues[idx])
                ui.sel[idx] ^= 1;
            if (std::none_of(ui.sel.begin(), ui.sel.end(), [](std::uint8_t b) { return b != 0; }))
                ui.clear_sel();
            return MoveResult::ui_update();
        }

        if (button == 27) {
            ui.clear_sel();
            ui.keydragging = false;
            return MoveResult::ui_update();
        }

        if (button == '\b') button = '0';
        if (button < '0' || button > '9') return MoveResult::unused();
        int digit = button - '0';
        if (digit > (w == 2 && h == 2 ? 3 : std::max(w, h)))
            return MoveResult::unused();
        ui.keydragging = false;

        std::string move;
        for (int i = 0; i < w * h; ++i) {
            auto ui_i = static_cast<std::size_t>(i);
            if ((!ui.sel.empty() && ui.sel[ui_i]) ||
                (ui.sel.empty() && ui.cur_visible && (w * ui.cur_y + ui.cur_x) == i)) {
                if (state.shared->clues[ui_i] != 0) continue;
                if (state.board[i] != digit) {
                    if (!move.empty()) move.push_back(',');
                    move += std::to_string(i);
                }
            }
        }

        if (!move.empty()) {
            move.push_back('_');
            move += std::to_string(digit);
        }

        if (ui.sel.empty())
            return move.empty() ? MoveResult::no_effect() : MoveResult::move(std::move(move));

        ui.clear_sel();
        return move.empty() ? MoveResult::ui_update() : MoveResult::move(std::move(move));
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move_sv) const override {
        const auto &state = static_cast<const State &>(gs);
        const int w = state.shared->params.w;
        const int h = state.shared->params.h;
        const int sz = w * h;
        if (move_sv.empty()) return nullptr;

        std::unique_ptr<State> new_state;
        if (move_sv[0] == 's') {
            if (static_cast<int>(move_sv.size()) != sz + 1) return nullptr;
            new_state = std::make_unique<State>(state);
            for (int i = 0; i < sz; ++i)
                new_state->board[i] = move_sv[static_cast<std::size_t>(i + 1)] - '0';
            new_state->cheated = true;
        } else {
            std::string mstr(move_sv);
            const char *move = mstr.c_str();
            const char *delim = std::strchr(move, '_');
            if (!delim) return nullptr;
            char *endptr = nullptr;
            long value = std::strtol(delim + 1, &endptr, 0);
            if (*endptr || endptr == delim + 1) return nullptr;
            if (value < 0 || value > 9) return nullptr;

            new_state = std::make_unique<State>(state);
            while (*move) {
                long idx = std::strtol(move, &endptr, 0);
                if (endptr == move || idx < 0 || idx >= sz) return nullptr;
                new_state->board[static_cast<int>(idx)] = static_cast<int>(value);
                if (*endptr == '_') break;
                if (*endptr != ',') return nullptr;
                move = endptr + 1;
            }
        }

        if (!new_state->completed) {
            DisjointSet dsf(sz, DisjointSet::Mode::TrackMin);
            build_dsf(dsf, new_state->board.data(), w, h);
            bool done = true;
            for (int i = 0; i < sz; ++i) {
                if (new_state->board[i] != dsf.component_size(i)) {
                    done = false;
                    break;
                }
            }
            if (done) new_state->completed = true;
        }

        return new_state;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        x = (p.w + 1) * tilesize;
        y = (p.h + 1) * tilesize;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        float bg[3] = {0.0f, 0.0f, 0.0f};
        frontend_default_colour(fe, bg);

        std::vector<RGB> ret(NCOLOURS);
        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_GRID]       = {0.0f, 0.0f, 0.0f};
        ret[COL_HIGHLIGHT]  = {0.7f * bg[0], 0.7f * bg[1], 0.7f * bg[2]};
        ret[COL_CORRECT]    = {0.9f * bg[0], 0.9f * bg[1], 0.9f * bg[2]};
        ret[COL_CURSOR]     = {0.5f * bg[0], 0.5f * bg[1], 0.5f * bg[2]};
        ret[COL_ERROR]      = {1.0f, 0.85f * bg[1], 0.85f * bg[2]};
        ret[COL_USER]       = {0.0f, 0.6f * bg[1], 0.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        return std::make_unique<DrawState>(st.shared->params);
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &gs,
                int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(gs);
        const auto *ui = static_cast<const UI *>(gui);
        const int w = state.shared->params.w;
        const int h = state.shared->params.h;

        const bool flashy =
            flashtime > 0.0f &&
            (flashtime <= kFlashTime / 3.0f || flashtime >= kFlashTime * 2.0f / 3.0f);

        if (!ds.started) {
            int border = ds.border(), bw = ds.border_width(), ts = ds.tilesize;
            dr.rect(border - bw, border - bw,
                    w * ts + 2 * bw + 1, h * ts + 2 * bw + 1, COL_GRID);
            dr.update(0, 0, w * ts + 2 * border, h * ts + 2 * border);
            ds.started = true;
        }

        draw_grid(dr, ds, state, ui, flashy, true, true);
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        assert(oldst.shared == newst.shared);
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
            *x = ds.border() + ui.cur_x * ds.tilesize;
            *y = ds.border() + ui.cur_y * ds.tilesize;
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *gui,
                    float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 600, gui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        const int w = state.shared->params.w;
        const int h = state.shared->params.h;

        DrawState ds(state.shared->params);
        ds.tilesize = tilesize;

        int c = print_mono_colour(dr.raw(), 1); assert(c == COL_BACKGROUND);
        c = print_mono_colour(dr.raw(), 0); assert(c == COL_GRID);
        c = print_mono_colour(dr.raw(), 1); assert(c == COL_HIGHLIGHT);
        c = print_mono_colour(dr.raw(), 1); assert(c == COL_CORRECT);
        c = print_mono_colour(dr.raw(), 1); assert(c == COL_ERROR);
        c = print_mono_colour(dr.raw(), 0); assert(c == COL_USER);
        (void)c;

        int border = ds.border(), bw = ds.border_width();
        dr.rect(border - bw, border - bw,
                w * tilesize + 2 * bw + 1, h * tilesize + 2 * bw + 1, COL_GRID);

        bool borders = false;
        for (int i = 0; i < w * h; ++i) {
            if (state.board[i] && !state.shared->clues[static_cast<std::size_t>(i)]) {
                borders = true;
                break;
            }
        }

        print_line_width(dr.raw(), tilesize / 64);
        draw_grid(dr, ds, state, nullptr, false, borders, false);
    }
};

} // namespace puzzles::filling_game

PUZZLES_REGISTER_GAME(filling, puzzles::filling_game::FillingGame)

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::filling_game;
    FillingGame game;

    if (argc > 1 && std::strcmp(argv[1], "--verbose") == 0) {
        verbose = true;
        ++argv;
    }

    while (*++argv) {
        char *par = *argv;
        char *desc = par;
        while (*desc != '\0' && *desc != ':') ++desc;
        if (*desc == '\0') {
            std::fprintf(stderr, "bad puzzle id: %s", par);
            continue;
        }
        *desc++ = '\0';

        Params params;
        game.decode_params(params, par);
        auto gs = game.new_game(nullptr, params, desc);
        auto &state = *static_cast<State *>(gs.get());
        if (solver(state.board.data(), params.w, params.h, nullptr))
            std::printf("%s:%s: solvable\n", par, desc);
        else
            std::printf("%s:%s: not solvable\n", par, desc);
    }
    return 0;
}

#endif
