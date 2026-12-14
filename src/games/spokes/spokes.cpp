/*
 * spokes.cpp: Implementation of Spokes Puzzle
 * (C) 2014 Lennard Sprong
 * Created for Simon Tatham's Portable Puzzle Collection
 * See LICENCE for licence details
 *
 * Objective: Draw lines to connect every hub into one group.
 * Lines can only be drawn between two points on two hubs.
 * The number on each hub indicates the number of connections.
 * Diagonal lines cannot cross.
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
#include <ctime>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#ifdef STANDALONE_SOLVER
bool solver_debug = false;
#endif

namespace puzzles::spokes_game {

enum Colour {
    COL_BACKGROUND,
    COL_BORDER,
    COL_HOLDING,
    COL_LINE,
    COL_MARK,
    COL_DONE,
    COL_ERROR,
    COL_CURSOR,
    NCOLOURS
};

enum Difficulty {
    DIFF_LIMITED = -1,
    DIFF_EASY = 0,
    DIFF_TRICKY = 1,
    DIFF_HARD = 2,
    DIFFCOUNT = 3
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = { "Easy", "Tricky", "Hard" };
constexpr std::array<char, DIFFCOUNT> kDiffChars = { 'e', 't', 'h' };
constexpr const char *kDiffConfig = ":Easy:Tricky:Hard";

using hub_t = unsigned int;

constexpr hub_t SPOKE_MASK   = 3u;
constexpr int SPOKE_HIDDEN   = 0;
constexpr int SPOKE_EMPTY    = 1;
constexpr int SPOKE_LINE     = 2;
constexpr int SPOKE_MARKED   = 3;
constexpr hub_t SPOKES_DEFAULT = 0x5555u;

constexpr int get_spoke(hub_t s, int d) noexcept {
    return static_cast<int>((s >> (d * 2)) & SPOKE_MASK);
}

constexpr void set_spoke(hub_t &s, int d, int v) noexcept {
    s &= ~(SPOKE_MASK << (d * 2));
    s |= (static_cast<hub_t>(v) << (d * 2));
}

constexpr int inv_dir(int d) noexcept { return d ^ 4; }

enum Direction {
    DIR_RIGHT, DIR_BOTRIGHT, DIR_BOT, DIR_BOTLEFT,
    DIR_LEFT, DIR_TOPLEFT, DIR_TOP, DIR_TOPRIGHT
};

struct SpokeDir {
    int dx, dy;
    float rx, ry;
};

constexpr float kSqrtHalf = 0.70710678118654752440084436210485f;
constexpr std::array<SpokeDir, 8> kSpokeDirs = {{
    {  1,  0,  1.0f,       0.0f },
    {  1,  1,  kSqrtHalf,  kSqrtHalf },
    {  0,  1,  0.0f,       1.0f },
    { -1,  1, -kSqrtHalf,  kSqrtHalf },
    { -1,  0, -1.0f,       0.0f },
    { -1, -1, -kSqrtHalf, -kSqrtHalf },
    {  0, -1,  0.0f,      -1.0f },
    {  1, -1,  kSqrtHalf, -kSqrtHalf },
}};

enum SolverStatus { STATUS_INVALID, STATUS_INCOMPLETE, STATUS_VALID };
enum DragMode { DRAG_NONE, DRAG_LEFT, DRAG_RIGHT };

constexpr int kActionLimit = 4;
constexpr float kFlashFrame = 0.12f;
constexpr float kFlashTime = kFlashFrame * 5.0f;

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
    Grid2D<signed char> numbers;
    Grid2D<hub_t> spokes;
    bool completed = false;
    bool cheated = false;
};

struct SpokesScratch {
    std::vector<int> nodes;
    std::vector<int> lines;
    std::vector<int> marked;
    DisjointSet dsf;
    std::vector<int> open;

    explicit SpokesScratch(int size)
        : nodes(static_cast<std::size_t>(size), 0),
          lines(static_cast<std::size_t>(size), 0),
          marked(static_cast<std::size_t>(size), 0),
          dsf(size),
          open(static_cast<std::size_t>(size), 0) {}
};

struct UI : GameUI {
    int drag_start = -1;
    int drag_end = -1;
    int drag = DRAG_NONE;
    bool cshow = false;
    int cx = 0;
    int cy = 0;
};

struct DrawState : GameDrawState {
    ::drawing *dr = nullptr;
    int tilesize = 0;
    SpokesScratch scratch;
    Grid2D<hub_t> spokes;
    Grid2D<unsigned int> colors;
    Grid2D<signed char> corners;

    blitter *bl = nullptr;
    bool bl_on = false;
    int blx = -1;
    int bly = -1;
    int blr = -1;
    int bls = -1;

    DrawState(::drawing *dr_, int w, int h)
        : dr(dr_),
          scratch(w * h),
          spokes(w, h, ~hub_t{0}),
          colors(w, h, ~0u),
          corners(w, h, static_cast<signed char>(-1)) {}

    ~DrawState() override {
        if (bl && dr)
            blitter_free(dr, bl);
    }

    int from_coord(int c) const noexcept { return c / tilesize; }
    int to_coord(int c) const noexcept { return c * tilesize + tilesize / 2; }
};

namespace {

void reset_blank_game(const Params &params, State &state) {
    int w = params.w;
    int h = params.h;
    state.w = w;
    state.h = h;
    state.completed = false;
    state.cheated = false;

    if (state.numbers.width() != w || state.numbers.height() != h) {
        state.numbers.resize(w, h, 8);
        state.spokes.resize(w, h, SPOKES_DEFAULT);
    } else {
        state.numbers.fill(8);
        state.spokes.fill(SPOKES_DEFAULT);
    }

    for (int x = 0; x < w; ++x) {
        set_spoke(state.spokes(x, 0), DIR_TOPLEFT, SPOKE_HIDDEN);
        set_spoke(state.spokes(x, 0), DIR_TOP, SPOKE_HIDDEN);
        set_spoke(state.spokes(x, 0), DIR_TOPRIGHT, SPOKE_HIDDEN);

        set_spoke(state.spokes(x, h - 1), DIR_BOTLEFT, SPOKE_HIDDEN);
        set_spoke(state.spokes(x, h - 1), DIR_BOT, SPOKE_HIDDEN);
        set_spoke(state.spokes(x, h - 1), DIR_BOTRIGHT, SPOKE_HIDDEN);
    }

    for (int y = 0; y < h; ++y) {
        set_spoke(state.spokes(0, y), DIR_TOPLEFT, SPOKE_HIDDEN);
        set_spoke(state.spokes(0, y), DIR_LEFT, SPOKE_HIDDEN);
        set_spoke(state.spokes(0, y), DIR_BOTLEFT, SPOKE_HIDDEN);

        set_spoke(state.spokes(w - 1, y), DIR_TOPRIGHT, SPOKE_HIDDEN);
        set_spoke(state.spokes(w - 1, y), DIR_RIGHT, SPOKE_HIDDEN);
        set_spoke(state.spokes(w - 1, y), DIR_BOTRIGHT, SPOKE_HIDDEN);
    }
}

int spokes_place(State &state, int i, int dir, int s) {
    int w = state.w;
    set_spoke(state.spokes[i], dir, s);

    int x = (i % w) + kSpokeDirs[dir].dx;
    int y = (i / w) + kSpokeDirs[dir].dy;
    if (x >= 0 && x < w && y >= 0 && y < state.h)
        set_spoke(state.spokes(x, y), inv_dir(dir), s);

    return 1;
}

int spokes_count(hub_t hub, int s) noexcept {
    int ret = 0;
    for (int j = 0; j < 8; ++j)
        if (get_spoke(hub, j) == s) ++ret;
    return ret;
}

void spokes_solver_recount(const State &state, SpokesScratch &solver, bool full) {
    int w = state.w, h = state.h, wh = w * h;
    for (int i = 0; i < wh; ++i) {
        hub_t hub = state.spokes[i];
        solver.nodes[i] = 8 - spokes_count(hub, SPOKE_HIDDEN);
        solver.lines[i] = spokes_count(hub, SPOKE_LINE);
        solver.marked[i] = spokes_count(hub, SPOKE_MARKED);
    }

    if (full) {
        for (int y = 0; y < h - 1; ++y) {
            for (int x = 0; x < w - 1; ++x) {
                int i = y * w + x;
                hub_t hub = state.spokes[i];
                hub_t hub2 = state.spokes[i + 1];

                if (get_spoke(hub, DIR_BOTRIGHT) == SPOKE_LINE &&
                    get_spoke(hub2, DIR_BOTLEFT) == SPOKE_EMPTY) {
                    solver.marked[i + 1]++;
                    solver.marked[i + w]++;
                }
                if (get_spoke(hub2, DIR_BOTLEFT) == SPOKE_LINE &&
                    get_spoke(hub, DIR_BOTRIGHT) == SPOKE_EMPTY) {
                    solver.marked[i]++;
                    solver.marked[i + w + 1]++;
                }
            }
        }
    }

    solver.dsf.reinit();

    if (!state.numbers[0]) {
        for (int i = 1; i < wh; ++i) {
            if (state.numbers[i]) {
                solver.dsf.merge(i, 0);
                break;
            }
        }
    }

    for (int i = 0; i < wh; ++i) {
        if (!state.numbers[i]) {
            solver.dsf.merge(i, 0);
        } else {
            for (int j = 0; j < 4; ++j) {
                int x = (i % w) + kSpokeDirs[j].dx;
                int y = (i / w) + kSpokeDirs[j].dy;
                if (x >= 0 && x < w && y >= 0 && y < h &&
                    get_spoke(state.spokes[i], j) == SPOKE_LINE)
                    solver.dsf.merge(i, y * w + x);
            }
        }
    }
}

int spokes_solver_full(State &state, const SpokesScratch &solver) {
    int ret = 0;
    int s = state.w * state.h;
    for (int i = 0; i < s; ++i) {
        bool changed = false;
        if (solver.nodes[i] - solver.marked[i] == state.numbers[i]) {
            for (int j = 0; j < 8; ++j) {
                if (get_spoke(state.spokes[i], j) == SPOKE_EMPTY) {
                    spokes_place(state, i, j, SPOKE_LINE);
                    changed = true;
                }
            }
        }
        if (solver.lines[i] == state.numbers[i]) {
            for (int j = 0; j < 8; ++j) {
                if (get_spoke(state.spokes[i], j) == SPOKE_EMPTY) {
                    spokes_place(state, i, j, SPOKE_MARKED);
                    changed = true;
                }
            }
        }
        if (changed) ++ret;
    }
    return ret;
}

int spokes_solver_diagonal(State &state) {
    int ret = 0;
    int w = state.w, h = state.h;
    for (int y = 0; y < h - 1; ++y) {
        for (int x = 0; x < w - 1; ++x) {
            int i = y * w + x;
            if (get_spoke(state.spokes[i], DIR_BOTRIGHT) == SPOKE_LINE &&
                get_spoke(state.spokes[i + 1], DIR_BOTLEFT) == SPOKE_EMPTY)
                ret += spokes_place(state, i + 1, DIR_BOTLEFT, SPOKE_MARKED);

            if (get_spoke(state.spokes[i], DIR_BOTRIGHT) == SPOKE_EMPTY &&
                get_spoke(state.spokes[i + 1], DIR_BOTLEFT) == SPOKE_LINE)
                ret += spokes_place(state, i, DIR_BOTRIGHT, SPOKE_MARKED);
        }
    }
    return ret ? 1 : 0;
}

int spokes_solver_ones(State &state) {
    int ret = 0;
    int count = 0;
    int w = state.w, h = state.h;
    for (int i = 0; i < w * h; ++i)
        if (state.numbers[i]) ++count;
    if (count == 2) return 0;

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (state.numbers(x, y) != 1) continue;
            for (int j = 0; j < 4; ++j) {
                int dx = x + kSpokeDirs[j].dx;
                int dy = y + kSpokeDirs[j].dy;
                if (dx < 0 || dx >= w || dy < 0 || dy >= h) continue;
                if (state.numbers(dx, dy) == 1)
                    ret += spokes_place(state, y * w + x, j, SPOKE_MARKED);
            }
        }
    }
    return ret;
}

void spokes_find_isolated(const State &state, SpokesScratch &solver) {
    int wh = state.w * state.h;
    std::fill(solver.open.begin(), solver.open.end(), 0);
    for (int i = 0; i < wh; ++i)
        solver.open[solver.dsf.canonify(i)] += state.numbers[i] - solver.lines[i];
}

int spokes_validate(const State &state, SpokesScratch *solver_ptr) {
    int wh = state.w * state.h;
    std::optional<SpokesScratch> local_scratch;
    if (!solver_ptr) {
        local_scratch.emplace(wh);
        solver_ptr = &*local_scratch;
    }
    SpokesScratch &solver = *solver_ptr;

    int ret = STATUS_VALID;
    spokes_solver_recount(state, solver, false);

    for (int i = 0; i < wh && ret != STATUS_INVALID; ++i) {
        if (solver.lines[i] < state.numbers[i])
            ret = STATUS_INCOMPLETE;
        if (solver.marked[i] > solver.nodes[i] - state.numbers[i])
            ret = STATUS_INVALID;
        if (solver.lines[i] > state.numbers[i])
            ret = STATUS_INVALID;
    }

    for (int i = 0; i < wh && ret != STATUS_INVALID; ++i) {
        if (get_spoke(state.spokes[i], DIR_BOTRIGHT) == SPOKE_LINE &&
            get_spoke(state.spokes[i + 1], DIR_BOTLEFT) == SPOKE_LINE)
            ret = STATUS_INVALID;
    }

    if (ret != STATUS_INVALID) {
        spokes_find_isolated(state, solver);
        for (int i = 0; i < wh && ret != STATUS_INVALID; ++i) {
            if (solver.open[i] == 0 && solver.dsf.canonify(i) == i &&
                solver.dsf.component_size(i) < wh)
                ret = STATUS_INVALID;
        }
    }

    return ret;
}

std::string format_state_text(const State &state) {
    int w = state.w, h = state.h;
    std::string ret;
    ret.reserve(static_cast<std::size_t>((w * 2) * (h * 2 - 1)));

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i = y * w + x;
            ret.push_back(state.numbers[i] ? static_cast<char>(state.numbers[i] + '0') : ' ');
            ret.push_back(x == w - 1 ? '\n' :
                          get_spoke(state.spokes[i], DIR_RIGHT) == SPOKE_LINE ? '-' : ' ');
        }
        if (y == h - 1) break;
        for (int x = 0; x < w; ++x) {
            int i = y * w + x;
            ret.push_back(get_spoke(state.spokes[i], DIR_BOT) == SPOKE_LINE ? '|' : ' ');
            ret.push_back(x == w - 1 ? '\n' :
                          get_spoke(state.spokes[i], DIR_BOTRIGHT) == SPOKE_LINE ? '\\' :
                          get_spoke(state.spokes[i + 1], DIR_BOTLEFT) == SPOKE_LINE ? '/' : ' ');
        }
    }
    return ret;
}

int spokes_solve(State &state, SpokesScratch *solver_ptr, int diff);

int spokes_solver_attempt(State &state, State &copy, SpokesScratch &solver, int diff) {
    int ret = 0;
    int wh = state.w * state.h;
#ifdef STANDALONE_SOLVER
    bool temp_debug = solver_debug;
    solver_debug = false;
#endif
    for (int i = 0; i < wh; ++i) {
        for (int dir = 0; dir < 8; ++dir) {
            for (int l = 0; l < 2; ++l) {
                if (get_spoke(state.spokes[i], dir) != SPOKE_EMPTY)
                    continue;
                copy = state;
                spokes_place(copy, i, dir, l ? SPOKE_LINE : SPOKE_MARKED);
                if (spokes_solve(copy, &solver, diff) == STATUS_INVALID)
                    ret += spokes_place(state, i, dir, l ? SPOKE_MARKED : SPOKE_LINE);
            }
        }
    }
#ifdef STANDALONE_SOLVER
    solver_debug = temp_debug;
#endif
    return ret;
}

int spokes_solve(State &state, SpokesScratch *solver_ptr, int diff) {
    std::optional<SpokesScratch> local_scratch;
    if (!solver_ptr) {
        local_scratch.emplace(state.w * state.h);
        solver_ptr = &*local_scratch;
    }
    SpokesScratch &solver = *solver_ptr;

    spokes_solver_ones(state);

    State copy;
    int total = 0;
    while (true) {
        if (spokes_validate(state, &solver) != STATUS_INCOMPLETE)
            break;
        if (diff == DIFF_LIMITED && total >= kActionLimit)
            break;

        if (int action = spokes_solver_full(state, solver)) {
            total += action;
            continue;
        }
        if (int action = spokes_solver_diagonal(state)) {
            total += action;
            continue;
        }
        if (diff < DIFF_TRICKY)
            break;
        if (diff == DIFF_TRICKY && spokes_solver_attempt(state, copy, solver, DIFF_LIMITED))
            continue;
        if (diff < DIFF_HARD)
            break;
        if (spokes_solver_attempt(state, copy, solver, DIFF_EASY))
            continue;
        break;
    }

    int ret = spokes_validate(state, &solver);

#ifdef STANDALONE_SOLVER
    if (solver_debug) {
        std::string fmt = format_state_text(state);
        std::fputs(fmt.c_str(), stdout);
        if (ret != STATUS_VALID) {
            std::printf("Puzzle is %s\n", ret == STATUS_INVALID ? "invalid" : "incomplete");
        } else {
            std::printf("Difficulty: %s\n", kDiffNames[diff]);
        }
        std::printf("\n");
    }
#endif

    return ret;
}

int spokes_generate_hubs(const Params &params, State &state, std::vector<int> &temp, Random rs) {
    int w = params.w, h = params.h;
    int ret = 0;

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w - 1; ++x) {
            spokes_place(state, y * w + x, DIR_RIGHT, SPOKE_LINE);
            temp[ret++] = ((y * w + x) << 3) | DIR_RIGHT;
        }
    }
    for (int y = 0; y < h - 1; ++y) {
        for (int x = 0; x < w; ++x) {
            spokes_place(state, y * w + x, DIR_BOT, SPOKE_LINE);
            temp[ret++] = ((y * w + x) << 3) | DIR_BOT;
        }
    }
    for (int y = 0; y < h - 1; ++y) {
        for (int x = 0; x < w - 1; ++x) {
            if (rs.upto(2)) {
                spokes_place(state, y * w + x, DIR_BOTRIGHT, SPOKE_LINE);
                temp[ret++] = ((y * w + x) << 3) | DIR_BOTRIGHT;
            } else {
                spokes_place(state, y * w + x + 1, DIR_BOTLEFT, SPOKE_LINE);
                temp[ret++] = ((y * w + x + 1) << 3) | DIR_BOTLEFT;
            }
        }
    }
    return ret;
}

int spokes_generate_clear(State &state) {
    int w = state.w, h = state.h;
    int ret = 0;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (state.numbers(x, y)) {
                for (int d = 0; d < 8; ++d) {
                    if (get_spoke(state.spokes(x, y), d) != SPOKE_HIDDEN)
                        set_spoke(state.spokes(x, y), d, SPOKE_EMPTY);
                }
            } else {
                state.spokes(x, y) = 0;
                ++ret;
                for (int d = 0; d < 8; ++d) {
                    int dx = x + kSpokeDirs[d].dx;
                    int dy = y + kSpokeDirs[d].dy;
                    if (dx < 0 || dx >= w || dy < 0 || dy >= h) continue;
                    set_spoke(state.spokes(dx, dy), inv_dir(d), SPOKE_HIDDEN);
                }
            }
        }
    }
    return ret;
}

bool spokes_generate(const Params &params, State &generated, State &state,
                     SpokesScratch &solver, std::vector<int> &temp, Random rs) {
    int w = params.w, h = params.h, wh = w * h;
    reset_blank_game(params, generated);
    int count = spokes_generate_hubs(params, generated, temp, rs);
    rs.shuffle(std::span<int>(temp.data(), static_cast<std::size_t>(count)));

    for (int j = 0; j < count; ++j) {
        int i = temp[j] >> 3;
        int d = temp[j] & 7;
        int i2 = i + kSpokeDirs[d].dy * w + kSpokeDirs[d].dx;

        for (int k = 0; k < wh; ++k)
            state.numbers[k] = static_cast<signed char>(spokes_count(generated.spokes[k], SPOKE_LINE));

        if (state.numbers[i] == 1 || state.numbers[i2] == 1)
            continue;

        reset_blank_game(params, state);
        spokes_place(generated, i, d, SPOKE_EMPTY);

        for (int k = 0; k < wh; ++k)
            state.numbers[k] = static_cast<signed char>(spokes_count(generated.spokes[k], SPOKE_LINE));

        spokes_generate_clear(state);
        if (spokes_solve(state, &solver, params.diff) != STATUS_VALID)
            spokes_place(generated, i, d, SPOKE_LINE);
    }

    for (int k = 0; k < wh; ++k)
        state.numbers[k] = static_cast<signed char>(spokes_count(generated.spokes[k], SPOKE_LINE));

    return params.diff == DIFF_EASY ||
           spokes_solve(state, &solver, params.diff - 1) != STATUS_VALID;
}

void spokes_draw_hub(Drawing dr, int tx, int ty, float radius,
                     float thick, hub_t hub, int border, int fill, int mark) {
    float edge = radius - thick;
    float pr = radius / 4.0f;

    dr.circle(tx, ty, static_cast<int>(radius), border, border);
    for (int d = 0; d < 8; ++d) {
        if (get_spoke(hub, d) != SPOKE_HIDDEN) {
            int px = static_cast<int>(tx + edge * kSpokeDirs[d].rx);
            int py = static_cast<int>(ty + edge * kSpokeDirs[d].ry);
            dr.circle(px, py, static_cast<int>(pr + thick), border, border);

            int c = (get_spoke(hub, d) == SPOKE_MARKED) ? mark : fill;
            dr.circle(px, py, static_cast<int>(pr), c, c);
        }
    }
    dr.circle(tx, ty, static_cast<int>(edge), fill, fill);
}

} // namespace

class SpokesGame final : public Game {
public:
    const char *name() const override { return "Spokes"; }
    const char *winhelp_topic() const override { return "games.spokes"; }
    const char *htmlhelp_topic() const override { return "spokes"; }
    int preferred_tilesize() const override { return 72; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    bool wants_statusbar() const override { return false; }
    bool is_timed() const override { return false; }
    bool timing_state(const GameState &, GameUI *) const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(6, 6, DIFF_EASY);
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<std::tuple<int, int, int>, 6> kPresets = {{
            {4, 4, DIFF_EASY}, {4, 4, DIFF_TRICKY}, {4, 4, DIFF_HARD},
            {6, 6, DIFF_EASY}, {6, 6, DIFF_TRICKY}, {6, 6, DIFF_HARD},
        }};
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (auto [w, h, diff] : kPresets) {
            std::string title = std::to_string(w) + "x" + std::to_string(h) + " " + kDiffNames[diff];
            out.push_back({std::move(title), std::make_unique<Params>(w, h, diff)});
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
        const auto &params = static_cast<const Params &>(gp);
        std::string ret = std::to_string(params.w) + "x" + std::to_string(params.h);
        if (full) {
            ret.push_back('d');
            ret.push_back(kDiffChars[params.diff]);
        }
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &params = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", params.w),
            ConfigField::integer("Height", params.h),
            ConfigField::choices("Difficulty", kDiffConfig, params.diff),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[2].selected);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        if (params.w < 2)
            return "Width must be at least 2";
        if (params.h < 2)
            return "Height must be at least 2";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        int wh = params.w * params.h;
        State state, generated;
        reset_blank_game(params, state);
        reset_blank_game(params, generated);
        std::vector<int> temp(static_cast<std::size_t>(wh * 3), 0);
        SpokesScratch solver(wh);

        int attempts = 0;
        while (!spokes_generate(params, generated, state, solver, temp, rs))
            ++attempts;

#ifdef STANDALONE_SOLVER
        if (solver_debug)
            std::printf("Generated puzzle in %d attempts\n", attempts);
#else
        (void)attempts;
#endif

        std::string ret(static_cast<std::size_t>(wh), '0');
        for (int i = 0; i < wh; ++i)
            ret[i] = static_cast<char>(state.numbers[i] + '0');
        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        std::size_t s = static_cast<std::size_t>(params.w) * static_cast<std::size_t>(params.h);
        for (std::size_t i = 0; i < s; ++i) {
            if (i >= desc.size())
                return "Description too short";
            if ((desc[i] >= '0' && desc[i] <= '8') || desc[i] == 'X')
                continue;
            return "Invalid character in description";
        }
        if (desc.size() > s)
            return "Description too long";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.w, h = params.h;
        auto state = std::make_unique<State>();
        reset_blank_game(params, *state);

        for (int i = 0; i < w * h; ++i) {
            char c = desc[static_cast<std::size_t>(i)];
            state->numbers[i] = (c >= '0' && c <= '8') ? static_cast<signed char>(c - '0') : static_cast<signed char>(-1);
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (state->numbers(x, y) > 0)
                    continue;
                state->spokes(x, y) = 0;
                for (int d = 0; d < 8; ++d) {
                    int dx = x + kSpokeDirs[d].dx;
                    int dy = y + kSpokeDirs[d].dy;
                    if (dx < 0 || dx >= w || dy < 0 || dy >= h) continue;
                    set_spoke(state->spokes(dx, dy), inv_dir(d), SPOKE_HIDDEN);
                }
                if (state->numbers(x, y) != 0) {
                    if (x > 0) {
                        set_spoke(state->spokes(x - 1, y), DIR_TOPRIGHT, SPOKE_HIDDEN);
                        set_spoke(state->spokes(x - 1, y), DIR_BOTRIGHT, SPOKE_HIDDEN);
                    }
                    if (x < w - 1) {
                        set_spoke(state->spokes(x + 1, y), DIR_TOPLEFT, SPOKE_HIDDEN);
                        set_spoke(state->spokes(x + 1, y), DIR_BOTLEFT, SPOKE_HIDDEN);
                    }
                    if (y > 0) {
                        set_spoke(state->spokes(x, y - 1), DIR_BOTLEFT, SPOKE_HIDDEN);
                        set_spoke(state->spokes(x, y - 1), DIR_BOTRIGHT, SPOKE_HIDDEN);
                    }
                    if (y < h - 1) {
                        set_spoke(state->spokes(x, y + 1), DIR_TOPLEFT, SPOKE_HIDDEN);
                        set_spoke(state->spokes(x, y + 1), DIR_TOPRIGHT, SPOKE_HIDDEN);
                    }
                    state->numbers(x, y) = 0;
                }
            }
        }
        return state;
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *, const char **) const override {
        const auto &state = static_cast<const State &>(gs);
        State solved = state;
        spokes_solve(solved, nullptr, DIFFCOUNT);

        std::string ret = "S;";
        int wh = state.w * state.h;
        for (int i = 0; i < wh; ++i) {
            for (int d = 0; d < 4; ++d) {
                int sp = get_spoke(solved.spokes[i], d);
                if (sp == SPOKE_LINE || sp == SPOKE_MARKED) {
                    ret += std::to_string(i) + "," + std::to_string(d) + "," + std::to_string(sp) + ";";
                }
            }
        }
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        return format_state_text(static_cast<const State &>(gs));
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
        int tilesize = ds.tilesize;
        int x = ds.from_coord(ox);
        int y = ds.from_coord(oy);
        int w = state.w, h = state.h;
        int from = -1, to = -1, drag = DRAG_NONE;

        if (ox < 0) x = -1;
        if (oy < 0) y = -1;

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            if (x < 0 || x >= w || y < 0 || y >= h)
                return MoveResult::none();
            ui.drag_start = y * w + x;
            ui.drag = (button == LEFT_BUTTON) ? DRAG_LEFT : DRAG_RIGHT;
            ui.cshow = false;
        }
        if (button == LEFT_BUTTON || button == RIGHT_BUTTON ||
            button == LEFT_DRAG || button == RIGHT_DRAG) {
            if (ui.drag_start == -1)
                return MoveResult::none();

            int sx = ui.drag_start % w;
            int sy = ui.drag_start / w;
            int dx = ox - ds.to_coord(sx);
            int dy = oy - ds.to_coord(sy);

            double angle = std::atan2(static_cast<double>(dy), static_cast<double>(dx));
            angle = (angle + (PI / 8.0)) / (PI / 4.0);
            assert(angle > -16.0);
            int dir = static_cast<int>(angle + 16.0) & 7;

            x = sx + kSpokeDirs[dir].dx;
            y = sy + kSpokeDirs[dir].dy;
            if (x < 0 || x >= w || y < 0 || y >= h ||
                (dx * dx + dy * dy) < (tilesize * tilesize) / 22)
                ui.drag_end = -1;
            else
                ui.drag_end = y * w + x;
            return MoveResult::ui_update();
        }
        if (button == LEFT_RELEASE || button == RIGHT_RELEASE) {
            from = ui.drag_start;
            to = ui.drag_end;
            drag = ui.drag;
            ui.drag_start = -1;
            ui.drag_end = -1;
            ui.drag = DRAG_NONE;
        }

        if (ui.cshow && (button == CURSOR_SELECT || button == CURSOR_SELECT2)) {
            int cx = (ui.cx + 1) / 3;
            int cy = (ui.cy + 1) / 3;
            int dx = ((ui.cx + 1) % 3) - 1;
            int dy = ((ui.cy + 1) % 3) - 1;
            from = cy * w + cx;
            to = from + dy * w + dx;
            drag = (button == CURSOR_SELECT) ? DRAG_LEFT : DRAG_RIGHT;
        }

        if (drag != DRAG_NONE) {
            if (from == -1 || to == -1)
                return MoveResult::ui_update();

            int start = std::min(from, to);
            int end = std::max(from, to);
            int sx = start % w;
            int sy = start / w;

            for (int dir = 0; dir < 4; ++dir) {
                if ((sy + kSpokeDirs[dir].dy) * w + sx + kSpokeDirs[dir].dx != end)
                    continue;
                int old_val = get_spoke(state.spokes[start], dir);
                if (old_val == SPOKE_HIDDEN)
                    continue;

                int new_val = (drag == DRAG_LEFT)
                    ? (old_val == SPOKE_EMPTY ? SPOKE_LINE : SPOKE_EMPTY)
                    : (old_val == SPOKE_EMPTY ? SPOKE_MARKED : SPOKE_EMPTY);

                if (new_val == SPOKE_LINE && dir == DIR_BOTLEFT &&
                    get_spoke(state.spokes[start - 1], DIR_BOTRIGHT) == SPOKE_LINE)
                    continue;
                if (new_val == SPOKE_LINE && dir == DIR_BOTRIGHT &&
                    get_spoke(state.spokes[start + 1], DIR_BOTLEFT) == SPOKE_LINE)
                    continue;

                return MoveResult::move(std::to_string(start) + "," +
                                        std::to_string(dir) + "," +
                                        std::to_string(new_val));
            }
            return MoveResult::ui_update();
        }

        if (IS_CURSOR_MOVE(button)) {
            char *res = move_cursor(button, &ui.cx, &ui.cy, w * 3 - 2, h * 3 - 2, false, &ui.cshow);
            if (res == MOVE_UI_UPDATE) return MoveResult::ui_update();
            if (res == MOVE_NO_EFFECT) return MoveResult::no_effect();
            if (res == MOVE_UNUSED) return MoveResult::unused();
            return MoveResult::none();
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &state = static_cast<const State &>(gs);
        std::string mstr(move);
        const char *p = mstr.c_str();
        std::unique_ptr<State> ret;
        bool cheated = false;

        while (*p) {
            int i = 0, d = 0, s = 0;
            if (*p == 'S') {
                if (!ret) ret = std::make_unique<State>(state);
                for (int k = 0; k < ret->w * ret->h; ++k) {
                    if (ret->spokes[k] == 0) continue;
                    for (int j = 0; j < 4; ++j) {
                        if (get_spoke(ret->spokes[k], j) != SPOKE_HIDDEN)
                            spokes_place(*ret, k, j, SPOKE_EMPTY);
                    }
                }
                cheated = true;
            } else if (std::sscanf(p, "%d,%d,%d", &i, &d, &s) == 3) {
                if (d < 0 || d > 7 || s < 0 || s > 3) break;
                if (!ret) ret = std::make_unique<State>(state);
                if (get_spoke(ret->spokes[i], d) != SPOKE_HIDDEN)
                    spokes_place(*ret, i, d, s);
            }
            while (*p && *p++ != ';') {}
        }

        if (ret && spokes_validate(*ret, nullptr) == STATUS_VALID)
            ret->completed = true;
        else
            cheated = false;

        if (cheated)
            ret->cheated = true;

        return ret;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cshow) {
            int cx = (ui.cx + 1) / 3;
            int cy = (ui.cy + 1) / 3;
            *x = cx * ds.tilesize;
            *y = cy * ds.tilesize;
            *w = *h = ds.tilesize;
        }
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &params = static_cast<const Params &>(gp);
        x = params.w * tilesize;
        y = params.h * tilesize;
    }

    void set_size(Drawing dr, GameDrawState &gds, const GameParams &, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        ds.tilesize = tilesize;
        ds.blr = static_cast<int>(tilesize * 0.2);
        ds.bls = ds.blr * 2 + 1;
        assert(!ds.bl);
        ds.dr = dr.raw();
        ds.bl = blitter_new(dr.raw(), ds.bls, ds.bls);
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3] = {};
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_BORDER]     = {0.3f, 0.3f, 0.3f};
        ret[COL_LINE]       = {0.0f, 0.0f, 0.0f};
        ret[COL_HOLDING]    = {0.0f, 1.0f, 0.0f};
        ret[COL_MARK]       = {0.3f, 0.3f, 1.0f};
        ret[COL_DONE]       = {1.0f, 1.0f, 1.0f};
        ret[COL_ERROR]      = {1.0f, 0.0f, 0.0f};
        ret[COL_CURSOR]     = {0.0f, 0.0f, 1.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing dr, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        return std::make_unique<DrawState>(dr.raw(), state.w, state.h);
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = state.w, h = state.h;
        int tilesize = ds.tilesize;
        int cx = (ui.cx + 1) / 3;
        int cy = (ui.cy + 1) / 3;
        int dx = (ui.cx + 1) % 3 - 1;
        int dy = (ui.cy + 1) % 3 - 1;

        if (ds.bl_on) {
            blitter_load(dr.raw(), ds.bl, ds.blx - ds.blr, ds.bly - ds.blr);
            dr.update(ds.blx - ds.blr, ds.bly - ds.blr, ds.bls, ds.bls);
            ds.bl_on = false;
        }

        if (ds.colors[0] == ~0u) {
            dr.rect(0, 0, w * tilesize, h * tilesize, COL_BACKGROUND);
            dr.update(0, 0, w * tilesize, h * tilesize);
        }

        bool flash = (flashtime > 0.0f) && ((static_cast<int>(flashtime / kFlashFrame) & 1) != 0);
        bool cshow = ui.cshow && (flashtime == 0.0f);

        float thick = (tilesize <= 80 ? 2.0f : 4.0f);
        float radius = tilesize / 3.5f;

        spokes_solver_recount(state, ds.scratch, true);
        spokes_find_isolated(state, ds.scratch);

        bool connected = (ds.scratch.dsf.component_size(0) == w * h);

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int i = y * w + x;
                if (state.spokes[i]) {
                    int tx = ds.to_coord(x);
                    int ty = ds.to_coord(y);
                    int lines = ds.scratch.lines[i];

                    int fill = (lines == state.numbers[i]) ? COL_DONE : COL_BACKGROUND;
                    int border = flash ? COL_DONE :
                                 (i == ui.drag_start || i == ui.drag_end) ? COL_HOLDING :
                                 (!connected && !ds.scratch.open[ds.scratch.dsf.canonify(i)]) ? COL_ERROR :
                                 COL_BORDER;
                    int txt = (lines > state.numbers[i] ||
                               ds.scratch.marked[i] > ds.scratch.nodes[i] - state.numbers[i]) ? COL_ERROR :
                              (cshow && cx == x && cy == y) ? COL_CURSOR : COL_LINE;

                    unsigned int color = static_cast<unsigned int>((fill << 10) | (border << 5) | txt);
                    if (ds.spokes[i] == state.spokes[i] && ds.colors[i] == color)
                        continue;

                    auto clip_guard = dr.scoped_clip(x * tilesize, y * tilesize, tilesize, tilesize);
                    dr.rect(x * tilesize + 8, y * tilesize, tilesize - 16, tilesize, COL_BACKGROUND);
                    dr.rect(x * tilesize, y * tilesize + 8, tilesize, tilesize - 16, COL_BACKGROUND);
                    dr.update(x * tilesize, y * tilesize, tilesize, tilesize);

                    for (int d = 0; d < 8; ++d) {
                        if (get_spoke(state.spokes[i], d) != SPOKE_LINE)
                            continue;
                        int tx2 = tx + kSpokeDirs[d].dx * tilesize;
                        int ty2 = ty + kSpokeDirs[d].dy * tilesize;
                        if (d < 4)
                            dr.thick_line(thick, static_cast<float>(tx2), static_cast<float>(ty2),
                                          static_cast<float>(tx), static_cast<float>(ty), COL_LINE);
                        else
                            dr.thick_line(thick, static_cast<float>(tx), static_cast<float>(ty),
                                          static_cast<float>(tx2), static_cast<float>(ty2), COL_LINE);
                    }

                    spokes_draw_hub(dr, tx, ty, radius, thick, state.spokes[i], border, fill, COL_MARK);

                    char buf[2] = { static_cast<char>(state.numbers[i] + '0'), '\0' };
                    dr.text(tx, ty, FONT_FIXED, static_cast<int>(tilesize / 2.5f),
                            ALIGN_VCENTRE | ALIGN_HCENTRE, txt, buf);

                    if (x < w - 1 && y < h - 1 && ds.corners[i] == DIR_BOTRIGHT)
                        ds.corners[i] = -1;
                    if (x > 0 && y < h - 1 && ds.corners[i - 1] == DIR_BOTLEFT)
                        ds.corners[i - 1] = -1;
                    if (x < w - 1 && y > 0 && ds.corners[i - w] == DIR_BOTLEFT)
                        ds.corners[i - w] = -1;
                    if (x > 0 && y > 0 && ds.corners[i - (w + 1)] == DIR_BOTRIGHT)
                        ds.corners[i - (w + 1)] = -1;

                    ds.spokes[i] = state.spokes[i];
                    ds.colors[i] = color;
                } else if (ds.spokes[i]) {
                    auto clip_guard = dr.scoped_clip(x * tilesize, y * tilesize, tilesize, tilesize);
                    dr.rect(x * tilesize, y * tilesize, tilesize, tilesize, COL_BACKGROUND);
                    dr.update(x * tilesize, y * tilesize, tilesize, tilesize);
                    ds.spokes[i] = state.spokes[i];
                    ds.colors[i] = 0;
                }
            }
        }

        if (tilesize >= 24) {
            for (int y = 0; y < h - 1; ++y) {
                for (int x = 0; x < w - 1; ++x) {
                    int i = y * w + x;
                    signed char diag = get_spoke(state.spokes[i], DIR_BOTRIGHT) == SPOKE_LINE ? DIR_BOTRIGHT :
                                       get_spoke(state.spokes[i + 1], DIR_BOTLEFT) == SPOKE_LINE ? DIR_BOTLEFT : 0;
                    if (diag == ds.corners[i])
                        continue;

                    int tx = (x + 1) * tilesize;
                    int ty = (y + 1) * tilesize;
                    auto clip_guard = dr.scoped_clip(tx - 8, ty - 8, 16, 16);
                    dr.rect(tx - 8, ty - 8, 16, 16, COL_BACKGROUND);
                    dr.update(tx - 8, ty - 8, 16, 16);

                    tx = ds.to_coord(x);
                    ty = ds.to_coord(y);
                    if (diag == DIR_BOTRIGHT) {
                        dr.thick_line(thick, static_cast<float>(tx), static_cast<float>(ty),
                                      static_cast<float>(tx + tilesize), static_cast<float>(ty + tilesize), COL_LINE);
                    }
                    if (diag == DIR_BOTLEFT) {
                        dr.thick_line(thick, static_cast<float>(tx), static_cast<float>(ty + tilesize),
                                      static_cast<float>(tx + tilesize), static_cast<float>(ty), COL_LINE);
                    }
                    ds.corners[i] = diag;
                }
            }
        }

        if (cshow) {
            ds.blx = cx * tilesize + tilesize / 2 + static_cast<int>(dx * (tilesize * 0.4) * kSqrtHalf);
            ds.bly = cy * tilesize + tilesize / 2 + static_cast<int>(dy * (tilesize * 0.4) * kSqrtHalf);

            blitter_save(dr.raw(), ds.bl, ds.blx - ds.blr, ds.bly - ds.blr);
            ds.bl_on = true;

            dr.rect_corners(ds.blx, ds.bly, ds.blr - 1, COL_CURSOR);
            dr.update(ds.blx - ds.blr, ds.bly - ds.blr, ds.bls, ds.bls);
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

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *ui,
                    float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 1500, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int ink = print_mono_colour(dr.raw(), 0);
        int paper = print_mono_colour(dr.raw(), 1);
        int w = state.w, h = state.h;
        float thick = 5.0f;
        float radius = tilesize / 3.5f;

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (!state.spokes(x, y)) continue;
                int tx = x * tilesize + tilesize / 2;
                int ty = y * tilesize + tilesize / 2;
                for (int d = 0; d < 4; ++d) {
                    if (get_spoke(state.spokes(x, y), d) == SPOKE_LINE) {
                        dr.thick_line(thick, static_cast<float>(tx), static_cast<float>(ty),
                                      static_cast<float>(tx + kSpokeDirs[d].dx * tilesize),
                                      static_cast<float>(ty + kSpokeDirs[d].dy * tilesize), ink);
                    }
                }
                spokes_draw_hub(dr, tx, ty, radius, thick, state.spokes(x, y), ink, paper, paper);
                char buf[2] = { static_cast<char>(state.numbers(x, y) + '0'), '\0' };
                dr.text(tx, ty, FONT_FIXED, static_cast<int>(tilesize / 2.5f),
                        ALIGN_VCENTRE | ALIGN_HCENTRE, ink, buf);
            }
        }
    }
};

} // namespace puzzles::spokes_game

PUZZLES_REGISTER_GAME(spokes, puzzles::spokes_game::SpokesGame)

#ifdef STANDALONE_SOLVER

const char *quis;

static void usage_exit(const char *msg) {
    if (msg)
        std::fprintf(stderr, "%s: %s\n", quis, msg);
    std::fprintf(stderr,
                 "Usage: %s [-d] [--seed SEED] [--soak AMOUNT] <params> | [game_id [game_id ...]]\n",
                 quis);
    std::exit(1);
}

int main(int argc, char *argv[]) {
    using namespace puzzles::spokes_game;
    SpokesGame game;

    std::time_t seed = std::time(nullptr);
    std::unique_ptr<puzzles::GameParams> params;
    char *id = nullptr, *desc = nullptr;
    int n = 1;

    quis = argv[0];

    while (--argc > 0) {
        char *p = *++argv;
        if (!std::strcmp(p, "--seed")) {
            if (argc == 0) usage_exit("--seed needs an argument");
            seed = static_cast<std::time_t>(std::atoi(*++argv));
            --argc;
        } else if (!std::strcmp(p, "--soak")) {
            if (argc == 0) usage_exit("--soak needs an argument");
            n = std::atoi(*++argv);
            if (n < 1) usage_exit("--soak argument must be at least 1");
            --argc;
        } else if (!std::strcmp(p, "-d")) {
            solver_debug = true;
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
            std::fprintf(stderr, "%s: %s", argv[0], err);
            std::exit(1);
        }
    }

    if (!desc) {
        random_state *rs = random_new(reinterpret_cast<const char *>(&seed), sizeof(std::time_t));
        if (!params)
            params = game.default_params();

        std::string encoded = game.encode_params(*params, true);
        std::printf("Generating %d puzzle%s with parameters %s\n",
                    n, n != 1 ? "s" : "", encoded.c_str());

        std::time_t tt_start = std::time(nullptr);
        for (int i = 0; i < n; ++i) {
            std::fflush(stdout);
            std::optional<std::string> aux;
            std::string desc_gen = game.new_desc(*params, puzzles::Random(rs), aux, false);
            auto st = game.new_game(nullptr, *params, desc_gen);
            std::string fmt = game.text_format(*st);
            std::fputs(fmt.c_str(), stdout);
            std::printf("Game ID: %s\n\n", desc_gen.c_str());
        }
        std::time_t tt_end = std::time(nullptr);
        double total = std::difftime(tt_end, tt_start);
        if (n == 1)
            std::printf("Generated in %.2fs", total);
        else if (n > 0)
            std::printf("Generated in %.2fs, avg %.4fs", total, total / n);

        random_free(rs);
    } else {
        if (const char *err = game.validate_desc(*params, desc)) {
            std::fprintf(stderr, "Description is invalid\n");
            std::fprintf(stderr, "%s", err);
            std::exit(1);
        }

        auto gs = game.new_game(nullptr, *params, desc);
        auto *input = static_cast<State *>(gs.get());
        int valid = spokes_solve(*input, nullptr, DIFFCOUNT);

        std::string fmt = game.text_format(*input);
        std::fputs(fmt.c_str(), stdout);
        if (valid == STATUS_INCOMPLETE)
            std::printf("No solution found.\n");
        else if (valid == STATUS_INVALID)
            std::printf("Puzzle is invalid.\n");
    }

    return 0;
}

#endif
