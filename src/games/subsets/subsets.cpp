/*
 * subsets.cpp: Implementation of Subsets puzzles.
 * (C) 2025 Lennard Sprong
 * Created for Simon Tatham's Portable Puzzle Collection
 * See LICENCE for licence details
 *
 * Objective: Place every given set into the grid exactly once.
 * - A horseshoe symbol points from a superset to a subset.
 * - All possible horseshoe symbols are given.
 *
 * This puzzle type was invented by Inaba Naoki.
 */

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
#include <cstdarg>
#include <ctime>
#endif

namespace puzzles::subsets_game {

#ifdef STANDALONE_SOLVER
bool solver_verbose = false;

void solver_printf(const char *fmt, ...) {
    if (!solver_verbose)
        return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    std::printf("%s", buf);
}
#else
#define solver_printf(...) ((void)0)
#endif

enum Colour {
    COL_OUTERBG,
    COL_INNERBG,
    COL_GRID,
    COL_HIGHLIGHT,
    COL_LOWLIGHT,

    COL_FIXED,
    COL_GUESS,
    COL_ERROR,

    COL_CURSOR,
    NCOLOURS
};

constexpr unsigned int all_bits(int n) noexcept {
    return (1u << n) - 1u;
}

constexpr unsigned int F_ADJ_UP    = 1u;
constexpr unsigned int F_ADJ_RIGHT = 2u;
constexpr unsigned int F_ADJ_DOWN  = 4u;
constexpr unsigned int F_ADJ_LEFT  = 8u;

struct AdjDir {
    unsigned int f, fo;
    int dx, dy;
    char c, enc;
};

constexpr std::array<AdjDir, 4> kAdjThan = {{
    {F_ADJ_UP,    F_ADJ_DOWN,  0, -1, '^', 'U'},
    {F_ADJ_RIGHT, F_ADJ_LEFT,  1,  0, '>', 'R'},
    {F_ADJ_DOWN,  F_ADJ_UP,    0,  1, 'v', 'D'},
    {F_ADJ_LEFT,  F_ADJ_RIGHT, -1, 0, '<', 'L'},
}};

/* TODO: When other sizes are supported, read n instead of returning a constant */
constexpr int cell_width(int) noexcept { return 2; }
constexpr int cell_height(int) noexcept { return 2; }

constexpr int kPreferredTileSize = 36;
constexpr float kFlashFrame = 0.12f;
constexpr float kFlashTime = kFlashFrame * 5.0f;

enum ValidateStatus {
    STATUS_COMPLETE,
    STATUS_UNFINISHED,
    STATUS_INVALID
};

struct Params : Cloneable<Params, GameParams> {
    int w = 4;
    int h = 4;
    int n = 4;

    Params() = default;
    Params(int w_, int h_, int n_) : w(w_), h(h_), n(n_) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int n = 0;

    Grid2D<unsigned int> clues;
    Grid2D<unsigned int> immutable;
    Grid2D<unsigned int> known;
    Grid2D<unsigned int> mask;

    bool completed = false;
    bool cheated = false;
};

struct UI : GameUI {
    bool cshow = false;
    int cx = 0;
    int cy = 0;
};

struct DrawState : GameDrawState {
    int tilesize = 0;

    std::vector<unsigned int> flags;
    std::vector<unsigned int> oldflags;
    std::vector<int> counts;
    std::vector<int> oldcounts;
    bool oldflash = false;

    std::vector<unsigned int> oldknown;
    std::vector<unsigned int> oldmask;

    bool started = false;

    /* Blitter for the background of the keyboard cursor */
    ::drawing *dr = nullptr;
    ::blitter *bl = nullptr;
    bool bl_on = false;
    int blx = -1;
    int bly = -1;
    int blr = -1;
    int bls = -1;

    ~DrawState() override {
        if (bl)
            blitter_free(dr, bl);
    }

    int from_coord(int x) const noexcept {
        return (x - (tilesize / 2)) / tilesize;
    }
};

namespace {

std::unique_ptr<State> blank_game(const Params &p) {
    auto st = std::make_unique<State>();
    st->w = p.w;
    st->h = p.h;
    st->n = p.n;
    st->clues.resize(p.w, p.h, 0u);
    st->immutable.resize(p.w, p.h, 0u);
    st->known.resize(p.w, p.h, 0u);
    st->mask.resize(p.w, p.h, all_bits(p.n));
    return st;
}

const char *attempt_load_game(State &state, std::string_view desc) {
    int w = state.w, h = state.h, n = state.n;
    int area = w * h;
    int i = 0;
    std::size_t pos = 0;

    while (pos < desc.size()) {
        if (i >= area)
            return "Too much data to fill grid";

        if (desc[pos] >= '0' && desc[pos] <= '9') {
            unsigned int num = 0;
            while (pos < desc.size() && desc[pos] >= '0' && desc[pos] <= '9') {
                num = num * 10u + static_cast<unsigned int>(desc[pos] - '0');
                ++pos;
            }
            if (num > all_bits(n))
                return "Out-of-range number in game description";

            state.known[i] = num;
            state.mask[i] = num;
            state.immutable[i] = all_bits(n);
        } else if (desc[pos] == '_') {
            ++pos;
        } else {
            return "Expecting number in game description";
        }

        while (pos < desc.size() &&
               (desc[pos] == 'U' || desc[pos] == 'R' || desc[pos] == 'D' || desc[pos] == 'L')) {
            switch (desc[pos]) {
                case 'U': state.clues[i] |= F_ADJ_UP; break;
                case 'R': state.clues[i] |= F_ADJ_RIGHT; break;
                case 'D': state.clues[i] |= F_ADJ_DOWN; break;
                case 'L': state.clues[i] |= F_ADJ_LEFT; break;
                default: return "Expecting flag URDL in game description";
            }
            ++pos;
        }
        ++i;
        if (i < area && (pos >= desc.size() || desc[pos] != ','))
            return "Missing separator";
        if (pos < desc.size() && desc[pos] == ',')
            ++pos;
    }
    if (i < area)
        return "Not enough data to fill grid";

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            for (const auto &adj : kAdjThan) {
                if (state.clues(x, y) & adj.f) {
                    int nx = x + adj.dx;
                    int ny = y + adj.dy;
                    if (!state.clues.in_bounds(nx, ny))
                        return "Flags go off grid";
                    if (state.clues(nx, ny) & adj.fo)
                        return "Flags contradicting each other";
                }
            }
        }
    }

    return nullptr;
}

std::unique_ptr<State> load_game(const Params &params, std::string_view desc,
                                 const char **failure) {
    auto state = blank_game(params);
    if (const char *result = attempt_load_game(*state, desc)) {
        if (failure)
            *failure = result;
        return nullptr;
    }
    return state;
}

ValidateStatus subsets_validate(const State &state,
                                std::vector<unsigned int> *flags,
                                std::vector<int> *counts_in) {
    int w = state.w;
    int h = state.h;
    int area = w * h;
    bool hascounts = (counts_in != nullptr);

    ValidateStatus ret = STATUS_COMPLETE;

    for (int i = 0; i < area; ++i) {
        if (state.known[i] != state.mask[i]) {
            if (!flags && !hascounts)
                return STATUS_UNFINISHED;
            ret = STATUS_UNFINISHED;
        }
    }

    if (flags)
        flags->assign(static_cast<std::size_t>(area), 0u);

    std::vector<int> local_counts;
    std::vector<int> &counts = hascounts ? *counts_in : local_counts;
    counts.assign(static_cast<std::size_t>(area), 0);

    /* Validate counts */
    for (int i = 0; i < area; ++i) {
        if (state.known[i] == state.mask[i]) {
            counts[state.known[i]]++;
            if (counts[state.known[i]] > 1)
                ret = STATUS_INVALID;
            if (!flags && ret == STATUS_INVALID)
                break;
        }
    }

    /* Validate arrows */
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (ret == STATUS_INVALID && !flags)
                break;

            int i = y * w + x;
            if (state.known[i] != state.mask[i])
                continue;

            for (const auto &adj : kAdjThan) {
                int x2 = x + adj.dx;
                int y2 = y + adj.dy;
                if (x2 < 0 || x2 >= w || y2 < 0 || y2 >= h)
                    continue;

                int i2 = y2 * w + x2;
                if (state.known[i2] != state.mask[i2])
                    continue;

                /* Validate disjoint pairs only once */
                if (!(state.clues[i] & adj.f) && (x2 < x || y2 < y))
                    continue;

                unsigned int intersect = state.known[i] & state.known[i2];

                if (state.clues[i] & adj.f) {
                    if (intersect != state.known[i2]) {
                        ret = STATUS_INVALID;
                        if (flags)
                            (*flags)[static_cast<std::size_t>(i)] |= adj.f;
                    }
                } else if (!(state.clues[i2] & adj.fo)) {
                    if (intersect == state.known[i2] || intersect == state.known[i]) {
                        ret = STATUS_INVALID;
                        if (flags)
                            (*flags)[static_cast<std::size_t>(i)] |= adj.f;
                    }
                }
            }
        }
    }

    return ret;
}

/* ****** *
 * Solver *
 * ****** */

void subsets_sync_cube(const State &state, std::vector<bool> &cube) {
    const int s = state.w * state.h;
    const int n2 = 1 << state.n;

    for (int i = 0; i < s; ++i) {
        for (int nj = 0; nj < n2; ++nj) {
            if (!cube[static_cast<std::size_t>(i * n2 + nj)])
                continue;

            unsigned int u = static_cast<unsigned int>(nj);
            if ((state.mask[i] & u) != u) {
                solver_printf("\x1B[0;36mRemoving possibility %d from space %d due to missing mask\x1B[0m\n", nj, i);
                cube[static_cast<std::size_t>(i * n2 + nj)] = false;
            }
            if ((state.known[i] & u) != state.known[i]) {
                solver_printf("\x1B[0;36mRemoving possibility %d from space %d due to confirmed bits\x1B[0m\n", nj, i);
                cube[static_cast<std::size_t>(i * n2 + nj)] = false;
            }
        }
    }
}

void subsets_cube_single_count(const State &state, const std::vector<int> &counts,
                               std::vector<bool> &cube) {
    const int s = state.w * state.h;
    const int n2 = 1 << state.n;

    for (int ni = 0; ni < n2; ++ni) {
        if (counts[static_cast<std::size_t>(ni)] != 1)
            continue;

        for (int j = 0; j < s; ++j) {
            if (state.mask[j] == state.known[j])
                continue;
            if (!cube[static_cast<std::size_t>(j * n2 + ni)])
                continue;

            solver_printf("\x1B[0;36mRemoving possibility %d from space %d due to being located elsewhere\x1B[0m\n", ni, j);
            cube[static_cast<std::size_t>(j * n2 + ni)] = false;
        }
    }
}

int subsets_solve_apply_arrows(State &state) {
    const int w = state.w, h = state.h;
    int ret = 0;

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i1 = y * w + x;
            for (const auto &adj : kAdjThan) {
                if (!(state.clues[i1] & adj.f))
                    continue;
                int i2 = i1 + (adj.dy * w) + adj.dx;

                unsigned int prev = state.known[i1];
                state.known[i1] |= state.known[i2];
                if (prev != state.known[i1]) {
                    solver_printf("\x1B[0;33mArrow pointing to %d confirms bits at %d\x1B[0m\n", i2, i1);
                    ++ret;
                }

                prev = state.mask[i2];
                state.mask[i2] &= state.mask[i1];
                if (prev != state.mask[i2]) {
                    solver_printf("\x1B[0;33mArrow pointing from %d removes bits at %d\x1B[0m\n", i1, i2);
                    ++ret;
                }
            }
        }
    }

    return ret;
}

int subsets_solve_single_position(State &state, const std::vector<int> &counts,
                                  const std::vector<bool> &cube) {
    const int s = state.w * state.h;
    const int n2 = 1 << state.n;
    int ret = 0;

    for (int nj = 0; nj < n2; ++nj) {
        if (counts[static_cast<std::size_t>(nj)] != 0)
            continue;

        int found = -1;
        for (int i = 0; i < s && found != -2; ++i) {
            if (!cube[static_cast<std::size_t>(i * n2 + nj)])
                continue;
            found = (found == -1) ? i : -2;
        }

        if (found < 0)
            continue;

        solver_printf("\x1B[0;33mSpace %d must be %d\x1B[0m\n", found, nj);
        state.known[found] = static_cast<unsigned int>(nj);
        state.mask[found] = static_cast<unsigned int>(nj);
        ++ret;
    }
    return ret;
}

int subsets_bits_from_cube(State &state, const std::vector<bool> &cube) {
    const int s = state.w * state.h;
    const int n2 = 1 << state.n;
    int ret = 0;

    for (int i = 0; i < s; ++i) {
        unsigned int newmask = 0u;
        unsigned int newknown = ~0u;

        for (int nj = 0; nj < n2; ++nj) {
            if (cube[static_cast<std::size_t>(i * n2 + nj)]) {
                unsigned int u = static_cast<unsigned int>(nj);
                newmask |= u;
                newknown &= u;
            }
        }

        unsigned int prev = state.known[i];
        state.known[i] |= newknown;
        if (prev != state.known[i]) {
            solver_printf("\x1B[0;33mPossibilities at %d confirms bits\x1B[0m\n", i);
            ++ret;
        }

        prev = state.mask[i];
        state.mask[i] &= newmask;
        if (prev != state.mask[i]) {
            solver_printf("\x1B[0;33mPossibilities at %d removes bits\x1B[0m\n", i);
            ++ret;
        }
    }
    return ret;
}

int subsets_solve_apply_arrows_advanced(const State &state, std::vector<bool> &cube) {
    const int w = state.w, h = state.h, n2 = 1 << state.n;
    int ret = 0;

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i1 = y * w + x;
            for (const auto &adj : kAdjThan) {
                if (!(state.clues[i1] & adj.f))
                    continue;
                int i2 = i1 + (adj.dy * w) + adj.dx;

                /* Remove options that don't contain the smaller set */
                for (int super = 0; super < n2; ++super) {
                    if (!cube[static_cast<std::size_t>(i1 * n2 + super)])
                        continue;
                    bool found = false;
                    for (int sub = 0; sub < super && !found; ++sub) {
                        if ((super & sub) != sub || !cube[static_cast<std::size_t>(i2 * n2 + sub)])
                            continue;
                        found = true;
                    }

                    if (!found) {
                        solver_printf("\x1B[0;36mRemoving possibility %d from space %d due to not fitting subset at %d\x1B[0m\n", super, i1, i2);
                        cube[static_cast<std::size_t>(i1 * n2 + super)] = false;
                        ++ret;
                    }
                }
            }
        }
    }

    return ret;
}

int subsets_disjoint(const State &state, std::vector<bool> &cube) {
    const int w = state.w, h = state.h, n2 = 1 << state.n;
    int ret = 0;

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i1 = y * w + x;
            for (const auto &adj : kAdjThan) {
                if (state.clues[i1] & adj.f)
                    continue;

                int x2 = x + adj.dx;
                int y2 = y + adj.dy;
                if (x2 < 0 || x2 >= w || y2 < 0 || y2 >= h)
                    continue;

                int i2 = i1 + (adj.dy * w) + adj.dx;
                if (state.clues[i2] & adj.fo)
                    continue;

                if (state.known[i1] != state.mask[i1]) {
                    /* Remove the minimum and maximum sets */
                    if (cube[static_cast<std::size_t>(i1 * n2)] ||
                        cube[static_cast<std::size_t>(i1 * n2 + (n2 - 1))]) {
                        solver_printf("\x1B[0;33m%d is disjoint from %d, removing possibilities 0 and %d\x1B[0m\n", i1, i2, n2 - 1);
                        cube[static_cast<std::size_t>(i1 * n2)] = false;
                        cube[static_cast<std::size_t>(i1 * n2 + (n2 - 1))] = false;
                        ++ret;
                    }
                } else if (state.known[i2] != state.mask[i2]) {
                    /* Rule out every set in i2 that is not disjoint with the set at i1 */
                    for (int opt = 0; opt < n2; ++opt) {
                        if (!cube[static_cast<std::size_t>(i2 * n2 + opt)])
                            continue;

                        unsigned int uopt = static_cast<unsigned int>(opt);
                        if ((state.known[i1] & uopt) != uopt &&
                            (state.known[i1] & uopt) != state.known[i1])
                            continue;

                        solver_printf("\x1B[0;33mRemoving possibility %d from %d because it overlaps the set at %d \x1B[0m\n", opt, i2, i1);
                        cube[static_cast<std::size_t>(i2 * n2 + opt)] = false;
                        ++ret;
                    }
                }
            }
        }
    }

    return ret;
}

ValidateStatus subsets_solve_game(State &state) {
    const int s = state.w * state.h;
    const int n = state.n;
    const int n2 = 1 << n;
    std::vector<int> counts(static_cast<std::size_t>(s), 0);
    std::vector<bool> cube(static_cast<std::size_t>(s * n2), true);

    for (int i = 0; i < s; ++i) {
        if (state.immutable[i])
            continue;
        state.known[i] = 0u;
        state.mask[i] = all_bits(n);
    }

    ValidateStatus ret = STATUS_UNFINISHED;
    while ((ret = subsets_validate(state, nullptr, &counts)) == STATUS_UNFINISHED) {
        subsets_sync_cube(state, cube);
        subsets_cube_single_count(state, counts, cube);

        if (subsets_solve_apply_arrows(state))
            continue;
        if (subsets_disjoint(state, cube))
            continue;
        if (subsets_bits_from_cube(state, cube))
            continue;
        if (subsets_solve_single_position(state, counts, cube))
            continue;
        if (subsets_solve_apply_arrows_advanced(state, cube))
            continue;

        break;
    }

    return ret;
}

} // namespace

class SubsetsGame final : public Game {
public:
    const char *name() const override { return "Subsets"; }
    const char *winhelp_topic() const override { return "games.subsets"; }
    const char *htmlhelp_topic() const override { return "subsets"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(4, 4, 4);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.push_back({"4x4 Size 4", default_params()});
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();
        params.w = params.h = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;

        if (*p == 'x') {
            ++p;
            params.h = std::atoi(p);
        }
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;

        if (*p == 'n') {
            ++p;
            params.n = std::atoi(p);
        }
    }

    std::string encode_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        return std::to_string(p.w) + "x" + std::to_string(p.h) + "n" + std::to_string(p.n);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w != 4 || p.h != 4 || p.n != 4)
            return "Currently only 4x4 puzzles are supported";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto state = blank_game(p);
        const int n = state->n, n2 = 1 << n, w = state->w, h = state->h;
        const int area = w * h;
        std::vector<int> spaces(static_cast<std::size_t>(area));

        for (int i = 0; i < n2; ++i) {
            state->known[i] = static_cast<unsigned int>(i);
            state->immutable[i] = 1u;
        }
        for (int i = 0; i < area; ++i)
            spaces[static_cast<std::size_t>(i)] = i;

        rs.shuffle(std::span<unsigned int>(state->known.data(), static_cast<std::size_t>(n2)));
        for (int i = 0; i < n2; ++i)
            state->mask[i] = state->known[i];

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int i = y * w + x;
                for (const auto &adj : kAdjThan) {
                    int x2 = x + adj.dx;
                    int y2 = y + adj.dy;
                    if (x2 < 0 || x2 >= w || y2 < 0 || y2 >= h)
                        continue;

                    int i2 = i + (adj.dy * w) + adj.dx;
                    if ((state->known[i] & state->known[i2]) == state->known[i2])
                        state->clues[i] |= adj.f;
                }
            }
        }

        rs.shuffle(std::span<int>(spaces));
        for (int i2 = 0; i2 < area; ++i2) {
            int i = spaces[static_cast<std::size_t>(i2)];
            state->immutable[i] = 0u;

            State solved = *state;
            if (subsets_solve_game(solved) != STATUS_COMPLETE)
                state->immutable[i] = 1u;
        }

        std::string ret;
        ret.reserve(static_cast<std::size_t>(area * 6));
        for (int i = 0; i < area; ++i) {
            if (i > 0)
                ret.push_back(',');
            if (state->immutable[i])
                ret += std::to_string(state->known[i]);
            else
                ret.push_back('_');

            for (const auto &adj : kAdjThan) {
                if (state->clues[i] & adj.f)
                    ret.push_back(adj.enc);
            }
        }
        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        const char *failure = nullptr;
        auto dummy = load_game(p, desc, &failure);
        if (dummy)
            assert(!failure);
        else
            assert(failure);
        return failure;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto state = load_game(p, desc, nullptr);
        if (!state) {
            assert(!"Unable to load validated game.");
            return nullptr;
        }
        return state;
    }

    std::optional<std::string> solve(const GameState &orig, const GameState &,
                                     const char *, const char **error) const override {
        State solved = static_cast<const State &>(orig);
        ValidateStatus result = subsets_solve_game(solved);

        if (result == STATUS_INVALID) {
            if (error) *error = "Puzzle is invalid.";
            return std::nullopt;
        }

        int s = solved.w * solved.h;
        std::string ret;
        ret.reserve(static_cast<std::size_t>(s * 6 + 1));
        ret.push_back('S');
        for (int i = 0; i < s; ++i) {
            if (i > 0) ret.push_back(',');
            ret += std::to_string(solved.known[i]);
            ret.push_back(',');
            ret += std::to_string(solved.mask[i]);
        }
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.w;
        int h = state.h;
        int n = state.n;
        int cw = cell_width(n);
        int ch = cell_height(n);

        std::string ret;
        ret.reserve(static_cast<std::size_t>((w * (cw + 1)) * (((ch + 1) * h) - 1)));

        for (int y = 0; y < h; ++y) {
            for (int cy = 0; cy < ch; ++cy) {
                for (int x = 0; x < w; ++x) {
                    for (int cx = 0; cx < cw; ++cx) {
                        int cn = cy * cw + cx;
                        if (cn >= n)
                            ret.push_back(' ');
                        else if (state.known(x, y) & (1u << cn))
                            ret.push_back(static_cast<char>('A' + cn));
                        else if (!(state.mask(x, y) & (1u << cn)))
                            ret.push_back('.');
                        else
                            ret.push_back('?');
                    }
                    if (x < w - 1) {
                        char c = (cy != 0) ? ' '
                                 : (state.clues(x, y) & F_ADJ_RIGHT)     ? '>'
                                 : (state.clues(x + 1, y) & F_ADJ_LEFT)  ? '<'
                                                                         : ' ';
                        ret.push_back(c);
                    }
                }
                ret.push_back('\n');
            }
            if (y < h - 1) {
                for (int x = 0; x < w; ++x) {
                    char c = (state.clues(x, y) & F_ADJ_DOWN)     ? 'v'
                           : (state.clues(x, y + 1) & F_ADJ_UP)   ? '^'
                                                                  : ' ';
                    ret.push_back(c);
                    for (int cx = 1; cx < cw; ++cx)
                        ret.push_back(' ');
                    if (x < w - 1)
                        ret.push_back(' ');
                }
                ret.push_back('\n');
            }
        }
        return ret;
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
        int w = state.w, h = state.h, n = state.n;
        int cw = cell_width(n);
        int ch = cell_height(n);
        int tilesize = ds.tilesize;

        if (IS_CURSOR_MOVE(button)) {
            char *ret = nullptr;
            do {
                char *result = move_cursor(button, &ui.cx, &ui.cy,
                                           w * (cw + 1) - 1, h * (ch + 1) - 1,
                                           false, &ui.cshow);
                if (!ret)
                    ret = result;
            } while (ui.cx % (cw + 1) == cw || ui.cy % (ch + 1) == ch);

            if (ret == MOVE_UI_UPDATE) return MoveResult::ui_update();
            if (ret == MOVE_NO_EFFECT) return MoveResult::no_effect();
            if (ret == MOVE_UNUSED)    return MoveResult::unused();
            return MoveResult::none();
        }

        int gx = 0, gy = 0;
        if ((IS_CURSOR_SELECT(button) || button == '\b') && ui.cshow) {
            gx = ui.cx;
            gy = ui.cy;
        } else if (!IS_MOUSE_DOWN(button) || ox < tilesize / 2 || oy < tilesize / 2) {
            return MoveResult::none();
        } else {
            gx = ds.from_coord(ox);
            gy = ds.from_coord(oy);
        }

        int cellx = gx / (cw + 1);
        int celly = gy / (ch + 1);
        int numx = gx % (cw + 1);
        int numy = gy % (ch + 1);

        if (cellx >= state.w || celly >= state.h)
            return MoveResult::none();
        if (numx >= cw || numy >= ch)
            return MoveResult::none();

        int pos = celly * state.w + cellx;
        int num = numy * cw + numx;

        if (state.immutable[pos] & (1u << num))
            return MoveResult::no_effect();

        char oldtype = (state.known[pos] & (1u << num)) ? 'K'
                     : (state.mask[pos] & (1u << num))  ? 'U'
                                                        : 'C';

        char newtype = oldtype;
        switch (button) {
            case LEFT_BUTTON:
            case CURSOR_SELECT:
                newtype = (oldtype == 'U') ? 'K' : (oldtype == 'K') ? 'C' : 'U';
                break;
            case RIGHT_BUTTON:
            case CURSOR_SELECT2:
                newtype = (oldtype == 'U') ? 'C' : (oldtype == 'C') ? 'K' : 'U';
                break;
            case MIDDLE_BUTTON:
            case '\b':
                newtype = 'U';
                break;
            default:
                break;
        }

        if (oldtype == newtype)
            return MoveResult::no_effect();

        if (IS_MOUSE_DOWN(button))
            ui.cshow = false;

        return MoveResult::move(std::string(1, newtype) + std::to_string(pos) + "," + std::to_string(num));
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move) const override {
        const auto &state = static_cast<const State &>(gs);
        if (move.empty())
            return nullptr;

        if (move[0] == 'S') {
            auto ret = std::make_unique<State>(state);
            std::size_t idx = 1;
            int pos = 0;
            int area = state.w * state.h;

            while (pos < area && idx < move.size()) {
                unsigned int val = 0;
                while (idx < move.size() && move[idx] >= '0' && move[idx] <= '9') {
                    val = val * 10u + static_cast<unsigned int>(move[idx] - '0');
                    ++idx;
                }
                if (idx < move.size()) ++idx; /* comma */
                ret->known[pos] = val;

                val = 0;
                while (idx < move.size() && move[idx] >= '0' && move[idx] <= '9') {
                    val = val * 10u + static_cast<unsigned int>(move[idx] - '0');
                    ++idx;
                }
                if (idx < move.size()) ++idx; /* comma */
                ret->mask[pos] = val;

                ++pos;
            }
            return ret;
        }

        char type = 0;
        int pos = 0, n = 0;
        std::string mstr(move);
        if (std::sscanf(mstr.c_str(), "%c%d,%d", &type, &pos, &n) != 3)
            return nullptr;
        if (pos < 0 || pos >= state.w * state.h)
            return nullptr;
        if (n < 0 || n >= state.n)
            return nullptr;
        if (state.immutable[pos] & (1u << n))
            return nullptr;

        auto ret = std::make_unique<State>(state);
        switch (type) {
            case 'K':
                ret->known[pos] |= (1u << n);
                ret->mask[pos] |= (1u << n);
                break;
            case 'C':
                ret->known[pos] &= ~(1u << n);
                ret->mask[pos] &= ~(1u << n);
                break;
            case 'U':
                ret->known[pos] &= ~(1u << n);
                ret->mask[pos] |= (1u << n);
                break;
        }

        if (subsets_validate(*ret, nullptr, nullptr) == STATUS_COMPLETE)
            ret->completed = true;

        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        x = p.w * (cell_width(p.n) + 1) * tilesize;
        y = p.h * (cell_height(p.n) + 1) * tilesize;
        y += tilesize * (cell_height(p.n) + 1);
    }

    void set_size(Drawing dr, GameDrawState &gds,
                  const GameParams &, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        ds.tilesize = tilesize;
        ds.blr = static_cast<int>(tilesize * 0.4);
        ds.bls = ds.blr * 2;
        assert(!ds.bl);
        ds.dr = dr.raw();
        ds.bl = blitter_new(dr.raw(), ds.bls, ds.bls);
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_INNERBG, COL_HIGHLIGHT, COL_LOWLIGHT);
        float bg[3];
        frontend_default_colour(fe, bg);
        ret[COL_OUTERBG] = {bg[0], bg[1], bg[2]};
        ret[COL_FIXED]  = {0.0f, 0.0f, 0.0f};
        ret[COL_GRID]   = {0.5f, 0.5f, 0.5f};
        ret[COL_GUESS]  = {0.0f, 0.5f, 0.0f};
        ret[COL_ERROR]  = {1.0f, 0.0f, 0.0f};
        ret[COL_CURSOR] = {0.0f, 0.0f, 1.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto s = static_cast<std::size_t>(state.w * state.h);
        auto ds = std::make_unique<DrawState>();
        ds->counts.assign(s, 0);
        ds->oldcounts.assign(s, 0);
        ds->flags.assign(s, 0u);
        ds->oldflags.assign(s, 0u);
        ds->oldknown.assign(s, 0u);
        ds->oldmask.assign(s, 0u);
        subsets_validate(state, &ds->flags, &ds->counts);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *old_gs, const GameState &new_gs,
                int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto *oldstate = static_cast<const State *>(old_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        int w = state.w, h = state.h, n = state.n;
        int cw = cell_width(n);
        int ch = cell_height(n);
        int tilesize = ds.tilesize;
        int fontsize = tilesize * 3 / 4;
        int diameter = static_cast<int>(tilesize * 0.7f) | 1;
        int radius = diameter / 2;

        bool flash = false;
        bool cshow = ui.cshow && !(flashtime > 0.0f);
        if (flashtime > 0.0f)
            flash = (static_cast<int>(flashtime / kFlashFrame) & 1) != 0;

        if (oldstate != &state)
            subsets_validate(state, &ds.flags, &ds.counts);

        if (ds.bl_on) {
            blitter_load(dr.raw(), ds.bl, ds.blx - ds.blr, ds.bly - ds.blr);
            dr.update(ds.blx - ds.blr, ds.bly - ds.blr, ds.bls, ds.bls);
            ds.bl_on = false;
        }

        char buf[16];
        buf[1] = '\0';

        if (!ds.started) {
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    int tx = static_cast<int>(((x * (cw + 1)) + 0.5f) * tilesize);
                    int ty = static_cast<int>(((y * (ch + 1)) + 0.5f) * tilesize);

                    dr.rect(tx - 1, ty - 1, tilesize * cw + 1, tilesize * ch + 1, COL_GRID);
                    dr.update(tx - 1, ty - 1, tilesize * cw + 1, tilesize * ch + 1);
                }
            }
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                std::size_t idx = static_cast<std::size_t>(y * w + x);
                if (ds.started &&
                    ds.oldflash == flash &&
                    ds.oldknown[idx] == state.known[static_cast<int>(idx)] &&
                    ds.oldmask[idx] == state.mask[static_cast<int>(idx)])
                    continue;

                for (int cy = 0; cy < ch; ++cy) {
                    for (int cx = 0; cx < cw; ++cx) {
                        int cn = cy * cw + cx;
                        if (cn >= n)
                            continue;

                        int tx = static_cast<int>((((x * (cw + 1)) + cx) + 0.5f) * tilesize);
                        int ty = static_cast<int>((((y * (ch + 1)) + cy) + 0.5f) * tilesize);

                        bool unknown = ((state.known(x, y) ^ state.mask(x, y)) & (1u << cn)) != 0;
                        dr.rect(tx, ty, tilesize - 1, tilesize - 1,
                                (flash || unknown) ? COL_INNERBG : COL_HIGHLIGHT);

                        if (state.known(x, y) & (1u << cn)) {
                            buf[0] = static_cast<char>('A' + cn);
                            dr.text(tx + tilesize / 2, ty + tilesize / 2,
                                    FONT_VARIABLE, fontsize, ALIGN_HCENTRE | ALIGN_VCENTRE,
                                    (state.immutable(x, y) & (1u << cn)) ? COL_FIXED : COL_GUESS,
                                    buf);
                        }

                        dr.update(tx, ty, tilesize - 1, tilesize - 1);
                    }
                }

                ds.oldknown[idx] = state.known[static_cast<int>(idx)];
                ds.oldmask[idx] = state.mask[static_cast<int>(idx)];
            }
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int i1 = y * w + x;
                std::size_t u1 = static_cast<std::size_t>(i1);
                for (const auto &adj : kAdjThan) {
                    int x2 = x + adj.dx;
                    int y2 = y + adj.dy;
                    if (x2 < 0 || x2 >= w || y2 < 0 || y2 >= h)
                        continue;

                    int i2 = i1 + (adj.dy * w) + adj.dx;

                    int tx = static_cast<int>((((x * (cw + 1)) + (cw * 0.5f)) + 0.5f) * tilesize);
                    int ty = static_cast<int>((((y * (ch + 1)) + (ch * 0.5f)) + 0.5f) * tilesize);
                    tx += static_cast<int>(adj.dx * (cw - 0.5f) * tilesize);
                    ty += static_cast<int>(adj.dy * (ch - 0.5f) * tilesize);

                    auto clip_guard = dr.scoped_clip(tx - radius - 1, ty - radius - 1,
                                                     diameter + 2, diameter + 2);

                    if (state.clues[i1] & adj.f) {
                        if (!ds.started || (ds.flags[u1] & adj.f) != (ds.oldflags[u1] & adj.f)) {
                            int color = (ds.flags[u1] & adj.f) ? COL_ERROR : COL_FIXED;
                            dr.rect(tx - radius - 1, ty - radius - 1, diameter + 2, diameter + 2, COL_OUTERBG);
                            dr.circle(tx, ty, radius, color, color);
                            dr.circle(tx, ty, radius - 2, COL_OUTERBG, COL_OUTERBG);

                            if (adj.f & (F_ADJ_UP | F_ADJ_DOWN)) {
                                if (adj.dy > 0)
                                    ty -= radius;
                                else
                                    ty += 1;
                                dr.rect(tx - radius, ty, diameter, radius, color);
                                dr.rect(2 + tx - radius, ty, diameter - 4, radius, COL_OUTERBG);
                            } else {
                                if (adj.dx > 0)
                                    tx -= radius;
                                else
                                    tx += 1;
                                dr.rect(tx, ty - radius, radius, diameter, color);
                                dr.rect(tx, 2 + ty - radius, radius, diameter - 4, COL_OUTERBG);
                            }

                            dr.update(tx - radius - 1, ty - radius - 1, diameter + 2, diameter + 2);

                            if (color == COL_ERROR)
                                ds.oldflags[u1] |= adj.f;
                            else
                                ds.oldflags[u1] &= ~adj.f;
                        }
                    } else if (i1 < i2 && !(state.clues[i2] & adj.fo)) {
                        if (ds.started && (ds.flags[u1] & adj.f) == (ds.oldflags[u1] & adj.f)) {
                            /* Do nothing */
                        } else if (ds.flags[u1] & adj.f) {
                            dr.thick_line(2.0f, static_cast<float>(tx - radius), static_cast<float>(ty - radius),
                                          static_cast<float>(tx + radius), static_cast<float>(ty + radius), COL_ERROR);
                            dr.thick_line(2.0f, static_cast<float>(tx - radius), static_cast<float>(ty + radius),
                                          static_cast<float>(tx + radius), static_cast<float>(ty - radius), COL_ERROR);
                            dr.update(tx - radius - 1, ty - radius - 1, diameter + 2, diameter + 2);
                            ds.oldflags[u1] |= adj.f;
                        } else {
                            dr.rect(tx - radius - 1, ty - radius - 1, diameter + 2, diameter + 2, COL_OUTERBG);
                            dr.update(tx - radius - 1, ty - radius - 1, diameter + 2, diameter + 2);
                            ds.oldflags[u1] &= ~adj.f;
                        }
                    }
                }
            }
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int cn = x * h + y;
                std::size_t ucn = static_cast<std::size_t>(cn);

                if (ds.started && ds.counts[ucn] == ds.oldcounts[ucn])
                    continue;

                int tx = x * (cw + 1) * tilesize + static_cast<int>(cw * tilesize * 0.75);
                int ty = static_cast<int>(y * 0.75 * tilesize) + (h + 2) * ch * tilesize;

                for (int cx = 0; cx < n; ++cx)
                    buf[cx] = (cn & (1 << cx)) ? static_cast<char>('A' + cx) : '_';
                buf[n] = '\0';

                int color = (ds.counts[ucn] > 1) ? COL_ERROR
                          : (ds.counts[ucn] == 1) ? COL_LOWLIGHT
                                                  : COL_FIXED;

                int ry = static_cast<int>(ty - tilesize * 0.375);
                int rh = static_cast<int>(tilesize * 0.75);
                dr.rect(tx - tilesize, ry, tilesize * 2, rh, COL_OUTERBG);
                dr.text(tx, ty, FONT_FIXED, tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE, color, buf);
                dr.update(tx - tilesize, ry, tilesize * 2, rh);

                ds.oldcounts[ucn] = ds.counts[ucn];
            }
        }

        ds.started = true;
        ds.oldflash = flash;

        if (cshow) {
            ds.blx = ((ui.cx + 1) * tilesize) - 1;
            ds.bly = ((ui.cy + 1) * tilesize) - 1;

            blitter_save(dr.raw(), ds.bl, ds.blx - ds.blr, ds.bly - ds.blr);
            ds.bl_on = true;

            dr.rect_corners(ds.blx, ds.bly, ds.blr - 1, COL_CURSOR);
            dr.update(ds.blx - ds.blr, ds.bly - ds.blr, ds.bls, ds.bls);
        }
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

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cshow) {
            *x = ui.cx * ds.tilesize + (ds.tilesize / 2);
            *y = ui.cy * ds.tilesize + (ds.tilesize / 2);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }
};

} // namespace puzzles::subsets_game

PUZZLES_REGISTER_GAME(subsets, puzzles::subsets_game::SubsetsGame)

#ifdef STANDALONE_SOLVER

namespace {
const char *quis = nullptr;

[[noreturn]] void usage_exit(const char *msg) {
    if (msg)
        std::fprintf(stderr, "%s: %s\n", quis, msg);
    std::fprintf(stderr, "Usage: %s [-v] [--seed SEED] <params> | [game_id [game_id ...]]\n", quis);
    std::exit(1);
}
} // namespace

int main(int argc, char *argv[]) {
    using namespace puzzles::subsets_game;
    SubsetsGame game;
    std::time_t seed = std::time(nullptr);
    std::unique_ptr<puzzles::GameParams> params;
    char *id = nullptr;
    char *desc = nullptr;

    quis = argv[0];

    while (--argc > 0) {
        char *p = *++argv;
        if (std::strcmp(p, "--seed") == 0) {
            if (argc == 0)
                usage_exit("--seed needs an argument");
            seed = static_cast<std::time_t>(std::atoi(*++argv));
            --argc;
        } else if (std::strcmp(p, "-v") == 0) {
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
            return 1;
        }
    }

    if (!desc) {
        random_state *rs = random_new(reinterpret_cast<const char *>(&seed), sizeof(std::time_t));
        if (!params)
            params = game.default_params();
        std::optional<std::string> aux;
        std::printf("Generating puzzle with parameters %s\n", game.encode_params(*params, true).c_str());
        std::string desc_gen = game.new_desc(*params, puzzles::Random(rs), aux, false);
        std::printf("Game ID: %s", desc_gen.c_str());
        random_free(rs);
    } else {
        if (const char *err = game.validate_desc(*params, desc)) {
            std::fprintf(stderr, "Description is invalid\n");
            std::fprintf(stderr, "%s", err);
            return 1;
        }

        auto input = game.new_game(nullptr, *params, desc);
        auto solved = input->clone();
        auto &solved_st = static_cast<State &>(*solved);

        ValidateStatus errcode = subsets_solve_game(solved_st);

        if (errcode == STATUS_INVALID)
            std::printf("Puzzle is INVALID.\n");
        std::string fmt = game.text_format(solved_st);
        std::printf("%s", fmt.c_str());
        if (errcode == STATUS_UNFINISHED)
            std::printf("Solution not found.\n");
    }

    return 0;
}

#endif
