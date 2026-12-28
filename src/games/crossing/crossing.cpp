/*
 * crossing.cpp: Implementation of Nansuke/Number Skeleton puzzles
 * (C) 2013 Lennard Sprong
 * Created for Simon Tatham's Portable Puzzle Collection
 * See LICENCE for licence details
 *
 * https://www.nikoli.co.jp/en/puzzles/nansuke/
 *
 * Objective: Place all numbers in the list below into the grid.
 * Numbers can be placed horizontally or vertically. Every cell has one digit.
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
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#ifdef STANDALONE_SOLVER
#include <ctime>
#endif

namespace puzzles::crossing_game {

#ifdef STANDALONE_SOLVER
bool solver_verbose = false;
#endif

constexpr int kPreferredTileSize = 40;
constexpr int kMaximumRow = 9;
constexpr float kFlashFrame = 0.08f;
constexpr float kFlashTime = kFlashFrame * 9.0f;

constexpr int num_bit(int i) noexcept {
    return 1 << (i - 1);
}

enum Colour {
    COL_OUTERBG,
    COL_LOWLIGHT, COL_INNERBG, COL_HIGHLIGHT,
    COL_GRID, COL_ERROR,
    COL_WALL_L, COL_WALL_M, COL_WALL_H,
    COL_NUM1_L, COL_NUM1_M, COL_NUM1_H,
    COL_NUM2_L, COL_NUM2_M, COL_NUM2_H,
    COL_NUM3_L, COL_NUM3_M, COL_NUM3_H,
    COL_NUM4_L, COL_NUM4_M, COL_NUM4_H,
    COL_NUM5_L, COL_NUM5_M, COL_NUM5_H,
    COL_NUM6_L, COL_NUM6_M, COL_NUM6_H,
    COL_NUM7_L, COL_NUM7_M, COL_NUM7_H,
    COL_NUM8_L, COL_NUM8_M, COL_NUM8_H,
    COL_NUM9_L, COL_NUM9_M, COL_NUM9_H,
    NCOLOURS
};

enum DescError {
    VALID,
    INVALID_WALL,
    INVALID_TOO_LONG,
    INVALID_MAXROW,
    INVALID_DUPLICATE,
    INVALID_NUMBER
};

enum SolveStatus {
    STATUS_VALID,
    STATUS_INVALID,
    STATUS_PROGRESS
};

enum GenCell : char {
    GEN_BLANK,
    GEN_WALL,
    GEN_CELL
};

enum ErrorFlag : int {
    FE_LEFT   = 0x01,
    FE_RIGHT  = 0x02,
    FE_CENTER = FE_LEFT | FE_RIGHT,
    FE_TOP    = 0x04,
    FE_BOT    = 0x08,
    FE_MID    = FE_TOP | FE_BOT
};

struct Params : Cloneable<Params, GameParams> {
    int w = 5;
    int h = 5;
    bool sym = false;

    Params() = default;
    Params(int w_, int h_, bool sym_) : w(w_), h(h_), sym(sym_) {}
};

struct CrossingPuzzle {
    int w = 0;
    int h = 0;
    Grid2D<std::uint8_t> walls;
    int maxrow = 0;
    std::vector<std::string> numbers;

    CrossingPuzzle() = default;
    CrossingPuzzle(int w_, int h_) : w(w_), h(h_), walls(w_, h_, 0) {}
};

struct CrossingRun;
struct CrossingSolver;

struct State : Cloneable<State, GameState> {
    std::shared_ptr<CrossingPuzzle> puzzle;
    Grid2D<char> grid;
    Grid2D<int> marks;
    bool completed = false;
    bool cheated = false;

    CrossingSolver crossing_solver_init();
    int crossing_validate(const std::vector<CrossingRun> *runs_ptr,
                          std::vector<int> *done_ptr,
                          std::vector<std::uint8_t> *runerrs_ptr) const;
    int crossing_solver_marks(const CrossingSolver &solver);
    int crossing_solver_confirm();
    int crossing_solve_game();
};

struct CrossingRun {
    int row = 0;
    int start = 0;
    int len = 0;
    bool horizontal = true;
};

struct CrossingSolver {
    std::vector<CrossingRun> runs;
    std::vector<int> done;
};

struct UI : GameUI {
    int cx = 0;
    int cy = 0;
    bool cshow = false;
    bool cpencil = false;
    bool ckey = false;
    std::vector<CrossingRun> runs;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    Grid2D<int> gridfs;
    std::vector<std::uint8_t> runerrs;
    std::vector<int> done;

    int from_coord(int x) const noexcept { return (x - tilesize / 2) / tilesize; }
    int highlight_width() const noexcept { return tilesize / 10; }
};

namespace {

constexpr std::array<std::tuple<int, int, bool>, 3> kPresets = {{
    {5, 5, false},
    {7, 7, false},
    {9, 9, false},
}};

constexpr std::array<unsigned long, 9> kBgCols = {
    0xffa07a, /* lightsalmon */
    0x98fb98, /* green */
    0x7fffd4, /* aquamarine */
    0x9370db, /* medium purple */
    0xffa500, /* orange */
    0x87cefa, /* lightskyblue */
    0xddcc11, /* yellow-ish */
    0x4080ff, /* something */
    0x7092be, /* something else */
};

bool cmp_numbers(const std::string &a, const std::string &b) {
    if (a.size() != b.size())
        return a.size() < b.size();
    return a < b;
}

std::unique_ptr<State> blank_game(int w, int h, std::shared_ptr<CrossingPuzzle> puzzle) {
    auto state = std::make_unique<State>();
    state->puzzle = puzzle ? std::move(puzzle) : std::make_shared<CrossingPuzzle>(w, h);
    state->grid.resize(w, h, 0);
    state->marks.resize(w, h, 0);
    return state;
}

int crossing_read_desc(const Params &params, std::string_view desc,
                       std::unique_ptr<State> &retstate) {
    int w = params.w;
    int h = params.h;
    int valid = VALID;
    auto state = blank_game(w, h, nullptr);
    auto &walls = state->puzzle->walls;

    std::size_t pos = 0;
    int erun = 0, wrun = 0;

    /* Build walls */
    for (int i = 0; i < w * h; ++i) {
        if (erun == 0 && wrun == 0) {
            if (pos < desc.size() && std::isdigit(static_cast<unsigned char>(desc[pos]))) {
                std::size_t start = pos;
                while (pos < desc.size() && std::isdigit(static_cast<unsigned char>(desc[pos])))
                    ++pos;
                wrun = std::atoi(std::string(desc.substr(start, pos - start)).c_str());
            } else if (pos < desc.size() && desc[pos] >= 'a' && desc[pos] <= 'y') {
                erun = desc[pos] - 'a' + 1;
                ++pos;
            } else if (pos < desc.size() && desc[pos] == 'z') {
                erun = 'z' - 'a' + 1;
                ++pos;
            } else {
                valid = INVALID_WALL;
            }
        }
        if (erun > 0) {
            walls[i] = 1;
            --erun;
        } else if (erun == 0 && wrun > 0) {
            walls[i] = 0;
            --wrun;
        }
    }

    if (pos >= desc.size() || desc[pos] != ',')
        return INVALID_TOO_LONG;
    ++pos;

    int maxrow = 9;
    if (maxrow > 9)
        valid = INVALID_MAXROW;
    state->puzzle->maxrow = maxrow;

    while (pos < desc.size()) {
        std::size_t start = pos;
        while (pos < desc.size() && std::isdigit(static_cast<unsigned char>(desc[pos])))
            ++pos;
        int l = static_cast<int>(pos - start);

        if (l > maxrow)
            valid = INVALID_NUMBER;
        if (l >= 2)
            state->puzzle->numbers.emplace_back(desc.substr(start, static_cast<std::size_t>(l)));

        if (pos < desc.size())
            ++pos;
    }

    auto &nums = state->puzzle->numbers;
    std::sort(nums.begin(), nums.end(), cmp_numbers);

    for (std::size_t i = 0; i + 1 < nums.size(); ++i) {
        if (nums[i] == nums[i + 1])
            valid = INVALID_DUPLICATE;
    }

    retstate = std::move(state);
    return valid;
}

std::vector<CrossingRun> crossing_collect_runs(const CrossingPuzzle &puzzle) {
    int w = puzzle.w;
    int h = puzzle.h;
    std::vector<CrossingRun> runs;

    /* Horizontal */
    for (int y = 0; y < h; ++y) {
        bool inrun = false;
        for (int x = 0; x <= w; ++x) {
            if (inrun && (x == w || puzzle.walls[y * w + x])) {
                inrun = false;
                continue;
            } else if (x == w) {
                continue;
            }

            if (!inrun && puzzle.walls[y * w + x])
                continue;
            else if (!inrun && !puzzle.walls[y * w + x] && x < w - 1 && !puzzle.walls[y * w + x + 1]) {
                inrun = true;
                runs.push_back({y, x, 0, true});
            }

            if (inrun && !puzzle.walls[y * w + x])
                runs.back().len++;
        }
    }

    /* Vertical */
    for (int x = 0; x < w; ++x) {
        bool inrun = false;
        for (int y = 0; y <= h; ++y) {
            if (inrun && (y == h || puzzle.walls[y * w + x])) {
                inrun = false;
                continue;
            } else if (y == h) {
                continue;
            }

            if (!inrun && puzzle.walls[y * w + x])
                continue;
            else if (!inrun && !puzzle.walls[y * w + x] && y < h - 1 && !puzzle.walls[(y + 1) * w + x]) {
                inrun = true;
                runs.push_back({x, y, 0, false});
            }

            if (inrun && !puzzle.walls[y * w + x])
                runs.back().len++;
        }
    }

    return runs;
}

void crossing_iterate(const CrossingRun &run, int w, int &s, int &e, int &d) noexcept {
    if (run.horizontal) {
        s = run.row * w + run.start;
        e = run.row * w + run.start + run.len;
        d = 1;
    } else {
        s = run.start * w + run.row;
        e = (run.start + run.len) * w + run.row;
        d = w;
    }
}

} // namespace

CrossingSolver State::crossing_solver_init() {
    int s = puzzle->w * puzzle->h;
    for (int i = 0; i < s; ++i)
        marks[i] = puzzle->walls[i] ? 0 : 0x1ff;

    CrossingSolver solver;
    solver.runs = crossing_collect_runs(*puzzle);
    solver.done.assign(puzzle->numbers.size(), 0);
    return solver;
}

int State::crossing_validate(const std::vector<CrossingRun> *runs_ptr,
                             std::vector<int> *done_ptr,
                             std::vector<std::uint8_t> *runerrs_ptr) const {
    int w = puzzle->w;
    int status = STATUS_VALID;

    std::vector<CrossingRun> local_runs;
    const std::vector<CrossingRun> &runs =
        runs_ptr ? *runs_ptr : (local_runs = crossing_collect_runs(*puzzle));

    int runcount = static_cast<int>(runs.size());
    int numcount = static_cast<int>(puzzle->numbers.size());
    std::size_t done_size = static_cast<std::size_t>(std::max(runcount, numcount));

    std::vector<int> local_done;
    std::vector<int> &done = done_ptr ? *done_ptr : local_done;
    done.assign(done_size, 0);

    if (runerrs_ptr)
        runerrs_ptr->assign(static_cast<std::size_t>(runcount), 0);

    for (int i = 0; i < runcount; ++i) {
        int s = 0, e = 0, d = 0;
        crossing_iterate(runs[i], w, s, e, d);
        int len = runs[i].len;
        bool any = false;
        bool full = true;

        for (int l = 0; l < numcount; ++l) {
            const std::string &num = puzzle->numbers[l];
            if (static_cast<int>(num.size()) != len)
                continue;

            bool match = true;
            for (int j = s, k = 0; j < e; j += d, ++k) {
                if (grid[j] == 0)
                    full = false;
                if (grid[j] != (num[k] - '0'))
                    match = false;
            }

            if (match) {
                any = true;
                done[l]++;
            }
        }

        if (status == STATUS_VALID && !full)
            status = STATUS_PROGRESS;
        if (full && !any) {
            status = STATUS_INVALID;
            if (runerrs_ptr)
                (*runerrs_ptr)[i] = 1;
        }
    }

    if (status != STATUS_INVALID) {
        for (int i = 0; i < runcount; ++i) {
            if (done[i] > 1) {
                status = STATUS_INVALID;
                break;
            }
            if (done[i] == 0)
                status = STATUS_PROGRESS;
        }
    }

    return status;
}

int State::crossing_solver_marks(const CrossingSolver &solver) {
    std::array<int, 9> run_marks{};
    int ret = 0;
    int w = puzzle->w;
    int numcount = static_cast<int>(puzzle->numbers.size());

    for (const CrossingRun &run : solver.runs) {
        int s = 0, e = 0, d = 0;
        crossing_iterate(run, w, s, e, d);
        int len = run.len;

        std::fill_n(run_marks.begin(), len, 0);

        for (int l = 0; l < numcount; ++l) {
            const std::string &num = puzzle->numbers[l];
            if (solver.done[l])
                continue;
            if (static_cast<int>(num.size()) != len)
                continue;

            bool match = true;
            for (int j = s, k = 0; j < e; j += d, ++k) {
                int n = num[k] - '0';
                if (!(marks[j] & num_bit(n)))
                    match = false;
            }
            if (!match)
                continue;

            for (int k = 0; k < len; ++k) {
                int n = num[k] - '0';
                run_marks[k] |= num_bit(n);
            }
        }

        for (int j = s, k = 0; j < e; j += d, ++k) {
            if (!grid[j] && marks[j] != run_marks[k]) {
                ++ret;
                marks[j] &= run_marks[k];
            }
        }
    }
    return ret;
}

int State::crossing_solver_confirm() {
    int ret = 0;
    int s = puzzle->w * puzzle->h;
    for (int i = 0; i < s; ++i) {
        if (grid[i])
            continue;
        for (int j = 1; j <= 9; ++j) {
            if (marks[i] == num_bit(j)) {
                ++ret;
                grid[i] = static_cast<char>(j);
            }
        }
    }
    return ret;
}

int State::crossing_solve_game() {
    CrossingSolver solver = crossing_solver_init();
    int status = STATUS_PROGRESS;

    while (true) {
        status = crossing_validate(&solver.runs, &solver.done, nullptr);
        if (status != STATUS_PROGRESS)
            break;

        int done = 0;
        done += crossing_solver_marks(solver);
        done += crossing_solver_confirm();

        if (done)
            continue;
        break;
    }

    return status;
}

namespace {

bool crossing_gen_walls_checkpool(int w, int h, std::vector<char> &walls) {
    bool ret = true;

    for (int y = 0; y < h - 1; ++y) {
        for (int x = 0; x < w - 1; ++x) {
            if (walls[y * w + x] != GEN_CELL &&
                walls[y * w + x + 1] != GEN_CELL &&
                walls[(y + 1) * w + x] != GEN_CELL &&
                walls[(y + 1) * w + x + 1] != GEN_CELL) {
                ret = false;
            }

            if (walls[y * w + x + 1] == GEN_CELL &&
                walls[(y + 1) * w + x] == GEN_CELL &&
                walls[(y + 1) * w + x + 1] == GEN_CELL) {
                walls[y * w + x] = GEN_WALL;
            }

            if (walls[y * w + x] == GEN_CELL &&
                walls[(y + 1) * w + x] == GEN_CELL &&
                walls[(y + 1) * w + x + 1] == GEN_CELL) {
                walls[y * w + x + 1] = GEN_WALL;
            }

            if (walls[y * w + x] == GEN_CELL &&
                walls[y * w + x + 1] == GEN_CELL &&
                walls[(y + 1) * w + x + 1] == GEN_CELL) {
                walls[(y + 1) * w + x] = GEN_WALL;
            }

            if (walls[y * w + x] == GEN_CELL &&
                walls[y * w + x + 1] == GEN_CELL &&
                walls[(y + 1) * w + x] == GEN_CELL) {
                walls[(y + 1) * w + x + 1] = GEN_WALL;
            }
        }
    }
    return ret;
}

bool crossing_gen_walls_checkdsf(int w, int h, const std::vector<char> &walls) {
    DisjointSet dsf(w * h);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w - 1; ++x) {
            int i1 = y * w + x;
            int i2 = y * w + x + 1;
            if (walls[i1] == walls[i2])
                dsf.merge(i1, i2);
        }
    }

    for (int y = 0; y < h - 1; ++y) {
        for (int x = 0; x < w; ++x) {
            int i1 = y * w + x;
            int i2 = (y + 1) * w + x;
            if (walls[i1] == walls[i2])
                dsf.merge(i1, i2);
        }
    }

    int total = 0;
    int maxsize = -1;
    for (int i = 0; i < w * h; ++i) {
        if (walls[i] != GEN_CELL)
            continue;
        ++total;
        int sz = dsf.component_size(i);
        if (sz > maxsize)
            maxsize = sz;
    }

    return maxsize == total;
}

bool crossing_gen_walls(CrossingPuzzle &puzzle, Random rs, bool sym) {
    int w = puzzle.w;
    int h = puzzle.h;
    int s = w * h;
    std::vector<char> walls(static_cast<std::size_t>(s), GEN_BLANK);
    std::vector<int> spaces(static_cast<std::size_t>(s));
    for (int i = 0; i < s; ++i)
        spaces[i] = i;
    rs.shuffle<int>(spaces);

    for (int j = 0; j < s; ++j) {
        if (crossing_gen_walls_checkpool(w, h, walls) &&
            crossing_gen_walls_checkdsf(w, h, walls))
            break;

        int i = spaces[j];
        if (walls[i] == GEN_BLANK)
            walls[i] = GEN_CELL;
        if (sym && walls[s - (i + 1)] == GEN_BLANK)
            walls[s - (i + 1)] = GEN_CELL;
    }

    for (int i = 0; i < s; ++i)
        puzzle.walls[i] = (walls[i] != GEN_CELL) ? 1 : 0;

    return true;
}

std::vector<char> crossing_gen_grid(const CrossingPuzzle &puzzle, Random rs) {
    int s = puzzle.w * puzzle.h;
    std::vector<char> ret(static_cast<std::size_t>(s), 0);
    for (int i = 0; i < s; ++i)
        ret[i] = static_cast<char>(1 + rs.upto(9));
    return ret;
}

bool crossing_gen_numbers(CrossingPuzzle &puzzle, const std::vector<char> &grid) {
    int w = puzzle.w;
    auto runs = crossing_collect_runs(puzzle);
    bool ret = true;

    for (const CrossingRun &run : runs) {
        int s = 0, e = 0, d = 0;
        crossing_iterate(run, w, s, e, d);
        std::string num;
        int k = 0;
        for (int j = s; j < e && k <= kMaximumRow; j += d, ++k)
            num.push_back(static_cast<char>('0' + grid[j]));

        if (k > kMaximumRow) {
            ret = false;
            break;
        }
        puzzle.numbers.push_back(std::move(num));
    }

    std::sort(puzzle.numbers.begin(), puzzle.numbers.end(), cmp_numbers);

    for (std::size_t i = 0; i + 1 < puzzle.numbers.size(); ++i) {
        if (puzzle.numbers[i] == puzzle.numbers[i + 1])
            ret = false;
    }

    return ret;
}

bool crossing_gen_solve(std::shared_ptr<CrossingPuzzle> puzzle) {
    auto state = blank_game(puzzle->w, puzzle->h, std::move(puzzle));
    return state->crossing_solve_game() == STATUS_VALID;
}

bool crossing_generate(std::shared_ptr<CrossingPuzzle> puzzle, Random rs, const Params &params) {
    if (!crossing_gen_walls(*puzzle, rs, params.sym))
        return false;

    auto grid = crossing_gen_grid(*puzzle, rs);
    if (!crossing_gen_numbers(*puzzle, grid))
        return false;

    return crossing_gen_solve(std::move(puzzle));
}

void draw_err_rectangle(Drawing dr, int tx, int ty, int x, int y,
                        int w, int h, int tilesize) {
    int thick = tilesize / 10;
    int margin = tilesize / 20;

    auto clip = dr.scoped_clip(tx, ty, tilesize, tilesize);
    dr.rect(x + margin, y + margin, w - 2 * margin, thick, COL_ERROR);
    dr.rect(x + margin, y + margin, thick, h - 2 * margin, COL_ERROR);
    dr.rect(x + margin, y + h - margin - thick, w - 2 * margin, thick, COL_ERROR);
    dr.rect(x + w - margin - thick, y + margin, thick, h - 2 * margin, COL_ERROR);
}

void draw_tile(Drawing dr, const DrawState &ds, int tx, int ty,
               int low, int mid, int high) {
    int tilesize = ds.tilesize;
    int hw = ds.highlight_width();

    {
        auto clip = dr.scoped_clip(tx + 1, ty + 1, tilesize - 1, tilesize - 1);
        dr.rect(tx + 1, ty + 1, tilesize - 1, tilesize - 1, mid);

        std::array<int, 6> coords = {
            tx + tilesize, ty + tilesize,
            tx + tilesize, ty + 1,
            tx + 1, ty + tilesize
        };
        dr.polygon(coords, low, low);

        coords[0] = tx + 1;
        coords[1] = ty + 1;
        dr.polygon(coords, high, high);

        dr.rect(tx + 1 + hw, ty + 1 + hw,
                tilesize - 2 * hw, tilesize - 2 * hw, mid);
    }
    dr.update(tx, ty, tilesize, tilesize);
}

void draw_triangle(Drawing dr, int tx, int ty, int tilesize) {
    std::array<int, 6> coords = {
        tx, ty,
        tx + tilesize / 2, ty,
        tx, ty + tilesize / 2
    };
    dr.polygon(coords, COL_LOWLIGHT, COL_LOWLIGHT);
}

void draw_numbers(Drawing dr, const DrawState &ds, int w, int h,
                  const std::vector<std::string> &numbers) {
    int numcount = static_cast<int>(numbers.size());
    float tilesize = static_cast<float>(ds.tilesize);
    float hgt = 2.8f * tilesize;
    float wdt = static_cast<float>(w) * tilesize;
    int rows = 4;
    float fontsz = 0.0f;
    float whprop = 0.6f;
    float space = 0.8f;
    float yoff = (static_cast<float>(h) + 1.2f) * tilesize;

    /* Figure out the number of rows and font size that make it all fit */
    while (true) {
        fontsz = hgt / static_cast<float>(rows) / 1.4f;
        float tmpwdt = -space;
        for (int i = rows - 1; i < numcount + rows - 1; i += rows) {
            int l = static_cast<int>(numbers[std::min(i, numcount - 1)].size());
            tmpwdt += static_cast<float>(l) * whprop + space;
        }
        if (fontsz * tmpwdt <= wdt) {
            if (numcount > rows)
                space += (wdt / fontsz - tmpwdt) /
                         static_cast<float>((numcount + rows - 1) / rows - 1);
            break;
        }
        if (wdt / tmpwdt > hgt / static_cast<float>(rows + 1) / 1.4f) {
            fontsz = wdt / tmpwdt;
            break;
        }
        ++rows;
    }

    float x = 0.5f * tilesize - space * fontsz;
    float y = yoff;
    int l = 0;
    for (int i = 0; i < numcount; ++i) {
        if (i % rows == 0) {
            x += (static_cast<float>(l) * whprop + space) * fontsz;
            y = yoff;
        }
        const std::string &num = numbers[i];
        l = static_cast<int>(num.size());
        int color = ds.done[i] == 0 ? COL_GRID : (ds.done[i] == 1 ? COL_LOWLIGHT : COL_ERROR);
        dr.text(static_cast<int>(x), static_cast<int>(y), FONT_FIXED,
                static_cast<int>(fontsz), ALIGN_VNORMAL | ALIGN_HLEFT, color, num);
        y += hgt / static_cast<float>(rows);
    }
}

} // namespace

class CrossingGame final : public Game {
public:
    const char *name() const override { return "Crossing"; }
    const char *winhelp_topic() const override { return "games.crossing"; }
    const char *htmlhelp_topic() const override { return "crossing"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_encode_ui() const override { return true; }
    bool has_request_keys() const override { return true; }
    bool timing_state(const GameState &, GameUI *) const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        const auto &[w, h, sym] = kPresets[0];
        return std::make_unique<Params>(w, h, sym);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &[w, h, sym] : kPresets) {
            out.push_back({std::to_string(w) + "x" + std::to_string(h),
                           std::make_unique<Params>(w, h, sym)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &p = static_cast<Params &>(gp);
        const char *s = sv.data();
        const char *end = s + sv.size();
        p.sym = false;

        p.w = std::atoi(s);
        while (s < end && std::isdigit(static_cast<unsigned char>(*s)))
            ++s;
        if (s < end && *s == 'x') {
            ++s;
            p.h = std::atoi(s);
            while (s < end && std::isdigit(static_cast<unsigned char>(*s)))
                ++s;
        } else {
            p.h = p.w;
        }
        if (s < end && *s == 'S')
            p.sym = true;
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string out = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (full && p.sym)
            out.push_back('S');
        return out;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::boolean("Symmetric walls", p.sym),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[2].bval);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 4 && p.h < 4)
            return "The width or height must be at least 4";
        if (p.w < 2)
            return "Width must be at least 2";
        if (p.h < 2)
            return "Height must be at least 2";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto puzzle = std::make_shared<CrossingPuzzle>(p.w, p.h);

        while (!crossing_generate(puzzle, rs, p)) {
            puzzle->numbers.clear();
        }

        std::string desc;
        int erun = 0, wrun = 0;
        auto flush_erun = [&]() {
            while (erun > 0) {
                int step = std::min(erun, 26);
                desc.push_back(static_cast<char>('a' + step - 1));
                erun -= step;
            }
        };

        for (int i = 0; i < p.w * p.h; ++i) {
            if (puzzle->walls[i] && wrun > 0) {
                desc += std::to_string(wrun);
                wrun = 0;
                erun = 0;
            } else if (!puzzle->walls[i] && erun > 0) {
                flush_erun();
                wrun = 0;
            }

            if (puzzle->walls[i])
                ++erun;
            else
                ++wrun;
        }
        if (wrun > 0)
            desc += std::to_string(wrun);
        if (erun > 0)
            flush_erun();

        desc.push_back(',');

        for (std::size_t i = 0; i < puzzle->numbers.size(); ++i) {
            if (i > 0)
                desc.push_back(',');
            desc += puzzle->numbers[i];
        }

        return desc;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::unique_ptr<State> state;
        int valid = crossing_read_desc(p, desc, state);

        switch (valid) {
            case INVALID_WALL:      return "Block description contains invalid character";
            case INVALID_TOO_LONG:  return "Block description is too long";
            case INVALID_MAXROW:    return "One of the rows is too long";
            case INVALID_NUMBER:    return "One of the numbers is too long";
            case INVALID_DUPLICATE: return "Duplicate numbers are not supported";
            default:                return nullptr;
        }
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::unique_ptr<State> state;
        int valid = crossing_read_desc(p, desc, state);
        assert(valid != INVALID_WALL);
        assert(valid != INVALID_TOO_LONG);
        assert(valid != INVALID_MAXROW);
        assert(valid != INVALID_DUPLICATE);
        assert(valid != INVALID_NUMBER);
        (void)valid;
        return state;
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *, const char **) const override {
        const auto &state = static_cast<const State &>(gs);
        int s = state.puzzle->w * state.puzzle->h;
        State solved = state;
        solved.crossing_solve_game();

        std::string ret;
        ret.reserve(static_cast<std::size_t>(s + 1));
        ret.push_back('S');
        for (int i = 0; i < s; ++i) {
            if (solved.grid[i] == 0)
                ret.push_back('-');
            else
                ret.push_back(static_cast<char>('0' + solved.grid[i]));
        }
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        const CrossingPuzzle &puzzle = *state.puzzle;
        int w = puzzle.w;
        int h = puzzle.h;
        assert(puzzle.maxrow <= 9);

        std::string ret;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int idx = y * w + x;
                ret.push_back(puzzle.walls[idx]
                                  ? '#'
                                  : (state.grid[idx] ? static_cast<char>(state.grid[idx] + '0') : '.'));
            }
            ret.push_back('\n');
        }
        ret.push_back('Q');

        int pl = 0;
        for (const std::string &num : puzzle.numbers) {
            int l = static_cast<int>(num.size());
            if (pl != l) {
                ret.pop_back();
                ret += "\n" + std::to_string(l) + ": ";
            }
            pl = l;
            ret += num;
            ret.push_back(',');
        }
        return ret;
    }

    std::vector<KeyLabel> request_keys(const GameParams &) const override {
        std::vector<KeyLabel> keys;
        keys.reserve(10);
        for (int i = 0; i < 9; ++i)
            keys.push_back({std::nullopt, '1' + i});
        keys.push_back({std::nullopt, '\b'});
        return keys;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ui = std::make_unique<UI>();
        ui->runs = crossing_collect_runs(*state.puzzle);
        return ui;
    }

    const char *current_key_label(const GameUI &gui, const GameState &,
                                  int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        if (ui.cshow && button == CURSOR_SELECT)
            return ui.cpencil ? "Ink" : "Pencil";
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int ox, int oy, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        int w = state.puzzle->w;
        int h = state.puzzle->h;
        int gx = ds.from_coord(ox);
        int gy = ds.from_coord(oy);
        int cx = ui.cx;
        int cy = ui.cy;

        button &= ~MOD_MASK;

        /* Mouse click */
        if (gx >= 0 && gx < w && gy >= 0 && gy < h) {
            if (button == LEFT_BUTTON) {
                if (cx != gx || cy != gy) {
                    ui.cx = gx;
                    ui.cy = gy;
                    ui.cpencil = false;
                    ui.cshow = true;
                } else if (!ui.cshow) {
                    ui.cpencil = false;
                    ui.cshow = true;
                } else if (!ui.cpencil && state.grid[gy * w + gx] == 0) {
                    ui.cpencil = true;
                } else {
                    ui.cshow = false;
                }

                if (state.puzzle->walls[gy * w + gx])
                    ui.cshow = false;

                ui.ckey = false;
                return MoveResult::ui_update();
            } else if (button == RIGHT_BUTTON) {
                if (!ui.cshow || !ui.cpencil || cx != gx || cy != gy) {
                    ui.cx = gx;
                    ui.cy = gy;
                    ui.cpencil = true;
                    ui.cshow = true;
                } else {
                    ui.cshow = false;
                }

                if (state.grid[gy * w + gx] != 0)
                    ui.cshow = false;
                if (state.puzzle->walls[gy * w + gx])
                    ui.cshow = false;

                ui.ckey = false;
                return MoveResult::ui_update();
            }
        }

        if (IS_CURSOR_MOVE(button)) {
            move_cursor(button, &ui.cx, &ui.cy, w, h, false, nullptr);
            ui.cshow = ui.ckey = true;
            return MoveResult::ui_update();
        }

        if (ui.cshow && button == CURSOR_SELECT) {
            ui.cpencil = !ui.cpencil;
            ui.ckey = true;
            return MoveResult::ui_update();
        }

        if (ui.cshow && ((button >= '1' && button <= '9') ||
                         button == CURSOR_SELECT2 || button == '\b' || button == '0')) {
            char c = (button >= '1' && button <= '9') ? static_cast<char>(button - '0') : 0;

            if (ui.cpencil && state.grid[cy * w + cx] != 0)
                return MoveResult::none();
            if (!ui.cpencil && state.grid[cy * w + cx] == c)
                return MoveResult::none();
            if (state.puzzle->walls[cy * w + cx])
                return MoveResult::none();

            std::string move;
            move.push_back(ui.cpencil ? 'P' : 'R');
            move += std::to_string(cx) + "," + std::to_string(cy) + ",";
            move.push_back(c != 0 ? static_cast<char>('0' + c) : '-');

            if (!ui.ckey && !ui.cpencil)
                ui.cshow = false;

            return MoveResult::move(std::move(move));
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move_sv) const override {
        const auto &oldstate = static_cast<const State &>(gs);
        if (move_sv.empty())
            return nullptr;

        int w = oldstate.puzzle->w;
        int h = oldstate.puzzle->h;
        std::string mstr(move_sv);

        int x = 0, y = 0;
        char c = 0;
        if ((mstr[0] == 'P' || mstr[0] == 'R') &&
            std::sscanf(mstr.c_str() + 1, "%d,%d,%c", &x, &y, &c) == 3 &&
            x >= 0 && x < w && y >= 0 && y < h &&
            ((c >= '1' && c <= '9') || c == '-')) {
            if (oldstate.puzzle->walls[y * w + x])
                return nullptr;

            auto state = std::make_unique<State>(oldstate);
            if (mstr[0] == 'R') {
                state->grid[y * w + x] = (c == '-') ? 0 : static_cast<char>(c - '0');
            } else if (mstr[0] == 'P') {
                if (c == '-')
                    state->marks[y * w + x] = 0;
                else
                    state->marks[y * w + x] ^= num_bit(c - '0');
            }

            if (state->crossing_validate(nullptr, nullptr, nullptr) == STATUS_VALID)
                state->completed = true;

            return state;
        }

        if (mstr[0] == 'S') {
            auto state = std::make_unique<State>(oldstate);
            const char *p = mstr.c_str() + 1;
            int i = 0;
            while (*p && i < w * h) {
                if (!state->puzzle->walls[i]) {
                    char ch = *p;
                    state->grid[i] = (ch >= '1' && ch <= '9') ? static_cast<char>(ch - '0') : 0;
                }
                ++p;
                ++i;
            }
            state->completed = (state->crossing_validate(nullptr, nullptr, nullptr) == STATUS_VALID);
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
        if (ui.cshow) {
            *x = static_cast<int>((ui.cx + 0.5) * ds.tilesize);
            *y = static_cast<int>((ui.cy + 0.5) * ds.tilesize);
            *w = *h = ds.tilesize;
        }
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *,
                      int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        x = (p.w + 1) * tilesize;
        y = (p.h + 1 + 3) * tilesize;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &,
                  int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<float> flat(NCOLOURS * 3, 0.0f);

        game_mkhighlight(fe, flat.data(), COL_INNERBG, COL_HIGHLIGHT, COL_LOWLIGHT);
        frontend_default_colour(fe, &flat[COL_OUTERBG * 3]);

        for (int i = 0; i < 3; ++i) {
            flat[COL_GRID * 3 + i] = 0.0f;
            flat[COL_WALL_M * 3 + i] = 0.3f;
        }

        flat[COL_ERROR * 3 + 0] = 1.0f;
        flat[COL_ERROR * 3 + 1] = 0.0f;
        flat[COL_ERROR * 3 + 2] = 0.0f;

        game_mkhighlight_specific(fe, flat.data(), COL_WALL_M, COL_WALL_H, COL_WALL_L);

        for (int c = 0; c < 9; ++c) {
            int idx = COL_NUM1_M + c * 3;
            flat[idx * 3 + 0] = static_cast<float>((kBgCols[c] & 0xff0000) >> 16) / 256.0f;
            flat[idx * 3 + 1] = static_cast<float>((kBgCols[c] & 0x00ff00) >> 8) / 256.0f;
            flat[idx * 3 + 2] = static_cast<float>(kBgCols[c] & 0x0000ff) / 256.0f;
            game_mkhighlight_specific(fe, flat.data(), idx, COL_NUM1_H + c * 3, COL_NUM1_L + c * 3);
        }

        std::vector<RGB> ret(NCOLOURS);
        for (int i = 0; i < NCOLOURS; ++i)
            ret[i] = {flat[i * 3 + 0], flat[i * 3 + 1], flat[i * 3 + 2]};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        int s = state.puzzle->w * state.puzzle->h;
        ds->gridfs.resize(state.puzzle->w, state.puzzle->h, 0);
        ds->runerrs.assign(static_cast<std::size_t>(s), 0);
        ds->done.assign(static_cast<std::size_t>(s), 0);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds, const GameState *,
                const GameState &gs, int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(gs);
        const auto &ui = *static_cast<const UI *>(gui);
        const CrossingPuzzle &puzzle = *state.puzzle;

        int tilesize = ds.tilesize;
        int w = puzzle.w;
        int h = puzzle.h;
        bool cshow = ui.cshow && flashtime == 0.0f;
        bool flash = (flashtime > 0.0f) && (static_cast<int>(flashtime / kFlashFrame) != 0);

        dr.rect(0, 0, (w + 1) * tilesize, (h + 1 + 3) * tilesize, COL_OUTERBG);
        dr.update(0, 0, (w + 1) * tilesize, (h + 1 + 3) * tilesize);

        /* Find errors */
        ds.gridfs.fill(0);
        state.crossing_validate(&ui.runs, &ds.done, &ds.runerrs);

        for (std::size_t i = 0; i < ui.runs.size(); ++i) {
            if (!ds.runerrs[i])
                continue;
            bool horizontal = ui.runs[i].horizontal;
            int s = 0, e = 0, d = 0;
            crossing_iterate(ui.runs[i], w, s, e, d);

            for (int j = s; j < e; j += d) {
                if (j == s)
                    ds.gridfs[j] |= horizontal ? FE_LEFT : FE_TOP;
                else if (j == e - d)
                    ds.gridfs[j] |= horizontal ? FE_RIGHT : FE_BOT;
                else
                    ds.gridfs[j] |= horizontal ? FE_CENTER : FE_MID;
            }
        }

        char buf[2] = {0, '\0'};

        /* Draw cells */
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int idx = y * w + x;
                int tile = ds.gridfs[idx];
                int tx = x * tilesize + tilesize / 2;
                int ty = y * tilesize + tilesize / 2;

                if (!state.grid[idx]) {
                    int color = (cshow && !ui.cpencil && !ui.ckey && ui.cx == x && ui.cy == y)
                                    ? COL_HIGHLIGHT
                                    : COL_INNERBG;
                    dr.rect(tx, ty, tilesize, tilesize, color);
                }

                if (puzzle.walls[idx]) {
                    draw_tile(dr, ds, tx, ty, COL_WALL_H, COL_WALL_M, COL_WALL_L);
                } else if (state.grid[idx]) {
                    int n = state.grid[idx];
                    int c = n - 1;
                    buf[0] = static_cast<char>(n + '0');
                    if (flash)
                        c = (x + y + static_cast<int>(flash)) % 9;
                    int color = COL_NUM1_M + c * 3;

                    if (cshow && !ui.cpencil && !ui.ckey && ui.cx == x && ui.cy == y) {
                        draw_tile(dr, ds, tx, ty, color + 1, color, color - 1);
                        dr.text_outline( (x + 1) * tilesize, (y + 1) * tilesize,
                                            FONT_VARIABLE, tilesize / 2,
                                            ALIGN_HCENTRE | ALIGN_VCENTRE,
                                            color - 1, COL_GRID, buf);
                    } else {
                        draw_tile(dr, ds, tx, ty, color - 1, color, color + 1);
                        dr.text_outline( (x + 1) * tilesize, (y + 1) * tilesize,
                                            FONT_VARIABLE, tilesize / 2,
                                            ALIGN_HCENTRE | ALIGN_VCENTRE,
                                            color + 1, COL_GRID, buf);
                    }
                }

                /* Draw errors */
                if (tile & (FE_LEFT | FE_RIGHT)) {
                    int left = tx + 1, right = tx + tilesize;
                    if (tile & FE_LEFT)
                        right += tilesize / 2;
                    if (tile & FE_RIGHT)
                        left -= tilesize / 2;
                    draw_err_rectangle(dr, tx, ty, left, ty + 1, right - left,
                                       tilesize - 1, tilesize);
                }
                if (tile & (FE_TOP | FE_BOT)) {
                    int top = ty + 1, bottom = ty + tilesize;
                    if (tile & FE_TOP)
                        bottom += tilesize / 2;
                    if (tile & FE_BOT)
                        top -= tilesize / 2;
                    draw_err_rectangle(dr, tx, ty, tx + 1, top, tilesize - 1,
                                       bottom - top, tilesize);
                }

                if (cshow && ui.cpencil && ui.cx == x && ui.cy == y)
                    draw_triangle(dr, tx, ty, tilesize);

                if (!puzzle.walls[idx] && !state.grid[idx]) {
                    /* Draw pencil marks */
                    int nhints = 0;
                    for (int i = 0; i < 9; ++i)
                        if (state.marks[idx] & (1 << i))
                            ++nhints;

                    int hw = 1;
                    while (hw * hw < nhints)
                        ++hw;
                    if (hw < 3)
                        hw = 3;
                    int hh = (nhints + hw - 1) / hw;
                    if (hh < 2)
                        hh = 2;
                    int hmax = std::max(hw, hh);
                    int fontsz = tilesize / (hmax * (11 - hmax) / 8);

                    for (int i = 0, j = 0; i < 9; ++i) {
                        if (state.marks[idx] & (1 << i)) {
                            int hx = j % hw, hy = j / hw;
                            int color = COL_NUM1_L + i * 3;
                            buf[0] = static_cast<char>(i + '1');
                            dr.text(tx + (4 * hx + 3) * tilesize / (4 * hw + 2),
                                    ty + (4 * hy + 3) * tilesize / (4 * hh + 2),
                                    FONT_VARIABLE, fontsz,
                                    ALIGN_VCENTRE | ALIGN_HCENTRE, color, buf);
                            ++j;
                        }
                    }
                }

                /* Keyboard cursor */
                if (cshow && !ui.cpencil && ui.ckey && ui.cx == x && ui.cy == y)
                    dr.rect_corners((1 + x) * tilesize, (1 + y) * tilesize,
                                    static_cast<int>(tilesize * 0.35), COL_HIGHLIGHT);

                dr.rect_outline(tx, ty, tilesize + 1, tilesize + 1, COL_GRID);
            }
        }

        draw_numbers(dr, ds, w, h, puzzle.numbers);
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
};

} // namespace puzzles::crossing_game

PUZZLES_REGISTER_GAME(crossing, puzzles::crossing_game::CrossingGame)

/* ***************** *
 * Standalone solver *
 * ***************** */

#ifdef STANDALONE_SOLVER

namespace {

const char *quis = nullptr;

[[noreturn]] void usage_exit(const char *msg) {
    if (msg)
        std::fprintf(stderr, "%s: %s\n", quis, msg);
    std::fprintf(stderr,
                 "Usage: %s [-v] [--seed SEED] <params> | [game_id [game_id ...]]\n",
                 quis);
    std::exit(1);
}

} // namespace

int main(int argc, char *argv[]) {
    using namespace puzzles;
    using namespace puzzles::crossing_game;

    CrossingGame game;
    std::time_t seed = std::time(nullptr);
    std::unique_ptr<GameParams> params;
    char *id = nullptr;
    char *desc = nullptr;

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
        puzzles::RandomState rs(reinterpret_cast<const char *>(&seed), sizeof(std::time_t));
        if (!params)
            params = game.default_params();
        std::string encoded = game.encode_params(*params, true);
        std::printf("Generating puzzle with parameters %s\n", encoded.c_str());

        std::optional<std::string> aux;
        std::string desc_gen = game.new_desc(*params, Random(rs), aux, false);

        if (!solver_verbose) {
            auto st = game.new_game(nullptr, *params, desc_gen);
            std::string fmt = game.text_format(*st);
            std::fputs(fmt.c_str(), stdout);
        }

        std::printf("\nGame ID: %s\n", desc_gen.c_str());
    } else {
        if (const char *err = game.validate_desc(*params, desc)) {
            std::fprintf(stderr, "Description is invalid\n");
            std::fprintf(stderr, "%s", err);
            std::exit(1);
        }

        auto input = game.new_game(nullptr, *params, desc);
        const char *error = nullptr;
        auto move = game.solve(*input, *input, nullptr, &error);
        if (!move) {
            std::fprintf(stderr, "Solve failed: %s\n", error ? error : "unknown error");
            return 1;
        }
        auto solved = game.execute_move(*input, *move);
        if (!solved) {
            std::fprintf(stderr, "Execute move failed\n");
            return 1;
        }

        std::string fmt = game.text_format(*solved);
        std::fputs(fmt.c_str(), stdout);
    }

    return 0;
}

#endif
