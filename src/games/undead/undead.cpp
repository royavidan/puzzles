/*
 * undead.cpp: Implementation of Haunted Mirror Mazes
 *
 * http://www.janko.at/Raetsel/Spukschloss/index.htm
 *
 * Puzzle definition is the total number of each monster type, the
 * grid definition, and the list of sightings (clockwise, starting
 * from top left corner)
 *
 * Example: (Janko puzzle No. 1,
 * http://www.janko.at/Raetsel/Spukschloss/001.a.htm )
 *
 *   Ghosts: 0 Vampires: 2 Zombies: 6
 *
 *     2 1 1 1
 *   1 \ \ . / 2
 *   0 \ . / . 2
 *   0 / . / . 2
 *   3 . . . \ 2
 *     3 3 2 2
 *
 *  would be encoded into:
 *     4x4:0,2,6,LLaRLaRaRaRdL,2,1,1,1,2,2,2,2,2,2,3,3,3,0,0,1
 *
 *  Additionally, the game description can contain monsters fixed at a
 *  certain grid position. The internal generator does not (yet) use
 *  this feature, but this is needed to enter puzzles like Janko No.
 *  14, which is encoded as:
 *  8x5:12,12,0,LaRbLaRaLaRLbRaVaVaGRaRaRaLbLaRbRLb,0,2,0,2,2,1,2,1,3,1,0,1,8,4,3,0,0,2,3,2,7,2,1,6,2,1
 */

#include "puzzles/game.hpp"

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
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::undead_game {

constexpr int kPreferredTileSize = 64;
constexpr float kFlashTime = 0.7f;
constexpr float kDigitWidth = 0.6f;

enum Colour {
    COL_BACKGROUND,
    COL_GRID,
    COL_TEXT,
    COL_ERROR,
    COL_HIGHLIGHT,
    COL_FLASH,
    COL_GHOST,
    COL_ZOMBIE,
    COL_VAMPIRE,
    COL_DONE,
    NCOLOURS
};

enum PrefItem {
    PREF_PENCIL_KEEP_HIGHLIGHT,
    PREF_MONSTERS,
    PREF_COUNT_STYLE,
    N_PREF_ITEMS
};

enum CountStyle {
    COUNT_STYLE_TOTAL,
    COUNT_STYLE_REMAINING,
    COUNT_STYLE_PLACED_TOTAL, // placed/total
    N_COUNT_STYLE,
    COUNT_STYLE_DEFAULT = COUNT_STYLE_TOTAL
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

// Cell states
enum CellType {
    CELL_EMPTY,
    CELL_MIRROR_L,
    CELL_MIRROR_R,
    CELL_GHOST,
    CELL_VAMPIRE,
    CELL_ZOMBIE,
    CELL_UNDEF
};

// Grid walk directions
enum Direction {
    DIRECTION_NONE,
    DIRECTION_UP,
    DIRECTION_RIGHT,
    DIRECTION_LEFT,
    DIRECTION_DOWN
};

struct Params : Cloneable<Params, GameParams> {
    int w = 4;
    int h = 4;
    int diff = DIFF_NORMAL;

    Params() = default;
    Params(int w_, int h_, int diff_) : w(w_), h(h_), diff(diff_) {}
};

struct PresetSpec {
    int w;
    int h;
    int diff;
};

constexpr std::array<PresetSpec, 8> kPresets = {{
    {4, 4, DIFF_EASY},
    {4, 4, DIFF_NORMAL},
    {4, 4, DIFF_TRICKY},
    {5, 5, DIFF_EASY},
    {5, 5, DIFF_NORMAL},
    {5, 5, DIFF_TRICKY},
    {7, 7, DIFF_EASY},
    {7, 7, DIFF_NORMAL},
}};

constexpr int kDefaultPreset = 1;

struct Path {
    int length = 0;
    std::vector<int> p;
    int grid_start = -1;
    int grid_end = -1;
    int num_monsters = 0;
    std::vector<int> mapping;
    int sightings_start = 0;
    int sightings_end = 0;
    std::vector<int> xy;
};

struct Common {
    Params params;
    int wh = 0;
    int num_ghosts = 0;
    int num_vampires = 0;
    int num_zombies = 0;
    int num_total = 0;
    int num_paths = 0;
    std::vector<Path> paths;
    std::vector<int> grid;
    std::vector<int> xinfo;
    std::vector<bool> fixed;
};

struct State : Cloneable<State, GameState> {
    std::shared_ptr<Common> common;
    std::vector<int> guess;
    std::vector<unsigned char> pencils;
    std::vector<bool> cell_errors;
    std::vector<bool> hint_errors;
    std::vector<bool> hints_done;
    std::array<bool, 3> count_errors = {false, false, false};
    bool solved = false;
    bool cheated = false;

    void make_paths();
    void get_unique(int counter, Random rs);
    int count_monsters(int &cGhost, int &cVampire, int &cZombie) const noexcept;
    bool check_numbers(const std::vector<int> &g) const noexcept;
    bool solve_iterative(const std::vector<Path> &paths);
    bool solve_bruteforce(const std::vector<Path> &paths);
    bool is_clue(int x, int y) const noexcept;
    int clue_index(int x, int y) const noexcept;
    bool check_numbers_draw(const std::vector<int> &g) noexcept;
    bool check_path_solution(int p) noexcept;
};

struct UI : GameUI {
    int hx = 0;
    int hy = 0;
    bool hshow = false;
    bool hpencil = false;
    bool hcursor = false;
    bool ascii = false;
    bool pencil_keep_highlight = false;
    int count_style = COUNT_STYLE_DEFAULT;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    bool started = false;
    bool solved = false;
    int w = 0;
    int h = 0;

    std::vector<int> monsters;
    std::vector<unsigned char> pencils;

    std::array<bool, 3> count_errors = {false, false, false};
    std::array<int, 3> count_placed = {0, 0, 0};
    std::vector<bool> cell_errors;
    std::vector<bool> hint_errors;
    std::vector<bool> hints_done;

    int hx = 0;
    int hy = 0;
    bool hshow = false;
    bool hpencil = false;
    bool hflash = false;
    bool ascii = false;
    int count_style = COUNT_STYLE_DEFAULT;

    int count_fontsize = 0;
    int count_w = 0;
    int count_gap = 0;
    int count_padding = 0;

    std::string minus_sign = "-";

    int border() const noexcept { return tilesize / 4; }
    int count_msize() const noexcept { return 2 * tilesize / 3; }
    int count_gap_pref() const noexcept { return tilesize / 3; }
    int count_fontsize_pref() const noexcept { return tilesize / 2; }
    int count_padding_pref() const noexcept { return tilesize / 10; }
    int count_x(int c) const noexcept {
        return border() + ((w + 2) * tilesize - count_w) / 2 + (c - 1) * (count_gap + count_w);
    }
    int count_y() const noexcept { return border(); }
    int count_h() const noexcept { return tilesize; }
};

namespace {

std::unique_ptr<State> make_empty_state(const Params &params) {
    auto state = std::make_unique<State>();
    auto common = std::make_shared<Common>();

    common->params = params;
    common->wh = (params.w + 2) * (params.h + 2);
    common->num_paths = params.w + params.h;
    common->grid.assign(static_cast<std::size_t>(common->wh), 0);
    common->xinfo.assign(static_cast<std::size_t>(common->wh), 0);
    common->paths.resize(static_cast<std::size_t>(common->num_paths));

    for (auto &path : common->paths) {
        path.p.assign(static_cast<std::size_t>(common->wh), 0);
        path.xy.assign(static_cast<std::size_t>(common->wh), 0);
        path.mapping.assign(static_cast<std::size_t>(common->wh), 0);
    }

    state->common = std::move(common);
    state->cell_errors.assign(static_cast<std::size_t>(state->common->wh), false);
    state->hint_errors.assign(static_cast<std::size_t>(2 * state->common->num_paths), false);
    state->hints_done.assign(static_cast<std::size_t>(2 * state->common->num_paths), false);
    return state;
}

int range2grid(int rangeno, int width, int height, int &x, int &y) noexcept {
    if (rangeno < 0) {
        x = 0; y = 0;
        return DIRECTION_NONE;
    }
    if (rangeno < width) {
        x = rangeno + 1; y = 0;
        return DIRECTION_DOWN;
    }
    rangeno -= width;
    if (rangeno < height) {
        x = width + 1; y = rangeno + 1;
        return DIRECTION_LEFT;
    }
    rangeno -= height;
    if (rangeno < width) {
        x = width - rangeno; y = height + 1;
        return DIRECTION_UP;
    }
    rangeno -= width;
    if (rangeno < height) {
        x = 0; y = height - rangeno;
        return DIRECTION_RIGHT;
    }
    x = 0; y = 0;
    return DIRECTION_NONE;
}

int grid2range(int x, int y, int w, int h) noexcept {
    if (x > 0 && x < w + 1 && y > 0 && y < h + 1) return -1;
    if (x < 0 || x > w + 1 || y < 0 || y > h + 1) return -1;
    if ((x == 0 || x == w + 1) && (y == 0 || y == h + 1)) return -1;
    if (y == 0) return x - 1;
    if (x == w + 1) return y - 1 + w;
    if (y == h + 1) return 2 * w + h - x;
    return 2 * (w + h) - y;
}

void num2grid(int num, int width, int &x, int &y) noexcept {
    x = 1 + (num % width);
    y = 1 + (num / width);
}

} // namespace

void State::make_paths() {
    auto &cmn = *common;
    const int pw = cmn.params.w;
    const int ph = cmn.params.h;
    const int stride = pw + 2;
    int count = 0;

    for (int i = 0; i < 2 * (pw + ph); ++i) {
        bool found = false;
        for (int j = 0; j < count; ++j) {
            if (i == cmn.paths[j].grid_end) {
                found = true;
                break;
            }
        }
        if (found) continue;

        auto &path = cmn.paths[count];
        path.grid_start = i;
        int x = 0, y = 0;
        int dir = range2grid(i, pw, ph, x, y);
        path.sightings_start = cmn.grid[x + y * stride];

        while (true) {
            if      (dir == DIRECTION_DOWN)  ++y;
            else if (dir == DIRECTION_LEFT)  --x;
            else if (dir == DIRECTION_UP)    --y;
            else if (dir == DIRECTION_RIGHT) ++x;

            int r = grid2range(x, y, pw, ph);
            if (r != -1) {
                path.grid_end = r;
                path.sightings_end = cmn.grid[x + y * stride];
                break;
            }

            int cell = cmn.grid[x + y * stride];
            path.xy[path.length] = x + y * stride;
            if (cell == CELL_MIRROR_L) {
                path.p[path.length] = -1;
                if      (dir == DIRECTION_DOWN)  dir = DIRECTION_RIGHT;
                else if (dir == DIRECTION_LEFT)  dir = DIRECTION_UP;
                else if (dir == DIRECTION_UP)    dir = DIRECTION_LEFT;
                else if (dir == DIRECTION_RIGHT) dir = DIRECTION_DOWN;
            } else if (cell == CELL_MIRROR_R) {
                path.p[path.length] = -1;
                if      (dir == DIRECTION_DOWN)  dir = DIRECTION_LEFT;
                else if (dir == DIRECTION_LEFT)  dir = DIRECTION_DOWN;
                else if (dir == DIRECTION_UP)    dir = DIRECTION_RIGHT;
                else if (dir == DIRECTION_RIGHT) dir = DIRECTION_UP;
            } else {
                path.p[path.length] = cmn.xinfo[x + y * stride];
            }
            ++path.length;
        }

        // Count unique monster entries in each path
        path.num_monsters = 0;
        for (int j = 0; j < cmn.num_total; ++j) {
            int nm = 0;
            for (int k = 0; k < path.length; ++k)
                if (path.p[k] == j) ++nm;
            if (nm > 0) ++path.num_monsters;
        }

        // Generate mapping vector
        int c = 0;
        for (int p = 0; p < path.length; ++p) {
            int m = path.p[p];
            if (m == -1) continue;
            bool dup = false;
            for (int j = 0; j < c; ++j)
                if (path.mapping[j] == m) dup = true;
            if (!dup) path.mapping[c++] = m;
        }
        ++count;
    }
}

namespace {

struct GuessLoop {
    std::vector<int> guess;
    std::vector<int> possible;

    static int first_guess(int mask) noexcept {
        switch (mask) {
            case 1: case 3: case 5: case 7: return 1;
            case 2: case 6: return 2;
            case 4: return 4;
            default: return 0;
        }
    }
};

bool next_list(GuessLoop &g, int pos) noexcept {
    if (pos == 0) {
        if ((g.guess[pos] == 1 && g.possible[pos] == 1) ||
            (g.guess[pos] == 2 && (g.possible[pos] == 3 || g.possible[pos] == 2)) ||
            g.guess[pos] == 4)
            return false;
        if (g.guess[pos] == 1 && (g.possible[pos] == 3 || g.possible[pos] == 7)) {
            g.guess[pos] = 2; return true;
        }
        if (g.guess[pos] == 1 && g.possible[pos] == 5) {
            g.guess[pos] = 4; return true;
        }
        if (g.guess[pos] == 2 && (g.possible[pos] == 6 || g.possible[pos] == 7)) {
            g.guess[pos] = 4; return true;
        }
    }

    if (g.guess[pos] == 1) {
        if (g.possible[pos] == 1) return next_list(g, pos - 1);
        if (g.possible[pos] == 3 || g.possible[pos] == 7) {
            g.guess[pos] = 2; return true;
        }
        if (g.possible[pos] == 5) {
            g.guess[pos] = 4; return true;
        }
    }

    if (g.guess[pos] == 2) {
        if (g.possible[pos] == 2) return next_list(g, pos - 1);
        if (g.possible[pos] == 3) {
            g.guess[pos] = 1; return next_list(g, pos - 1);
        }
        if (g.possible[pos] == 6 || g.possible[pos] == 7) {
            g.guess[pos] = 4; return true;
        }
    }

    if (g.guess[pos] == 4) {
        if (g.possible[pos] == 5 || g.possible[pos] == 7) {
            g.guess[pos] = 1; return next_list(g, pos - 1);
        }
        if (g.possible[pos] == 6) {
            g.guess[pos] = 2; return next_list(g, pos - 1);
        }
        if (g.possible[pos] == 4) return next_list(g, pos - 1);
    }
    return false;
}

} // namespace

void State::get_unique(int counter, Random rs) {
    const auto &path = common->paths[counter];
    const int len = path.num_monsters;

    GuessLoop path_guess;
    path_guess.guess.assign(static_cast<std::size_t>(len), 0);
    path_guess.possible.assign(static_cast<std::size_t>(len), 0);

    for (int p = 0; p < len; ++p) {
        path_guess.possible[p] = guess[path.mapping[p]];
        path_guess.guess[p] = GuessLoop::first_guess(path_guess.possible[p]);
    }

    struct ViewEntry {
        std::vector<int> guess;
        int start_view = 0;
        int end_view = 0;
    };

    std::vector<ViewEntry> views;
    const int pathlimit = path.length + 1;
    std::vector<int> view_count(static_cast<std::size_t>(pathlimit * pathlimit), 0);

    do {
        bool mirror = false;
        int start_view = 0;
        for (int p = 0; p < path.length; ++p) {
            if (path.p[p] == -1) {
                mirror = true;
            } else {
                for (int i = 0; i < len; ++i) {
                    if (path.p[p] == path.mapping[i]) {
                        if (path_guess.guess[i] == 1 && mirror) ++start_view;
                        if (path_guess.guess[i] == 2 && !mirror) ++start_view;
                        if (path_guess.guess[i] == 4) ++start_view;
                        break;
                    }
                }
            }
        }

        mirror = false;
        int end_view = 0;
        for (int p = path.length - 1; p >= 0; --p) {
            if (path.p[p] == -1) {
                mirror = true;
            } else {
                for (int i = 0; i < len; ++i) {
                    if (path.p[p] == path.mapping[i]) {
                        if (path_guess.guess[i] == 1 && mirror) ++end_view;
                        if (path_guess.guess[i] == 2 && !mirror) ++end_view;
                        if (path_guess.guess[i] == 4) ++end_view;
                        break;
                    }
                }
            }
        }

        assert(start_view >= 0 && start_view < pathlimit);
        assert(end_view >= 0 && end_view < pathlimit);
        int idx = start_view * pathlimit + end_view;
        view_count[idx]++;
        if (view_count[idx] == 1) {
            views.push_back({path_guess.guess, start_view, end_view});
        }
    } while (next_list(path_guess, len - 1));

    std::vector<const ViewEntry *> single_views;
    for (const auto &v : views) {
        if (view_count[v.start_view * pathlimit + v.end_view] == 1)
            single_views.push_back(&v);
    }

    if (!single_views.empty()) {
        int c = static_cast<int>(rs.upto(static_cast<unsigned long>(single_views.size())));
        const auto &chosen = *single_views[c];
        for (int i = 0; i < len; ++i)
            guess[path.mapping[i]] = chosen.guess[i];
    }
}

int State::count_monsters(int &cGhost, int &cVampire, int &cZombie) const noexcept {
    int cNone = 0;
    cGhost = cVampire = cZombie = 0;
    for (int i = 0; i < common->num_total; ++i) {
        if      (guess[i] == 1) ++cGhost;
        else if (guess[i] == 2) ++cVampire;
        else if (guess[i] == 4) ++cZombie;
        else ++cNone;
    }
    return cNone;
}

bool State::check_numbers(const std::vector<int> &g) const noexcept {
    int count_ghosts = 0, count_vampires = 0, count_zombies = 0;
    for (int i = 0; i < common->num_total; ++i) {
        if (g[i] == 1) ++count_ghosts;
        if (g[i] == 2) ++count_vampires;
        if (g[i] == 4) ++count_zombies;
    }
    if (count_ghosts   > common->num_ghosts)   return false;
    if (count_vampires > common->num_vampires) return false;
    if (count_zombies  > common->num_zombies)  return false;
    return true;
}

namespace {

bool check_solution(const std::vector<int> &g, const Path &path) noexcept {
    int count = 0;
    bool mirror = false;
    for (int i = 0; i < path.length; ++i) {
        if (path.p[i] == -1) mirror = true;
        else {
            if      (g[path.p[i]] == 1 && mirror)  ++count;
            else if (g[path.p[i]] == 2 && !mirror) ++count;
            else if (g[path.p[i]] == 4)            ++count;
        }
    }
    if (count != path.sightings_start) return false;

    count = 0;
    mirror = false;
    for (int i = path.length - 1; i >= 0; --i) {
        if (path.p[i] == -1) mirror = true;
        else {
            if      (g[path.p[i]] == 1 && mirror)  ++count;
            else if (g[path.p[i]] == 2 && !mirror) ++count;
            else if (g[path.p[i]] == 4)            ++count;
        }
    }
    return count == path.sightings_end;
}

} // namespace

bool State::solve_iterative(const std::vector<Path> &paths) {
    const int ntotal = common->num_total;
    std::vector<int> trial_guess = guess;
    std::vector<int> possible(static_cast<std::size_t>(ntotal), 0);

    for (int p = 0; p < common->num_paths; ++p) {
        const auto &path = paths[p];
        if (path.num_monsters <= 0) continue;

        GuessLoop loop;
        loop.guess.resize(static_cast<std::size_t>(path.num_monsters));
        loop.possible.resize(static_cast<std::size_t>(path.num_monsters));

        for (int i = 0; i < path.num_monsters; ++i) {
            int mask = guess[path.mapping[i]];
            loop.guess[i] = GuessLoop::first_guess(mask);
            loop.possible[i] = mask;
            possible[path.mapping[i]] = 0;
        }

        while (true) {
            trial_guess = guess;
            for (int i = 0; i < path.num_monsters; ++i)
                trial_guess[path.mapping[i]] = loop.guess[i];
            if (check_numbers(trial_guess) && check_solution(trial_guess, path)) {
                for (int j = 0; j < path.num_monsters; ++j)
                    possible[path.mapping[j]] |= loop.guess[j];
            }
            if (!next_list(loop, path.num_monsters - 1)) break;
        }

        for (int i = 0; i < path.num_monsters; ++i)
            guess[path.mapping[i]] &= possible[path.mapping[i]];
    }

    for (int i = 0; i < ntotal; ++i) {
        if (guess[i] == 3 || guess[i] == 5 ||
            guess[i] == 6 || guess[i] == 7)
            return false;
    }
    return true;
}

bool State::solve_bruteforce(const std::vector<Path> &paths) {
    const int ntotal = common->num_total;
    GuessLoop loop;
    loop.guess.resize(static_cast<std::size_t>(ntotal));
    loop.possible.resize(static_cast<std::size_t>(ntotal));

    for (int i = 0; i < ntotal; ++i) {
        loop.possible[i] = guess[i];
        loop.guess[i] = GuessLoop::first_guess(guess[i]);
    }

    bool found_unique = false;
    int number_solutions = 0;

    while (true) {
        bool correct = check_numbers(loop.guess);
        if (correct) {
            for (int p = 0; p < common->num_paths; ++p) {
                if (!check_solution(loop.guess, paths[p])) {
                    correct = false;
                    break;
                }
            }
        }
        if (correct) {
            ++number_solutions;
            found_unique = true;
            if (number_solutions > 1) {
                found_unique = false;
                break;
            }
            guess = loop.guess;
        }
        if (!next_list(loop, ntotal - 1)) break;
    }

    return found_unique;
}

bool State::is_clue(int x, int y) const noexcept {
    int h = common->params.h, w = common->params.w;
    return (((x == 0 || x == w + 1) && y > 0 && y <= h) ||
            ((y == 0 || y == h + 1) && x > 0 && x <= w));
}

int State::clue_index(int x, int y) const noexcept {
    int h = common->params.h, w = common->params.w;
    if (y == 0) return x - 1;
    if (x == w + 1) return w + y - 1;
    if (y == h + 1) return 2 * w + h - x;
    if (x == 0) return 2 * (w + h) - y;
    return -1;
}

bool State::check_numbers_draw(const std::vector<int> &g) noexcept {
    int count_ghosts = 0, count_vampires = 0, count_zombies = 0;
    const auto &cmn = *common;
    const int pw = cmn.params.w, ph = cmn.params.h;

    for (int i = 0; i < cmn.num_total; ++i) {
        if (g[i] == 1) ++count_ghosts;
        if (g[i] == 2) ++count_vampires;
        if (g[i] == 4) ++count_zombies;
    }

    bool valid = true;
    bool filled = (count_ghosts + count_vampires + count_zombies >= cmn.num_total);

    auto mark_error = [&](int monster_val, int idx) {
        valid = false;
        count_errors[idx] = true;
        for (int x = 1; x < pw + 1; ++x)
            for (int y = 1; y < ph + 1; ++y) {
                int xy = x + y * (pw + 2);
                if (cmn.xinfo[xy] >= 0 && g[cmn.xinfo[xy]] == monster_val)
                    cell_errors[xy] = true;
            }
    };

    if (count_ghosts > cmn.num_ghosts || (filled && count_ghosts != cmn.num_ghosts))
        mark_error(1, 0);
    if (count_vampires > cmn.num_vampires || (filled && count_vampires != cmn.num_vampires))
        mark_error(2, 1);
    if (count_zombies > cmn.num_zombies || (filled && count_zombies != cmn.num_zombies))
        mark_error(4, 2);

    return valid;
}

bool State::check_path_solution(int p) noexcept {
    const auto &path = common->paths[p];
    bool correct = true;

    int count = 0, unfilled = 0;
    bool mirror = false;
    for (int i = 0; i < path.length; ++i) {
        if (path.p[i] == -1) mirror = true;
        else {
            int g = guess[path.p[i]];
            if      (g == 1 && mirror)  ++count;
            else if (g == 2 && !mirror) ++count;
            else if (g == 4)            ++count;
            else if (g == 7)            ++unfilled;
        }
    }
    if (count > path.sightings_start || count + unfilled < path.sightings_start) {
        correct = false;
        hint_errors[path.grid_start] = true;
    }

    count = 0;
    unfilled = 0;
    mirror = false;
    for (int i = path.length - 1; i >= 0; --i) {
        if (path.p[i] == -1) mirror = true;
        else {
            int g = guess[path.p[i]];
            if      (g == 1 && mirror)  ++count;
            else if (g == 2 && !mirror) ++count;
            else if (g == 4)            ++count;
            else if (g == 7)            ++unfilled;
        }
    }
    if (count > path.sightings_end || count + unfilled < path.sightings_end) {
        correct = false;
        hint_errors[path.grid_end] = true;
    }

    if (!correct) {
        for (int i = 0; i < path.length; ++i)
            cell_errors[path.xy[i]] = true;
    }
    return correct;
}

namespace {

void calculate_count_layout(DrawState &ds) {
    const int total_w = (ds.w + 2) * ds.tilesize;
    const int max_digits = static_cast<int>(std::to_string(ds.w * ds.h).size());

    float max_chars = 0.0f;
    switch (ds.count_style) {
        case COUNT_STYLE_TOTAL:
            max_chars = static_cast<float>(max_digits);
            break;
        case COUNT_STYLE_REMAINING:
            max_chars = static_cast<float>(1 + max_digits);
            break;
        case COUNT_STYLE_PLACED_TOTAL:
            max_chars = static_cast<float>(max_digits) + 0.5f + static_cast<float>(max_digits);
            break;
    }

    int fontsize = ds.count_fontsize_pref();
    int padding = ds.count_padding_pref();
    int msize = ds.count_msize();
    int number_w = static_cast<int>(max_chars * kDigitWidth * fontsize);
    int block_w = msize + padding + number_w;
    int gap = std::min(ds.count_gap_pref(), (total_w - 3 * block_w) / 2);

    if (gap < 0) {
        padding -= std::min(-gap / 3, padding);
        block_w = msize + padding + number_w;
        gap = (total_w - 3 * block_w) / 2;
        if (gap < 0) {
            fontsize = static_cast<int>((total_w / 3.0f - msize - padding) / (max_chars * kDigitWidth));
            fontsize = std::max(fontsize, ds.tilesize / 10);
            number_w = static_cast<int>(max_chars * kDigitWidth * fontsize);
            block_w = msize + padding + number_w;
            gap = (total_w - 3 * block_w) / 2;
        }
        gap = std::max(gap, 0);
    }

    ds.count_fontsize = fontsize;
    ds.count_w = block_w;
    ds.count_gap = gap;
    ds.count_padding = padding;
}

void draw_cell_background(Drawing dr, const DrawState &ds, const UI &ui, int x, int y) {
    const int ts = ds.tilesize;
    const int dx = ds.border() + x * ts + ts / 2;
    const int dy = ds.border() + y * ts + ts / 2 + ts;

    bool hon = (ui.hshow && x == ui.hx && y == ui.hy);
    dr.rect(dx - ts / 2 + 1, dy - ts / 2 + 1, ts - 1, ts - 1,
            (hon && !ui.hpencil) ? COL_HIGHLIGHT : COL_BACKGROUND);

    if (hon && ui.hpencil) {
        int x0 = dx - ts / 2 + 1;
        int y0 = dy - ts / 2 + 1;
        std::array<int, 6> coords = {
            x0, y0,
            x0 + ts / 2, y0,
            x0, y0 + ts / 2
        };
        dr.polygon(coords, COL_HIGHLIGHT, COL_HIGHLIGHT);
    }

    dr.update(dx - ts / 2 + 1, dy - ts / 2 + 1, ts - 1, ts - 1);
}

void draw_circle_or_point(Drawing dr, int cx, int cy, int radius, int colour) {
    if (radius > 0)
        dr.circle(cx, cy, radius, colour, colour);
    else
        dr.rect(cx, cy, 1, 1, colour);
}

void draw_monster(Drawing dr, int x, int y, int tilesize, bool hflash, int monster) {
    int black = hflash ? COL_FLASH : COL_TEXT;

    if (monster == 1) { // ghost
        {
            auto guard = dr.scoped_clip(x - tilesize / 2 + 2, y - tilesize / 2 + 2,
                                        tilesize - 3, tilesize / 2 + 1);
            dr.circle(x, y, 2 * tilesize / 5, COL_GHOST, black);
        }

        std::vector<int> poly;
        poly.reserve(20);
        poly.push_back(x - 2 * tilesize / 5);
        poly.push_back(y - 2);
        poly.push_back(x - 2 * tilesize / 5);
        poly.push_back(y + 2 * tilesize / 5);

        for (int j = 0; j < 3; ++j) {
            int total = (2 * tilesize / 5) * 2;
            int before = total * j / 3;
            int after = total * (j + 1) / 3;
            int mid = (before + after) / 2;
            poly.push_back(x - 2 * tilesize / 5 + mid);
            poly.push_back(y + 2 * tilesize / 5 - total / 6);
            poly.push_back(x - 2 * tilesize / 5 + after);
            poly.push_back(y + 2 * tilesize / 5);
        }

        poly.push_back(x + 2 * tilesize / 5);
        poly.push_back(y - 2);

        {
            auto guard = dr.scoped_clip(x - tilesize / 2 + 2, y,
                                        tilesize - 3, tilesize - tilesize / 2 - 1);
            dr.polygon(poly, COL_GHOST, black);
        }

        dr.circle(x - tilesize / 6, y - tilesize / 12, tilesize / 10, COL_BACKGROUND, black);
        dr.circle(x + tilesize / 6, y - tilesize / 12, tilesize / 10, COL_BACKGROUND, black);

        draw_circle_or_point(dr, x - tilesize / 6 + 1 + tilesize / 48, y - tilesize / 12,
                             tilesize / 48, black);
        draw_circle_or_point(dr, x + tilesize / 6 + 1 + tilesize / 48, y - tilesize / 12,
                             tilesize / 48, black);
    } else if (monster == 2) { // vampire
        {
            auto guard = dr.scoped_clip(x - tilesize / 2 + 2, y - tilesize / 2 + 2,
                                        tilesize - 3, tilesize / 2);
            dr.circle(x, y, 2 * tilesize / 5, black, black);
        }
        {
            auto guard = dr.scoped_clip(x - tilesize / 2 + 2, y - tilesize / 2 + 2,
                                        tilesize / 2 + 1, tilesize / 2);
            dr.circle(x - tilesize / 7, y, 2 * tilesize / 5 - tilesize / 7, COL_VAMPIRE, black);
        }
        {
            auto guard = dr.scoped_clip(x, y - tilesize / 2 + 2, tilesize / 2 + 1, tilesize / 2);
            dr.circle(x + tilesize / 7, y, 2 * tilesize / 5 - tilesize / 7, COL_VAMPIRE, black);
        }
        {
            auto guard = dr.scoped_clip(x - tilesize / 2 + 2, y, tilesize - 3, tilesize / 2);
            dr.circle(x, y, 2 * tilesize / 5, COL_VAMPIRE, black);
        }

        dr.circle(x - tilesize / 7, y - tilesize / 16, tilesize / 16, COL_BACKGROUND, black);
        dr.circle(x + tilesize / 7, y - tilesize / 16, tilesize / 16, COL_BACKGROUND, black);
        draw_circle_or_point(dr, x - tilesize / 7, y - tilesize / 16, tilesize / 48, black);
        draw_circle_or_point(dr, x + tilesize / 7, y - tilesize / 16, tilesize / 48, black);

        {
            auto guard = dr.scoped_clip(x - tilesize / 2 + 2, y + tilesize / 8,
                                        tilesize - 3, tilesize / 4);
            std::array<int, 6> poly1 = {
                x - 3 * tilesize / 16, y + tilesize / 8,
                x - 2 * tilesize / 16, y + 7 * tilesize / 24,
                x - 1 * tilesize / 16, y + tilesize / 8
            };
            dr.polygon(poly1, COL_BACKGROUND, black);

            std::array<int, 6> poly2 = {
                x + 3 * tilesize / 16, y + tilesize / 8,
                x + 2 * tilesize / 16, y + 7 * tilesize / 24,
                x + 1 * tilesize / 16, y + tilesize / 8
            };
            dr.polygon(poly2, COL_BACKGROUND, black);

            dr.circle(x, y - tilesize / 5, 2 * tilesize / 5, COL_VAMPIRE, black);
        }
    } else if (monster == 4) { // zombie
        dr.circle(x, y, 2 * tilesize / 5, COL_ZOMBIE, black);

        dr.line(x - tilesize / 7 - tilesize / 16, y - tilesize / 12 - tilesize / 16,
                x - tilesize / 7 + tilesize / 16, y - tilesize / 12 + tilesize / 16, black);
        dr.line(x - tilesize / 7 + tilesize / 16, y - tilesize / 12 - tilesize / 16,
                x - tilesize / 7 - tilesize / 16, y - tilesize / 12 + tilesize / 16, black);
        dr.line(x + tilesize / 7 - tilesize / 16, y - tilesize / 12 - tilesize / 16,
                x + tilesize / 7 + tilesize / 16, y - tilesize / 12 + tilesize / 16, black);
        dr.line(x + tilesize / 7 + tilesize / 16, y - tilesize / 12 - tilesize / 16,
                x + tilesize / 7 - tilesize / 16, y - tilesize / 12 + tilesize / 16, black);

        {
            auto guard = dr.scoped_clip(x - tilesize / 5, y + tilesize / 6,
                                        2 * tilesize / 5 + 1, tilesize / 2);
            dr.circle(x - tilesize / 15, y + tilesize / 6, tilesize / 12, COL_BACKGROUND, black);
        }

        dr.line(x - tilesize / 5, y + tilesize / 6, x + tilesize / 5, y + tilesize / 6, black);
    }

    dr.update(x - tilesize / 2 + 2, y - tilesize / 2 + 2, tilesize - 3, tilesize - 3);
}

void draw_monster_count_background(Drawing dr, const DrawState &ds) {
    int total_w = 2 * ds.border() + (ds.w + 2) * ds.tilesize;
    dr.rect(0, ds.count_y(), total_w, ds.count_h(), COL_BACKGROUND);
    dr.update(0, ds.count_y(), total_w, ds.count_h());
}

void draw_monster_count(Drawing dr, const DrawState &ds, const State &state, int c, bool hflash) {
    const int dy = ds.count_y();
    const int dx = ds.count_x(c);
    const int dw = ds.count_w;
    const int dh = ds.count_h();
    const int msize = ds.count_msize();
    const int fontsize = ds.count_fontsize;
    const int gap = ds.count_gap;
    const int padding = ds.count_padding;
    const int placed = ds.count_placed[c];

    int total = 0;
    const char *letter = " ";
    switch (c) {
        case 0: total = state.common->num_ghosts;   letter = "G"; break;
        case 1: total = state.common->num_vampires; letter = "V"; break;
        case 2: total = state.common->num_zombies;  letter = "Z"; break;
    }

    std::string buf;
    switch (ds.count_style) {
        case COUNT_STYLE_TOTAL:
            buf = std::to_string(total);
            break;
        case COUNT_STYLE_REMAINING:
            if (placed == total)
                buf = "0";
            else if (placed > total)
                buf = std::to_string(placed - total);
            else
                buf = ds.minus_sign + std::to_string(total - placed);
            break;
        case COUNT_STYLE_PLACED_TOTAL:
            buf = std::to_string(placed) + "/" + std::to_string(total);
            break;
    }

    dr.rect(dx, dy, dw + gap, dh, COL_BACKGROUND);
    if (!ds.ascii) {
        draw_monster(dr, dx + msize / 2, dy + dh / 2, msize, hflash, 1 << c);
    } else {
        dr.text(dx + msize / 2, dy + dh / 2, FONT_VARIABLE, ds.count_fontsize_pref(),
                ALIGN_HCENTRE | ALIGN_VCENTRE, hflash ? COL_FLASH : COL_TEXT, letter);
    }
    int col = (state.count_errors[c] || placed > total) ? COL_ERROR
            : hflash ? COL_FLASH
            : (placed == total ? COL_DONE : COL_TEXT);
    dr.text(dx + msize + padding, dy + dh / 2, FONT_VARIABLE, fontsize,
            ALIGN_HLEFT | ALIGN_VCENTRE, col, buf);
    dr.update(dx, dy, dw + gap, dh);
}

void draw_path_hint(Drawing dr, const DrawState &ds, const Params &params,
                    int hint_index, bool hflash, int hint) {
    int color = ds.hint_errors[hint_index] ? COL_ERROR
              : hflash ? COL_FLASH
              : ds.hints_done[hint_index] ? COL_DONE
              : COL_TEXT;

    int x = 0, y = 0;
    range2grid(hint_index, params.w, params.h, x, y);
    const int ts = ds.tilesize;
    int dx = ds.border() + x * ts;
    int dy = ds.border() + y * ts + ts;
    int text_dx = dx + ts / 2;
    int text_dy = dy + ts / 2;
    dx += 2;
    dy += 2;
    int text_size = ts - 3;

    dr.rect(dx, dy, text_size, text_size, COL_BACKGROUND);
    dr.text(text_dx, text_dy, FONT_VARIABLE, ts / 2,
            ALIGN_HCENTRE | ALIGN_VCENTRE, color, std::to_string(hint));
    dr.update(dx, dy, text_size, text_size);
}

void draw_mirror(Drawing dr, const DrawState &ds, int x, int y, bool hflash, int mirror) {
    const int ts = ds.tilesize;
    const int dx = ds.border() + x * ts + ts / 2;
    const int dy = ds.border() + y * ts + ts / 2 + ts;

    int mx1, my1, mx2, my2;
    if (mirror == CELL_MIRROR_L) {
        mx1 = dx - ts / 4; my1 = dy - ts / 4;
        mx2 = dx + ts / 4; my2 = dy + ts / 4;
    } else {
        mx1 = dx - ts / 4; my1 = dy + ts / 4;
        mx2 = dx + ts / 4; my2 = dy - ts / 4;
    }
    dr.thick_line(static_cast<float>(ts / 16),
                  static_cast<float>(mx1), static_cast<float>(my1),
                  static_cast<float>(mx2), static_cast<float>(my2),
                  hflash ? COL_FLASH : COL_TEXT);
    dr.update(dx - ts / 2 + 1, dy - ts / 2 + 1, ts - 1, ts - 1);
}

void draw_big_monster(Drawing dr, const DrawState &ds, int x, int y, bool hflash, int monster) {
    const int ts = ds.tilesize;
    const int dx = ds.border() + x * ts + ts / 2;
    const int dy = ds.border() + y * ts + ts / 2 + ts;
    if (ds.ascii) {
        const char *label = (monster == 1) ? "G" : (monster == 2) ? "V" : (monster == 4) ? "Z" : " ";
        dr.text(dx, dy, FONT_VARIABLE, ts / 2, ALIGN_HCENTRE | ALIGN_VCENTRE,
                hflash ? COL_FLASH : COL_TEXT, label);
        dr.update(dx - ts / 2 + 2, dy - ts / 2 + 2, ts - 3, ts - 3);
    } else {
        draw_monster(dr, dx, dy, 3 * ts / 4, hflash, monster);
    }
}

void draw_pencils(Drawing dr, const DrawState &ds, int x, int y, int pencil) {
    const int ts = ds.tilesize;
    const int dx = ds.border() + x * ts + ts / 4;
    const int dy = ds.border() + y * ts + ts / 4 + ts;

    std::array<int, 4> monsters = {0, 0, 0, 0};
    int idx = 0;
    for (int j = 1; j < 8; j *= 2)
        if (pencil & j) monsters[idx++] = j;

    for (int py = 0; py < 2; ++py) {
        for (int px = 0; px < 2; ++px) {
            int m = monsters[py * 2 + px];
            if (!m) continue;
            if (!ds.ascii) {
                draw_monster(dr, dx + (ts / 2) * px, dy + (ts / 2) * py, ts / 2, false, m);
            } else {
                const char *label = (m == 1) ? "G" : (m == 2) ? "V" : "Z";
                dr.text(dx + (ts / 2) * px, dy + (ts / 2) * py,
                        FONT_VARIABLE, ts / 4, ALIGN_HCENTRE | ALIGN_VCENTRE, COL_TEXT, label);
            }
        }
    }
    dr.update(dx - ts / 4 + 2, dy - ts / 4 + 2, ts / 2 - 3, ts / 2 - 3);
}

bool is_hint_stale(DrawState &ds, bool hflash, const State &state, int index) noexcept {
    bool ret = false;
    if (!ds.started) ret = true;
    if (ds.hflash != hflash) ret = true;

    if (ds.hint_errors[index] != state.hint_errors[index]) {
        ds.hint_errors[index] = state.hint_errors[index];
        ret = true;
    }
    if (ds.hints_done[index] != state.hints_done[index]) {
        ds.hints_done[index] = state.hints_done[index];
        ret = true;
    }
    return ret;
}

} // namespace

class UndeadGame final : public Game {
public:
    const char *name() const override { return "Undead"; }
    const char *winhelp_topic() const override { return "games.undead"; }
    const char *htmlhelp_topic() const override { return "undead"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_prefs() const override { return true; }
    bool has_request_keys() const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        const auto &pr = kPresets[kDefaultPreset];
        return std::make_unique<Params>(pr.w, pr.h, pr.diff);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &pr : kPresets) {
            std::string title = std::to_string(pr.w) + "x" + std::to_string(pr.h) + " " +
                                kDiffNames[pr.diff];
            out.push_back({std::move(title), std::make_unique<Params>(pr.w, pr.h, pr.diff)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();
        ret.w = ret.h = std::atoi(p);

        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            ret.h = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        }

        ret.diff = DIFF_NORMAL;
        if (*p == 'd') {
            ++p;
            for (int i = 0; i < DIFFCOUNT; ++i)
                if (*p == kDiffChars[i]) ret.diff = i;
            if (*p) ++p;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (full) {
            ret.push_back('d');
            ret.push_back(kDiffChars[p.diff]);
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
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[2].selected);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 3) return "Width must be at least 3";
        if (p.h < 3) return "Height must be at least 3";
        if (p.w > 54 / p.h) return "Grid is too big";
        if (p.diff >= DIFFCOUNT) return "Unknown difficulty rating";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        std::unique_ptr<State> candidate;

        while (true) {
            candidate = make_empty_state(params);
            auto &common = *candidate->common;
            const int pw = common.params.w;
            const int ph = common.params.h;
            const int stride = pw + 2;

            // Fill grid with random mirrors and empty monster cells
            int count = 0;
            for (int y = 1; y < ph + 1; ++y) {
                for (int x = 1; x < pw + 1; ++x) {
                    int c = static_cast<int>(rs.upto(5));
                    if (c >= 2) {
                        common.grid[x + y * stride] = CELL_EMPTY;
                        common.xinfo[x + y * stride] = count++;
                    } else if (c == 0) {
                        common.grid[x + y * stride] = CELL_MIRROR_L;
                        common.xinfo[x + y * stride] = -1;
                    } else {
                        common.grid[x + y * stride] = CELL_MIRROR_R;
                        common.xinfo[x + y * stride] = -1;
                    }
                }
            }
            common.num_total = count;

            if (common.num_total <= 4) continue;

            float ratio = static_cast<float>(common.num_total) / static_cast<float>(pw * ph);
            if (ratio < 0.48f || ratio > 0.78f) continue;

            // Assign clue identifiers
            for (int r = 0; r < 2 * (pw + ph); ++r) {
                int x = 0, y = 0;
                int gridno = range2grid(r, pw, ph, x, y);
                common.grid[x + y * stride] = gridno;
                common.xinfo[x + y * stride] = 0;
            }
            common.grid[0] = common.xinfo[0] = 0;
            common.grid[pw + 1] = common.xinfo[pw + 1] = 0;
            common.grid[pw + 1 + (ph + 1) * stride] = common.xinfo[pw + 1 + (ph + 1) * stride] = 0;
            common.grid[(ph + 1) * stride] = common.xinfo[(ph + 1) * stride] = 0;

            candidate->guess.assign(static_cast<std::size_t>(common.num_total), 7);
            common.fixed.assign(static_cast<std::size_t>(common.num_total), false);

            candidate->make_paths();

            int max_length = 9;
            switch (common.params.diff) {
                case DIFF_EASY:   max_length = std::min(pw, ph) + 1; break;
                case DIFF_NORMAL: max_length = (std::max(pw, ph) * 3) / 2; break;
                case DIFF_TRICKY: max_length = 9; break;
                default:          max_length = 9; break;
            }

            bool abort = false;
            for (int p = 0; p < common.num_paths; ++p) {
                if (common.paths[p].num_monsters > max_length)
                    abort = true;
            }
            if (abort) continue;

            std::stable_sort(common.paths.begin(), common.paths.end(),
                             [](const Path &a, const Path &b) {
                                 return a.num_monsters < b.num_monsters;
                             });

            int filling = 0;
            switch (common.params.diff) {
                case DIFF_EASY:   filling = 2; break;
                case DIFF_NORMAL: filling = std::min(pw + ph, common.num_total / 2); break;
                case DIFF_TRICKY: filling = std::max(pw + ph, common.num_total / 2); break;
                default:          filling = 0; break;
            }

            int cg = 0, cv = 0, cz = 0;
            int path_idx = 0;
            while (candidate->count_monsters(cg, cv, cz) > filling) {
                if (path_idx >= common.num_paths) break;
                if (common.paths[path_idx].num_monsters == 0) {
                    ++path_idx;
                    continue;
                }
                candidate->get_unique(path_idx, rs);
                ++path_idx;
            }

            for (int g = 0; g < common.num_total; ++g) {
                if (candidate->guess[g] == 7) {
                    int r = static_cast<int>(rs.upto(3));
                    candidate->guess[g] = (r == 0) ? 1 : (r == 1 ? 2 : 4);
                }
            }

            candidate->count_monsters(common.num_ghosts, common.num_vampires, common.num_zombies);

            if ((common.num_ghosts == 0 && common.num_vampires == 0) ||
                (common.num_ghosts == 0 && common.num_zombies == 0) ||
                (common.num_vampires == 0 && common.num_zombies == 0))
                continue;

            if (common.params.diff == DIFF_TRICKY &&
                (common.num_ghosts <= 1 || common.num_vampires <= 1 || common.num_zombies <= 1))
                continue;

            for (int x = 1; x < pw + 1; ++x) {
                for (int y = 1; y < ph + 1; ++y) {
                    int c = common.xinfo[x + y * stride];
                    if (c >= 0) {
                        if (candidate->guess[c] == 1) common.grid[x + y * stride] = CELL_GHOST;
                        if (candidate->guess[c] == 2) common.grid[x + y * stride] = CELL_VAMPIRE;
                        if (candidate->guess[c] == 4) common.grid[x + y * stride] = CELL_ZOMBIE;
                    }
                }
            }

            for (auto &path : common.paths) {
                path.sightings_start = 0;
                path.sightings_end = 0;

                bool mirror = false;
                for (int g = 0; g < path.length; ++g) {
                    if (path.p[g] == -1) mirror = true;
                    else {
                        int m = candidate->guess[path.p[g]];
                        if      (m == 1 && mirror)  ++path.sightings_start;
                        else if (m == 2 && !mirror) ++path.sightings_start;
                        else if (m == 4)            ++path.sightings_start;
                    }
                }

                mirror = false;
                for (int g = path.length - 1; g >= 0; --g) {
                    if (path.p[g] == -1) mirror = true;
                    else {
                        int m = candidate->guess[path.p[g]];
                        if      (m == 1 && mirror)  ++path.sightings_end;
                        else if (m == 2 && !mirror) ++path.sightings_end;
                        else if (m == 4)            ++path.sightings_end;
                    }
                }

                int x = 0, y = 0;
                range2grid(path.grid_start, pw, ph, x, y);
                common.grid[x + y * stride] = path.sightings_start;
                range2grid(path.grid_end, pw, ph, x, y);
                common.grid[x + y * stride] = path.sightings_end;
            }

            // Try to solve with iterative solver
            std::vector<int> old_guess(static_cast<std::size_t>(common.num_total), 7);
            std::fill(candidate->guess.begin(), candidate->guess.end(), 7);
            int iterative_depth = 0;
            bool solved_iterative = false;
            bool contains_inconsistency = false;
            int count_ambiguous = 0;

            while (true) {
                bool no_change = true;
                solved_iterative = candidate->solve_iterative(common.paths);
                ++iterative_depth;
                for (int p = 0; p < common.num_total; ++p) {
                    if (candidate->guess[p] != old_guess[p]) no_change = false;
                    old_guess[p] = candidate->guess[p];
                    if (candidate->guess[p] == 0) contains_inconsistency = true;
                }
                if (solved_iterative || no_change) break;
            }

            bool solved_bruteforce = false;
            if (common.params.diff != DIFF_EASY && !solved_iterative && !contains_inconsistency) {
                for (int p = 0; p < common.num_total; ++p)
                    if (candidate->guess[p] != 1 && candidate->guess[p] != 2 && candidate->guess[p] != 4)
                        ++count_ambiguous;
                solved_bruteforce = candidate->solve_bruteforce(common.paths);
            }

            if (common.params.diff == DIFF_EASY && solved_iterative &&
                iterative_depth <= 3 && !contains_inconsistency)
                break;

            if (common.params.diff == DIFF_NORMAL &&
                ((solved_iterative && iterative_depth > 3) ||
                 (solved_bruteforce && count_ambiguous < 4)) &&
                !contains_inconsistency)
                break;

            if (common.params.diff == DIFF_TRICKY &&
                solved_bruteforce && iterative_depth > 0 &&
                count_ambiguous >= 4 && !contains_inconsistency)
                break;
        }

        const auto &common = *candidate->common;
        const int pw = common.params.w;
        const int ph = common.params.h;
        const int stride = pw + 2;

        std::string desc = std::to_string(common.num_ghosts) + "," +
                           std::to_string(common.num_vampires) + "," +
                           std::to_string(common.num_zombies) + ",";

        int count = 0;
        for (int y = 1; y < ph + 1; ++y) {
            for (int x = 1; x < pw + 1; ++x) {
                int c = common.grid[x + y * stride];
                if (count > 25) {
                    desc.push_back('z');
                    count -= 26;
                }
                if (c != CELL_MIRROR_L && c != CELL_MIRROR_R) {
                    ++count;
                } else {
                    if (count > 0) desc.push_back(static_cast<char>(count - 1 + 'a'));
                    desc.push_back(c == CELL_MIRROR_L ? 'L' : 'R');
                    count = 0;
                }
            }
        }
        if (count > 0) desc.push_back(static_cast<char>(count - 1 + 'a'));

        for (int p = 0; p < 2 * (pw + ph); ++p) {
            int x = 0, y = 0;
            range2grid(p, pw, ph, x, y);
            desc.push_back(',');
            desc += std::to_string(common.grid[x + y * stride]);
        }

        return desc;
    }

    const char *validate_desc(const GameParams &gp, std::string_view sv) const override {
        const auto &params = static_cast<const Params &>(gp);
        const int w = params.w, h = params.h;
        const int wh = w * h;
        std::string dstr(sv);
        const char *desc = dstr.c_str();
        const char *desc_s = desc;

        for (int i = 0; i < 3; ++i) {
            if (!*desc) return "Faulty game description";
            while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
            if (*desc != ',') return "Invalid character in number list";
            ++desc;
        }
        desc = desc_s;

        int area = 0, monsters = 0, monster_count = 0;
        for (int i = 0; i < 3; ++i) {
            monster_count += std::atoi(desc);
            while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
            ++desc;
        }
        while (*desc && *desc != ',') {
            if (*desc >= 'a' && *desc <= 'z') {
                area += *desc - 'a' + 1;
                monsters += *desc - 'a' + 1;
            } else if (*desc == 'G' || *desc == 'V' || *desc == 'Z') {
                ++area;
                ++monsters;
            } else if (*desc == 'L' || *desc == 'R') {
                ++area;
            } else {
                return "Invalid character in grid specification";
            }
            ++desc;
        }
        if (area < wh) return "Not enough data to fill grid";
        if (area > wh) return "Too much data to fill grid";
        if (monsters != monster_count) return "Monster numbers do not match grid spaces";

        for (int i = 0; i < 2 * (w + h); ++i) {
            if (!*desc) return "Not enough numbers given after grid specification";
            if (*desc != ',') return "Invalid character in number list";
            ++desc;
            while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
        }

        if (*desc) return "Unexpected additional data at end of game description";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view sv) const override {
        const auto &params = static_cast<const Params &>(gp);
        auto state = make_empty_state(params);
        auto &common = *state->common;
        const int pw = common.params.w;
        const int ph = common.params.h;
        const int stride = pw + 2;

        std::string dstr(sv);
        const char *desc = dstr.c_str();

        common.num_ghosts = std::atoi(desc);
        while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
        ++desc;
        common.num_vampires = std::atoi(desc);
        while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
        ++desc;
        common.num_zombies = std::atoi(desc);
        while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
        ++desc;

        common.num_total = common.num_ghosts + common.num_vampires + common.num_zombies;
        state->guess.assign(static_cast<std::size_t>(common.num_total), 7);
        state->pencils.assign(static_cast<std::size_t>(common.num_total), 0);
        common.fixed.assign(static_cast<std::size_t>(common.num_total), false);

        int count = 0;
        int n = 0;
        while (*desc != ',') {
            int x = 0, y = 0;
            if (*desc == 'L') {
                num2grid(n, pw, x, y);
                common.grid[x + y * stride] = CELL_MIRROR_L;
                common.xinfo[x + y * stride] = -1;
                ++n;
            } else if (*desc == 'R') {
                num2grid(n, pw, x, y);
                common.grid[x + y * stride] = CELL_MIRROR_R;
                common.xinfo[x + y * stride] = -1;
                ++n;
            } else if (*desc == 'G') {
                num2grid(n, pw, x, y);
                common.grid[x + y * stride] = CELL_GHOST;
                common.xinfo[x + y * stride] = count;
                state->guess[count] = 1;
                common.fixed[count++] = true;
                ++n;
            } else if (*desc == 'V') {
                num2grid(n, pw, x, y);
                common.grid[x + y * stride] = CELL_VAMPIRE;
                common.xinfo[x + y * stride] = count;
                state->guess[count] = 2;
                common.fixed[count++] = true;
                ++n;
            } else if (*desc == 'Z') {
                num2grid(n, pw, x, y);
                common.grid[x + y * stride] = CELL_ZOMBIE;
                common.xinfo[x + y * stride] = count;
                state->guess[count] = 4;
                common.fixed[count++] = true;
                ++n;
            } else {
                int c = *desc - ('a' - 1);
                while (c-- > 0) {
                    num2grid(n, pw, x, y);
                    common.grid[x + y * stride] = CELL_EMPTY;
                    common.xinfo[x + y * stride] = count;
                    state->guess[count] = 7;
                    common.fixed[count++] = false;
                    ++n;
                }
            }
            ++desc;
        }
        ++desc;

        for (int i = 0; i < 2 * (pw + ph); ++i) {
            int sights = std::atoi(desc);
            while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
            if (*desc) ++desc;
            int x = 0, y = 0;
            range2grid(i, pw, ph, x, y);
            common.grid[x + y * stride] = sights;
            common.xinfo[x + y * stride] = -2;
        }

        common.grid[0] = 0; common.xinfo[0] = -2;
        common.grid[pw + 1] = 0; common.xinfo[pw + 1] = -2;
        common.grid[pw + 1 + (ph + 1) * stride] = 0; common.xinfo[pw + 1 + (ph + 1) * stride] = -2;
        common.grid[(ph + 1) * stride] = 0; common.xinfo[(ph + 1) * stride] = -2;

        state->make_paths();
        std::stable_sort(common.paths.begin(), common.paths.end(),
                         [](const Path &a, const Path &b) {
                             return a.num_monsters < b.num_monsters;
                         });

        return state;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &curr_gs,
                                     const char *, const char **error) const override {
        const auto &state_start = static_cast<const State &>(orig_gs);
        const auto &currstate = static_cast<const State &>(curr_gs);
        State solve_state = currstate;
        const auto &common = *solve_state.common;

        std::vector<int> old_guess(static_cast<std::size_t>(common.num_total));
        for (int p = 0; p < common.num_total; ++p) {
            if (common.fixed[p])
                old_guess[p] = solve_state.guess[p] = state_start.guess[p];
            else
                old_guess[p] = solve_state.guess[p] = 7;
        }

        bool solved_iterative = false;
        bool contains_inconsistency = false;

        while (true) {
            bool no_change = true;
            solved_iterative = solve_state.solve_iterative(common.paths);
            for (int p = 0; p < common.num_total; ++p) {
                if (solve_state.guess[p] != old_guess[p]) no_change = false;
                old_guess[p] = solve_state.guess[p];
                if (solve_state.guess[p] == 0) contains_inconsistency = true;
            }
            if (solved_iterative || no_change || contains_inconsistency) break;
        }

        if (contains_inconsistency) {
            *error = "Puzzle is inconsistent";
            return std::nullopt;
        }

        bool solved_bruteforce = false;
        if (!solved_iterative)
            solved_bruteforce = solve_state.solve_bruteforce(common.paths);

        if (!solved_iterative && !solved_bruteforce) {
            *error = "Puzzle is unsolvable";
            return std::nullopt;
        }

        std::string move = "S";
        for (int i = 0; i < common.num_total; ++i) {
            if (solve_state.guess[i] == 1) move += ";G" + std::to_string(i);
            if (solve_state.guess[i] == 2) move += ";V" + std::to_string(i);
            if (solve_state.guess[i] == 4) move += ";Z" + std::to_string(i);
        }
        return move;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        const auto &common = *state.common;
        const int pw = common.params.w;
        const int ph = common.params.h;

        std::string ret = "G: " + std::to_string(common.num_ghosts) +
                          " V: " + std::to_string(common.num_vampires) +
                          " Z: " + std::to_string(common.num_zombies) + "\n\n";

        for (int y = 0; y < ph + 2; ++y) {
            for (int x = 0; x < pw + 2; ++x) {
                int c = common.grid[x + y * (pw + 2)];
                int xi = common.xinfo[x + y * (pw + 2)];
                int r = grid2range(x, y, pw, ph);
                if (r != -1) {
                    if (c >= 0 && c < 10) ret.push_back(' ');
                    ret += std::to_string(c);
                } else if (c == CELL_MIRROR_L) {
                    ret += " \\";
                } else if (c == CELL_MIRROR_R) {
                    ret += " /";
                } else if (xi >= 0) {
                    int g = state.guess[xi];
                    if      (g == 1) ret += " G";
                    else if (g == 2) ret += " V";
                    else if (g == 4) ret += " Z";
                    else             ret += " .";
                } else {
                    ret += "  ";
                }
            }
            ret.push_back('\n');
        }
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        bool show = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        ui->hx = ui->hy = show ? 1 : 0;
        ui->hshow = ui->hcursor = show;
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        auto &ui = static_cast<UI &>(gui);
        return {
            ConfigField::boolean("Keep mouse highlight after changing a pencil mark",
                                 ui.pencil_keep_highlight, "pencil-keep-highlight"),
            ConfigField::choices("Monster representation", ":Pictures:Letters",
                                 ui.ascii ? 1 : 0, "monsters", ":pictures:letters"),
            ConfigField::choices("Monster count display", ":Total:Remaining:Placed/Total",
                                 ui.count_style, "count-style", ":total:remaining:placed-total"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        auto &ui = static_cast<UI &>(gui);
        ui.pencil_keep_highlight = cfg[PREF_PENCIL_KEEP_HIGHLIGHT].bval;
        ui.ascii = (cfg[PREF_MONSTERS].selected != 0);
        ui.count_style = cfg[PREF_COUNT_STYLE].selected;
    }

    std::vector<KeyLabel> request_keys(const GameParams &) const override {
        return {
            {std::string("Ghost"), 'G'},
            {std::string("Vampire"), 'V'},
            {std::string("Zombie"), 'Z'},
            {std::nullopt, '\b'},
        };
    }

    void changed_state(GameUI &gui, const GameState &, const GameState &new_gs) const override {
        auto &ui = static_cast<UI &>(gui);
        const auto &newstate = static_cast<const State &>(new_gs);
        if (ui.hshow && ui.hpencil && !ui.hcursor) {
            int g = newstate.guess[newstate.common->xinfo[ui.hx + ui.hy * (newstate.common->params.w + 2)]];
            if (g == 1 || g == 2 || g == 4)
                ui.hshow = false;
        }
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &state = static_cast<const State &>(gs);
        if (ui.hshow && button == CURSOR_SELECT)
            return ui.hpencil ? "Ink" : "Pencil";
        if (button == CURSOR_SELECT2) {
            int xi = state.common->xinfo[ui.hx + ui.hy * (state.common->params.w + 2)];
            if (xi >= 0 && !state.common->fixed[xi]) return "Clear";
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        const int ts = ds.tilesize;
        const int border = ds.border();

        int gx = (x - border - 1) / ts;
        int gy = (y - border - 2) / ts - 1;

        int cc = -1;
        if (button == LEFT_BUTTON && y >= ds.count_y() && y < ds.count_y() + ds.count_h()) {
            for (int c = 0; c < 3; ++c) {
                if (x >= ds.count_x(c) && x < ds.count_x(c) + ds.count_w) {
                    cc = c;
                    break;
                }
            }
        }

        if (button == 'a' || button == 'A') {
            ui.ascii = !ui.ascii;
            return MoveResult::ui_update();
        }

        if (button == 'c' || button == 'C' ||
            (button == RIGHT_BUTTON && y < ds.count_y() + ds.count_h())) {
            ui.count_style = (ui.count_style + 1) % N_COUNT_STYLE;
            return MoveResult::ui_update();
        }

        if (button == 'm' || button == 'M')
            return MoveResult::move("M");

        if (ui.hshow && !ui.hpencil) {
            int xi = state.common->xinfo[ui.hx + ui.hy * (state.common->params.w + 2)];
            if (xi >= 0 && !state.common->fixed[xi]) {
                if (cc >= 0 && state.guess[xi] == (1 << cc))
                    cc = 127; // clicked monster already in cell: delete it

                if (button == 'g' || button == 'G' || button == '1' || cc == 0) {
                    if (!ui.hcursor) ui.hshow = false;
                    if (state.guess[xi] == 1)
                        return ui.hcursor ? MoveResult::none() : MoveResult::ui_update();
                    return MoveResult::move("G" + std::to_string(xi));
                }
                if (button == 'v' || button == 'V' || button == '2' || cc == 1) {
                    if (!ui.hcursor) ui.hshow = false;
                    if (state.guess[xi] == 2)
                        return ui.hcursor ? MoveResult::none() : MoveResult::ui_update();
                    return MoveResult::move("V" + std::to_string(xi));
                }
                if (button == 'z' || button == 'Z' || button == '3' || cc == 2) {
                    if (!ui.hcursor) ui.hshow = false;
                    if (state.guess[xi] == 4)
                        return ui.hcursor ? MoveResult::none() : MoveResult::ui_update();
                    return MoveResult::move("Z" + std::to_string(xi));
                }
                if (button == 'e' || button == 'E' || button == CURSOR_SELECT2 ||
                    button == '0' || button == '\b' || cc == 127) {
                    if (!ui.hcursor) ui.hshow = false;
                    if (state.guess[xi] == 7 && state.pencils[xi] == 0)
                        return ui.hcursor ? MoveResult::none() : MoveResult::ui_update();
                    return MoveResult::move("E" + std::to_string(xi));
                }
            }
        }

        if (IS_CURSOR_MOVE(button)) {
            if (ui.hx == 0 && ui.hy == 0) {
                ui.hx = 1;
                ui.hy = 1;
            } else {
                switch (button) {
                    case CURSOR_UP:    if (ui.hy > 1) --ui.hy; break;
                    case CURSOR_DOWN:  if (ui.hy < ds.h) ++ui.hy; break;
                    case CURSOR_RIGHT: if (ui.hx < ds.w) ++ui.hx; break;
                    case CURSOR_LEFT:  if (ui.hx > 1) --ui.hx; break;
                }
            }
            ui.hshow = true;
            ui.hcursor = true;
            return MoveResult::ui_update();
        }

        if (ui.hshow && button == CURSOR_SELECT) {
            ui.hpencil = !ui.hpencil;
            ui.hcursor = true;
            return MoveResult::ui_update();
        }

        if (ui.hshow && ui.hpencil) {
            int xi = state.common->xinfo[ui.hx + ui.hy * (state.common->params.w + 2)];
            if (xi >= 0 && !state.common->fixed[xi]) {
                std::string move;
                if (button == 'g' || button == 'G' || button == '1' || cc == 0) {
                    move = "g" + std::to_string(xi);
                } else if (button == 'v' || button == 'V' || button == '2' || cc == 1) {
                    move = "v" + std::to_string(xi);
                } else if (button == 'z' || button == 'Z' || button == '3' || cc == 2) {
                    move = "z" + std::to_string(xi);
                } else if (button == 'e' || button == 'E' ||
                           button == CURSOR_SELECT2 || button == '0' || button == '\b') {
                    if (state.pencils[xi] == 0)
                        return ui.hcursor ? MoveResult::none() : MoveResult::ui_update();
                    move = "E" + std::to_string(xi);
                }

                if (!move.empty()) {
                    if (!ui.hcursor && !(ui.hpencil && ui.pencil_keep_highlight)) {
                        ui.hpencil = false;
                        ui.hshow = false;
                    }
                    return MoveResult::move(std::move(move));
                }
            }
        }

        if (gx > 0 && gx < ds.w + 1 && gy > 0 && gy < ds.h + 1) {
            int xi = state.common->xinfo[gx + gy * (state.common->params.w + 2)];
            if (xi >= 0 && !state.common->fixed[xi]) {
                int g = state.guess[xi];
                if (!ui.hshow) {
                    if (button == LEFT_BUTTON) {
                        ui.hshow = true;
                        ui.hpencil = false;
                        ui.hcursor = false;
                        ui.hx = gx; ui.hy = gy;
                        return MoveResult::ui_update();
                    } else if (button == RIGHT_BUTTON && g == 7) {
                        ui.hshow = true;
                        ui.hpencil = true;
                        ui.hcursor = false;
                        ui.hx = gx; ui.hy = gy;
                        return MoveResult::ui_update();
                    }
                } else {
                    if (button == LEFT_BUTTON) {
                        if (!ui.hpencil) {
                            if (gx == ui.hx && gy == ui.hy) {
#ifdef STYLUS_BASED
                                ui.hshow = true;
                                ui.hpencil = true;
                                ui.hcursor = false;
                                ui.hx = gx; ui.hy = gy;
#else
                                ui.hshow = false;
                                ui.hpencil = false;
                                ui.hcursor = false;
                                ui.hx = 0; ui.hy = 0;
#endif
                                return MoveResult::ui_update();
                            } else {
                                ui.hshow = true;
                                ui.hpencil = false;
                                ui.hcursor = false;
                                ui.hx = gx; ui.hy = gy;
                                return MoveResult::ui_update();
                            }
                        } else {
#ifdef STYLUS_BASED
                            if (gx == ui.hx && gy == ui.hy) {
                                ui.hshow = false;
                                ui.hpencil = false;
                                ui.hcursor = false;
                                ui.hx = 0; ui.hy = 0;
                            } else {
                                ui.hshow = true;
                                ui.hpencil = false;
                                ui.hcursor = false;
                                ui.hx = gx; ui.hy = gy;
                            }
#else
                            ui.hshow = true;
                            ui.hpencil = false;
                            ui.hcursor = false;
                            ui.hx = gx; ui.hy = gy;
#endif
                            return MoveResult::ui_update();
                        }
                    } else if (button == RIGHT_BUTTON) {
                        if (!ui.hpencil && g == 7) {
                            ui.hshow = true;
                            ui.hpencil = true;
                            ui.hcursor = false;
                            ui.hx = gx; ui.hy = gy;
                            return MoveResult::ui_update();
                        } else {
                            if (gx == ui.hx && gy == ui.hy) {
                                ui.hshow = false;
                                ui.hpencil = false;
                                ui.hcursor = false;
                                ui.hx = 0; ui.hy = 0;
                                return MoveResult::ui_update();
                            } else if (g == 7) {
                                ui.hshow = true;
                                ui.hpencil = true;
                                ui.hcursor = false;
                                ui.hx = gx; ui.hy = gy;
                                return MoveResult::ui_update();
                            }
                        }
                    }
                }
            }
        } else if (button == LEFT_BUTTON) {
            if (state.is_clue(gx, gy))
                return MoveResult::move("D" + std::to_string(gx) + "," + std::to_string(gy));
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view sv) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ret = std::make_unique<State>(state);
        bool solver = false;

        std::string mstr(sv);
        const char *move = mstr.c_str();

        while (*move) {
            char c = *move;
            int x = 0, y = 0, n = 0;
            if (c == 'S') {
                ++move;
                solver = true;
            } else if (c == 'G' || c == 'V' || c == 'Z' || c == 'E' ||
                       c == 'g' || c == 'v' || c == 'z') {
                ++move;
                if (std::sscanf(move, "%d%n", &x, &n) != 1) return nullptr;
                if (x < 0 || x >= ret->common->num_total) return nullptr;
                if (c == 'G') ret->guess[x] = 1;
                if (c == 'V') ret->guess[x] = 2;
                if (c == 'Z') ret->guess[x] = 4;
                if (c == 'E') { ret->guess[x] = 7; ret->pencils[x] = 0; }
                if (c == 'g') ret->pencils[x] ^= 1;
                if (c == 'v') ret->pencils[x] ^= 2;
                if (c == 'z') ret->pencils[x] ^= 4;
                move += n;
            } else if (c == 'D' && std::sscanf(move + 1, "%d,%d%n", &x, &y, &n) == 2 &&
                       ret->is_clue(x, y)) {
                int idx = ret->clue_index(x, y);
                ret->hints_done[idx] = !ret->hints_done[idx];
                move += n + 1;
            } else if (c == 'M') {
                for (int i = 0; i < ret->common->num_total; ++i)
                    if (ret->guess[i] == 7)
                        ret->pencils[i] = 7;
                ++move;
            } else {
                return nullptr;
            }
            if (*move == ';') ++move;
        }

        bool correct = true;
        std::fill(ret->cell_errors.begin(), ret->cell_errors.end(), false);
        std::fill(ret->hint_errors.begin(), ret->hint_errors.end(), false);
        ret->count_errors.fill(false);

        if (!ret->check_numbers_draw(ret->guess)) correct = false;

        for (int p = 0; p < state.common->num_paths; ++p)
            if (!ret->check_path_solution(p)) correct = false;

        for (int i = 0; i < state.common->num_total; ++i)
            if (ret->guess[i] != 1 && ret->guess[i] != 2 && ret->guess[i] != 4)
                correct = false;

        if (correct && !solver) ret->solved = true;
        if (solver) ret->cheated = true;

        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int border = tilesize / 4;
        x = 2 * border + (p.w + 2) * tilesize;
        y = 2 * border + (p.h + 3) * tilesize;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3];
        frontend_default_colour(fe, bg);

        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_GRID]       = {0.0f, 0.0f, 0.0f};
        ret[COL_TEXT]       = {0.0f, 0.0f, 0.0f};
        ret[COL_ERROR]      = {1.0f, 0.0f, 0.0f};
        ret[COL_HIGHLIGHT]  = {0.78f * bg[0], 0.78f * bg[1], 0.78f * bg[2]};
        ret[COL_FLASH]      = {1.0f, 1.0f, 1.0f};
        ret[COL_GHOST]      = {bg[0] * 0.5f, bg[0], bg[0]};
        ret[COL_ZOMBIE]     = {bg[0] * 0.5f, bg[0], bg[0] * 0.5f};
        ret[COL_VAMPIRE]    = {bg[0], bg[0] * 0.9f, bg[0] * 0.9f};
        ret[COL_DONE]       = {bg[0] / 1.5f, bg[1] / 1.5f, bg[2] / 1.5f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing dr, const GameState &gs) const override {
        static const char *const kMinusSigns[] = {"\xE2\x88\x92", "-"};
        const auto &state = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = state.common->params.w;
        ds->h = state.common->params.h;
        ds->monsters.assign(static_cast<std::size_t>(state.common->num_total), 7);
        ds->pencils.assign(static_cast<std::size_t>(state.common->num_total), 0);
        ds->cell_errors.assign(static_cast<std::size_t>(state.common->wh), false);
        ds->hint_errors.assign(static_cast<std::size_t>(2 * state.common->num_paths), false);
        ds->hints_done.assign(static_cast<std::size_t>(2 * state.common->num_paths), false);

        ds->minus_sign = dr.text_fallback(kMinusSigns);
        if (ds->minus_sign.empty()) ds->minus_sign = "-";
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        const int ts = ds.tilesize;
        const int border = ds.border();

        bool hflash = (static_cast<int>(flashtime * 5 / kFlashTime) % 2) != 0;

        if (!ds.started) {
            dr.rect(border + ts - 1, border + 2 * ts - 1,
                    ds.w * ts + 3, ds.h * ts + 3, COL_GRID);
            for (int i = 0; i < ds.w; ++i)
                for (int j = 0; j < ds.h; ++j)
                    dr.rect(border + ts * (i + 1) + 1, border + ts * (j + 2) + 1,
                            ts - 1, ts - 1, COL_BACKGROUND);
            dr.update(0, 0, 2 * border + (ds.w + 2) * ts, 2 * border + (ds.h + 3) * ts);
        }

        bool hchanged = (ds.hx != ui.hx || ds.hy != ui.hy ||
                         ds.hshow != ui.hshow || ds.hpencil != ui.hpencil);

        bool changed_ascii = (ds.ascii != ui.ascii);
        ds.ascii = ui.ascii;

        bool changed_count_style = (ds.count_style != ui.count_style);
        ds.count_style = ui.count_style;

        std::array<int, 3> placed = {0, 0, 0};
        for (int i = 0; i < state.common->num_total; ++i) {
            if (state.guess[i] == 1) ++placed[0];
            if (state.guess[i] == 2) ++placed[1];
            if (state.guess[i] == 4) ++placed[2];
        }

        if (changed_count_style)
            draw_monster_count_background(dr, ds);
        if (changed_count_style || !ds.started)
            calculate_count_layout(ds);

        for (int i = 0; i < 3; ++i) {
            bool stale = !ds.started || (ds.hflash != hflash) || changed_ascii || changed_count_style;
            if (ds.count_errors[i] != state.count_errors[i]) {
                stale = true;
                ds.count_errors[i] = state.count_errors[i];
            }
            if (ds.count_placed[i] != placed[i]) {
                stale = true;
                ds.count_placed[i] = placed[i];
            }
            if (stale)
                draw_monster_count(dr, ds, state, i, hflash);
        }

        for (const auto &path : state.common->paths) {
            if (is_hint_stale(ds, hflash, state, path.grid_start))
                draw_path_hint(dr, ds, state.common->params, path.grid_start, hflash, path.sightings_start);
            if (is_hint_stale(ds, hflash, state, path.grid_end))
                draw_path_hint(dr, ds, state.common->params, path.grid_end, hflash, path.sightings_end);
        }

        const int stride = state.common->params.w + 2;
        for (int x = 1; x < ds.w + 1; ++x) {
            for (int y = 1; y < ds.h + 1; ++y) {
                bool stale = !ds.started || (ds.hflash != hflash) || changed_ascii;
                int xy = x + y * stride;
                int xi = state.common->xinfo[xy];
                int c = state.common->grid[xy];

                if (hchanged && ((x == ui.hx && y == ui.hy) || (x == ds.hx && y == ds.hy)))
                    stale = true;

                if (xi >= 0 && state.guess[xi] != ds.monsters[xi]) {
                    stale = true;
                    ds.monsters[xi] = state.guess[xi];
                }
                if (xi >= 0 && state.pencils[xi] != ds.pencils[xi]) {
                    stale = true;
                    ds.pencils[xi] = state.pencils[xi];
                }
                if (state.cell_errors[xy] != ds.cell_errors[xy]) {
                    stale = true;
                    ds.cell_errors[xy] = state.cell_errors[xy];
                }

                if (stale) {
                    draw_cell_background(dr, ds, ui, x, y);
                    if (xi < 0)
                        draw_mirror(dr, ds, x, y, hflash, c);
                    else if (state.guess[xi] == 1 || state.guess[xi] == 2 || state.guess[xi] == 4)
                        draw_big_monster(dr, ds, x, y, hflash, state.guess[xi]);
                    else
                        draw_pencils(dr, ds, x, y, state.pencils[xi]);
                }
            }
        }

        ds.hx = ui.hx;
        ds.hy = ui.hy;
        ds.hshow = ui.hshow;
        ds.hpencil = ui.hpencil;
        ds.hflash = hflash;
        ds.count_style = ui.count_style;
        ds.started = true;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs, int, GameUI *) const override {
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        return (!oldstate.solved && newstate.solved && !oldstate.cheated && !newstate.cheated)
               ? kFlashTime : 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.hshow) {
            *x = ds.border() + ui.hx * ds.tilesize;
            *y = ds.border() + (ui.hy + 1) * ds.tilesize;
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).solved ? +1 : 0;
    }
};

} // namespace puzzles::undead_game

PUZZLES_REGISTER_GAME(undead, puzzles::undead_game::UndeadGame)
