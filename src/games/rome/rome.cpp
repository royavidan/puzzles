/*
 * rome.cpp: Implementation of Nikoli's Rome puzzles.
 * (C) 2014 Lennard Sprong
 * Created for Simon Tatham's Portable Puzzle Collection
 * See LICENCE for licence details
 *
 * Objective of the game: Fill every square with an arrow pointing
 * up, down, left or right, with the following rules:
 * 1. Every outlined area contains different arrows.
 * 2. Following the arrows must lead to one of the circled goals.
 */

#include "puzzles/dsf.hpp"
#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <numeric>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::rome_game {

enum Colour {
    COL_BACKGROUND,
    COL_HIGHLIGHT,
    COL_LOWLIGHT,
    COL_BORDER,
    COL_ARROW_FIXED,
    COL_ARROW_GUESS,
    COL_ARROW_ERROR,
    COL_ARROW_PENCIL,
    COL_ARROW_ENTRY,
    COL_ERRORBG,
    COL_GOALBG,
    COL_GOAL,
    NCOLOURS
};

enum Difficulty {
    DIFF_EASY,
    DIFF_NORMAL,
    DIFF_TRICKY,
    DIFFCOUNT
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {"Easy", "Normal", "Tricky"};
constexpr std::array<char, DIFFCOUNT> kDiffChars = {'e', 'n', 't'};
constexpr const char *kDiffConfig = ":Easy:Normal:Tricky";

constexpr int EMPTY = 0;

constexpr int FM_FIXED     = 0x0001;
constexpr int FM_GOAL      = 0x0002;
constexpr int FM_UP        = 0x0004;
constexpr int FM_DOWN      = 0x0008;
constexpr int FM_LEFT      = 0x0010;
constexpr int FM_RIGHT     = 0x0020;

constexpr int FE_BOUNDS    = 0x0040; // Points outside the grid
constexpr int FE_DOUBLE    = 0x0080; // Duplicate arrow in an outlined area
constexpr int FE_LOOP      = 0x0100; // Is part of a loop
constexpr int FE_LOOPSTART = 0x0200; // Stops loop highlighting from spinning indefinitely

constexpr int FD_CURSOR    = 0x0400; // Cursor moving
constexpr int FD_PLACE     = 0x0800; // Cursor before placing arrow
constexpr int FD_PENCIL    = 0x1000; // Cursor before placing mark
constexpr int FD_TOGOAL    = 0x2000; // Leads to a goal
constexpr int FD_ENTRY     = 0x4000; // Holding down the mouse button

constexpr int FM_ARROWMASK = FM_UP | FM_DOWN | FM_LEFT | FM_RIGHT;
constexpr int FE_MASK      = FE_LOOP | FE_LOOPSTART | FE_BOUNDS | FE_DOUBLE;
constexpr int FD_KBMASK    = FD_CURSOR | FD_PLACE | FD_PENCIL;

constexpr int kPreferredTileSize = 40;
constexpr int kGridExtra = 1;
constexpr float kSideSize = 0.6f;
constexpr float kFlashTime = 0.7f;
constexpr float kFlashFrame = 0.1f;
constexpr int kPrintSquareSize = 900;

enum ValidateStatus { STATUS_COMPLETE, STATUS_INCOMPLETE, STATUS_INVALID };
enum DescError { VALID, INVALID_WALLS, INVALID_CLUES, INVALID_REGIONS, INVALID_GOALS };
enum KeyMode { KEYMODE_OFF, KEYMODE_MOVE, KEYMODE_PLACE, KEYMODE_PENCIL };
enum MouseMode { MOUSEMODE_OFF, MOUSEMODE_PLACE, MOUSEMODE_PENCIL };

struct Params : Cloneable<Params, GameParams> {
    int w = 6;
    int h = 6;
    int diff = DIFF_EASY;

    Params() = default;
    Params(int w_, int h_, int diff_) : w(w_), h(h_), diff(diff_) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    mutable DisjointSet dsf;
    Grid2D<int> grid;
    Grid2D<int> marks;
    bool completed = false;
    bool cheated = false;

    State(int w_, int h_)
        : w(w_), h(h_),
          dsf(w_ * h_, DisjointSet::Mode::TrackMin),
          grid(w_, h_, EMPTY),
          marks(w_, h_, EMPTY) {}
};

struct UI : GameUI {
    int hx = 0;
    int hy = 0;
    int kmode = KEYMODE_OFF;
    int mmode = MOUSEMODE_OFF;
    int mdir = EMPTY;
    bool sloops = false;
    bool sgoals = true;
};

struct DrawState : GameDrawState {
    bool redraw = true;
    int tilesize = 0;
    int oldflash = -1;
    Grid2D<int> oldgrid;
    Grid2D<int> oldpencil;

    int from_coord(int c) const noexcept {
        return (c - (tilesize / 2)) / tilesize;
    }
};

namespace {

struct PresetSpec {
    int w, h, diff;
};

constexpr int kDefaultPreset = 3;
constexpr std::array<PresetSpec, 12> kPresets = {{
    { 4,  4, DIFF_EASY},
    { 4,  4, DIFF_NORMAL},
    { 4,  4, DIFF_TRICKY},
    { 6,  6, DIFF_EASY},
    { 6,  6, DIFF_NORMAL},
    { 6,  6, DIFF_TRICKY},
    { 8,  8, DIFF_EASY},
    { 8,  8, DIFF_NORMAL},
    { 8,  8, DIFF_TRICKY},
    {10, 10, DIFF_EASY},
    {10, 10, DIFF_NORMAL},
    {10, 10, DIFF_TRICKY},
}};

ValidateStatus rome_validate_game(State &state, bool fullerrors,
                                  DisjointSet *ext_dsf = nullptr,
                                  std::vector<int> *ext_sets = nullptr) {
    int w = state.w;
    int h = state.h;
    int n = w * h;
    ValidateStatus ret = STATUS_COMPLETE;

    for (int i = 0; i < n; ++i)
        state.grid[i] &= ~(FE_MASK | FD_TOGOAL);

    std::unique_ptr<DisjointSet> owned_dsf;
    DisjointSet *dsf = ext_dsf;
    if (!dsf) {
        owned_dsf = std::make_unique<DisjointSet>(n, DisjointSet::Mode::TrackMin);
        dsf = owned_dsf.get();
    }
    dsf->reinit();

    std::vector<int> owned_sets;
    std::vector<int> *sets = ext_sets;
    if (!sets) {
        owned_sets.assign(static_cast<std::size_t>(n), EMPTY);
        sets = &owned_sets;
    } else {
        std::fill(sets->begin(), sets->end(), EMPTY);
    }
    std::vector<int> seterrs(static_cast<std::size_t>(n), EMPTY);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i = y * w + x;
            if (state.grid[i] & FM_UP) {
                if (y == 0)
                    state.grid[i] |= FE_BOUNDS;
                else if (dsf->canonify(i) == dsf->canonify(i - w))
                    state.grid[i] |= FE_LOOPSTART;
                else
                    dsf->merge(i, i - w);
            }
            if (state.grid[i] & FM_DOWN) {
                if (y == h - 1)
                    state.grid[i] |= FE_BOUNDS;
                else if (dsf->canonify(i) == dsf->canonify(i + w))
                    state.grid[i] |= FE_LOOPSTART;
                else
                    dsf->merge(i, i + w);
            }
            if (state.grid[i] & FM_LEFT) {
                if (x == 0)
                    state.grid[i] |= FE_BOUNDS;
                else if (dsf->canonify(i) == dsf->canonify(i - 1))
                    state.grid[i] |= FE_LOOPSTART;
                else
                    dsf->merge(i, i - 1);
            }
            if (state.grid[i] & FM_RIGHT) {
                if (x == w - 1)
                    state.grid[i] |= FE_BOUNDS;
                else if (dsf->canonify(i) == dsf->canonify(i + 1))
                    state.grid[i] |= FE_LOOPSTART;
                else
                    dsf->merge(i, i + 1);
            }
        }
    }

    if (fullerrors) {
        for (int i = 0; i < n; ++i) {
            if (state.grid[i] & FE_LOOPSTART) {
                int x = i % w;
                int y = i / w;
                do {
                    state.grid(x, y) |= FE_LOOP;
                    if (state.grid(x, y) & FM_UP)
                        --y;
                    else if (state.grid(x, y) & FM_DOWN)
                        ++y;
                    else if (state.grid(x, y) & FM_LEFT)
                        --x;
                    else if (state.grid(x, y) & FM_RIGHT)
                        ++x;
                } while (!(state.grid(x, y) & FE_LOOPSTART));
            }
        }
    }

    for (int i = 0; i < n; ++i) {
        if (state.grid[i] == EMPTY)
            continue;
        int c = state.dsf.canonify(i);
        if ((state.grid[i] & FM_ARROWMASK) & (*sets)[static_cast<std::size_t>(c)])
            seterrs[static_cast<std::size_t>(c)] |= state.grid[i] & FM_ARROWMASK;
        else
            (*sets)[static_cast<std::size_t>(c)] |= state.grid[i] & FM_ARROWMASK;
    }

    for (int i = 0; i < n; ++i) {
        int c = state.dsf.canonify(i);
        if (state.grid[i] & FM_ARROWMASK & seterrs[static_cast<std::size_t>(c)])
            state.grid[i] |= FE_DOUBLE;
    }

    if (fullerrors) {
        for (int i = 0; i < n; ++i) {
            if (state.grid[i] & FM_GOAL) {
                int c = dsf->minimal(i);
                for (int x = c; x < n; ++x) {
                    if (c == dsf->minimal(x))
                        state.grid[x] |= FD_TOGOAL;
                }
            }
        }
    }

    for (int i = 0; i < n; ++i) {
        if (state.grid[i] & FE_MASK)
            return STATUS_INVALID;
        if (state.grid[i] == EMPTY)
            ret = STATUS_INCOMPLETE;
    }
    return ret;
}

DescError rome_read_desc(const Params &params, std::string_view desc,
                         std::unique_ptr<State> &retstate) {
    int w = params.w;
    int h = params.h;
    DescError valid = VALID;
    auto state = std::make_unique<State>(w, h);
    int hs = (w - 1) * h;
    int ws = hs + w * (h - 1);
    std::vector<bool> walls(static_cast<std::size_t>(ws), false);

    std::string dstr(desc);
    const char *p = dstr.c_str();
    int erun = 0, wrun = 0;
    for (int i = 0; i < ws; ++i) {
        if (erun == 0 && wrun == 0) {
            if (std::isdigit(static_cast<unsigned char>(*p))) {
                wrun = std::atoi(p);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
            } else if (*p >= 'a' && *p <= 'y') {
                erun = *p - 'a' + 1;
                wrun = 1;
                ++p;
            } else if (*p == 'z') {
                erun = 'z' - 'a' + 1;
                ++p;
            } else {
                valid = INVALID_WALLS;
            }
        }
        if (erun > 0) {
            walls[static_cast<std::size_t>(i)] = false;
            --erun;
        } else if (erun == 0 && wrun > 0) {
            walls[static_cast<std::size_t>(i)] = true;
            --wrun;
        }
    }

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w - 1; ++x) {
            int i = y * (w - 1) + x;
            if (!walls[static_cast<std::size_t>(i)])
                state->dsf.merge(y * w + x, y * w + x + 1);
        }
    }

    for (int y = 0; y < h - 1; ++y) {
        for (int x = 0; x < w; ++x) {
            int i = hs + y * w + x;
            if (!walls[static_cast<std::size_t>(i)])
                state->dsf.merge(y * w + x, (y + 1) * w + x);
        }
    }

    if (*p) ++p;
    erun = 0;
    for (int i = 0; i < w * h; ++i) {
        char c = 0;
        if (erun == 0) {
            if (*p) c = *p++;
            if (c >= 'a' && c <= 'z')
                erun = c - 'a' + 1;
        }

        if (erun > 0) {
            c = 'S';
            --erun;
        }

        switch (c) {
            case 'S':
                break;
            case 'U':
                state->grid[i] = FM_UP | FM_FIXED;
                break;
            case 'D':
                state->grid[i] = FM_DOWN | FM_FIXED;
                break;
            case 'L':
                state->grid[i] = FM_LEFT | FM_FIXED;
                break;
            case 'R':
                state->grid[i] = FM_RIGHT | FM_FIXED;
                break;
            case 'X':
                state->grid[i] = FM_GOAL | FM_FIXED;
                break;
            default:
                valid = INVALID_CLUES;
                break;
        }
    }

    retstate = std::move(state);
    return valid;
}

/* ****** *
 * Solver *
 * ****** */

int rome_solver_single(State &state) {
    int ret = 0;
    int s = state.w * state.h;
    for (int i = 0; i < s; ++i) {
        if (state.grid[i] != EMPTY)
            continue;
        if (state.marks[i] == FM_UP) {
            state.grid[i] = FM_UP;
            ++ret;
        }
        if (state.marks[i] == FM_DOWN) {
            state.grid[i] = FM_DOWN;
            ++ret;
        }
        if (state.marks[i] == FM_LEFT) {
            state.grid[i] = FM_LEFT;
            ++ret;
        }
        if (state.marks[i] == FM_RIGHT) {
            state.grid[i] = FM_RIGHT;
            ++ret;
        }
    }
    return ret;
}

int rome_solver_doubles(State &state, const std::vector<int> &sets) {
    int ret = 0;
    int s = state.w * state.h;
    for (int i = 0; i < s; ++i) {
        int prev = state.marks[i];
        state.marks[i] &= ~sets[static_cast<std::size_t>(state.dsf.canonify(i))];
        if (prev != state.marks[i])
            ++ret;
    }
    return ret;
}

int rome_solver_loops(State &state, DisjointSet &dsf) {
    int w = state.w;
    int h = state.h;
    int ret = 0;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i = y * w + x;
            if ((state.marks[i] & FM_UP) && dsf.canonify(i) == dsf.canonify(i - w)) {
                state.marks[i] &= ~FM_UP;
                ++ret;
            }
            if ((state.marks[i] & FM_DOWN) && dsf.canonify(i) == dsf.canonify(i + w)) {
                state.marks[i] &= ~FM_DOWN;
                ++ret;
            }
            if ((state.marks[i] & FM_LEFT) && dsf.canonify(i) == dsf.canonify(i - 1)) {
                state.marks[i] &= ~FM_LEFT;
                ++ret;
            }
            if ((state.marks[i] & FM_RIGHT) && dsf.canonify(i) == dsf.canonify(i + 1)) {
                state.marks[i] &= ~FM_RIGHT;
                ++ret;
            }
        }
    }
    return ret;
}

int rome_find4_position(State &state) {
    int ret = 0;
    int s = state.w * state.h;
    std::vector<int> singles(static_cast<std::size_t>(s), EMPTY);
    std::vector<int> doubles(static_cast<std::size_t>(s), EMPTY);

    for (int i = 0; i < s; ++i) {
        if (state.dsf.component_size(i) != 4)
            continue;
        std::size_t c = static_cast<std::size_t>(state.dsf.canonify(i));
        doubles[c] |= state.marks[i] & singles[c];
        singles[c] |= state.marks[i];
    }

    for (int i = 0; i < s; ++i) {
        if (state.dsf.component_size(i) != 4)
            continue;
        std::size_t c = static_cast<std::size_t>(state.dsf.canonify(i));
        int prev = state.marks[i];
        if (state.marks[i] & (singles[c] ^ doubles[c]))
            state.marks[i] &= singles[c] ^ doubles[c];
        if (prev != state.marks[i])
            ++ret;
    }

    return ret;
}

int rome_naked_pairs(State &state) {
    int ret = 0;
    int s = state.w * state.h;

    for (int i = 0; i < s; ++i) {
        if (state.dsf.component_size(i) < 3)
            continue;

        int poss = ((state.marks[i] & FM_UP) / FM_UP) +
                   ((state.marks[i] & FM_DOWN) / FM_DOWN) +
                   ((state.marks[i] & FM_LEFT) / FM_LEFT) +
                   ((state.marks[i] & FM_RIGHT) / FM_RIGHT);

        if (poss == 2) {
            int c = state.dsf.canonify(i);
            for (int j = i + 1; j < s; ++j) {
                if (state.marks[j] != state.marks[i] || c != state.dsf.canonify(j))
                    continue;
                for (int k = c; k < s; ++k) {
                    if (k == i || k == j || c != state.dsf.canonify(k))
                        continue;
                    int prev = state.marks[k];
                    state.marks[k] &= ~state.marks[i];
                    if (state.marks[k] != prev)
                        ++ret;
                }
            }
        }
    }

    return ret;
}

int rome_solver_expand(State &state, DisjointSet &dsf) {
    int w = state.w;
    int h = state.h;
    int dir = EMPTY;
    int idx = -1;

    for (int i = 0; i < w * h; ++i) {
        if (state.grid[i] & FM_GOAL) {
            int c = dsf.canonify(i);
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    int i1 = y * w + x;
                    if (x < w - 1 && dsf.canonify(i1 + 1) == c && (state.marks[i1] & FM_RIGHT)) {
                        if (dir != EMPTY) return 0;
                        dir = FM_RIGHT;
                        idx = i1;
                    }
                    if (x > 0 && dsf.canonify(i1 - 1) == c && (state.marks[i1] & FM_LEFT)) {
                        if (dir != EMPTY) return 0;
                        dir = FM_LEFT;
                        idx = i1;
                    }
                    if (y < h - 1 && dsf.canonify(i1 + w) == c && (state.marks[i1] & FM_DOWN)) {
                        if (dir != EMPTY) return 0;
                        dir = FM_DOWN;
                        idx = i1;
                    }
                    if (y > 0 && dsf.canonify(i1 - w) == c && (state.marks[i1] & FM_UP)) {
                        if (dir != EMPTY) return 0;
                        dir = FM_UP;
                        idx = i1;
                    }
                }
            }
        }
    }

    if (dir != EMPTY) {
        state.marks[idx] = dir;
        return 1;
    }
    return 0;
}

int rome_solver_opposites(State &state) {
    int ret = 0;
    int w = state.w;
    int h = state.h;

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i1 = y * w + x;
            if (state.marks[i1] == (FM_UP | FM_DOWN)) {
                int c = state.dsf.canonify(i1);
                int i2 = (y - 1) * w + x;
                if ((state.marks[i2] & FM_DOWN) && state.dsf.canonify(i2) == c) {
                    state.marks[i2] &= ~FM_DOWN;
                    ++ret;
                }
                i2 = (y + 1) * w + x;
                if ((state.marks[i2] & FM_UP) && state.dsf.canonify(i2) == c) {
                    state.marks[i2] &= ~FM_UP;
                    ++ret;
                }
            }
            if (state.marks[i1] == (FM_LEFT | FM_RIGHT)) {
                int c = state.dsf.canonify(i1);
                int i2 = y * w + x - 1;
                if ((state.marks[i2] & FM_RIGHT) && state.dsf.canonify(i2) == c) {
                    state.marks[i2] &= ~FM_RIGHT;
                    ++ret;
                }
                i2 = y * w + x + 1;
                if ((state.marks[i2] & FM_LEFT) && state.dsf.canonify(i2) == c) {
                    state.marks[i2] &= ~FM_LEFT;
                    ++ret;
                }
            }
        }
    }

    return ret;
}

ValidateStatus rome_solve(State &state, int maxdiff) {
    int w = state.w;
    int h = state.h;
    int n = w * h;
    ValidateStatus status = STATUS_INCOMPLETE;

    DisjointSet dsf(n, DisjointSet::Mode::TrackMin);
    std::vector<int> sets(static_cast<std::size_t>(n), EMPTY);

    for (int i = 0; i < n; ++i) {
        if (state.grid[i] == EMPTY)
            state.marks[i] = FM_ARROWMASK;
        else
            state.marks[i] = state.grid[i] & FM_ARROWMASK;
    }

    for (int i = 0; i < w; ++i) {
        state.marks[i] &= ~FM_UP;
        state.marks[(h - 1) * w + i] &= ~FM_DOWN;
    }
    for (int i = 0; i < h; ++i) {
        state.marks[i * w] &= ~FM_LEFT;
        state.marks[i * w + (w - 1)] &= ~FM_RIGHT;
    }

    while (true) {
        status = rome_validate_game(state, false, &dsf, &sets);
        if (status != STATUS_INCOMPLETE)
            break;

        if (rome_solver_single(state)) continue;
        if (rome_solver_doubles(state, sets)) continue;
        if (rome_solver_loops(state, dsf)) continue;

        if (maxdiff < DIFF_NORMAL) break;

        if (rome_find4_position(state)) continue;
        if (rome_naked_pairs(state)) continue;
        if (rome_solver_expand(state, dsf)) continue;

        if (maxdiff < DIFF_TRICKY) break;

        if (rome_solver_opposites(state)) continue;

        break;
    }

    return status;
}

/* ********* *
 * Generator *
 * ********* */

void rome_join_arrows(const State &state, DisjointSet &arrdsf, std::vector<int> &suggest) {
    int w = state.w;
    int h = state.h;

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w - 1; ++x) {
            int i1 = y * w + x;
            int i2 = i1 + 1;
            if ((state.grid[i1] & FM_ARROWMASK) == (state.grid[i2] & FM_ARROWMASK))
                arrdsf.merge(i1, i2);
        }
    }

    for (int y = 0; y < h - 1; ++y) {
        for (int x = 0; x < w; ++x) {
            int i1 = y * w + x;
            int i2 = i1 + w;
            if ((state.grid[i1] & FM_ARROWMASK) == (state.grid[i2] & FM_ARROWMASK))
                arrdsf.merge(i1, i2);
        }
    }

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i1 = y * w + x;
            std::size_t s1 = static_cast<std::size_t>(i1);
            if (x < w - 1 && arrdsf.component_size(i1 + 1) >= 3)
                suggest[s1] |= state.grid[i1 + 1];
            if (x > 0 && arrdsf.component_size(i1 - 1) >= 3)
                suggest[s1] |= state.grid[i1 - 1];
            if (y < h - 1 && arrdsf.component_size(i1 + w) >= 3)
                suggest[s1] |= state.grid[i1 + w];
            if (y > 0 && arrdsf.component_size(i1 - w) >= 3)
                suggest[s1] |= state.grid[i1 - w];
        }
    }
}

bool rome_generate_arrows(State &state, Random rs) {
    int w = state.w;
    int h = state.h;
    int n = w * h;

    std::vector<int> spaces(static_cast<std::size_t>(n));
    DisjointSet arrdsf(n, DisjointSet::Mode::TrackMin);
    std::vector<int> suggest(static_cast<std::size_t>(n), EMPTY);
    std::array<int, 4> arrows = {FM_UP, FM_DOWN, FM_LEFT, FM_RIGHT};

    std::iota(spaces.begin(), spaces.end(), 0);
    state.marks.fill(FM_ARROWMASK);
    rs.shuffle(std::span<int>(spaces));

    for (int j = 0; j < n; ++j) {
        int i = spaces[static_cast<std::size_t>(j)];
        if (state.grid[i] != EMPTY)
            continue;

        if (state.marks[i] == EMPTY) {
            state.grid[i] = FM_GOAL;
            continue;
        }

        rome_join_arrows(state, arrdsf, suggest);

        if (state.marks[i] & ~suggest[static_cast<std::size_t>(i)])
            state.marks[i] &= ~suggest[static_cast<std::size_t>(i)];

        rs.shuffle(std::span<int>(arrows));
        for (int k = 0; k < 4; ++k) {
            if (state.marks[i] & arrows[static_cast<std::size_t>(k)]) {
                state.grid[i] = arrows[static_cast<std::size_t>(k)];
                break;
            }
        }

        rome_solve(state, DIFF_EASY);
    }

    int goals = 0;
    for (int i = 0; i < n; ++i) {
        if (state.grid[i] & FM_GOAL)
            ++goals;
    }

    if (goals > std::max(1, n / 25) || rome_validate_game(state, false) != STATUS_COMPLETE)
        return false;

    return true;
}

bool rome_generate_regions(State &state, Random rs) {
    int w = state.w;
    int h = state.h;
    int n = w * h;
    int ws = (w - 1) * h + w * (h - 1);

    std::vector<int> cells(static_cast<std::size_t>(n));
    std::vector<int> spaces;
    spaces.reserve(static_cast<std::size_t>(ws));

    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w - 1; ++x)
            spaces.push_back(y * w + x);

    for (int y = 0; y < h - 1; ++y)
        for (int x = 0; x < w; ++x)
            spaces.push_back(n + y * w + x);

    for (int i = 0; i < n; ++i) {
        assert(i == state.dsf.canonify(i));
        cells[static_cast<std::size_t>(i)] = state.grid[i];
    }

    rs.shuffle(std::span<int>(spaces));

    for (int i = 0; i < ws; ++i) {
        int sp = spaces[static_cast<std::size_t>(i)];
        int i1 = sp % n;
        int i2 = (sp >= n) ? i1 + w : i1 + 1;

        int c1 = cells[static_cast<std::size_t>(state.dsf.canonify(i1))];
        int c2 = cells[static_cast<std::size_t>(state.dsf.canonify(i2))];

        if (c1 & c2)
            continue;

        int c = c1 | c2;
        if (c & FM_GOAL)
            continue;

        state.dsf.merge(i1, i2);
        cells[static_cast<std::size_t>(state.dsf.canonify(i1))] |= c;
    }

    return true;
}

bool rome_generate_clues(State &state, Random rs, int diff) {
    int s = state.w * state.h;
    std::vector<int> spaces(static_cast<std::size_t>(s));
    std::iota(spaces.begin(), spaces.end(), 0);
    rs.shuffle(std::span<int>(spaces));

    Grid2D<int> grid = state.grid;

    for (int j = 0; j < s; ++j) {
        int i = spaces[static_cast<std::size_t>(j)];
        if (state.grid[i] & FM_GOAL)
            continue;

        state.grid[i] = EMPTY;
        ValidateStatus status = rome_solve(state, diff);
        state.grid = grid;

        if (status == STATUS_COMPLETE) {
            state.grid[i] = EMPTY;
            grid[i] = EMPTY;
        }
    }

    return true;
}

bool rome_generate(State &state, Random rs, int diff) {
    if (!rome_generate_arrows(state, rs))
        return false;
    if (!rome_generate_regions(state, rs))
        return false;
    if (!rome_generate_clues(state, rs, diff))
        return false;

    bool ret = true;
    {
        State solved = state;
        rome_solve(solved, diff);
        if (rome_validate_game(solved, false) != STATUS_COMPLETE)
            ret = false;
    }
    if (ret && diff > 0) {
        State solved = state;
        rome_solve(solved, diff - 1);
        if (rome_validate_game(solved, false) == STATUS_COMPLETE)
            ret = false;
    }

    return ret;
}

/* **************** *
 * Drawing helpers  *
 * **************** */

void rome_draw_line(Drawing dr, double thick, int x1, int y1, int x2, int y2, int color) {
    if (thick <= 1.0)
        dr.line(x1, y1, x2, y2, color);
    else
        dr.thick_line(static_cast<float>(thick),
                      static_cast<float>(x1), static_cast<float>(y1),
                      static_cast<float>(x2), static_cast<float>(y2), color);
}

void rome_draw_arrow(Drawing dr, int tx, int ty, double size, int data, int ink) {
    double thick = (size <= 8.0) ? 1.0 : 2.0;
    int isize = static_cast<int>(size);
    int isd = static_cast<int>(size * kSideSize);
    int color;
    if (ink == -1) {
        color = (data & FD_ENTRY) ? COL_ARROW_ENTRY :
                (data & FM_FIXED) ? COL_ARROW_FIXED :
                (data & FE_DOUBLE) ? COL_ARROW_ERROR : COL_ARROW_GUESS;
    } else {
        color = ink;
    }

    if (data & (FM_UP | FM_DOWN))
        rome_draw_line(dr, thick, tx, ty - isize, tx, ty + isize, color);
    else
        rome_draw_line(dr, thick, tx - isize, ty, tx + isize, ty, color);

    if (data & FM_UP) {
        rome_draw_line(dr, thick, tx, ty - isize, tx - isd, ty, color);
        rome_draw_line(dr, thick, tx, ty - isize, tx + isd, ty, color);
    }
    if (data & FM_LEFT) {
        rome_draw_line(dr, thick, tx, ty - isd, tx - isize, ty, color);
        rome_draw_line(dr, thick, tx, ty + isd, tx - isize, ty, color);
    }
    if (data & FM_RIGHT) {
        rome_draw_line(dr, thick, tx, ty - isd, tx + isize, ty, color);
        rome_draw_line(dr, thick, tx, ty + isd, tx + isize, ty, color);
    }
    if (data & FM_DOWN) {
        rome_draw_line(dr, thick, tx, ty + isize, tx - isd, ty, color);
        rome_draw_line(dr, thick, tx, ty + isize, tx + isd, ty, color);
    }
}

} // namespace

class RomeGame final : public Game {
public:
    const char *name() const override { return "Rome"; }
    const char *winhelp_topic() const override { return "games.rome"; }
    const char *htmlhelp_topic() const override { return "rome"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool has_prefs() const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    bool wants_statusbar() const override { return false; }
    bool is_timed() const override { return false; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        const auto &p = kPresets[kDefaultPreset];
        return std::make_unique<Params>(p.w, p.h, p.diff);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &p : kPresets) {
            std::string title = std::to_string(p.w) + "x" + std::to_string(p.h) +
                                " " + kDiffNames[static_cast<std::size_t>(p.diff)];
            out.push_back({std::move(title), std::make_unique<Params>(p.w, p.h, p.diff)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();

        params.w = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            params.h = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        } else {
            params.h = params.w;
        }

        if (*p == 'd') {
            ++p;
            params.diff = DIFFCOUNT + 1;
            if (*p) {
                for (int i = 0; i < DIFFCOUNT; ++i) {
                    if (*p == kDiffChars[static_cast<std::size_t>(i)])
                        params.diff = i;
                }
                ++p;
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (full) {
            ret.push_back('d');
            ret.push_back(kDiffChars[static_cast<std::size_t>(p.diff)]);
        }
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        auto ret = std::make_unique<Params>();
        ret->w = std::atoi(cfg[0].sval.c_str());
        ret->h = std::atoi(cfg[1].sval.c_str());
        ret->diff = cfg[2].selected;
        return ret;
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 3)
            return "Width must be at least 3";
        if (p.h < 3)
            return "Height must be at least 3";
        if (p.diff < 0 || p.diff >= DIFFCOUNT)
            return "Unknown difficulty level";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.w;
        int h = params.h;
        int ws = (w - 1) * h + w * (h - 1);

        State state(w, h);
        do {
            state.dsf.reinit();
            state.grid.fill(EMPTY);
            state.marks.fill(EMPTY);
        } while (!rome_generate(state, rs, params.diff));

        std::vector<bool> walls;
        walls.reserve(static_cast<std::size_t>(ws));
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w - 1; ++x)
                walls.push_back(state.dsf.canonify(y * w + x) != state.dsf.canonify(y * w + x + 1));
        for (int y = 0; y < h - 1; ++y)
            for (int x = 0; x < w; ++x)
                walls.push_back(state.dsf.canonify(y * w + x) != state.dsf.canonify((y + 1) * w + x));

        std::string ret;
        ret.reserve(static_cast<std::size_t>(ws + w * h));

        int erun = 0, wrun = 0;
        for (int i = 0; i < ws; ++i) {
            bool wall = walls[static_cast<std::size_t>(i)];
            if (!wall && wrun > 0) {
                ret += std::to_string(wrun);
                wrun = 0;
                erun = 0;
            } else if (wall && erun > 0) {
                ret.push_back(static_cast<char>('a' + erun - 1));
                erun = 0;
                wrun = -1;
            }

            if (!wall)
                ++erun;
            else
                ++wrun;
        }
        if (wrun > 0)
            ret += std::to_string(wrun);
        if (erun > 0)
            ret.push_back(static_cast<char>('a' + erun - 1));

        ret.push_back(',');

        erun = 0;
        for (int i = 0; i < w * h; ++i) {
            int c = state.grid[i];
            if (erun > 0 && c != EMPTY) {
                ret.push_back(static_cast<char>('a' + erun - 1));
                erun = 0;
            }
            if (c & FM_UP) ret.push_back('U');
            if (c & FM_DOWN) ret.push_back('D');
            if (c & FM_LEFT) ret.push_back('L');
            if (c & FM_RIGHT) ret.push_back('R');
            if (c & FM_GOAL) ret.push_back('X');
            if (c == EMPTY) {
                ++erun;
                if (erun == 26) {
                    ret.push_back('z');
                    erun = 0;
                }
            }
        }
        if (erun > 0)
            ret.push_back(static_cast<char>('a' + erun - 1));

        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        int s = params.w * params.h;
        std::unique_ptr<State> state;

        DescError valid = rome_read_desc(params, desc, state);
        if (valid == VALID) {
            ValidateStatus status = rome_validate_game(*state, true);
            if (status != STATUS_INCOMPLETE)
                return "Puzzle contains errors";

            for (int i = 0; i < s; ++i) {
                int size = state->dsf.component_size(i);
                if (size > 4)
                    valid = INVALID_REGIONS;
                if ((state->grid[i] & FM_GOAL) && size > 1)
                    valid = INVALID_GOALS;
            }
        }

        if (valid == INVALID_WALLS)
            return "Region description contains invalid characters";
        if (valid == INVALID_CLUES)
            return "Clues contain invalid characters";
        if (valid == INVALID_REGIONS)
            return "A region is too large";
        if (valid == INVALID_GOALS)
            return "A goal is not placed in an area of 1 cell";

        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        std::unique_ptr<State> state;
        rome_read_desc(params, desc, state);
        assert(state);
        rome_validate_game(*state, true);
        return state;
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *, const char **) const override {
        const auto &st = static_cast<const State &>(gs);
        int s = st.w * st.h;
        State solved = st;
        rome_solve(solved, DIFFCOUNT);

        std::string ret;
        ret.reserve(static_cast<std::size_t>(s + 1));
        ret.push_back('S');
        for (int i = 0; i < s; ++i) {
            if (solved.grid[i] & FM_UP) ret.push_back('U');
            else if (solved.grid[i] & FM_DOWN) ret.push_back('D');
            else if (solved.grid[i] & FM_LEFT) ret.push_back('L');
            else if (solved.grid[i] & FM_RIGHT) ret.push_back('R');
            else ret.push_back('-');
        }
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        return std::make_unique<UI>();
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        auto &ui = static_cast<UI &>(gui);
        return {
            ConfigField::boolean("Highlight arrows pointing towards goal", ui.sgoals, "goal"),
            ConfigField::boolean("Highlight loops", ui.sloops, "loop"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        auto &ui = static_cast<UI &>(gui);
        ui.sgoals = cfg[0].bval;
        ui.sloops = cfg[1].bval;
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int mx, int my, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int w = state.w;
        int h = state.h;
        int x = ui.hx;
        int y = ui.hy;

        button &= ~MOD_MASK;

        if (ui.mmode == MOUSEMODE_OFF) {
            if (IS_CURSOR_MOVE(button) &&
                (ui.kmode == KEYMODE_OFF || ui.kmode == KEYMODE_MOVE)) {
                move_cursor(button, &ui.hx, &ui.hy, w, h, false, nullptr);
                ui.kmode = KEYMODE_MOVE;
                return MoveResult::ui_update();
            }

            if (button == CURSOR_SELECT && !(state.grid(x, y) & FM_FIXED)) {
                ui.kmode = (ui.kmode != KEYMODE_PLACE) ? KEYMODE_PLACE : KEYMODE_MOVE;
                return MoveResult::ui_update();
            }

            if (button == CURSOR_SELECT2 && state.grid(x, y) == EMPTY &&
                ui.kmode != KEYMODE_PLACE) {
                ui.kmode = (ui.kmode != KEYMODE_PENCIL) ? KEYMODE_PENCIL : KEYMODE_MOVE;
                return MoveResult::ui_update();
            }

            if (button == CURSOR_SELECT2 && ui.kmode == KEYMODE_PLACE) {
                ui.kmode = KEYMODE_MOVE;
                if (state.grid(x, y) & FM_FIXED)
                    return MoveResult::ui_update();
                return MoveResult::move("R" + std::to_string(x) + "," + std::to_string(y) + ",-");
            }

            if ((ui.kmode == KEYMODE_PLACE || ui.kmode == KEYMODE_PENCIL) &&
                IS_CURSOR_MOVE(button)) {
                char m = (ui.kmode == KEYMODE_PLACE) ? 'R' : 'P';
                ui.kmode = KEYMODE_MOVE;
                if (state.grid(x, y) & FM_FIXED)
                    return MoveResult::ui_update();
                if (state.grid(x, y) != EMPTY && m == 'P')
                    return MoveResult::ui_update();

                char dir = 0;
                if (button == CURSOR_UP && !(state.grid(x, y) & FM_UP)) dir = 'U';
                else if (button == CURSOR_DOWN && !(state.grid(x, y) & FM_DOWN)) dir = 'D';
                else if (button == CURSOR_LEFT && !(state.grid(x, y) & FM_LEFT)) dir = 'L';
                else if (button == CURSOR_RIGHT && !(state.grid(x, y) & FM_RIGHT)) dir = 'R';
                else return MoveResult::ui_update();

                return MoveResult::move(std::string(1, m) + std::to_string(x) + "," +
                                        std::to_string(y) + "," + dir);
            }

            if (ui.kmode != KEYMODE_OFF && !(state.grid(x, y) & FM_FIXED)) {
                char m = (ui.kmode == KEYMODE_PENCIL) ? 'P' : 'R';
                if (button == '8') {
                    ui.kmode = KEYMODE_MOVE;
                    return MoveResult::move(std::string(1, m) + std::to_string(x) + "," +
                                            std::to_string(y) + ",U");
                }
                if (button == '2') {
                    ui.kmode = KEYMODE_MOVE;
                    return MoveResult::move(std::string(1, m) + std::to_string(x) + "," +
                                            std::to_string(y) + ",D");
                }
                if (button == '4') {
                    ui.kmode = KEYMODE_MOVE;
                    return MoveResult::move(std::string(1, m) + std::to_string(x) + "," +
                                            std::to_string(y) + ",L");
                }
                if (button == '6') {
                    ui.kmode = KEYMODE_MOVE;
                    return MoveResult::move(std::string(1, m) + std::to_string(x) + "," +
                                            std::to_string(y) + ",R");
                }
                if (button == '\b') {
                    ui.kmode = KEYMODE_MOVE;
                    return MoveResult::move("R" + std::to_string(x) + "," +
                                            std::to_string(y) + ",-");
                }
            }

            if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
                x = ds.from_coord(mx);
                y = ds.from_coord(my);
                if (x < 0 || x >= w || y < 0 || y >= h)
                    return MoveResult::none();
                if (state.grid(x, y) & FM_FIXED)
                    return MoveResult::none();

                ui.hx = x;
                ui.hy = y;
                ui.kmode = KEYMODE_OFF;
                ui.mmode = (button == LEFT_BUTTON) ? MOUSEMODE_PLACE : MOUSEMODE_PENCIL;
                ui.mdir = EMPTY;
                return MoveResult::ui_update();
            }
        } else if (IS_MOUSE_DRAG(button) || IS_MOUSE_RELEASE(button)) {
            int cx = (mx >= ds.tilesize / 2) ? ds.from_coord(mx) : -1;
            int cy = (my >= ds.tilesize / 2) ? ds.from_coord(my) : -1;
            int c = EMPTY;

            if (cx == ui.hx && cy == ui.hy)
                c = EMPTY;
            else if (std::abs(cx - x) < std::abs(cy - y))
                c = (cy < y) ? FM_UP : FM_DOWN;
            else
                c = (cx < x) ? FM_LEFT : FM_RIGHT;

            if (c != ui.mdir && IS_MOUSE_DRAG(button)) {
                ui.mdir = c;
                return MoveResult::ui_update();
            }

            if (IS_MOUSE_RELEASE(button)) {
                char m = (ui.mmode == MOUSEMODE_PLACE) ? 'R' : 'P';
                ui.mmode = MOUSEMODE_OFF;
                if (c == EMPTY && m == 'P')
                    return MoveResult::ui_update();
                if (m == 'R' && c == state.grid(x, y))
                    return MoveResult::ui_update();

                char dc = (c == FM_UP) ? 'U' :
                          (c == FM_DOWN) ? 'D' :
                          (c == FM_LEFT) ? 'L' :
                          (c == FM_RIGHT) ? 'R' : '-';
                return MoveResult::move(std::string(1, m) + std::to_string(x) + "," +
                                        std::to_string(y) + "," + dc);
            }
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move) const override {
        const auto &oldstate = static_cast<const State &>(gs);
        int w = oldstate.w;
        int h = oldstate.h;
        std::string mstr(move);
        if (mstr.empty())
            return nullptr;

        int x = 0, y = 0;
        char c = 0;
        if ((mstr[0] == 'P' || mstr[0] == 'R') &&
            std::sscanf(mstr.c_str() + 1, "%d,%d,%c", &x, &y, &c) == 3 &&
            x >= 0 && x < w && y >= 0 && y < h &&
            (c == 'U' || c == 'D' || c == 'L' || c == 'R' || c == '-')) {
            if (oldstate.grid(x, y) & FM_FIXED)
                return nullptr;

            auto state = std::make_unique<State>(oldstate);
            if (mstr[0] == 'R') {
                switch (c) {
                    case 'U': state->grid(x, y) = FM_UP; break;
                    case 'D': state->grid(x, y) = FM_DOWN; break;
                    case 'L': state->grid(x, y) = FM_LEFT; break;
                    case 'R': state->grid(x, y) = FM_RIGHT; break;
                    default:  state->grid(x, y) = EMPTY; break;
                }
            } else if (mstr[0] == 'P') {
                switch (c) {
                    case 'U': state->marks(x, y) ^= FM_UP; break;
                    case 'D': state->marks(x, y) ^= FM_DOWN; break;
                    case 'L': state->marks(x, y) ^= FM_LEFT; break;
                    case 'R': state->marks(x, y) ^= FM_RIGHT; break;
                    default:  state->marks(x, y) = EMPTY; break;
                }
            }

            if (rome_validate_game(*state, true) == STATUS_COMPLETE)
                state->completed = true;
            return state;
        }

        if (mstr[0] == 'S') {
            const char *p = mstr.c_str() + 1;
            int i = 0;
            auto state = std::make_unique<State>(oldstate);
            while (*p && i < w * h) {
                if (!(state->grid[i] & FM_FIXED)) {
                    switch (*p) {
                        case 'U': state->grid[i] = FM_UP; break;
                        case 'D': state->grid[i] = FM_DOWN; break;
                        case 'L': state->grid[i] = FM_LEFT; break;
                        case 'R': state->grid[i] = FM_RIGHT; break;
                        default:  state->grid[i] = EMPTY; break;
                    }
                }
                ++p;
                ++i;
            }
            state->completed = (rome_validate_game(*state, true) == STATUS_COMPLETE);
            state->cheated = state->completed;
            return state;
        }

        return nullptr;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.kmode) {
            *x = static_cast<int>((ui.hx + 0.5) * ds.tilesize);
            *y = static_cast<int>((ui.hy + 0.5) * ds.tilesize);
            *w = *h = ds.tilesize;
        }
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        x = (p.w + 1) * tilesize;
        y = (p.h + 1) * tilesize;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        ds.tilesize = tilesize;
        ds.redraw = true;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);

        ret[COL_BORDER]       = {0.0f, 0.0f, 0.0f};
        ret[COL_ARROW_FIXED]  = {0.0f, 0.0f, 0.0f};
        ret[COL_ARROW_GUESS]  = {0.0f, 0.5f, 0.0f};
        ret[COL_ERRORBG]      = {1.0f, 0.85f * ret[COL_BACKGROUND].g, 0.85f * ret[COL_BACKGROUND].b};
        ret[COL_GOALBG]       = {0.95f * ret[COL_BACKGROUND].r, 0.95f * ret[COL_BACKGROUND].g, 1.0f};
        ret[COL_ARROW_ERROR]  = {1.0f, 0.0f, 0.0f};
        ret[COL_ARROW_PENCIL] = {0.0f, 0.5f, 0.5f};
        ret[COL_ARROW_ENTRY]  = {0.0f, 0.0f, 1.0f};
        ret[COL_GOAL]         = {0.0f, 0.0f, 0.5f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->oldgrid.resize(state.w, state.h, EMPTY);
        ds->oldpencil.resize(state.w, state.h, EMPTY);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = state.w;
        int h = state.h;
        int tilesize = ds.tilesize;
        int kmode = ui.kmode;

        int flash = -1;
        if (flashtime > 0.0f) {
            flash = static_cast<int>(flashtime / kFlashFrame) % 3;
            kmode = KEYMODE_OFF;
        }

        if (ds.redraw) {
            dr.rect(0, 0, (w + 1) * tilesize, (h + 1) * tilesize, COL_BACKGROUND);
            dr.update(0, 0, (w + 1) * tilesize, (h + 1) * tilesize);
            dr.rect(static_cast<int>(0.5 * tilesize) - kGridExtra * 2,
                    static_cast<int>(0.5 * tilesize) - kGridExtra * 2,
                    w * tilesize + kGridExtra * 2,
                    h * tilesize + kGridExtra * 2,
                    COL_BORDER);
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int i1 = y * w + x;
                int c = state.grid[i1];
                int p = state.marks[i1];

                if (ui.mmode == MOUSEMODE_PLACE && ui.hx == x && ui.hy == y) {
                    c = ui.mdir | FD_ENTRY;
                } else if (ui.mmode == MOUSEMODE_PENCIL && ui.hx == x && ui.hy == y) {
                    if (ui.mdir != EMPTY)
                        p ^= ui.mdir;
                    else
                        p |= FD_ENTRY;
                }
                if (ui.kmode != KEYMODE_OFF && ui.hx == x && ui.hy == y) {
                    c |= (ui.kmode == KEYMODE_PLACE) ? FD_PLACE :
                         (ui.kmode == KEYMODE_PENCIL) ? FD_PENCIL : FD_CURSOR;
                }

                if (!ds.redraw && flash == ds.oldflash &&
                    ds.oldgrid[i1] == c && ds.oldpencil[i1] == p)
                    continue;

                int cx = static_cast<int>((x + 0.5) * tilesize);
                int cy = static_cast<int>((y + 0.5) * tilesize);
                int cw = tilesize - 1;
                int ch = tilesize - 1;

                ds.oldgrid[i1] = c;
                ds.oldpencil[i1] = p;
                dr.update(cx, cy, cw, ch);

                int color;
                if (flash == -1) {
                    color = (ui.sloops && (state.grid[i1] & FE_LOOP)) ? COL_ERRORBG :
                            (ui.sgoals && (state.grid[i1] & FD_TOGOAL)) ? COL_GOALBG :
                            (state.grid[i1] & FE_BOUNDS) ? COL_ERRORBG : COL_BACKGROUND;

                    if (kmode != KEYMODE_OFF && ui.hx == x && ui.hy == y)
                        color = (kmode == KEYMODE_PLACE) ? COL_HIGHLIGHT : COL_LOWLIGHT;
                } else {
                    color = ((x + y) % 3 == flash) ? COL_BACKGROUND :
                            ((x + y + 1) % 3 == flash) ? COL_LOWLIGHT : COL_HIGHLIGHT;
                }

                if (x == 0 || state.dsf.canonify(i1) != state.dsf.canonify(i1 - 1)) {
                    cx += kGridExtra;
                    cw -= kGridExtra;
                }
                if (x == w - 1 || state.dsf.canonify(i1) != state.dsf.canonify(i1 + 1)) {
                    cw -= kGridExtra * 2;
                }
                if (y == 0 || state.dsf.canonify(i1) != state.dsf.canonify(i1 - w)) {
                    cy += kGridExtra;
                    ch -= kGridExtra;
                }
                if (y == h - 1 || state.dsf.canonify(i1) != state.dsf.canonify(i1 + w)) {
                    ch -= kGridExtra * 2;
                }

                dr.rect(cx, cy, cw, ch, color);

                if (kmode == KEYMODE_PENCIL && ui.hx == x && ui.hy == y) {
                    dr.text((x + 1) * tilesize, (y + 1) * tilesize,
                            FONT_FIXED, static_cast<int>(tilesize / 1.8),
                            ALIGN_VCENTRE | ALIGN_HCENTRE, COL_HIGHLIGHT, "?");
                }

                if ((c & FD_KBMASK) == c) {
                    if (p & FM_UP)
                        rome_draw_arrow(dr, (x + 1) * tilesize, static_cast<int>((y + 0.75) * tilesize),
                                        tilesize * 0.12, FM_UP, COL_ARROW_PENCIL);
                    if (p & FM_DOWN)
                        rome_draw_arrow(dr, (x + 1) * tilesize, static_cast<int>((y + 1.25) * tilesize),
                                        tilesize * 0.12, FM_DOWN, COL_ARROW_PENCIL);
                    if (p & FM_LEFT)
                        rome_draw_arrow(dr, static_cast<int>((x + 0.75) * tilesize), (y + 1) * tilesize,
                                        tilesize * 0.12, FM_LEFT, COL_ARROW_PENCIL);
                    if (p & FM_RIGHT)
                        rome_draw_arrow(dr, static_cast<int>((x + 1.25) * tilesize), (y + 1) * tilesize,
                                        tilesize * 0.12, FM_RIGHT, COL_ARROW_PENCIL);
                    if (p & FD_ENTRY)
                        dr.rect((x + 1) * tilesize - 2, (y + 1) * tilesize - 2, 4, 4, COL_ARROW_PENCIL);
                }

                if (c & FM_GOAL) {
                    dr.circle((x + 1) * tilesize, (y + 1) * tilesize,
                              tilesize / 3, COL_GOAL, COL_GOAL);
                } else if (c & FM_ARROWMASK) {
                    rome_draw_arrow(dr, (x + 1) * tilesize, (y + 1) * tilesize,
                                    tilesize * 0.3, c, -1);
                } else if (c & FD_ENTRY) {
                    dr.rect((x + 1) * tilesize - 2, (y + 1) * tilesize - 2,
                            4, 4, COL_ARROW_ENTRY);
                }
            }
        }

        ds.redraw = false;
        ds.oldflash = flash;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed && !oldst.cheated && !newst.cheated)
            return kFlashTime;
        return 0.0f;
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    bool timing_state(const GameState &, GameUI *) const override {
        return true;
    }

    void print_size(const GameParams &gp, const GameUI *ui, float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, kPrintSquareSize, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.w;
        int h = state.h;
        int ink = print_mono_colour(dr.raw(), 0);
        int line = print_grey_colour(dr.raw(), 0.90f);

        for (int x = 1; x < w; ++x)
            for (int y = 0; y < h; ++y)
                dr.line(static_cast<int>((x + 0.5) * tilesize),
                        static_cast<int>((y + 0.5) * tilesize),
                        static_cast<int>((x + 0.5) * tilesize),
                        static_cast<int>((y + 1.5) * tilesize), line);

        for (int x = 0; x < w; ++x)
            for (int y = 1; y < h; ++y)
                dr.line(static_cast<int>((x + 0.5) * tilesize),
                        static_cast<int>((y + 0.5) * tilesize),
                        static_cast<int>((x + 1.5) * tilesize),
                        static_cast<int>((y + 0.5) * tilesize), line);

        print_line_width(dr.raw(), tilesize / 30);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int i1 = y * w + x;
                if (x == 0)
                    dr.line(static_cast<int>((x + 0.5) * tilesize),
                            static_cast<int>((y + 0.5) * tilesize),
                            static_cast<int>((x + 0.5) * tilesize),
                            static_cast<int>((y + 1.5) * tilesize), ink);

                if (x == w - 1 || state.dsf.canonify(i1) != state.dsf.canonify(i1 + 1))
                    dr.line(static_cast<int>((x + 1.5) * tilesize),
                            static_cast<int>((y + 0.5) * tilesize),
                            static_cast<int>((x + 1.5) * tilesize),
                            static_cast<int>((y + 1.5) * tilesize), ink);

                if (y == 0)
                    dr.line(static_cast<int>((x + 0.5) * tilesize),
                            static_cast<int>((y + 0.5) * tilesize),
                            static_cast<int>((x + 1.5) * tilesize),
                            static_cast<int>((y + 0.5) * tilesize), ink);

                if (y == h - 1 || state.dsf.canonify(i1) != state.dsf.canonify(i1 + w))
                    dr.line(static_cast<int>((x + 0.5) * tilesize),
                            static_cast<int>((y + 1.5) * tilesize),
                            static_cast<int>((x + 1.5) * tilesize),
                            static_cast<int>((y + 1.5) * tilesize), ink);

                if (state.grid[i1] & FM_GOAL)
                    dr.circle((x + 1) * tilesize, (y + 1) * tilesize,
                              tilesize / 3, ink, ink);
                if (state.grid[i1] & FM_ARROWMASK)
                    rome_draw_arrow(dr, (x + 1) * tilesize, (y + 1) * tilesize,
                                    tilesize * 0.3, state.grid[i1], ink);
            }
        }
    }
};

} // namespace puzzles::rome_game

PUZZLES_REGISTER_GAME(rome, puzzles::rome_game::RomeGame)
