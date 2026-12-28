/*
 * unruly.cpp: Implementation for Binary Puzzles.
 * (C) 2012 Lennard Sprong
 * Created for Simon Tatham's Portable Puzzle Collection
 */

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::unruly_game {

#ifdef STANDALONE_SOLVER
static bool solver_verbose = false;
#endif

constexpr int kDefaultTileSize = 32;
constexpr float kFlashFrame = 0.12f;
constexpr float kFlashTime = kFlashFrame * 3.0f;

enum Colour {
    COL_BACKGROUND,
    COL_GRID,
    COL_EMPTY,
    /*
     * Invariants:
     *   COL_n_HIGHLIGHT = COL_n + 1
     *   COL_n_LOWLIGHT  = COL_n + 2
     */
    COL_0,
    COL_0_HIGHLIGHT,
    COL_0_LOWLIGHT,
    COL_1,
    COL_1_HIGHLIGHT,
    COL_1_LOWLIGHT,
    COL_CURSOR,
    COL_ERROR,
    NCOLOURS
};

enum Diff {
    DIFF_TRIVIAL,
    DIFF_EASY,
    DIFF_NORMAL,
    DIFFCOUNT
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {"Trivial", "Easy", "Normal"};
constexpr std::array<char, DIFFCOUNT> kDiffChars = {'t', 'e', 'n'};
constexpr const char *kDiffConfig = ":Trivial:Easy:Normal";

enum Cell : char {
    EMPTY = 0,
    N_ONE = 1,
    N_ZERO = 2,
    BOGUS = 3
};

constexpr int FE_HOR_ROW_LEFT   = 0x0001;
constexpr int FE_HOR_ROW_MID    = 0x0003;
constexpr int FE_HOR_ROW_RIGHT  = 0x0002;
constexpr int FE_VER_ROW_TOP    = 0x0004;
constexpr int FE_VER_ROW_MID    = 0x000C;
constexpr int FE_VER_ROW_BOTTOM = 0x0008;
constexpr int FE_COUNT          = 0x0010;
constexpr int FE_ROW_MATCH      = 0x0020;
constexpr int FE_COL_MATCH      = 0x0040;
constexpr int FF_ONE            = 0x0080;
constexpr int FF_ZERO           = 0x0100;
constexpr int FF_CURSOR         = 0x0200;
constexpr int FF_FLASH1         = 0x0400;
constexpr int FF_FLASH2         = 0x0800;
constexpr int FF_IMMUTABLE      = 0x1000;

struct Params : Cloneable<Params, GameParams> {
    int w2 = 8;
    int h2 = 8;
    bool unique = false;
    int diff = DIFF_TRIVIAL;

    Params() = default;
    Params(int w2_, int h2_, bool unique_, int diff_)
        : w2(w2_), h2(h2_), unique(unique_), diff(diff_) {}
};

struct Scratch;

struct State : Cloneable<State, GameState> {
    int w2 = 0;
    int h2 = 0;
    bool unique = false;
    Grid2D<char> grid;
    std::shared_ptr<std::vector<std::uint8_t>> immutable;
    bool completed = false;
    bool cheated = false;

    State() = default;
    State(int w2_, int h2_, bool unique_)
        : w2(w2_), h2(h2_), unique(unique_),
          grid(w2_, h2_, EMPTY),
          immutable(std::make_shared<std::vector<std::uint8_t>>(
              static_cast<std::size_t>(w2_ * h2_), 0)) {}

    std::string format_state_text() const;
    int solver_check_threes(std::vector<int> &rowcount, std::vector<int> &colcount,
                            bool horizontal, char check, char block);
    int solver_check_all_threes(Scratch &scratch);
    int solver_check_uniques(const std::vector<int> &rowcount, bool horizontal,
                             char check, char block, Scratch &scratch);
    int solver_check_all_uniques(Scratch &scratch);
    int solver_fill_row(int i, bool horizontal, std::vector<int> &rowcount,
                        std::vector<int> &colcount, char fill);
    int solver_check_single_gap(const std::vector<int> &complete, bool horizontal,
                                std::vector<int> &rowcount, std::vector<int> &colcount,
                                char fill);
    int solver_check_all_single_gap(Scratch &scratch);
    int solver_check_complete_nums(const std::vector<int> &complete, bool horizontal,
                                   std::vector<int> &rowcount, std::vector<int> &colcount,
                                   char fill);
    int solver_check_all_complete_nums(Scratch &scratch);
    int solver_check_near_complete(const std::vector<int> &complete, bool horizontal,
                                   std::vector<int> &rowcount, std::vector<int> &colcount,
                                   char fill);
    int solver_check_all_near_complete(Scratch &scratch);
    int validate_rows(bool horizontal, char check, int *errors) const;
    int validate_unique(bool horizontal, int *errors) const;
    int validate_all_rows(int *errors) const;
    int validate_counts(const Scratch *scratch, std::uint8_t *errors) const;
    int solve_game_internal(Scratch &scratch, int diff);
    bool fill_game(Scratch &scratch, Random rs);
};

struct UI : GameUI {
    int cx = 0;
    int cy = 0;
    bool cursor = false;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    int w2 = 0;
    int h2 = 0;
    bool started = false;
    std::vector<int> gridfs;
    std::vector<std::uint8_t> rowfs;
    std::vector<int> grid;

    int coord(int c) const noexcept { return c * tilesize + tilesize / 2; }
    int from_coord(int c) const noexcept { return (c - tilesize / 2) / tilesize; }
};

struct Scratch {
    std::vector<int> ones_rows;
    std::vector<int> ones_cols;
    std::vector<int> zeros_rows;
    std::vector<int> zeros_cols;

    explicit Scratch(const State &state)
        : ones_rows(static_cast<std::size_t>(state.h2), 0),
          ones_cols(static_cast<std::size_t>(state.w2), 0),
          zeros_rows(static_cast<std::size_t>(state.h2), 0),
          zeros_cols(static_cast<std::size_t>(state.w2), 0) {
        update(state);
    }

    void update(const State &state) {
        std::fill(ones_rows.begin(), ones_rows.end(), 0);
        std::fill(ones_cols.begin(), ones_cols.end(), 0);
        std::fill(zeros_rows.begin(), zeros_rows.end(), 0);
        std::fill(zeros_cols.begin(), zeros_cols.end(), 0);

        for (int x = 0; x < state.w2; ++x) {
            for (int y = 0; y < state.h2; ++y) {
                char c = state.grid[y * state.w2 + x];
                if (c == N_ONE) {
                    ++ones_rows[static_cast<std::size_t>(y)];
                    ++ones_cols[static_cast<std::size_t>(x)];
                } else if (c == N_ZERO) {
                    ++zeros_rows[static_cast<std::size_t>(y)];
                    ++zeros_cols[static_cast<std::size_t>(x)];
                }
            }
        }
    }
};

namespace {

MoveResult move_result_from_c(char *r) {
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    return MoveResult::none();
}

} // namespace

std::string State::format_state_text() const {
    std::string ret;
    ret.reserve(static_cast<std::size_t>((w2 * 2 + 1) * h2));
    for (int y = 0; y < h2; ++y) {
        for (int x = 0; x < w2; ++x) {
            char c = grid[y * w2 + x];
            ret.push_back(c == N_ONE ? '1' : c == N_ZERO ? '0' : '.');
            ret.push_back(' ');
        }
        ret.push_back('\n');
    }
    return ret;
}

/* --- Solver --- */

int State::solver_check_threes(std::vector<int> &rowcount,
                               std::vector<int> &colcount, bool horizontal,
                               char check, char block) {
    int dx = horizontal ? 1 : 0, dy = 1 - dx;
    int sx = dx, sy = dy;
    int ex = w2 - dx, ey = h2 - dy;
    int ret = 0;

    for (int y = sy; y < ey; ++y) {
        for (int x = sx; x < ex; ++x) {
            int i1 = (y - dy) * w2 + (x - dx);
            int i2 = y * w2 + x;
            int i3 = (y + dy) * w2 + (x + dx);

            auto place = [&](int dst, int a, int b) {
                ++ret;
#ifdef STANDALONE_SOLVER
                if (solver_verbose) {
                    std::printf("Solver: %i,%i and %i,%i confirm %c at %i,%i\n",
                                a % w2, a / w2, b % w2, b / w2,
                                (block == N_ONE ? '1' : '0'), dst % w2, dst / w2);
                }
#else
                (void)a;
                (void)b;
#endif
                grid[dst] = block;
                ++rowcount[static_cast<std::size_t>(dst / w2)];
                ++colcount[static_cast<std::size_t>(dst % w2)];
            };

            if (grid[i1] == check && grid[i2] == check && grid[i3] == EMPTY)
                place(i3, i1, i2);
            if (grid[i1] == check && grid[i2] == EMPTY && grid[i3] == check)
                place(i2, i1, i3);
            if (grid[i1] == EMPTY && grid[i2] == check && grid[i3] == check)
                place(i1, i2, i3);
        }
    }
    return ret;
}

int State::solver_check_all_threes(Scratch &scratch) {
    int ret = 0;
    ret += solver_check_threes(scratch.zeros_rows, scratch.zeros_cols, true,  N_ONE,  N_ZERO);
    ret += solver_check_threes(scratch.ones_rows,  scratch.ones_cols,  true,  N_ZERO, N_ONE);
    ret += solver_check_threes(scratch.zeros_rows, scratch.zeros_cols, false, N_ONE,  N_ZERO);
    ret += solver_check_threes(scratch.ones_rows,  scratch.ones_cols,  false, N_ZERO, N_ONE);
    return ret;
}

int State::solver_check_uniques(const std::vector<int> &rowcount,
                                bool horizontal, char check, char block,
                                Scratch &scratch) {
    int rmult = horizontal ? w2 : 1;
    int cmult = horizontal ? 1 : w2;
    int nr = horizontal ? h2 : w2;
    int nc = horizontal ? w2 : h2;
    int maxv = nc / 2;
    int ret = 0;

    for (int r = 0; r < nr; ++r) {
        if (rowcount[static_cast<std::size_t>(r)] != maxv) continue;
        for (int r2 = 0; r2 < nr; ++r2) {
            if (rowcount[static_cast<std::size_t>(r2)] != maxv - 1) continue;
            int nmatch = 0, nonmatch = -1;
            for (int c = 0; c < nc; ++c) {
                if (grid[r * rmult + c * cmult] == check) {
                    if (grid[r2 * rmult + c * cmult] == check)
                        ++nmatch;
                    else
                        nonmatch = c;
                }
            }
            if (nmatch == maxv - 1) {
                int i1 = r2 * rmult + nonmatch * cmult;
                assert(nonmatch != -1);
                if (grid[i1] == block) continue;
                assert(grid[i1] == EMPTY);
#ifdef STANDALONE_SOLVER
                if (solver_verbose) {
                    std::printf("Solver: matching %s %i, %i gives %c at %i,%i\n",
                                horizontal ? "rows" : "cols",
                                r, r2, (block == N_ONE ? '1' : '0'), i1 % w2, i1 / w2);
                }
#endif
                grid[i1] = block;
                if (block == N_ONE) {
                    ++scratch.ones_rows[static_cast<std::size_t>(i1 / w2)];
                    ++scratch.ones_cols[static_cast<std::size_t>(i1 % w2)];
                } else {
                    ++scratch.zeros_rows[static_cast<std::size_t>(i1 / w2)];
                    ++scratch.zeros_cols[static_cast<std::size_t>(i1 % w2)];
                }
                ++ret;
            }
        }
    }
    return ret;
}

int State::solver_check_all_uniques(Scratch &scratch) {
    int ret = 0;
    ret += solver_check_uniques(scratch.ones_rows,  true,  N_ONE,  N_ZERO, scratch);
    ret += solver_check_uniques(scratch.zeros_rows, true,  N_ZERO, N_ONE,  scratch);
    ret += solver_check_uniques(scratch.ones_cols,  false, N_ONE,  N_ZERO, scratch);
    ret += solver_check_uniques(scratch.zeros_cols, false, N_ZERO, N_ONE,  scratch);
    return ret;
}

int State::solver_fill_row(int i, bool horizontal,
                           std::vector<int> &rowcount, std::vector<int> &colcount,
                           char fill) {
    int ret = 0;

#ifdef STANDALONE_SOLVER
    if (solver_verbose) {
        std::printf("Solver: Filling %s %i with %c:",
                    horizontal ? "Row" : "Col", i, fill == N_ZERO ? '0' : '1');
    }
#endif
    for (int j = 0; j < (horizontal ? w2 : h2); ++j) {
        int p = horizontal ? i * w2 + j : j * w2 + i;
        if (grid[p] == EMPTY) {
#ifdef STANDALONE_SOLVER
            if (solver_verbose)
                std::printf(" (%i,%i)", horizontal ? j : i, horizontal ? i : j);
#endif
            ++ret;
            grid[p] = fill;
            ++rowcount[static_cast<std::size_t>(horizontal ? i : j)];
            ++colcount[static_cast<std::size_t>(horizontal ? j : i)];
        }
    }
#ifdef STANDALONE_SOLVER
    if (solver_verbose) std::printf("\n");
#endif
    return ret;
}

int State::solver_check_single_gap(const std::vector<int> &complete,
                                   bool horizontal, std::vector<int> &rowcount,
                                   std::vector<int> &colcount, char fill) {
    int count = horizontal ? h2 : w2;
    int target = (horizontal ? w2 : h2) / 2;
    const auto &other = horizontal ? rowcount : colcount;
    int ret = 0;

    for (int i = 0; i < count; ++i) {
        if (complete[static_cast<std::size_t>(i)] == target &&
            other[static_cast<std::size_t>(i)] == target - 1) {
#ifdef STANDALONE_SOLVER
            if (solver_verbose) {
                std::printf("Solver: Row %i has only one square left which must be %c\n",
                            i, fill == N_ZERO ? '0' : '1');
            }
#endif
            ret += solver_fill_row(i, horizontal, rowcount, colcount, fill);
        }
    }
    return ret;
}

int State::solver_check_all_single_gap(Scratch &scratch) {
    int ret = 0;
    ret += solver_check_single_gap(scratch.ones_rows,  true,  scratch.zeros_rows, scratch.zeros_cols, N_ZERO);
    ret += solver_check_single_gap(scratch.ones_cols,  false, scratch.zeros_rows, scratch.zeros_cols, N_ZERO);
    ret += solver_check_single_gap(scratch.zeros_rows, true,  scratch.ones_rows,  scratch.ones_cols,  N_ONE);
    ret += solver_check_single_gap(scratch.zeros_cols, false, scratch.ones_rows,  scratch.ones_cols,  N_ONE);
    return ret;
}

int State::solver_check_complete_nums(const std::vector<int> &complete,
                                      bool horizontal, std::vector<int> &rowcount,
                                      std::vector<int> &colcount, char fill) {
    int count = horizontal ? h2 : w2;
    int target = (horizontal ? w2 : h2) / 2;
    const auto &other = horizontal ? rowcount : colcount;
    int ret = 0;

    for (int i = 0; i < count; ++i) {
        if (complete[static_cast<std::size_t>(i)] == target &&
            other[static_cast<std::size_t>(i)] < target) {
#ifdef STANDALONE_SOLVER
            if (solver_verbose) {
                std::printf("Solver: Row %i satisfied for %c\n", i,
                            fill != N_ZERO ? '0' : '1');
            }
#endif
            ret += solver_fill_row(i, horizontal, rowcount, colcount, fill);
        }
    }
    return ret;
}

int State::solver_check_all_complete_nums(Scratch &scratch) {
    int ret = 0;
    ret += solver_check_complete_nums(scratch.ones_rows,  true,  scratch.zeros_rows, scratch.zeros_cols, N_ZERO);
    ret += solver_check_complete_nums(scratch.ones_cols,  false, scratch.zeros_rows, scratch.zeros_cols, N_ZERO);
    ret += solver_check_complete_nums(scratch.zeros_rows, true,  scratch.ones_rows,  scratch.ones_cols,  N_ONE);
    ret += solver_check_complete_nums(scratch.zeros_cols, false, scratch.ones_rows,  scratch.ones_cols,  N_ONE);
    return ret;
}

int State::solver_check_near_complete(const std::vector<int> &complete,
                                      bool horizontal, std::vector<int> &rowcount,
                                      std::vector<int> &colcount, char fill) {
    int w = w2 / 2, h = h2 / 2;
    int dx = horizontal ? 1 : 0, dy = 1 - dx;
    int sx = dx, sy = dy;
    int ex = w2 - dx, ey = h2 - dy;
    int ret = 0;

    auto try_fill = [&](int idx, std::initializer_list<int> bogus_cells) {
        for (int c : bogus_cells) grid[c] = BOGUS;
#ifdef STANDALONE_SOLVER
        if (solver_verbose) {
            std::printf("Solver: Row %i nearly satisfied for %c\n", idx,
                        fill != N_ZERO ? '0' : '1');
        }
#endif
        ret += solver_fill_row(idx, horizontal, rowcount, colcount, fill);
        for (int c : bogus_cells) grid[c] = EMPTY;
    };

    for (int y = sy; y < ey; ++y) {
        if (horizontal && (complete[static_cast<std::size_t>(y)] < w - 1 ||
                           rowcount[static_cast<std::size_t>(y)] > w - 2))
            continue;

        for (int x = sx; x < ex; ++x) {
            if (!horizontal && (complete[static_cast<std::size_t>(x)] < h - 1 ||
                                colcount[static_cast<std::size_t>(x)] > h - 2))
                continue;

            int i = horizontal ? y : x;
            int i1 = (y - dy) * w2 + (x - dx);
            int i2 = y * w2 + x;
            int i3 = (y + dy) * w2 + (x + dx);

            if (grid[i1] == fill && grid[i2] == EMPTY && grid[i3] == EMPTY)
                try_fill(i, {i2, i3});
            else if (grid[i1] == EMPTY && grid[i2] == fill && grid[i3] == EMPTY)
                try_fill(i, {i1, i3});
            else if (grid[i1] == EMPTY && grid[i2] == EMPTY && grid[i3] == fill)
                try_fill(i, {i1, i2});
            else if (grid[i1] == EMPTY && grid[i2] == EMPTY && grid[i3] == EMPTY)
                try_fill(i, {i1, i2, i3});
        }
    }
    return ret;
}

int State::solver_check_all_near_complete(Scratch &scratch) {
    int ret = 0;
    ret += solver_check_near_complete(scratch.ones_rows,  true,  scratch.zeros_rows, scratch.zeros_cols, N_ZERO);
    ret += solver_check_near_complete(scratch.ones_cols,  false, scratch.zeros_rows, scratch.zeros_cols, N_ZERO);
    ret += solver_check_near_complete(scratch.zeros_rows, true,  scratch.ones_rows,  scratch.ones_cols,  N_ONE);
    ret += solver_check_near_complete(scratch.zeros_cols, false, scratch.ones_rows,  scratch.ones_cols,  N_ONE);
    return ret;
}

int State::validate_rows(bool horizontal, char check, int *errors) const {
    int dx = horizontal ? 1 : 0, dy = 1 - dx;
    int sx = dx, sy = dy;
    int ex = w2 - dx, ey = h2 - dy;
    int ret = 0;

    int err1 = horizontal ? FE_HOR_ROW_LEFT  : FE_VER_ROW_TOP;
    int err2 = horizontal ? FE_HOR_ROW_MID   : FE_VER_ROW_MID;
    int err3 = horizontal ? FE_HOR_ROW_RIGHT : FE_VER_ROW_BOTTOM;

    for (int y = sy; y < ey; ++y) {
        for (int x = sx; x < ex; ++x) {
            int i1 = (y - dy) * w2 + (x - dx);
            int i2 = y * w2 + x;
            int i3 = (y + dy) * w2 + (x + dx);

            if (grid[i1] == check && grid[i2] == check && grid[i3] == check) {
                ++ret;
                if (errors) {
                    errors[i1] |= err1;
                    errors[i2] |= err2;
                    errors[i3] |= err3;
                }
            }
        }
    }
    return ret;
}

int State::validate_unique(bool horizontal, int *errors) const {
    int rmult = horizontal ? w2 : 1;
    int cmult = horizontal ? 1 : w2;
    int nr = horizontal ? h2 : w2;
    int nc = horizontal ? w2 : h2;
    int err = horizontal ? FE_ROW_MATCH : FE_COL_MATCH;
    int ret = 0;

    for (int r = 0; r < nr; ++r) {
        int nfull = 0;
        for (int c = 0; c < nc; ++c)
            if (grid[r * rmult + c * cmult] != EMPTY)
                ++nfull;
        if (nfull != nc) continue;

        for (int r2 = r + 1; r2 < nr; ++r2) {
            bool match = true;
            for (int c = 0; c < nc; ++c) {
                if (grid[r * rmult + c * cmult] != grid[r2 * rmult + c * cmult])
                    match = false;
            }
            if (match) {
                if (errors) {
                    for (int c = 0; c < nc; ++c) {
                        errors[r * rmult + c * cmult] |= err;
                        errors[r2 * rmult + c * cmult] |= err;
                    }
                }
                ++ret;
            }
        }
    }
    return ret;
}

int State::validate_all_rows(int *errors) const {
    int errcount = 0;
    errcount += validate_rows(true,  N_ONE,  errors);
    errcount += validate_rows(false, N_ONE,  errors);
    errcount += validate_rows(true,  N_ZERO, errors);
    errcount += validate_rows(false, N_ZERO, errors);

    if (unique) {
        errcount += validate_unique(true,  errors);
        errcount += validate_unique(false, errors);
    }
    return errcount ? -1 : 0;
}

int State::validate_counts(const Scratch *scratch, std::uint8_t *errors) const {
    std::optional<Scratch> local;
    if (!scratch) {
        local.emplace(*this);
        scratch = &*local;
    }

    int w = w2 / 2, h = h2 / 2;
    bool below = false, above = false;

    for (int i = 0; i < w2; ++i) {
        auto ui = static_cast<std::size_t>(i);
        if (scratch->ones_cols[ui] < h) below = true;
        if (scratch->zeros_cols[ui] < h) below = true;

        if (scratch->ones_cols[ui] > h) {
            above = true;
            if (errors) errors[2 * h2 + i] = 1;
        } else if (errors) {
            errors[2 * h2 + i] = 0;
        }

        if (scratch->zeros_cols[ui] > h) {
            above = true;
            if (errors) errors[2 * h2 + w2 + i] = 1;
        } else if (errors) {
            errors[2 * h2 + w2 + i] = 0;
        }
    }

    for (int i = 0; i < h2; ++i) {
        auto ui = static_cast<std::size_t>(i);
        if (scratch->ones_rows[ui] < w) below = true;
        if (scratch->zeros_rows[ui] < w) below = true;

        if (scratch->ones_rows[ui] > w) {
            above = true;
            if (errors) errors[i] = 1;
        } else if (errors) {
            errors[i] = 0;
        }

        if (scratch->zeros_rows[ui] > w) {
            above = true;
            if (errors) errors[h2 + i] = 1;
        } else if (errors) {
            errors[h2 + i] = 0;
        }
    }

    return above ? -1 : below ? 1 : 0;
}

int State::solve_game_internal(Scratch &scratch, int diff) {
    int maxdiff = -1;

    while (true) {
        if (solver_check_all_threes(scratch)) {
            if (maxdiff < DIFF_TRIVIAL) maxdiff = DIFF_TRIVIAL;
            continue;
        }
        if (solver_check_all_single_gap(scratch)) {
            if (maxdiff < DIFF_TRIVIAL) maxdiff = DIFF_TRIVIAL;
            continue;
        }
        if (diff < DIFF_EASY) break;

        if (solver_check_all_complete_nums(scratch)) {
            if (maxdiff < DIFF_EASY) maxdiff = DIFF_EASY;
            continue;
        }
        if (unique && solver_check_all_uniques(scratch)) {
            if (maxdiff < DIFF_EASY) maxdiff = DIFF_EASY;
            continue;
        }
        if (diff < DIFF_NORMAL) break;

        if (solver_check_all_near_complete(scratch)) {
            if (maxdiff < DIFF_NORMAL) maxdiff = DIFF_NORMAL;
            continue;
        }
        break;
    }
    return maxdiff;
}

bool State::fill_game(Scratch &scratch, Random rs) {
    int s = w2 * h2;

#ifdef STANDALONE_SOLVER
    if (solver_verbose)
        std::printf("Generator: Attempt to fill grid\n");
#endif

    std::vector<int> spaces(static_cast<std::size_t>(s));
    for (int i = 0; i < s; ++i)
        spaces[static_cast<std::size_t>(i)] = i;
    rs.shuffle(std::span<int>(spaces));

    for (int i : spaces) {
        if (grid[i] != EMPTY) continue;

        if (rs.upto(2)) {
            grid[i] = N_ONE;
            ++scratch.ones_rows[static_cast<std::size_t>(i / w2)];
            ++scratch.ones_cols[static_cast<std::size_t>(i % w2)];
        } else {
            grid[i] = N_ZERO;
            ++scratch.zeros_rows[static_cast<std::size_t>(i / w2)];
            ++scratch.zeros_cols[static_cast<std::size_t>(i % w2)];
        }

        solve_game_internal(scratch, DIFFCOUNT);
    }

    return validate_all_rows(nullptr) == 0 &&
           validate_counts(&scratch, nullptr) == 0;
}

namespace {

void draw_err_rectangle(Drawing dr, int x, int y, int w, int h, int tilesize) {
    int thick = tilesize / 10;
    int margin = tilesize / 20;

    dr.rect(x + margin, y + margin, w - 2 * margin, thick, COL_ERROR);
    dr.rect(x + margin, y + margin, thick, h - 2 * margin, COL_ERROR);
    dr.rect(x + margin, y + h - margin - thick, w - 2 * margin, thick, COL_ERROR);
    dr.rect(x + w - margin - thick, y + margin, thick, h - 2 * margin, COL_ERROR);
}

void draw_tile(Drawing dr, int x, int y, int tilesize, int tile) {
    {
        auto clip = dr.scoped_clip(x, y, tilesize, tilesize);

        dr.rect(x, y, tilesize, tilesize, COL_GRID);

        int val = (tile & FF_ZERO) ? COL_0 : (tile & FF_ONE) ? COL_1 : COL_EMPTY;
        if ((tile & (FF_FLASH1 | FF_FLASH2)) && (val == COL_0 || val == COL_1))
            val += (tile & FF_FLASH1) ? 1 : 2;

        dr.rect(x, y, tilesize - 1, tilesize - 1, val);

        if ((val == COL_0 || val == COL_1) && (tile & FF_IMMUTABLE)) {
            int pad = tilesize / 6;
            int len = tilesize - 2 * pad - 2;
            dr.rect(x + pad, y + pad, len, 1, val + 2);
            dr.rect(x + pad, y + pad, 1, len, val + 2);
            dr.rect(x + pad + 1, y + tilesize - pad - 2, len, 1, val + 1);
            dr.rect(x + tilesize - pad - 2, y + pad + 1, 1, len, val + 1);
        }

        if (tile & (FE_HOR_ROW_LEFT | FE_HOR_ROW_RIGHT)) {
            int left = x, right = x + tilesize - 1;
            if (tile & FE_HOR_ROW_LEFT)  right += tilesize / 2;
            if (tile & FE_HOR_ROW_RIGHT) left -= tilesize / 2;
            draw_err_rectangle(dr, left, y, right - left, tilesize - 1, tilesize);
        }
        if (tile & (FE_VER_ROW_TOP | FE_VER_ROW_BOTTOM)) {
            int top = y, bottom = y + tilesize - 1;
            if (tile & FE_VER_ROW_TOP)    bottom += tilesize / 2;
            if (tile & FE_VER_ROW_BOTTOM) top -= tilesize / 2;
            draw_err_rectangle(dr, x, top, tilesize - 1, bottom - top, tilesize);
        }

        if (tile & FE_COUNT) {
            dr.text(x + tilesize / 2, y + tilesize / 2, FONT_VARIABLE,
                    tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE, COL_ERROR, "!");
        }

        if (tile & FE_ROW_MATCH) {
            dr.rect(x, y + tilesize / 2 - tilesize / 12,
                    tilesize, 2 * (tilesize / 12), COL_ERROR);
        }
        if (tile & FE_COL_MATCH) {
            dr.rect(x + tilesize / 2 - tilesize / 12, y,
                    2 * (tilesize / 12), tilesize, COL_ERROR);
        }

        if (tile & FF_CURSOR) {
            int cw = tilesize / 12;
            dr.rect(x, y, cw, tilesize - 1, COL_CURSOR);
            dr.rect(x, y, tilesize - 1, cw, COL_CURSOR);
            dr.rect(x + tilesize - 1 - cw, y, cw, tilesize - 1, COL_CURSOR);
            dr.rect(x, y + tilesize - 1 - cw, tilesize - 1, cw, COL_CURSOR);
        }
    }
    dr.update(x, y, tilesize, tilesize);
}

} // namespace

class UnrulyGame final : public Game {
public:
    const char *name() const override { return "Unruly"; }
    const char *winhelp_topic() const override { return "games.unruly"; }
    const char *htmlhelp_topic() const override { return "unruly"; }
    int preferred_tilesize() const override { return kDefaultTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    bool wants_statusbar() const override { return false; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(8, 8, false, DIFF_TRIVIAL);
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<std::tuple<int, int, bool, int>, 7> kPresets = {{
            { 8,  8, false, DIFF_TRIVIAL},
            { 8,  8, false, DIFF_EASY},
            { 8,  8, false, DIFF_NORMAL},
            {10, 10, false, DIFF_EASY},
            {10, 10, false, DIFF_NORMAL},
            {14, 14, false, DIFF_EASY},
            {14, 14, false, DIFF_NORMAL},
        }};
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (auto [w2, h2, u, d] : kPresets) {
            std::string title = std::to_string(w2) + "x" + std::to_string(h2) + " " + kDiffNames[d];
            out.push_back({std::move(title), std::make_unique<Params>(w2, h2, u, d)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string tmp(sv);
        const char *p = tmp.c_str();

        params.unique = false;
        params.w2 = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            params.h2 = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        } else {
            params.h2 = params.w2;
        }

        if (*p == 'u') {
            ++p;
            params.unique = true;
        }

        if (*p == 'd') {
            ++p;
            params.diff = DIFFCOUNT + 1;
            if (*p) {
                for (int i = 0; i < DIFFCOUNT; ++i) {
                    if (*p == kDiffChars[i])
                        params.diff = i;
                }
                ++p;
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.w2) + "x" + std::to_string(p.h2);
        if (p.unique) ret.push_back('u');
        if (full) {
            ret.push_back('d');
            ret.push_back(kDiffChars[p.diff]);
        }
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w2),
            ConfigField::integer("Height", p.h2),
            ConfigField::boolean("Unique rows and columns", p.unique),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[2].bval,
            cfg[3].selected);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if ((p.w2 & 1) || (p.h2 & 1))
            return "Width and height must both be even";
        if (p.w2 < 6 || p.h2 < 6)
            return "Width and height must be at least 6";
        if (p.w2 > INT_MAX / p.h2)
            return "Width times height must not be unreasonably large";
        if (p.unique) {
            static constexpr std::array<long, 24> A177790 = {
                1L, 2L, 6L, 14L, 34L, 84L, 208L, 518L, 1296L, 3254L,
                8196L, 20700L, 52404L, 132942L, 337878L, 860142L,
                2192902L, 5598144L, 14308378L, 36610970L, 93770358L,
                240390602L, 616787116L, 1583765724L
            };
            int n = static_cast<int>(A177790.size());
            if (p.w2 < 2 * n && p.h2 > A177790[static_cast<std::size_t>(p.w2 / 2)])
                return "Puzzle is too tall for unique-rows mode";
            if (p.h2 < 2 * n && p.w2 > A177790[static_cast<std::size_t>(p.h2 / 2)])
                return "Puzzle is too long for unique-rows mode";
        }
        if (p.diff < 0 || p.diff >= DIFFCOUNT)
            return "Unknown difficulty rating";
        return nullptr;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int s = p.w2 * p.h2;
        int pos = 0;

        for (char c : desc) {
            if (c >= 'a' && c < 'z')
                pos += 1 + (c - 'a');
            else if (c >= 'A' && c < 'Z')
                pos += 1 + (c - 'A');
            else if (c == 'Z' || c == 'z')
                pos += 25;
            else
                return "Description contains invalid characters";
        }

        if (pos < s + 1) return "Description too short";
        if (pos > s + 1) return "Description too long";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int s = p.w2 * p.h2;
        auto state = std::make_unique<State>(p.w2, p.h2, p.unique);
        int pos = 0;

        for (char c : desc) {
            if (c >= 'a' && c < 'z') {
                pos += (c - 'a');
                if (pos < s) {
                    state->grid[pos] = N_ZERO;
                    (*state->immutable)[static_cast<std::size_t>(pos)] = 1;
                }
                ++pos;
            } else if (c >= 'A' && c < 'Z') {
                pos += (c - 'A');
                if (pos < s) {
                    state->grid[pos] = N_ONE;
                    (*state->immutable)[static_cast<std::size_t>(pos)] = 1;
                }
                ++pos;
            } else if (c == 'Z' || c == 'z') {
                pos += 25;
            } else {
                assert(!"Description contains invalid characters");
            }
        }
        assert(pos == s + 1);
        return state;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
#ifdef STANDALONE_SOLVER
        bool temp_verbose = false;
#endif
        int w2 = params.w2, h2 = params.h2;
        int s = w2 * h2;
        int attempts = 0;
        State state(w2, h2, params.unique);

        while (true) {
            while (true) {
                ++attempts;
                state = State(w2, h2, params.unique);
                Scratch scratch(state);
                if (state.fill_game(scratch, rs))
                    break;
            }

#ifdef STANDALONE_SOLVER
            if (solver_verbose) {
                std::printf("Puzzle generated in %i attempts\n", attempts);
                std::fputs(state.format_state_text().c_str(), stdout);
                temp_verbose = solver_verbose;
                solver_verbose = false;
            }
#else
            (void)attempts;
#endif

            std::vector<int> spaces(static_cast<std::size_t>(s));
            for (int i = 0; i < s; ++i)
                spaces[static_cast<std::size_t>(i)] = i;
            rs.shuffle(std::span<int>(spaces));

            for (int i : spaces) {
                char c = state.grid[i];
                state.grid[i] = EMPTY;

                State solver = state;
                Scratch scratch(state);
                solver.solve_game_internal(scratch, params.diff);

                if (solver.validate_counts(&scratch, nullptr) != 0)
                    state.grid[i] = c;
            }

#ifdef STANDALONE_SOLVER
            if (temp_verbose) {
                solver_verbose = true;
                std::printf("Final puzzle:\n");
                std::fputs(state.format_state_text().c_str(), stdout);
            }
#endif

            if (params.diff > 0) {
                State solver = state;
                Scratch scratch(state);
                solver.solve_game_internal(scratch, params.diff - 1);
                if (solver.validate_counts(&scratch, nullptr) > 0)
                    break;
            } else {
                break;
            }
        }

        std::string ret;
        int run = 0;
        for (int i = 0; i < s + 1; ++i) {
            if (i == s || state.grid[i] == N_ZERO) {
                while (run > 24) {
                    ret.push_back('z');
                    run -= 25;
                }
                ret.push_back(static_cast<char>('a' + run));
                run = 0;
            } else if (state.grid[i] == N_ONE) {
                while (run > 24) {
                    ret.push_back('Z');
                    run -= 25;
                }
                ret.push_back(static_cast<char>('A' + run));
                run = 0;
            } else {
                ++run;
            }
        }
        return ret;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &,
                                     const char *, const char **error) const override {
        State solved = static_cast<const State &>(orig_gs);
        Scratch scratch(solved);

        solved.solve_game_internal(scratch, DIFFCOUNT);

        int result = solved.validate_counts(&scratch, nullptr);
        if (solved.validate_all_rows(nullptr) == -1)
            result = -1;

        if (result == 0) {
            int s = solved.w2 * solved.h2;
            std::string ret;
            ret.reserve(static_cast<std::size_t>(s + 1));
            ret.push_back('S');
            for (int i = 0; i < s; ++i)
                ret.push_back(solved.grid[i] == N_ONE ? '1' : '0');
            return ret;
        }
        *error = (result == 1) ? "No solution found." : "Puzzle is invalid.";
        return std::nullopt;
    }

    std::string text_format(const GameState &gs) const override {
        return static_cast<const State &>(gs).format_state_text();
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cursor = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs,
                                  int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &state = static_cast<const State &>(gs);
        int idx = ui.cy * state.w2 + ui.cx;

        if (ui.cursor && IS_CURSOR_SELECT(button)) {
            if ((*state.immutable)[static_cast<std::size_t>(idx)]) return "";
            switch (state.grid[idx]) {
                case EMPTY:  return button == CURSOR_SELECT ? "Black" : "White";
                case N_ONE:  return button == CURSOR_SELECT ? "White" : "Empty";
                case N_ZERO: return button == CURSOR_SELECT ? "Empty" : "Black";
            }
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int ox, int oy, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        int hx = ui.cx, hy = ui.cy;
        int gx = ds.from_coord(ox), gy = ds.from_coord(oy);
        int w2 = state.w2, h2 = state.h2;
        MoveResult nullret = MoveResult::no_effect();

        button = STRIP_BUTTON_MODIFIERS(button);

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON || button == MIDDLE_BUTTON) {
            if (ox >= ds.tilesize / 2 && gx < w2 && oy >= ds.tilesize / 2 && gy < h2) {
                hx = gx;
                hy = gy;
                if (ui.cursor) {
                    ui.cursor = false;
                    nullret = MoveResult::ui_update();
                }
            } else {
                return MoveResult::unused();
            }
        }

        if (IS_CURSOR_MOVE(button)) {
            return move_result_from_c(
                move_cursor(button, &ui.cx, &ui.cy, w2, h2, false, &ui.cursor));
        }

        if ((ui.cursor && (button == CURSOR_SELECT || button == CURSOR_SELECT2 ||
                           button == '\b' || button == '0' || button == '1' ||
                           button == '2')) ||
            button == LEFT_BUTTON || button == RIGHT_BUTTON || button == MIDDLE_BUTTON) {
            int idx = hy * w2 + hx;
            if ((*state.immutable)[static_cast<std::size_t>(idx)])
                return nullret;

            char c = '-';
            char cur = state.grid[idx];

            if (button == '0' || button == '2')
                c = '0';
            else if (button == '1')
                c = '1';
            else if (button == MIDDLE_BUTTON)
                c = '-';
            else if (button == CURSOR_SELECT2 || button == RIGHT_BUTTON)
                c = (cur == EMPTY ? '0' : cur == N_ZERO ? '1' : '-');
            else if (button == CURSOR_SELECT || button == LEFT_BUTTON)
                c = (cur == EMPTY ? '1' : cur == N_ONE ? '0' : '-');

            if (cur == (c == '0' ? N_ZERO : c == '1' ? N_ONE : EMPTY))
                return nullret;

            return MoveResult::move("P" + std::string(1, c) + "," +
                                    std::to_string(hx) + "," + std::to_string(hy));
        }

        return MoveResult::unused();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move_sv) const override {
        const auto &state = static_cast<const State &>(gs);
        int w2 = state.w2, h2 = state.h2;
        int s = w2 * h2;
        if (move_sv.empty()) return nullptr;

        if (move_sv[0] == 'S') {
            auto ret = std::make_unique<State>(state);
            if (static_cast<int>(move_sv.size()) < 1 + s)
                return nullptr;
            for (int i = 0; i < s; ++i) {
                char ch = move_sv[static_cast<std::size_t>(1 + i)];
                if (ch != '1' && ch != '0')
                    return nullptr;
                ret->grid[i] = (ch == '1' ? N_ONE : N_ZERO);
            }
            ret->completed = ret->cheated = true;
            return ret;
        }

        std::string mstr(move_sv);
        char c = 0;
        int x = 0, y = 0;
        if (mstr[0] == 'P' &&
            std::sscanf(mstr.c_str() + 1, "%c,%d,%d", &c, &x, &y) == 3 &&
            x >= 0 && x < w2 && y >= 0 && y < h2 &&
            (c == '-' || c == '0' || c == '1')) {
            int i = y * w2 + x;
            if ((*state.immutable)[static_cast<std::size_t>(i)])
                return nullptr;

            auto ret = std::make_unique<State>(state);
            ret->grid[i] = (c == '1' ? N_ONE : c == '0' ? N_ZERO : EMPTY);
            if (!ret->completed &&
                ret->validate_counts(nullptr, nullptr) == 0 &&
                ret->validate_all_rows(nullptr) == 0) {
                ret->completed = true;
            }
            return ret;
        }

        return nullptr;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        x = tilesize * (p.w2 + 1);
        y = tilesize * (p.h2 + 1);
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::array<float, 3 * NCOLOURS> flat{};
        frontend_default_colour(fe, &flat[COL_BACKGROUND * 3]);

        for (int i = 0; i < 3; ++i) {
            flat[COL_1 * 3 + i] = 0.2f;
            flat[COL_1_HIGHLIGHT * 3 + i] = 0.4f;
            flat[COL_1_LOWLIGHT * 3 + i] = 0.0f;
            flat[COL_0 * 3 + i] = 0.95f;
            flat[COL_0_HIGHLIGHT * 3 + i] = 1.0f;
            flat[COL_0_LOWLIGHT * 3 + i] = 0.9f;
            flat[COL_EMPTY * 3 + i] = 0.5f;
            flat[COL_GRID * 3 + i] = 0.3f;
        }
        game_mkhighlight_specific(fe, flat.data(), COL_0, COL_0_HIGHLIGHT, COL_0_LOWLIGHT);
        game_mkhighlight_specific(fe, flat.data(), COL_1, COL_1_HIGHLIGHT, COL_1_LOWLIGHT);

        flat[COL_ERROR * 3 + 0] = 1.0f;
        flat[COL_ERROR * 3 + 1] = 0.0f;
        flat[COL_ERROR * 3 + 2] = 0.0f;

        flat[COL_CURSOR * 3 + 0] = 0.0f;
        flat[COL_CURSOR * 3 + 1] = 0.7f;
        flat[COL_CURSOR * 3 + 2] = 0.0f;

        std::vector<RGB> ret(NCOLOURS);
        for (int i = 0; i < NCOLOURS; ++i)
            ret[static_cast<std::size_t>(i)] = {flat[i * 3], flat[i * 3 + 1], flat[i * 3 + 2]};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int s = st.w2 * st.h2;
        auto ds = std::make_unique<DrawState>();
        ds->w2 = st.w2;
        ds->h2 = st.h2;
        ds->gridfs.assign(static_cast<std::size_t>(s), 0);
        ds->rowfs.assign(static_cast<std::size_t>(2 * (st.w2 + st.h2)), 0);
        ds->grid.assign(static_cast<std::size_t>(s), -1);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &gs,
                int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(gs);
        const auto &ui = *static_cast<const UI *>(gui);

        int w2 = state.w2, h2 = state.h2;
        int ts = ds.tilesize;

        if (!ds.started) {
            dr.rect(ds.coord(0) - ts / 10, ds.coord(0) - ts / 10,
                    ts * w2 + 2 * (ts / 10) - 1,
                    ts * h2 + 2 * (ts / 10) - 1, COL_GRID);
            dr.update(0, 0, ts * (w2 + 1), ts * (h2 + 1));
            ds.started = true;
        }

        int flash = 0;
        if (flashtime > 0.0f)
            flash = (static_cast<int>(flashtime / kFlashFrame) == 1) ? FF_FLASH2 : FF_FLASH1;

        std::fill(ds.gridfs.begin(), ds.gridfs.end(), 0);
        state.validate_all_rows(ds.gridfs.data());
        std::fill(ds.rowfs.begin(), ds.rowfs.end(), 0);
        state.validate_counts(nullptr, ds.rowfs.data());

        for (int y = 0; y < h2; ++y) {
            for (int x = 0; x < w2; ++x) {
                int i = y * w2 + x;
                auto ui_idx = static_cast<std::size_t>(i);
                int tile = ds.gridfs[ui_idx];

                if (state.grid[i] == N_ONE) {
                    tile |= FF_ONE;
                    if (ds.rowfs[static_cast<std::size_t>(y)] ||
                        ds.rowfs[static_cast<std::size_t>(2 * h2 + x)])
                        tile |= FE_COUNT;
                } else if (state.grid[i] == N_ZERO) {
                    tile |= FF_ZERO;
                    if (ds.rowfs[static_cast<std::size_t>(h2 + y)] ||
                        ds.rowfs[static_cast<std::size_t>(2 * h2 + w2 + x)])
                        tile |= FE_COUNT;
                }

                tile |= flash;
                if ((*state.immutable)[ui_idx]) tile |= FF_IMMUTABLE;
                if (ui.cursor && ui.cx == x && ui.cy == y) tile |= FF_CURSOR;

                if (ds.grid[ui_idx] != tile) {
                    ds.grid[ui_idx] = tile;
                    draw_tile(dr, ds.coord(x), ds.coord(y), ts, tile);
                }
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
        if (ui.cursor) {
            *x = ds.coord(ui.cx);
            *y = ds.coord(ui.cy);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *gui,
                    float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 700, gui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int ink = dr.print_mono_colour( 0);

        for (int y = 0; y < state.h2; ++y) {
            for (int x = 0; x < state.w2; ++x) {
                int tx = x * tilesize + tilesize / 2;
                int ty = y * tilesize + tilesize / 2;
                std::array<int, 8> coords = {
                    tx,            ty - 1,
                    tx + tilesize, ty - 1,
                    tx + tilesize, ty + tilesize - 1,
                    tx,            ty + tilesize - 1
                };
                dr.polygon(coords, -1, ink);

                char cell = state.grid[y * state.w2 + x];
                if (cell == N_ONE)
                    dr.rect(tx, ty, tilesize, tilesize, ink);
                else if (cell == N_ZERO)
                    dr.circle(tx + tilesize / 2, ty + tilesize / 2, tilesize / 12, ink, ink);
            }
        }
    }
};

} // namespace puzzles::unruly_game

PUZZLES_REGISTER_GAME(unruly, puzzles::unruly_game::UnrulyGame)

#ifdef STANDALONE_SOLVER

static const char *quis = nullptr;

static void usage_exit(const char *msg) {
    if (msg)
        std::fprintf(stderr, "%s: %s\n", quis, msg);
    std::fprintf(stderr,
                 "Usage: %s [-v] [--seed SEED] <params> | [game_id [game_id ...]]\n",
                 quis);
    std::exit(1);
}

int main(int argc, char *argv[]) {
    using namespace puzzles::unruly_game;
    UnrulyGame game;
    std::time_t seed = std::time(nullptr);
    std::unique_ptr<puzzles::GameParams> params;
    char *id = nullptr, *desc = nullptr;

    quis = argv[0];

    while (--argc > 0) {
        char *p = *++argv;
        if (std::string_view(p) == "--seed") {
            if (argc == 0) usage_exit("--seed needs an argument");
            seed = static_cast<std::time_t>(std::atoi(*++argv));
            --argc;
        } else if (std::string_view(p) == "-v") {
            solver_verbose = true;
        } else if (*p == '-') {
            usage_exit("unrecognised option");
        } else {
            id = p;
        }
    }

    if (id) {
        desc = std::strchr(id, ':');
        if (desc) *desc++ = '\0';

        params = game.default_params();
        game.decode_params(*params, id);
        if (const char *err = game.validate_params(*params, true)) {
            std::fprintf(stderr, "Parameters are invalid\n");
            std::fprintf(stderr, "%s: %s", quis, err);
            return 1;
        }
    }

    if (!desc) {
        puzzles::RandomState rs(reinterpret_cast<const char *>(&seed), sizeof(std::time_t));
        if (!params) params = game.default_params();
        std::printf("Generating puzzle with parameters %s\n",
                    game.encode_params(*params, true).c_str());
        std::optional<std::string> aux;
        std::string desc_gen = game.new_desc(*params, puzzles::Random(rs), aux, false);

        if (!solver_verbose) {
            auto st = game.new_game(nullptr, *params, desc_gen);
            std::fputs(game.text_format(*st).c_str(), stdout);
        }
        std::printf("Game ID: %s\n", desc_gen.c_str());
    } else {
        if (const char *err = game.validate_desc(*params, desc)) {
            std::fprintf(stderr, "Description is invalid\n");
            std::fprintf(stderr, "%s", err);
            return 1;
        }

        auto gs = game.new_game(nullptr, *params, desc);
        auto &input = *static_cast<State *>(gs.get());
        Scratch scratch(input);

        int maxdiff = input.solve_game_internal(scratch, DIFFCOUNT);
        int errcode = input.validate_counts(&scratch, nullptr);
        if (input.validate_all_rows(nullptr) == -1)
            errcode = -1;

        if (errcode != -1) {
            std::fputs(game.text_format(input).c_str(), stdout);
            if (maxdiff < 0)
                std::printf("Difficulty: already solved!\n");
            else
                std::printf("Difficulty: %s\n", kDiffNames[maxdiff]);
        }

        if (errcode == 1)
            std::printf("No solution found.\n");
        else if (errcode == -1)
            std::printf("Puzzle is invalid.\n");
    }

    return 0;
}

#endif
