/*
 * tracks.cpp: Implementation of 'Train Tracks', a puzzle from the Times on Saturday.
 *
 * "Lay tracks to enable the train to travel from village A to village B.
 * The numbers indicate how many sections of rail go in each row and
 * column. There are only straight rails and curved rails. The track
 * cannot cross itself."
 *
 * Puzzles:
 * #9     8x8:d9s5c6zgAa,1,4,1,4,4,3,S3,5,2,2,4,S5,3,3,5,1
 * #112   8x8:w6x5mAa,1,3,1,4,6,4,S4,3,3,4,5,2,4,2,S5,1
 * #113   8x8:gCx5xAf,1,S4,2,5,4,6,2,3,4,2,5,2,S4,4,5,1
 * #114   8x8:p5fAzkAb,1,6,3,3,3,S6,2,3,5,4,S3,3,5,1,5,1
 * #115   8x8:zi9d5tAb,1,3,4,5,3,S4,2,4,2,6,2,3,6,S3,3,1
 * #942   8x8:n5iCfAzAe,2,2,S5,5,3,5,4,5,4,5,2,S5,3,4,5,3
 */

#include "puzzles/dsf.hpp"
#include "puzzles/findloop.hpp"
#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <climits>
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

namespace puzzles::tracks_game {

constexpr int kPreferredTileSize = 33;
constexpr float kFlashTime = 0.5f;

enum Difficulty {
    DIFF_EASY,
    DIFF_TRICKY,
    DIFF_HARD,
    DIFFCOUNT
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {"Easy", "Tricky", "Hard"};
constexpr std::array<char, DIFFCOUNT> kDiffChars = {'e', 't', 'h'};
constexpr const char *kDiffConfig = ":Easy:Tricky:Hard";

enum Colour {
    COL_BACKGROUND,
    COL_TRACK_BACKGROUND,
    COL_GRID,
    COL_CLUE,
    COL_CURSOR,
    COL_TRACK,
    COL_TRACK_CLUE,
    COL_SLEEPER,
    COL_DRAGON,
    COL_DRAGOFF,
    COL_ERROR,
    COL_FLASH,
    COL_ERROR_BACKGROUND,
    NCOLOURS
};

// Direction flags (copied from pearl)
constexpr unsigned R = 1;
constexpr unsigned U = 2;
constexpr unsigned L = 4;
constexpr unsigned D = 8;

constexpr unsigned LR = L | R;
constexpr unsigned RL = R | L;
constexpr unsigned UD = U | D;
constexpr unsigned LU = L | U;
constexpr unsigned UL = U | L;
constexpr unsigned LD = L | D;
constexpr unsigned DL = D | L;
constexpr unsigned RU = R | U;
constexpr unsigned UR = U | R;
constexpr unsigned RD = R | D;
constexpr unsigned DR = D | R;
constexpr unsigned ALLDIR = 15;

constexpr std::array<int, 16> kNBits = {0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4};
constexpr std::array<unsigned, 4> kDirsConst = {U, D, L, R};

constexpr char move_char(unsigned m) noexcept {
    return (m == R) ? 'R' : (m == U) ? 'U' : (m == L) ? 'L' : (m == D) ? 'D' : '?';
}
constexpr int dir_dx(unsigned d) noexcept { return (d == R ? 1 : 0) - (d == L ? 1 : 0); }
constexpr int dir_dy(unsigned d) noexcept { return (d == D ? 1 : 0) - (d == U ? 1 : 0); }
constexpr unsigned dir_flip(unsigned d) noexcept { return ((d << 2) | (d >> 2)) & 0xFu; }

// Square grid flags
constexpr unsigned S_TRACK = 1;
constexpr unsigned S_NOTRACK = 2;
constexpr unsigned S_ERROR = 4;
constexpr unsigned S_CLUE = 8;
constexpr unsigned S_MARK = 16;

constexpr unsigned S_FLASH_SHIFT = 8;
constexpr unsigned S_FLASH_WIDTH = 8;
constexpr unsigned S_FLASH_MASK = (1u << S_FLASH_WIDTH) - 1;
constexpr unsigned S_TRACK_SHIFT = 16;
constexpr unsigned S_NOTRACK_SHIFT = 20;

// Edge grid flags
constexpr unsigned E_TRACK = 1;
constexpr unsigned E_NOTRACK = 2;

// DrawState flags
constexpr unsigned DS_ERROR = 1u << 8;
constexpr unsigned DS_CLUE = 1u << 9;
constexpr unsigned DS_NOTRACK = 1u << 10;
constexpr unsigned DS_FLASH = 1u << 11;
constexpr unsigned DS_CURSOR = 1u << 12;
constexpr unsigned DS_TRACK = 1u << 13;
constexpr unsigned DS_NSHIFT = 16;
constexpr unsigned DS_CSHIFT = 20;

struct Params : Cloneable<Params, GameParams> {
    int w = 8;
    int h = 8;
    int diff = DIFF_TRICKY;
    bool single_ones = true;

    Params() = default;
    Params(int w_, int h_, int diff_, bool single_ones_)
        : w(w_), h(h_), diff(diff_), single_ones(single_ones_) {}
};

struct PresetSpec {
    int w, h, diff;
    bool single_ones;
};

constexpr std::array<PresetSpec, 12> kPresets = {{
    {8, 8, DIFF_EASY, true},
    {8, 8, DIFF_TRICKY, true},
    {10, 8, DIFF_EASY, true},
    {10, 8, DIFF_TRICKY, true},
    {10, 10, DIFF_EASY, true},
    {10, 10, DIFF_TRICKY, true},
    {10, 10, DIFF_HARD, true},
    {15, 10, DIFF_EASY, true},
    {15, 10, DIFF_TRICKY, true},
    {15, 15, DIFF_EASY, true},
    {15, 15, DIFF_TRICKY, true},
    {15, 15, DIFF_HARD, true},
}};

struct Numbers {
    std::vector<int> numbers; // size w+h
    int row_s = -1;
    int col_s = -1;
};

struct UI;
struct SolverScratch;

struct State : Cloneable<State, GameState> {
    Params p;
    Grid2D<unsigned int> sflags;
    std::shared_ptr<Numbers> numbers;
    std::vector<int> num_errors; // size w+h
    bool completed = false;
    bool used_solve = false;
    bool impossible = false;

    bool in_grid(int gx, int gy) const noexcept {
        return gx >= 0 && gx < p.w && gy >= 0 && gy < p.h;
    }

    unsigned edge_dirs(int sx, int sy, unsigned eflag) const noexcept {
        return (sflags(sx, sy) >> (eflag == E_TRACK ? S_TRACK_SHIFT : S_NOTRACK_SHIFT)) & ALLDIR;
    }

    int edge_count(int sx, int sy, unsigned eflag) const noexcept {
        return kNBits[edge_dirs(sx, sy, eflag)];
    }

    unsigned edge_flags(int sx, int sy, unsigned d) const noexcept {
        unsigned f = sflags(sx, sy);
        unsigned t = f & (d << S_TRACK_SHIFT);
        unsigned nt = f & (d << S_NOTRACK_SHIFT);
        return (t ? E_TRACK : 0u) | (nt ? E_NOTRACK : 0u);
    }

    bool edge_adj(int sx, int sy, unsigned d, int &ax, int &ay, unsigned &ad) const noexcept {
        if (d == L && sx > 0)       { ax = sx - 1; ay = sy;     ad = R; return true; }
        if (d == R && sx < p.w - 1) { ax = sx + 1; ay = sy;     ad = L; return true; }
        if (d == U && sy > 0)       { ax = sx;     ay = sy - 1; ad = D; return true; }
        if (d == D && sy < p.h - 1) { ax = sx;     ay = sy + 1; ad = U; return true; }
        return false;
    }

    void set_edge(int sx, int sy, unsigned d, unsigned eflag) noexcept {
        unsigned shift = (eflag == E_TRACK) ? S_TRACK_SHIFT : S_NOTRACK_SHIFT;
        sflags(sx, sy) |= (d << shift);
        int ax = 0, ay = 0;
        unsigned ad = 0;
        if (edge_adj(sx, sy, d, ax, ay, ad))
            sflags(ax, ay) |= (ad << shift);
    }

    void clear_edge(int sx, int sy, unsigned d, unsigned eflag) noexcept {
        unsigned shift = (eflag == E_TRACK) ? S_TRACK_SHIFT : S_NOTRACK_SHIFT;
        sflags(sx, sy) &= ~(d << shift);
        int ax = 0, ay = 0;
        unsigned ad = 0;
        if (edge_adj(sx, sy, d, ax, ay, ad))
            sflags(ax, ay) &= ~(ad << shift);
    }

    void clear_game();
    std::string format_state_text() const;
    void debug_state(const char *what) const;
    int solve_set_sflag(int x, int y, unsigned f, const char *why);
    int solve_set_eflag(int x, int y, unsigned d, unsigned f, const char *why);
    int solve_update_flags();
    int solve_count_col(int col, unsigned f) const noexcept;
    int solve_count_row(int row, unsigned f) const noexcept;
    int solve_count_clues_sub(int si, int id, int n, int target, const char *what);
    int solve_count_clues();
    int solve_check_single_sub(int si, int id, int n, int target, unsigned perpf, const char *what);
    int solve_check_single();
    int solve_check_loose_sub(int si, int id, int n, int target, unsigned perpf, const char *what);
    int solve_check_loose_ends();
    void solve_check_neighbours_count(int start, int step, int n, int clueindex,
                                      bool &onefill, bool &oneempty) const noexcept;
    int solve_check_neighbours_try(int x, int y, int X, int Y,
                                   bool onefill, bool oneempty, unsigned dir, const char *what);
    int solve_check_neighbours(bool both_ways);
    int solve_check_loop_sub(int x, int y, unsigned dir, DisjointSet &dsf, int startc, int endc);
    int solve_check_loop();
    void solve_discount_edge(int x, int y, unsigned d);
    int solve_bridge_sub(int x, int y, unsigned d, SolverScratch &sc);
    int solve_check_bridge_parity(SolverScratch &sc);
    int tracks_solve(int diff, int *max_diff_out);
    void dsf_update_completion(int ax, int ay, unsigned dir, DisjointSet &dsf) const;
    void set_flash_data();
    bool check_completion(bool mark);
    unsigned find_direction(Random rs, int x, int y) const;
    void lay_path(Random rs);
    void copy_and_strip(State &ret, int flipcluei) const;
    int solve_progress() const noexcept;
    bool check_phantom_moves() const noexcept;
    int add_clues(Random rs, int diff);
    std::string move_string_diff(const State &after, bool issolve) const;
    void update_ui_drag(UI &ui, int gx, int gy) const noexcept;
    bool ui_can_flip_edge(int x, int y, unsigned dir, bool notrack) const noexcept;
    bool ui_can_flip_square(int x, int y, bool notrack) const noexcept;
    std::string edge_flip_str(int x, int y, unsigned dir, bool notrack) const;
    std::string square_flip_str(int x, int y, bool notrack) const;
    State copy_and_apply_drag(const UI &ui) const;
    unsigned s2d_flags(int x, int y, const UI &ui) const noexcept;
};

struct UI : GameUI {
    bool dragging = false;
    bool clearing = false;
    bool notrack = false;
    int drag_sx = -1, drag_sy = -1, drag_ex = -1, drag_ey = -1;
    int clickx = 0, clicky = 0;
    int curx = 1, cury = 1;
    bool cursor_active = false;
};

struct DrawState : GameDrawState {
    int sz6 = 0;
    int border = 0;
    int grid_line_all = 0;
    int grid_line_tl = 0;
    int grid_line_br = 0;
    bool started = false;

    int w = 0, h = 0, sz = 0;
    Grid2D<unsigned int> flags;
    Grid2D<unsigned int> flags_drag;
    std::vector<int> num_errors;

    int halfsz() const noexcept { return sz6 * 3; }
    int thirdsz() const noexcept { return sz6 * 2; }
    int tile_size() const noexcept { return sz6 * 6; }
    int line_thick() const noexcept { return tile_size() / 16; }
    int coord(int c) const noexcept { return (c + 1) * tile_size() + border; }
    int centered_coord(int c) const noexcept { return coord(c) + tile_size() / 2; }
    int from_coord(int c) const noexcept {
        return (c < border) ? -1 : ((c - border) / tile_size()) - 1;
    }

    void configure_size(int tilesize) noexcept {
        sz6 = tilesize / 6;
        int max_border = tile_size() / 8;
        border = (max_border <= 5) ? std::min(tilesize % 6, max_border) : max_border;
        grid_line_all = std::max(line_thick(), 1);
        grid_line_br = grid_line_all / 2;
        grid_line_tl = grid_line_all - grid_line_br;
    }
};

#ifdef STANDALONE_SOLVER
static FILE *solver_diagnostics_fp = nullptr;
static void solver_diagnostic(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(solver_diagnostics_fp, fmt, ap);
    va_end(ap);
    std::fputc('\n', solver_diagnostics_fp);
}
#define solverdebug(printf_params) do {         \
        if (solver_diagnostics_fp) {            \
            solver_diagnostic printf_params;    \
        }                                       \
    } while (0)
#else
#define solverdebug(printf_params) ((void)0)
#endif

void State::clear_game() {
    sflags.fill(0);
    std::fill(numbers->numbers.begin(), numbers->numbers.end(), 0);
    numbers->col_s = numbers->row_s = -1;
    std::fill(num_errors.begin(), num_errors.end(), 0);
    completed = used_solve = impossible = false;
}

namespace {

std::unique_ptr<State> blank_game(const Params &params) {
    auto state = std::make_unique<State>();
    state->p = params;
    state->sflags.resize(params.w, params.h, 0);
    state->numbers = std::make_shared<Numbers>();
    state->numbers->numbers.assign(static_cast<std::size_t>(params.w + params.h), 0);
    state->num_errors.assign(static_cast<std::size_t>(params.w + params.h), 0);
    state->clear_game();
    return state;
}

} // namespace

std::string State::format_state_text() const {
    const int w = p.w, h = p.h;
    std::string ret;
    ret.reserve(static_cast<std::size_t>(((w * 2) + 4) * ((h * 2) + 4) + 2));

    // top line: column clues
    ret += "  ";
    for (int x = 0; x < w; ++x) {
        int n = numbers->numbers[x];
        ret.push_back(static_cast<char>(n < 10 ? '0' + n : 'A' + n - 10));
        ret.push_back(' ');
    }
    ret.push_back('\n');

    // second line: top edge
    ret += " +";
    ret.append(static_cast<std::size_t>(w * 2 - 1), '-');
    ret += "+\n";

    // grid rows: one line of squares, one line of edges
    for (int y = 0; y < h; ++y) {
        ret.push_back(y == numbers->row_s ? 'A' : ' ');
        ret.push_back(y == numbers->row_s ? '-' : '|');

        for (int x = 0; x < w; ++x) {
            unsigned f = edge_dirs(x, y, E_TRACK);
            if (sflags(x, y) & S_CLUE) ret.push_back('C');
            else if (f == LU || f == RD) ret.push_back('/');
            else if (f == LD || f == RU) ret.push_back('\\');
            else if (f == UD) ret.push_back('|');
            else if (f == RL) ret.push_back('-');
            else if (sflags(x, y) & S_NOTRACK) ret.push_back('x');
            else ret.push_back(' ');

            if (x < w - 1)
                ret.push_back((f & R) ? '-' : ' ');
            else
                ret.push_back('|');
        }
        int rn = numbers->numbers[w + y];
        ret.push_back(static_cast<char>(rn < 10 ? '0' + rn : 'A' + rn - 10));
        ret.push_back('\n');

        if (y == h - 1) continue;

        ret += " |";
        for (int x = 0; x < w; ++x) {
            unsigned f = edge_dirs(x, y, E_TRACK);
            ret.push_back((f & D) ? '|' : ' ');
            ret.push_back(x < w - 1 ? ' ' : '|');
        }
        ret.push_back('\n');
    }

    // bottom edge
    ret += " +";
    for (int x = 0; x < w * 2 - 1; ++x)
        ret.push_back(x == numbers->col_s * 2 ? '|' : '-');
    ret += "+\n";

    // bottom clue
    ret += "  ";
    for (int x = 0; x < w * 2 - 1; ++x)
        ret.push_back(x == numbers->col_s * 2 ? 'B' : ' ');
    ret.push_back('\n');
    return ret;
}

void State::debug_state(const char *what) const {
#ifdef DEBUGGING
    std::string sstring = format_state_text();
    debug(("%s: %s", what, sstring.c_str()));
#else
    (void)what;
#endif
}

struct SolverScratch {
    std::unique_ptr<DisjointSet> dsf;
};

int State::solve_set_sflag(int x, int y, unsigned f, const char *why) {
    if (sflags(x, y) & f) return 0;
    solverdebug(("square (%d,%d) -> %s: %s",
                 x, y, (f == S_TRACK ? "TRACK" : "NOTRACK"), why));
    if (sflags(x, y) & (f == S_TRACK ? S_NOTRACK : S_TRACK)) {
        solverdebug(("opposite flag already set there, marking IMPOSSIBLE"));
        impossible = true;
    } else {
        sflags(x, y) |= f;
    }
    return 1;
}

int State::solve_set_eflag(int x, int y, unsigned d, unsigned f, const char *why) {
    unsigned sf = edge_flags(x, y, d);
    if (sf & f) return 0;
    solverdebug(("edge (%d,%d)/%c -> %s: %s", x, y,
                 (d == U) ? 'U' : (d == D) ? 'D' : (d == L) ? 'L' : 'R',
                 (f == E_TRACK ? "TRACK" : "NOTRACK"), why));
    if (sf & (f == E_TRACK ? E_NOTRACK : E_TRACK)) {
        solverdebug(("opposite flag already set there, marking IMPOSSIBLE"));
        impossible = true;
    } else {
        set_edge(x, y, d, f);
    }
    return 1;
}

int State::solve_update_flags() {
    const int w = p.w, h = p.h;
    int did = 0;

    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            if (sflags(x, y) & S_NOTRACK) {
                for (int i = 0; i < 4; ++i)
                    did += solve_set_eflag(x, y, 1u << i, E_NOTRACK, "edges around NOTRACK");
            }
            if (edge_count(x, y, E_NOTRACK) >= 3)
                did += solve_set_sflag(x, y, S_NOTRACK, "square has >2 NOTRACK edges");
            if (edge_count(x, y, E_TRACK) > 0)
                did += solve_set_sflag(x, y, S_TRACK, "square has TRACK edge");

            if ((sflags(x, y) & S_TRACK) &&
                edge_count(x, y, E_NOTRACK) == 2 &&
                edge_count(x, y, E_TRACK) < 2) {
                for (int i = 0; i < 4; ++i) {
                    unsigned d = 1u << i;
                    if (!(edge_flags(x, y, d) & (E_TRACK | E_NOTRACK)))
                        did += solve_set_eflag(x, y, d, E_TRACK, "TRACK square/2 NOTRACK edges");
                }
            }
            if ((sflags(x, y) & S_TRACK) &&
                edge_count(x, y, E_TRACK) == 2 &&
                edge_count(x, y, E_NOTRACK) < 2) {
                for (int i = 0; i < 4; ++i) {
                    unsigned d = 1u << i;
                    if (!(edge_flags(x, y, d) & (E_TRACK | E_NOTRACK)))
                        did += solve_set_eflag(x, y, d, E_NOTRACK, "TRACK square/2 TRACK edges");
                }
            }
        }
    }
    return did;
}

int State::solve_count_col(int col, unsigned f) const noexcept {
    int c = 0;
    for (int y = 0; y < p.h; ++y)
        if (sflags(col, y) & f) ++c;
    return c;
}

int State::solve_count_row(int row, unsigned f) const noexcept {
    int c = 0;
    for (int x = 0; x < p.w; ++x)
        if (sflags(x, row) & f) ++c;
    return c;
}

int State::solve_count_clues_sub(int si, int id, int n, int target, const char *what) {
    int ctrack = 0, cnotrack = 0, did = 0;
    const int w = p.w;

    for (int j = 0, i = si; j < n; ++j, i += id) {
        if (sflags[i] & S_TRACK) ++ctrack;
        if (sflags[i] & S_NOTRACK) ++cnotrack;
    }
    if (ctrack == target) {
        for (int j = 0, i = si; j < n; ++j, i += id)
            if (!(sflags[i] & S_TRACK))
                did += solve_set_sflag(i % w, i / w, S_NOTRACK, what);
    }
    if (cnotrack == n - target) {
        for (int j = 0, i = si; j < n; ++j, i += id)
            if (!(sflags[i] & S_NOTRACK))
                did += solve_set_sflag(i % w, i / w, S_TRACK, what);
    }
    return did;
}

int State::solve_count_clues() {
    const int w = p.w, h = p.h;
    int did = 0;
    for (int x = 0; x < w; ++x)
        did += solve_count_clues_sub(x, w, h, numbers->numbers[x], "col count");
    for (int y = 0; y < h; ++y)
        did += solve_count_clues_sub(y * w, 1, w, numbers->numbers[w + y], "row count");
    return did;
}

int State::solve_check_single_sub(int si, int id, int n, int target,
                                  unsigned perpf, const char *what) {
    int ctrack = 0, nperp = 0, did = 0, n1edge = 0, i1edge = 0;
    const int w = p.w;

    for (int j = 0, i = si; j < n; ++j, i += id) {
        if (sflags[i] & S_TRACK) ++ctrack;
        unsigned imp = edge_dirs(i % w, i / w, E_NOTRACK);
        if ((perpf & imp) == 0) ++nperp;
        if (edge_count(i % w, i / w, E_TRACK) <= 1) {
            ++n1edge;
            i1edge = i;
        }
    }
    if (ctrack != target - 1) return 0;
    if (nperp > 0 || n1edge != 1) return 0;

    solverdebug(("check_single from (%d,%d): 1 match from (%d,%d)",
                 si % w, si / w, i1edge % w, i1edge / w));

    int ox = i1edge % w, oy = i1edge / w;
    for (int j = 0, i = si; j < n; ++j, i += id) {
        int x = i % w, y = i / w;
        if (std::abs(ox - x) > 1 || std::abs(oy - y) > 1) {
            if (!(sflags[i] & S_TRACK))
                did += solve_set_sflag(x, y, S_NOTRACK, what);
        }
    }
    return did;
}

int State::solve_check_single() {
    const int w = p.w, h = p.h;
    int did = 0;
    for (int x = 0; x < w; ++x)
        did += solve_check_single_sub(x, w, h, numbers->numbers[x], R | L, "single on col");
    for (int y = 0; y < h; ++y)
        did += solve_check_single_sub(y * w, 1, w, numbers->numbers[w + y], U | D, "single on row");
    return did;
}

int State::solve_check_loose_sub(int si, int id, int n, int target,
                                 unsigned perpf, const char *what) {
    int nperp = 0, nloose = 0, e2count = 0, did = 0;
    const int w = p.w;
    const unsigned parf = ALLDIR & (~perpf);

    for (int j = 0, i = si; j < n; ++j, i += id) {
        int fcount = edge_count(i % w, i / w, E_TRACK);
        if (fcount == 2) ++e2count;
        sflags[i] &= ~S_MARK;
        if (fcount == 1 && (parf & edge_dirs(i % w, i / w, E_TRACK))) {
            ++nloose;
            sflags[i] |= S_MARK;
        }
        if (fcount != 2 && !(perpf & edge_dirs(i % w, i / w, E_NOTRACK)))
            ++nperp;
    }

    if (nloose > target - e2count) {
        solverdebug(("check %s from (%d,%d): more loose (%d) than empty (%d), IMPOSSIBLE",
                     what, si % w, si / w, nloose, target - e2count));
        impossible = true;
    }
    if (nloose > 0 && nloose == target - e2count) {
        solverdebug(("check %s from (%d,%d): nloose = empty (%d), forcing loners out.",
                     what, si % w, si / w, nloose));
        for (int j = 0, i = si; j < n; ++j, i += id) {
            if (!(sflags[i] & S_MARK)) continue;
            if (j > 0 && (sflags[i - id] & S_MARK)) continue;
            if (j < n - 1 && (sflags[i + id] & S_MARK)) continue;

            for (int k = 0; k < 4; ++k) {
                unsigned d = 1u << k;
                if ((parf & d) && !(edge_dirs(i % w, i / w, E_TRACK) & d))
                    did += solve_set_eflag(i % w, i / w, d, E_NOTRACK, what);
            }
        }
    }
    if (nloose == 1 && (target - e2count) == 2 && nperp == 0) {
        solverdebug(("check %s from (%d,%d): 1 loose end, 2 empty squares, forcing parallel",
                     what, si % w, si / w));
        for (int j = 0, i = si; j < n; ++j, i += id) {
            if (!(sflags[i] & S_MARK)) continue;
            for (int k = 0; k < 4; ++k) {
                unsigned d = 1u << k;
                if (parf & d)
                    did += solve_set_eflag(i % w, i / w, d, E_TRACK, what);
            }
        }
    }
    return did;
}

int State::solve_check_loose_ends() {
    const int w = p.w, h = p.h;
    int did = 0;
    for (int x = 0; x < w; ++x)
        did += solve_check_loose_sub(x, w, h, numbers->numbers[x], R | L, "loose on col");
    for (int y = 0; y < h; ++y)
        did += solve_check_loose_sub(y * w, 1, w, numbers->numbers[w + y], U | D, "loose on row");
    return did;
}

void State::solve_check_neighbours_count(int start, int step, int n,
                                         int clueindex, bool &onefill, bool &oneempty) const noexcept {
    int to_fill = numbers->numbers[clueindex];
    int to_empty = n - to_fill;
    for (int i = 0; i < n; ++i) {
        int idx = start + i * step;
        if (sflags[idx] & S_TRACK) --to_fill;
        if (sflags[idx] & S_NOTRACK) --to_empty;
    }
    onefill = (to_fill == 1);
    oneempty = (to_empty == 1);
}

int State::solve_check_neighbours_try(int x, int y, int X, int Y,
                                      bool onefill, bool oneempty, unsigned dir, const char *what) {
    if ((sflags(x, y) | sflags(X, Y)) & (S_TRACK | S_NOTRACK))
        return 0;

    int possible_exits_except_dir = kNBits[ALLDIR & ~dir & ~edge_dirs(x, y, E_NOTRACK)];
    if (possible_exits_except_dir >= 2) return 0;

    int did = 0;
    if (onefill) {
        sflags(x, y) |= S_NOTRACK;
        solverdebug(("square (%d,%d) -> NOTRACK: otherwise, that and (%d,%d) "
                     "would make too many TRACK in %s", x, y, X, Y, what));
        ++did;
    }
    if (oneempty) {
        sflags(X, Y) |= S_TRACK;
        solverdebug(("square (%d,%d) -> TRACK: otherwise, that and (%d,%d) "
                     "would make too many NOTRACK in %s", X, Y, x, y, what));
        ++did;
    }
    return did;
}

int State::solve_check_neighbours(bool both_ways) {
    const int w = p.w, h = p.h;
    int did = 0;

    for (int x = 0; x < w; ++x) {
        bool onefill = false, oneempty = false;
        solve_check_neighbours_count(x, w, h, x, onefill, oneempty);
        if (!both_ways) oneempty = false;
        if (!onefill && !oneempty) continue;
        for (int y = 0; y + 1 < h; ++y) {
            did += solve_check_neighbours_try(x, y, x, y + 1, onefill, oneempty, D, "column");
            did += solve_check_neighbours_try(x, y + 1, x, y, onefill, oneempty, U, "column");
        }
    }
    for (int y = 0; y < h; ++y) {
        bool onefill = false, oneempty = false;
        solve_check_neighbours_count(y * w, 1, w, w + y, onefill, oneempty);
        if (!both_ways) oneempty = false;
        if (!onefill && !oneempty) continue;
        for (int x = 0; x + 1 < w; ++x) {
            did += solve_check_neighbours_try(x, y, x + 1, y, onefill, oneempty, R, "row");
            did += solve_check_neighbours_try(x + 1, y, x, y, onefill, oneempty, L, "row");
        }
    }
    return did;
}

int State::solve_check_loop_sub(int x, int y, unsigned dir,
                                DisjointSet &dsf, int startc, int endc) {
    const int w = p.w, h = p.h;
    int i = y * w + x;
    int j = (y + dir_dy(dir)) * w + (x + dir_dx(dir));

    assert(i < w * h && j < w * h);

    if ((sflags[i] & S_TRACK) &&
        (sflags[j] & S_TRACK) &&
        !(edge_dirs(x, y, E_TRACK) & dir) &&
        !(edge_dirs(x, y, E_NOTRACK) & dir)) {
        int ic = dsf.canonify(i), jc = dsf.canonify(j);
        if (ic == jc)
            return solve_set_eflag(x, y, dir, E_NOTRACK, "would close loop");

        if ((ic == startc && jc == endc) || (ic == endc && jc == startc)) {
            solverdebug(("Adding link at (%d,%d) would join start to end", x, y));
            for (int k = 0; k < w * h; ++k) {
                if ((sflags[k] & S_TRACK) &&
                    dsf.canonify(k) != startc && dsf.canonify(k) != endc)
                    return solve_set_eflag(x, y, dir, E_NOTRACK,
                                           "joins start to end but misses tracks");
            }
            bool satisfied = true;
            for (int k = 0; k < w; ++k)
                if (solve_count_col(k, S_TRACK) < numbers->numbers[k])
                    satisfied = false;
            for (int k = 0; k < h; ++k)
                if (solve_count_row(k, S_TRACK) < numbers->numbers[w + k])
                    satisfied = false;
            if (!satisfied)
                return solve_set_eflag(x, y, dir, E_NOTRACK,
                                       "joins start to end with incomplete clues");
        }
    }
    return 0;
}

int State::solve_check_loop() {
    const int w = p.w, h = p.h;
    DisjointSet dsf(w * h);

    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            int i = y * w + x;
            if (x < w - 1 && (edge_dirs(x, y, E_TRACK) & R))
                dsf.merge(i, y * w + (x + 1));
            if (y < h - 1 && (edge_dirs(x, y, E_TRACK) & D))
                dsf.merge(i, (y + 1) * w + x);
        }
    }

    int startc = dsf.canonify(numbers->row_s * w);
    int endc = dsf.canonify((h - 1) * w + numbers->col_s);

    int did = 0;
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            if (x < w - 1)
                did += solve_check_loop_sub(x, y, R, dsf, startc, endc);
            if (y < h - 1)
                did += solve_check_loop_sub(x, y, D, dsf, startc, endc);
        }
    }
    return did;
}

void State::solve_discount_edge(int x, int y, unsigned d) {
    if (edge_dirs(x, y, E_TRACK) & d) {
        assert(sflags(x, y) & S_CLUE);
        return;
    }
    solve_set_eflag(x, y, d, E_NOTRACK, "outer edge");
}

int State::solve_bridge_sub(int x, int y, unsigned d, SolverScratch &sc) {
    const int w = p.w, h = p.h, wh = w * h;
    const int X = x + dir_dx(d), Y = y + dir_dy(d);

    assert(d == D || d == R);

    if (!sc.dsf)
        sc.dsf = std::make_unique<DisjointSet>(wh);
    sc.dsf->reinit();

    for (int xi = 0; xi < w; ++xi) {
        for (int yi = 0; yi < h; ++yi) {
            if (yi + 1 < h && !edge_flags(xi, yi, D) &&
                !(xi == x && yi == y && xi == X && yi + 1 == Y))
                sc.dsf->merge(yi * w + xi, (yi + 1) * w + xi);

            if (xi + 1 < w && !edge_flags(xi, yi, R) &&
                !(xi == x && yi == y && xi + 1 == X && yi == Y))
                sc.dsf->merge(yi * w + xi, yi * w + (xi + 1));
        }
    }

    int component = sc.dsf->canonify(y * w + x);
    int parity = 0;
    for (int xi = 0; xi < w; ++xi) {
        for (int yi = 0; yi < h; ++yi) {
            if (sc.dsf->canonify(yi * w + xi) != component) continue;
            for (unsigned di = 1; di < 16; di *= 2) {
                int Xi = xi + dir_dx(di), Yi = yi + dir_dy(di);
                if ((Xi < 0 || Xi >= w || Yi < 0 || Yi >= h ||
                     sc.dsf->canonify(Yi * w + Xi) != component) &&
                    (edge_dirs(xi, yi, E_TRACK) & di))
                    parity ^= 1;
            }
        }
    }

    solve_set_eflag(x, y, d, parity ? E_TRACK : E_NOTRACK, "parity");
    return 1;
}

namespace {

struct BridgeNeighbourCtx {
    const State *state = nullptr;
    int x = 0, y = 0;
    unsigned dirs = 0;
};

int solve_bridge_neighbour(int vertex, void *vctx) {
    auto *ctx = static_cast<BridgeNeighbourCtx *>(vctx);
    const int w = ctx->state->p.w;

    if (vertex >= 0) {
        ctx->x = vertex % w;
        ctx->y = vertex / w;
        ctx->dirs = ALLDIR
            & ~ctx->state->edge_dirs(ctx->x, ctx->y, E_TRACK)
            & ~ctx->state->edge_dirs(ctx->x, ctx->y, E_NOTRACK);
    }
    unsigned dir = ctx->dirs & (~ctx->dirs + 1u); // isolate lowest set bit
    if (!dir) return -1;
    ctx->dirs &= ~dir;
    int xr = ctx->x + dir_dx(dir), yr = ctx->y + dir_dy(dir);
    assert(0 <= xr && xr < w);
    assert(0 <= yr && yr < ctx->state->p.h);
    return yr * w + xr;
}

} // namespace

int State::solve_check_bridge_parity(SolverScratch &sc) {
    const int w = p.w, h = p.h, wh = w * h;
    BridgeNeighbourCtx ctx;
    ctx.state = this;

    LoopFinder fls(wh);
    fls.run(wh, [&](int v) { return solve_bridge_neighbour(v, &ctx); });

    int did = 0;
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            if (y + 1 < h && !fls.is_loop_edge(y * w + x, (y + 1) * w + x))
                did += solve_bridge_sub(x, y, D, sc);
            if (x + 1 < w && !fls.is_loop_edge(y * w + x, y * w + (x + 1)))
                did += solve_bridge_sub(x, y, R, sc);
        }
    }
    return did;
}

int State::tracks_solve(int diff, int *max_diff_out) {
    const int w = p.w, h = p.h;
    SolverScratch sc;
    int max_diff = DIFF_EASY;

    debug(("solve..."));
    impossible = false;

    for (int x = 0; x < w; ++x) {
        solve_discount_edge(x, 0, U);
        solve_discount_edge(x, h - 1, D);
    }
    for (int y = 0; y < h; ++y) {
        solve_discount_edge(0, y, L);
        solve_discount_edge(w - 1, y, R);
    }

    while (!impossible) {
        auto try_step = [&](int curr_diff, auto &&fn) -> bool {
            if (diff >= curr_diff && fn()) {
                if (max_diff < curr_diff) max_diff = curr_diff;
                return true;
            }
            return false;
        };

        if (try_step(DIFF_EASY,   [&] { return solve_update_flags(); })) continue;
        if (try_step(DIFF_EASY,   [&] { return solve_count_clues(); })) continue;
        if (try_step(DIFF_EASY,   [&] { return solve_check_loop(); })) continue;

        if (try_step(DIFF_TRICKY, [&] { return solve_check_single(); })) continue;
        if (try_step(DIFF_TRICKY, [&] { return solve_check_loose_ends(); })) continue;
        if (try_step(DIFF_TRICKY, [&] { return solve_check_neighbours(false); })) continue;

        if (try_step(DIFF_HARD,   [&] { return solve_check_neighbours(true); })) continue;
        if (try_step(DIFF_HARD,   [&] { return solve_check_bridge_parity(sc); })) continue;

        break;
    }

    if (max_diff_out) *max_diff_out = max_diff;
    return impossible ? -1 : check_completion(false) ? 1 : 0;
}

void State::dsf_update_completion(int ax, int ay, unsigned dir, DisjointSet &dsf) const {
    const int w = p.w;
    if (!(edge_dirs(ax, ay, E_TRACK) & dir)) return;
    int bx = ax + dir_dx(dir), by = ay + dir_dy(dir);
    if (!in_grid(bx, by)) return;
    dsf.merge(ay * w + ax, by * w + bx);
}

namespace {

struct TracksNeighbourCtx {
    const State *state = nullptr;
    int i = 0, n = 0;
    std::array<int, 4> neighbours = {0, 0, 0, 0};
};

int tracks_neighbour(int vertex, void *vctx) {
    auto *ctx = static_cast<TracksNeighbourCtx *>(vctx);
    if (vertex >= 0) {
        const State &state = *ctx->state;
        const int w = state.p.w, x = vertex % w, y = vertex / w;
        unsigned dirs = state.edge_dirs(x, y, E_TRACK);
        ctx->i = ctx->n = 0;
        for (int j = 0; j < 4; ++j) {
            unsigned dir = 1u << j;
            if (dirs & dir) {
                int nx = x + dir_dx(dir), ny = y + dir_dy(dir);
                if (state.in_grid(nx, ny))
                    ctx->neighbours[ctx->n++] = ny * w + nx;
            }
        }
    }
    return (ctx->i < ctx->n) ? ctx->neighbours[ctx->i++] : -1;
}

} // namespace

void State::set_flash_data() {
    const int w = p.w;
    int ntrack = 0;
    for (int x = 0; x < w; ++x)
        ntrack += numbers->numbers[x];

    int n = 0, x = 0, y = numbers->row_s;
    unsigned d = R;
    do {
        sflags(x, y) &= ~(S_FLASH_MASK << S_FLASH_SHIFT);
        sflags(x, y) |= static_cast<unsigned>(n++ * (static_cast<int>(S_FLASH_MASK) / (ntrack - 1)))
                        << S_FLASH_SHIFT;
        d = dir_flip(d);
        d = edge_dirs(x, y, E_TRACK) & ~d;
        x += dir_dx(d);
        y += dir_dy(d);
    } while (in_grid(x, y));
}

bool State::check_completion(bool mark) {
    const int w = p.w, h = p.h;
    bool ret = true;

    if (mark) {
        std::fill(num_errors.begin(), num_errors.end(), 0);
        for (int i = 0; i < w * h; ++i) {
            sflags[i] &= ~S_ERROR;
            if (edge_count(i % w, i / w, E_TRACK) > 2) {
                ret = false;
                sflags[i] |= S_ERROR;
            }
        }
    }

    DisjointSet dsf(w * h);
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            dsf_update_completion(x, y, R, dsf);
            dsf_update_completion(x, y, D, dsf);
        }
    }

    {
        LoopFinder fls(w * h);
        TracksNeighbourCtx ctx;
        ctx.state = this;
        if (fls.run(w * h, [&](int v) { return tracks_neighbour(v, &ctx); })) {
            debug(("loop detected, not complete"));
            ret = false;
            if (mark) {
                for (int x = 0; x < w; ++x) {
                    for (int y = 0; y < h; ++y) {
                        int u = y * w + x;
                        for (int v = tracks_neighbour(u, &ctx); v >= 0;
                             v = tracks_neighbour(-1, &ctx)) {
                            if (fls.is_loop_edge(u, v))
                                sflags(x, y) |= S_ERROR;
                        }
                    }
                }
            }
        }
    }

    if (mark) {
        int pathclass = dsf.canonify(numbers->row_s * w);
        if (pathclass == dsf.canonify((h - 1) * w + numbers->col_s)) {
            for (int i = 0; i < w * h; ++i) {
                if (dsf.canonify(i) != pathclass &&
                    ((sflags[i] & S_TRACK) || edge_count(i % w, i / w, E_TRACK) > 0)) {
                    ret = false;
                    sflags[i] |= S_ERROR;
                }
            }
        } else {
            ret = false;
        }
    }

    bool pathret = ret;
    for (int x = 0; x < w; ++x) {
        int target = numbers->numbers[x];
        int ntrack = 0, nnotrack = 0, ntrackcomplete = 0;
        for (int y = 0; y < h; ++y) {
            if (edge_count(x, y, E_TRACK) > 0 || (sflags(x, y) & S_TRACK))
                ++ntrack;
            if (edge_count(x, y, E_TRACK) == 2)
                ++ntrackcomplete;
            if (sflags(x, y) & S_NOTRACK)
                ++nnotrack;
        }
        if (mark && (ntrack > target || nnotrack > h - target ||
                     (pathret && ntrackcomplete != target))) {
            num_errors[x] = 1;
            ret = false;
        }
        if (ntrackcomplete != target) ret = false;
    }

    for (int y = 0; y < h; ++y) {
        int target = numbers->numbers[w + y];
        int ntrack = 0, nnotrack = 0, ntrackcomplete = 0;
        for (int x = 0; x < w; ++x) {
            if (edge_count(x, y, E_TRACK) > 0 || (sflags(x, y) & S_TRACK))
                ++ntrack;
            if (edge_count(x, y, E_TRACK) == 2)
                ++ntrackcomplete;
            if (sflags(x, y) & S_NOTRACK)
                ++nnotrack;
        }
        if (mark && (ntrack > target || nnotrack > w - target ||
                     (pathret && ntrackcomplete != target))) {
            num_errors[w + y] = 1;
            ret = false;
        }
        if (ntrackcomplete != target) ret = false;
    }

    if (mark) {
        completed = ret;
        if (ret) set_flash_data();
    }
    return ret;
}

unsigned State::find_direction(Random rs, int x, int y) const {
    const int w = p.w, h = p.h;
    auto dirs = kDirsConst;
    rs.shuffle(std::span<unsigned>(dirs));
    for (unsigned d : dirs) {
        int nx = x + dir_dx(d);
        int ny = y + dir_dy(d);
        if (nx >= 0 && nx < w && ny == h)
            return d;
        if (!in_grid(nx, ny))
            continue;
        if (edge_count(nx, ny, E_TRACK) > 0)
            continue;
        return d;
    }
    return 0;
}

void State::lay_path(Random rs) {
    const int w = p.w, h = p.h;
    while (true) {
        clear_game();
        int py = static_cast<int>(rs.upto(static_cast<unsigned long>(h)));
        numbers->row_s = py;
        int px = 0;
        set_edge(px, py, L, E_TRACK);

        bool stuck = false;
        while (in_grid(px, py)) {
            unsigned d = find_direction(rs, px, py);
            if (d == 0) {
                stuck = true;
                break;
            }
            set_edge(px, py, d, E_TRACK);
            px += dir_dx(d);
            py += dir_dy(d);
        }
        if (!stuck) {
            assert(px >= 0 && px < w && py == h);
            numbers->col_s = px;
            return;
        }
    }
}

void State::copy_and_strip(State &ret, int flipcluei) const {
    const int w = p.w, h = p.h;
    ret.sflags = sflags;

    if (flipcluei != -1)
        ret.sflags[flipcluei] ^= S_CLUE;

    for (int i = 0; i < w * h; ++i) {
        if (!(ret.sflags[i] & S_CLUE)) {
            ret.sflags[i] &= ~(S_TRACK | S_NOTRACK | S_ERROR | S_MARK);
            for (int j = 0; j < 4; ++j) {
                unsigned f = 1u << j;
                int xx = i % w + dir_dx(f), yy = i / w + dir_dy(f);
                if (!in_grid(xx, yy) || !(ret.sflags(xx, yy) & S_CLUE)) {
                    ret.clear_edge(i % w, i / w, f, E_TRACK);
                    ret.clear_edge(i % w, i / w, f, E_NOTRACK);
                }
            }
        }
    }
}

int State::solve_progress() const noexcept {
    const int w = p.w, h = p.h;
    int progress = 0;
    for (int i = 0; i < w * h; ++i) {
        if (sflags[i] & S_TRACK) ++progress;
        if (sflags[i] & S_NOTRACK) ++progress;
        progress += edge_count(i % w, i / w, E_TRACK);
        progress += edge_count(i % w, i / w, E_NOTRACK);
    }
    return progress;
}

bool State::check_phantom_moves() const noexcept {
    for (int x = 0; x < p.w; ++x) {
        for (int y = 0; y < p.h; ++y) {
            if (sflags(x, y) & S_CLUE) continue;
            if (edge_count(x, y, E_TRACK) > 1) return true;
        }
    }
    return false;
}

int State::add_clues(Random rs, int diff) {
    const int w = p.w, h = p.h;
    std::vector<int> positions;
    positions.reserve(static_cast<std::size_t>(w * h));
    std::vector<int> nedges_previous_solve(static_cast<std::size_t>(w * h), 0);
    State scratch = *this;

    debug_state("gen: Initial board");
    debug(("gen: Adding clues..."));

    for (int i = 0; i < w * h; ++i) {
        if (edge_dirs(i % w, i / w, E_TRACK) != 0)
            positions.push_back(i);
    }

    copy_and_strip(scratch, -1);
    int diff_used = 0;
    int sr = scratch.tracks_solve(diff, &diff_used);
    if (diff_used < diff) {
        debug(("gen:  ...already too easy, need new board."));
        return -1;
    }
    if (sr < 0) assert(!"Generator should not have created impossible puzzle");
    if (sr > 0) {
        debug(("gen:  ...soluble without clues, nothing to do."));
        return 1;
    }

    scratch.debug_state("gen: Initial part-solved state: ");
    int progress = scratch.solve_progress();
    debug(("gen: Initial solve progress is %d", progress));

    // Lay clues until soluble
    bool became_soluble = false;
    rs.shuffle(std::span<int>(positions));
    for (int i : positions) {
        if (sflags[i] & S_CLUE) continue;
        if (nedges_previous_solve[i] == 2) continue;

        copy_and_strip(scratch, i);
        if (scratch.check_phantom_moves()) continue;

        if (scratch.tracks_solve(diff, &diff_used) > 0) {
            if (diff_used < diff) continue;
            debug(("gen:  ...adding clue at (%d,%d), now soluble", i % w, i / w));
            sflags[i] |= S_CLUE;
            became_soluble = true;
            break;
        }
        if (scratch.solve_progress() > progress) {
            progress = scratch.solve_progress();
            debug(("gen:  ... adding clue at (%d,%d), new progress %d", i % w, i / w, progress));
            sflags[i] |= S_CLUE;
            for (int j = 0; j < w * h; ++j)
                nedges_previous_solve[j] = scratch.edge_count(j % w, j / w, E_TRACK);
        }
    }

    if (!became_soluble) {
        debug(("gen: Unable to make soluble with clues, need new board."));
        return -1;
    }

    // Strip redundant clues
    debug(("gen: Stripping clues."));
    rs.shuffle(std::span<int>(positions));
    for (int i : positions) {
        if (!(sflags[i] & S_CLUE)) continue;
        if ((i % w == 0 && i / w == numbers->row_s) ||
            (i / w == h - 1 && i % w == numbers->col_s))
            continue;

        copy_and_strip(scratch, i);
        if (scratch.check_phantom_moves()) continue;

        if (scratch.tracks_solve(diff, nullptr) > 0) {
            debug(("gen:  ... removing clue at (%d,%d), still soluble without it", i % w, i / w));
            sflags[i] &= ~S_CLUE;
        }
    }
    debug(("gen: Finished stripping clues."));
    return 1;
}

std::string State::move_string_diff(const State &after, bool issolve) const {
    const int w = after.p.w, h = after.p.h;
    std::string move;
    const char *sep = "";

    if (issolve) {
        move.push_back('S');
        sep = ";";
    }
    for (int i = 0; i < w * h; ++i) {
        int x = i % w, y = i / w;
        unsigned otf = edge_dirs(x, y, E_TRACK);
        unsigned ntf = after.edge_dirs(x, y, E_TRACK);
        unsigned onf = edge_dirs(x, y, E_NOTRACK);
        unsigned nnf = after.edge_dirs(x, y, E_NOTRACK);

        for (int j = 0; j < 4; ++j) {
            unsigned df = 1u << j;
            if ((otf & df) != (ntf & df)) {
                move += sep;
                move.push_back((ntf & df) ? 'T' : 't');
                move.push_back(move_char(df));
                move += std::to_string(x) + "," + std::to_string(y);
                sep = ";";
            }
            if ((onf & df) != (nnf & df)) {
                move += sep;
                move.push_back((nnf & df) ? 'N' : 'n');
                move.push_back(move_char(df));
                move += std::to_string(x) + "," + std::to_string(y);
                sep = ";";
            }
        }

        if ((sflags[i] & S_NOTRACK) != (after.sflags[i] & S_NOTRACK)) {
            move += sep;
            move.push_back((after.sflags[i] & S_NOTRACK) ? 'N' : 'n');
            move += "S" + std::to_string(x) + "," + std::to_string(y);
            sep = ";";
        }
        if ((sflags[i] & S_TRACK) != (after.sflags[i] & S_TRACK)) {
            move += sep;
            move.push_back((after.sflags[i] & S_TRACK) ? 'T' : 't');
            move += "S" + std::to_string(x) + "," + std::to_string(y);
            sep = ";";
        }
    }
    return move;
}

void State::update_ui_drag(UI &ui, int gx, int gy) const noexcept {
    int w = p.w, h = p.h;
    int dx = std::abs(ui.drag_sx - gx), dy = std::abs(ui.drag_sy - gy);

    if (dy == 0) {
        ui.drag_ex = std::clamp(gx, 0, w - 1);
        ui.drag_ey = ui.drag_sy;
        ui.dragging = true;
    } else if (dx == 0) {
        ui.drag_ex = ui.drag_sx;
        ui.drag_ey = std::clamp(gy, 0, h - 1);
        ui.dragging = true;
    } else {
        ui.drag_ex = ui.drag_sx;
        ui.drag_ey = ui.drag_sy;
        ui.dragging = false;
    }
}

bool State::ui_can_flip_edge(int x, int y, unsigned dir, bool notrack) const noexcept {
    int x2 = x + dir_dx(dir), y2 = y + dir_dy(dir);
    if (!in_grid(x, y) || !in_grid(x2, y2)) return false;

    unsigned sf1 = sflags(x, y), sf2 = sflags(x2, y2);
    if (!notrack && ((sf1 & S_CLUE) || (sf2 & S_CLUE))) return false;

    unsigned ef = edge_flags(x, y, dir);
    if (notrack) {
        if (!(ef & E_NOTRACK) && (ef & E_TRACK)) return false;
    } else {
        if (!(ef & E_TRACK)) {
            if ((sf1 & S_NOTRACK) || (sf2 & S_NOTRACK) || (ef & E_NOTRACK))
                return false;
            if (edge_count(x, y, E_TRACK) >= 2 ||
                edge_count(x2, y2, E_TRACK) >= 2)
                return false;
        }
    }
    return true;
}

bool State::ui_can_flip_square(int x, int y, bool notrack) const noexcept {
    if (!in_grid(x, y)) return false;
    unsigned sf = sflags(x, y);
    int trackc = edge_count(x, y, E_TRACK);
    if (sf & S_CLUE) return false;

    if (notrack) {
        if (!(sf & S_NOTRACK) && ((sf & S_TRACK) || trackc > 0)) return false;
    } else {
        if (!(sf & S_TRACK) && (sf & S_NOTRACK)) return false;
    }
    return true;
}

std::string State::edge_flip_str(int x, int y, unsigned dir, bool notrack) const {
    unsigned ef = edge_flags(x, y, dir);
    char c = notrack ? ((ef & E_NOTRACK) ? 'n' : 'N') : ((ef & E_TRACK) ? 't' : 'T');
    std::string out;
    out.push_back(c);
    out.push_back(move_char(dir));
    out += std::to_string(x) + "," + std::to_string(y);
    return out;
}

std::string State::square_flip_str(int x, int y, bool notrack) const {
    unsigned f = sflags(x, y);
    char c = notrack ? ((f & S_NOTRACK) ? 'n' : 'N') : ((f & S_TRACK) ? 't' : 'T');
    std::string out;
    out.push_back(c);
    out += "S" + std::to_string(x) + "," + std::to_string(y);
    return out;
}

State State::copy_and_apply_drag(const UI &ui) const {
    State after = *this;
    unsigned f = ui.notrack ? S_NOTRACK : S_TRACK;

    int x1 = std::min(ui.drag_sx, ui.drag_ex), x2 = std::max(ui.drag_sx, ui.drag_ex);
    int y1 = std::min(ui.drag_sy, ui.drag_ey), y2 = std::max(ui.drag_sy, ui.drag_ey);

    for (int x = x1; x <= x2; ++x) {
        for (int y = y1; y <= y2; ++y) {
            unsigned ff = sflags(x, y);
            if (ui.clearing && !(ff & f)) continue;
            if (!ui.clearing && (ff & f)) continue;
            if (ui_can_flip_square(x, y, ui.notrack))
                after.sflags(x, y) ^= f;
        }
    }
    return after;
}

namespace {

void draw_circle_sleepers(Drawing dr, const DrawState &ds,
                          float cx, float cy, float r2, float thickness, int c) {
    float qr6 = static_cast<float>(PI) / 12.0f;
    float qr3 = static_cast<float>(PI) / 6.0f;
    float r1 = ds.thirdsz() / 2.0f;

    for (int i = 0; i < 12; ++i) {
        float th = qr6 + i * qr3;
        float x1 = r1 * std::cos(th), x2 = r2 * std::cos(th);
        float y1 = r1 * std::sin(th), y2 = r2 * std::sin(th);
        dr.thick_line(thickness, cx + x1, cy + y1, cx + x2, cy + y2, c);
    }
}

void draw_thick_circle_outline(Drawing dr, float thickness,
                               float cx, float cy, float r, int colour) {
    float circ4 = 0.5f * static_cast<float>(PI) * r;
    int nseg = static_cast<int>(circ4 / 4.0f) * 4;
    float ang = 2.0f * static_cast<float>(PI) / static_cast<float>(nseg);

    for (int i = 0; i < nseg; ++i) {
        float th = ang * i, th2 = ang * (i + 1);
        float x1 = cx + r * std::cos(th), x2 = cx + r * std::cos(th2);
        float y1 = cy + r * std::sin(th), y2 = cy + r * std::sin(th2);
        dr.thick_line(thickness, x1, y1, x2, y2, colour);
    }
}

void draw_tracks_specific(Drawing dr, const DrawState &ds,
                          int x, int y, unsigned flags, int ctrack, int csleeper) {
    const float ts = static_cast<float>(ds.tile_size());
    const float ox = static_cast<float>(ds.coord(x));
    const float oy = static_cast<float>(ds.coord(y));
    const float t3 = ts / 3.0f, t6 = ts / 6.0f;
    const float thick_track = ts / 8.0f, thick_sleeper = ts / 12.0f;

    if (flags == LR) {
        for (int i = 1; i <= 7; i += 2) {
            float cx = ox + (ts / 8.0f) * i;
            dr.thick_line(thick_sleeper, cx, oy + t6, cx, oy + t6 + 2 * t3, csleeper);
        }
        dr.thick_line(thick_track, ox, oy + t3, ox + ts, oy + t3, ctrack);
        dr.thick_line(thick_track, ox, oy + 2 * t3, ox + ts, oy + 2 * t3, ctrack);
        return;
    }
    if (flags == UD) {
        for (int i = 1; i <= 7; i += 2) {
            float cy = oy + (ts / 8.0f) * i;
            dr.thick_line(thick_sleeper, ox + t6, cy, ox + t6 + 2 * t3, cy, csleeper);
        }
        dr.thick_line(thick_track, ox + t3, oy, ox + t3, oy + ts, ctrack);
        dr.thick_line(thick_track, ox + 2 * t3, oy, ox + 2 * t3, oy + ts, ctrack);
        return;
    }
    if (flags == UL || flags == DL || flags == UR || flags == DR) {
        float cx = (flags & L) ? ox : ox + ts;
        float cy = (flags & U) ? oy : oy + ts;
        draw_circle_sleepers(dr, ds, cx, cy, 5.0f * t6, thick_sleeper, csleeper);
        draw_thick_circle_outline(dr, thick_track, cx, cy, 2.0f * t3, ctrack);
        draw_thick_circle_outline(dr, thick_track, cx, cy, t3, ctrack);
        return;
    }

    for (unsigned d = 1; d < 16; d *= 2) {
        if (!(flags & d)) continue;
        for (int i = 1; i <= 2; ++i) {
            float ox1 = 0, ox2 = 0, oy1 = 0, oy2 = 0;
            if (d == L) {
                ox1 = 0; ox2 = thick_track; oy1 = oy2 = i * t3;
            } else if (d == R) {
                ox1 = ts; ox2 = ts - thick_track; oy1 = oy2 = i * t3;
            } else if (d == U) {
                ox1 = ox2 = i * t3; oy1 = 0; oy2 = thick_track;
            } else if (d == D) {
                ox1 = ox2 = i * t3; oy1 = ts; oy2 = ts - thick_track;
            }
            dr.thick_line(thick_track, ox + ox1, oy + oy1, ox + ox2, oy + oy2, ctrack);
        }
    }
}

unsigned best_bits(unsigned flags, unsigned flags_drag, int &col) noexcept {
    int nb_orig = kNBits[flags & ALLDIR], nb_drag = kNBits[flags_drag & ALLDIR];
    if (nb_orig > nb_drag) {
        col = COL_DRAGOFF;
        return flags & ALLDIR;
    } else if (nb_orig < nb_drag) {
        col = COL_DRAGON;
        return flags_drag & ALLDIR;
    }
    return flags & ALLDIR;
}

void draw_square(Drawing dr, const DrawState &ds, int x, int y,
                 unsigned flags, unsigned flags_drag) {
    const int ts = ds.tile_size();
    const int t2 = ds.halfsz(), t16 = t2 / 4;
    const int ox = ds.coord(x), oy = ds.coord(y);
    int cx = ox + t2, cy = oy + t2;
    int bg = (flags & DS_TRACK) ? COL_TRACK_BACKGROUND : COL_BACKGROUND;

    {
        auto guard = dr.scoped_clip(ox, oy, ts, ts);

        best_bits((flags & DS_TRACK) == DS_TRACK ? 1u : 0u,
                  (flags_drag & DS_TRACK) == DS_TRACK ? 1u : 0u, bg);
        dr.rect(ox, oy, ts, ts, COL_GRID);
        dr.rect(ox + ds.grid_line_tl, oy + ds.grid_line_tl,
                ts - ds.grid_line_all, ts - ds.grid_line_all, bg);

        if (flags & DS_CURSOR) {
            int off = t16;
            int curx = ox + off, cury = oy + off;
            int curw = ts - 2 * off + 1, curh = curw;

            if (flags & (U << DS_CSHIFT))      { cury = oy - off;      curh = 2 * off + 1; }
            else if (flags & (D << DS_CSHIFT)) { cury = oy + ts - off; curh = 2 * off + 1; }
            else if (flags & (L << DS_CSHIFT)) { curx = ox - off;      curw = 2 * off + 1; }
            else if (flags & (R << DS_CSHIFT)) { curx = ox + ts - off; curw = 2 * off + 1; }

            dr.rect_outline(curx, cury, curw, curh, COL_CURSOR);
        }

        int c = (flags & DS_ERROR) ? COL_ERROR :
                (flags & DS_FLASH) ? COL_FLASH :
                (flags & DS_CLUE)  ? COL_TRACK_CLUE : COL_TRACK;
        unsigned flags_best = best_bits(flags, flags_drag, c);
        draw_tracks_specific(dr, ds, x, y, flags_best, c, COL_SLEEPER);

        c = COL_TRACK;
        flags_best = best_bits((flags & DS_NOTRACK) == DS_NOTRACK ? 1u : 0u,
                               (flags_drag & DS_NOTRACK) == DS_NOTRACK ? 1u : 0u, c);
        if (flags_best) {
            int off = t2 / 2;
            float lt = static_cast<float>(ds.line_thick());
            dr.thick_line(lt, static_cast<float>(cx - off), static_cast<float>(cy - off),
                          static_cast<float>(cx + off), static_cast<float>(cy + off), c);
            dr.thick_line(lt, static_cast<float>(cx - off), static_cast<float>(cy + off),
                          static_cast<float>(cx + off), static_cast<float>(cy - off), c);
        }

        c = COL_TRACK;
        flags_best = best_bits(flags >> DS_NSHIFT, flags_drag >> DS_NSHIFT, c);
        float lt = static_cast<float>(ds.line_thick());
        for (unsigned d = 1; d < 16; d *= 2) {
            if (!(flags_best & d)) continue;
            int off = t16;
            int ex = ox + t2 + ((d == R) ? t2 : (d == L) ? -t2 : 0);
            int ey = oy + t2 + ((d == D) ? t2 : (d == U) ? -t2 : 0);
            dr.thick_line(lt, static_cast<float>(ex - off), static_cast<float>(ey - off),
                          static_cast<float>(ex + off), static_cast<float>(ey + off), c);
            dr.thick_line(lt, static_cast<float>(ex - off), static_cast<float>(ey + off),
                          static_cast<float>(ex + off), static_cast<float>(ey - off), c);
        }
    }
    dr.update(ox, oy, ts, ts);
}

void draw_clue(Drawing dr, const DrawState &ds, int w, int clue, int i, int col, int bg) {
    int ts = ds.tile_size(), tsz = ts / 2;
    int cx = (i < w) ? ds.centered_coord(i) : ds.centered_coord(w);
    int cy = (i < w) ? ds.centered_coord(-1) : ds.centered_coord(i - w);

    if (bg >= 0)
        dr.rect(cx - tsz + ds.grid_line_tl, cy - tsz + ds.grid_line_tl,
                ts - ds.grid_line_all, ts - ds.grid_line_all, bg);
    dr.text(cx, cy, FONT_VARIABLE, tsz, ALIGN_VCENTRE | ALIGN_HCENTRE, col, std::to_string(clue));
    dr.update(cx - tsz + ds.grid_line_tl, cy - tsz + ds.grid_line_tl,
              ts - ds.grid_line_all, ts - ds.grid_line_all);
}

void draw_loop_ends(Drawing dr, const DrawState &ds, const State &state, int c) {
    int tsz = ds.tile_size() / 2;
    dr.text(ds.centered_coord(-1), ds.centered_coord(state.numbers->row_s),
            FONT_VARIABLE, tsz, ALIGN_VCENTRE | ALIGN_HCENTRE, c, "A");
    dr.text(ds.centered_coord(state.numbers->col_s), ds.centered_coord(state.p.h),
            FONT_VARIABLE, tsz, ALIGN_VCENTRE | ALIGN_HCENTRE, c, "B");
}

} // namespace

unsigned State::s2d_flags(int x, int y, const UI &ui) const noexcept {
    unsigned f = edge_dirs(x, y, E_TRACK);
    f |= (edge_dirs(x, y, E_NOTRACK) << DS_NSHIFT);

    if (sflags(x, y) & S_ERROR) f |= DS_ERROR;
    if (sflags(x, y) & S_CLUE) f |= DS_CLUE;
    if (sflags(x, y) & S_NOTRACK) f |= DS_NOTRACK;
    if ((sflags(x, y) & S_TRACK) || edge_count(x, y, E_TRACK) > 0) f |= DS_TRACK;

    if (ui.cursor_active) {
        if (ui.curx >= x * 2 && ui.curx <= (x + 1) * 2 &&
            ui.cury >= y * 2 && ui.cury <= (y + 1) * 2) {
            f |= DS_CURSOR;
            if (ui.curx == x * 2)       f |= (L << DS_CSHIFT);
            if (ui.curx == (x + 1) * 2) f |= (R << DS_CSHIFT);
            if (ui.cury == y * 2)       f |= (U << DS_CSHIFT);
            if (ui.cury == (y + 1) * 2) f |= (D << DS_CSHIFT);
        }
    }
    return f;
}

class TracksGame final : public Game {
public:
    const char *name() const override { return "Train Tracks"; }
    const char *winhelp_topic() const override { return "games.tracks"; }
    const char *htmlhelp_topic() const override { return "tracks"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(8, 8, DIFF_TRICKY, true);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &pr : kPresets) {
            std::string title = std::to_string(pr.w) + "x" + std::to_string(pr.h) + " " +
                                kDiffNames[pr.diff];
            out.push_back({std::move(title),
                           std::make_unique<Params>(pr.w, pr.h, pr.diff, pr.single_ones)});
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
        if (*p == 'd') {
            ++p;
            ret.diff = DIFF_TRICKY;
            for (int i = 0; i < DIFFCOUNT; ++i)
                if (*p == kDiffChars[i]) ret.diff = i;
            if (*p) ++p;
        }
        ret.single_ones = true;
        if (*p == 'o') {
            ret.single_ones = false;
            ++p;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (full) {
            ret.push_back('d');
            ret.push_back(kDiffChars[p.diff]);
            if (!p.single_ones) ret.push_back('o');
        }
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
            ConfigField::boolean("Disallow consecutive 1 clues", p.single_ones),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[2].selected,
            cfg[3].bval);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 4 || p.h < 4)
            return "Width and height must both be at least four";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        Params params = static_cast<const Params &>(gp);
        if (params.w == 4 && params.h == 4 && params.diff > DIFF_EASY)
            params.diff = DIFF_EASY;

        const int w = params.w, h = params.h;
        auto state = blank_game(params);

        while (true) {
            state->lay_path(rs);
            for (int x = 0; x < w; ++x) {
                for (int y = 0; y < h; ++y) {
                    if (state->edge_count(x, y, E_TRACK) > 0)
                        state->sflags(x, y) |= S_TRACK;
                    if ((x == 0 && y == state->numbers->row_s) ||
                        (y == h - 1 && x == state->numbers->col_s))
                        state->sflags(x, y) |= S_CLUE;
                }
            }

            for (int x = 0; x < w; ++x) {
                for (int y = 0; y < h; ++y) {
                    if (state->sflags(x, y) & S_TRACK) {
                        state->numbers->numbers[x]++;
                        state->numbers->numbers[y + w]++;
                    }
                }
            }

            bool bad = false;
            for (int i = 0; i < w + h; ++i) {
                if (state->numbers->numbers[i] == 0) {
                    bad = true;
                    break;
                }
            }
            if (bad) continue;

            if (params.single_ones) {
                bool last_was_one = true;
                for (int i = 0; i < w + h; ++i) {
                    bool is_one = (state->numbers->numbers[i] == 1);
                    if (is_one && last_was_one) {
                        bad = true;
                        break;
                    }
                    last_was_one = is_one;
                }
                if (bad || state->numbers->numbers[w + h - 1] == 1) continue;
            }

            if (state->add_clues(rs, params.diff) == 1) break;
        }

        std::string desc;
        for (int i = 0; i < w * h; ++i) {
            if (!(state->sflags[i] & S_CLUE) && !desc.empty() &&
                desc.back() >= 'a' && desc.back() < 'z') {
                desc.back()++;
            } else if (!(state->sflags[i] & S_CLUE)) {
                desc.push_back('a');
            } else {
                unsigned f = state->edge_dirs(i % w, i / w, E_TRACK);
                desc.push_back(static_cast<char>(f < 10 ? '0' + f : 'A' + (f - 10)));
            }
        }

        for (int x = 0; x < w; ++x) {
            desc.push_back(',');
            if (x == state->numbers->col_s) desc.push_back('S');
            desc += std::to_string(state->numbers->numbers[x]);
        }
        for (int y = 0; y < h; ++y) {
            desc.push_back(',');
            if (y == state->numbers->row_s) desc.push_back('S');
            desc += std::to_string(state->numbers->numbers[y + w]);
        }

        int ret = state->tracks_solve(DIFFCOUNT, nullptr);
        assert(ret >= 0);
        (void)ret;

        debug(("new_game_desc: %s", desc.c_str()));
        return desc;
    }

    const char *validate_desc(const GameParams &gp, std::string_view sv) const override {
        const auto &params = static_cast<const Params &>(gp);
        const int w = params.w, h = params.h;
        std::string dstr(sv);
        const char *desc = dstr.c_str();
        int i = 0, in = 0, out = 0;

        while (*desc) {
            unsigned f = 0;
            if (*desc >= '0' && *desc <= '9')
                f = static_cast<unsigned>(*desc - '0');
            else if (*desc >= 'A' && *desc <= 'F')
                f = static_cast<unsigned>(*desc - 'A' + 10);
            else if (*desc >= 'a' && *desc <= 'z')
                i += *desc - 'a';
            else
                return "Game description contained unexpected characters";

            if (f != 0 && kNBits[f] != 2)
                return "Clue did not provide 2 direction flags";
            ++i;
            ++desc;
            if (i == w * h) break;
        }

        for (int k = 0; k < w + h; ++k) {
            if (!*desc) return "Not enough numbers given after grid specification";
            if (*desc != ',') return "Invalid character in number list";
            ++desc;
            if (*desc == 'S') {
                if (k < w) ++out;
                else ++in;
                ++desc;
            }
            while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
        }
        if (in != 1 || out != 1)
            return "Puzzle must have one entrance and one exit";
        if (*desc)
            return "Unexpected additional character at end of game description";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view sv) const override {
        const auto &params = static_cast<const Params &>(gp);
        auto state = blank_game(params);
        const int w = params.w, h = params.h;
        std::string dstr(sv);
        const char *desc = dstr.c_str();

        int i = 0;
        while (*desc) {
            unsigned f = 0;
            if (*desc >= '0' && *desc <= '9')
                f = static_cast<unsigned>(*desc - '0');
            else if (*desc >= 'A' && *desc <= 'F')
                f = static_cast<unsigned>(*desc - 'A' + 10);
            else if (*desc >= 'a' && *desc <= 'z')
                i += *desc - 'a';

            if (f != 0) {
                int x = i % w, y = i / w;
                assert(f < 16);
                assert(kNBits[f] == 2);
                state->sflags[i] |= (S_TRACK | S_CLUE);
                if (f & U) state->set_edge(x, y, U, E_TRACK);
                if (f & D) state->set_edge(x, y, D, E_TRACK);
                if (f & L) state->set_edge(x, y, L, E_TRACK);
                if (f & R) state->set_edge(x, y, R, E_TRACK);
            }
            ++i;
            ++desc;
            if (i == w * h) break;
        }

        for (int k = 0; k < w + h; ++k) {
            assert(*desc == ',');
            ++desc;
            if (*desc == 'S') {
                if (k < w) state->numbers->col_s = k;
                else state->numbers->row_s = k - w;
                ++desc;
            }
            state->numbers->numbers[k] = std::atoi(desc);
            while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
        }
        assert(!*desc);
        return state;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &curr_gs,
                                     const char *, const char **error) const override {
        const auto &orig = static_cast<const State &>(orig_gs);
        const auto &curr = static_cast<const State &>(curr_gs);

        State solved = curr;
        int ret = solved.tracks_solve(DIFFCOUNT, nullptr);
        if (ret < 1) {
            solved = orig;
            ret = solved.tracks_solve(DIFFCOUNT, nullptr);
        }
        if (ret < 1) {
            *error = "Unable to find solution";
            return std::nullopt;
        }
        return curr.move_string_diff(solved, true);
    }

    std::string text_format(const GameState &gs) const override {
        return static_cast<const State &>(gs).format_state_text();
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cursor_active = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &state = static_cast<const State &>(gs);
        if (IS_CURSOR_SELECT(button) && ui.cursor_active) {
            int gx = ui.curx / 2, gy = ui.cury / 2;
            unsigned direction = ((ui.curx % 2) == 0) ? L : ((ui.cury % 2) == 0) ? U : 0u;
            if (direction && state.ui_can_flip_edge(gx, gy, direction, button == CURSOR_SELECT2)) {
                unsigned ef = state.edge_flags(gx, gy, direction);
                if (button == CURSOR_SELECT)  return (ef & E_TRACK)   ? "Clear" : "Track";
                if (button == CURSOR_SELECT2) return (ef & E_NOTRACK) ? "Clear" : "X";
            }
            if (!direction && state.ui_can_flip_square(gx, gy, button == CURSOR_SELECT2)) {
                unsigned sf = state.sflags(gx, gy);
                if (button == CURSOR_SELECT)  return (sf & S_TRACK)   ? "Clear" : "Track";
                if (button == CURSOR_SELECT2) return (sf & S_NOTRACK) ? "Clear" : "X";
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
        const int w = state.p.w, h = state.p.h;
        int gx = ds.from_coord(x), gy = ds.from_coord(y);

        if (IS_MOUSE_DOWN(button)) {
            ui.cursor_active = false;
            ui.dragging = false;

            if (!state.in_grid(gx, gy)) {
                ui.drag_sx = ui.drag_sy = -1;
                return MoveResult::none();
            }

            if (button == RIGHT_BUTTON) {
                ui.notrack = true;
                ui.clearing = (state.sflags(gx, gy) & S_NOTRACK) != 0;
            } else {
                ui.notrack = false;
                ui.clearing = (state.sflags(gx, gy) & S_TRACK) != 0;
            }

            ui.clickx = x;
            ui.clicky = y;
            ui.drag_sx = ui.drag_ex = gx;
            ui.drag_sy = ui.drag_ey = gy;
            return MoveResult::ui_update();
        }

        if (IS_MOUSE_DRAG(button)) {
            ui.cursor_active = false;
            state.update_ui_drag(ui, gx, gy);
            return MoveResult::ui_update();
        }

        if (IS_MOUSE_RELEASE(button)) {
            ui.cursor_active = false;
            if (ui.dragging && (ui.drag_sx != ui.drag_ex || ui.drag_sy != ui.drag_ey)) {
                State dragged = state.copy_and_apply_drag(ui);
                std::string ret = state.move_string_diff(dragged, false);
                ui.dragging = false;
                return MoveResult::move(std::move(ret));
            } else {
                ui.dragging = false;
                x = ui.clickx;
                y = ui.clicky;
                int cx = ds.centered_coord(gx), cy = ds.centered_coord(gy);

                if (!state.in_grid(gx, gy) || ds.from_coord(x) != gx || ds.from_coord(y) != gy)
                    return MoveResult::ui_update();

                if (std::max(std::abs(x - cx), std::abs(y - cy)) < ds.tile_size() / 4) {
                    if (state.ui_can_flip_square(gx, gy, button == RIGHT_RELEASE))
                        return MoveResult::move(state.square_flip_str(gx, gy, button == RIGHT_RELEASE));
                    return MoveResult::ui_update();
                } else {
                    unsigned direction = (std::abs(x - cx) < std::abs(y - cy))
                                         ? (y < cy ? U : D)
                                         : (x < cx ? L : R);
                    if (state.ui_can_flip_edge(gx, gy, direction, button == RIGHT_RELEASE))
                        return MoveResult::move(state.edge_flip_str(gx, gy, direction, button == RIGHT_RELEASE));
                    return MoveResult::ui_update();
                }
            }
        }

        if (IS_CURSOR_MOVE(button)) {
            int dx = (button == CURSOR_LEFT) ? -1 : (button == CURSOR_RIGHT ? +1 : 0);
            int dy = (button == CURSOR_DOWN) ? +1 : (button == CURSOR_UP ? -1 : 0);

            if (!ui.cursor_active) {
                ui.cursor_active = true;
                return MoveResult::ui_update();
            }

            ui.curx += dx;
            ui.cury += dy;
            if ((ui.curx % 2 == 0) && (ui.cury % 2 == 0)) {
                ui.curx += dx;
                ui.cury += dy;
            }
            ui.curx = std::clamp(ui.curx, 1, 2 * w - 1);
            ui.cury = std::clamp(ui.cury, 1, 2 * h - 1);
            return MoveResult::ui_update();
        }

        if (IS_CURSOR_SELECT(button)) {
            if (!ui.cursor_active) {
                ui.cursor_active = true;
                return MoveResult::ui_update();
            }
            if ((ui.curx % 2 == 0) && (ui.cury % 2 == 0))
                return MoveResult::ui_update();

            gx = ui.curx / 2;
            gy = ui.cury / 2;
            unsigned direction = ((ui.curx % 2) == 0) ? L : ((ui.cury % 2) == 0) ? U : 0u;

            if (direction && state.ui_can_flip_edge(gx, gy, direction, button == CURSOR_SELECT2))
                return MoveResult::move(state.edge_flip_str(gx, gy, direction, button == CURSOR_SELECT2));
            if (!direction && state.ui_can_flip_square(gx, gy, button == CURSOR_SELECT2))
                return MoveResult::move(state.square_flip_str(gx, gy, button == CURSOR_SELECT2));
            return MoveResult::ui_update();
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view sv) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ret = std::make_unique<State>(state);
        bool move_is_solve = false;

        std::string mstr(sv);
        const char *move = mstr.c_str();

        while (*move) {
            char c = *move;
            if (c == 'S') {
                ret->used_solve = true;
                move_is_solve = true;
                ++move;
            } else if (c == 'T' || c == 't' || c == 'N' || c == 'n') {
                ++move;
                char d = 0;
                int x = 0, y = 0, n = 0;
                if (std::sscanf(move, "%c%d,%d%n", &d, &x, &y, &n) != 3)
                    return nullptr;
                if (!state.in_grid(x, y)) return nullptr;

                unsigned f = (c == 'T' || c == 't') ? S_TRACK : S_NOTRACK;
                if (d == 'S') {
                    if (!ret->ui_can_flip_square(x, y, f == S_NOTRACK) && !move_is_solve)
                        return nullptr;
                    if (c == 'T' || c == 'N') ret->sflags(x, y) |= f;
                    else ret->sflags(x, y) &= ~f;
                } else if (d == 'U' || d == 'D' || d == 'L' || d == 'R') {
                    for (int i = 0; i < 4; ++i) {
                        unsigned df = 1u << i;
                        if (move_char(df) == d) {
                            if (!ret->ui_can_flip_edge(x, y, df, f == S_NOTRACK) && !move_is_solve)
                                return nullptr;
                            if (c == 'T' || c == 'N') ret->set_edge(x, y, df, f);
                            else ret->clear_edge(x, y, df, f);
                        }
                    }
                } else {
                    return nullptr;
                }
                move += n;
            } else if (c == 'H') {
                ret->tracks_solve(DIFFCOUNT, nullptr);
                ++move;
            } else {
                return nullptr;
            }

            if (*move == ';') ++move;
            else if (*move) return nullptr;
        }

        ret->check_completion(true);
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        DrawState tmp;
        tmp.configure_size(tilesize);
        x = (p.w + 2) * tmp.tile_size() + 2 * tmp.border;
        y = (p.h + 2) * tmp.tile_size() + 2 * tmp.border;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).configure_size(tilesize);
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, -1, COL_TRACK_BACKGROUND);

        float c_bg[3] = {ret[COL_BACKGROUND].r, ret[COL_BACKGROUND].g, ret[COL_BACKGROUND].b};
        float c_tb[3] = {ret[COL_TRACK_BACKGROUND].r, ret[COL_TRACK_BACKGROUND].g, ret[COL_TRACK_BACKGROUND].b};
        float c_grid[3] = {};
        colour_mix(c_bg, c_tb, 0.5f, c_grid);
        ret[COL_GRID] = {c_grid[0], c_grid[1], c_grid[2]};

        ret[COL_TRACK_CLUE]       = {0.0f, 0.0f, 0.0f};
        ret[COL_TRACK]            = {0.5f, 0.5f, 0.5f};
        ret[COL_CLUE]             = {0.0f, 0.0f, 0.0f};
        ret[COL_CURSOR]           = {0.3f, 0.3f, 0.3f};
        ret[COL_ERROR_BACKGROUND] = {1.0f, 1.0f, 1.0f};
        ret[COL_SLEEPER]          = {0.5f, 0.4f, 0.1f};
        ret[COL_ERROR]            = {1.0f, 0.0f, 0.0f};
        ret[COL_DRAGON]           = {0.0f, 0.0f, 1.0f};
        ret[COL_DRAGOFF]          = {0.8f, 0.8f, 1.0f};
        ret[COL_FLASH]            = {1.0f, 1.0f, 1.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = state.p.w;
        ds->h = state.p.h;
        ds->sz = ds->w * ds->h;
        ds->flags.resize(ds->w, ds->h, 0);
        ds->flags_drag.resize(ds->w, ds->h, 0);
        ds->num_errors.assign(static_cast<std::size_t>(ds->w + ds->h), 0);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        const int w = ds.w, h = ds.h;
        bool force = false;

        if (!ds.started) {
            draw_loop_ends(dr, ds, state, COL_CLUE);
            dr.rect(ds.coord(0) - ds.grid_line_br, ds.coord(0) - ds.grid_line_br,
                    w * ds.tile_size() + ds.grid_line_all,
                    h * ds.tile_size() + ds.grid_line_all, COL_GRID);
            dr.update(0, 0, (w + 2) * ds.tile_size() + 2 * ds.border,
                      (h + 2) * ds.tile_size() + 2 * ds.border);
            ds.started = true;
            force = true;
        }

        for (int i = 0; i < w + h; ++i) {
            if (force || state.num_errors[i] != ds.num_errors[i]) {
                ds.num_errors[i] = state.num_errors[i];
                draw_clue(dr, ds, w, state.numbers->numbers[i], i,
                          ds.num_errors[i] ? COL_ERROR : COL_CLUE,
                          ds.num_errors[i] ? COL_ERROR_BACKGROUND : COL_BACKGROUND);
            }
        }

        std::optional<State> drag_state;
        if (ui.dragging) drag_state = state.copy_and_apply_drag(ui);

        for (int x = 0; x < w; ++x) {
            for (int y = 0; y < h; ++y) {
                unsigned flashing = 0;
                if (flashtime > 0.0f) {
                    float flashpos = static_cast<float>((state.sflags(x, y) >> S_FLASH_SHIFT) & S_FLASH_MASK) /
                                     static_cast<float>(S_FLASH_MASK);
                    if (flashtime > kFlashTime / 2.0f * flashpos &&
                        flashtime <= kFlashTime / 2.0f * (flashpos + 1.0f))
                        flashing = DS_FLASH;
                }

                unsigned f = state.s2d_flags(x, y, ui) | flashing;
                unsigned f_d = drag_state ? drag_state->s2d_flags(x, y, ui) : f;

                if (f != ds.flags(x, y) || f_d != ds.flags_drag(x, y) || force) {
                    ds.flags(x, y) = f;
                    ds.flags_drag(x, y) = f_d;
                    draw_square(dr, ds, x, y, f, f_d);
                }
            }
        }
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs, int, GameUI *) const override {
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        return (!oldstate.completed && newstate.completed && !newstate.used_solve) ? kFlashTime : 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cursor_active) {
            int off = ds.halfsz() / 4;
            int cx = ds.coord(ui.curx / 2) + off;
            int cy = ds.coord(ui.cury / 2) + off;
            int cw = ds.tile_size() - 2 * off + 1;
            int ch = cw;

            if (ui.curx % 2 == 0) { cx -= off; cw = 2 * off + 1; }
            if (ui.cury % 2 == 0) { cy -= off; ch = 2 * off + 1; }

            *x = cx; *y = cy; *w = cw; *h = ch;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *ui, float *x, float *y) const override {
        int pw = 0, ph = 0;
        // The Times uses 7mm squares
        compute_size(gp, 700, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        const int w = state.p.w, h = state.p.h;
        int black = dr.print_mono_colour( 0);
        int grey = dr.print_grey_colour( 0.5f);

        DrawState ds;
        ds.configure_size(tilesize);
        const int ts = ds.tile_size();

        dr.print_line_width( ts / 24);
        for (int x = 1; x < w; ++x)
            dr.line(ds.coord(x), ds.coord(0), ds.coord(x), ds.coord(h), grey);
        for (int y = 1; y < h; ++y)
            dr.line(ds.coord(0), ds.coord(y), ds.coord(w), ds.coord(y), grey);

        dr.print_line_width( ts / 16);
        dr.rect_outline(ds.coord(0), ds.coord(0), w * ts, h * ts, black);

        dr.print_line_width( ts / 24);
        for (int i = 0; i < w + h; ++i)
            draw_clue(dr, ds, w, state.numbers->numbers[i], i, black, -1);
        draw_loop_ends(dr, ds, state, black);

        for (int x = 0; x < w; ++x) {
            for (int y = 0; y < h; ++y) {
                auto guard = dr.scoped_clip(ds.coord(x), ds.coord(y), ts, ts);
                draw_tracks_specific(dr, ds, x, y, state.edge_dirs(x, y, E_TRACK), black, grey);
            }
        }
    }
};

} // namespace puzzles::tracks_game

PUZZLES_REGISTER_GAME(tracks, puzzles::tracks_game::TracksGame)

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::tracks_game;
    TracksGame game;
    const char *progname = argv[0];
    char *id = nullptr;
    int maxdiff = DIFFCOUNT;
    bool diagnostics = false, grade = false;

    while (--argc > 0) {
        char *p = *++argv;
        if (std::string_view(p) == "-v") {
            diagnostics = true;
        } else if (std::string_view(p) == "-g") {
            grade = true;
        } else if (std::string_view(p).starts_with("-d") && p[2] && !p[3]) {
            bool bad = true;
            for (int i = 0; i < DIFFCOUNT; ++i) {
                if (kDiffChars[i] == p[2]) {
                    bad = false;
                    maxdiff = i;
                    break;
                }
            }
            if (bad) {
                std::fprintf(stderr, "%s: unrecognised difficulty `%c'\n", progname, p[2]);
                return 1;
            }
        } else if (*p == '-') {
            std::fprintf(stderr, "%s: unrecognised option `%s'\n", progname, p);
            return 1;
        } else {
            id = p;
        }
    }

    if (!id) {
        std::fprintf(stderr, "usage: %s [-v | -g] <game_id>\n", progname);
        return 1;
    }

    char *desc = std::strchr(id, ':');
    if (!desc) {
        std::fprintf(stderr, "%s: game id expects a colon in it\n", progname);
        return 1;
    }
    *desc++ = '\0';

    auto params = game.default_params();
    game.decode_params(*params, id);
    if (const char *err = game.validate_desc(*params, desc)) {
        std::fprintf(stderr, "%s: %s\n", progname, err);
        return 1;
    }
    auto gs = game.new_game(nullptr, *params, desc);
    auto *st = static_cast<State *>(gs.get());

    solver_diagnostics_fp = diagnostics ? stdout : nullptr;
    int diff_used = 0;
    int retd = st->tracks_solve(maxdiff, &diff_used);
    if (retd < 0) {
        std::printf("Puzzle is inconsistent\n");
    } else if (grade) {
        std::printf("Difficulty rating: %s\n",
                    (retd == 0 ? "Ambiguous" : kDiffNames[diff_used]));
    } else {
        std::string text = game.text_format(*st);
        std::fputs(text.c_str(), stdout);
        if (retd == 0)
            std::printf("Could not deduce a unique solution\n");
    }

    return 0;
}

#endif
