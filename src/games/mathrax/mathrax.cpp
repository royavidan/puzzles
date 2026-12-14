/*
 * mathrax.cpp : Implementation for Mathrax puzzles.
 * (C) 2019 Lennard Sprong
 * Created for Simon Tatham's Portable Puzzle Collection
 * See LICENCE for licence details
 *
 * Objective: Fill in the latin square with digits 1 to N.
 * Some grid intersections contain clues:
 * - An 'E' indicates that the four adjacent digits are even.
 * - An 'O' indicates that the four adjacent digits are odd.
 * - A number indicates the result of the given operation when
 *   applied to each pair of diagonally adjacent digits.
 *   (topleft * bottomright) = (topright * bottomleft)
 * - An '=' indicates that diagonally adjacent digits are equal.
 */

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"
#include "latin.h"

#undef grid
#undef gridpos

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <numeric>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::mathrax_game {

enum Colour {
    COL_BACKGROUND,
    COL_HIGHLIGHT,
    COL_LOWLIGHT,
    COL_BORDER,
    COL_GUESS,
    COL_PENCIL,
    COL_ERROR,
    COL_ERRORBG,
    NCOLOURS
};

enum Difficulty {
    DIFF_EASY,
    DIFF_NORMAL,
    DIFF_TRICKY,
    DIFF_RECURSIVE,
    DIFFCOUNT,
    DIFF_IMPOSSIBLE = diff_impossible,
    DIFF_AMBIGUOUS = diff_ambiguous,
    DIFF_UNFINISHED = diff_unfinished
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {
    "Easy", "Normal", "Tricky", "Recursive"
};
constexpr std::array<char, DIFFCOUNT> kDiffChars = { 'e', 'n', 't', 'r' };
constexpr const char *kDiffConfig = ":Easy:Normal:Tricky:Recursive";

using clue_t = unsigned int;
using marks_t = unsigned int;

enum ClueType : clue_t {
    CLUE_ADD = 1,
    CLUE_SUB,
    CLUE_MUL,
    CLUE_DIV,
    CLUE_EVN,
    CLUE_ODD
};

constexpr clue_t CLUEMASK = 7;

constexpr int OPTION_ADD = 1;
constexpr int OPTION_SUB = 2;
constexpr int OPTION_MUL = 4;
constexpr int OPTION_DIV = 8;
constexpr int OPTION_EQL = 16;
constexpr int OPTION_ODD = 32;
constexpr int OPTIONSMASK = 63;

constexpr int clue_num(clue_t x) noexcept { return static_cast<int>(x >> 3); }
constexpr clue_t set_clue_num(int x) noexcept { return static_cast<clue_t>(x) << 3; }

constexpr unsigned int F_IMMUTABLE  = 0x01;
constexpr unsigned int FE_COUNT     = 0x02;
constexpr unsigned int FE_TOPLEFT   = 0x04;
constexpr unsigned int FE_TOPRIGHT  = 0x08;
constexpr unsigned int FE_BOTLEFT   = 0x10;
constexpr unsigned int FE_BOTRIGHT  = 0x20;
constexpr unsigned int FE_ERRORMASK = 0x3E;

constexpr unsigned int FD_FLASH     = 0x100;
constexpr unsigned int FD_CURSOR    = 0x200;
constexpr unsigned int FD_PENCIL    = 0x400;

constexpr float kFlashTime = 0.7f;
constexpr float kFlashFrame = 0.1f;
constexpr int kPrintSquareSize = 900;

enum ValidationStatus { STATUS_COMPLETE, STATUS_UNFINISHED, STATUS_INVALID };

constexpr marks_t bit_of(int d) noexcept { return static_cast<marks_t>(1u << (d - 1)); }

struct Params : Cloneable<Params, GameParams> {
    int o = 5;
    int diff = DIFF_EASY;
    int options = OPTIONSMASK;

    Params() = default;
    Params(int o_, int diff_, int options_) : o(o_), diff(diff_), options(options_) {}
};

struct State : Cloneable<State, GameState> {
    int o = 0;
    Grid2D<digit> grid;
    Grid2D<unsigned int> flags;
    Grid2D<marks_t> marks;
    Grid2D<clue_t> clues;
    bool completed = false;
    bool cheated = false;

    State() = default;
    explicit State(int order)
        : o(order),
          grid(order, order, 0),
          flags(order, order, 0),
          marks(order, order, 0),
          clues(order - 1, order - 1, 0) {}
};

struct UI : GameUI {
    int hx = 0;
    int hy = 0;
    bool cshow = false;
    bool ckey = false;
    bool cpencil = false;
};

struct MathraxSymbols {
    std::string minus_sign;
    std::string times_sign;
    std::string divide_sign;
};

struct DrawState : GameDrawState {
    bool redraw = true;
    int tilesize = 0;
    MathraxSymbols symbols;
    Grid2D<digit> grid;
    Grid2D<unsigned int> flags;
    Grid2D<marks_t> marks;
};

namespace {

struct SFreeDeleter {
    void operator()(void *p) const noexcept { sfree(p); }
};

std::string fallback_symbol(Drawing dr, std::span<const char *const> candidates) {
    std::unique_ptr<char, SFreeDeleter> raw(
        text_fallback(dr.raw(), candidates.data(), static_cast<int>(candidates.size())));
    return raw ? std::string(raw.get()) : std::string();
}

MathraxSymbols load_symbols(Drawing dr) {
    static constexpr std::array<const char *, 2> kMinusSigns = { "\xE2\x88\x92", "-" };
    static constexpr std::array<const char *, 2> kTimesSigns = { "\xC3\x97", "*" };
    static constexpr std::array<const char *, 2> kDivideSigns = { "\xC3\xB7", "/" };
    return {
        fallback_symbol(dr, kMinusSigns),
        fallback_symbol(dr, kTimesSigns),
        fallback_symbol(dr, kDivideSigns),
    };
}

marks_t mathrax_options(clue_t clue, marks_t mark, bool simple) {
    clue_t cluetype = clue & CLUEMASK;
    switch (cluetype) {
        case CLUE_ADD:
        case CLUE_SUB:
        case CLUE_MUL:
        case CLUE_DIV: {
            if (simple && (mark & (mark - 1)))
                return ~marks_t{0};

            int cnum = clue_num(clue);
            marks_t ret = 0;
            for (int a = 1; a <= 9; ++a) {
                if (!(mark & bit_of(a))) continue;
                for (int b = 1; b <= 9; ++b) {
                    if (cluetype == CLUE_ADD && a + b == cnum)
                        ret |= bit_of(b);
                    else if (cluetype == CLUE_SUB && std::abs(a - b) == cnum)
                        ret |= bit_of(b);
                    else if (cluetype == CLUE_MUL && a * b == cnum)
                        ret |= bit_of(b);
                    else if (cluetype == CLUE_DIV &&
                             std::max(a, b) / std::min(a, b) == cnum &&
                             std::max(a, b) % std::min(a, b) == 0)
                        ret |= bit_of(b);
                }
            }
            return ret;
        }
        case CLUE_EVN:
            return 0xAAu;
        case CLUE_ODD:
            return 0x155u;
        default:
            return ~marks_t{0};
    }
}

int mathrax_validate_game(State &state, bool is_solver) {
    int o = state.o;
    int ret = STATUS_COMPLETE;
    marks_t maxbits = (1u << o) - 1u;

    std::vector<int> counts(static_cast<std::size_t>(o * o * 2), 0);
    for (int x = 0; x < o; ++x) {
        for (int y = 0; y < o; ++y) {
            state.flags(x, y) &= ~FE_ERRORMASK;
            digit d = state.grid(x, y);
            if (!d) continue;
            counts[(d - 1) * o + y]++;
            counts[(d - 1) * o + o * o + x]++;
        }
    }

    for (int y = 0; y < o; ++y) {
        for (int x = 0; x < o; ++x) {
            digit d = state.grid(x, y);
            marks_t bits = d ? bit_of(d) : (is_solver ? state.marks(x, y) : maxbits);

            if (!d) {
                if (ret == STATUS_COMPLETE)
                    ret = STATUS_UNFINISHED;
            } else {
                if (counts[(d - 1) * o + y] > 1 || counts[(d - 1) * o + o * o + x] > 1)
                    state.flags(x, y) |= FE_COUNT;
            }

            if (y < o - 1 && x < o - 1) {
                int other = state.grid(x + 1, y + 1);
                if (!(mathrax_options(state.clues(x, y), other ? bit_of(other) : maxbits, false) & bits))
                    state.flags(x, y) |= FE_BOTRIGHT;
            }
            if (y > 0 && x < o - 1) {
                int other = state.grid(x + 1, y - 1);
                if (!(mathrax_options(state.clues(x, y - 1), other ? bit_of(other) : maxbits, false) & bits))
                    state.flags(x, y) |= FE_TOPRIGHT;
            }
            if (y < o - 1 && x > 0) {
                int other = state.grid(x - 1, y + 1);
                if (!(mathrax_options(state.clues(x - 1, y), other ? bit_of(other) : maxbits, false) & bits))
                    state.flags(x, y) |= FE_BOTLEFT;
            }
            if (y > 0 && x > 0) {
                int other = state.grid(x - 1, y - 1);
                if (!(mathrax_options(state.clues(x - 1, y - 1), other ? bit_of(other) : maxbits, false) & bits))
                    state.flags(x, y) |= FE_TOPLEFT;
            }

            if (state.flags(x, y) & FE_ERRORMASK)
                ret = STATUS_INVALID;
        }
    }
    return ret;
}

struct SolverCtx {
    int o = 0;
    Grid2D<marks_t> marks;
    Grid2D<clue_t> clues;

    explicit SolverCtx(const State &state)
        : o(state.o), marks(state.o, state.o, 0), clues(state.clues) {
        marks_t maxbits = (1u << o) - 1u;
        for (int i = 0; i < o * o; ++i)
            marks[i] = state.grid[i] ? bit_of(state.grid[i]) : maxbits;
    }
};

void *clone_ctx(void *vctx) {
    return new SolverCtx(*static_cast<const SolverCtx *>(vctx));
}

void free_ctx(void *vctx) {
    delete static_cast<SolverCtx *>(vctx);
}

int mathrax_solver_apply_options(struct latin_solver *solver, SolverCtx *ctx, int diff) {
    int o = solver->o;
    int ret = 0;
    bool simple = (diff == DIFF_EASY);

    for (int y = 0; y < o; ++y)
        for (int x = 0; x < o; ++x)
            for (int d = 1; d <= o; ++d)
                if (!cube(x, y, d))
                    ctx->marks(x, y) &= ~bit_of(d);

    for (int y = 0; y < o; ++y) {
        for (int x = 0; x < o; ++x) {
            marks_t m = ctx->marks(x, y);
            if (y < o - 1 && x < o - 1)
                m &= mathrax_options(ctx->clues(x, y), ctx->marks(x + 1, y + 1), simple);
            if (y > 0 && x < o - 1)
                m &= mathrax_options(ctx->clues(x, y - 1), ctx->marks(x + 1, y - 1), simple);
            if (y < o - 1 && x > 0)
                m &= mathrax_options(ctx->clues(x - 1, y), ctx->marks(x - 1, y + 1), simple);
            if (y > 0 && x > 0)
                m &= mathrax_options(ctx->clues(x - 1, y - 1), ctx->marks(x - 1, y - 1), simple);

            if (!m)
                return -1;

            if (diff <= DIFF_NORMAL && (m & (m - 1)))
                continue;

            for (int d = 1; d <= o; ++d) {
                if (cube(x, y, d) && !(m & bit_of(d))) {
                    cube(x, y, d) = false;
                    ++ret;
                }
            }
        }
    }
    return ret;
}

bool mathrax_valid(struct latin_solver *, void *) {
    return true;
}

int mathrax_solver_easy(struct latin_solver *solver, void *vctx) {
    return mathrax_solver_apply_options(solver, static_cast<SolverCtx *>(vctx), DIFF_EASY);
}

int mathrax_solver_normal(struct latin_solver *solver, void *vctx) {
    return mathrax_solver_apply_options(solver, static_cast<SolverCtx *>(vctx), DIFF_NORMAL);
}

int mathrax_solver_tricky(struct latin_solver *solver, void *vctx) {
    return mathrax_solver_apply_options(solver, static_cast<SolverCtx *>(vctx), DIFF_TRICKY);
}

const usersolver_t kMathraxSolvers[] = {
    mathrax_solver_easy, mathrax_solver_normal, mathrax_solver_tricky, nullptr, nullptr
};

int mathrax_solve(State &state, int maxdiff) {
    int o = state.o;
    auto ctx = std::make_unique<SolverCtx>(state);
    struct latin_solver solver{};

    latin_solver_alloc(&solver, state.grid.data(), o);
    int diff = latin_solver_main(&solver, maxdiff,
                                 DIFF_EASY, DIFF_NORMAL, DIFF_TRICKY,
                                 DIFF_TRICKY, DIFF_RECURSIVE,
                                 kMathraxSolvers, mathrax_valid, ctx.get(),
                                 clone_ctx, free_ctx);
    latin_solver_free(&solver);

    if (diff == DIFF_IMPOSSIBLE) return -1;
    if (diff == DIFF_UNFINISHED) return 0;
    if (diff == DIFF_AMBIGUOUS) return 2;
    return 1;
}

void mathrax_strip_grid_clues(State &state, int diff, Random rs) {
    int o2 = state.o * state.o;
    std::vector<int> spaces(static_cast<std::size_t>(o2));
    std::iota(spaces.begin(), spaces.end(), 0);
    rs.shuffle(std::span<int>(spaces));

    Grid2D<digit> saved(state.o, state.o, 0);
    for (int j : spaces) {
        if (state.grid[j] == 0) continue;
        saved = state.grid;
        state.grid[j] = 0;
        if (mathrax_solve(state, diff))
            saved[j] = 0;
        state.grid = saved;
    }
}

void mathrax_strip_math_clues(State &state, int diff, Random rs) {
    int co = state.o - 1;
    int cs = co * co;
    std::vector<int> spaces(static_cast<std::size_t>(cs));
    std::iota(spaces.begin(), spaces.end(), 0);
    rs.shuffle(std::span<int>(spaces));

    Grid2D<digit> saved = state.grid;
    for (int j : spaces) {
        clue_t temp = state.clues[j];
        if (temp == 0) continue;
        state.clues[j] = 0;
        if (!mathrax_solve(state, diff))
            state.clues[j] = temp;
        state.grid = saved;
    }
}

clue_t mathrax_candidate_clue(digit a1, digit b1, digit a2, digit b2, int options) {
    assert(a1 && b1 && a2 && b2);
    if (a1 < b1) std::swap(a1, b1);
    if (a2 < b2) std::swap(a2, b2);

    if ((options & OPTION_ADD) && (a1 + b1 == a2 + b2))
        return CLUE_ADD | set_clue_num(a1 + b1);
    if ((options & OPTION_SUB) && (a1 - b1 == a2 - b2 && a1 - b1 > 0))
        return CLUE_SUB | set_clue_num(a1 - b1);
    if ((options & OPTION_EQL) && (a1 == b1 && a2 == b2))
        return CLUE_SUB | set_clue_num(0);
    if ((options & OPTION_MUL) && (a1 * b1 == a2 * b2))
        return CLUE_MUL | set_clue_num(a1 * b1);
    if ((options & OPTION_DIV) && (a1 / b1 == a2 / b2 && a1 % b1 == 0 && a2 % b2 == 0 && a1 / b1 != 1))
        return CLUE_DIV | set_clue_num(a1 / b1);
    if ((options & OPTION_ODD) && (a1 & b1 & a2 & b2 & 1))
        return CLUE_ODD;
    if ((options & OPTION_ODD) && !((a1 | b1 | a2 | b2) & 1))
        return CLUE_EVN;

    return 0;
}

std::unique_ptr<State> load_game(const Params &params, std::string_view desc, const char **fail) {
    int o = params.o;
    int s = o * o;
    int co = o - 1;
    int cs = co * co;
    std::string dstr(desc);
    const char *p = dstr.c_str();

    auto ret = std::make_unique<State>(o);

    int pos = 0;
    while (*p && *p != ',') {
        char c = *p++;
        digit d = 0;
        if (pos >= s) {
            *fail = "Grid description is too long.";
            return nullptr;
        }
        if (c >= 'a' && c <= 'z')
            pos += (c - 'a') + 1;
        else if (c >= '1' && c <= '9')
            d = static_cast<digit>(c - '0');
        else {
            *fail = "Grid description contains invalid characters.";
            return nullptr;
        }

        if (d > 0 && d <= o) {
            ret->flags[pos] |= F_IMMUTABLE;
            ret->grid[pos] = d;
            ++pos;
        } else if (d > o) {
            *fail = "Grid clue is out of range.";
            return nullptr;
        }
    }

    if (pos > 0 && pos < s) {
        *fail = "Description is too short.";
        return nullptr;
    }

    if (*p == ',') {
        ++p;
        pos = 0;
        while (*p) {
            if (pos >= cs) {
                *fail = "Clue description is too long.";
                return nullptr;
            }
            char c = *p++;
            if (c >= 'a' && c <= 'z')
                pos += (c - 'a') + 1;
            if (c >= 'A' && c <= 'Z') {
                switch (c) {
                    case 'A': ret->clues[pos] = CLUE_ADD; break;
                    case 'S': ret->clues[pos] = CLUE_SUB; break;
                    case 'M': ret->clues[pos] = CLUE_MUL; break;
                    case 'D': ret->clues[pos] = CLUE_DIV; break;
                    case 'E': ret->clues[pos] = CLUE_EVN; break;
                    case 'O': ret->clues[pos] = CLUE_ODD; break;
                    default:
                        *fail = "Invalid clue in description.";
                        return nullptr;
                }
                int num = std::atoi(p);
                if (num > 99) {
                    *fail = "Number is too high in clue description.";
                    return nullptr;
                }
                ret->clues[pos++] |= set_clue_num(num);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
            }
        }

        if (pos > 0 && pos < cs) {
            *fail = "Clue description is too short.";
            return nullptr;
        }
    }

    return ret;
}

std::string mathrax_clue_label(const MathraxSymbols &symbols, clue_t clue) {
    switch (clue & CLUEMASK) {
        case CLUE_ADD:
            return std::to_string(clue_num(clue)) + "+";
        case CLUE_SUB:
            if (clue_num(clue))
                return std::to_string(clue_num(clue)) + symbols.minus_sign;
            return "=";
        case CLUE_MUL:
            return std::to_string(clue_num(clue)) + symbols.times_sign;
        case CLUE_DIV:
            return std::to_string(clue_num(clue)) + symbols.divide_sign;
        case CLUE_EVN:
            return "E";
        case CLUE_ODD:
            return "O";
        default:
            return {};
    }
}

void mathrax_draw_clue(Drawing dr, const DrawState &ds, clue_t clue, int x, int y, bool error) {
    if (!clue) return;
    int tilesize = ds.tilesize;
    std::string label = mathrax_clue_label(ds.symbols, clue);
    dr.circle(x, y, tilesize / 3,
              error ? COL_ERRORBG : COL_HIGHLIGHT,
              error ? COL_ERROR : COL_BORDER);
    dr.text(x, y, FONT_VARIABLE, tilesize / 3, ALIGN_HCENTRE | ALIGN_VCENTRE,
            COL_BORDER, label);
}

} // namespace

class MathraxGame final : public Game {
public:
    const char *name() const override { return "Mathrax"; }
    const char *winhelp_topic() const override { return "games.mathrax"; }
    const char *htmlhelp_topic() const override { return "mathrax"; }
    int preferred_tilesize() const override { return 40; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return false; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    bool wants_statusbar() const override { return false; }
    bool is_timed() const override { return false; }
    bool timing_state(const GameState &, GameUI *) const override { return true; }
    bool has_request_keys() const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(5, DIFF_EASY, OPTIONSMASK);
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<std::pair<int, int>, 9> kPresets = {{
            {5, DIFF_EASY}, {5, DIFF_NORMAL}, {5, DIFF_TRICKY},
            {6, DIFF_EASY}, {6, DIFF_NORMAL}, {6, DIFF_TRICKY},
            {7, DIFF_NORMAL}, {8, DIFF_NORMAL}, {9, DIFF_NORMAL},
        }};
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (auto [o, diff] : kPresets) {
            std::string title = std::to_string(o) + "x" + std::to_string(o) + " " + kDiffNames[diff];
            out.push_back({std::move(title), std::make_unique<Params>(o, diff, OPTIONSMASK)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string str(sv);
        const char *p = str.c_str();

        ret.options = 0;
        ret.o = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;

        if (*p == 'd') {
            ++p;
            ret.diff = DIFFCOUNT + 1;
            if (*p) {
                for (int i = 0; i < DIFFCOUNT; ++i) {
                    if (*p == kDiffChars[i])
                        ret.diff = i;
                }
                ++p;
            }
        }

        if (*p == 'A') { ret.options |= OPTION_ADD; ++p; }
        if (*p == 'S') { ret.options |= OPTION_SUB; ++p; }
        if (*p == 'M') { ret.options |= OPTION_MUL; ++p; }
        if (*p == 'D') { ret.options |= OPTION_DIV; ++p; }
        if (*p == 'E') { ret.options |= OPTION_EQL; ++p; }
        if (*p == 'O') { ret.options |= OPTION_ODD; ++p; }

        if (!ret.options)
            ret.options = OPTIONSMASK;
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.o);
        if (full) {
            ret.push_back('d');
            ret.push_back(kDiffChars[p.diff]);
            if (p.options != OPTIONSMASK) {
                if (p.options & OPTION_ADD) ret.push_back('A');
                if (p.options & OPTION_SUB) ret.push_back('S');
                if (p.options & OPTION_MUL) ret.push_back('M');
                if (p.options & OPTION_DIV) ret.push_back('D');
                if (p.options & OPTION_EQL) ret.push_back('E');
                if (p.options & OPTION_ODD) ret.push_back('O');
            }
        }
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Size", p.o),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
            ConfigField::boolean("Addition clues", (p.options & OPTION_ADD) != 0),
            ConfigField::boolean("Subtraction clues", (p.options & OPTION_SUB) != 0),
            ConfigField::boolean("Multiplication clues", (p.options & OPTION_MUL) != 0),
            ConfigField::boolean("Division clues", (p.options & OPTION_DIV) != 0),
            ConfigField::boolean("Equality clues", (p.options & OPTION_EQL) != 0),
            ConfigField::boolean("Even/odd clues", (p.options & OPTION_ODD) != 0),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        int opts = 0;
        if (cfg[2].bval) opts |= OPTION_ADD;
        if (cfg[3].bval) opts |= OPTION_SUB;
        if (cfg[4].bval) opts |= OPTION_MUL;
        if (cfg[5].bval) opts |= OPTION_DIV;
        if (cfg[6].bval) opts |= OPTION_EQL;
        if (cfg[7].bval) opts |= OPTION_ODD;
        return std::make_unique<Params>(std::atoi(cfg[0].sval.c_str()), cfg[1].selected, opts);
    }

    const char *validate_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.o < 3)
            return "Size must be at least 3";
        if (p.o > 9)
            return "Size must be no more than 9";
        if (p.diff < 0 || p.diff >= DIFFCOUNT)
            return "Unknown difficulty rating";
        if (full && !p.options)
            return "At least one clue type must be enabled";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int o = p.o, s = o * o, co = o - 1, cs = co * co;
        int options = p.options ? p.options : OPTIONSMASK;

        State state(o);
        {
            std::unique_ptr<digit, SFreeDeleter> gen(latin_generate(o, rs.raw()));
            std::copy_n(gen.get(), s, state.grid.data());
        }

        for (int y = 0; y < co; ++y) {
            for (int x = 0; x < co; ++x) {
                state.clues(x, y) = mathrax_candidate_clue(
                    state.grid(x, y),
                    state.grid(x + 1, y + 1),
                    state.grid(x, y + 1),
                    state.grid(x + 1, y),
                    options);
            }
        }

        mathrax_strip_grid_clues(state, p.diff, rs);
        mathrax_strip_math_clues(state, p.diff, rs);

        std::string ret;
        int run = 0;
        for (int i = 0; i < s; ++i) {
            if (state.grid[i] != 0) {
                if (run) {
                    ret.push_back(static_cast<char>('a' - 1 + run));
                    run = 0;
                }
                ret.push_back(static_cast<char>(state.grid[i] + '0'));
            } else {
                if (run == 26) {
                    ret.push_back(static_cast<char>('a' - 1 + run));
                    run = 0;
                }
                ++run;
            }
        }
        if (run)
            ret.push_back(static_cast<char>('a' - 1 + run));

        ret.push_back(',');
        run = 0;
        for (int i = 0; i < cs; ++i) {
            clue_t clue = state.clues[i];
            if (clue != 0) {
                if (run) {
                    ret.push_back(static_cast<char>('a' - 1 + run));
                    run = 0;
                }
                switch (clue & CLUEMASK) {
                    case CLUE_ADD: ret += "A" + std::to_string(clue_num(clue)); break;
                    case CLUE_SUB: ret += "S" + std::to_string(clue_num(clue)); break;
                    case CLUE_MUL: ret += "M" + std::to_string(clue_num(clue)); break;
                    case CLUE_DIV: ret += "D" + std::to_string(clue_num(clue)); break;
                    case CLUE_EVN: ret.push_back('E'); break;
                    case CLUE_ODD: ret.push_back('O'); break;
                    default:       ret.push_back('a'); break;
                }
            } else {
                if (run == 26) {
                    ret.push_back(static_cast<char>('a' - 1 + run));
                    run = 0;
                }
                ++run;
            }
        }
        if (run)
            ret.push_back(static_cast<char>('a' - 1 + run));

        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const char *fail = nullptr;
        load_game(static_cast<const Params &>(gp), desc, &fail);
        return fail;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const char *fail = nullptr;
        auto state = load_game(static_cast<const Params &>(gp), desc, &fail);
        if (!state)
            fatal("Load game failed: %s", fail);
        return state;
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *, const char **) const override {
        const auto &state = static_cast<const State &>(gs);
        State solved = state;
        mathrax_solve(solved, DIFF_RECURSIVE);

        int s = state.o * state.o;
        std::string ret;
        ret.reserve(static_cast<std::size_t>(s + 1));
        ret.push_back('S');
        for (int i = 0; i < s; ++i)
            ret.push_back(static_cast<char>('0' + solved.grid[i]));
        return ret;
    }

    std::vector<KeyLabel> request_keys(const GameParams &gp) const override {
        int n = static_cast<const Params &>(gp).o;
        std::vector<KeyLabel> keys;
        keys.reserve(static_cast<std::size_t>(n + 1));
        for (int i = 0; i < n; ++i)
            keys.push_back({std::nullopt, '1' + i});
        keys.push_back({std::nullopt, '\b'});
        return keys;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        return std::make_unique<UI>();
    }

    const char *current_key_label(const GameUI &gui, const GameState &, int button) const override {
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
        int o = state.o;
        int tilesize = ds.tilesize;

        int gx = (ox - (tilesize / 2)) / tilesize;
        int gy = (oy - (tilesize / 2)) / tilesize;
        int hx = ui.hx;
        int hy = ui.hy;

        button &= ~MOD_MASK;

        if (gx >= 0 && gx < o && gy >= 0 && gy < o) {
            if (button == LEFT_BUTTON) {
                if (hx != gx || hy != gy) {
                    ui.hx = gx;
                    ui.hy = gy;
                    ui.cpencil = false;
                    ui.cshow = true;
                } else if (!ui.cshow) {
                    ui.cpencil = false;
                    ui.cshow = true;
                } else if (!ui.cpencil && state.grid(gx, gy) == 0) {
                    ui.cpencil = true;
                } else {
                    ui.cshow = false;
                }

                if (state.flags(gx, gy) & F_IMMUTABLE)
                    ui.cshow = false;

                ui.ckey = false;
                return MoveResult::ui_update();
            } else if (button == RIGHT_BUTTON) {
                if (!ui.cshow || !ui.cpencil || hx != gx || hy != gy) {
                    ui.hx = gx;
                    ui.hy = gy;
                    ui.cpencil = true;
                    ui.cshow = true;
                } else {
                    ui.cshow = false;
                }

                if (state.grid(gx, gy) != 0)
                    ui.cshow = false;

                ui.ckey = false;
                return MoveResult::ui_update();
            }
        }

        if (IS_CURSOR_MOVE(button)) {
            move_cursor(button, &ui.hx, &ui.hy, o, o, false, nullptr);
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
            int c = (button >= '1' && button <= '9') ? (button - '0') : 0;

            if (c > o)
                return MoveResult::none();
            if (ui.cpencil && state.grid(hx, hy) != 0)
                return MoveResult::none();
            if (!ui.cpencil && state.grid(hx, hy) == c) {
                if (ui.ckey) return MoveResult::none();
                ui.cshow = false;
                return MoveResult::ui_update();
            }
            if (state.flags(hx, hy) & F_IMMUTABLE)
                return MoveResult::none();

            std::string move;
            move.push_back(ui.cpencil ? 'P' : 'R');
            move += std::to_string(hx) + "," + std::to_string(hy) + ",";
            move.push_back(c != 0 ? static_cast<char>('0' + c) : '-');

            if (!ui.ckey && !ui.cpencil)
                ui.cshow = false;

            return MoveResult::move(std::move(move));
        }

        if (button == 'M' || button == 'm') {
            marks_t full_marks = (1u << o) - 1u;
            for (int i = 0; i < o * o; ++i) {
                if (state.grid[i] == 0 && state.marks[i] != full_marks)
                    return MoveResult::move("M");
            }
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &oldstate = static_cast<const State &>(gs);
        int o = oldstate.o;
        if (move.empty())
            return nullptr;

        std::string mstr(move);
        int x = 0, y = 0;
        char c = 0;

        if ((mstr[0] == 'P' || mstr[0] == 'R') &&
            std::sscanf(mstr.c_str() + 1, "%d,%d,%c", &x, &y, &c) == 3 &&
            x >= 0 && x < o && y >= 0 && y < o &&
            ((c >= '1' && c <= '9') || c == '-')) {
            if (oldstate.flags(x, y) & F_IMMUTABLE)
                return nullptr;

            auto state = std::make_unique<State>(oldstate);
            if (mstr[0] == 'R') {
                state->grid(x, y) = (c == '-') ? 0 : static_cast<digit>(c - '0');
            } else {
                if (c == '-')
                    state->marks(x, y) = 0;
                else
                    state->marks(x, y) ^= (1u << (c - '1'));
            }

            if (mathrax_validate_game(*state, false) == STATUS_COMPLETE)
                state->completed = true;
            return state;
        }

        if (mstr[0] == 'S') {
            auto state = std::make_unique<State>(oldstate);
            const char *p = mstr.c_str() + 1;
            int i = 0;
            while (*p && i < o * o) {
                if (!(state->flags[i] & F_IMMUTABLE)) {
                    state->grid[i] = (*p >= '1' && *p <= '9') ? static_cast<digit>(*p - '0') : 0;
                }
                ++p;
                ++i;
            }
            state->completed = (mathrax_validate_game(*state, false) == STATUS_COMPLETE);
            state->cheated = state->completed;
            return state;
        }

        if (mstr[0] == 'M') {
            auto state = std::make_unique<State>(oldstate);
            marks_t full_marks = (1u << o) - 1u;
            for (int i = 0; i < o * o; ++i) {
                if (state->grid[i] == 0)
                    state->marks[i] = full_marks;
            }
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
            *x = static_cast<int>((ui.hx + 0.5) * ds.tilesize);
            *y = static_cast<int>((ui.hy + 0.5) * ds.tilesize);
            *w = *h = ds.tilesize;
        }
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        int o = static_cast<const Params &>(gp).o;
        x = y = (o + 1) * tilesize;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        ds.tilesize = tilesize;
        ds.redraw = true;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);
        ret[COL_BORDER]  = {0.0f, 0.0f, 0.0f};
        ret[COL_GUESS]   = {0.0f, 0.5f, 0.0f};
        ret[COL_PENCIL]  = {0.0f, 0.5f, 0.5f};
        ret[COL_ERROR]   = {1.0f, 0.0f, 0.0f};
        ret[COL_ERRORBG] = {1.0f, 0.85f * ret[COL_BACKGROUND].g, 0.85f * ret[COL_BACKGROUND].b};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing dr, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->tilesize = 0;
        ds->redraw = true;
        ds->flags.resize(state.o, state.o, ~0u);
        ds->marks.resize(state.o, state.o, ~marks_t{0});
        ds->grid.resize(state.o, state.o, static_cast<digit>(~0));
        ds->symbols = load_symbols(dr);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto *ui = static_cast<const UI *>(gui);
        int o = state.o;
        int tilesize = ds.tilesize;
        int flash = (flashtime > 0.0f) ? (static_cast<int>(flashtime / kFlashFrame) % 3) : -1;

        if (ds.redraw) {
            dr.rect(0, 0, (o + 1) * tilesize, (o + 1) * tilesize, COL_BACKGROUND);
            dr.rect(tilesize / 2, tilesize / 2 - 1, o * tilesize + 1, o * tilesize + 1, COL_BORDER);
            dr.update(0, 0, (o + 1) * tilesize, (o + 1) * tilesize);
        }

        for (int y = 0; y < o; ++y) {
            for (int x = 0; x < o; ++x) {
                int tx = x * tilesize + tilesize / 2;
                int ty = y * tilesize + tilesize / 2;
                unsigned int fs = state.flags(x, y);

                if (flashtime > 0.0f && (x + y) % 3 == flash)
                    fs |= FD_FLASH;
                if (flashtime == 0.0f && ui && ui->cshow && ui->hx == x && ui->hy == y)
                    fs |= ui->cpencil ? FD_PENCIL : FD_CURSOR;

                if (state.marks(x, y) == ds.marks(x, y) &&
                    state.grid(x, y) == ds.grid(x, y) &&
                    fs == ds.flags(x, y))
                    continue;

                ds.marks(x, y) = state.marks(x, y);
                ds.grid(x, y) = state.grid(x, y);
                ds.flags(x, y) = fs;

                auto clip_guard = dr.scoped_clip(tx, ty, tilesize, tilesize);
                dr.update(tx, ty, tilesize, tilesize);
                dr.rect(tx, ty, tilesize, tilesize,
                        (fs & (FD_FLASH | FD_CURSOR)) ? COL_LOWLIGHT : COL_BACKGROUND);

                if (fs & FD_PENCIL) {
                    std::array<int, 6> coords = {
                        tx, ty,
                        tx + tilesize / 2, ty,
                        tx, ty + tilesize / 2
                    };
                    dr.polygon(coords, COL_LOWLIGHT, COL_LOWLIGHT);
                }

                std::array<int, 8> sqc = {
                    tx, ty - 1,
                    tx + tilesize, ty - 1,
                    tx + tilesize, ty + tilesize - 1,
                    tx, ty + tilesize - 1
                };
                dr.polygon(sqc, -1, COL_BORDER);

                if (state.grid(x, y)) {
                    char buf[2] = { static_cast<char>(state.grid(x, y) + '0'), '\0' };
                    int col = (fs & F_IMMUTABLE) ? COL_BORDER :
                              (fs & FE_COUNT)    ? COL_ERROR  : COL_GUESS;
                    dr.text(tx + tilesize / 2, ty + tilesize / 2,
                            FONT_VARIABLE, tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE,
                            col, buf);
                } else if (state.marks(x, y)) {
                    int nhints = 0;
                    for (int i = 0; i < 9; ++i)
                        if (state.marks(x, y) & (1u << i)) ++nhints;

                    int hw = 1;
                    while (hw * hw < nhints) ++hw;
                    if (hw < 3) hw = 3;
                    int hh = (nhints + hw - 1) / hw;
                    if (hh < 2) hh = 2;
                    int hmax = std::max(hw, hh);
                    int fontsz = tilesize / (hmax * (11 - hmax) / 8);

                    for (int i = 0, j = 0; i < 9; ++i) {
                        if (state.marks(x, y) & (1u << i)) {
                            int px = j % hw, py = j / hw;
                            char buf[2] = { static_cast<char>(i + '1'), '\0' };
                            dr.text(tx + (4 * px + 3) * tilesize / (4 * hw + 2),
                                    ty + (4 * py + 3) * tilesize / (4 * hh + 2),
                                    FONT_VARIABLE, fontsz,
                                    ALIGN_VCENTRE | ALIGN_HCENTRE, COL_PENCIL, buf);
                            ++j;
                        }
                    }
                }

                if (y < o - 1 && x < o - 1 && state.clues(x, y))
                    mathrax_draw_clue(dr, ds, state.clues(x, y), tx + tilesize, ty + tilesize, (fs & FE_BOTRIGHT) != 0);
                if (y > 0 && x < o - 1 && state.clues(x, y - 1))
                    mathrax_draw_clue(dr, ds, state.clues(x, y - 1), tx + tilesize, ty, (fs & FE_TOPRIGHT) != 0);
                if (y < o - 1 && x > 0 && state.clues(x - 1, y))
                    mathrax_draw_clue(dr, ds, state.clues(x - 1, y), tx, ty + tilesize, (fs & FE_BOTLEFT) != 0);
                if (y > 0 && x > 0 && state.clues(x - 1, y - 1))
                    mathrax_draw_clue(dr, ds, state.clues(x - 1, y - 1), tx, ty, (fs & FE_TOPLEFT) != 0);
            }
        }

        ds.redraw = false;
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
        compute_size(gp, kPrintSquareSize, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int o = state.o;
        int ink = print_mono_colour(dr.raw(), 0);
        int paper = print_grey_colour(dr.raw(), 1.0f);
        MathraxSymbols symbols = load_symbols(dr);

        for (int x = 0; x <= o; ++x)
            for (int y = 0; y < o; ++y)
                dr.line(static_cast<int>((x + 0.5) * tilesize),
                        static_cast<int>((y + 0.5) * tilesize),
                        static_cast<int>((x + 0.5) * tilesize),
                        static_cast<int>((y + 1.5) * tilesize), ink);

        for (int x = 0; x < o; ++x)
            for (int y = 0; y <= o; ++y)
                dr.line(static_cast<int>((x + 0.5) * tilesize),
                        static_cast<int>((y + 0.5) * tilesize),
                        static_cast<int>((x + 1.5) * tilesize),
                        static_cast<int>((y + 0.5) * tilesize), ink);

        for (int x = 0; x < o - 1; ++x) {
            for (int y = 0; y < o - 1; ++y) {
                if (state.clues(x, y)) {
                    int tx = static_cast<int>(x * tilesize + tilesize * 1.5);
                    int ty = static_cast<int>(y * tilesize + tilesize * 1.5);
                    std::string label = mathrax_clue_label(symbols, state.clues(x, y));
                    dr.circle(tx, ty, tilesize / 3, paper, ink);
                    dr.text(tx, ty, FONT_VARIABLE, tilesize / 3,
                            ALIGN_HCENTRE | ALIGN_VCENTRE, ink, label);
                }
            }
        }

        for (int x = 0; x < o; ++x) {
            for (int y = 0; y < o; ++y) {
                if (!state.grid(x, y)) continue;
                char buf[2] = { static_cast<char>(state.grid(x, y) + '0'), '\0' };
                dr.text((x + 1) * tilesize, (y + 1) * tilesize,
                        FONT_VARIABLE, tilesize / 2,
                        ALIGN_VCENTRE | ALIGN_HCENTRE, ink, buf);
            }
        }
    }
};

} // namespace puzzles::mathrax_game

PUZZLES_REGISTER_GAME(mathrax, puzzles::mathrax_game::MathraxGame)
