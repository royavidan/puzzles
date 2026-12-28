/*
 * boats.cpp: Implementation for Battleship puzzles.
 * (C) 2012 Lennard Sprong
 * Created for Simon Tatham's Portable Puzzle Collection
 * See LICENCE for licence details
 *
 * Objective of the game: Place the given fleet in the grid.
 * Boats can be placed horizontally or vertically.
 * Boats cannot touch each other horizontally, vertically or diagonally.
 * The numbers outside the grid show the amount of squares occupied by a boat.
 * Some squares are given.
 *
 * Unofficial terminology:
 * Boat: A set of filled squares surrounded by empty squares
 * Fleet: The collection of boats to be placed
 * Ship: Square confirmed to be occupied by boat
 * Water or Blank: Square confirmed to be empty
 * Collision: Two ships are diagonally adjacent
 *
 * More information: http://en.wikipedia.org/wiki/Battleship_(puzzle)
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
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#ifdef STANDALONE_SOLVER
#include <ctime>
#endif

namespace puzzles::boats_game {

#ifdef STANDALONE_SOLVER
bool solver_verbose = false;
bool solver_steps = false;
#define solver_printf if (!solver_verbose) {} else std::printf
#else
#define solver_printf(...)
#endif

enum Colour {
    COL_BACKGROUND,
    COL_GRID,
    COL_CURSOR_A,
    COL_CURSOR_B,
    COL_WATER,
    COL_SHIP_CLUE,
    COL_SHIP_GUESS,
    COL_SHIP_ERROR,
    COL_SHIP_FLEET,
    COL_SHIP_FLEET_DONE,
    COL_SHIP_FLEET_STRIPE,
    COL_COUNT,
    COL_COUNT_ERROR,
    COL_COLLISION_ERROR,
    COL_COLLISION_TEXT,
    NCOLOURS
};

/*
 * Note that all ship parts must come last,
 * and that SHIP_VAGUE is the first of the ship parts.
 */
constexpr char EMPTY       = 0;
constexpr char CORRUPT     = 1;
constexpr char WATER       = 2;
constexpr char SHIP_VAGUE  = 3;
constexpr char SHIP_TOP    = 4;
constexpr char SHIP_BOTTOM = 5;
constexpr char SHIP_CENTER = 6;
constexpr char SHIP_LEFT   = 7;
constexpr char SHIP_RIGHT  = 8;
constexpr char SHIP_SINGLE = 9;

constexpr int kNoClue = -1;
constexpr bool is_ship(char x) noexcept { return x >= SHIP_VAGUE; }

enum Difficulty {
    DIFF_EASY,
    DIFF_NORMAL,
    DIFF_TRICKY,
    DIFF_HARD,
    DIFFCOUNT
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {
    "Easy", "Normal", "Tricky", "Hard"
};
constexpr std::array<char, DIFFCOUNT> kDiffChars = {'e', 'n', 't', 'h'};
constexpr const char *kDiffConfig = ":Easy:Normal:Tricky:Hard";

enum SolveStatus {
    STATUS_COMPLETE,
    STATUS_INCOMPLETE,
    STATUS_INVALID
};

constexpr int FE_COLLISION = 0x01;
constexpr int FE_MISMATCH  = 0x02;
constexpr int FE_FLEET     = 0x04;
constexpr int FD_CURSOR    = 0x08;

constexpr int kMaxAttempts = 1000;
constexpr int kPreferredTileSize = 32;
constexpr float kFleetX = 0.5f;
constexpr float kFleetSize = 0.75f;
constexpr float kFleetMargin = 0.25f;
constexpr float kFlashFrame = 0.12f;
constexpr float kFlashTime = kFlashFrame * 5.0f;

std::vector<int> boats_default_fleet(int fleet) {
    std::vector<int> ret(static_cast<std::size_t>(std::max(0, fleet)), 0);
    for (int i = 0; i < fleet; ++i)
        ret[static_cast<std::size_t>(i)] = fleet - i;
    return ret;
}

std::vector<int> boats_decode_fleet(const char *input, int fleet) {
    std::vector<int> ret(static_cast<std::size_t>(std::max(0, fleet)), 0);
    const char *p = input;
    for (int i = 0; i < fleet; ++i) {
        while (*p && !std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p) {
            ret[static_cast<std::size_t>(i)] = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        } else {
            ret[static_cast<std::size_t>(i)] = 0;
        }
    }
    return ret;
}

std::string boats_encode_fleet(const std::vector<int> &input, int fleet) {
    std::string out;
    for (int i = 0; i < fleet; ++i) {
        if (i > 0) out.push_back(',');
        out += std::to_string(input[static_cast<std::size_t>(i)]);
    }
    return out;
}

struct Params : Cloneable<Params, GameParams> {
    int w = 10;
    int h = 10;
    int fleet = 4;
    std::vector<int> fleetdata;
    int diff = DIFF_NORMAL;
    bool strip = false;

    Params() : fleetdata(boats_default_fleet(4)) {}
    Params(int w_, int h_, int fleet_, int diff_, bool strip_)
        : w(w_), h(h_), fleet(fleet_), fleetdata(boats_default_fleet(fleet_)),
          diff(diff_), strip(strip_) {}
};

struct PresetSpec {
    int w, h, fleet, diff;
    bool strip;
};

constexpr std::array<PresetSpec, 12> kBoatsPresets = {{
    {6,  6,  3, DIFF_EASY,   false},
    {6,  6,  3, DIFF_NORMAL, false},
    {6,  6,  3, DIFF_HARD,   false},
    {8,  8,  4, DIFF_EASY,   false},
    {8,  8,  4, DIFF_NORMAL, false},
    {8,  8,  4, DIFF_HARD,   false},
    {10, 10, 4, DIFF_EASY,   false},
    {10, 10, 4, DIFF_NORMAL, false},
    {10, 10, 4, DIFF_TRICKY, false},
    {10, 10, 4, DIFF_HARD,   false},
    {10, 12, 5, DIFF_TRICKY, false},
    {10, 12, 5, DIFF_HARD,   false},
}};

constexpr std::size_t kDefaultPreset = 7;

struct BoatsRun;

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int fleet = 0;
    Grid2D<char> gridclues;
    std::vector<int> borderclues;
    std::vector<int> fleetdata;

    Grid2D<char> grid;
    bool completed = false;
    bool cheated = false;

    std::string boats_text_format() const;
    SolveStatus boats_count_ships(std::vector<int> *blankcounts,
                                  std::vector<int> *shipcounts,
                                  std::vector<int> *errs) const;
    SolveStatus boats_adjust_ships();
    bool boats_check_collision(Grid2D<int> *errs) const;
    SolveStatus boats_check_fleet(std::vector<int> *fleetcount,
                                  Grid2D<int> *errs) const;
    int boats_collect_runs(std::vector<BoatsRun> &runs) const;
    SolveStatus boats_validate_gridclues(Grid2D<int> *errs) const;
    SolveStatus boats_check_dsf(DisjointSet &dsf,
                                const std::vector<int> &fleetcount) const;
    SolveStatus boats_validate_full_state(std::vector<int> *blankcounts,
                                          std::vector<int> *shipcounts,
                                          std::vector<int> *fleetcount,
                                          DisjointSet *dsf);
    SolveStatus boats_validate_state();
    int boats_solver_place_water(int x, int y);
    int boats_solver_place_ship(int x, int y);
    int boats_solver_initial();
    int boats_solver_fill_row(int sx, int sy, int ex, int ey, char fill);
    int boats_solver_check_fill(const std::vector<int> &blankcounts);
    int boats_solver_check_counts(const std::vector<int> &blankcounts,
                                  const std::vector<int> &shipcounts);
    int boats_solver_remove_singles(const std::vector<int> &fleetcount);
    int boats_solver_centers_trivial(bool &hascenters);
    int boats_solver_centers_normal(const std::vector<int> &shipcounts);
    int boats_solver_min_expand_dsf_forward(const std::vector<int> &fleetcount,
                                            DisjointSet &dsf, int sx, int sy, int d, char ship);
    int boats_solver_min_expand_dsf_back(const std::vector<int> &fleetcount,
                                         DisjointSet &dsf, int d, char ship);
    int boats_solver_min_expand_dsf(const std::vector<int> &fleetcount,
                                    DisjointSet &dsf);
    int boats_solver_max_expand_dsf(const std::vector<int> &fleetcount,
                                    DisjointSet &dsf);
    int boats_solver_find_max_fleet(const std::vector<int> &shipcounts,
                                    const std::vector<int> &fleetcount,
                                    const std::vector<BoatsRun> &runs, int runcount,
                                    bool simple);
    int boats_solver_split_runs(const std::vector<int> &fleetcount,
                                const std::vector<BoatsRun> &runs, int runcount);
    int boats_solver_shared_diagonals(const std::vector<int> &watercounts,
                                      const std::vector<int> &shipcounts);
    int boats_solver_attempt_ship_rows(Grid2D<char> &tmpgrid,
                                       const std::vector<int> &watercounts);
    int boats_solver_attempt_water_rows(Grid2D<char> &tmpgrid,
                                        const std::vector<int> &shipcounts);
    int boats_solver_centers_attempt(Grid2D<char> &tmpgrid);
    bool boats_solver_borderclues_fill(const std::vector<int> &blankcounts,
                                       const std::vector<int> &shipcounts);
    int boats_solver_borderclues_last();
    int boats_solve_game(int maxdiff);
    bool boats_generate_fleet(std::optional<Random> rs,
                              std::vector<BoatsRun> &runs, std::vector<int> &spaces);
    void boats_create_borderclues();
    bool boats_validate_move(int sx, int sy, int ex, int ey, char from, char to) const;
};

struct UI : GameUI {
    int cx = 0;
    int cy = 0;
    bool cursor = false;

    char drag_from = 0;
    char drag_to = 0;
    bool drag_ok = false;
    int dsx = -1, dex = -1, dsy = -1, dey = -1;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    int fleeth = 0;
    std::vector<int> border;
    std::vector<int> fleetcount;
    Grid2D<int> gridfs;

    bool redraw = true;
    bool oldflash = false;
    Grid2D<int> oldgridfs;
    std::vector<int> oldfleetcount;
    std::vector<int> oldborder;
    Grid2D<int> grid;
};

struct BoatsRun {
    int row = 0;
    int start = 0;
    int len = 0;
    int ships = 0;
    bool horizontal = false;
};

namespace {

State make_blank_state(int w, int h, int fleet, const std::vector<int> &fleetdata) {
    State st;
    st.w = w;
    st.h = h;
    st.fleet = fleet;
    st.gridclues.resize(w, h, EMPTY);
    st.grid.resize(w, h, EMPTY);
    st.borderclues.assign(static_cast<std::size_t>(w + h), 0);
    st.fleetdata = fleetdata;
    return st;
}

} // namespace

std::string State::boats_text_format() const {
    int lr = (w * 2) + 2;
    std::string ret(static_cast<std::size_t>(lr * (h + 1)), ' ');

    for (int i = 0; i < h + 1; ++i)
        ret[static_cast<std::size_t>(((i + 1) * lr) - 1)] = '\n';

    for (int i = 0; i < w; ++i) {
        if (borderclues[static_cast<std::size_t>(i)] != kNoClue)
            ret[static_cast<std::size_t>((lr * h) + (i * 2))] =
                static_cast<char>(borderclues[static_cast<std::size_t>(i)] + '0');
    }

    for (int i = 0; i < h; ++i) {
        if (borderclues[static_cast<std::size_t>(i + w)] != kNoClue)
            ret[static_cast<std::size_t>(((i + 1) * lr) - 2)] =
                static_cast<char>(borderclues[static_cast<std::size_t>(i + w)] + '0');
    }

    for (int i = 0; i < w * h; ++i) {
        char ship = (gridclues[i] != EMPTY) ? gridclues[i] : grid[i];
        char c = '?';
        switch (ship) {
            case EMPTY:       c = '.'; break;
            case WATER:       c = '-'; break;
            case SHIP_VAGUE:  c = '@'; break;
            case SHIP_TOP:    c = '^'; break;
            case SHIP_BOTTOM: c = 'V'; break;
            case SHIP_CENTER: c = '#'; break;
            case SHIP_LEFT:   c = '<'; break;
            case SHIP_RIGHT:  c = '>'; break;
            case SHIP_SINGLE: c = 'O'; break;
            default:          c = '?'; break;
        }
        ret[static_cast<std::size_t>(((i % w) * 2) + ((i / w) * lr))] = c;
    }

    return ret;
}

/* ******************** *
 * Validation and Tools *
 * ******************** */

SolveStatus State::boats_count_ships(std::vector<int> *blankcounts,
                                     std::vector<int> *shipcounts,
                                     std::vector<int> *errs) const {
    SolveStatus ret = STATUS_COMPLETE;

    for (int x = 0; x < w; ++x) {
        int blanks = 0, ships = 0;
        for (int y = 0; y < h; ++y) {
            char v = grid(x, y);
            if (v == WATER) ++blanks;
            else if (is_ship(v)) ++ships;
            else if (v == CORRUPT) ret = STATUS_INVALID;
        }

        auto ux = static_cast<std::size_t>(x);
        if (blankcounts) (*blankcounts)[ux] = blanks;
        if (shipcounts) (*shipcounts)[ux] = ships;

        int clue = borderclues[ux];
        if (clue == kNoClue) continue;

        if (ships > clue || blanks > (h - clue)) {
            ret = STATUS_INVALID;
            if (errs) (*errs)[ux] = STATUS_INVALID;
        } else if (ships < clue) {
            if (ret != STATUS_INVALID) ret = STATUS_INCOMPLETE;
            if (errs) (*errs)[ux] = STATUS_INCOMPLETE;
        } else if (errs) {
            (*errs)[ux] = STATUS_COMPLETE;
        }
    }

    for (int y = 0; y < h; ++y) {
        int blanks = 0, ships = 0;
        for (int x = 0; x < w; ++x) {
            char v = grid(x, y);
            if (v == WATER) ++blanks;
            else if (is_ship(v)) ++ships;
        }

        auto uy = static_cast<std::size_t>(y + w);
        if (blankcounts) (*blankcounts)[uy] = blanks;
        if (shipcounts) (*shipcounts)[uy] = ships;

        int clue = borderclues[uy];
        if (clue == kNoClue) continue;

        if (ships > clue || blanks > (w - clue)) {
            ret = STATUS_INVALID;
            if (errs) (*errs)[uy] = STATUS_INVALID;
        } else if (ships < clue) {
            if (ret != STATUS_INVALID) ret = STATUS_INCOMPLETE;
            if (errs) (*errs)[uy] = STATUS_INCOMPLETE;
        } else if (errs) {
            (*errs)[uy] = STATUS_COMPLETE;
        }
    }

    return ret;
}

SolveStatus State::boats_adjust_ships() {
    int maxships = 0, shipsum = 0, watersum = 0;
    SolveStatus ret = STATUS_COMPLETE;

    for (int i = 0; i < fleet; ++i)
        maxships += fleetdata[static_cast<std::size_t>(i)] * (i + 1);
    for (int i = 0; i < w * h; ++i) {
        if (is_ship(grid[i])) ++shipsum;
        else if (grid[i] == WATER) ++watersum;
    }

    if (shipsum > maxships || (w * h) - watersum < maxships)
        ret = STATUS_INVALID;
    else if (shipsum < maxships)
        ret = STATUS_INCOMPLETE;

    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            if (!is_ship(grid(x, y))) continue;

            char sleft  = (x == 0)     ? WATER : grid(x - 1, y);
            char sright = (x == w - 1) ? WATER : grid(x + 1, y);
            char sup    = (y == 0)     ? WATER : grid(x, y - 1);
            char sdown  = (y == h - 1) ? WATER : grid(x, y + 1);

            char clue = gridclues(x, y);
            bool edge = is_ship(clue) && clue != SHIP_VAGUE && clue != SHIP_CENTER;

            if (maxships == shipsum) {
                if (sleft == EMPTY)  sleft = WATER;
                if (sright == EMPTY) sright = WATER;
                if (sup == EMPTY)    sup = WATER;
                if (sdown == EMPTY)  sdown = WATER;
            }

            if (sleft == WATER && sright == WATER && sup == WATER && sdown == WATER)
                grid(x, y) = SHIP_SINGLE;
            else if ((is_ship(sleft) && is_ship(sright)) || (is_ship(sup) && is_ship(sdown)))
                grid(x, y) = SHIP_CENTER;
            else if ((edge || sleft == WATER) && is_ship(sright))
                grid(x, y) = SHIP_LEFT;
            else if ((edge || sright == WATER) && is_ship(sleft))
                grid(x, y) = SHIP_RIGHT;
            else if ((edge || sup == WATER) && is_ship(sdown))
                grid(x, y) = SHIP_TOP;
            else if ((edge || sdown == WATER) && is_ship(sup))
                grid(x, y) = SHIP_BOTTOM;
            else
                grid(x, y) = SHIP_VAGUE;
        }
    }

    return ret;
}

bool State::boats_check_collision(Grid2D<int> *errs) const {
    bool ret = false;

    for (int x = 0; x < w - 1; ++x) {
        for (int y = 0; y < h - 1; ++y) {
            if ((is_ship(grid(x, y)) && is_ship(grid(x + 1, y + 1))) ||
                (is_ship(grid(x, y + 1)) && is_ship(grid(x + 1, y)))) {
                if (errs) (*errs)(x, y) |= FE_COLLISION;
                ret = true;
            } else if (errs) {
                (*errs)(x, y) &= ~FE_COLLISION;
            }
        }
    }
    return ret;
}

SolveStatus State::boats_check_fleet(std::vector<int> *fleetcount,
                                     Grid2D<int> *errs) const {
    std::vector<int> local_fc;
    if (!fleetcount) {
        local_fc.assign(static_cast<std::size_t>(fleet), 0);
        fleetcount = &local_fc;
    } else {
        std::fill(fleetcount->begin(), fleetcount->end(), 0);
    }

    if (errs) {
        for (int &e : *errs)
            e &= ~FE_FLEET;
    }

    SolveStatus ret = STATUS_COMPLETE;

    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            if (fleet >= 1 && grid(x, y) == SHIP_SINGLE) {
                if (errs && fleetdata[0] == 0)
                    (*errs)(x, y) |= FE_FLEET;
                ++(*fleetcount)[0];
            }
        }
    }

    for (int x = 0; x < w; ++x) {
        int len = 0;
        bool inship = false;
        for (int y = 0; y < h; ++y) {
            bool iserror = false;
            char v = grid(x, y);
            if (v == SHIP_TOP) inship = true;
            if (inship) ++len;

            if (inship && v == SHIP_BOTTOM) {
                inship = false;
                if (len > fleet) {
                    ret = STATUS_INVALID;
                    iserror = true;
                } else if (len > 0) {
                    ++(*fleetcount)[static_cast<std::size_t>(len - 1)];
                    if (fleetdata[static_cast<std::size_t>(len - 1)] == 0)
                        iserror = true;
                }
                if (errs && iserror) {
                    for (int i = 0; i < len; ++i)
                        (*errs)(x, y - i) |= FE_FLEET;
                }
                len = 0;
            } else if (v == SHIP_VAGUE) {
                inship = false;
                len = 0;
            }
        }
    }

    for (int y = 0; y < h; ++y) {
        int len = 0;
        bool inship = false;
        for (int x = 0; x < w; ++x) {
            bool iserror = false;
            char v = grid(x, y);
            if (v == SHIP_LEFT) inship = true;
            if (inship) ++len;

            if (inship && v == SHIP_RIGHT) {
                inship = false;
                if (len > fleet) {
                    ret = STATUS_INVALID;
                    iserror = true;
                } else if (len > 0) {
                    ++(*fleetcount)[static_cast<std::size_t>(len - 1)];
                    if (fleetdata[static_cast<std::size_t>(len - 1)] == 0)
                        iserror = true;
                }
                if (errs && iserror) {
                    for (int i = 0; i < len; ++i)
                        (*errs)(x - i, y) |= FE_FLEET;
                }
                len = 0;
            } else if (v == SHIP_VAGUE) {
                inship = false;
                len = 0;
            }
        }
    }

    for (int i = 0; i < fleet; ++i) {
        auto idx = static_cast<std::size_t>(i);
        if ((*fleetcount)[idx] < fleetdata[idx] && ret != STATUS_INVALID)
            ret = STATUS_INCOMPLETE;
        else if ((*fleetcount)[idx] > fleetdata[idx])
            ret = STATUS_INVALID;
    }

    return ret;
}

int State::boats_collect_runs(std::vector<BoatsRun> &runs) const {
    int i = 0;

    for (int y = 0; y < h; ++y) {
        bool inrun = false;
        for (int x = 0; x <= w; ++x) {
            if (inrun && (x == w || grid(x, y) == WATER)) {
                inrun = false;
                ++i;
                continue;
            } else if (x == w) {
                continue;
            }

            char v = grid(x, y);
            if (!inrun && v == WATER)
                continue;
            if (!inrun && v != WATER) {
                inrun = true;
                runs[static_cast<std::size_t>(i)] = {y, x, 0, 0, true};
            }
            if (inrun && v != WATER)
                ++runs[static_cast<std::size_t>(i)].len;
            if (inrun && is_ship(v))
                ++runs[static_cast<std::size_t>(i)].ships;
        }
    }

    for (int x = 0; x < w; ++x) {
        bool inrun = false;
        for (int y = 0; y <= h; ++y) {
            if (inrun && (y == h || grid(x, y) == WATER)) {
                inrun = false;
                ++i;
                continue;
            } else if (y == h) {
                continue;
            }

            char v = grid(x, y);
            if (!inrun && v == WATER)
                continue;
            if (!inrun && v != WATER) {
                inrun = true;
                runs[static_cast<std::size_t>(i)] = {x, y, 0, 0, false};
            }
            if (inrun && v != WATER)
                ++runs[static_cast<std::size_t>(i)].len;
            if (inrun && is_ship(v))
                ++runs[static_cast<std::size_t>(i)].ships;
        }
    }

    return i;
}

SolveStatus State::boats_validate_gridclues(Grid2D<int> *errs) const {
    SolveStatus ret = STATUS_COMPLETE;

    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            char v = grid(x, y);
            char clue = gridclues(x, y);
            if (v == SHIP_VAGUE && ret != STATUS_INVALID)
                ret = STATUS_INCOMPLETE;

            if (clue == EMPTY) {
                if (errs) (*errs)(x, y) &= ~FE_MISMATCH;
                continue;
            }

            bool error = false;
            if (clue != SHIP_VAGUE && v != SHIP_VAGUE && clue != v) {
                error = true;
            } else {
                char sleft  = (x == 0)     ? WATER : grid(x - 1, y);
                char sright = (x == w - 1) ? WATER : grid(x + 1, y);
                char sup    = (y == 0)     ? WATER : grid(x, y - 1);
                char sdown  = (y == h - 1) ? WATER : grid(x, y + 1);

                if (clue == SHIP_LEFT && sright == WATER) error = true;
                else if (clue == SHIP_RIGHT && sleft == WATER) error = true;
                else if (clue == SHIP_TOP && sdown == WATER) error = true;
                else if (clue == SHIP_BOTTOM && sup == WATER) error = true;
                else if (clue == SHIP_CENTER &&
                         (sleft == WATER || sright == WATER) &&
                         (sup == WATER || sdown == WATER))
                    error = true;
            }

            if (error) {
                ret = STATUS_INVALID;
                if (errs) (*errs)(x, y) |= FE_MISMATCH;
            } else if (errs) {
                (*errs)(x, y) &= ~FE_MISMATCH;
            }
        }
    }

    return ret;
}

SolveStatus State::boats_check_dsf(DisjointSet &dsf,
                                   const std::vector<int> &fleetcount) const {
    int end = w * h;
    std::vector<int> tempfleet = fleetcount;
    SolveStatus ret = STATUS_COMPLETE;

    dsf.reinit();
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i = y * w + x;
            char v = grid[i];
            if (v == EMPTY || v == WATER) {
                dsf.merge(i, end);
                continue;
            }

            if (x < w - 1 && is_ship(v) && is_ship(grid(x + 1, y)))
                dsf.merge(i, y * w + x + 1);
            if (y < h - 1 && is_ship(v) && is_ship(grid(x, y + 1)))
                dsf.merge(i, (y + 1) * w + x);

            if (v == SHIP_SINGLE)
                dsf.merge(i, end);
            else if (v == SHIP_RIGHT && grid[dsf.canonify(i)] == SHIP_LEFT)
                dsf.merge(i, end);
            else if (v == SHIP_BOTTOM && grid[dsf.canonify(i)] == SHIP_TOP)
                dsf.merge(i, end);
        }
    }

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i = y * w + x;
            if (dsf.canonify(i) == dsf.canonify(end))
                continue;

            if (i == dsf.canonify(i)) {
                if (ret != STATUS_INVALID) ret = STATUS_INCOMPLETE;
                int sz = dsf.component_size(i);
                if (sz > fleet)
                    ret = STATUS_INVALID;
                else
                    ++tempfleet[static_cast<std::size_t>(sz - 1)];
            }
        }
    }

    for (int i = fleet - 1; i >= 0; --i) {
        auto idx = static_cast<std::size_t>(i);
        if (fleetcount[idx] < fleetdata[idx])
            break;
        if (tempfleet[idx] > fleetdata[idx])
            ret = STATUS_INVALID;
    }

    return ret;
}

SolveStatus State::boats_validate_full_state(std::vector<int> *blankcounts,
                                             std::vector<int> *shipcounts,
                                             std::vector<int> *fleetcount,
                                             DisjointSet *dsf) {
    SolveStatus status = boats_count_ships(blankcounts, shipcounts, nullptr);
    if (status == STATUS_INVALID)
        return status;
    if (boats_check_collision(nullptr))
        return STATUS_INVALID;

    SolveStatus adjuststatus = boats_adjust_ships();

    status = std::max(status, boats_check_fleet(fleetcount, nullptr));
    status = std::max(status, boats_validate_gridclues(nullptr));

    if (status != STATUS_INVALID && dsf && fleetcount)
        status = std::max(status, boats_check_dsf(*dsf, *fleetcount));

    if (adjuststatus == STATUS_INVALID ||
        (adjuststatus == STATUS_COMPLETE && status != STATUS_COMPLETE))
        return STATUS_INVALID;

    return status;
}

SolveStatus State::boats_validate_state() {
    return boats_validate_full_state(nullptr, nullptr, nullptr, nullptr);
}

/* ****** *
 * Solver *
 * ****** */

int State::boats_solver_place_water(int x, int y) {
    if (!grid.in_bounds(x, y))
        return 0;

    if (is_ship(grid(x, y))) {
        grid(x, y) = CORRUPT;
        return 1;
    }
    if (grid(x, y) == EMPTY) {
        grid(x, y) = WATER;
        solver_printf("Place water at %i,%i\n", x, y);
        return 1;
    }
    return 0;
}

int State::boats_solver_place_ship(int x, int y) {
    assert(grid.in_bounds(x, y));
    int ret = 0;

    if (grid(x, y) == WATER) {
        grid(x, y) = CORRUPT;
        return 1;
    }
    if (grid(x, y) == EMPTY) {
        ++ret;
        grid(x, y) = SHIP_VAGUE;
        solver_printf("Place ship at %i,%i\n", x, y);

        ret += boats_solver_place_water(x - 1, y - 1);
        ret += boats_solver_place_water(x + 1, y - 1);
        ret += boats_solver_place_water(x - 1, y + 1);
        ret += boats_solver_place_water(x + 1, y + 1);
    }
    return ret;
}

int State::boats_solver_initial() {
    int ret = 0;
    grid.fill(EMPTY);
    solver_printf("Processing grid clues\n");

    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            switch (gridclues(x, y)) {
                case WATER:
                    ret += boats_solver_place_water(x, y);
                    break;
                case SHIP_VAGUE:
                case SHIP_CENTER:
                    ret += boats_solver_place_ship(x, y);
                    break;
                case SHIP_TOP:
                    ret += boats_solver_place_ship(x, y);
                    ret += boats_solver_place_ship(x, y + 1);
                    ret += boats_solver_place_water(x, y - 1);
                    break;
                case SHIP_BOTTOM:
                    ret += boats_solver_place_ship(x, y);
                    ret += boats_solver_place_ship(x, y - 1);
                    ret += boats_solver_place_water(x, y + 1);
                    break;
                case SHIP_LEFT:
                    ret += boats_solver_place_ship(x, y);
                    ret += boats_solver_place_ship(x + 1, y);
                    ret += boats_solver_place_water(x - 1, y);
                    break;
                case SHIP_RIGHT:
                    ret += boats_solver_place_ship(x, y);
                    ret += boats_solver_place_ship(x - 1, y);
                    ret += boats_solver_place_water(x + 1, y);
                    break;
                case SHIP_SINGLE:
                    ret += boats_solver_place_ship(x, y);
                    ret += boats_solver_place_water(x + 1, y);
                    ret += boats_solver_place_water(x - 1, y);
                    ret += boats_solver_place_water(x, y + 1);
                    ret += boats_solver_place_water(x, y - 1);
                    break;
            }
        }
    }
    return ret;
}

int State::boats_solver_fill_row(int sx, int sy, int ex, int ey, char fill) {
    int ret = 0;
    for (int x = sx; x <= ex; ++x) {
        for (int y = sy; y <= ey; ++y) {
            if (grid(x, y) == EMPTY) {
                if (is_ship(fill))
                    ret += boats_solver_place_ship(x, y);
                else if (fill == WATER)
                    ret += boats_solver_place_water(x, y);
            }
        }
    }
    return ret;
}

int State::boats_solver_check_fill(const std::vector<int> &blankcounts) {
    int ret = 0, count = 0;

    for (int i = 0; i < fleet; ++i)
        count += fleetdata[static_cast<std::size_t>(i)] * (i + 1);
    for (int i = 0; i < w; ++i)
        count += blankcounts[static_cast<std::size_t>(i)];

    if (count == w * h) {
        solver_printf("Fill the rest of the grid with ships\n");
        for (int i = 0; i < w * h; ++i) {
            if (grid[i] == EMPTY)
                ret += boats_solver_place_ship(i % w, i / w);
        }
    }
    return ret;
}

int State::boats_solver_check_counts(const std::vector<int> &blankcounts,
                                     const std::vector<int> &shipcounts) {
    int ret = 0;

    for (int i = 0; i < w; ++i) {
        auto idx = static_cast<std::size_t>(i);
        int clue = borderclues[idx];
        if (clue == kNoClue) continue;

        if (shipcounts[idx] == clue && blankcounts[idx] != (h - clue)) {
            solver_printf("Complete column %i with water\n", i);
            ret += boats_solver_fill_row(i, 0, i, h - 1, WATER);
        } else if (shipcounts[idx] != clue && blankcounts[idx] == (h - clue)) {
            solver_printf("Complete column %i with ships\n", i);
            ret += boats_solver_fill_row(i, 0, i, h - 1, SHIP_VAGUE);
        }
    }

    for (int i = 0; i < h; ++i) {
        auto idx = static_cast<std::size_t>(i + w);
        int clue = borderclues[idx];
        if (clue == kNoClue) continue;

        if (shipcounts[idx] == clue && blankcounts[idx] != (w - clue)) {
            solver_printf("Complete row %i with water\n", i);
            ret += boats_solver_fill_row(0, i, w - 1, i, WATER);
        } else if (shipcounts[idx] != clue && blankcounts[idx] == (w - clue)) {
            solver_printf("Complete row %i with ships\n", i);
            ret += boats_solver_fill_row(0, i, w - 1, i, SHIP_VAGUE);
        }
    }

    return ret;
}

int State::boats_solver_remove_singles(const std::vector<int> &fleetcount) {
    if (fleetcount[0] != fleetdata[0])
        return 0;

    int ret = 0;
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            if (grid(x, y) == WATER) continue;

            char sleft  = (x == 0)     ? WATER : grid(x - 1, y);
            char sright = (x == w - 1) ? WATER : grid(x + 1, y);
            char sup    = (y == 0)     ? WATER : grid(x, y - 1);
            char sdown  = (y == h - 1) ? WATER : grid(x, y + 1);

            if (sleft == WATER && sright == WATER && sup == WATER && sdown == WATER &&
                grid(x, y) == EMPTY) {
                solver_printf("Single square at %i,%i cannot contain boat\n", x, y);
                ret += boats_solver_place_water(x, y);
            }

            if (grid(x, y) != SHIP_VAGUE) continue;

            if (sleft == WATER && sright == WATER && sup == WATER && sdown == EMPTY) {
                solver_printf("Single ship at %i,%i must extend downward\n", x, y);
                ret += boats_solver_place_ship(x, y + 1);
            } else if (sleft == WATER && sright == WATER && sdown == WATER && sup == EMPTY) {
                solver_printf("Single ship at %i,%i must extend upward\n", x, y);
                ret += boats_solver_place_ship(x, y - 1);
            } else if (sdown == WATER && sright == WATER && sup == WATER && sleft == EMPTY) {
                solver_printf("Single ship at %i,%i must extend to the left\n", x, y);
                ret += boats_solver_place_ship(x - 1, y);
            } else if (sdown == WATER && sleft == WATER && sup == WATER && sright == EMPTY) {
                solver_printf("Single ship at %i,%i must extend to the right\n", x, y);
                ret += boats_solver_place_ship(x + 1, y);
            }
        }
    }
    return ret;
}

int State::boats_solver_centers_trivial(bool &hascenters) {
    int ret = 0;
    bool hc = false;

    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            if (gridclues(x, y) != SHIP_CENTER) continue;

            char sleft  = (x == 0)     ? WATER : grid(x - 1, y);
            char sright = (x == w - 1) ? WATER : grid(x + 1, y);
            char sup    = (y == 0)     ? WATER : grid(x, y - 1);
            char sdown  = (y == h - 1) ? WATER : grid(x, y + 1);

            if ((is_ship(sleft) && is_ship(sright)) || (is_ship(sup) && is_ship(sdown)))
                continue;

            hc = true;
            if (sleft == WATER || sright == WATER) {
                solver_printf("Center clue at %i,%i confirmed vertical\n", x, y);
                ret += boats_solver_place_ship(x, y - 1);
                ret += boats_solver_place_ship(x, y + 1);
            } else if (sup == WATER || sdown == WATER) {
                solver_printf("Center clue at %i,%i confirmed horizontal\n", x, y);
                ret += boats_solver_place_ship(x - 1, y);
                ret += boats_solver_place_ship(x + 1, y);
            }
        }
    }

    hascenters = hc;
    return ret;
}

int State::boats_solver_centers_normal(const std::vector<int> &shipcounts) {
    int ret = 0;

    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            if (gridclues(x, y) != SHIP_CENTER) continue;

            char sleft  = (x == 0)     ? WATER : grid(x - 1, y);
            char sright = (x == w - 1) ? WATER : grid(x + 1, y);
            char sup    = (y == 0)     ? WATER : grid(x, y - 1);
            char sdown  = (y == h - 1) ? WATER : grid(x, y + 1);

            if ((is_ship(sleft) && is_ship(sright)) || (is_ship(sup) && is_ship(sdown)))
                continue;

            auto ry = static_cast<std::size_t>(y + w);
            if (borderclues[ry] != kNoClue && borderclues[ry] - shipcounts[ry] < 2) {
                solver_printf("Center clue %d,%d: Horizontal ship will violate border clue\n", x, y);
                ret += boats_solver_place_water(x + 1, y);
            }
            auto cx = static_cast<std::size_t>(x);
            if (borderclues[cx] != kNoClue && borderclues[cx] - shipcounts[cx] < 2) {
                solver_printf("Center clue %d,%d: Vertical ship will violate border clue\n", x, y);
                ret += boats_solver_place_water(x, y + 1);
            }
        }
    }
    return ret;
}

int State::boats_solver_min_expand_dsf_forward(const std::vector<int> &fleetcount,
                                               DisjointSet &dsf, int sx, int sy, int d, char ship) {
    int end = dsf.canonify(w * h);

    for (int y = sy; y < h; ++y) {
        for (int x = sx; x < w; ++x) {
            int i1 = y * w + x;
            int i2 = i1 - d;
            if (grid[i1] != EMPTY || dsf.canonify(i2) == end)
                continue;
            if (grid[dsf.canonify(i2)] != ship)
                continue;

            int s = dsf.component_size(i2) - 1;
            if (s < 1 || s >= fleet ||
                fleetdata[static_cast<std::size_t>(s)] != fleetcount[static_cast<std::size_t>(s)])
                continue;

            solver_printf("Boat of size %d must expand to %d,%d\n", s + 1, x, y);
            return boats_solver_place_ship(x, y);
        }
    }
    return 0;
}

int State::boats_solver_min_expand_dsf_back(const std::vector<int> &fleetcount,
                                            DisjointSet &dsf, int d, char ship) {
    int end = dsf.canonify(w * h);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i1 = y * w + x;
            if (grid[i1] != ship) continue;
            int c1 = dsf.canonify(i1);
            if (c1 == end) continue;

            int s = dsf.component_size(i1) - 1;
            if (s < 1 || s >= fleet ||
                fleetdata[static_cast<std::size_t>(s)] != fleetcount[static_cast<std::size_t>(s)])
                continue;

            int i2 = c1 - d;
            solver_printf("Boat of size %d must expand to %d,%d\n", s + 1, i2 % w, i2 / w);
            return boats_solver_place_ship(i2 % w, i2 / w);
        }
    }
    return 0;
}

int State::boats_solver_min_expand_dsf(const std::vector<int> &fleetcount,
                                       DisjointSet &dsf) {
    if (boats_solver_min_expand_dsf_forward(fleetcount, dsf, 0, 1, w, SHIP_TOP)) return 1;
    if (boats_solver_min_expand_dsf_forward(fleetcount, dsf, 1, 0, 1, SHIP_LEFT)) return 1;
    if (boats_solver_min_expand_dsf_back(fleetcount, dsf, w, SHIP_BOTTOM)) return 1;
    if (boats_solver_min_expand_dsf_back(fleetcount, dsf, 1, SHIP_RIGHT)) return 1;
    return 0;
}

int State::boats_solver_max_expand_dsf(const std::vector<int> &fleetcount,
                                       DisjointSet &dsf) {
    int ret = 0, maxsz = -1;

    for (int i = 0; i < fleet; ++i) {
        auto idx = static_cast<std::size_t>(i);
        if ((fleetdata[idx] - fleetcount[idx]) != 0)
            maxsz = i;
    }

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (grid(x, y) != EMPTY) continue;

            int count = 1;
            if (x > 0 && grid(x - 1, y) == SHIP_VAGUE)
                count += dsf.component_size(y * w + x - 1);
            if (x < w - 1 && grid(x + 1, y) == SHIP_VAGUE)
                count += dsf.component_size(y * w + x + 1);
            if (y > 0 && grid(x, y - 1) == SHIP_VAGUE)
                count += dsf.component_size((y - 1) * w + x);
            if (y < h - 1 && grid(x, y + 1) == SHIP_VAGUE)
                count += dsf.component_size((y + 1) * w + x);

            if (count > maxsz + 1) {
                solver_printf("Ship at %d,%d will result in boat of size %d\n", x, y, count);
                ret += boats_solver_place_water(x, y);
            }
        }
    }
    return ret;
}

int State::boats_solver_find_max_fleet(const std::vector<int> &shipcounts,
                                       const std::vector<int> &fleetcount,
                                       const std::vector<BoatsRun> &runs, int runcount,
                                       bool simple) {
    int ret = 0, maxsz = -1;
    for (int i = 0; i < fleet; ++i) {
        auto idx = static_cast<std::size_t>(i);
        if ((fleetdata[idx] - fleetcount[idx]) != 0)
            maxsz = i;
    }
    if (maxsz == -1) return 0;

    int bc = fleetdata[static_cast<std::size_t>(maxsz)] -
             fleetcount[static_cast<std::size_t>(maxsz)];
    if (simple && bc > 1) return 0;

    std::vector<int> idx(static_cast<std::size_t>(std::max(0, bc)));
    int r = 0;

    for (int i = 0; i < runcount; ++i) {
        const auto &run = runs[static_cast<std::size_t>(i)];
        if (run.ships == run.len) continue;
        if (run.len < maxsz + 1) continue;

        auto j = static_cast<std::size_t>(run.row + (run.horizontal ? w : 0));
        if (borderclues[j] != kNoClue &&
            borderclues[j] - (shipcounts[j] - run.ships) < (maxsz + 1))
            continue;

        if (run.len >= ((maxsz + 1) * 2) + 1)
            bc = -1;

        if (r < bc)
            idx[static_cast<std::size_t>(r)] = i;
        ++r;
    }

    if (r == bc) {
        for (int i = 0; i < r; ++i) {
            const auto &run = runs[static_cast<std::size_t>(idx[static_cast<std::size_t>(i)])];
            solver_printf("Possible position for ship: row=%i start=%i len=%i ships=%i %s\n",
                          run.row, run.start, run.len, run.ships,
                          run.horizontal ? "Horizontal" : "Vertical");

            if (simple && run.len > (maxsz + 1))
                continue;

            int start = run.start + run.len - (maxsz + 1);
            int end = run.start + (maxsz + 1);

            if (end - start == 1) {
                solver_printf("Required position for ship: row=%i start=%i end=%i Single cell %s\n",
                              run.row, start, end, run.horizontal ? "Horizontal" : "Vertical");
                if (run.horizontal) {
                    ret += boats_solver_place_ship(start, run.row);
                    ret += boats_solver_place_water(start, run.row - 1);
                    ret += boats_solver_place_water(start, run.row + 1);
                } else {
                    ret += boats_solver_place_ship(run.row, start);
                    ret += boats_solver_place_water(run.row - 1, start);
                    ret += boats_solver_place_water(run.row + 1, start);
                }
            } else if (end - start > 1) {
                solver_printf("Required position for ship: row=%i start=%i end=%i Multiple cells %s\n",
                              run.row, start, end, run.horizontal ? "Horizontal" : "Vertical");
                if (run.horizontal)
                    ret += boats_solver_fill_row(start, run.row, end - 1, run.row, SHIP_VAGUE);
                else
                    ret += boats_solver_fill_row(run.row, start, run.row, end - 1, SHIP_VAGUE);
            }
        }
    }

    return ret;
}

int State::boats_solver_split_runs(const std::vector<int> &fleetcount,
                                   const std::vector<BoatsRun> &runs, int runcount) {
    int ret = 0;
    for (int i = 0; i < runcount; ++i) {
        const auto &run = runs[static_cast<std::size_t>(i)];
        int len = run.len;
        if (len < 2 || len > fleet) continue;
        if (len - run.ships != 1) continue;

        auto lidx = static_cast<std::size_t>(len - 1);
        if (fleetdata[lidx] == fleetcount[lidx]) {
            solver_printf("Run of size %d at %s %d must not be filled\n",
                          len, run.horizontal ? "row" : "column", run.row);
            if (run.horizontal)
                ret += boats_solver_fill_row(run.start, run.row, run.start + len - 1, run.row, WATER);
            else
                ret += boats_solver_fill_row(run.row, run.start, run.row, run.start + len - 1, WATER);
        }
    }
    return ret;
}

int State::boats_solver_shared_diagonals(const std::vector<int> &watercounts,
                                         const std::vector<int> &shipcounts) {
    int ret = 0;

    for (int y = 0; y < h; ++y) {
        auto ry = static_cast<std::size_t>(y + w);
        if (borderclues[ry] == kNoClue) continue;
        int target = w - (borderclues[ry] + watercounts[ry]);
        if (target != 1 && target != 2) continue;

        for (int x = 0; x < w; ++x) {
            auto cx = static_cast<std::size_t>(x);
            int front  = (x > 0 && grid(x - 1, y) == EMPTY) ? 1 : 0;
            int center = (grid(x, y) == EMPTY && borderclues[cx] - shipcounts[cx] == 1) ? 1 : 0;
            int back   = (x < w - 1 && grid(x + 1, y) == EMPTY) ? 1 : 0;
            if (front + center + back > target) {
                ret += boats_solver_place_water(x, y - 1);
                ret += boats_solver_place_water(x, y + 1);
            }
        }
    }

    for (int x = 0; x < w; ++x) {
        auto cx = static_cast<std::size_t>(x);
        if (borderclues[cx] == kNoClue) continue;
        int target = h - (borderclues[cx] + watercounts[cx]);
        if (target != 1 && target != 2) continue;

        for (int y = 0; y < h; ++y) {
            auto ry = static_cast<std::size_t>(y + w);
            int front  = (y > 0 && grid(x, y - 1) == EMPTY) ? 1 : 0;
            int center = (grid(x, y) == EMPTY && borderclues[ry] - shipcounts[ry] == 1) ? 1 : 0;
            int back   = (y < h - 1 && grid(x, y + 1) == EMPTY) ? 1 : 0;
            if (front + center + back > target) {
                ret += boats_solver_place_water(x - 1, y);
                ret += boats_solver_place_water(x + 1, y);
            }
        }
    }

#ifdef STANDALONE_SOLVER
    if (solver_verbose && ret)
        std::printf("%i shared diagonal%s filled with water\n", ret, ret != 1 ? "s" : "");
#endif

    return ret;
}

int State::boats_solver_attempt_ship_rows(Grid2D<char> &tmpgrid,
                                          const std::vector<int> &watercounts) {
    int ret = 0;

#ifdef STANDALONE_SOLVER
    bool temp_verbose = solver_verbose;
    solver_verbose = false;
#endif

    tmpgrid = grid;

    for (int y = 0; y < h; ++y) {
        auto ry = static_cast<std::size_t>(y + w);
        if (borderclues[ry] != kNoClue && (w - (borderclues[ry] + watercounts[ry])) == 1) {
            for (int x = 0; x < w; ++x) {
                if (grid(x, y) == EMPTY) {
                    auto cx = static_cast<std::size_t>(x);
                    boats_solver_place_water(x, y);
                    boats_solver_fill_row(0, y, w - 1, y, SHIP_VAGUE);
                    if (borderclues[cx] != kNoClue &&
                        (h - (borderclues[cx] + watercounts[cx])) == 1)
                        boats_solver_fill_row(x, 0, x, h - 1, SHIP_VAGUE);

                    if (boats_validate_state() == STATUS_INVALID) {
#ifdef STANDALONE_SOLVER
                        if (temp_verbose)
                            std::printf("Row %i: Water at %i,%i leads to violation\n", y, x, y);
#endif
                        grid = tmpgrid;
                        ret += boats_solver_place_ship(x, y);
                        tmpgrid = grid;
                    } else {
                        grid = tmpgrid;
                    }
                }
            }
        }
    }

    for (int x = 0; x < w; ++x) {
        auto cx = static_cast<std::size_t>(x);
        if (borderclues[cx] != kNoClue && (h - (borderclues[cx] + watercounts[cx])) == 1) {
            for (int y = 0; y < h; ++y) {
                auto ry = static_cast<std::size_t>(y + w);
                if (borderclues[ry] != kNoClue &&
                    (w - (borderclues[ry] + watercounts[ry])) == 1)
                    continue;

                if (grid(x, y) == EMPTY) {
                    boats_solver_place_water(x, y);
                    boats_solver_fill_row(x, 0, x, h - 1, SHIP_VAGUE);

                    if (boats_validate_state() == STATUS_INVALID) {
#ifdef STANDALONE_SOLVER
                        if (temp_verbose)
                            std::printf("Column %i: Water at %i,%i leads to violation\n", x, x, y);
#endif
                        grid = tmpgrid;
                        ret += boats_solver_place_ship(x, y);
                        tmpgrid = grid;
                    } else {
                        grid = tmpgrid;
                    }
                }
            }
        }
    }

#ifdef STANDALONE_SOLVER
    solver_verbose = temp_verbose;
#endif

    grid = tmpgrid;
    return ret;
}

int State::boats_solver_attempt_water_rows(Grid2D<char> &tmpgrid,
                                           const std::vector<int> &shipcounts) {
    int ret = 0;

#ifdef STANDALONE_SOLVER
    bool temp_verbose = solver_verbose;
    solver_verbose = false;
#endif

    tmpgrid = grid;

    for (int y = 0; y < h; ++y) {
        auto ry = static_cast<std::size_t>(y + w);
        if (borderclues[ry] != kNoClue && borderclues[ry] - shipcounts[ry] == 1) {
            for (int x = 0; x < w; ++x) {
                if (grid(x, y) == EMPTY) {
                    auto cx = static_cast<std::size_t>(x);
                    boats_solver_place_ship(x, y);
                    boats_solver_fill_row(0, y, w - 1, y, WATER);
                    if (borderclues[cx] != kNoClue && borderclues[cx] - shipcounts[cx] == 1)
                        boats_solver_fill_row(x, 0, x, h - 1, WATER);

                    if (boats_validate_state() == STATUS_INVALID) {
#ifdef STANDALONE_SOLVER
                        if (temp_verbose)
                            std::printf("Row %i: Ship at %i,%i leads to violation\n", y, x, y);
#endif
                        grid = tmpgrid;
                        ret += boats_solver_place_water(x, y);
                        tmpgrid = grid;
                    } else {
                        grid = tmpgrid;
                    }
                }
            }
        }
    }

    for (int x = 0; x < w; ++x) {
        auto cx = static_cast<std::size_t>(x);
        if (borderclues[cx] != kNoClue && borderclues[cx] - shipcounts[cx] == 1) {
            for (int y = 0; y < h; ++y) {
                auto ry = static_cast<std::size_t>(y + w);
                if (borderclues[ry] != kNoClue && borderclues[ry] - shipcounts[ry] == 1)
                    continue;

                if (grid(x, y) == EMPTY) {
                    boats_solver_place_ship(x, y);
                    boats_solver_fill_row(x, 0, x, h - 1, WATER);

                    if (boats_validate_state() == STATUS_INVALID) {
#ifdef STANDALONE_SOLVER
                        if (temp_verbose)
                            std::printf("Column %i: Ship at %i,%i leads to violation\n", x, x, y);
#endif
                        grid = tmpgrid;
                        ret += boats_solver_place_water(x, y);
                        tmpgrid = grid;
                    } else {
                        grid = tmpgrid;
                    }
                }
            }
        }
    }

#ifdef STANDALONE_SOLVER
    solver_verbose = temp_verbose;
#endif

    grid = tmpgrid;
    return ret;
}

int State::boats_solver_centers_attempt(Grid2D<char> &tmpgrid) {
    int ret = 0;

#ifdef STANDALONE_SOLVER
    bool temp_verbose = solver_verbose;
    solver_verbose = false;
#endif

    tmpgrid = grid;

    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            if (gridclues(x, y) != SHIP_CENTER) continue;

            char sleft  = (x == 0)     ? WATER : grid(x - 1, y);
            char sright = (x == w - 1) ? WATER : grid(x + 1, y);
            char sup    = (y == 0)     ? WATER : grid(x, y - 1);
            char sdown  = (y == h - 1) ? WATER : grid(x, y + 1);

            if ((is_ship(sleft) && is_ship(sright)) || (is_ship(sup) && is_ship(sdown)))
                continue;

            boats_solver_place_ship(x - 1, y);
            boats_solver_place_ship(x + 1, y);
            if (boats_validate_state() == STATUS_INVALID) {
#ifdef STANDALONE_SOLVER
                if (temp_verbose)
                    std::printf("Horizontal ship at %i,%i leads to violation\n", x, y);
#endif
                grid = tmpgrid;
                ret += boats_solver_place_water(x + 1, y);
                tmpgrid = grid;
                continue;
            }
            grid = tmpgrid;

            boats_solver_place_ship(x, y - 1);
            boats_solver_place_ship(x, y + 1);
            if (boats_validate_state() == STATUS_INVALID) {
#ifdef STANDALONE_SOLVER
                if (temp_verbose)
                    std::printf("Vertical ship at %i,%i leads to violation\n", x, y);
#endif
                grid = tmpgrid;
                ret += boats_solver_place_water(x, y + 1);
                tmpgrid = grid;
                continue;
            }
            grid = tmpgrid;
        }
    }

#ifdef STANDALONE_SOLVER
    solver_verbose = temp_verbose;
#endif

    return ret;
}

bool State::boats_solver_borderclues_fill(const std::vector<int> &blankcounts,
                                          const std::vector<int> &shipcounts) {
    bool found = false;

    for (int i = 0; i < w; ++i) {
        auto idx = static_cast<std::size_t>(i);
        if (borderclues[idx] != kNoClue) continue;
        found = true;
        if (shipcounts[idx] + blankcounts[idx] == h) {
            solver_printf("Column %d is finished, add clue %d\n", i, shipcounts[idx]);
            borderclues[idx] = shipcounts[idx];
        }
    }

    for (int i = 0; i < h; ++i) {
        auto idx = static_cast<std::size_t>(i + w);
        if (borderclues[idx] != kNoClue) continue;
        found = true;
        if (shipcounts[idx] + blankcounts[idx] == w) {
            solver_printf("Row %d is finished, add clue %d\n", i, shipcounts[idx]);
            borderclues[idx] = shipcounts[idx];
        }
    }

    return found;
}

int State::boats_solver_borderclues_last() {
    int maxships = 0, ret = 0;
    for (int i = 0; i < fleet; ++i)
        maxships += fleetdata[static_cast<std::size_t>(i)] * (i + 1);

    int found = -1, shipcount = 0;
    for (int i = 0; i < w; ++i) {
        auto idx = static_cast<std::size_t>(i);
        if (borderclues[idx] != kNoClue) {
            shipcount += borderclues[idx];
            continue;
        }
        found = (found == -1) ? i : -2;
    }
    if (found >= 0) {
        solver_printf("Last Column clue is at %d, add clue %d\n", found, maxships - shipcount);
        borderclues[static_cast<std::size_t>(found)] = maxships - shipcount;
        ++ret;
    }

    found = -1;
    shipcount = 0;
    for (int i = 0; i < h; ++i) {
        auto idx = static_cast<std::size_t>(i + w);
        if (borderclues[idx] != kNoClue) {
            shipcount += borderclues[idx];
            continue;
        }
        found = (found == -1) ? i : -2;
    }
    if (found >= 0) {
        solver_printf("Last Row clue is at %d, add clue %d\n", found, maxships - shipcount);
        borderclues[static_cast<std::size_t>(found + w)] = maxships - shipcount;
        ++ret;
    }

    return ret;
}

int State::boats_solve_game(int maxdiff) {
    std::vector<BoatsRun> runs;
    Grid2D<char> tmpgrid;
    std::optional<DisjointSet> dsf;
    std::vector<int> saved_borderclues;
    int diff = DIFF_EASY;

    bool hascenters = true;
    bool hasnoclue = false;

    std::vector<int> blankcounts(static_cast<std::size_t>(w + h), 0);
    std::vector<int> shipcounts(static_cast<std::size_t>(w + h), 0);
    std::vector<int> fleetcount(static_cast<std::size_t>(fleet), 0);

    if (maxdiff >= DIFF_NORMAL) {
        runs.resize(static_cast<std::size_t>(w * h * 2));
        dsf.emplace(w * h + 1);
    }

    for (int i = 0; i < w + h && !hasnoclue; ++i) {
        if (borderclues[static_cast<std::size_t>(i)] == kNoClue)
            hasnoclue = true;
    }

    if (maxdiff >= DIFF_TRICKY && hasnoclue)
        saved_borderclues = borderclues;

    if (maxdiff >= DIFF_HARD)
        tmpgrid.resize(w, h, EMPTY);

    boats_solver_initial();

    while (true) {
        if (boats_validate_full_state(&blankcounts, &shipcounts, &fleetcount,
                                      dsf ? &*dsf : nullptr) != STATUS_INCOMPLETE)
            break;

#ifdef STANDALONE_SOLVER
        if (solver_steps) {
            std::fputs(boats_text_format().c_str(), stdout);
            std::printf("Press any key to continue...\n");
            std::fflush(stdout);
            std::getchar();
        }
#endif

        /* Easy techniques */
        if (hasnoclue && boats_solver_check_fill(blankcounts))
            continue;
        if (boats_solver_check_counts(blankcounts, shipcounts))
            continue;
        if (hascenters && boats_solver_centers_trivial(hascenters))
            continue;
        if (fleetcount[0] == fleetdata[0] &&
            boats_solver_remove_singles(fleetcount))
            continue;

        /* Normal techniques */
        if (maxdiff < DIFF_NORMAL) break;
        diff = std::max(diff, static_cast<int>(DIFF_NORMAL));

        if (hascenters && boats_solver_centers_normal(shipcounts))
            continue;
        if (boats_solver_max_expand_dsf(fleetcount, *dsf))
            continue;
        if (boats_solver_min_expand_dsf(fleetcount, *dsf))
            continue;

        int runcount = boats_collect_runs(runs);

        if (diff < DIFF_TRICKY &&
            boats_solver_find_max_fleet(shipcounts, fleetcount, runs, runcount, true))
            continue;
        if (boats_solver_split_runs(fleetcount, runs, runcount))
            continue;

        /* Tricky techniques */
        if (maxdiff < DIFF_TRICKY) break;
        diff = std::max(diff, static_cast<int>(DIFF_TRICKY));

        if (hasnoclue) {
            hasnoclue = boats_solver_borderclues_fill(blankcounts, shipcounts);
            if (boats_solver_borderclues_last())
                continue;
        }

        if (boats_solver_shared_diagonals(blankcounts, shipcounts))
            continue;
        if (boats_solver_find_max_fleet(shipcounts, fleetcount, runs, runcount, false))
            continue;

        /* Hard techniques */
        if (maxdiff < DIFF_HARD) break;
        diff = std::max(diff, static_cast<int>(DIFF_HARD));

        if (hascenters && boats_solver_centers_attempt(tmpgrid))
            continue;
        if (boats_solver_attempt_ship_rows(tmpgrid, blankcounts))
            continue;
        if (boats_solver_attempt_water_rows(tmpgrid, shipcounts))
            continue;

        break;
    }

    SolveStatus status = boats_validate_full_state(&blankcounts, &shipcounts,
                                                   &fleetcount, nullptr);
    if (status == STATUS_INCOMPLETE)
        diff = -1;
    if (status == STATUS_INVALID)
        diff = -2;

    if (!saved_borderclues.empty())
        borderclues = std::move(saved_borderclues);

    return diff;
}

/* ********* *
 * Generator *
 * ********* */

bool State::boats_generate_fleet(std::optional<Random> rs,
                                 std::vector<BoatsRun> &runs, std::vector<int> &spaces) {
    for (int f = fleet - 1; f >= 0; --f) {
        for (int j = 0; j < fleetdata[static_cast<std::size_t>(f)]; ++j) {
#ifdef STANDALONE_SOLVER
            if (solver_steps) {
                std::fputs(boats_text_format().c_str(), stdout);
                std::printf("Press any key to continue...\n");
                std::fflush(stdout);
                std::getchar();
            }
#endif
            int runcount = boats_collect_runs(runs);
            for (int i = 0; i < runcount; ++i)
                spaces[static_cast<std::size_t>(i)] = i;
            if (rs)
                rs->shuffle(std::span<int>(spaces.data(), static_cast<std::size_t>(runcount)));

            int i = 0;
            for (; i < runcount; ++i) {
                const auto &run = runs[static_cast<std::size_t>(spaces[static_cast<std::size_t>(i)])];
                if (run.ships > 0) continue;
                if (run.len < f + 1) continue;

                int pos = run.start + (rs ? static_cast<int>(rs->upto(static_cast<unsigned long>(run.len - f))) : 0);

                if (run.horizontal) {
                    boats_solver_fill_row(pos, run.row, pos + f, run.row, SHIP_VAGUE);
                    boats_solver_place_water(pos - 1, run.row);
                    boats_solver_place_water(pos + f + 1, run.row);
                    if (f == 0) {
                        boats_solver_place_water(pos, run.row - 1);
                        boats_solver_place_water(pos, run.row + 1);
                    }
                } else {
                    boats_solver_fill_row(run.row, pos, run.row, pos + f, SHIP_VAGUE);
                    boats_solver_place_water(run.row, pos - 1);
                    boats_solver_place_water(run.row, pos + f + 1);
                    if (f == 0) {
                        boats_solver_place_water(run.row - 1, pos);
                        boats_solver_place_water(run.row + 1, pos);
                    }
                }

                boats_adjust_ships();
                break;
            }

            if (i == runcount)
                return false;
        }
    }

    for (int i = 0; i < w * h; ++i) {
        if (grid[i] == EMPTY)
            grid[i] = WATER;
    }

    return true;
}

void State::boats_create_borderclues() {
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            if (is_ship(grid(x, y))) {
                ++borderclues[static_cast<std::size_t>(x)];
                ++borderclues[static_cast<std::size_t>(y + w)];
            }
        }
    }
}

bool State::boats_validate_move(int sx, int sy, int ex, int ey,
                                char from, char to) const {
    if (from == to) return false;

    for (int x = sx; x <= ex; ++x) {
        for (int y = sy; y <= ey; ++y) {
            if (gridclues(x, y) != EMPTY) continue;
            char v = grid(x, y);

            if (from == 'B' && !is_ship(v)) continue;
            if (from == 'W' && v != WATER) continue;
            if (from == '-' && v != EMPTY) continue;
            if (to == 'B' && is_ship(v)) continue;
            if (to == 'W' && v == WATER) continue;
            if (to == '-' && v == EMPTY) continue;
            return true;
        }
    }
    return false;
}

namespace {

/* **************** *
 * Drawing helpers  *
 * **************** */

void boats_draw_ship(Drawing dr, int tx, int ty, double tilesize, char ship, int color) {
    assert(is_ship(ship));
    double off = tilesize / 20.0;
    double cx = tx + (tilesize / 2.0);
    double cy = ty + (tilesize / 2.0);
    double r = (tilesize / 2.0) - (off * 2.0);

    if (ship != SHIP_CENTER && ship != SHIP_VAGUE)
        dr.circle(static_cast<int>(cx), static_cast<int>(cy), static_cast<int>(r), color, color);

    if (ship == SHIP_VAGUE)
        r *= 0.7;

    std::array<int, 8> coords{};
    if (ship == SHIP_CENTER || ship == SHIP_VAGUE) {
        coords[0] = static_cast<int>(cx - r);
        coords[1] = static_cast<int>(cy - r);
        coords[2] = static_cast<int>(cx + r);
        coords[5] = static_cast<int>(cy + r);
    } else if (ship == SHIP_TOP) {
        coords[0] = static_cast<int>(cx - r);
        coords[1] = static_cast<int>(cy);
        coords[2] = static_cast<int>(cx + r);
        coords[5] = static_cast<int>(cy + r);
    } else if (ship == SHIP_BOTTOM) {
        coords[0] = static_cast<int>(cx - r);
        coords[1] = static_cast<int>(cy - r);
        coords[2] = static_cast<int>(cx + r);
        coords[5] = static_cast<int>(cy);
    } else if (ship == SHIP_LEFT) {
        coords[0] = static_cast<int>(cx);
        coords[1] = static_cast<int>(cy - r);
        coords[2] = static_cast<int>(cx + r);
        coords[5] = static_cast<int>(cy + r);
    } else if (ship == SHIP_RIGHT) {
        coords[0] = static_cast<int>(cx - r);
        coords[1] = static_cast<int>(cy - r);
        coords[2] = static_cast<int>(cx);
        coords[5] = static_cast<int>(cy + r);
    }

    if (ship != SHIP_SINGLE) {
        coords[3] = coords[1];
        coords[4] = coords[2];
        coords[6] = coords[0];
        coords[7] = coords[5];
        dr.polygon(coords, color, color);
    }
}

/* Copied from tents.c */
void boats_draw_collision(Drawing dr, int tilesize, int x, int y) {
    std::array<int, 8> coords = {
        x - tilesize * 2 / 5, y,
        x, y - tilesize * 2 / 5,
        x + tilesize * 2 / 5, y,
        x, y + tilesize * 2 / 5
    };
    dr.polygon(coords, COL_COLLISION_ERROR, COL_GRID);

    int xext = tilesize / 16;
    int yext = tilesize * 2 / 5 - (xext * 2 + 2);
    dr.rect(x - xext, y - yext, xext * 2 + 1, yext * 2 + 1 - (xext * 3), COL_COLLISION_TEXT);
    dr.rect(x - xext, y + yext - xext * 2 + 1, xext * 2 + 1, xext * 2, COL_COLLISION_TEXT);
}

int boats_draw_fleet(const Drawing *dr, int w, int y, int fleet,
                     const std::vector<int> &fleetdata,
                     const std::vector<int> *fleetcount,
                     std::vector<int> *oldfc,
                     bool redraw, double tilesize, int print) {
    float fx = kFleetX;
    for (int i = 0; i < fleet; ++i) {
        auto idx = static_cast<std::size_t>(i);
        float fw = fleetdata[idx] * (((i + 1) * kFleetSize) + kFleetMargin);

        if (fx + fw > w + 2 && fx != kFleetX) {
            fx = kFleetX;
            ++y;
        }

        for (int j = 0; j < fleetdata[idx]; ++j) {
            float nfx = ((i + 1) * kFleetSize) + kFleetMargin;

            if (!dr || (!redraw && fleetcount && oldfc && (*fleetcount)[idx] == (*oldfc)[idx])) {
                fx += nfx;
                continue;
            }

            float ofx = fx;
            if (print == -1) {
                dr->update(static_cast<int>(ofx * tilesize), static_cast<int>(y * tilesize),
                           static_cast<int>(nfx * tilesize), static_cast<int>(kFleetSize * tilesize));
                dr->rect(static_cast<int>(ofx * tilesize), static_cast<int>(y * tilesize),
                         static_cast<int>(nfx * tilesize), static_cast<int>(kFleetSize * tilesize),
                         COL_BACKGROUND);
            }

            int bgcol = (print != -1) ? print
                      : (fleetcount ? (j < (*fleetcount)[idx] ? COL_SHIP_FLEET_DONE : COL_SHIP_FLEET)
                                    : COL_SHIP_FLEET);

            for (int k = 0; k <= i; ++k) {
                char ship = (i == 0) ? SHIP_SINGLE
                          : (k == 0) ? SHIP_LEFT
                          : (k == i) ? SHIP_RIGHT : SHIP_CENTER;

                boats_draw_ship(*dr, static_cast<int>(fx * tilesize),
                                static_cast<int>(y * tilesize),
                                tilesize * kFleetSize, ship, bgcol);
                fx += kFleetSize;
            }

            if (print == -1 && fleetcount && j < (*fleetcount)[idx]) {
                int scol = (fleetdata[idx] >= (*fleetcount)[idx])
                               ? COL_SHIP_FLEET_STRIPE
                               : COL_COUNT_ERROR;
                dr->thick_line(2.0f,
                               static_cast<float>(ofx * tilesize + 2.0),
                               static_cast<float>((y + kFleetSize) * tilesize - 2.0),
                               static_cast<float>(fx * tilesize - 2.0),
                               static_cast<float>(y * tilesize + 2.0),
                               scol);
            }

            fx += kFleetMargin;
        }

        if (fleetcount && oldfc)
            (*oldfc)[idx] = (*fleetcount)[idx];
    }

    return y + 1;
}

} // namespace

class BoatsGame final : public Game {
public:
    const char *name() const override { return "Boats"; }
    const char *winhelp_topic() const override { return "games.boats"; }
    const char *htmlhelp_topic() const override { return "boats"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return p.w <= 10 && p.h <= 10;
    }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    bool wants_statusbar() const override { return false; }
    bool is_timed() const override { return false; }
    bool timing_state(const GameState &, GameUI *) const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        const auto &s = kBoatsPresets[kDefaultPreset];
        return std::make_unique<Params>(s.w, s.h, s.fleet, s.diff, s.strip);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kBoatsPresets.size());
        for (const auto &s : kBoatsPresets) {
            std::string title = std::to_string(s.w) + "x" + std::to_string(s.h) +
                                ", size " + std::to_string(s.fleet) + " " +
                                kDiffNames[static_cast<std::size_t>(s.diff)];
            out.push_back({std::move(title),
                           std::make_unique<Params>(s.w, s.h, s.fleet, s.diff, s.strip)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();
        params.fleet = 4;
        params.strip = false;

        params.w = params.h = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;

        if (*p == 'x') {
            ++p;
            params.h = std::atoi(p);
        }
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;

        if (*p == 'f') {
            ++p;
            params.fleet = std::atoi(p);
        }
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;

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

        if (*p == 'S') {
            params.strip = true;
            ++p;
        }

        if (*p == ',')
            params.fleetdata = boats_decode_fleet(p, params.fleet);
        else
            params.fleetdata = boats_default_fleet(params.fleet);
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string out = std::to_string(p.w) + "x" + std::to_string(p.h) +
                          "f" + std::to_string(p.fleet);
        if (full) {
            out.push_back('d');
            out.push_back(kDiffChars[static_cast<std::size_t>(p.diff)]);
        }
        if (full && p.strip)
            out.push_back('S');
        out.push_back(',');
        out += boats_encode_fleet(p.fleetdata, p.fleet);
        return out;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto def = boats_default_fleet(p.fleet);
        std::string fleetstr = (p.fleetdata != def)
            ? boats_encode_fleet(p.fleetdata, p.fleet)
            : std::string();

        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::integer("Fleet size", p.fleet),
            ConfigField::text("Fleet configuration", std::move(fleetstr)),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
            ConfigField::boolean("Remove numbers", p.strip),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        auto ret = std::make_unique<Params>();
        ret->w = std::atoi(cfg[0].sval.c_str());
        ret->h = std::atoi(cfg[1].sval.c_str());
        ret->fleet = std::atoi(cfg[2].sval.c_str());
        ret->diff = cfg[4].selected;
        ret->strip = cfg[5].bval;

        if (ret->fleet < 1 || ret->fleet > 9)
            ret->fleetdata.clear();
        else if (!cfg[3].sval.empty())
            ret->fleetdata = boats_decode_fleet(cfg[3].sval.c_str(), ret->fleet);
        else
            ret->fleetdata = boats_default_fleet(ret->fleet);

        return ret;
    }

    const char *validate_params(const GameParams &gp, bool full) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.w, h = params.h, fleet = params.fleet;

        if (full && params.diff >= DIFFCOUNT) return "Unknown difficulty level";
        if (w > 99) return "Width is too high";
        if (h > 99) return "Height is too high";
        if (fleet < 1) return "Fleet size must be at least 1";
        if (fleet > w && fleet > h)
            return "Fleet size must be smaller than the width and height";
        if (fleet > 9) return "Fleet size must be no more than 9";

        bool any_boat = false;
        for (int i = 0; i < fleet; ++i) {
            if (params.fleetdata[static_cast<std::size_t>(i)]) {
                any_boat = true;
                break;
            }
        }
        if (!any_boat) return "Fleet must contain at least 1 boat";

        if (w < 2) return "Width must be at least 2";
        if (h < 2) return "Height must be at least 2";

        State state = make_blank_state(std::min(w, h), std::max(w, h), fleet, params.fleetdata);
        std::vector<BoatsRun> runs(static_cast<std::size_t>(w * h * 2));
        std::vector<int> spaces(static_cast<std::size_t>(w * h * 2));

#ifdef STANDALONE_SOLVER
        bool temp_steps = solver_steps;
        bool temp_verbose = solver_verbose;
        solver_verbose = false;
        solver_steps = false;
#endif

        const char *ret = nullptr;
        if (!state.boats_generate_fleet(std::nullopt, runs, spaces))
            ret = "Fleet does not fit into the grid";

#ifdef STANDALONE_SOLVER
        solver_verbose = temp_verbose;
        solver_steps = temp_steps;
#endif

        return ret;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.w, h = params.h;
        int diff = params.diff;
        bool strip = params.strip;

        State state = make_blank_state(w, h, params.fleet, params.fleetdata);
        std::vector<BoatsRun> runs(static_cast<std::size_t>(w * h * 2));
        std::vector<int> spaces(static_cast<std::size_t>(w * h * 2));
        Grid2D<char> grid(w, h, EMPTY);
        int attempts = 0;

        while (true) {
            ++attempts;
            if (attempts > kMaxAttempts) {
                attempts = 0;
                if (strip)
                    strip = false;
                else
                    --diff;
                assert(diff >= 0);
            }

            state.gridclues.fill(EMPTY);
            state.grid.fill(EMPTY);
            std::fill(state.borderclues.begin(), state.borderclues.end(), 0);

            while (!state.boats_generate_fleet(rs, runs, spaces))
                state.grid.fill(EMPTY);

            state.boats_create_borderclues();
            grid = state.grid;

            for (int i = 0; i < w * h; ++i)
                spaces[static_cast<std::size_t>(i)] = i;
            rs.shuffle(std::span<int>(spaces.data(), static_cast<std::size_t>(w * h)));
            while (true) {
                if (state.boats_solve_game(DIFF_EASY) != -1)
                    break;
                for (int i = 0; i < w * h; ++i) {
                    int j = spaces[static_cast<std::size_t>(i)];
                    if (state.grid[j] != EMPTY) continue;
                    state.gridclues[j] = grid[j];
                    break;
                }
            }

            rs.shuffle(std::span<int>(spaces.data(), static_cast<std::size_t>(w * h)));
            for (int i = 0; i < w * h; ++i) {
                int j = spaces[static_cast<std::size_t>(i)];
                if (state.gridclues[j] == EMPTY) continue;

                char tempg = state.gridclues[j];
                state.gridclues[j] = EMPTY;
                if (state.boats_solve_game(diff) == -1)
                    state.gridclues[j] = tempg;
            }

            if (strip) {
                for (int i = 0; i < w + h; ++i)
                    spaces[static_cast<std::size_t>(i)] = i;
                rs.shuffle(std::span<int>(spaces.data(), static_cast<std::size_t>(w + h)));

                for (int i = 0; i < w + h; ++i) {
                    auto j = static_cast<std::size_t>(spaces[static_cast<std::size_t>(i)]);
                    if (state.borderclues[j] == kNoClue) continue;

                    int tempb = state.borderclues[j];
                    state.borderclues[j] = kNoClue;
                    if (state.boats_solve_game(diff) == -1)
                        state.borderclues[j] = tempb;
                }

                state.boats_solver_borderclues_last();

                bool any_missing = false;
                for (int i = 0; i < w + h; ++i) {
                    if (state.borderclues[static_cast<std::size_t>(i)] == kNoClue) {
                        any_missing = true;
                        break;
                    }
                }
                if (!any_missing)
                    continue;
            }

            if (state.boats_solve_game(diff) != diff)
                continue;

            break;
        }

        std::string ret;
        for (int i = 0; i < w + h; ++i) {
            int c = state.borderclues[static_cast<std::size_t>(i)];
            if (c == kNoClue)
                ret += "-,";
            else {
                ret += std::to_string(c);
                ret.push_back(',');
            }
        }

        int run = 0;
        for (int i = 0; i < w * h; ++i) {
            if (state.gridclues[i] == EMPTY)
                ++run;
            if (run && (run == 26 || state.gridclues[i] != EMPTY)) {
                ret.push_back(static_cast<char>('a' + (run - 1)));
                run = 0;
            }
            switch (state.gridclues[i]) {
                case WATER:       ret.push_back('W'); break;
                case SHIP_TOP:    ret.push_back('T'); break;
                case SHIP_BOTTOM: ret.push_back('B'); break;
                case SHIP_LEFT:   ret.push_back('L'); break;
                case SHIP_RIGHT:  ret.push_back('R'); break;
                case SHIP_VAGUE:  ret.push_back('V'); break;
                case SHIP_CENTER: ret.push_back('C'); break;
                case SHIP_SINGLE: ret.push_back('S'); break;
            }
        }
        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.w, h = params.h;
        int bcs = 0, gds = 0;
        std::size_t pos = 0;

        while (pos < desc.size()) {
            char ch = desc[pos];
            if (std::isdigit(static_cast<unsigned char>(ch))) {
                ++bcs;
                while (pos < desc.size() && std::isdigit(static_cast<unsigned char>(desc[pos])))
                    ++pos;
            } else if (ch == '-') {
                ++bcs;
                ++pos;
            } else if (ch >= 'a' && ch <= 'z') {
                gds += (ch - 'a') + 1;
                ++pos;
            } else if (ch >= 'A' && ch <= 'Z') {
                switch (ch) {
                    case 'S': case 'V': case 'T': case 'B':
                    case 'C': case 'L': case 'R': case 'W':
                        ++gds;
                        ++pos;
                        break;
                    default:
                        return "Description contains invalid characters";
                }
            } else {
                ++pos;
            }
        }

        if (bcs < w + h) return "Not enough border clues";
        if (bcs > w + h) return "Too many border clues";
        if (gds > w * h) return "Too many grid clues";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        auto state = std::make_unique<State>(
            make_blank_state(params.w, params.h, params.fleet, params.fleetdata));

        std::size_t pos = 0;
        int i = 0, j = 0;
        while (pos < desc.size()) {
            char ch = desc[pos];
            if (std::isdigit(static_cast<unsigned char>(ch))) {
                int num = 0;
                while (pos < desc.size() && std::isdigit(static_cast<unsigned char>(desc[pos]))) {
                    num = num * 10 + (desc[pos] - '0');
                    ++pos;
                }
                state->borderclues[static_cast<std::size_t>(i++)] = num;
            } else if (ch == '-') {
                state->borderclues[static_cast<std::size_t>(i++)] = kNoClue;
                ++pos;
            } else if (ch >= 'a' && ch <= 'z') {
                j += (ch - 'a') + 1;
                ++pos;
            } else if (ch >= 'A' && ch <= 'Z') {
                switch (ch) {
                    case 'S': state->gridclues[j] = SHIP_SINGLE; break;
                    case 'V': state->gridclues[j] = SHIP_VAGUE;  break;
                    case 'T': state->gridclues[j] = SHIP_TOP;    break;
                    case 'B': state->gridclues[j] = SHIP_BOTTOM; break;
                    case 'C': state->gridclues[j] = SHIP_CENTER; break;
                    case 'L': state->gridclues[j] = SHIP_LEFT;   break;
                    case 'R': state->gridclues[j] = SHIP_RIGHT;  break;
                    case 'W': state->gridclues[j] = WATER;       break;
                    default:  assert(!"Invalid character");      break;
                }
                state->grid[j] = is_ship(state->gridclues[j]) ? SHIP_VAGUE : WATER;
                ++j;
                ++pos;
            } else {
                ++pos;
            }
        }
        return state;
    }

    std::optional<std::string> solve(const GameState &orig, const GameState &,
                                     const char *, const char **error) const override {
        State solved = static_cast<const State &>(orig);
        int diff = solved.boats_solve_game(DIFFCOUNT);

        if (diff == -2) {
            if (error) *error = "Puzzle is invalid.";
            return std::nullopt;
        }
        if (diff != -1) {
            for (char &c : solved.grid) {
                if (c == EMPTY) c = WATER;
            }
        }

        std::string ret;
        ret.reserve(static_cast<std::size_t>(solved.w * solved.h + 1));
        ret.push_back('S');
        for (char c : solved.grid)
            ret.push_back(is_ship(c) ? 'B' : (c == WATER ? 'W' : '-'));
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        return static_cast<const State &>(gs).boats_text_format();
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        return std::make_unique<UI>();
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int ox, int oy, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        int w = state.w, h = state.h;
        int gx = (ox - (ds.tilesize / 2)) / ds.tilesize;
        int gy = (oy - (ds.tilesize / 2)) / ds.tilesize;
        if (gx == w) gx = w - 1;
        if (gy == h) gy = h - 1;

        if (button == LEFT_BUTTON || button == MIDDLE_BUTTON || button == RIGHT_BUTTON) {
            if (gx >= 0 && gy >= 0 && gx < w && gy < h) {
                char v = state.grid(gx, gy);
                char from = is_ship(v) ? 'B' : (v == WATER ? 'W' : '-');
                char to = '-';

                if (button == LEFT_BUTTON)
                    to = (from == 'B') ? 'W' : (from == '-' ? 'B' : '-');
                if (button == LEFT_BUTTON && to == 'W')
                    from = '*';
                if (button == RIGHT_BUTTON)
                    to = (from == '-') ? 'W' : '-';
                if (button == MIDDLE_BUTTON)
                    from = '*';

                ui.drag_from = from;
                ui.drag_to = to;
                ui.drag_ok = true;
                ui.dsx = ui.dex = gx;
                ui.dsy = ui.dey = gy;
                ui.cursor = false;

                return MoveResult::ui_update();
            }
        }

        if ((IS_MOUSE_DRAG(button) || IS_MOUSE_RELEASE(button)) && ui.drag_to != 0) {
            if (gx < 0 || gy < 0 || gx >= w || gy >= h) {
                ui.drag_ok = false;
            } else {
                if (std::abs(gx - ui.dsx) < std::abs(gy - ui.dsy))
                    gx = ui.dsx;
                else
                    gy = ui.dsy;

                ui.dex = gx;
                ui.dey = gy;
                ui.drag_ok = true;
            }

            if (IS_MOUSE_RELEASE(button) && ui.drag_ok) {
                char from = ui.drag_from;
                char to = ui.drag_to;
                int xmin = std::min(ui.dsx, ui.dex);
                int xmax = std::max(ui.dsx, ui.dex);
                int ymin = std::min(ui.dsy, ui.dey);
                int ymax = std::max(ui.dsy, ui.dey);

                ui.drag_ok = false;

                if (state.boats_validate_move(xmin, ymin, xmax, ymax, from, to)) {
                    return MoveResult::move(
                        "P" + std::to_string(xmin) + "," + std::to_string(ymin) + "," +
                        std::to_string(xmax) + "," + std::to_string(ymax) + "," +
                        from + "," + to);
                }
            }
            return MoveResult::ui_update();
        }

        if (IS_CURSOR_MOVE(button & ~MOD_MASK)) {
            int cx = ui.cx, cy = ui.cy;
            move_cursor(button & ~MOD_MASK, &ui.cx, &ui.cy, w, h, false, &ui.cursor);

            if (button & (MOD_CTRL | MOD_SHFT)) {
                int xmin = std::min(cx, ui.cx);
                int xmax = std::max(cx, ui.cx);
                int ymin = std::min(cy, ui.cy);
                int ymax = std::max(cy, ui.cy);
                char to = (button & MOD_CTRL) ? ((button & MOD_SHFT) ? '-' : 'B') : 'W';
                char from = (to == '-') ? '*' : '-';

                if (state.boats_validate_move(xmin, ymin, xmax, ymax, from, to)) {
                    return MoveResult::move(
                        "P" + std::to_string(xmin) + "," + std::to_string(ymin) + "," +
                        std::to_string(xmax) + "," + std::to_string(ymax) + "," +
                        from + "," + to);
                }
            }
            return MoveResult::ui_update();
        }

        if (ui.cursor && (button == CURSOR_SELECT || button == CURSOR_SELECT2 || button == '\b')) {
            gx = ui.cx;
            gy = ui.cy;
            char v = state.grid(gx, gy);
            char from = is_ship(v) ? 'B' : (v == WATER ? 'W' : '-');
            char to = '-';

            if (button == CURSOR_SELECT && from == '-') to = 'B';
            if (button == CURSOR_SELECT2 && from == '-') to = 'W';

            if (state.boats_validate_move(gx, gy, gx, gy, from, to)) {
                return MoveResult::move(
                    "P" + std::to_string(gx) + "," + std::to_string(gy) + "," +
                    std::to_string(gx) + "," + std::to_string(gy) + "," +
                    from + "," + to);
            }
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.w, h = state.h;
        std::string mstr(move);

        int sx = 0, sy = 0, ex = 0, ey = 0;
        char from = 0, to = 0;
        if (!mstr.empty() && mstr[0] == 'P' &&
            std::sscanf(mstr.c_str() + 1, "%d,%d,%d,%d,%c,%c", &sx, &sy, &ex, &ey, &from, &to) == 6) {
            auto ret = std::make_unique<State>(state);
            for (int x = sx; x <= ex; ++x) {
                for (int y = sy; y <= ey; ++y) {
                    if (state.gridclues(x, y) == EMPTY) {
                        char v = ret->grid(x, y);
                        if (is_ship(v) && from != 'B' && from != '*') continue;
                        if (v == EMPTY && from != '-' && from != '*') continue;
                        if (v == WATER && from != 'W' && from != '*') continue;

                        ret->grid(x, y) = (to == 'B') ? SHIP_VAGUE : (to == 'W' ? WATER : EMPTY);
                    }
                }
            }

            ret->boats_adjust_ships();
            if (ret->boats_validate_state() == STATUS_COMPLETE)
                ret->completed = true;
            return ret;
        }

        if (!mstr.empty() && mstr[0] == 'S') {
            auto ret = std::make_unique<State>(state);
            const char *p = mstr.c_str() + 1;
            for (int i = 0; i < w * h; ++i) {
                if (!*p || !(*p == 'W' || *p == 'B' || *p == '-'))
                    return nullptr;
                ret->grid[i] = (*p == 'B') ? SHIP_VAGUE : (*p == 'W' ? WATER : EMPTY);
                ++p;
            }

            ret->boats_adjust_ships();
            if (ret->boats_validate_state() == STATUS_COMPLETE)
                ret->completed = true;
            ret->cheated = ret->completed;
            return ret;
        }

        return nullptr;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3];
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND]        = {bg[0], bg[1], bg[2]};
        ret[COL_GRID]              = {0.0f, 0.0f, 0.0f};
        ret[COL_WATER]             = {0.5f, 0.7f, 1.0f};
        ret[COL_CURSOR_A]          = {0.0f, 0.0f, 0.0f};
        ret[COL_CURSOR_B]          = {1.0f, 1.0f, 1.0f};
        ret[COL_SHIP_CLUE]         = {0.1f, 0.1f, 0.1f};
        ret[COL_SHIP_GUESS]        = {0.0f, 0.0f, 0.0f};
        ret[COL_SHIP_ERROR]        = {0.8f, 0.0f, 0.0f};
        ret[COL_SHIP_FLEET]        = {0.0f, 0.5f, 0.0f};
        ret[COL_SHIP_FLEET_DONE]   = {0.7f, 0.7f, 0.7f};
        ret[COL_SHIP_FLEET_STRIPE] = {0.0f, 0.0f, 0.0f};
        ret[COL_COUNT]             = {0.0f, 0.0f, 0.0f};
        ret[COL_COUNT_ERROR]       = {1.0f, 0.0f, 0.0f};
        ret[COL_COLLISION_ERROR]   = {1.0f, 0.0f, 0.0f};
        ret[COL_COLLISION_TEXT]    = {1.0f, 1.0f, 1.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->border.assign(static_cast<std::size_t>(state.w + state.h), 0);
        ds->oldborder.assign(static_cast<std::size_t>(state.w + state.h), 0);
        ds->fleetcount.assign(static_cast<std::size_t>(state.fleet), 0);
        ds->oldfleetcount.assign(static_cast<std::size_t>(state.fleet), 0);
        ds->gridfs.resize(state.w, state.h, 0);
        ds->oldgridfs.resize(state.w, state.h, 0);
        ds->grid.resize(state.w, state.h, 0);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        int tilesize = ds.tilesize;
        int w = state.w, h = state.h;
        int xmin = std::min(ui.dsx, ui.dex);
        int xmax = std::max(ui.dsx, ui.dex);
        int ymin = std::min(ui.dsy, ui.dey);
        int ymax = std::max(ui.dsy, ui.dey);
        bool redraw = ds.redraw;
        bool flash = (flashtime > 0.0f) ? ((static_cast<int>(flashtime / kFlashFrame) & 1) != 0) : false;

        if (redraw) {
            dr.rect(0, 0, (w + 2) * tilesize, (h + 2) * tilesize + ds.fleeth, COL_BACKGROUND);
            dr.update(0, 0, (w + 2) * tilesize, (h + 2) * tilesize + ds.fleeth);
        }

        state.boats_count_ships(nullptr, nullptr, &ds.border);
        state.boats_check_fleet(&ds.fleetcount, &ds.gridfs);

        /* Draw column numbers */
        int ty = static_cast<int>((h + 1) * tilesize + (0.5 * tilesize));
        for (int x = 0; x < w; ++x) {
            auto ux = static_cast<std::size_t>(x);
            if (state.borderclues[ux] == kNoClue || (!redraw && ds.border[ux] == ds.oldborder[ux]))
                continue;

            int tx = (x + 1) * tilesize;
            int bgcol = (ds.border[ux] == STATUS_INVALID) ? COL_COUNT_ERROR : COL_COUNT;
            dr.rect(tx - (tilesize / 2), ty - (tilesize / 2), tilesize, tilesize, COL_BACKGROUND);
            dr.update(tx - (tilesize / 2), ty - (tilesize / 2), tilesize, tilesize);
            dr.text(tx, ty, FONT_VARIABLE, tilesize / 2, ALIGN_HCENTRE | ALIGN_VNORMAL,
                    bgcol, std::to_string(state.borderclues[ux]));
            ds.oldborder[ux] = ds.border[ux];
        }

        /* Draw row numbers */
        int tx = static_cast<int>((w + 1) * tilesize + (0.5 * tilesize));
        for (int y = 0; y < h; ++y) {
            auto uy = static_cast<std::size_t>(y + w);
            if (state.borderclues[uy] == kNoClue || (!redraw && ds.border[uy] == ds.oldborder[uy]))
                continue;

            int rty = (y + 1) * tilesize;
            int bgcol = (ds.border[uy] == STATUS_INVALID) ? COL_COUNT_ERROR : COL_COUNT;
            dr.rect(tx - (tilesize / 2), rty - (tilesize / 2), tilesize, tilesize, COL_BACKGROUND);
            dr.update(tx - (tilesize / 2), rty - (tilesize / 2), tilesize, tilesize);
            dr.text(tx, rty, FONT_VARIABLE, tilesize / 2, ALIGN_VCENTRE | ALIGN_HRIGHT,
                    bgcol, std::to_string(state.borderclues[uy]));
            ds.oldborder[uy] = ds.border[uy];
        }

        state.boats_validate_gridclues(&ds.gridfs);
        state.boats_check_collision(&ds.gridfs);

        /* Invalidate squares near change in collision */
        for (int x = 0; x < w - 1; ++x) {
            for (int y = 0; y < h - 1; ++y) {
                if ((ds.oldgridfs(x, y) & FE_COLLISION) != (ds.gridfs(x, y) & FE_COLLISION)) {
                    ds.grid(x, y + 1) = -1;
                    ds.grid(x + 1, y) = -1;
                    ds.grid(x + 1, y + 1) = -1;
                }
            }
        }

        /* Draw ships and water clues */
        for (int x = 0; x < w; ++x) {
            for (int y = 0; y < h; ++y) {
                int stx = static_cast<int>(x * tilesize + (0.5 * tilesize));
                int sty = static_cast<int>(y * tilesize + (0.5 * tilesize));

                if (flashtime == 0.0f && ui.cursor && ui.cx == x && ui.cy == y)
                    ds.gridfs(x, y) |= FD_CURSOR;
                else
                    ds.gridfs(x, y) &= ~FD_CURSOR;

                char ship = (state.gridclues(x, y) != EMPTY) ? state.gridclues(x, y)
                                                             : state.grid(x, y);

                if (ui.drag_ok && x >= xmin && x <= xmax && y >= ymin && y <= ymax &&
                    state.gridclues(x, y) == EMPTY &&
                    (ui.drag_from == '*' ||
                     (ui.drag_from == '-' && ship == EMPTY) ||
                     (ui.drag_from == 'W' && ship == WATER) ||
                     (ui.drag_from == 'B' && is_ship(ship)))) {
                    ship = (ui.drag_to == 'B') ? SHIP_VAGUE : (ui.drag_to == 'W' ? WATER : EMPTY);
                }

                if (redraw || flash != ds.oldflash || ds.oldgridfs(x, y) != ds.gridfs(x, y) ||
                    ds.grid(x, y) != static_cast<int>(ship)) {
                    dr.update(stx, sty, tilesize + 1, tilesize + 1);
                    ds.oldgridfs(x, y) = ds.gridfs(x, y);
                    ds.grid(x, y) = ship;

                    int bgcol = (ship != EMPTY) ? COL_WATER : COL_BACKGROUND;
                    dr.rect(stx, sty, tilesize, tilesize, bgcol);
                    dr.rect_outline(stx, sty, tilesize + 1, tilesize + 1, COL_GRID);

                    if (!flash && is_ship(ship)) {
                        int scol = (ds.gridfs(x, y) & FE_MISMATCH) ? COL_SHIP_ERROR
                                 : (state.gridclues(x, y) == EMPTY) ? COL_SHIP_GUESS
                                 : COL_SHIP_CLUE;
                        boats_draw_ship(dr, stx, sty, tilesize + 1, ship, scol);
                    } else if (!flash && state.gridclues(x, y) == WATER) {
                        dr.text(stx + tilesize / 2, static_cast<int>(sty + tilesize * 0.42f),
                                FONT_VARIABLE, tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE,
                                COL_GRID, "~");
                        dr.text(stx + tilesize / 2, static_cast<int>(sty + tilesize * 0.58f),
                                FONT_VARIABLE, tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE,
                                COL_GRID, "~");
                    }

                    if (is_ship(ship) && (ds.gridfs(x, y) & FE_FLEET)) {
                        dr.text(stx + tilesize / 2, sty + tilesize / 2,
                                FONT_VARIABLE, tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE,
                                COL_COUNT_ERROR, "?");
                    }

                    if (ds.gridfs(x, y) & FD_CURSOR) {
                        int coff = tilesize / 8;
                        int ccol = (state.grid(x, y) == EMPTY) ? COL_CURSOR_A : COL_CURSOR_B;
                        dr.rect_outline(stx + coff, sty + coff,
                                        tilesize - coff * 2 + 1, tilesize - coff * 2 + 1, ccol);
                    }
                }
            }
        }

        /* Draw collisions */
        for (int x = 0; x < w - 1; ++x) {
            for (int y = 0; y < h - 1; ++y) {
                if (ds.gridfs(x, y) & FE_COLLISION) {
                    boats_draw_collision(dr, tilesize,
                                         static_cast<int>((x + 1.5f) * tilesize),
                                         static_cast<int>((y + 1.5f) * tilesize));
                }
            }
        }

        /* Draw fleet */
        boats_draw_fleet(&dr, w, h + 2, state.fleet, state.fleetdata,
                         &ds.fleetcount, &ds.oldfleetcount, redraw, tilesize, -1);

        ds.redraw = false;
        ds.oldflash = flash;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cursor) {
            *x = static_cast<int>((ui.cx + 0.5) * ds.tilesize);
            *y = static_cast<int>((ui.cy + 0.5) * ds.tilesize);
            *w = *h = ds.tilesize;
        }
    }

    void set_size(Drawing, GameDrawState &gds,
                  const GameParams &gp, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &params = static_cast<const Params &>(gp);
        ds.tilesize = tilesize;
        ds.fleeth = boats_draw_fleet(nullptr, params.w, 0, params.fleet,
                                     params.fleetdata, nullptr, nullptr,
                                     false, tilesize, -1) * tilesize;
        ds.redraw = true;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &params = static_cast<const Params &>(gp);
        x = (params.w + 2) * tilesize;
        int fh = boats_draw_fleet(nullptr, params.w, 0, params.fleet,
                                  params.fleetdata, nullptr, nullptr,
                                  false, tilesize, -1);
        y = (params.h + 2 + fh) * tilesize;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        if (!oldstate.completed && newstate.completed &&
            !oldstate.cheated && !newstate.cheated)
            return kFlashTime;
        return 0.0f;
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *ui,
                    float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 700, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.w, h = state.h;
        bool solution = false;
        int ink = dr.print_mono_colour( 0);

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int tx = x * tilesize + (tilesize / 2);
                int ty = y * tilesize + (tilesize / 2);
                dr.rect_outline(tx, ty, tilesize + 1, tilesize + 1, ink);

                if (state.gridclues(x, y) == WATER) {
                    dr.text(tx + tilesize / 2, static_cast<int>(ty + tilesize * 0.42f),
                            FONT_VARIABLE, tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE, ink, "~");
                    dr.text(tx + tilesize / 2, static_cast<int>(ty + tilesize * 0.58f),
                            FONT_VARIABLE, tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE, ink, "~");
                } else if (is_ship(state.grid(x, y))) {
                    char ship = (state.gridclues(x, y) != EMPTY) ? state.gridclues(x, y)
                                                                 : state.grid(x, y);
                    boats_draw_ship(dr, tx, ty, tilesize + 1, ship, ink);
                }

                if (state.gridclues(x, y) == EMPTY && is_ship(state.grid(x, y)))
                    solution = true;
            }
        }

        int rtx = static_cast<int>((w + 1) * tilesize + (0.5 * tilesize));
        for (int y = 0; y < h; ++y) {
            auto uy = static_cast<std::size_t>(y + w);
            if (state.borderclues[uy] == kNoClue) continue;
            dr.text(rtx, (y + 1) * tilesize, FONT_VARIABLE, tilesize / 2,
                    ALIGN_VCENTRE | ALIGN_HRIGHT, ink, std::to_string(state.borderclues[uy]));
        }

        int cty = static_cast<int>((h + 1) * tilesize + (0.5 * tilesize));
        for (int x = 0; x < w; ++x) {
            auto ux = static_cast<std::size_t>(x);
            if (state.borderclues[ux] == kNoClue) continue;
            dr.text((x + 1) * tilesize, cty, FONT_VARIABLE, tilesize / 2,
                    ALIGN_HCENTRE | ALIGN_VNORMAL, ink, std::to_string(state.borderclues[ux]));
        }

        if (!solution) {
            boats_draw_fleet(&dr, w, h + 2, state.fleet, state.fleetdata,
                             nullptr, nullptr, false, tilesize, ink);
        }
    }
};

} // namespace puzzles::boats_game

PUZZLES_REGISTER_GAME(boats, puzzles::boats_game::BoatsGame)

/* ***************** *
 * Standalone solver *
 * ***************** */

#ifdef STANDALONE_SOLVER

static const char *quis = nullptr;

static void usage_exit(const char *msg) {
    if (msg)
        std::fprintf(stderr, "%s: %s\n", quis, msg);
    std::fprintf(stderr,
                 "Usage: %s [-v | -s] [--seed SEED] <params> | [game_id [game_id ...]]\n",
                 quis);
    std::exit(1);
}

int main(int argc, char *argv[]) {
    using namespace puzzles;
    using namespace puzzles::boats_game;

    BoatsGame game;
    std::time_t seed = std::time(nullptr);
    std::unique_ptr<GameParams> params;
    char *id = nullptr, *desc = nullptr;

    quis = argv[0];

    while (--argc > 0) {
        char *p = *++argv;
        if (std::string_view(p) == "--seed") {
            if (argc == 0)
                usage_exit("--seed needs an argument");
            seed = static_cast<std::time_t>(std::atoi(*++argv));
            --argc;
        } else if (std::string_view(p) == "-v") {
            solver_verbose = true;
        } else if (std::string_view(p) == "-s") {
            solver_verbose = true;
            solver_steps = true;
        } else if (*p == '-') {
            usage_exit("unrecognised option");
        } else {
            id = p;
        }
    }

    if (id) {
        desc = std::strchr(id, ':');
        if (desc)
            *desc++ = '\0';

        params = game.default_params();
        game.decode_params(*params, id);
        if (const char *err = game.validate_params(*params, true)) {
            std::fprintf(stderr, "Parameters are invalid\n");
            std::fprintf(stderr, "%s: %s", argv[0], err);
            std::exit(1);
        }
    }

    if (!desc) {
        solver_steps = false;
        puzzles::RandomState rs(reinterpret_cast<const char *>(&seed), sizeof(std::time_t));
        if (!params)
            params = game.default_params();
        std::printf("Generating puzzle with parameters %s\n",
                    game.encode_params(*params, true).c_str());
        std::optional<std::string> aux;
        std::string desc_gen = game.new_desc(*params, Random(rs), aux, false);

        auto st = game.new_game(nullptr, *params, desc_gen);
        std::fputs(game.text_format(*st).c_str(), stdout);
        std::printf("Game ID: %s\n", desc_gen.c_str());
    } else {
        if (const char *err = game.validate_desc(*params, desc)) {
            std::fprintf(stderr, "Description is invalid\n");
            std::fprintf(stderr, "%s", err);
            std::exit(1);
        }

        auto gs = game.new_game(nullptr, *params, desc);
        auto &input = static_cast<State &>(*gs);
        int maxdiff = input.boats_solve_game(DIFFCOUNT);

        if (maxdiff != -2) {
            std::fputs(game.text_format(input).c_str(), stdout);
            if (maxdiff >= 0)
                std::printf("Difficulty: %s\n", kDiffNames[static_cast<std::size_t>(maxdiff)]);
        }
        if (maxdiff == -1)
            std::printf("No solution found.\n");
        if (maxdiff == -2)
            std::printf("Puzzle is invalid.\n");
    }

    return 0;
}

#endif
