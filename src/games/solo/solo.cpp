/*
 * solo.cpp: the number-placing puzzle most popularly known as `Sudoku'.
 */

#include "puzzles/dsf.hpp"
#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::solo_game {

#ifdef STANDALONE_SOLVER
static int solver_show_working = 0;
static int solver_recurse_depth = 0;
#endif

using digit = unsigned char;
constexpr int kOrderMax = 255;
constexpr int kPreferredTileSize = 48;
constexpr float kFlashTime = 0.4f;

enum Symmetry {
    SYMM_NONE, SYMM_ROT2, SYMM_ROT4, SYMM_REF2, SYMM_REF2D,
    SYMM_REF4, SYMM_REF4D, SYMM_REF8
};

enum Difficulty {
    DIFF_BLOCK, DIFF_SIMPLE, DIFF_INTERSECT, DIFF_SET, DIFF_EXTREME,
    DIFF_RECURSIVE, DIFF_AMBIGUOUS, DIFF_IMPOSSIBLE
};

enum KillerDifficulty {
    DIFF_KSINGLE, DIFF_KMINMAX, DIFF_KSUMS, DIFF_KINTERSECT
};

enum Colour {
    COL_BACKGROUND,
    COL_XDIAGONALS,
    COL_GRID,
    COL_CLUE,
    COL_USER,
    COL_HIGHLIGHT,
    COL_ERROR,
    COL_PENCIL,
    COL_KILLER,
    NCOLOURS
};

enum PrefItem {
    PREF_PENCIL_KEEP_HIGHLIGHT,
    N_PREF_ITEMS
};

constexpr int kMax2Sums = 5;
constexpr int kMax3Sums = 8;
constexpr int kMax4Sums = 12;

static std::array<std::array<unsigned long, kMax2Sums>, 18> sum_bits2{};
static std::array<std::array<unsigned long, kMax3Sums>, 25> sum_bits3{};
static std::array<std::array<unsigned long, kMax4Sums>, 31> sum_bits4{};

struct Params : Cloneable<Params, GameParams> {
    int c = 3;
    int r = 3;
    int symm = SYMM_ROT2;
    int diff = DIFF_BLOCK;
    int kdiff = DIFF_KINTERSECT;
    bool xtype = false;
    bool killer = false;

    Params() = default;
    Params(int c_, int r_, int symm_, int diff_, int kdiff_, bool xtype_, bool killer_)
        : c(c_), r(r_), symm(symm_), diff(diff_), kdiff(kdiff_), xtype(xtype_), killer(killer_) {}
};

struct BlockStructure {
    int c = 0, r = 0, area = 0;
    int nr_blocks = 0, max_nr_squares = 0;
    std::vector<int> whichblock;
    std::vector<int> blocks_data;
    std::vector<int> nr_squares;
#ifdef STANDALONE_SOLVER
    std::vector<std::string> blocknames;
#endif

    BlockStructure() = default;
    BlockStructure(int c_, int r_, int area_, int max_sq, int nr_b)
        : c(c_), r(r_), area(area_), nr_blocks(nr_b), max_nr_squares(max_sq),
          whichblock(static_cast<std::size_t>(area_), 0),
          blocks_data(static_cast<std::size_t>(nr_b * max_sq), 0),
          nr_squares(static_cast<std::size_t>(nr_b), 0)
#ifdef STANDALONE_SOLVER
          , blocknames(static_cast<std::size_t>(c_ * r_))
#endif
    {}

    int *block(int b) noexcept {
        return blocks_data.data() + static_cast<std::size_t>(b) * static_cast<std::size_t>(max_nr_squares);
    }
    const int *block(int b) const noexcept {
        return blocks_data.data() + static_cast<std::size_t>(b) * static_cast<std::size_t>(max_nr_squares);
    }
};

struct State : Cloneable<State, GameState> {
    int cr = 0;
    std::shared_ptr<BlockStructure> blocks;
    std::shared_ptr<BlockStructure> kblocks;
    bool xtype = false;
    bool killer = false;
    std::vector<digit> grid;
    std::vector<digit> kgrid;
    std::vector<unsigned char> pencil;
    std::vector<unsigned char> immutable;
    bool completed = false;
    bool cheated = false;
};

struct UI : GameUI {
    int hx = 0, hy = 0;
    bool hpencil = false;
    bool hshow = false;
    bool hcursor = false;
    bool pencil_keep_highlight = false;
};

struct DrawState : GameDrawState {
    bool started = false;
    bool xtype = false;
    int cr = 0;
    int tilesize = 0;
    std::vector<digit> grid;
    std::vector<unsigned char> pencil;
    std::vector<unsigned char> hl;
    int nregions = 0;
    std::vector<int> entered_items;

    int border() const noexcept { return tilesize / 2; }
    int gridextra() const noexcept { return std::max(tilesize / 32, 1); }
    int size(int cr_) const noexcept { return cr_ * tilesize + 2 * border() + 1; }
};

struct DifficultyLevel {
    int maxdiff = DIFF_BLOCK;
    int maxkdiff = DIFF_KINTERSECT;
    int diff = DIFF_BLOCK;
    int kdiff = DIFF_KSINGLE;
};

namespace {

constexpr bool ondiag0(int cr, int xy) noexcept { return (xy % (cr + 1)) == 0; }
constexpr bool ondiag1(int cr, int xy) noexcept {
    return (xy % (cr - 1)) == 0 && xy > 0 && xy < cr * cr - 1;
}
constexpr int diag0(int cr, int i) noexcept { return i * (cr + 1); }
constexpr int diag1(int cr, int i) noexcept { return (i + 1) * (cr - 1); }

int find_sum_bits(unsigned long *array, int idx, int value_left,
                  int addends_left, int min_addend, unsigned long bitmask_so_far) {
    assert(addends_left >= 2);
    for (int i = min_addend; i < value_left; ++i) {
        unsigned long new_bitmask = bitmask_so_far | (1UL << i);
        assert(bitmask_so_far != new_bitmask);

        if (addends_left == 2) {
            int j = value_left - i;
            if (j <= i) break;
            if (j > 9) continue;
            array[idx++] = new_bitmask | (1UL << j);
        } else {
            idx = find_sum_bits(array, idx, value_left - i,
                                addends_left - 1, i + 1, new_bitmask);
        }
    }
    return idx;
}

void precompute_sum_bits() {
    for (int i = 3; i < 31; ++i) {
        if (i < 18) {
            int j = find_sum_bits(sum_bits2[static_cast<std::size_t>(i)].data(), 0, i, 2, 1, 0);
            assert(j <= kMax2Sums);
            if (j < kMax2Sums) sum_bits2[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] = 0;
        }
        if (i < 25) {
            int j = find_sum_bits(sum_bits3[static_cast<std::size_t>(i)].data(), 0, i, 3, 1, 0);
            assert(j <= kMax3Sums);
            if (j < kMax3Sums) sum_bits3[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] = 0;
        }
        int j = find_sum_bits(sum_bits4[static_cast<std::size_t>(i)].data(), 0, i, 4, 1, 0);
        assert(j <= kMax4Sums);
        if (j < kMax4Sums) sum_bits4[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] = 0;
    }
}

void split_block(BlockStructure &b, const int *squares, int nr_squares) {
    int previous_block = b.whichblock[static_cast<std::size_t>(squares[0])];
    int newblock = b.nr_blocks;

    assert(b.max_nr_squares >= nr_squares);
    assert(b.nr_squares[static_cast<std::size_t>(previous_block)] > nr_squares);

    b.nr_blocks++;
    b.blocks_data.resize(static_cast<std::size_t>(b.nr_blocks * b.max_nr_squares), 0);
    b.nr_squares.resize(static_cast<std::size_t>(b.nr_blocks), 0);

    for (int i = 0; i < nr_squares; ++i) {
        assert(b.whichblock[static_cast<std::size_t>(squares[i])] == previous_block);
        b.whichblock[static_cast<std::size_t>(squares[i])] = newblock;
        b.block(newblock)[i] = squares[i];
    }
    int j = 0;
    int prev_cnt = b.nr_squares[static_cast<std::size_t>(previous_block)];
    int *prev_ptr = b.block(previous_block);
    for (int i = 0; i < prev_cnt; ++i) {
        int sq = prev_ptr[i];
        int k = 0;
        for (; k < nr_squares; ++k)
            if (squares[k] == sq) break;
        if (k == nr_squares)
            prev_ptr[j++] = sq;
    }
    b.nr_squares[static_cast<std::size_t>(previous_block)] -= nr_squares;
    b.nr_squares[static_cast<std::size_t>(newblock)] = nr_squares;
}

void remove_from_block(BlockStructure &blocks, int b, int n) {
    blocks.whichblock[static_cast<std::size_t>(n)] = -1;
    int cnt = blocks.nr_squares[static_cast<std::size_t>(b)];
    int *ptr = blocks.block(b);
    int j = 0;
    for (int i = 0; i < cnt; ++i) {
        if (ptr[i] != n)
            ptr[j++] = ptr[i];
    }
    assert(j + 1 == cnt);
    blocks.nr_squares[static_cast<std::size_t>(b)]--;
}

/* ----------------------------------------------------------------------
 * Solver.
 */

struct SolverUsage {
    int cr = 0;
    const BlockStructure *blocks = nullptr;
    std::optional<BlockStructure> kblocks;
    std::optional<BlockStructure> extra_cages;
    std::vector<unsigned char> cube;
    digit *grid = nullptr;
    std::vector<digit> kclues;
    std::vector<digit> extra_clues;
    bool has_kclues = false;
    std::vector<unsigned char> row;
    std::vector<unsigned char> col;
    std::vector<unsigned char> blk;
    std::vector<unsigned char> diag;
    std::vector<int> regions;
    int nr_regions = 0;

    int cubepos2(int xy, int n) const noexcept { return xy * cr + n - 1; }
    int cubepos(int x, int y, int n) const noexcept { return cubepos2(y * cr + x, n); }
    unsigned char &cube_at(int x, int y, int n) noexcept { return cube[static_cast<std::size_t>(cubepos(x, y, n))]; }
    unsigned char &cube2(int xy, int n) noexcept { return cube[static_cast<std::size_t>(cubepos2(xy, n))]; }
};

struct SolverScratch {
    std::vector<unsigned char> grid, rowidx, colidx, set;
    std::vector<int> neighbours, bfsqueue;
    std::vector<int> indexlist, indexlist2;
#ifdef STANDALONE_SOLVER
    std::vector<int> bfsprev;
#endif

    explicit SolverScratch(int cr)
        : grid(static_cast<std::size_t>(cr * cr)),
          rowidx(static_cast<std::size_t>(cr)),
          colidx(static_cast<std::size_t>(cr)),
          set(static_cast<std::size_t>(cr)),
          neighbours(static_cast<std::size_t>(5 * cr)),
          bfsqueue(static_cast<std::size_t>(cr * cr)),
          indexlist(static_cast<std::size_t>(cr * cr)),
          indexlist2(static_cast<std::size_t>(cr))
#ifdef STANDALONE_SOLVER
          , bfsprev(static_cast<std::size_t>(cr * cr))
#endif
    {}
};

void solver_place(SolverUsage &usage, int x, int y, int n) {
    int cr = usage.cr;
    int sqindex = y * cr + x;

    assert(usage.cube_at(x, y, n));

    for (int i = 1; i <= cr; ++i)
        if (i != n) usage.cube_at(x, y, i) = 0;
    for (int i = 0; i < cr; ++i)
        if (i != y) usage.cube_at(x, i, n) = 0;
    for (int i = 0; i < cr; ++i)
        if (i != x) usage.cube_at(i, y, n) = 0;

    int bi = usage.blocks->whichblock[static_cast<std::size_t>(sqindex)];
    const int *bptr = usage.blocks->block(bi);
    for (int i = 0; i < cr; ++i) {
        int bp = bptr[i];
        if (bp != sqindex) usage.cube2(bp, n) = 0;
    }

    usage.grid[sqindex] = static_cast<digit>(n);
    usage.row[static_cast<std::size_t>(y * cr + n - 1)] = 1;
    usage.col[static_cast<std::size_t>(x * cr + n - 1)] = 1;
    usage.blk[static_cast<std::size_t>(bi * cr + n - 1)] = 1;

    if (!usage.diag.empty()) {
        if (ondiag0(cr, sqindex)) {
            for (int i = 0; i < cr; ++i)
                if (diag0(cr, i) != sqindex) usage.cube2(diag0(cr, i), n) = 0;
            usage.diag[static_cast<std::size_t>(n - 1)] = 1;
        }
        if (ondiag1(cr, sqindex)) {
            for (int i = 0; i < cr; ++i)
                if (diag1(cr, i) != sqindex) usage.cube2(diag1(cr, i), n) = 0;
            usage.diag[static_cast<std::size_t>(cr + n - 1)] = 1;
        }
    }
}

#if defined STANDALONE_SOLVER && defined __GNUC__
int solver_elim(SolverUsage &usage, const int *indices, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
int solver_intersect(SolverUsage &usage, const int *indices1, const int *indices2,
                     const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
int solver_set(SolverUsage &usage, SolverScratch &scratch, const int *indices,
               const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
#endif

int solver_elim(SolverUsage &usage, const int *indices
#ifdef STANDALONE_SOLVER
                , const char *fmt, ...
#endif
                ) {
    int cr = usage.cr;
    int m = 0, fpos = -1;

    for (int i = 0; i < cr; ++i) {
        if (usage.cube[static_cast<std::size_t>(indices[i])]) {
            fpos = indices[i];
            ++m;
        }
    }

    if (m == 1) {
        assert(fpos >= 0);
        int n = 1 + fpos % cr;
        int x = fpos / cr;
        int y = x / cr;
        x %= cr;

        if (!usage.grid[y * cr + x]) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working) {
                va_list ap;
                std::printf("%*s", solver_recurse_depth * 4, "");
                va_start(ap, fmt);
                std::vprintf(fmt, ap);
                va_end(ap);
                std::printf(":\n%*s  placing %d at (%d,%d)\n",
                            solver_recurse_depth * 4, "", n, 1 + x, 1 + y);
            }
#endif
            solver_place(usage, x, y, n);
            return +1;
        }
    } else if (m == 0) {
#ifdef STANDALONE_SOLVER
        if (solver_show_working) {
            va_list ap;
            std::printf("%*s", solver_recurse_depth * 4, "");
            va_start(ap, fmt);
            std::vprintf(fmt, ap);
            va_end(ap);
            std::printf(":\n%*s  no possibilities available\n",
                        solver_recurse_depth * 4, "");
        }
#endif
        return -1;
    }
    return 0;
}

int solver_intersect(SolverUsage &usage, const int *indices1, const int *indices2
#ifdef STANDALONE_SOLVER
                     , const char *fmt, ...
#endif
                     ) {
    int cr = usage.cr;

    for (int i = 0, j = 0; i < cr; ++i) {
        int p = indices1[i];
        while (j < cr && indices2[j] < p) ++j;
        if (usage.cube[static_cast<std::size_t>(p)]) {
            if (j < cr && indices2[j] == p)
                continue;
            else
                return 0;
        }
    }

    int ret = 0;
    for (int i = 0, j = 0; i < cr; ++i) {
        int p = indices2[i];
        while (j < cr && indices1[j] < p) ++j;
        if (usage.cube[static_cast<std::size_t>(p)] && (j >= cr || indices1[j] != p)) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working) {
                if (!ret) {
                    va_list ap;
                    std::printf("%*s", solver_recurse_depth * 4, "");
                    va_start(ap, fmt);
                    std::vprintf(fmt, ap);
                    va_end(ap);
                    std::printf(":\n");
                }
                int pn = 1 + p % cr;
                int px = p / cr;
                int py = px / cr;
                px %= cr;
                std::printf("%*s  ruling out %d at (%d,%d)\n",
                            solver_recurse_depth * 4, "", pn, 1 + px, 1 + py);
            }
#endif
            ret = +1;
            usage.cube[static_cast<std::size_t>(p)] = 0;
        }
    }
    return ret;
}

int solver_set(SolverUsage &usage, SolverScratch &scratch, const int *indices
#ifdef STANDALONE_SOLVER
               , const char *fmt, ...
#endif
               ) {
    int cr = usage.cr;
    auto &grid = scratch.grid;
    auto &rowidx = scratch.rowidx;
    auto &colidx = scratch.colidx;
    auto &set = scratch.set;

    std::fill(rowidx.begin(), rowidx.end(), 1);
    std::fill(colidx.begin(), colidx.end(), 1);
    for (int i = 0; i < cr; ++i) {
        int count = 0, first = -1;
        for (int j = 0; j < cr; ++j)
            if (usage.cube[static_cast<std::size_t>(indices[i * cr + j])])
                first = j, ++count;

        if (count == 0) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working) {
                va_list ap;
                std::printf("%*s", solver_recurse_depth * 4, "");
                va_start(ap, fmt);
                std::vprintf(fmt, ap);
                va_end(ap);
                std::printf(":\n%*s  solver_set: impossible on entry\n",
                            solver_recurse_depth * 4, "");
            }
#endif
            return -1;
        }
        if (count == 1)
            rowidx[static_cast<std::size_t>(i)] = colidx[static_cast<std::size_t>(first)] = 0;
    }

    int n = 0;
    for (int i = 0; i < cr; ++i)
        if (rowidx[static_cast<std::size_t>(i)])
            rowidx[static_cast<std::size_t>(n++)] = static_cast<unsigned char>(i);
    int jcnt = 0;
    for (int i = 0; i < cr; ++i)
        if (colidx[static_cast<std::size_t>(i)])
            colidx[static_cast<std::size_t>(jcnt++)] = static_cast<unsigned char>(i);
    assert(n == jcnt);

    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j)
            grid[static_cast<std::size_t>(i * cr + j)] =
                usage.cube[static_cast<std::size_t>(
                    indices[rowidx[static_cast<std::size_t>(i)] * cr + colidx[static_cast<std::size_t>(j)]])];

    std::fill(set.begin(), set.begin() + n, 0);
    int count = 0;
    while (true) {
        if (count > 1 && count < n - 1) {
            int rows = 0;
            for (int i = 0; i < n; ++i) {
                bool ok = true;
                for (int j = 0; j < n; ++j) {
                    if (set[static_cast<std::size_t>(j)] && grid[static_cast<std::size_t>(i * cr + j)]) {
                        ok = false;
                        break;
                    }
                }
                if (ok) ++rows;
            }

            if (rows > n - count) {
#ifdef STANDALONE_SOLVER
                if (solver_show_working) {
                    va_list ap;
                    std::printf("%*s", solver_recurse_depth * 4, "");
                    va_start(ap, fmt);
                    std::vprintf(fmt, ap);
                    va_end(ap);
                    std::printf(":\n%*s  contradiction reached\n",
                                solver_recurse_depth * 4, "");
                }
#endif
                return -1;
            }

            if (rows >= n - count) {
                bool progress = false;
                for (int i = 0; i < n; ++i) {
                    bool ok = true;
                    for (int j = 0; j < n; ++j) {
                        if (set[static_cast<std::size_t>(j)] && grid[static_cast<std::size_t>(i * cr + j)]) {
                            ok = false;
                            break;
                        }
                    }
                    if (!ok) {
                        for (int j = 0; j < n; ++j) {
                            if (!set[static_cast<std::size_t>(j)] && grid[static_cast<std::size_t>(i * cr + j)]) {
                                int fpos = indices[rowidx[static_cast<std::size_t>(i)] * cr +
                                                   colidx[static_cast<std::size_t>(j)]];
#ifdef STANDALONE_SOLVER
                                if (solver_show_working) {
                                    if (!progress) {
                                        va_list ap;
                                        std::printf("%*s", solver_recurse_depth * 4, "");
                                        va_start(ap, fmt);
                                        std::vprintf(fmt, ap);
                                        va_end(ap);
                                        std::printf(":\n");
                                    }
                                    int pn = 1 + fpos % cr;
                                    int px = fpos / cr;
                                    int py = px / cr;
                                    px %= cr;
                                    std::printf("%*s  ruling out %d at (%d,%d)\n",
                                                solver_recurse_depth * 4, "", pn, 1 + px, 1 + py);
                                }
#endif
                                progress = true;
                                usage.cube[static_cast<std::size_t>(fpos)] = 0;
                            }
                        }
                    }
                }
                if (progress) return +1;
            }
        }

        int i = n;
        while (i > 0 && set[static_cast<std::size_t>(i - 1)]) {
            set[static_cast<std::size_t>(--i)] = 0;
            --count;
        }
        if (i > 0) {
            set[static_cast<std::size_t>(--i)] = 1;
            ++count;
        } else {
            break;
        }
    }
    return 0;
}

int solver_forcing(SolverUsage &usage, SolverScratch &scratch) {
    int cr = usage.cr;
    auto &bfsqueue = scratch.bfsqueue;
#ifdef STANDALONE_SOLVER
    auto &bfsprev = scratch.bfsprev;
#endif
    auto &number = scratch.grid;
    auto &neighbours = scratch.neighbours;

    for (int y = 0; y < cr; ++y) {
        for (int x = 0; x < cr; ++x) {
            int count = 0, t = 0;
            for (int n = 1; n <= cr; ++n)
                if (usage.cube_at(x, y, n)) ++count, t += n;
            if (count != 2) continue;

            for (int n = 1; n <= cr; ++n) {
                if (!usage.cube_at(x, y, n)) continue;

                int orign = n;
                std::fill(number.begin(), number.end(), static_cast<unsigned char>(cr + 1));
                int head = 0, tail = 0;
                bfsqueue[static_cast<std::size_t>(tail++)] = y * cr + x;
#ifdef STANDALONE_SOLVER
                bfsprev[static_cast<std::size_t>(y * cr + x)] = -1;
#endif
                number[static_cast<std::size_t>(y * cr + x)] = static_cast<unsigned char>(t - n);

                while (head < tail) {
                    int xx = bfsqueue[static_cast<std::size_t>(head++)];
                    int yy = xx / cr;
                    xx %= cr;
                    int currn = number[static_cast<std::size_t>(yy * cr + xx)];

                    int nneighbours = 0;
                    for (int yt = 0; yt < cr; ++yt)
                        neighbours[static_cast<std::size_t>(nneighbours++)] = yt * cr + xx;
                    for (int xt = 0; xt < cr; ++xt)
                        neighbours[static_cast<std::size_t>(nneighbours++)] = yy * cr + xt;
                    int bi = usage.blocks->whichblock[static_cast<std::size_t>(yy * cr + xx)];
                    const int *bptr = usage.blocks->block(bi);
                    for (int yt = 0; yt < cr; ++yt)
                        neighbours[static_cast<std::size_t>(nneighbours++)] = bptr[yt];
                    if (!usage.diag.empty()) {
                        int sqindex = yy * cr + xx;
                        if (ondiag0(cr, sqindex)) {
                            for (int i = 0; i < cr; ++i)
                                neighbours[static_cast<std::size_t>(nneighbours++)] = diag0(cr, i);
                        }
                        if (ondiag1(cr, sqindex)) {
                            for (int i = 0; i < cr; ++i)
                                neighbours[static_cast<std::size_t>(nneighbours++)] = diag1(cr, i);
                        }
                    }

                    for (int i = 0; i < nneighbours; ++i) {
                        int xt = neighbours[static_cast<std::size_t>(i)] % cr;
                        int yt = neighbours[static_cast<std::size_t>(i)] / cr;

                        if (number[static_cast<std::size_t>(yt * cr + xt)] <= cr) continue;
                        if (!usage.cube_at(xt, yt, currn)) continue;
                        if (xt == xx && yt == yy) continue;

                        int cc = 0, tt = 0;
                        for (int nn = 1; nn <= cr; ++nn)
                            if (usage.cube_at(xt, yt, nn)) ++cc, tt += nn;
                        if (cc == 2) {
                            bfsqueue[static_cast<std::size_t>(tail++)] = yt * cr + xt;
#ifdef STANDALONE_SOLVER
                            bfsprev[static_cast<std::size_t>(yt * cr + xt)] = yy * cr + xx;
#endif
                            number[static_cast<std::size_t>(yt * cr + xt)] =
                                static_cast<unsigned char>(tt - currn);
                        }

                        if (currn == orign &&
                            (xt == x || yt == y ||
                             usage.blocks->whichblock[static_cast<std::size_t>(yt * cr + xt)] ==
                             usage.blocks->whichblock[static_cast<std::size_t>(y * cr + x)] ||
                             (!usage.diag.empty() &&
                              ((ondiag0(cr, yt * cr + xt) && ondiag0(cr, y * cr + x)) ||
                               (ondiag1(cr, yt * cr + xt) && ondiag1(cr, y * cr + x)))))) {
#ifdef STANDALONE_SOLVER
                            if (solver_show_working) {
                                const char *sep = "";
                                std::printf("%*sforcing chain, %d at ends of ",
                                            solver_recurse_depth * 4, "", orign);
                                int xl = xx, yl = yy;
                                while (true) {
                                    std::printf("%s(%d,%d)", sep, 1 + xl, 1 + yl);
                                    xl = bfsprev[static_cast<std::size_t>(yl * cr + xl)];
                                    if (xl < 0) break;
                                    yl = xl / cr;
                                    xl %= cr;
                                    sep = "-";
                                }
                                std::printf("\n%*s  ruling out %d at (%d,%d)\n",
                                            solver_recurse_depth * 4, "", orign, 1 + xt, 1 + yt);
                            }
#endif
                            usage.cube_at(xt, yt, orign) = 0;
                            return 1;
                        }
                    }
                }
            }
        }
    }
    return 0;
}

int solver_killer_minmax(SolverUsage &usage, const BlockStructure &cages,
                         const std::vector<digit> &clues, int b
#ifdef STANDALONE_SOLVER
                         , const char *extra
#endif
                         ) {
    int cr = usage.cr;
    int ret = 0;
    int nsquares = cages.nr_squares[static_cast<std::size_t>(b)];

    if (clues[static_cast<std::size_t>(b)] == 0) return 0;

    const int *bptr = cages.block(b);
    for (int i = 0; i < nsquares; ++i) {
        int x = bptr[i];
        for (int n = 1; n <= cr; ++n) {
            if (!usage.cube2(x, n)) continue;
            int maxval = 0, minval = 0;
            for (int j = 0; j < nsquares; ++j) {
                if (i == j) continue;
                int y = bptr[j];
                for (int m = 1; m <= cr; ++m)
                    if (usage.cube2(y, m)) { minval += m; break; }
                for (int m = cr; m > 0; --m)
                    if (usage.cube2(y, m)) { maxval += m; break; }
            }
            if (maxval + n < clues[static_cast<std::size_t>(b)]) {
                usage.cube2(x, n) = 0;
                ret = 1;
#ifdef STANDALONE_SOLVER
                if (solver_show_working)
                    std::printf("%*s  ruling out %d at (%d,%d) as too low %s\n",
                                solver_recurse_depth * 4, "killer minmax analysis",
                                n, 1 + x % cr, 1 + x / cr, extra);
#endif
            }
            if (minval + n > clues[static_cast<std::size_t>(b)]) {
                usage.cube2(x, n) = 0;
                ret = 1;
#ifdef STANDALONE_SOLVER
                if (solver_show_working)
                    std::printf("%*s  ruling out %d at (%d,%d) as too high %s\n",
                                solver_recurse_depth * 4, "killer minmax analysis",
                                n, 1 + x % cr, 1 + x / cr, extra);
#endif
            }
        }
    }
    return ret;
}

int solver_killer_sums(SolverUsage &usage, int b, const BlockStructure &cages,
                       int clue, bool cage_is_region
#ifdef STANDALONE_SOLVER
                       , const char *cage_type
#endif
                       ) {
    int cr = usage.cr;
    int nsquares = cages.nr_squares[static_cast<std::size_t>(b)];

    if (clue == 0) {
        assert(nsquares == 0);
        return 0;
    }
    if (nsquares == 0) {
#ifdef STANDALONE_SOLVER
        if (solver_show_working)
            std::printf("%*skiller: cage has no usable squares left\n",
                        solver_recurse_depth * 4, "");
#endif
        return -1;
    }
    if (nsquares < 2 || nsquares > 4) return 0;

    const int *bptr = cages.block(b);
    if (!cage_is_region) {
        int known_row = -1, known_col = -1, known_block = -1;
        for (int i = 0; i < nsquares; ++i) {
            int x = bptr[i];
            assert(usage.grid[x] == 0);
            if (i == 0) {
                known_row = x / cr;
                known_col = x % cr;
                known_block = usage.blocks->whichblock[static_cast<std::size_t>(x)];
            } else {
                if (known_row != x / cr) known_row = -1;
                if (known_col != x % cr) known_col = -1;
                if (known_block != usage.blocks->whichblock[static_cast<std::size_t>(x)]) known_block = -1;
            }
        }
        if (known_block == -1 && known_col == -1 && known_row == -1)
            return 0;
    }

    const unsigned long *sumbits = nullptr;
    int max_sums = 0;
    if (nsquares == 2) {
        if (clue < 3 || clue > 17) return -1;
        sumbits = sum_bits2[static_cast<std::size_t>(clue)].data();
        max_sums = kMax2Sums;
    } else if (nsquares == 3) {
        if (clue < 6 || clue > 24) return -1;
        sumbits = sum_bits3[static_cast<std::size_t>(clue)].data();
        max_sums = kMax3Sums;
    } else {
        if (clue < 10 || clue > 30) return -1;
        sumbits = sum_bits4[static_cast<std::size_t>(clue)].data();
        max_sums = kMax4Sums;
    }

    unsigned long possible_addends = 0;
    for (int i = 0; i < max_sums; ++i) {
        unsigned long bits = sumbits[i];
        if (bits == 0) break;

        int j = 0;
        for (; j < nsquares; ++j) {
            unsigned long square_bits = bits;
            int x = bptr[j];
            for (int n = 1; n <= cr; ++n)
                if (!usage.cube2(x, n))
                    square_bits &= ~(1UL << n);
            if (square_bits == 0) break;
        }
        if (j == nsquares)
            possible_addends |= bits;
    }

    if (possible_addends == 0) return -1;

    int ret = 0;
    for (int i = 0; i < nsquares; ++i) {
        int x = bptr[i];
        for (int n = 1; n <= cr; ++n) {
            if (!usage.cube2(x, n)) continue;
            if ((possible_addends & (1UL << n)) == 0) {
                usage.cube2(x, n) = 0;
                ret = 1;
#ifdef STANDALONE_SOLVER
                if (solver_show_working) {
                    std::printf("%*s  using %s\n",
                                solver_recurse_depth * 4, "killer sums analysis", cage_type);
                    std::printf("%*s  ruling out %d at (%d,%d) due to impossible %d-sum\n",
                                solver_recurse_depth * 4, "", n, 1 + x % cr, 1 + x / cr, nsquares);
                }
#endif
            }
        }
    }
    return ret;
}

int filter_whole_cages(const SolverUsage &usage, int *squares, int n, int &filtered_sum) {
    filtered_sum = 0;
    int j = 0;
    for (int i = 0; i < n; ++i) {
        if (usage.grid[squares[i]])
            filtered_sum += usage.grid[squares[i]];
        else
            squares[j++] = squares[i];
    }
    n = j;

    int off = 0;
    const auto &kb = *usage.kblocks;
    for (int b = 0; b < kb.nr_blocks && off < n; ++b) {
        int b_squares = kb.nr_squares[static_cast<std::size_t>(b)];
        if (b_squares == 0) continue;

        int matched = 0;
        const int *bptr = kb.block(b);
        for (int i = 0; i < b_squares; ++i) {
            for (int k = off; k < n; ++k) {
                if (squares[k] == bptr[i]) {
                    std::swap(squares[off + matched], squares[k]);
                    ++matched;
                    break;
                }
            }
        }
        if (matched != b_squares) {
            off += matched;
            continue;
        }
        std::memmove(squares + off, squares + off + matched,
                     static_cast<std::size_t>(n - off - matched) * sizeof(*squares));
        n -= matched;
        filtered_sum += usage.kclues[static_cast<std::size_t>(b)];
    }
    assert(off == n);
    return off;
}

void solver(int cr, const BlockStructure &blocks, const BlockStructure *kblocks,
            bool xtype, digit *grid, const digit *kgrid, DifficultyLevel &dlev) {
    int diff = DIFF_BLOCK;
    int kdiff = DIFF_KSINGLE;

    SolverUsage usage;
    usage.cr = cr;
    usage.blocks = &blocks;
    if (kblocks) {
        usage.kblocks = *kblocks;
        usage.extra_cages.emplace(kblocks->c, kblocks->r, cr * cr, cr, cr * cr);
        usage.extra_clues.assign(static_cast<std::size_t>(cr * cr), 0);
    }
    usage.cube.assign(static_cast<std::size_t>(cr * cr * cr), 1);
    usage.grid = grid;

    if (kgrid) {
        assert(kblocks);
        int nclues = kblocks->nr_blocks;
        usage.kclues.assign(static_cast<std::size_t>(cr * cr), 0);
        for (int i = 0; i < nclues; ++i) {
            const int *bptr = kblocks->block(i);
            for (int n = 0; n < kblocks->nr_squares[static_cast<std::size_t>(i)]; ++n) {
                if (kgrid[bptr[n]] != 0)
                    usage.kclues[static_cast<std::size_t>(i)] = kgrid[bptr[n]];
            }
            assert(usage.kclues[static_cast<std::size_t>(i)] > 0);
        }
        usage.has_kclues = true;
    }

    usage.row.assign(static_cast<std::size_t>(cr * cr), 0);
    usage.col.assign(static_cast<std::size_t>(cr * cr), 0);
    usage.blk.assign(static_cast<std::size_t>(cr * cr), 0);
    if (xtype)
        usage.diag.assign(static_cast<std::size_t>(cr * 2), 0);

    usage.nr_regions = cr * 3 + (xtype ? 2 : 0);
    usage.regions.assign(static_cast<std::size_t>(cr * usage.nr_regions), 0);

    for (int n = 0; n < cr; ++n) {
        const int *bptr = blocks.block(n);
        for (int i = 0; i < cr; ++i) {
            usage.regions[static_cast<std::size_t>(cr * n * 3 + i)] = n * cr + i;
            usage.regions[static_cast<std::size_t>(cr * n * 3 + cr + i)] = i * cr + n;
            usage.regions[static_cast<std::size_t>(cr * n * 3 + 2 * cr + i)] = bptr[i];
        }
    }

    SolverScratch scratch(cr);

    bool impossible = false;
    for (int x = 0; x < cr && !impossible; ++x) {
        for (int y = 0; y < cr; ++y) {
            int n = grid[y * cr + x];
            if (n) {
                if (!usage.cube_at(x, y, n)) {
                    diff = DIFF_IMPOSSIBLE;
                    impossible = true;
                    break;
                }
                solver_place(usage, x, y, n);
            }
        }
    }

    while (!impossible) {
        bool restarted = false;

        // Blockwise positional elimination
        for (int b = 0; b < cr && !restarted && !impossible; ++b) {
            const int *bptr = blocks.block(b);
            for (int n = 1; n <= cr; ++n) {
                if (!usage.blk[static_cast<std::size_t>(b * cr + n - 1)]) {
                    for (int i = 0; i < cr; ++i)
                        scratch.indexlist[static_cast<std::size_t>(i)] = usage.cubepos2(bptr[i], n);
                    int ret = solver_elim(usage, scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                                          , "positional elimination, %d in block %s",
                                          n, blocks.blocknames[static_cast<std::size_t>(b)].c_str()
#endif
                                          );
                    if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
                    if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_BLOCK)); restarted = true; break; }
                }
            }
        }
        if (restarted) continue;
        if (impossible) break;

        if (usage.has_kclues) {
            bool changed = false;
            auto &kb = *usage.kblocks;

            for (int b = 0; b < kb.nr_blocks && !impossible; ++b) {
                for (int i = kb.nr_squares[static_cast<std::size_t>(b)] - 1; i >= 0; --i) {
                    int x = kb.block(b)[i];
                    int t = usage.grid[x];
                    if (t == 0) continue;
                    remove_from_block(kb, b, x);
                    if (t > usage.kclues[static_cast<std::size_t>(b)]) {
                        diff = DIFF_IMPOSSIBLE;
                        impossible = true;
                        break;
                    }
                    usage.kclues[static_cast<std::size_t>(b)] =
                        static_cast<digit>(usage.kclues[static_cast<std::size_t>(b)] - t);
                    const int *bptr = kb.block(b);
                    for (int n = 0; n < kb.nr_squares[static_cast<std::size_t>(b)]; ++n)
                        usage.cube2(bptr[n], t) = 0;
                }
            }
            if (impossible) break;

            for (int b = 0; b < kb.nr_blocks; ++b) {
                if (kb.nr_squares[static_cast<std::size_t>(b)] == 1) {
                    int v = usage.kclues[static_cast<std::size_t>(b)];
                    if (v < 1 || v > cr) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
                    int sq = kb.block(b)[0];
                    int x = sq % cr, y = sq / cr;
                    if (!usage.cube_at(x, y, v)) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
                    solver_place(usage, x, y, v);
#ifdef STANDALONE_SOLVER
                    if (solver_show_working) {
                        std::printf("%*s  placing %d at (%d,%d)\n",
                                    solver_recurse_depth * 4, "killer single-square cage",
                                    v, 1 + x % cr, 1 + x / cr);
                    }
#endif
                    changed = true;
                }
            }
            if (impossible) break;
            if (changed) {
                kdiff = std::max(kdiff, static_cast<int>(DIFF_KSINGLE));
                continue;
            }
        }

        if (dlev.maxkdiff >= DIFF_KINTERSECT && usage.has_kclues) {
            bool changed = false;
            auto &kb = *usage.kblocks;
            auto &ec = *usage.extra_cages;
            ec.nr_blocks = 0;
            for (int i = 0; i < 3 && !impossible; ++i) {
                for (int n = 0; n < cr; ++n) {
                    const int *region = usage.regions.data() + cr * n * 3 + i * cr;
                    int sum = cr * (cr + 1) / 2;
                    int n_extra = ec.nr_blocks;
                    int *extra_list = ec.block(n_extra);
                    std::memcpy(extra_list, region, static_cast<std::size_t>(cr) * sizeof(*extra_list));

                    int filtered = 0;
                    int nsquares = filter_whole_cages(usage, extra_list, cr, filtered);
                    sum -= filtered;
                    if (nsquares == cr || nsquares == 0) continue;
                    if (dlev.maxdiff >= DIFF_RECURSIVE) {
                        if (sum <= 0) {
                            dlev.diff = DIFF_IMPOSSIBLE;
                            impossible = true;
                            break;
                        }
                    }
                    assert(sum > 0);

                    if (nsquares == 1) {
                        if (sum > cr) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
                        int x = extra_list[0] % cr, y = extra_list[0] / cr;
                        if (!usage.cube_at(x, y, sum)) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
                        solver_place(usage, x, y, sum);
                        changed = true;
#ifdef STANDALONE_SOLVER
                        if (solver_show_working) {
                            std::printf("%*s  placing %d at (%d,%d)\n",
                                        solver_recurse_depth * 4, "killer single-square deduced cage",
                                        sum, 1 + x, 1 + y);
                        }
#endif
                    }

                    int b = kb.whichblock[static_cast<std::size_t>(extra_list[0])];
                    int x = 1;
                    for (; x < nsquares; ++x)
                        if (kb.whichblock[static_cast<std::size_t>(extra_list[x])] != b) break;
                    if (x == nsquares) {
                        assert(kb.nr_squares[static_cast<std::size_t>(b)] > nsquares);
                        split_block(kb, extra_list, nsquares);
                        assert(kb.nr_squares[static_cast<std::size_t>(kb.nr_blocks - 1)] == nsquares);
                        usage.kclues[static_cast<std::size_t>(kb.nr_blocks - 1)] = static_cast<digit>(sum);
                        usage.kclues[static_cast<std::size_t>(b)] =
                            static_cast<digit>(usage.kclues[static_cast<std::size_t>(b)] - sum);
                    } else {
                        ec.nr_squares[static_cast<std::size_t>(n_extra)] = nsquares;
                        ec.nr_blocks++;
                        usage.extra_clues[static_cast<std::size_t>(n_extra)] = static_cast<digit>(sum);
                    }
                }
            }
            if (impossible) break;
            if (changed) {
                kdiff = std::max(kdiff, static_cast<int>(DIFF_KINTERSECT));
                continue;
            }
        }

        if (dlev.maxkdiff >= DIFF_KMINMAX && usage.has_kclues) {
            bool changed = false;
            const auto &kb = *usage.kblocks;
            const auto &ec = *usage.extra_cages;
            for (int b = 0; b < kb.nr_blocks; ++b) {
                int ret = solver_killer_minmax(usage, kb, usage.kclues, b
#ifdef STANDALONE_SOLVER
                                               , ""
#endif
                                               );
                if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
                if (ret > 0) changed = true;
            }
            if (impossible) break;
            for (int b = 0; b < ec.nr_blocks; ++b) {
                int ret = solver_killer_minmax(usage, ec, usage.extra_clues, b
#ifdef STANDALONE_SOLVER
                                               , "using deduced cages"
#endif
                                               );
                if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
                if (ret > 0) changed = true;
            }
            if (impossible) break;
            if (changed) {
                kdiff = std::max(kdiff, static_cast<int>(DIFF_KMINMAX));
                continue;
            }
        }

        if (dlev.maxkdiff >= DIFF_KSUMS && usage.has_kclues) {
            bool changed = false;
            const auto &kb = *usage.kblocks;
            const auto &ec = *usage.extra_cages;
            for (int b = 0; b < kb.nr_blocks; ++b) {
                int ret = solver_killer_sums(usage, b, kb, usage.kclues[static_cast<std::size_t>(b)], true
#ifdef STANDALONE_SOLVER
                                             , "regular clues"
#endif
                                             );
                if (ret > 0) { changed = true; kdiff = std::max(kdiff, static_cast<int>(DIFF_KSUMS)); }
                else if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
            }
            if (impossible) break;
            for (int b = 0; b < ec.nr_blocks; ++b) {
                int ret = solver_killer_sums(usage, b, ec, usage.extra_clues[static_cast<std::size_t>(b)], false
#ifdef STANDALONE_SOLVER
                                             , "deduced clues"
#endif
                                             );
                if (ret > 0) { changed = true; kdiff = std::max(kdiff, static_cast<int>(DIFF_KSUMS)); }
                else if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
            }
            if (impossible) break;
            if (changed) continue;
        }

        if (dlev.maxdiff <= DIFF_BLOCK) break;

        // Row-wise positional elimination
        for (int y = 0; y < cr && !restarted && !impossible; ++y) {
            for (int n = 1; n <= cr; ++n) {
                if (!usage.row[static_cast<std::size_t>(y * cr + n - 1)]) {
                    for (int x = 0; x < cr; ++x)
                        scratch.indexlist[static_cast<std::size_t>(x)] = usage.cubepos(x, y, n);
                    int ret = solver_elim(usage, scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                                          , "positional elimination, %d in row %d", n, 1 + y
#endif
                                          );
                    if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
                    if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_SIMPLE)); restarted = true; break; }
                }
            }
        }
        if (restarted) continue;
        if (impossible) break;

        // Column-wise positional elimination
        for (int x = 0; x < cr && !restarted && !impossible; ++x) {
            for (int n = 1; n <= cr; ++n) {
                if (!usage.col[static_cast<std::size_t>(x * cr + n - 1)]) {
                    for (int y = 0; y < cr; ++y)
                        scratch.indexlist[static_cast<std::size_t>(y)] = usage.cubepos(x, y, n);
                    int ret = solver_elim(usage, scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                                          , "positional elimination, %d in column %d", n, 1 + x
#endif
                                          );
                    if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
                    if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_SIMPLE)); restarted = true; break; }
                }
            }
        }
        if (restarted) continue;
        if (impossible) break;

        // X-diagonal positional elimination
        if (!usage.diag.empty()) {
            for (int n = 1; n <= cr && !restarted && !impossible; ++n) {
                if (!usage.diag[static_cast<std::size_t>(n - 1)]) {
                    for (int i = 0; i < cr; ++i)
                        scratch.indexlist[static_cast<std::size_t>(i)] = usage.cubepos2(diag0(cr, i), n);
                    int ret = solver_elim(usage, scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                                          , "positional elimination, %d in \\-diagonal", n
#endif
                                          );
                    if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
                    if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_SIMPLE)); restarted = true; break; }
                }
            }
            if (restarted) continue;
            if (impossible) break;

            for (int n = 1; n <= cr && !restarted && !impossible; ++n) {
                if (!usage.diag[static_cast<std::size_t>(cr + n - 1)]) {
                    for (int i = 0; i < cr; ++i)
                        scratch.indexlist[static_cast<std::size_t>(i)] = usage.cubepos2(diag1(cr, i), n);
                    int ret = solver_elim(usage, scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                                          , "positional elimination, %d in /-diagonal", n
#endif
                                          );
                    if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
                    if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_SIMPLE)); restarted = true; break; }
                }
            }
            if (restarted) continue;
            if (impossible) break;
        }

        // Numeric elimination
        for (int x = 0; x < cr && !restarted && !impossible; ++x) {
            for (int y = 0; y < cr; ++y) {
                if (!usage.grid[y * cr + x]) {
                    for (int n = 1; n <= cr; ++n)
                        scratch.indexlist[static_cast<std::size_t>(n - 1)] = usage.cubepos(x, y, n);
                    int ret = solver_elim(usage, scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                                          , "numeric elimination at (%d,%d)", 1 + x, 1 + y
#endif
                                          );
                    if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
                    if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_SIMPLE)); restarted = true; break; }
                }
            }
        }
        if (restarted) continue;
        if (impossible) break;

        if (dlev.maxdiff <= DIFF_SIMPLE) break;

        // Intersectional analysis, rows vs blocks
        for (int y = 0; y < cr && !restarted; ++y) {
            for (int b = 0; b < cr && !restarted; ++b) {
                const int *bptr = blocks.block(b);
                for (int n = 1; n <= cr; ++n) {
                    if (usage.row[static_cast<std::size_t>(y * cr + n - 1)] ||
                        usage.blk[static_cast<std::size_t>(b * cr + n - 1)])
                        continue;
                    for (int i = 0; i < cr; ++i) {
                        scratch.indexlist[static_cast<std::size_t>(i)] = usage.cubepos(i, y, n);
                        scratch.indexlist2[static_cast<std::size_t>(i)] = usage.cubepos2(bptr[i], n);
                    }
                    if (solver_intersect(usage, scratch.indexlist.data(), scratch.indexlist2.data()
#ifdef STANDALONE_SOLVER
                                         , "intersectional analysis, %d in row %d vs block %s",
                                         n, 1 + y, blocks.blocknames[static_cast<std::size_t>(b)].c_str()
#endif
                                         ) ||
                        solver_intersect(usage, scratch.indexlist2.data(), scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                                         , "intersectional analysis, %d in block %s vs row %d",
                                         n, blocks.blocknames[static_cast<std::size_t>(b)].c_str(), 1 + y
#endif
                                         )) {
                        diff = std::max(diff, static_cast<int>(DIFF_INTERSECT));
                        restarted = true;
                        break;
                    }
                }
            }
        }
        if (restarted) continue;

        // Intersectional analysis, columns vs blocks
        for (int x = 0; x < cr && !restarted; ++x) {
            for (int b = 0; b < cr && !restarted; ++b) {
                const int *bptr = blocks.block(b);
                for (int n = 1; n <= cr; ++n) {
                    if (usage.col[static_cast<std::size_t>(x * cr + n - 1)] ||
                        usage.blk[static_cast<std::size_t>(b * cr + n - 1)])
                        continue;
                    for (int i = 0; i < cr; ++i) {
                        scratch.indexlist[static_cast<std::size_t>(i)] = usage.cubepos(x, i, n);
                        scratch.indexlist2[static_cast<std::size_t>(i)] = usage.cubepos2(bptr[i], n);
                    }
                    if (solver_intersect(usage, scratch.indexlist.data(), scratch.indexlist2.data()
#ifdef STANDALONE_SOLVER
                                         , "intersectional analysis, %d in column %d vs block %s",
                                         n, 1 + x, blocks.blocknames[static_cast<std::size_t>(b)].c_str()
#endif
                                         ) ||
                        solver_intersect(usage, scratch.indexlist2.data(), scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                                         , "intersectional analysis, %d in block %s vs column %d",
                                         n, blocks.blocknames[static_cast<std::size_t>(b)].c_str(), 1 + x
#endif
                                         )) {
                        diff = std::max(diff, static_cast<int>(DIFF_INTERSECT));
                        restarted = true;
                        break;
                    }
                }
            }
        }
        if (restarted) continue;

        if (!usage.diag.empty()) {
            for (int b = 0; b < cr && !restarted; ++b) {
                const int *bptr = blocks.block(b);
                for (int n = 1; n <= cr; ++n) {
                    if (usage.diag[static_cast<std::size_t>(n - 1)] ||
                        usage.blk[static_cast<std::size_t>(b * cr + n - 1)])
                        continue;
                    for (int i = 0; i < cr; ++i) {
                        scratch.indexlist[static_cast<std::size_t>(i)] = usage.cubepos2(diag0(cr, i), n);
                        scratch.indexlist2[static_cast<std::size_t>(i)] = usage.cubepos2(bptr[i], n);
                    }
                    if (solver_intersect(usage, scratch.indexlist.data(), scratch.indexlist2.data()
#ifdef STANDALONE_SOLVER
                                         , "intersectional analysis, %d in \\-diagonal vs block %s",
                                         n, blocks.blocknames[static_cast<std::size_t>(b)].c_str()
#endif
                                         ) ||
                        solver_intersect(usage, scratch.indexlist2.data(), scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                                         , "intersectional analysis, %d in block %s vs \\-diagonal",
                                         n, blocks.blocknames[static_cast<std::size_t>(b)].c_str()
#endif
                                         )) {
                        diff = std::max(diff, static_cast<int>(DIFF_INTERSECT));
                        restarted = true;
                        break;
                    }
                }
            }
            if (restarted) continue;

            for (int b = 0; b < cr && !restarted; ++b) {
                const int *bptr = blocks.block(b);
                for (int n = 1; n <= cr; ++n) {
                    if (usage.diag[static_cast<std::size_t>(cr + n - 1)] ||
                        usage.blk[static_cast<std::size_t>(b * cr + n - 1)])
                        continue;
                    for (int i = 0; i < cr; ++i) {
                        scratch.indexlist[static_cast<std::size_t>(i)] = usage.cubepos2(diag1(cr, i), n);
                        scratch.indexlist2[static_cast<std::size_t>(i)] = usage.cubepos2(bptr[i], n);
                    }
                    if (solver_intersect(usage, scratch.indexlist.data(), scratch.indexlist2.data()
#ifdef STANDALONE_SOLVER
                                         , "intersectional analysis, %d in /-diagonal vs block %s",
                                         n, blocks.blocknames[static_cast<std::size_t>(b)].c_str()
#endif
                                         ) ||
                        solver_intersect(usage, scratch.indexlist2.data(), scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                                         , "intersectional analysis, %d in block %s vs /-diagonal",
                                         n, blocks.blocknames[static_cast<std::size_t>(b)].c_str()
#endif
                                         )) {
                        diff = std::max(diff, static_cast<int>(DIFF_INTERSECT));
                        restarted = true;
                        break;
                    }
                }
            }
            if (restarted) continue;
        }

        if (dlev.maxdiff <= DIFF_INTERSECT) break;

        // Blockwise set elimination
        for (int b = 0; b < cr; ++b) {
            const int *bptr = blocks.block(b);
            for (int i = 0; i < cr; ++i)
                for (int n = 1; n <= cr; ++n)
                    scratch.indexlist[static_cast<std::size_t>(i * cr + n - 1)] = usage.cubepos2(bptr[i], n);
            int ret = solver_set(usage, scratch, scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                                 , "set elimination, block %s",
                                 blocks.blocknames[static_cast<std::size_t>(b)].c_str()
#endif
                                 );
            if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
            if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_SET)); restarted = true; break; }
        }
        if (restarted) continue;
        if (impossible) break;

        // Row-wise set elimination
        for (int y = 0; y < cr; ++y) {
            for (int x = 0; x < cr; ++x)
                for (int n = 1; n <= cr; ++n)
                    scratch.indexlist[static_cast<std::size_t>(x * cr + n - 1)] = usage.cubepos(x, y, n);
            int ret = solver_set(usage, scratch, scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                                 , "set elimination, row %d", 1 + y
#endif
                                 );
            if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
            if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_SET)); restarted = true; break; }
        }
        if (restarted) continue;
        if (impossible) break;

        // Column-wise set elimination
        for (int x = 0; x < cr; ++x) {
            for (int y = 0; y < cr; ++y)
                for (int n = 1; n <= cr; ++n)
                    scratch.indexlist[static_cast<std::size_t>(y * cr + n - 1)] = usage.cubepos(x, y, n);
            int ret = solver_set(usage, scratch, scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                                 , "set elimination, column %d", 1 + x
#endif
                                 );
            if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
            if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_SET)); restarted = true; break; }
        }
        if (restarted) continue;
        if (impossible) break;

        if (!usage.diag.empty()) {
            for (int i = 0; i < cr; ++i)
                for (int n = 1; n <= cr; ++n)
                    scratch.indexlist[static_cast<std::size_t>(i * cr + n - 1)] = usage.cubepos2(diag0(cr, i), n);
            int ret = solver_set(usage, scratch, scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                                 , "set elimination, \\-diagonal"
#endif
                                 );
            if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
            if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_SET)); continue; }

            for (int i = 0; i < cr; ++i)
                for (int n = 1; n <= cr; ++n)
                    scratch.indexlist[static_cast<std::size_t>(i * cr + n - 1)] = usage.cubepos2(diag1(cr, i), n);
            ret = solver_set(usage, scratch, scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                             , "set elimination, /-diagonal"
#endif
                             );
            if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
            if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_SET)); continue; }
        }

        if (dlev.maxdiff <= DIFF_SET) break;

        // Row-vs-column set elimination on a single number
        for (int n = 1; n <= cr; ++n) {
            for (int y = 0; y < cr; ++y)
                for (int x = 0; x < cr; ++x)
                    scratch.indexlist[static_cast<std::size_t>(y * cr + x)] = usage.cubepos(x, y, n);
            int ret = solver_set(usage, scratch, scratch.indexlist.data()
#ifdef STANDALONE_SOLVER
                                 , "positional set elimination, number %d", n
#endif
                                 );
            if (ret < 0) { diff = DIFF_IMPOSSIBLE; impossible = true; break; }
            if (ret > 0) { diff = std::max(diff, static_cast<int>(DIFF_EXTREME)); restarted = true; break; }
        }
        if (restarted) continue;
        if (impossible) break;

        // Forcing chains
        if (solver_forcing(usage, scratch)) {
            diff = std::max(diff, static_cast<int>(DIFF_EXTREME));
            continue;
        }

        break;
    }

    if (!impossible) {
        if (dlev.maxdiff >= DIFF_RECURSIVE) {
            int best = -1, bestcount = cr + 1;
            for (int y = 0; y < cr; ++y) {
                for (int x = 0; x < cr; ++x) {
                    if (!grid[y * cr + x]) {
                        int count = 0;
                        for (int n = 1; n <= cr; ++n)
                            if (usage.cube_at(x, y, n)) ++count;
                        assert(count > 1);
                        if (count < bestcount) {
                            bestcount = count;
                            best = y * cr + x;
                        }
                    }
                }
            }

            if (best != -1) {
                diff = DIFF_IMPOSSIBLE;
                int y = best / cr, x = best % cr;

                std::vector<digit> list;
                list.reserve(static_cast<std::size_t>(cr));
                for (int n = 1; n <= cr; ++n)
                    if (usage.cube_at(x, y, n))
                        list.push_back(static_cast<digit>(n));

                std::vector<digit> ingrid(grid, grid + cr * cr);
                std::vector<digit> outgrid(static_cast<std::size_t>(cr * cr));

#ifdef STANDALONE_SOLVER
                if (solver_show_working) {
                    const char *sep = "";
                    std::printf("%*srecursing on (%d,%d) [",
                                solver_recurse_depth * 4, "", x + 1, y + 1);
                    for (digit d : list) {
                        std::printf("%s%d", sep, d);
                        sep = " or ";
                    }
                    std::printf("]\n");
                }
#endif

                for (digit guess : list) {
                    outgrid = ingrid;
                    outgrid[static_cast<std::size_t>(y * cr + x)] = guess;

#ifdef STANDALONE_SOLVER
                    if (solver_show_working)
                        std::printf("%*sguessing %d at (%d,%d)\n",
                                    solver_recurse_depth * 4, "", guess, x + 1, y + 1);
                    ++solver_recurse_depth;
#endif
                    solver(cr, blocks, kblocks, xtype, outgrid.data(), kgrid, dlev);

#ifdef STANDALONE_SOLVER
                    --solver_recurse_depth;
                    if (solver_show_working)
                        std::printf("%*sretracting %d at (%d,%d)\n",
                                    solver_recurse_depth * 4, "", guess, x + 1, y + 1);
#endif

                    if (diff == DIFF_IMPOSSIBLE && dlev.diff != DIFF_IMPOSSIBLE)
                        std::memcpy(grid, outgrid.data(), static_cast<std::size_t>(cr * cr));

                    if (dlev.diff == DIFF_AMBIGUOUS)
                        diff = DIFF_AMBIGUOUS;
                    else if (dlev.diff != DIFF_IMPOSSIBLE)
                        diff = (diff == DIFF_IMPOSSIBLE) ? DIFF_RECURSIVE : DIFF_AMBIGUOUS;

                    if (diff == DIFF_AMBIGUOUS)
                        break;
                }
            }
        } else {
            for (int y = 0; y < cr; ++y)
                for (int x = 0; x < cr; ++x)
                    if (!grid[y * cr + x])
                        diff = DIFF_IMPOSSIBLE;
        }
    }

    dlev.diff = diff;
    dlev.kdiff = kdiff;

#ifdef STANDALONE_SOLVER
    if (solver_show_working) {
        std::printf("%*s%s found\n",
                    solver_recurse_depth * 4, "",
                    diff == DIFF_IMPOSSIBLE ? "no solution" :
                    diff == DIFF_AMBIGUOUS ? "multiple solutions" :
                    "one solution");
    }
#endif
}

/* ----------------------------------------------------------------------
 * Solo filled-grid generator.
 */

struct GridgenCoord { int x, y, r; };

struct GridgenUsage {
    int cr = 0;
    const BlockStructure *blocks = nullptr;
    const BlockStructure *kblocks = nullptr;
    digit *grid = nullptr;
    std::vector<unsigned int> row, col, blk, cge, diag;
    std::vector<GridgenCoord> spaces;
    int nspaces = 0;
    Random rs;

    GridgenUsage(int cr_, const BlockStructure &blocks_, const BlockStructure *kblocks_,
                 bool xtype, digit *grid_, Random rs_)
        : cr(cr_), blocks(&blocks_), kblocks(kblocks_), grid(grid_),
          row(static_cast<std::size_t>(cr_), 0),
          col(static_cast<std::size_t>(cr_), 0),
          blk(static_cast<std::size_t>(cr_), 0),
          cge(kblocks_ ? static_cast<std::size_t>(kblocks_->nr_blocks) : 0, 0),
          diag(xtype ? 2 : 0, 0),
          spaces(static_cast<std::size_t>(cr_ * cr_)),
          rs(rs_) {}
};

void gridgen_place(GridgenUsage &usage, int x, int y, digit n) {
    unsigned int bit = 1U << n;
    int cr = usage.cr;
    usage.row[static_cast<std::size_t>(y)] |= bit;
    usage.col[static_cast<std::size_t>(x)] |= bit;
    usage.blk[static_cast<std::size_t>(usage.blocks->whichblock[static_cast<std::size_t>(y * cr + x)])] |= bit;
    if (!usage.cge.empty())
        usage.cge[static_cast<std::size_t>(usage.kblocks->whichblock[static_cast<std::size_t>(y * cr + x)])] |= bit;
    if (!usage.diag.empty()) {
        if (ondiag0(cr, y * cr + x)) usage.diag[0] |= bit;
        if (ondiag1(cr, y * cr + x)) usage.diag[1] |= bit;
    }
    usage.grid[y * cr + x] = n;
}

void gridgen_remove(GridgenUsage &usage, int x, int y, digit n) {
    unsigned int mask = ~(1U << n);
    int cr = usage.cr;
    usage.row[static_cast<std::size_t>(y)] &= mask;
    usage.col[static_cast<std::size_t>(x)] &= mask;
    usage.blk[static_cast<std::size_t>(usage.blocks->whichblock[static_cast<std::size_t>(y * cr + x)])] &= mask;
    if (!usage.cge.empty())
        usage.cge[static_cast<std::size_t>(usage.kblocks->whichblock[static_cast<std::size_t>(y * cr + x)])] &= mask;
    if (!usage.diag.empty()) {
        if (ondiag0(cr, y * cr + x)) usage.diag[0] &= mask;
        if (ondiag1(cr, y * cr + x)) usage.diag[1] &= mask;
    }
    usage.grid[y * cr + x] = 0;
}

bool gridgen_real(GridgenUsage &usage, digit *grid, int &steps) {
    int cr = usage.cr;
    if (usage.nspaces == 0) return true;
    if (steps <= 0) return false;
    --steps;

    int bestm = cr + 1, bestr = 0;
    unsigned int used = ~0U;
    int best_i = -1, sx = -1, sy = -1;

    for (int j = 0; j < usage.nspaces; ++j) {
        int x = usage.spaces[static_cast<std::size_t>(j)].x;
        int y = usage.spaces[static_cast<std::size_t>(j)].y;
        int bi = usage.blocks->whichblock[static_cast<std::size_t>(y * cr + x)];
        unsigned int used_xy = usage.row[static_cast<std::size_t>(y)] |
                               usage.col[static_cast<std::size_t>(x)] |
                               usage.blk[static_cast<std::size_t>(bi)];
        if (!usage.cge.empty())
            used_xy |= usage.cge[static_cast<std::size_t>(usage.kblocks->whichblock[static_cast<std::size_t>(y * cr + x)])];
        if (!usage.diag.empty()) {
            if (ondiag0(cr, y * cr + x)) used_xy |= usage.diag[0];
            if (ondiag1(cr, y * cr + x)) used_xy |= usage.diag[1];
        }

        int m = 0;
        for (int n = 1; n <= cr; ++n)
            if ((used_xy & (1U << n)) == 0) ++m;

        if (m < bestm || (m == bestm && usage.spaces[static_cast<std::size_t>(j)].r < bestr)) {
            bestm = m;
            bestr = usage.spaces[static_cast<std::size_t>(j)].r;
            sx = x;
            sy = y;
            best_i = j;
            used = used_xy;
        }
    }

    if (best_i != usage.nspaces - 1)
        std::swap(usage.spaces[static_cast<std::size_t>(usage.nspaces - 1)],
                  usage.spaces[static_cast<std::size_t>(best_i)]);

    std::vector<int> digits;
    digits.reserve(static_cast<std::size_t>(bestm));
    for (int n = 1; n <= cr; ++n)
        if ((used & (1U << n)) == 0) digits.push_back(n);

    if (usage.rs.raw())
        usage.rs.shuffle(std::span<int>(digits));

    bool ret = false;
    for (int n : digits) {
        gridgen_place(usage, sx, sy, static_cast<digit>(n));
        usage.nspaces--;
        if (gridgen_real(usage, grid, steps)) {
            ret = true;
            break;
        }
        gridgen_remove(usage, sx, sy, static_cast<digit>(n));
        usage.nspaces++;
    }
    return ret;
}

bool gridgen(int cr, const BlockStructure &blocks, const BlockStructure *kblocks,
             bool xtype, digit *grid, Random rs, int maxsteps) {
    std::memset(grid, 0, static_cast<std::size_t>(cr * cr));
    GridgenUsage usage(cr, blocks, kblocks, xtype, grid, rs);

    for (int x = 0; x < cr; ++x)
        grid[x] = static_cast<digit>(x + 1);
    rs.shuffle(std::span<digit>(grid, static_cast<std::size_t>(cr)));
    for (int x = 0; x < cr; ++x)
        gridgen_place(usage, x, 0, grid[x]);

    usage.nspaces = 0;
    for (int y = 1; y < cr; ++y) {
        for (int x = 0; x < cr; ++x) {
            usage.spaces[static_cast<std::size_t>(usage.nspaces++)] = {
                x, y, static_cast<int>(rs.bits(31))
            };
        }
    }

    return gridgen_real(usage, grid, maxsteps);
}

int check_killer_cage_sum(const BlockStructure &kblocks, const digit *kgrid,
                          const digit *grid, int blk) {
    int n_squares = kblocks.nr_squares[static_cast<std::size_t>(blk)];
    const int *bptr = kblocks.block(blk);
    int sum = 0, clue = 0;

    for (int i = 0; i < n_squares; ++i) {
        int xy = bptr[i];
        if (grid[xy] == 0) return -1;
        sum += grid[xy];
        if (kgrid[xy]) {
            assert(clue == 0);
            clue = kgrid[xy];
        }
    }
    assert(clue != 0);
    return sum == clue ? 1 : 0;
}

bool check_valid(int cr, const BlockStructure &blocks, const BlockStructure *kblocks,
                 const digit *kgrid, bool xtype, const digit *grid) {
    std::vector<unsigned char> used(static_cast<std::size_t>(cr));

    for (int y = 0; y < cr; ++y) {
        std::fill(used.begin(), used.end(), 0);
        for (int x = 0; x < cr; ++x)
            if (grid[y * cr + x] > 0 && grid[y * cr + x] <= cr)
                used[static_cast<std::size_t>(grid[y * cr + x] - 1)] = 1;
        for (int n = 0; n < cr; ++n)
            if (!used[static_cast<std::size_t>(n)]) return false;
    }

    for (int x = 0; x < cr; ++x) {
        std::fill(used.begin(), used.end(), 0);
        for (int y = 0; y < cr; ++y)
            if (grid[y * cr + x] > 0 && grid[y * cr + x] <= cr)
                used[static_cast<std::size_t>(grid[y * cr + x] - 1)] = 1;
        for (int n = 0; n < cr; ++n)
            if (!used[static_cast<std::size_t>(n)]) return false;
    }

    for (int i = 0; i < cr; ++i) {
        std::fill(used.begin(), used.end(), 0);
        const int *bptr = blocks.block(i);
        for (int j = 0; j < cr; ++j)
            if (grid[bptr[j]] > 0 && grid[bptr[j]] <= cr)
                used[static_cast<std::size_t>(grid[bptr[j]] - 1)] = 1;
        for (int n = 0; n < cr; ++n)
            if (!used[static_cast<std::size_t>(n)]) return false;
    }

    if (kblocks) {
        for (int i = 0; i < kblocks->nr_blocks; ++i) {
            std::fill(used.begin(), used.end(), 0);
            const int *bptr = kblocks->block(i);
            for (int j = 0; j < kblocks->nr_squares[static_cast<std::size_t>(i)]; ++j) {
                digit d = grid[bptr[j]];
                if (d > 0 && d <= cr) {
                    if (used[static_cast<std::size_t>(d - 1)]) return false;
                    used[static_cast<std::size_t>(d - 1)] = 1;
                }
            }
            if (kgrid && check_killer_cage_sum(*kblocks, kgrid, grid, i) != 1)
                return false;
        }
    }

    if (xtype) {
        std::fill(used.begin(), used.end(), 0);
        for (int i = 0; i < cr; ++i)
            if (grid[diag0(cr, i)] > 0 && grid[diag0(cr, i)] <= cr)
                used[static_cast<std::size_t>(grid[diag0(cr, i)] - 1)] = 1;
        for (int n = 0; n < cr; ++n)
            if (!used[static_cast<std::size_t>(n)]) return false;

        std::fill(used.begin(), used.end(), 0);
        for (int i = 0; i < cr; ++i)
            if (grid[diag1(cr, i)] > 0 && grid[diag1(cr, i)] <= cr)
                used[static_cast<std::size_t>(grid[diag1(cr, i)] - 1)] = 1;
        for (int n = 0; n < cr; ++n)
            if (!used[static_cast<std::size_t>(n)]) return false;
    }
    return true;
}

int symmetries(const Params &params, int x, int y, int *output, int s) {
    int cr = params.c * params.r;
    int i = 0;
    auto add = [&](int ax, int ay) {
        *output++ = ax;
        *output++ = ay;
        ++i;
    };

    add(x, y);
    switch (s) {
        case SYMM_NONE: break;
        case SYMM_ROT2:
            add(cr - 1 - x, cr - 1 - y);
            break;
        case SYMM_ROT4:
            add(cr - 1 - y, x);
            add(y, cr - 1 - x);
            add(cr - 1 - x, cr - 1 - y);
            break;
        case SYMM_REF2:
            add(cr - 1 - x, y);
            break;
        case SYMM_REF2D:
            add(y, x);
            break;
        case SYMM_REF4:
            add(cr - 1 - x, y);
            add(x, cr - 1 - y);
            add(cr - 1 - x, cr - 1 - y);
            break;
        case SYMM_REF4D:
            add(y, x);
            add(cr - 1 - x, cr - 1 - y);
            add(cr - 1 - y, cr - 1 - x);
            break;
        case SYMM_REF8:
            add(cr - 1 - x, y);
            add(x, cr - 1 - y);
            add(cr - 1 - x, cr - 1 - y);
            add(y, x);
            add(y, cr - 1 - x);
            add(cr - 1 - y, x);
            add(cr - 1 - y, cr - 1 - x);
            break;
    }
    return i;
}

std::string encode_solve_move(int cr, const digit *grid) {
    std::string ret;
    ret.push_back('S');
    for (int i = 0; i < cr * cr; ++i) {
        if (i > 0) ret.push_back(',');
        ret += std::to_string(grid[i]);
    }
    return ret;
}

void dsf_to_blocks(DisjointSet &dsf, BlockStructure &blocks, int min_expected, int max_expected) {
    int cr = blocks.c * blocks.r, area = cr * cr;
    int nb = 0;
    std::fill(blocks.whichblock.begin(), blocks.whichblock.end(), -1);
    for (int i = 0; i < area; ++i) {
        int j = dsf.canonify(i);
        if (blocks.whichblock[static_cast<std::size_t>(j)] < 0)
            blocks.whichblock[static_cast<std::size_t>(j)] = nb++;
        blocks.whichblock[static_cast<std::size_t>(i)] = blocks.whichblock[static_cast<std::size_t>(j)];
    }
    assert(nb >= min_expected && nb <= max_expected);
    (void)min_expected;
    (void)max_expected;
    blocks.nr_blocks = nb;
}

void c_dsf_to_blocks(DSF *dsf, BlockStructure &blocks, int min_expected, int max_expected) {
    int cr = blocks.c * blocks.r, area = cr * cr;
    int nb = 0;
    std::fill(blocks.whichblock.begin(), blocks.whichblock.end(), -1);
    for (int i = 0; i < area; ++i) {
        int j = dsf_canonify(dsf, i);
        if (blocks.whichblock[static_cast<std::size_t>(j)] < 0)
            blocks.whichblock[static_cast<std::size_t>(j)] = nb++;
        blocks.whichblock[static_cast<std::size_t>(i)] = blocks.whichblock[static_cast<std::size_t>(j)];
    }
    assert(nb >= min_expected && nb <= max_expected);
    (void)min_expected;
    (void)max_expected;
    blocks.nr_blocks = nb;
}

void make_blocks_from_whichblock(BlockStructure &blocks) {
    for (int i = 0; i < blocks.nr_blocks; ++i) {
        blocks.block(i)[blocks.max_nr_squares - 1] = 0;
        blocks.nr_squares[static_cast<std::size_t>(i)] = 0;
    }
    for (int i = 0; i < blocks.area; ++i) {
        int b = blocks.whichblock[static_cast<std::size_t>(i)];
        int j = blocks.block(b)[blocks.max_nr_squares - 1]++;
        assert(j < blocks.max_nr_squares);
        blocks.block(b)[j] = i;
        blocks.nr_squares[static_cast<std::size_t>(b)]++;
    }
}

void encode_block_structure_desc(std::string &out, const BlockStructure &blocks) {
    int cr = blocks.c * blocks.r;
    int currrun = 0;

    for (int i = 0; i <= 2 * cr * (cr - 1); ++i) {
        bool edge = false;
        if (i == 2 * cr * (cr - 1)) {
            edge = true;
        } else {
            int p0, p1;
            if (i < cr * (cr - 1)) {
                int y = i / (cr - 1);
                int x = i % (cr - 1);
                p0 = y * cr + x;
                p1 = y * cr + x + 1;
            } else {
                int x = i / (cr - 1) - cr;
                int y = i % (cr - 1);
                p0 = y * cr + x;
                p1 = (y + 1) * cr + x;
            }
            edge = (blocks.whichblock[static_cast<std::size_t>(p0)] !=
                    blocks.whichblock[static_cast<std::size_t>(p1)]);
        }

        if (edge) {
            while (currrun > 25) {
                out.push_back('z');
                currrun -= 25;
            }
            if (currrun)
                out.push_back(static_cast<char>('a' - 1 + currrun));
            else
                out.push_back('_');
            currrun = 0;
        } else {
            ++currrun;
        }
    }
}

void encode_grid(std::string &out, const digit *grid, int area) {
    std::size_t start_len = out.size();
    int run = 0;
    for (int i = 0; i <= area; ++i) {
        int n = (i < area ? grid[i] : -1);
        if (!n) {
            ++run;
        } else {
            if (run) {
                while (run > 0) {
                    int c = 'a' - 1 + run;
                    if (run > 26) c = 'z';
                    out.push_back(static_cast<char>(c));
                    run -= c - ('a' - 1);
                }
            } else {
                if (out.size() > start_len && n > 0)
                    out.push_back('_');
            }
            if (n > 0)
                out += std::to_string(n);
            run = 0;
        }
    }
}

std::string encode_puzzle_desc(const Params &params, const digit *grid,
                               const BlockStructure &blocks, const digit *kgrid,
                               const BlockStructure *kblocks) {
    int cr = params.c * params.r;
    int area = cr * cr;
    std::string desc;
    encode_grid(desc, grid, area);

    if (params.r == 1) {
        desc.push_back(',');
        encode_block_structure_desc(desc, blocks);
    }
    if (params.killer) {
        desc.push_back(',');
        encode_block_structure_desc(desc, *kblocks);
        desc.push_back(',');
        encode_grid(desc, kgrid, area);
    }
    return desc;
}

void merge_blocks(BlockStructure &b, int n1, int n2) {
    if (n2 < n1) std::swap(n1, n2);

    int n1_cnt = b.nr_squares[static_cast<std::size_t>(n1)];
    int n2_cnt = b.nr_squares[static_cast<std::size_t>(n2)];
    for (int i = 0; i < n2_cnt; ++i)
        b.whichblock[static_cast<std::size_t>(b.block(n2)[i])] = n1;
    std::memcpy(b.block(n1) + n1_cnt, b.block(n2), static_cast<std::size_t>(n2_cnt) * sizeof(int));
    b.nr_squares[static_cast<std::size_t>(n1)] += n2_cnt;

    int last = b.nr_blocks - 1;
    if (n2 != last) {
        int last_cnt = b.nr_squares[static_cast<std::size_t>(last)];
        std::memcpy(b.block(n2), b.block(last), static_cast<std::size_t>(last_cnt) * sizeof(int));
        for (int i = 0; i < last_cnt; ++i)
            b.whichblock[static_cast<std::size_t>(b.block(last)[i])] = n2;
        b.nr_squares[static_cast<std::size_t>(n2)] = last_cnt;
    }
    b.nr_blocks = last;
}

bool merge_some_cages(BlockStructure &b, int cr, const digit *grid, Random rs) {
    struct Pair { int b1, b2; };
    std::vector<Pair> pairs;

    for (int i = 0; i < b.nr_blocks; ++i) {
        for (int j = i + 1; j < b.nr_blocks; ++j) {
            if (b.nr_squares[static_cast<std::size_t>(i)] +
                b.nr_squares[static_cast<std::size_t>(j)] > b.max_nr_squares)
                continue;
            const int *bptr = b.block(i);
            for (int k = 0; k < b.nr_squares[static_cast<std::size_t>(i)]; ++k) {
                int xy = bptr[k];
                int y = xy / cr, x = xy % cr;
                if ((y > 0 && b.whichblock[static_cast<std::size_t>(xy - cr)] == j) ||
                    (y + 1 < cr && b.whichblock[static_cast<std::size_t>(xy + cr)] == j) ||
                    (x > 0 && b.whichblock[static_cast<std::size_t>(xy - 1)] == j) ||
                    (x + 1 < cr && b.whichblock[static_cast<std::size_t>(xy + 1)] == j)) {
                    pairs.push_back({i, j});
                    break;
                }
            }
        }
    }

    while (!pairs.empty()) {
        int idx = static_cast<int>(rs.upto(static_cast<unsigned long>(pairs.size())));
        int n1 = pairs[static_cast<std::size_t>(idx)].b1;
        int n2 = pairs[static_cast<std::size_t>(idx)].b2;
        pairs[static_cast<std::size_t>(idx)] = pairs.back();
        pairs.pop_back();

        unsigned int digits_found = 0;
        const int *p1 = b.block(n1);
        for (int i = 0; i < b.nr_squares[static_cast<std::size_t>(n1)]; ++i)
            digits_found |= 1U << grid[p1[i]];
        const int *p2 = b.block(n2);
        int i = 0;
        for (; i < b.nr_squares[static_cast<std::size_t>(n2)]; ++i)
            if (digits_found & (1U << grid[p2[i]])) break;
        if (i != b.nr_squares[static_cast<std::size_t>(n2)]) continue;

        merge_blocks(b, n1, n2);
        return true;
    }
    return false;
}

void compute_kclues(const BlockStructure &cages, digit *kclues, const digit *grid, int area) {
    std::memset(kclues, 0, static_cast<std::size_t>(area) * sizeof(*kclues));
    for (int i = 0; i < cages.nr_blocks; ++i) {
        int sum = 0;
        for (int j = 0; j < area; ++j)
            if (cages.whichblock[static_cast<std::size_t>(j)] == i) sum += grid[j];
        int j = 0;
        for (; j < area; ++j)
            if (cages.whichblock[static_cast<std::size_t>(j)] == i) break;
        assert(j != area);
        kclues[j] = static_cast<digit>(sum);
    }
}

BlockStructure gen_killer_cages(int cr, Random rs, bool remove_singletons) {
    int area = cr * cr;
    int n_singletons = 0;
    BlockStructure b(1, cr, area, cr, area);

    std::fill(b.whichblock.begin(), b.whichblock.end(), -1);
    int nr = 0;
    for (int y = 0; y < cr; ++y) {
        for (int x = 0; x < cr; ++x) {
            int xy = y * cr + x;
            if (b.whichblock[static_cast<std::size_t>(xy)] != -1) continue;
            b.whichblock[static_cast<std::size_t>(xy)] = nr;

            int rnd = static_cast<int>(rs.bits(4));
            if (xy + 1 < area && (rnd >= 4 || (!remove_singletons && rnd >= 1))) {
                int xy2 = xy + 1;
                if (x + 1 == cr || b.whichblock[static_cast<std::size_t>(xy2)] != -1 ||
                    (xy + cr < area && rs.bits(1) == 0))
                    xy2 = xy + cr;
                if (xy2 >= area)
                    ++n_singletons;
                else
                    b.whichblock[static_cast<std::size_t>(xy2)] = nr;
            } else {
                ++n_singletons;
            }
            ++nr;
        }
    }

    b.nr_blocks = nr;
    make_blocks_from_whichblock(b);

    int check_s = 0;
    for (int x = 0; x < b.nr_blocks; ++x)
        if (b.nr_squares[static_cast<std::size_t>(x)] == 1) ++check_s;
    assert(check_s == n_singletons);

    if (n_singletons > 0 && remove_singletons) {
        for (int n = 0; n < b.nr_blocks;) {
            if (b.nr_squares[static_cast<std::size_t>(n)] > 1) {
                ++n;
                continue;
            }
            int xy = b.block(n)[0];
            int x = xy % cr, y = xy / cr;
            int xy2 = 0;
            if (xy + 1 == area)
                xy2 = xy - 1;
            else if (x + 1 < cr && (y + 1 == cr || rs.bits(1) == 0))
                xy2 = xy + 1;
            else
                xy2 = xy + cr;
            int other = b.whichblock[static_cast<std::size_t>(xy2)];

            if (b.nr_squares[static_cast<std::size_t>(other)] == 1) --n_singletons;
            --n_singletons;
            merge_blocks(b, n, other);
            if (n < other) ++n;
        }
        assert(n_singletons == 0);
    }
    return b;
}

const char *spec_to_grid(const char *desc, digit *grid, int area) {
    int i = 0;
    while (*desc && *desc != ',') {
        int n = *desc++;
        if (n >= 'a' && n <= 'z') {
            int run = n - 'a' + 1;
            assert(i + run <= area);
            while (run-- > 0) grid[i++] = 0;
        } else if (n == '_') {
            // do nothing
        } else if (n > '0' && n <= '9') {
            assert(i < area);
            grid[i++] = static_cast<digit>(std::atoi(desc - 1));
            while (*desc >= '0' && *desc <= '9') ++desc;
        } else {
            assert(!"We can't get here");
        }
    }
    assert(i == area);
    return desc;
}

const char *spec_to_dsf(const char *&desc, DisjointSet &dsf, int cr, int area) {
    (void)area;
    int pos = 0;
    while (*desc && *desc != ',') {
        int c = 0;
        if (*desc == '_')
            c = 0;
        else if (*desc >= 'a' && *desc <= 'z')
            c = *desc - 'a' + 1;
        else
            return "Invalid character in game description";
        ++desc;

        bool adv = (c != 26);
        while (c-- > 0) {
            if (pos >= 2 * cr * (cr - 1))
                return "Too much data in block structure specification";

            int p0, p1;
            if (pos < cr * (cr - 1)) {
                int y = pos / (cr - 1);
                int x = pos % (cr - 1);
                p0 = y * cr + x;
                p1 = y * cr + x + 1;
            } else {
                int x = pos / (cr - 1) - cr;
                int y = pos % (cr - 1);
                p0 = y * cr + x;
                p1 = (y + 1) * cr + x;
            }
            dsf.merge(p0, p1);
            ++pos;
        }
        if (adv) ++pos;
    }

    if (pos != 2 * cr * (cr - 1) + 1)
        return "Not enough data in block structure specification";

    return nullptr;
}

const char *validate_grid_desc(const char *&desc, int range, int area) {
    int squares = 0;
    while (*desc && *desc != ',') {
        int n = *desc++;
        if (n >= 'a' && n <= 'z') {
            squares += n - 'a' + 1;
        } else if (n == '_') {
            // do nothing
        } else if (n > '0' && n <= '9') {
            int val = std::atoi(desc - 1);
            if (val < 1 || val > range)
                return "Out-of-range number in game description";
            ++squares;
            while (*desc >= '0' && *desc <= '9') ++desc;
        } else {
            return "Invalid character in game description";
        }
    }

    if (squares < area) return "Not enough data to fill grid";
    if (squares > area) return "Too much data to fit in grid";
    return nullptr;
}

const char *validate_block_desc(const char *&desc, int cr, int area,
                                int min_nr_blocks, int max_nr_blocks,
                                int min_nr_squares, int max_nr_squares) {
    DisjointSet dsf(area);
    if (const char *err = spec_to_dsf(desc, dsf, cr, area))
        return err;

    if (min_nr_squares == max_nr_squares) {
        assert(min_nr_blocks == max_nr_blocks);
        assert(min_nr_blocks * min_nr_squares == area);
    }

    std::vector<int> canons;
    std::vector<int> counts;
    canons.reserve(static_cast<std::size_t>(max_nr_blocks));
    counts.reserve(static_cast<std::size_t>(max_nr_blocks));

    for (int i = 0; i < area; ++i) {
        int j = dsf.canonify(i);
        std::size_t c = 0;
        for (; c < canons.size(); ++c) {
            if (canons[c] == j) {
                counts[c]++;
                if (counts[c] > max_nr_squares)
                    return "A jigsaw block is too big";
                break;
            }
        }
        if (c == canons.size()) {
            if (static_cast<int>(canons.size()) >= max_nr_blocks)
                return "Too many distinct jigsaw blocks";
            canons.push_back(j);
            counts.push_back(1);
        }
    }

    if (static_cast<int>(canons.size()) < min_nr_blocks)
        return "Not enough distinct jigsaw blocks";
    for (int cnt : counts) {
        if (cnt < min_nr_squares)
            return "A jigsaw block is too small";
    }
    return nullptr;
}

std::string grid_text_format(int cr, const BlockStructure &blocks, bool xtype, const digit *grid) {
    int vmod = (blocks.r != 1) ? blocks.r : 1;
    int hmod = (blocks.r != 1) ? blocks.c : 1;
    int linelen = 2 * (cr + (cr - 1) / vmod);
    int nlines = cr + (cr - 1) / hmod;

    std::string ret;
    ret.reserve(static_cast<std::size_t>(linelen * nlines));

    for (int y = 0; y < cr; ++y) {
        for (int x = 0; x < cr; ++x) {
            digit d = grid[y * cr + x];
            char ch = '.';
            if (d == 0) {
                ch = (xtype && (ondiag0(cr, y * cr + x) || ondiag1(cr, y * cr + x))) ? '_' : '.';
            } else if (d <= 9) {
                ch = static_cast<char>('0' + d);
            } else {
                ch = static_cast<char>('a' + d - 10);
            }

            ret.push_back(ch);
            if (x == cr - 1) {
                ret.push_back('\n');
                continue;
            }
            ret.push_back(' ');

            if ((x + 1) % vmod) continue;

            ret.push_back(blocks.whichblock[static_cast<std::size_t>(y * cr + x)] !=
                          blocks.whichblock[static_cast<std::size_t>(y * cr + x + 1)] ? '|' : ' ');
            ret.push_back(' ');
        }
        if (y == cr - 1 || (y + 1) % hmod) continue;

        for (int x = 0; x < cr; ++x) {
            int dwid = 2;
            if (x == cr - 1) --dwid;
            if (x > 0 && x % vmod == 0) ++dwid;

            char ch = (blocks.whichblock[static_cast<std::size_t>(y * cr + x)] !=
                       blocks.whichblock[static_cast<std::size_t>((y + 1) * cr + x)]) ? '-' : ' ';
            ret.append(static_cast<std::size_t>(dwid), ch);

            if (x == cr - 1) {
                ret.push_back('\n');
                break;
            }
            if ((x + 1) % vmod) continue;

            int tl = blocks.whichblock[static_cast<std::size_t>(y * cr + x)];
            int tr = blocks.whichblock[static_cast<std::size_t>(y * cr + x + 1)];
            int bl = blocks.whichblock[static_cast<std::size_t>((y + 1) * cr + x)];
            int br = blocks.whichblock[static_cast<std::size_t>((y + 1) * cr + x + 1)];

            if (tl == tr && tr == bl && bl == br) ch = ' ';
            else if (tl == bl && tr == br) ch = '|';
            else if (tl == tr && bl == br) ch = '-';
            else ch = '+';
            ret.push_back(ch);
        }
    }

    assert(static_cast<int>(ret.size()) == linelen * nlines);
    return ret;
}

void draw_number(Drawing dr, DrawState &ds, const State &state, int x, int y, int hl) {
    int cr = state.cr;
    int ts = ds.tilesize;
    int ge = ds.gridextra();
    int bd = ds.border();
    int col_killer = (hl & 32) ? COL_ERROR : COL_KILLER;
    std::size_t idx = static_cast<std::size_t>(y * cr + x);

    if (ds.grid[idx] == state.grid[idx] &&
        ds.hl[idx] == static_cast<unsigned char>(hl) &&
        std::memcmp(ds.pencil.data() + idx * static_cast<std::size_t>(cr),
                    state.pencil.data() + idx * static_cast<std::size_t>(cr),
                    static_cast<std::size_t>(cr)) == 0)
        return;

    int tx = bd + x * ts + 1 + ge;
    int ty = bd + y * ts + 1 + ge;
    int cx = tx, cy = ty;
    int tw = ts - 1 - 2 * ge, th = ts - 1 - 2 * ge;
    int cw = tw, ch = th;

    const auto &wb = state.blocks->whichblock;
    if (x > 0 && wb[idx] == wb[static_cast<std::size_t>(y * cr + x - 1)]) { cx -= ge; cw += ge; }
    if (x + 1 < cr && wb[idx] == wb[static_cast<std::size_t>(y * cr + x + 1)]) { cw += ge; }
    if (y > 0 && wb[idx] == wb[static_cast<std::size_t>((y - 1) * cr + x)]) { cy -= ge; ch += ge; }
    if (y + 1 < cr && wb[idx] == wb[static_cast<std::size_t>((y + 1) * cr + x)]) { ch += ge; }

    {
        auto clip_guard = dr.scoped_clip(cx, cy, cw, ch);

        dr.rect(cx, cy, cw, ch,
                ((hl & 15) == 1 ? COL_HIGHLIGHT :
                 (ds.xtype && (ondiag0(cr, y * cr + x) || ondiag1(cr, y * cr + x))) ? COL_XDIAGONALS :
                 COL_BACKGROUND));

        if ((hl & 15) == 2) {
            std::array<int, 6> coords = {
                cx, cy,
                cx + cw / 2, cy,
                cx, cy + ch / 2
            };
            dr.polygon(coords, COL_HIGHLIGHT, COL_HIGHLIGHT);
        }

        if (x > 0 && y > 0 && wb[idx] != wb[static_cast<std::size_t>((y - 1) * cr + x - 1)])
            dr.rect(tx - ge, ty - ge, ge, ge, COL_GRID);
        if (x + 1 < cr && y > 0 && wb[idx] != wb[static_cast<std::size_t>((y - 1) * cr + x + 1)])
            dr.rect(tx + ts - 1 - 2 * ge, ty - ge, ge, ge, COL_GRID);
        if (x > 0 && y + 1 < cr && wb[idx] != wb[static_cast<std::size_t>((y + 1) * cr + x - 1)])
            dr.rect(tx - ge, ty + ts - 1 - 2 * ge, ge, ge, COL_GRID);
        if (x + 1 < cr && y + 1 < cr && wb[idx] != wb[static_cast<std::size_t>((y + 1) * cr + x + 1)])
            dr.rect(tx + ts - 1 - 2 * ge, ty + ts - 1 - 2 * ge, ge, ge, COL_GRID);

        if (state.kblocks) {
            int t = ge * 3;
            int kcx = (state.blocks->r == 1) ? tx : cx;
            int kcy = (state.blocks->r == 1) ? ty : cy;
            int kcw = (state.blocks->r == 1) ? tw : cw;
            int kch = (state.blocks->r == 1) ? th : ch;
            int kl = kcx - 1, kt = kcy - 1, kr = kcx + kcw, kb = kcy + kch;
            bool has_left = false, has_right = false, has_top = false, has_bottom = false;
            const auto &kwb = state.kblocks->whichblock;

            if (x == 0 || kwb[idx] != kwb[static_cast<std::size_t>(y * cr + x - 1)]) { has_left = true; kl += t; }
            if (x + 1 >= cr || kwb[idx] != kwb[static_cast<std::size_t>(y * cr + x + 1)]) { has_right = true; kr -= t; }
            if (y == 0 || kwb[idx] != kwb[static_cast<std::size_t>((y - 1) * cr + x)]) { has_top = true; kt += t; }
            if (y + 1 >= cr || kwb[idx] != kwb[static_cast<std::size_t>((y + 1) * cr + x)]) { has_bottom = true; kb -= t; }

            if (has_top) dr.line(kl, kt, kr, kt, col_killer);
            if (has_bottom) dr.line(kl, kb, kr, kb, col_killer);
            if (has_left) dr.line(kl, kt, kl, kb, col_killer);
            if (has_right) dr.line(kr, kt, kr, kb, col_killer);

            if (x > 0 && y > 0 && !has_left && !has_top &&
                kwb[idx] != kwb[static_cast<std::size_t>((y - 1) * cr + x - 1)]) {
                dr.line(kl, kt + t, kl + t, kt + t, col_killer);
                dr.line(kl + t, kt, kl + t, kt + t, col_killer);
            }
            if (x + 1 < cr && y > 0 && !has_right && !has_top &&
                kwb[idx] != kwb[static_cast<std::size_t>((y - 1) * cr + x + 1)]) {
                dr.line(kcx + kcw - t, kt + t, kcx + kcw, kt + t, col_killer);
                dr.line(kcx + kcw - t, kt, kcx + kcw - t, kt + t, col_killer);
            }
            if (x > 0 && y + 1 < cr && !has_left && !has_bottom &&
                kwb[idx] != kwb[static_cast<std::size_t>((y + 1) * cr + x - 1)]) {
                dr.line(kl, kcy + kch - t, kl + t, kcy + kch - t, col_killer);
                dr.line(kl + t, kcy + kch - t, kl + t, kcy + kch, col_killer);
            }
            if (x + 1 < cr && y + 1 < cr && !has_right && !has_bottom &&
                kwb[idx] != kwb[static_cast<std::size_t>((y + 1) * cr + x + 1)]) {
                dr.line(kcx + kcw - t, kcy + kch - t, kcx + kcw - t, kcy + kch, col_killer);
                dr.line(kcx + kcw - t, kcy + kch - t, kcx + kcw, kcy + kch - t, col_killer);
            }
        }

        if (state.killer && state.kgrid[idx]) {
            dr.text(tx + ge * 4, ty + ge * 4 + ts / 4,
                    FONT_VARIABLE, ts / 4, ALIGN_VNORMAL | ALIGN_HLEFT,
                    col_killer, std::to_string(state.kgrid[idx]));
        }

        if (state.grid[idx]) {
            char str[2] = { static_cast<char>(state.grid[idx] + '0'), '\0' };
            if (str[0] > '9') str[0] = static_cast<char>(str[0] + 'a' - ('9' + 1));
            dr.text(tx + ts / 2, ty + ts / 2, FONT_VARIABLE, ts / 2,
                    ALIGN_VCENTRE | ALIGN_HCENTRE,
                    state.immutable[idx] ? COL_CLUE : (hl & 16) ? COL_ERROR : COL_USER, str);
        } else {
            int npencil = 0;
            for (int i = 0; i < cr; ++i)
                if (state.pencil[idx * static_cast<std::size_t>(cr) + static_cast<std::size_t>(i)])
                    ++npencil;

            if (npencil) {
                int minph = 2;
                int pl = tx + ge;
                int pr = pl + ts - ge;
                int pt = ty + ge;
                int pb = pt + ts - ge;
                if (state.killer) {
                    pl += ge * 3;
                    pr -= ge * 3;
                    pt += ge * 3;
                    pb -= ge * 3;
                    if (state.kgrid[idx] != 0)
                        pt += ts / 4;
                }

                float bestsize = 0.0f;
                int pbest = 0;
                for (int pw = 3; pw < std::max(npencil, 4); ++pw) {
                    int ph = std::max((npencil + pw - 1) / pw, minph);
                    float fw = static_cast<float>(pr - pl) / static_cast<float>(pw);
                    float fh = static_cast<float>(pb - pt) / static_cast<float>(ph);
                    float fs = std::min(fw, fh);
                    if (fs >= bestsize) {
                        bestsize = fs;
                        pbest = pw;
                    }
                }
                assert(pbest > 0);
                int pw = pbest;
                int ph = std::max((npencil + pw - 1) / pw, minph);
                int fontsize = std::min((pr - pl) / pw, (pb - pt) / ph);

                pl = tx + (ts - fontsize * pw) / 2;
                pt = ty + (ts - fontsize * ph) / 2;
                if (state.killer && state.kgrid[idx] != 0)
                    pt = std::max(pt, ty + ge * 3 + ts / 4);

                for (int i = 0, j = 0; i < cr; ++i) {
                    if (state.pencil[idx * static_cast<std::size_t>(cr) + static_cast<std::size_t>(i)]) {
                        int dx = j % pw, dy = j / pw;
                        char str[2] = { static_cast<char>(i + '1'), '\0' };
                        if (str[0] > '9') str[0] = static_cast<char>(str[0] + 'a' - ('9' + 1));
                        dr.text(pl + fontsize * (2 * dx + 1) / 2,
                                pt + fontsize * (2 * dy + 1) / 2,
                                FONT_VARIABLE, fontsize,
                                ALIGN_VCENTRE | ALIGN_HCENTRE, COL_PENCIL, str);
                        ++j;
                    }
                }
            }
        }
    }

    dr.update(cx, cy, cw, ch);

    ds.grid[idx] = state.grid[idx];
    std::memcpy(ds.pencil.data() + idx * static_cast<std::size_t>(cr),
                state.pencil.data() + idx * static_cast<std::size_t>(cr),
                static_cast<std::size_t>(cr));
    ds.hl[idx] = static_cast<unsigned char>(hl);
}

void outline_block_structure(Drawing dr, const DrawState &ds, const State &state,
                             const BlockStructure &blocks, int ink, int inset) {
    int cr = state.cr;
    int ts = ds.tilesize;
    int bd = ds.border();
    std::vector<int> coords;
    coords.reserve(static_cast<std::size_t>(4 * cr + 4));

    for (int bi = 0; bi < blocks.nr_blocks; ++bi) {
        if (blocks.nr_squares[static_cast<std::size_t>(bi)] == 0) continue;

        const int *bptr = blocks.block(bi);
        int i = 0;
        for (; i < cr; ++i) {
            int j = bptr[i];
            if (j % cr == 0 || blocks.whichblock[static_cast<std::size_t>(j - 1)] != bi)
                break;
        }
        assert(i < cr);
        int x = bptr[i] % cr;
        int y = bptr[i] / cr;
        int dx = -1, dy = 0;
        int sx = x, sy = y, sdx = dx, sdy = dy;
        coords.clear();

        do {
            int nin = 0;
            int tx = x - dy + dx, ty = y + dx + dy;
            if (tx >= 0 && tx < cr && ty >= 0 && ty < cr &&
                blocks.whichblock[static_cast<std::size_t>(ty * cr + tx)] == bi)
                ++nin;
            tx = x - dy;
            ty = y + dx;
            if (tx >= 0 && tx < cr && ty >= 0 && ty < cr &&
                blocks.whichblock[static_cast<std::size_t>(ty * cr + tx)] == bi)
                ++nin;

            if (nin == 0) {
                int tmp = dx; dx = -dy; dy = tmp;
            } else if (nin == 2) {
                x += dx; y += dy;
                int tmp = dx; dx = dy; dy = -tmp;
                x -= dx; y -= dy;
            } else {
                x -= dy; y += dx;
            }

            assert(x >= 0 && x < cr && y >= 0 && y < cr &&
                   blocks.whichblock[static_cast<std::size_t>(y * cr + x)] == bi);
            assert(x + dx < 0 || x + dx >= cr || y + dy < 0 || y + dy >= cr ||
                   blocks.whichblock[static_cast<std::size_t>((y + dy) * cr + (x + dx))] != bi);

            int cx = ((2 * x + 1) + dy + dx) / 2;
            int cy = ((2 * y + 1) - dx + dy) / 2;
            int px = bd + cx * ts - dx * inset;
            int py = bd + cy * ts - dy * inset;
            if (nin == 0) {
                px -= dy * inset;
                py += dx * inset;
            } else if (nin == 2) {
                px += dy * inset;
                py -= dx * inset;
            }
            coords.push_back(px);
            coords.push_back(py);
        } while (x != sx || y != sy || dx != sdx || dy != sdy);

        dr.polygon(coords, -1, ink);
    }
}

} // namespace

class SoloGame final : public Game {
public:
    const char *name() const override { return "Solo"; }
    const char *winhelp_topic() const override { return "games.solo"; }
    const char *htmlhelp_topic() const override { return "solo"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool has_prefs() const override { return true; }
    bool has_request_keys() const override { return true; }
    bool can_print() const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON | REQUIRE_NUMPAD; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(3, 3, SYMM_ROT2, DIFF_BLOCK, DIFF_KINTERSECT, false, false);
    }

    std::vector<Preset> presets() const override {
        struct PresetDef { const char *title; Params p; };
        static const std::vector<PresetDef> list = {
            { "2x2 Trivial",       { 2, 2, SYMM_ROT2, DIFF_BLOCK,     DIFF_KMINMAX,    false, false } },
            { "2x3 Basic",         { 2, 3, SYMM_ROT2, DIFF_SIMPLE,    DIFF_KMINMAX,    false, false } },
            { "3x3 Trivial",       { 3, 3, SYMM_ROT2, DIFF_BLOCK,     DIFF_KMINMAX,    false, false } },
            { "3x3 Basic",         { 3, 3, SYMM_ROT2, DIFF_SIMPLE,    DIFF_KMINMAX,    false, false } },
            { "3x3 Basic X",       { 3, 3, SYMM_ROT2, DIFF_SIMPLE,    DIFF_KMINMAX,    true,  false } },
            { "3x3 Intermediate",  { 3, 3, SYMM_ROT2, DIFF_INTERSECT, DIFF_KMINMAX,    false, false } },
            { "3x3 Advanced",      { 3, 3, SYMM_ROT2, DIFF_SET,       DIFF_KMINMAX,    false, false } },
            { "3x3 Advanced X",    { 3, 3, SYMM_ROT2, DIFF_SET,       DIFF_KMINMAX,    true,  false } },
            { "3x3 Extreme",       { 3, 3, SYMM_ROT2, DIFF_EXTREME,   DIFF_KMINMAX,    false, false } },
            { "3x3 Unreasonable",  { 3, 3, SYMM_ROT2, DIFF_RECURSIVE, DIFF_KMINMAX,    false, false } },
            { "3x3 Killer",        { 3, 3, SYMM_NONE, DIFF_BLOCK,     DIFF_KINTERSECT, false, true  } },
            { "9 Jigsaw Basic",    { 9, 1, SYMM_ROT2, DIFF_SIMPLE,    DIFF_KMINMAX,    false, false } },
            { "9 Jigsaw Basic X",  { 9, 1, SYMM_ROT2, DIFF_SIMPLE,    DIFF_KMINMAX,    true,  false } },
            { "9 Jigsaw Advanced", { 9, 1, SYMM_ROT2, DIFF_SET,       DIFF_KMINMAX,    false, false } },
#ifndef SLOW_SYSTEM
            { "3x4 Basic",         { 3, 4, SYMM_ROT2, DIFF_SIMPLE,    DIFF_KMINMAX,    false, false } },
            { "4x4 Basic",         { 4, 4, SYMM_ROT2, DIFF_SIMPLE,    DIFF_KMINMAX,    false, false } },
#endif
        };

        std::vector<Preset> out;
        out.reserve(list.size());
        for (const auto &item : list)
            out.push_back({item.title, std::make_unique<Params>(item.p)});
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string s(sv);
        const char *str = s.c_str();
        bool seen_r = false;

        ret.c = ret.r = std::atoi(str);
        ret.xtype = false;
        ret.killer = false;
        while (*str && std::isdigit(static_cast<unsigned char>(*str))) ++str;
        if (*str == 'x') {
            ++str;
            ret.r = std::atoi(str);
            seen_r = true;
            while (*str && std::isdigit(static_cast<unsigned char>(*str))) ++str;
        }
        while (*str) {
            if (*str == 'j') {
                ++str;
                if (seen_r) ret.c *= ret.r;
                ret.r = 1;
            } else if (*str == 'x') {
                ++str;
                ret.xtype = true;
            } else if (*str == 'k') {
                ++str;
                ret.killer = true;
            } else if (*str == 'r' || *str == 'm' || *str == 'a') {
                int sc = *str++;
                bool sd = false;
                if (sc == 'm' && *str == 'd') {
                    sd = true;
                    ++str;
                }
                int sn = std::atoi(str);
                while (*str && std::isdigit(static_cast<unsigned char>(*str))) ++str;
                if (sc == 'm' && sn == 8) ret.symm = SYMM_REF8;
                if (sc == 'm' && sn == 4) ret.symm = sd ? SYMM_REF4D : SYMM_REF4;
                if (sc == 'm' && sn == 2) ret.symm = sd ? SYMM_REF2D : SYMM_REF2;
                if (sc == 'r' && sn == 4) ret.symm = SYMM_ROT4;
                if (sc == 'r' && sn == 2) ret.symm = SYMM_ROT2;
                if (sc == 'a') ret.symm = SYMM_NONE;
            } else if (*str == 'd') {
                ++str;
                if (*str == 't') { ++str; ret.diff = DIFF_BLOCK; }
                else if (*str == 'b') { ++str; ret.diff = DIFF_SIMPLE; }
                else if (*str == 'i') { ++str; ret.diff = DIFF_INTERSECT; }
                else if (*str == 'a') { ++str; ret.diff = DIFF_SET; }
                else if (*str == 'e') { ++str; ret.diff = DIFF_EXTREME; }
                else if (*str == 'u') { ++str; ret.diff = DIFF_RECURSIVE; }
            } else {
                ++str;
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string str = (p.r > 1) ? (std::to_string(p.c) + "x" + std::to_string(p.r))
                                    : (std::to_string(p.c) + "j");
        if (p.xtype) str.push_back('x');
        if (p.killer) str.push_back('k');

        if (full) {
            switch (p.symm) {
                case SYMM_REF8:  str += "m8"; break;
                case SYMM_REF4:  str += "m4"; break;
                case SYMM_REF4D: str += "md4"; break;
                case SYMM_REF2:  str += "m2"; break;
                case SYMM_REF2D: str += "md2"; break;
                case SYMM_ROT4:  str += "r4"; break;
                case SYMM_NONE:  str += "a"; break;
                default: break;
            }
            switch (p.diff) {
                case DIFF_SIMPLE:    str += "db"; break;
                case DIFF_INTERSECT: str += "di"; break;
                case DIFF_SET:       str += "da"; break;
                case DIFF_EXTREME:   str += "de"; break;
                case DIFF_RECURSIVE: str += "du"; break;
                default: break;
            }
        }
        return str;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Columns of sub-blocks", p.c),
            ConfigField::integer("Rows of sub-blocks", p.r),
            ConfigField::boolean("\"X\" (require every number in each main diagonal)", p.xtype),
            ConfigField::boolean("Jigsaw (irregularly shaped sub-blocks)", p.r == 1),
            ConfigField::boolean("Killer (digit sums)", p.killer),
            ConfigField::choices("Symmetry",
                ":None:2-way rotation:4-way rotation:2-way mirror:"
                "2-way diagonal mirror:4-way mirror:4-way diagonal mirror:"
                "8-way mirror", p.symm),
            ConfigField::choices("Difficulty",
                ":Trivial:Basic:Intermediate:Advanced:Extreme:Unreasonable", p.diff),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        auto ret = std::make_unique<Params>();
        ret->c = std::atoi(cfg[0].sval.c_str());
        ret->r = std::atoi(cfg[1].sval.c_str());
        ret->xtype = cfg[2].bval;
        if (cfg[3].bval) {
            ret->c *= ret->r;
            ret->r = 1;
        }
        ret->killer = cfg[4].bval;
        ret->symm = cfg[5].selected;
        ret->diff = cfg[6].selected;
        ret->kdiff = DIFF_KINTERSECT;
        return ret;
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.c < 2)
            return "Both dimensions must be at least 2";
        if (p.c > kOrderMax || p.r > kOrderMax)
            return "Dimensions greater than 255 are not supported";
        if (p.c * p.r > 31)
            return "Unable to support more than 31 distinct symbols in a puzzle";
        if (p.killer && p.c * p.r > 9)
            return "Killer puzzle dimensions must be smaller than 10";
        if (p.xtype && p.c * p.r < 4)
            return "X-type puzzle dimensions must be larger than 3";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        int c = params.c, r = params.r, cr = c * r, area = cr * cr;

        precompute_sum_bits();

        DifficultyLevel dlev;
        dlev.maxdiff = params.diff;
        dlev.maxkdiff = params.kdiff;
        if ((c == 2 && r == 2) || (r == 1 && c < 4))
            dlev.maxdiff = DIFF_BLOCK;

        std::vector<digit> grid(static_cast<std::size_t>(area), 0);
        std::vector<digit> grid2(static_cast<std::size_t>(area), 0);
        std::vector<digit> kgrid(params.killer ? static_cast<std::size_t>(area) : 0, 0);

        struct XY { int x, y; };
        std::vector<XY> locs;
        locs.reserve(static_cast<std::size_t>(area));

        BlockStructure blocks(c, r, area, cr, cr);
        std::optional<BlockStructure> kblocks;

#ifdef STANDALONE_SOLVER
        assert(!"This should never happen, so we don't need to create blocknames");
#endif

        int coords[16];
        while (true) {
            if (r == 1) {
                DSF *dsf = divvy_rectangle(cr, cr, cr, rs.raw());
                c_dsf_to_blocks(dsf, blocks, cr, cr);
                dsf_free(dsf);
            } else {
                for (int y = 0; y < cr; ++y)
                    for (int x = 0; x < cr; ++x)
                        blocks.whichblock[static_cast<std::size_t>(y * cr + x)] = (y / c) * c + (x / r);
            }
            make_blocks_from_whichblock(blocks);

            if (params.killer)
                kblocks = gen_killer_cages(cr, rs, params.kdiff > DIFF_KSINGLE);

            const BlockStructure *kb_ptr = kblocks ? &*kblocks : nullptr;
            if (!gridgen(cr, blocks, kb_ptr, params.xtype, grid.data(), rs, area * area))
                continue;
            assert(check_valid(cr, blocks, kb_ptr, nullptr, params.xtype, grid.data()));

            aux = encode_solve_move(cr, grid.data());

            if (params.killer) {
                std::optional<BlockStructure> good_cages;
                std::optional<BlockStructure> last_cages;
                int ntries = 0;

                grid2 = grid;
                while (true) {
                    compute_kclues(*kblocks, kgrid.data(), grid2.data(), area);
                    std::fill(grid.begin(), grid.end(), 0);
                    solver(cr, blocks, &*kblocks, params.xtype, grid.data(), kgrid.data(), dlev);

                    if (dlev.diff == dlev.maxdiff && dlev.kdiff == dlev.maxkdiff) {
                        ntries = 0;
                        good_cages = *kblocks;
                        if (!merge_some_cages(*kblocks, cr, grid2.data(), rs))
                            break;
                    } else if (dlev.diff > dlev.maxdiff || dlev.kdiff > dlev.maxkdiff) {
                        if (++ntries > 50) break;
                        if (good_cages) {
                            kblocks = *good_cages;
                            if (!merge_some_cages(*kblocks, cr, grid2.data(), rs))
                                break;
                        } else {
                            if (!last_cages) break;
                            kblocks = std::move(*last_cages);
                            last_cages.reset();
                        }
                    } else {
                        last_cages = *kblocks;
                        if (!merge_some_cages(*kblocks, cr, grid2.data(), rs))
                            break;
                    }
                }
                if (good_cages) {
                    kblocks = std::move(*good_cages);
                    compute_kclues(*kblocks, kgrid.data(), grid2.data(), area);
                    std::fill(grid.begin(), grid.end(), 0);
                    break;
                }
                continue;
            }

            locs.clear();
            for (int y = 0; y < cr; ++y) {
                for (int x = 0; x < cr; ++x) {
                    int idx = y * cr + x;
                    int ncoords = symmetries(params, x, y, coords, params.symm);
                    int j = 0;
                    for (; j < ncoords; ++j)
                        if (coords[2 * j + 1] * cr + coords[2 * j] < idx) break;
                    if (j == ncoords)
                        locs.push_back({x, y});
                }
            }

            rs.shuffle(std::span<XY>(locs));

            const digit *kg_ptr = params.killer ? kgrid.data() : nullptr;
            for (const auto &loc : locs) {
                grid2 = grid;
                int ncoords = symmetries(params, loc.x, loc.y, coords, params.symm);
                for (int j = 0; j < ncoords; ++j)
                    grid2[static_cast<std::size_t>(coords[2 * j + 1] * cr + coords[2 * j])] = 0;

                solver(cr, blocks, kb_ptr, params.xtype, grid2.data(), kg_ptr, dlev);
                if (dlev.diff <= dlev.maxdiff && (!params.killer || dlev.kdiff <= dlev.maxkdiff)) {
                    for (int j = 0; j < ncoords; ++j)
                        grid[static_cast<std::size_t>(coords[2 * j + 1] * cr + coords[2 * j])] = 0;
                }
            }

            grid2 = grid;
            solver(cr, blocks, kb_ptr, params.xtype, grid2.data(), kg_ptr, dlev);
            if (dlev.diff == dlev.maxdiff && (!params.killer || dlev.kdiff == dlev.maxkdiff))
                break;
        }

        return encode_puzzle_desc(params, grid.data(), blocks,
                                  params.killer ? kgrid.data() : nullptr,
                                  kblocks ? &*kblocks : nullptr);
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc_sv) const override {
        const auto &params = static_cast<const Params &>(gp);
        int cr = params.c * params.r, area = cr * cr;
        std::string desc_str(desc_sv);
        const char *desc = desc_str.c_str();

        if (const char *err = validate_grid_desc(desc, cr, area))
            return err;

        if (params.r == 1) {
            if (*desc != ',')
                return "Expected jigsaw block structure in game description";
            ++desc;
            if (const char *err = validate_block_desc(desc, cr, area, cr, cr, cr, cr))
                return err;
        }
        if (params.killer) {
            if (*desc != ',')
                return "Expected killer block structure in game description";
            ++desc;
            if (const char *err = validate_block_desc(desc, cr, area, cr, area, 2, cr))
                return err;
            if (*desc != ',')
                return "Expected killer clue grid in game description";
            ++desc;
            if (const char *err = validate_grid_desc(desc, cr * area, area))
                return err;
        }
        if (*desc)
            return "Unexpected data at end of game description";

        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc_sv) const override {
        const auto &params = static_cast<const Params &>(gp);
        int c = params.c, r = params.r, cr = c * r, area = cr * cr;

        precompute_sum_bits();

        auto state = std::make_unique<State>();
        state->cr = cr;
        state->xtype = params.xtype;
        state->killer = params.killer;
        state->grid.assign(static_cast<std::size_t>(area), 0);
        state->pencil.assign(static_cast<std::size_t>(area * cr), 0);
        state->immutable.assign(static_cast<std::size_t>(area), 0);
        state->blocks = std::make_shared<BlockStructure>(c, r, area, cr, cr);

        if (params.killer) {
            state->kblocks = std::make_shared<BlockStructure>(c, r, area, cr, area);
            state->kgrid.assign(static_cast<std::size_t>(area), 0);
        }

        std::string desc_str(desc_sv);
        const char *desc = desc_str.c_str();
        desc = spec_to_grid(desc, state->grid.data(), area);
        for (int i = 0; i < area; ++i)
            if (state->grid[static_cast<std::size_t>(i)] != 0)
                state->immutable[static_cast<std::size_t>(i)] = 1;

        if (r == 1) {
            assert(*desc == ',');
            ++desc;
            DisjointSet dsf(area);
            const char *err = spec_to_dsf(desc, dsf, cr, area);
            assert(err == nullptr);
            (void)err;
            dsf_to_blocks(dsf, *state->blocks, cr, cr);
        } else {
            for (int y = 0; y < cr; ++y)
                for (int x = 0; x < cr; ++x)
                    state->blocks->whichblock[static_cast<std::size_t>(y * cr + x)] =
                        (y / c) * c + (x / r);
        }
        make_blocks_from_whichblock(*state->blocks);

        if (params.killer) {
            assert(*desc == ',');
            ++desc;
            DisjointSet dsf(area);
            const char *err = spec_to_dsf(desc, dsf, cr, area);
            assert(err == nullptr);
            (void)err;
            dsf_to_blocks(dsf, *state->kblocks, cr, area);
            make_blocks_from_whichblock(*state->kblocks);

            assert(*desc == ',');
            ++desc;
            desc = spec_to_grid(desc, state->kgrid.data(), area);
        }
        assert(!*desc);

#ifdef STANDALONE_SOLVER
        if (r == 1) {
            for (int i = 0; i < area; ++i) {
                int j = state->blocks->whichblock[static_cast<std::size_t>(i)];
                if (state->blocks->blocknames[static_cast<std::size_t>(j)].empty()) {
                    state->blocks->blocknames[static_cast<std::size_t>(j)] =
                        "starting at (" + std::to_string(1 + i % cr) + "," +
                        std::to_string(1 + i / cr) + ")";
                }
            }
        } else {
            for (int by = 0; by < r; ++by) {
                for (int bx = 0; bx < c; ++bx) {
                    state->blocks->blocknames[static_cast<std::size_t>(by * c + bx)] =
                        "(" + std::to_string(bx + 1) + "," + std::to_string(by + 1) + ")";
                }
            }
        }
        for (int i = 0; i < cr; ++i)
            assert(!state->blocks->blocknames[static_cast<std::size_t>(i)].empty());
#endif

        return state;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &,
                                     const char *ai, const char **error) const override {
        const auto &state = static_cast<const State &>(orig_gs);
        if (ai) return std::string(ai);

        int cr = state.cr;
        std::vector<digit> grid = state.grid;
        DifficultyLevel dlev;
        dlev.maxdiff = DIFF_RECURSIVE;
        dlev.maxkdiff = DIFF_KINTERSECT;
        solver(cr, *state.blocks, state.kblocks.get(), state.xtype,
               grid.data(), state.killer ? state.kgrid.data() : nullptr, dlev);

        *error = nullptr;
        if (dlev.diff == DIFF_IMPOSSIBLE)
            *error = "No solution exists for this puzzle";
        else if (dlev.diff == DIFF_AMBIGUOUS)
            *error = "Multiple solutions exist for this puzzle";
        if (*error) return std::nullopt;

        return encode_solve_move(cr, grid.data());
    }

    bool can_format_as_text_now(const GameParams &gp) const override {
        return !static_cast<const Params &>(gp).killer;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        assert(!state.kblocks);
        return grid_text_format(state.cr, *state.blocks, state.xtype, state.grid.data());
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->hshow = ui->hcursor = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        const auto &ui = static_cast<const UI &>(gui);
        return {
            ConfigField::boolean("Keep mouse highlight after changing a pencil mark",
                                 ui.pencil_keep_highlight, "pencil-keep-highlight"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        static_cast<UI &>(gui).pencil_keep_highlight = cfg[PREF_PENCIL_KEEP_HIGHLIGHT].bval;
    }

    std::vector<KeyLabel> request_keys(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        int cr = p.c * p.r;
        std::vector<KeyLabel> keys;
        keys.reserve(static_cast<std::size_t>(cr + 1));
        for (int i = 0; i < cr; ++i)
            keys.push_back({std::nullopt, (i < 9) ? ('1' + i) : ('a' + i - 9)});
        keys.push_back({std::nullopt, '\b'});
        return keys;
    }

    void changed_state(GameUI &gui, const GameState &, const GameState &new_gs) const override {
        auto &ui = static_cast<UI &>(gui);
        const auto &newstate = static_cast<const State &>(new_gs);
        int cr = newstate.cr;
        if (ui.hshow && ui.hpencil && !ui.hcursor &&
            newstate.grid[static_cast<std::size_t>(ui.hy * cr + ui.hx)] != 0) {
            ui.hshow = false;
        }
    }

    const char *current_key_label(const GameUI &gui, const GameState &, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        if (ui.hshow && button == CURSOR_SELECT)
            return ui.hpencil ? "Ink" : "Pencil";
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int cr = state.cr;

        button = STRIP_BUTTON_MODIFIERS(button);
        int tx = (x + ds.tilesize - ds.border()) / ds.tilesize - 1;
        int ty = (y + ds.tilesize - ds.border()) / ds.tilesize - 1;

        if (tx >= 0 && tx < cr && ty >= 0 && ty < cr) {
            if (button == LEFT_BUTTON) {
                if (state.immutable[static_cast<std::size_t>(ty * cr + tx)]) {
                    ui.hshow = false;
                } else if (tx == ui.hx && ty == ui.hy && ui.hshow && !ui.hpencil) {
#ifdef STYLUS_BASED
                    ui.hshow = state.grid[static_cast<std::size_t>(ty * cr + tx)] == 0;
                    ui.hpencil = true;
                } else if (tx == ui.hx && ty == ui.hy && ui.hshow && ui.hpencil) {
#endif
                    ui.hshow = false;
                } else {
                    ui.hx = tx;
                    ui.hy = ty;
                    ui.hshow = true;
                    ui.hpencil = false;
                }
                ui.hcursor = false;
                return MoveResult::ui_update();
            }
            if (button == RIGHT_BUTTON) {
                if (state.grid[static_cast<std::size_t>(ty * cr + tx)] == 0) {
                    if (tx == ui.hx && ty == ui.hy && ui.hshow && ui.hpencil) {
                        ui.hshow = false;
                    } else {
                        ui.hpencil = true;
                        ui.hx = tx;
                        ui.hy = ty;
                        ui.hshow = true;
                    }
                } else {
                    ui.hshow = false;
                }
                ui.hcursor = false;
                return MoveResult::ui_update();
            }
        }

        if (IS_CURSOR_MOVE(button)) {
            ui.hcursor = true;
            char *ret = move_cursor(button, &ui.hx, &ui.hy, cr, cr, false, &ui.hshow);
            if (ret == MOVE_UI_UPDATE) return MoveResult::ui_update();
            if (ret == MOVE_NO_EFFECT) return MoveResult::no_effect();
            return MoveResult::unused();
        }
        if (ui.hshow && button == CURSOR_SELECT) {
            ui.hpencil = !ui.hpencil;
            ui.hcursor = true;
            return MoveResult::ui_update();
        }

        if (ui.hshow &&
            ((button >= '0' && button <= '9' && button - '0' <= cr) ||
             (button >= 'a' && button <= 'z' && button - 'a' + 10 <= cr) ||
             (button >= 'A' && button <= 'Z' && button - 'A' + 10 <= cr) ||
             button == CURSOR_SELECT2 || button == '\b')) {
            int n = button - '0';
            if (button >= 'A' && button <= 'Z') n = button - 'A' + 10;
            if (button >= 'a' && button <= 'z') n = button - 'a' + 10;
            if (button == CURSOR_SELECT2 || button == '\b') n = 0;

            std::size_t idx = static_cast<std::size_t>(ui.hy * cr + ui.hx);
            if (state.immutable[idx]) return MoveResult::none();
            if (ui.hpencil && state.grid[idx]) return MoveResult::none();

            if ((!ui.hpencil || n == 0) && state.grid[idx] == n) {
                bool anypencil = false;
                for (int i = 0; i < cr; ++i)
                    anypencil = anypencil || (state.pencil[idx * static_cast<std::size_t>(cr) + static_cast<std::size_t>(i)] != 0);
                if (!anypencil) {
                    if (!ui.hcursor) {
                        ui.hshow = false;
                        return MoveResult::ui_update();
                    }
                    return MoveResult::none();
                }
            }

            char ch = (ui.hpencil && n > 0) ? 'P' : 'R';
            std::string mv = std::string(1, ch) + std::to_string(ui.hx) + "," +
                             std::to_string(ui.hy) + "," + std::to_string(n);

            if (!ui.hcursor && !(ui.hpencil && ui.pencil_keep_highlight))
                ui.hshow = false;

            return MoveResult::move(std::move(mv));
        }

        if (button == 'M' || button == 'm')
            return MoveResult::move("M");

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move_sv) const override {
        const auto &from = static_cast<const State &>(gs);
        int cr = from.cr;
        if (move_sv.empty()) return nullptr;

        std::string move_str(move_sv);
        const char *move = move_str.c_str();

        if (move[0] == 'S') {
            auto ret = std::make_unique<State>(from);
            ret->completed = ret->cheated = true;
            const char *p = move + 1;
            for (int n = 0; n < cr * cr; ++n) {
                int val = std::atoi(p);
                if (!*p || val < 1 || val > cr) return nullptr;
                ret->grid[static_cast<std::size_t>(n)] = static_cast<digit>(val);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
                if (*p == ',') ++p;
            }
            return ret;
        }

        int x = 0, y = 0, n = 0;
        if ((move[0] == 'P' || move[0] == 'R') &&
            std::sscanf(move + 1, "%d,%d,%d", &x, &y, &n) == 3 &&
            x >= 0 && x < cr && y >= 0 && y < cr && n >= 0 && n <= cr) {
            auto ret = std::make_unique<State>(from);
            std::size_t idx = static_cast<std::size_t>(y * cr + x);
            if (move[0] == 'P' && n > 0) {
                std::size_t p_idx = idx * static_cast<std::size_t>(cr) + static_cast<std::size_t>(n - 1);
                ret->pencil[p_idx] = !ret->pencil[p_idx];
            } else {
                ret->grid[idx] = static_cast<digit>(n);
                std::fill(ret->pencil.begin() + static_cast<std::ptrdiff_t>(idx * static_cast<std::size_t>(cr)),
                          ret->pencil.begin() + static_cast<std::ptrdiff_t>((idx + 1) * static_cast<std::size_t>(cr)),
                          0);
                if (!ret->completed && check_valid(
                        cr, *ret->blocks, ret->kblocks.get(),
                        ret->killer ? ret->kgrid.data() : nullptr,
                        ret->xtype, ret->grid.data())) {
                    ret->completed = true;
                }
            }
            return ret;
        }

        if (move[0] == 'M') {
            auto ret = std::make_unique<State>(from);
            for (int iy = 0; iy < cr; ++iy) {
                for (int ix = 0; ix < cr; ++ix) {
                    std::size_t idx = static_cast<std::size_t>(iy * cr + ix);
                    if (!ret->grid[idx]) {
                        for (int i = 0; i < cr; ++i)
                            ret->pencil[idx * static_cast<std::size_t>(cr) + static_cast<std::size_t>(i)] = 1;
                    }
                }
            }
            return ret;
        }

        return nullptr;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        DrawState ds;
        ds.tilesize = tilesize;
        x = y = ds.size(p.c * p.r);
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3];
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_XDIAGONALS] = {0.9f * bg[0], 0.9f * bg[1], 0.9f * bg[2]};
        ret[COL_GRID]       = {0.0f, 0.0f, 0.0f};
        ret[COL_CLUE]       = {0.0f, 0.0f, 0.0f};
        ret[COL_USER]       = {0.0f, 0.6f * bg[1], 0.0f};
        ret[COL_HIGHLIGHT]  = {0.78f * bg[0], 0.78f * bg[1], 0.78f * bg[2]};
        ret[COL_ERROR]      = {1.0f, 0.0f, 0.0f};
        ret[COL_PENCIL]     = {0.5f * bg[0], 0.5f * bg[1], bg[2]};
        ret[COL_KILLER]     = {0.5f * bg[0], 0.5f * bg[1], 0.1f * bg[2]};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        int cr = state.cr;
        auto ds = std::make_unique<DrawState>();
        ds->cr = cr;
        ds->xtype = state.xtype;
        ds->grid.assign(static_cast<std::size_t>(cr * cr), static_cast<digit>(cr + 2));
        ds->pencil.assign(static_cast<std::size_t>(cr * cr * cr), 0);
        ds->hl.assign(static_cast<std::size_t>(cr * cr), 0);
        ds->nregions = cr * 3 + 2 + (state.kblocks ? state.kblocks->nr_blocks : 0);
        ds->entered_items.assign(static_cast<std::size_t>(cr * ds->nregions), 0);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int cr = state.cr;
        int ts = ds.tilesize;
        int bd = ds.border();
        int ge = ds.gridextra();

        if (!ds.started) {
            dr.rect(bd - ge, bd - ge, cr * ts + 1 + 2 * ge, cr * ts + 1 + 2 * ge, COL_GRID);
        }

        std::fill(ds.entered_items.begin(), ds.entered_items.end(), 0);
        for (int x = 0; x < cr; ++x) {
            for (int y = 0; y < cr; ++y) {
                digit d = state.grid[static_cast<std::size_t>(y * cr + x)];
                if (d) {
                    ds.entered_items[static_cast<std::size_t>(x * cr + d - 1)]++;
                    ds.entered_items[static_cast<std::size_t>((y + cr) * cr + d - 1)]++;
                    int box = state.blocks->whichblock[static_cast<std::size_t>(y * cr + x)];
                    ds.entered_items[static_cast<std::size_t>((box + 2 * cr) * cr + d - 1)]++;
                    if (ds.xtype) {
                        if (ondiag0(cr, y * cr + x))
                            ds.entered_items[static_cast<std::size_t>((3 * cr) * cr + d - 1)]++;
                        if (ondiag1(cr, y * cr + x))
                            ds.entered_items[static_cast<std::size_t>((3 * cr + 1) * cr + d - 1)]++;
                    }
                    if (state.kblocks) {
                        int kbox = state.kblocks->whichblock[static_cast<std::size_t>(y * cr + x)];
                        ds.entered_items[static_cast<std::size_t>((kbox + 3 * cr + 2) * cr + d - 1)]++;
                    }
                }
            }
        }

        for (int x = 0; x < cr; ++x) {
            for (int y = 0; y < cr; ++y) {
                int highlight = 0;
                digit d = state.grid[static_cast<std::size_t>(y * cr + x)];

                if (flashtime > 0.0f &&
                    (flashtime <= kFlashTime / 3.0f || flashtime >= kFlashTime * 2.0f / 3.0f))
                    highlight = 1;

                if (x == ui.hx && y == ui.hy && ui.hshow)
                    highlight = ui.hpencil ? 2 : 1;

                if (d && (ds.entered_items[static_cast<std::size_t>(x * cr + d - 1)] > 1 ||
                          ds.entered_items[static_cast<std::size_t>((y + cr) * cr + d - 1)] > 1 ||
                          ds.entered_items[static_cast<std::size_t>(
                              (state.blocks->whichblock[static_cast<std::size_t>(y * cr + x)] + 2 * cr) * cr + d - 1)] > 1 ||
                          (ds.xtype && ((ondiag0(cr, y * cr + x) && ds.entered_items[static_cast<std::size_t>((3 * cr) * cr + d - 1)] > 1) ||
                                        (ondiag1(cr, y * cr + x) && ds.entered_items[static_cast<std::size_t>((3 * cr + 1) * cr + d - 1)] > 1))) ||
                          (state.kblocks &&
                           ds.entered_items[static_cast<std::size_t>(
                               (state.kblocks->whichblock[static_cast<std::size_t>(y * cr + x)] + 3 * cr + 2) * cr + d - 1)] > 1)))
                    highlight |= 16;

                if (d && state.kblocks) {
                    if (check_killer_cage_sum(*state.kblocks, state.kgrid.data(), state.grid.data(),
                                              state.kblocks->whichblock[static_cast<std::size_t>(y * cr + x)]) == 0)
                        highlight |= 32;
                }

                draw_number(dr, ds, state, x, y, highlight);
            }
        }

        if (!ds.started) {
            int sz = ds.size(cr);
            dr.update(0, 0, sz, sz);
            ds.started = true;
        }
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs, int, GameUI *) const override {
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        if (!oldstate.completed && newstate.completed && !oldstate.cheated && !newstate.cheated)
            return kFlashTime;
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.hshow) {
            *x = ds.border() + ui.hx * ds.tilesize + 1 + ds.gridextra();
            *y = ds.border() + ui.hy * ds.tilesize + 1 + ds.gridextra();
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *ui, float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 900, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int cr = state.cr;
        int ink = print_mono_colour(dr.raw(), 0);
        DrawState ds;
        ds.tilesize = tilesize;
        int ts = ds.tilesize;
        int bd = ds.border();

        print_line_width(dr.raw(), 3 * ts / 40);
        dr.rect_outline(bd, bd, cr * ts, cr * ts, ink);

        if (state.xtype) {
            int xhighlight = print_grey_colour(dr.raw(), 0.90f);
            for (int i = 0; i < cr; ++i)
                dr.rect(bd + i * ts, bd + i * ts, ts, ts, xhighlight);
            for (int i = 0; i < cr; ++i)
                if (i * 2 != cr - 1)
                    dr.rect(bd + i * ts, bd + (cr - 1 - i) * ts, ts, ts, xhighlight);
        }

        for (int x = 1; x < cr; ++x) {
            print_line_width(dr.raw(), ts / 40);
            dr.line(bd + x * ts, bd, bd + x * ts, bd + cr * ts, ink);
        }
        for (int y = 1; y < cr; ++y) {
            print_line_width(dr.raw(), ts / 40);
            dr.line(bd, bd + y * ts, bd + cr * ts, bd + y * ts, ink);
        }

        print_line_width(dr.raw(), 3 * ts / 40);
        outline_block_structure(dr, ds, state, *state.blocks, ink, 0);

        if (state.kblocks) {
            print_line_width(dr.raw(), ts / 40);
            print_line_dotted(dr.raw(), true);
            outline_block_structure(dr, ds, state, *state.kblocks, ink, 5 * ts / 40);
            print_line_dotted(dr.raw(), false);
            for (int y = 0; y < cr; ++y) {
                for (int x = 0; x < cr; ++x) {
                    digit kd = state.kgrid[static_cast<std::size_t>(y * cr + x)];
                    if (kd) {
                        dr.text(bd + x * ts + 7 * ts / 40,
                                bd + y * ts + 16 * ts / 40,
                                FONT_VARIABLE, ts / 4,
                                ALIGN_VNORMAL | ALIGN_HLEFT, ink, std::to_string(kd));
                    }
                }
            }
        }

        for (int y = 0; y < cr; ++y) {
            for (int x = 0; x < cr; ++x) {
                digit d = state.grid[static_cast<std::size_t>(y * cr + x)];
                if (d) {
                    char str[2] = { static_cast<char>(d + '0'), '\0' };
                    if (str[0] > '9') str[0] = static_cast<char>(str[0] + 'a' - ('9' + 1));
                    dr.text(bd + x * ts + ts / 2, bd + y * ts + ts / 2,
                            FONT_VARIABLE, ts / 2, ALIGN_VCENTRE | ALIGN_HCENTRE, ink, str);
                }
            }
        }
    }
};

} // namespace puzzles::solo_game

PUZZLES_REGISTER_GAME(solo, puzzles::solo_game::SoloGame)

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::solo_game;
    SoloGame game;
    char *id = nullptr;
    bool grade = false;

    while (--argc > 0) {
        char *p = *++argv;
        if (std::strcmp(p, "-v") == 0) {
            solver_show_working = 1;
        } else if (std::strcmp(p, "-g") == 0) {
            grade = true;
        } else if (*p == '-') {
            std::fprintf(stderr, "%s: unrecognised option `%s'\n", argv[0], p);
            return 1;
        } else {
            id = p;
        }
    }

    if (!id) {
        std::fprintf(stderr, "usage: %s [-g | -v] <game_id>\n", argv[0]);
        return 1;
    }

    char *desc = std::strchr(id, ':');
    if (!desc) {
        std::fprintf(stderr, "%s: game id expects a colon in it\n", argv[0]);
        return 1;
    }
    *desc++ = '\0';

    auto gp = game.default_params();
    auto &p = static_cast<Params &>(*gp);
    game.decode_params(p, id);
    if (const char *err = game.validate_desc(p, desc)) {
        std::fprintf(stderr, "%s: %s\n", argv[0], err);
        return 1;
    }

    auto gs = game.new_game(nullptr, p, desc);
    auto &s = static_cast<State &>(*gs);

    DifficultyLevel dlev;
    dlev.maxdiff = DIFF_RECURSIVE;
    dlev.maxkdiff = DIFF_KINTERSECT;
    solver(s.cr, *s.blocks, s.kblocks.get(), s.xtype,
           s.grid.data(), s.killer ? s.kgrid.data() : nullptr, dlev);

    if (grade) {
        std::printf("Difficulty rating: %s\n",
                    dlev.diff == DIFF_BLOCK     ? "Trivial (blockwise positional elimination only)" :
                    dlev.diff == DIFF_SIMPLE    ? "Basic (row/column/number elimination required)" :
                    dlev.diff == DIFF_INTERSECT ? "Intermediate (intersectional analysis required)" :
                    dlev.diff == DIFF_SET       ? "Advanced (set elimination required)" :
                    dlev.diff == DIFF_EXTREME   ? "Extreme (complex non-recursive techniques required)" :
                    dlev.diff == DIFF_RECURSIVE ? "Unreasonable (guesswork and backtracking required)" :
                    dlev.diff == DIFF_AMBIGUOUS ? "Ambiguous (multiple solutions exist)" :
                    dlev.diff == DIFF_IMPOSSIBLE? "Impossible (no solution exists)" :
                    "INTERNAL ERROR: unrecognised difficulty code");
        if (p.killer) {
            std::printf("Killer difficulty: %s\n",
                        dlev.kdiff == DIFF_KSINGLE    ? "Trivial (single square cages only)" :
                        dlev.kdiff == DIFF_KMINMAX    ? "Simple (maximum sum analysis required)" :
                        dlev.kdiff == DIFF_KSUMS      ? "Intermediate (sum possibilities)" :
                        dlev.kdiff == DIFF_KINTERSECT ? "Advanced (sum region intersections)" :
                        "INTERNAL ERROR: unrecognised difficulty code");
        }
    } else {
        std::string out = grid_text_format(s.cr, *s.blocks, s.xtype, s.grid.data());
        std::printf("%s\n", out.c_str());
    }

    return 0;
}

#endif
