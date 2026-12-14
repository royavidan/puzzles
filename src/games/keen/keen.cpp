/*
 * keen.cpp: an implementation of the Times's 'KenKen' puzzle, and
 * also of Nikoli's very similar 'Inshi No Heya' puzzle.
 */

#include "puzzles/dsf.hpp"
#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"
#include "latin.h"
#undef grid
#undef cube

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace puzzles::keen_game {

enum Difficulty {
    DIFF_EASY,
    DIFF_NORMAL,
    DIFF_HARD,
    DIFF_EXTREME,
    DIFF_UNREASONABLE,
    DIFFCOUNT
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {
    "Easy", "Normal", "Hard", "Extreme", "Unreasonable"
};
constexpr std::array<char, DIFFCOUNT> kDiffChars = {
    'e', 'n', 'h', 'x', 'u'
};
constexpr const char *kDiffConfig = ":Easy:Normal:Hard:Extreme:Unreasonable";

/*
 * Clue notation. Important here that ADD and MUL come before SUB
 * and DIV, and that DIV comes last.
 */
constexpr long C_ADD = 0x00000000L;
constexpr long C_MUL = 0x20000000L;
constexpr long C_SUB = 0x40000000L;
constexpr long C_DIV = 0x60000000L;
constexpr long CMASK = 0x60000000L;

constexpr int kMaxBlk = 6;
constexpr int kPreferredTileSize = 48;
constexpr float kFlashTime = 0.4f;

constexpr int DF_PENCIL_SHIFT = 16;
constexpr long DF_ERR_LATIN = 0x8000L;
constexpr long DF_ERR_CLUE = 0x4000L;
constexpr long DF_HIGHLIGHT = 0x2000L;
constexpr long DF_HIGHLIGHT_PENCIL = 0x1000L;
constexpr long DF_DIGIT_MASK = 0x000FL;

enum Colour {
    COL_BACKGROUND,
    COL_GRID,
    COL_USER,
    COL_HIGHLIGHT,
    COL_ERROR,
    COL_PENCIL,
    NCOLOURS
};

enum PrefItem {
    PREF_PENCIL_KEEP_HIGHLIGHT,
    N_PREF_ITEMS
};

struct SFreeDeleter {
    void operator()(void *p) const noexcept { sfree(p); }
};

std::string fallback_text(Drawing dr, std::span<const char *const> candidates) {
    std::unique_ptr<char, SFreeDeleter> raw(
        text_fallback(dr.raw(), candidates.data(), static_cast<int>(candidates.size())));
    return std::string(raw.get());
}

MoveResult from_c_move(char *r) {
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    if (r == nullptr) return MoveResult::none();
    std::unique_ptr<char, SFreeDeleter> owned(r);
    return MoveResult::move(std::string(owned.get()));
}

constexpr std::array<const char *, 2> kMinusSigns = { "\xE2\x88\x92", "-" };
constexpr std::array<const char *, 2> kTimesSigns = { "\xC3\x97", "*" };
constexpr std::array<const char *, 2> kDivideSigns = { "\xC3\xB7", "/" };

struct Params : Cloneable<Params, GameParams> {
    int w = 6;
    int diff = DIFF_NORMAL;
    bool multiplication_only = false;

    Params() = default;
    Params(int w_, int diff_, bool mul_only)
        : w(w_), diff(diff_), multiplication_only(mul_only) {}
};

struct Clues {
    int w = 0;
    DisjointSet dsf;
    std::vector<long> clues;

    explicit Clues(int w_)
        : w(w_), dsf(w_ * w_, DisjointSet::Mode::TrackMin),
          clues(static_cast<std::size_t>(w_ * w_), 0L) {}
};

struct State : Cloneable<State, GameState> {
    Params par;
    std::shared_ptr<Clues> clues;
    Grid2D<digit> grid;
    Grid2D<int> pencil; /* bitmaps using bits 1<<1..1<<n */
    bool completed = false;
    bool cheated = false;
};

struct UI : GameUI {
    int hx = 0;
    int hy = 0;
    bool hpencil = false;
    bool hshow = false;
    bool hcursor = false;
    bool pencil_keep_highlight = false;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    bool started = false;
    Grid2D<long> tiles;
    Grid2D<long> errors;
    std::string minus_sign;
    std::string times_sign;
    std::string divide_sign;

    int border() const noexcept { return tilesize / 2; }
    int gridextra() const noexcept { return std::max(tilesize / 32, 1); }
    int coord(int x) const noexcept { return x * tilesize + border(); }
    int from_coord(int x) const noexcept { return (x + (tilesize - border())) / tilesize - 1; }
    int board_size(int w) const noexcept { return w * tilesize + 2 * border(); }
};

namespace {

/* ----------------------------------------------------------------------
 * Solver.
 */

struct SolverCtx {
    int w = 0;
    int diff = 0;
    int nboxes = 0;
    std::vector<int> boxes;
    std::vector<int> boxlist;
    std::vector<int> whichbox;
    std::vector<long> clues;
    digit *soln = nullptr;
    std::vector<digit> dscratch;
    std::vector<int> iscratch;
};

void solver_clue_candidate(SolverCtx &ctx, int diff, int box) {
    int w = ctx.w;
    int n = ctx.boxes[box + 1] - ctx.boxes[box];

    if (diff == DIFF_EASY) {
        unsigned mask = 0;
        for (int j = 0; j < n; ++j)
            mask |= 1u << ctx.dscratch[j];
        for (int j = 0; j < n; ++j)
            ctx.iscratch[j] |= static_cast<int>(mask);
    } else if (diff == DIFF_NORMAL) {
        for (int j = 0; j < n; ++j)
            ctx.iscratch[j] |= 1 << ctx.dscratch[j];
    } else if (diff == DIFF_HARD) {
        const int *sq = ctx.boxlist.data() + ctx.boxes[box];

        for (int j = 0; j < 2 * w; ++j)
            ctx.iscratch[2 * w + j] = 0;
        for (int j = 0; j < n; ++j) {
            int x = sq[j] / w, y = sq[j] % w;
            ctx.iscratch[2 * w + x] |= 1 << ctx.dscratch[j];
            ctx.iscratch[3 * w + y] |= 1 << ctx.dscratch[j];
        }
        for (int j = 0; j < 2 * w; ++j)
            ctx.iscratch[j] &= ctx.iscratch[2 * w + j];
    }
}

int solver_common(struct latin_solver *solver, void *vctx, int diff) {
    auto &ctx = *static_cast<SolverCtx *>(vctx);
    int w = ctx.w;
    int ret = 0;

    for (int box = 0; box < ctx.nboxes; ++box) {
        const int *sq = ctx.boxlist.data() + ctx.boxes[box];
        int n = ctx.boxes[box + 1] - ctx.boxes[box];
        long value = ctx.clues[box] & ~CMASK;
        long op = ctx.clues[box] & CMASK;

        if (diff == DIFF_HARD) {
            for (int i = 0; i < 2 * w; ++i)
                ctx.iscratch[i] = (1 << (w + 1)) - (1 << 1);
        } else {
            for (int i = 0; i < n; ++i)
                ctx.iscratch[i] = 0;
        }

        switch (op) {
        case C_SUB:
        case C_DIV:
            assert(n == 2);
            for (int i = 1; i <= w; ++i) {
                int j = static_cast<int>(op == C_SUB ? i + value : i * value);
                if (j > w) break;

                if (solver->cube[sq[0] * w + i - 1] &&
                    solver->cube[sq[1] * w + j - 1]) {
                    ctx.dscratch[0] = static_cast<digit>(i);
                    ctx.dscratch[1] = static_cast<digit>(j);
                    solver_clue_candidate(ctx, diff, box);
                }

                if (solver->cube[sq[0] * w + j - 1] &&
                    solver->cube[sq[1] * w + i - 1]) {
                    ctx.dscratch[0] = static_cast<digit>(j);
                    ctx.dscratch[1] = static_cast<digit>(i);
                    solver_clue_candidate(ctx, diff, box);
                }
            }
            break;

        case C_ADD:
        case C_MUL: {
            int i = 0;
            ctx.dscratch[0] = 0;
            long total = value;
            while (true) {
                if (i < n) {
                    int j;
                    for (j = ctx.dscratch[i] + 1; j <= w; ++j) {
                        if (op == C_ADD ? (total < j) : (total % j != 0))
                            continue;
                        if (!solver->cube[sq[i] * w + j - 1])
                            continue;
                        int k = 0;
                        for (; k < i; ++k)
                            if (ctx.dscratch[k] == j &&
                                (sq[k] % w == sq[i] % w ||
                                 sq[k] / w == sq[i] / w))
                                break;
                        if (k < i)
                            continue;
                        break;
                    }

                    if (j > w) {
                        --i;
                        if (i < 0)
                            break;
                        if (op == C_ADD)
                            total += ctx.dscratch[i];
                        else
                            total *= ctx.dscratch[i];
                    } else {
                        ctx.dscratch[i++] = static_cast<digit>(j);
                        if (op == C_ADD)
                            total -= j;
                        else
                            total /= j;
                        ctx.dscratch[i] = 0;
                    }
                } else {
                    if (total == (op == C_ADD ? 0 : 1))
                        solver_clue_candidate(ctx, diff, box);
                    --i;
                    if (op == C_ADD)
                        total += ctx.dscratch[i];
                    else
                        total *= ctx.dscratch[i];
                }
            }
            break;
        }
        }

        if (diff < DIFF_HARD) {
#ifdef STANDALONE_SOLVER
            char prefix[256];
            if (solver_show_working)
                std::snprintf(prefix, sizeof(prefix), "%*susing clue at (%d,%d):\n",
                              solver_recurse_depth * 4, "",
                              sq[0] / w + 1, sq[0] % w + 1);
            else
                prefix[0] = '\0';
#endif
            for (int i = 0; i < n; ++i) {
                for (int j = 1; j <= w; ++j) {
                    if (solver->cube[sq[i] * w + j - 1] &&
                        !(ctx.iscratch[i] & (1 << j))) {
#ifdef STANDALONE_SOLVER
                        if (solver_show_working) {
                            std::printf("%s%*s  ruling out %d at (%d,%d)\n",
                                        prefix, solver_recurse_depth * 4, "",
                                        j, sq[i] / w + 1, sq[i] % w + 1);
                            prefix[0] = '\0';
                        }
#endif
                        solver->cube[sq[i] * w + j - 1] = 0;
                        ret = 1;
                    }
                }
            }
        } else {
#ifdef STANDALONE_SOLVER
            char prefix[256];
            if (solver_show_working)
                std::snprintf(prefix, sizeof(prefix), "%*susing clue at (%d,%d):\n",
                              solver_recurse_depth * 4, "",
                              sq[0] / w + 1, sq[0] % w + 1);
            else
                prefix[0] = '\0';
#endif
            for (int i = 0; i < 2 * w; ++i) {
                int start = (i < w ? i * w : i - w);
                int step = (i < w ? 1 : w);
                for (int j = 1; j <= w; ++j) {
                    if (!(ctx.iscratch[i] & (1 << j))) continue;
#ifdef STANDALONE_SOLVER
                    char prefix2[256];
                    if (solver_show_working)
                        std::snprintf(prefix2, sizeof(prefix2),
                                      "%*s  this clue requires %d in %s %d:\n",
                                      solver_recurse_depth * 4, "",
                                      j, i < w ? "column" : "row", i % w + 1);
                    else
                        prefix2[0] = '\0';
#endif
                    for (int k = 0; k < w; ++k) {
                        int pos = start + k * step;
                        if (ctx.whichbox[pos] != box &&
                            solver->cube[pos * w + j - 1]) {
#ifdef STANDALONE_SOLVER
                            if (solver_show_working) {
                                std::printf("%s%s%*s   ruling out %d at (%d,%d)\n",
                                            prefix, prefix2,
                                            solver_recurse_depth * 4, "",
                                            j, pos / w + 1, pos % w + 1);
                                prefix[0] = prefix2[0] = '\0';
                            }
#endif
                            solver->cube[pos * w + j - 1] = 0;
                            ret = 1;
                        }
                    }
                }
            }

            if (ret)
                return ret;
        }
    }

    return ret;
}

int solver_easy(struct latin_solver *solver, void *vctx) {
    auto &ctx = *static_cast<SolverCtx *>(vctx);
    if (ctx.diff > DIFF_EASY)
        return 0;
    return solver_common(solver, vctx, DIFF_EASY);
}

int solver_normal(struct latin_solver *solver, void *vctx) {
    return solver_common(solver, vctx, DIFF_NORMAL);
}

int solver_hard(struct latin_solver *solver, void *vctx) {
    return solver_common(solver, vctx, DIFF_HARD);
}

constexpr usersolver_t kKeenSolvers[DIFFCOUNT] = {
    solver_easy, solver_normal, solver_hard, nullptr, nullptr
};

int transpose(int index, int w) noexcept {
    return (index % w) * w + (index / w);
}

bool keen_valid(struct latin_solver *solver, void *vctx) {
    auto &ctx = *static_cast<SolverCtx *>(vctx);
    int w = ctx.w;

    for (int box = 0; box < ctx.nboxes; ++box) {
        const int *sq = ctx.boxlist.data() + ctx.boxes[box];
        int n = ctx.boxes[box + 1] - ctx.boxes[box];
        long value = ctx.clues[box] & ~CMASK;
        long op = ctx.clues[box] & CMASK;
        bool fail = false;

        switch (op) {
        case C_ADD: {
            long sum = 0;
            for (int i = 0; i < n; ++i)
                sum += solver->grid[transpose(sq[i], w)];
            fail = (sum != value);
            break;
        }
        case C_MUL: {
            long remaining = value;
            for (int i = 0; i < n; ++i) {
                digit v = solver->grid[transpose(sq[i], w)];
                if (remaining % v) {
                    fail = true;
                    break;
                }
                remaining /= v;
            }
            if (remaining != 1)
                fail = true;
            break;
        }
        case C_SUB:
            assert(n == 2);
            if (value != std::labs(static_cast<long>(solver->grid[transpose(sq[0], w)]) -
                                   static_cast<long>(solver->grid[transpose(sq[1], w)])))
                fail = true;
            break;
        case C_DIV: {
            assert(n == 2);
            int a = solver->grid[transpose(sq[0], w)];
            int b = solver->grid[transpose(sq[1], w)];
            int num = std::max(a, b);
            int den = std::min(a, b);
            if (den * value != num)
                fail = true;
            break;
        }
        }

        if (fail) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working) {
                std::printf("%*sclue at (%d,%d) is violated\n",
                            solver_recurse_depth * 4, "",
                            sq[0] / w + 1, sq[0] % w + 1);
                std::printf("%*s  (%s clue with target %ld containing [",
                            solver_recurse_depth * 4, "",
                            (op == C_ADD ? "addition" : op == C_SUB ? "subtraction" :
                             op == C_MUL ? "multiplication" : "division"), value);
                for (int i = 0; i < n; ++i)
                    std::printf(" %d", static_cast<int>(solver->grid[transpose(sq[i], w)]));
                std::printf(" ]\n");
            }
#endif
            return false;
        }
    }

    return true;
}

int run_solver(int w, DisjointSet &dsf, const std::vector<long> &clues,
               digit *soln, int maxdiff) {
    int a = w * w;
    SolverCtx ctx;
    ctx.w = w;
    ctx.soln = soln;
    ctx.diff = maxdiff;

    for (int i = 0; i < a; ++i)
        if (dsf.canonify(i) == i)
            ++ctx.nboxes;

    ctx.boxlist.resize(static_cast<std::size_t>(a));
    ctx.boxes.resize(static_cast<std::size_t>(ctx.nboxes + 1));
    ctx.clues.resize(static_cast<std::size_t>(ctx.nboxes));
    ctx.whichbox.resize(static_cast<std::size_t>(a));

    int n = 0, m = 0;
    for (int i = 0; i < a; ++i) {
        if (dsf.minimal(i) == i) {
            ctx.clues[n] = clues[i];
            ctx.boxes[n] = m;
            for (int j = 0; j < a; ++j) {
                if (dsf.minimal(j) == i) {
                    ctx.boxlist[m++] = (j % w) * w + (j / w); /* transpose */
                    ctx.whichbox[ctx.boxlist[m - 1]] = n;
                }
            }
            ++n;
        }
    }
    assert(n == ctx.nboxes);
    assert(m == a);
    ctx.boxes[n] = m;

    ctx.dscratch.resize(static_cast<std::size_t>(a + 1));
    ctx.iscratch.resize(static_cast<std::size_t>(std::max(a + 1, 4 * w)));

    return latin_solver(soln, w, maxdiff,
                        DIFF_EASY, DIFF_HARD, DIFF_EXTREME,
                        DIFF_EXTREME, DIFF_UNREASONABLE,
                        kKeenSolvers, keen_valid, &ctx, nullptr, nullptr);
}

/* ----------------------------------------------------------------------
 * Block structure encoding / decoding.
 */

std::string encode_block_structure(int w, DisjointSet &dsf) {
    std::string raw;
    int currrun = 0;

    for (int i = 0; i <= 2 * w * (w - 1); ++i) {
        bool edge;
        if (i == 2 * w * (w - 1)) {
            edge = true; /* terminating virtual edge */
        } else {
            int p0, p1;
            if (i < w * (w - 1)) {
                int y = i / (w - 1);
                int x = i % (w - 1);
                p0 = y * w + x;
                p1 = y * w + x + 1;
            } else {
                int x = i / (w - 1) - w;
                int y = i % (w - 1);
                p0 = y * w + x;
                p1 = (y + 1) * w + x;
            }
            edge = !dsf.equivalent(p0, p1);
        }

        if (edge) {
            while (currrun > 25) {
                raw.push_back('z');
                currrun -= 25;
            }
            if (currrun)
                raw.push_back(static_cast<char>('a' - 1 + currrun));
            else
                raw.push_back('_');
            currrun = 0;
        } else {
            ++currrun;
        }
    }

    /* Run-length compress identical letters. */
    std::string out;
    out.reserve(raw.size());
    std::size_t r = 0;
    while (r < raw.size()) {
        char c = raw[r];
        std::size_t count = 0;
        while (r + count < raw.size() && raw[r + count] == c)
            ++count;
        r += count;

        out.push_back(c);
        if (count == 2) {
            out.push_back(c);
        } else if (count > 2) {
            out += std::to_string(count);
        }
    }
    return out;
}

const char *parse_block_structure(const char *&p, int w, DisjointSet &dsf) {
    int pos = 0;
    int repc = 0, repn = 0;

    dsf.reinit();

    while (*p && (repn > 0 || *p != ',')) {
        int c;
        if (repn > 0) {
            --repn;
            c = repc;
        } else if (*p == '_' || (*p >= 'a' && *p <= 'z')) {
            c = (*p == '_' ? 0 : *p - 'a' + 1);
            ++p;
            if (*p && std::isdigit(static_cast<unsigned char>(*p))) {
                repc = c;
                repn = std::atoi(p) - 1;
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
            }
        } else {
            return "Invalid character in game description";
        }

        bool adv = (c != 25); /* 'z' is a special case */

        while (c-- > 0) {
            if (pos >= 2 * w * (w - 1))
                return "Too much data in block structure specification";
            int p0, p1;
            if (pos < w * (w - 1)) {
                int y = pos / (w - 1);
                int x = pos % (w - 1);
                p0 = y * w + x;
                p1 = y * w + x + 1;
            } else {
                int x = pos / (w - 1) - w;
                int y = pos % (w - 1);
                p0 = y * w + x;
                p1 = (y + 1) * w + x;
            }
            dsf.merge(p0, p1);
            ++pos;
        }
        if (adv) {
            ++pos;
            if (pos > 2 * w * (w - 1) + 1)
                return "Too much data in block structure specification";
        }
    }

    if (pos != 2 * w * (w - 1) + 1)
        return "Not enough data in block structure specification";

    return nullptr;
}

bool check_errors(const State &state, Grid2D<long> *errors) {
    int w = state.par.w, a = w * w;
    bool errs = false;
    std::vector<long> cluevals(static_cast<std::size_t>(a), 0L);
    std::vector<bool> full(static_cast<std::size_t>(a), true);

    if (errors)
        errors->fill(0L);

    for (int i = 0; i < a; ++i) {
        int j = state.clues->dsf.minimal(i);
        if (j == i) {
            cluevals[i] = state.grid[i];
        } else {
            long clue = state.clues->clues[j] & CMASK;
            switch (clue) {
            case C_ADD:
                cluevals[j] += state.grid[i];
                break;
            case C_MUL:
                cluevals[j] *= state.grid[i];
                break;
            case C_SUB:
                cluevals[j] = std::labs(cluevals[j] - state.grid[i]);
                break;
            case C_DIV: {
                long d1 = std::min(cluevals[j], static_cast<long>(state.grid[i]));
                long d2 = std::max(cluevals[j], static_cast<long>(state.grid[i]));
                if (d1 == 0 || d2 % d1 != 0)
                    cluevals[j] = 0;
                else
                    cluevals[j] = d2 / d1;
                break;
            }
            }
        }

        if (!state.grid[i])
            full[j] = false;
    }

    for (int i = 0; i < a; ++i) {
        int j = state.clues->dsf.minimal(i);
        if (j == i) {
            if ((state.clues->clues[j] & ~CMASK) != cluevals[i]) {
                errs = true;
                if (errors && full[j])
                    (*errors)[j] |= DF_ERR_CLUE;
            }
        }
    }

    for (int y = 0; y < w; ++y) {
        int mask = 0, errmask = 0;
        for (int x = 0; x < w; ++x) {
            int bit = 1 << state.grid(x, y);
            errmask |= (mask & bit);
            mask |= bit;
        }
        if (mask != (1 << (w + 1)) - (1 << 1)) {
            errs = true;
            errmask &= ~1;
            if (errors) {
                for (int x = 0; x < w; ++x)
                    if (errmask & (1 << state.grid(x, y)))
                        (*errors)(x, y) |= DF_ERR_LATIN;
            }
        }
    }

    for (int x = 0; x < w; ++x) {
        int mask = 0, errmask = 0;
        for (int y = 0; y < w; ++y) {
            int bit = 1 << state.grid(x, y);
            errmask |= (mask & bit);
            mask |= bit;
        }
        if (mask != (1 << (w + 1)) - (1 << 1)) {
            errs = true;
            errmask &= ~1;
            if (errors) {
                for (int y = 0; y < w; ++y)
                    if (errmask & (1 << state.grid(x, y)))
                        (*errors)(x, y) |= DF_ERR_LATIN;
            }
        }
    }

    return errs;
}

void draw_tile(Drawing dr, const DrawState &ds, Clues &clues,
               int x, int y, long tile, bool only_one_op) {
    int w = clues.w;
    int ts = ds.tilesize;
    int border = ds.border();
    int ge = ds.gridextra();
    bool draw_clue = (clues.dsf.minimal(y * w + x) == y * w + x);

    int tx = border + x * ts + 1 + ge;
    int ty = border + y * ts + 1 + ge;

    int cx = tx;
    int cy = ty;
    int cw = ts - 1 - 2 * ge;
    int ch = ts - 1 - 2 * ge;

    if (x > 0 && clues.dsf.equivalent(y * w + x, y * w + x - 1))
        cx -= ge, cw += ge;
    if (x + 1 < w && clues.dsf.equivalent(y * w + x, y * w + x + 1))
        cw += ge;
    if (y > 0 && clues.dsf.equivalent(y * w + x, (y - 1) * w + x))
        cy -= ge, ch += ge;
    if (y + 1 < w && clues.dsf.equivalent(y * w + x, (y + 1) * w + x))
        ch += ge;

    {
        auto clip_guard = dr.scoped_clip(cx, cy, cw, ch);

        /* background needs erasing */
        dr.rect(cx, cy, cw, ch,
                (tile & DF_HIGHLIGHT) ? COL_HIGHLIGHT : COL_BACKGROUND);

        /* pencil-mode highlight */
        if (tile & DF_HIGHLIGHT_PENCIL) {
            std::array<int, 6> coords = {
                cx, cy,
                cx + cw / 2, cy,
                cx, cy + ch / 2
            };
            dr.polygon(coords, COL_HIGHLIGHT, COL_HIGHLIGHT);
        }

        /* corners of thick lines in corner-adjacent squares */
        if (x > 0 && y > 0 && !clues.dsf.equivalent(y * w + x, (y - 1) * w + x - 1))
            dr.rect(tx - ge, ty - ge, ge, ge, COL_GRID);
        if (x + 1 < w && y > 0 && !clues.dsf.equivalent(y * w + x, (y - 1) * w + x + 1))
            dr.rect(tx + ts - 1 - 2 * ge, ty - ge, ge, ge, COL_GRID);
        if (x > 0 && y + 1 < w && !clues.dsf.equivalent(y * w + x, (y + 1) * w + x - 1))
            dr.rect(tx - ge, ty + ts - 1 - 2 * ge, ge, ge, COL_GRID);
        if (x + 1 < w && y + 1 < w && !clues.dsf.equivalent(y * w + x, (y + 1) * w + x + 1))
            dr.rect(tx + ts - 1 - 2 * ge, ty + ts - 1 - 2 * ge, ge, ge, COL_GRID);

        /* Draw the box clue. */
        if (draw_clue) {
            long clue = clues.clues[y * w + x];
            long cluetype = clue & CMASK, clueval = clue & ~CMASK;
            int size = clues.dsf.component_size(y * w + x);
            std::string str = std::to_string(clueval);
            if (!(size == 1 || only_one_op)) {
                if (cluetype == C_ADD) str += "+";
                else if (cluetype == C_SUB) str += ds.minus_sign;
                else if (cluetype == C_MUL) str += ds.times_sign;
                else str += ds.divide_sign;
            }
            dr.text(tx + ge * 2, ty + ge * 2 + ts / 4,
                    FONT_VARIABLE, ts / 4, ALIGN_VNORMAL | ALIGN_HLEFT,
                    (tile & DF_ERR_CLUE) ? COL_ERROR : COL_GRID, str);
        }

        /* new number needs drawing? */
        if (tile & DF_DIGIT_MASK) {
            char str[2] = { static_cast<char>((tile & DF_DIGIT_MASK) + '0'), '\0' };
            dr.text(tx + ts / 2, ty + ts / 2,
                    FONT_VARIABLE, ts / 2, ALIGN_VCENTRE | ALIGN_HCENTRE,
                    (tile & DF_ERR_LATIN) ? COL_ERROR : COL_USER, str);
        } else {
            int npencil = 0;
            for (int i = 1; i <= w; ++i)
                if (tile & (1L << (i + DF_PENCIL_SHIFT)))
                    ++npencil;
            if (npencil) {
                constexpr int minph = 2;
                int pl = tx + ge;
                int pr = pl + ts - ge;
                int pt = ty + ge;
                int pb = pt + ts - ge;
                if (draw_clue)
                    pt += ts / 4;

                float bestsize = 0.0f;
                int pbest = 0;
                for (int pw = 3; pw < std::max(npencil, 4); ++pw) {
                    int ph = std::max((npencil + pw - 1) / pw, minph);
                    float fw = static_cast<float>(pr - pl) / static_cast<float>(pw);
                    float fh = static_cast<float>(pb - pt) / static_cast<float>(ph);
                    float fs = std::min(fw, fh);
                    if (fs > bestsize) {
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
                if (draw_clue)
                    pt = std::max(pt, ty + ge * 3 + ts / 4);

                for (int i = 1, j = 0; i <= w; ++i) {
                    if (tile & (1L << (i + DF_PENCIL_SHIFT))) {
                        int dx = j % pw, dy = j / pw;
                        char str[2] = { static_cast<char>(i + '0'), '\0' };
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
}

void outline_block_structure(Drawing dr, const DrawState &ds,
                             int w, DisjointSet &dsf, int ink) {
    int a = w * w;
    int border = ds.border();
    int ts = ds.tilesize;
    std::vector<int> coords;
    coords.reserve(static_cast<std::size_t>(4 * a));

    for (int i = 0; i < a; ++i) {
        if (dsf.minimal(i) != i)
            continue;

        int x = i % w;
        int y = i / w;
        int dx = -1, dy = 0;
        int sx = x, sy = y, sdx = dx, sdy = dy;
        coords.clear();

        do {
            int nin = 0;
            int tx = x - dy + dx;
            int ty = y + dx + dy;
            if (tx >= 0 && tx < w && ty >= 0 && ty < w &&
                dsf.minimal(ty * w + tx) == i)
                ++nin;
            tx = x - dy;
            ty = y + dx;
            if (tx >= 0 && tx < w && ty >= 0 && ty < w &&
                dsf.minimal(ty * w + tx) == i)
                ++nin;

            if (nin == 0) {
                int tmp = dx;
                dx = -dy;
                dy = tmp;
            } else if (nin == 2) {
                x += dx;
                y += dy;
                int tmp = dx;
                dx = dy;
                dy = -tmp;
                x -= dx;
                y -= dy;
            } else {
                x -= dy;
                y += dx;
            }

            assert(x >= 0 && x < w && y >= 0 && y < w &&
                   dsf.minimal(y * w + x) == i);
            assert(x + dx < 0 || x + dx >= w || y + dy < 0 || y + dy >= w ||
                   dsf.minimal((y + dy) * w + (x + dx)) != i);

            assert(static_cast<int>(coords.size() / 2) < 2 * w + 2);
            int cx = ((2 * x + 1) + dy + dx) / 2;
            int cy = ((2 * y + 1) - dx + dy) / 2;
            coords.push_back(border + cx * ts);
            coords.push_back(border + cy * ts);
        } while (x != sx || y != sy || dx != sdx || dy != sdy);

        dr.polygon(coords, -1, ink);
    }
}

} // namespace

class KeenGame final : public Game {
public:
    const char *name() const override { return "Keen"; }
    const char *winhelp_topic() const override { return "games.keen"; }
    const char *htmlhelp_topic() const override { return "keen"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool has_prefs() const override { return true; }
    bool has_request_keys() const override { return true; }
    bool can_print() const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON | REQUIRE_NUMPAD; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(6, DIFF_NORMAL, false);
    }

    std::vector<Preset> presets() const override {
        struct PresetDef { int w; int diff; bool mul_only; };
        static constexpr std::array<PresetDef, 10> kPresets = {{
            { 4, DIFF_EASY,         false },
            { 5, DIFF_EASY,         false },
            { 5, DIFF_EASY,         true  },
            { 6, DIFF_EASY,         false },
            { 6, DIFF_NORMAL,       false },
            { 6, DIFF_NORMAL,       true  },
            { 6, DIFF_HARD,         false },
            { 6, DIFF_EXTREME,      false },
            { 6, DIFF_UNREASONABLE, false },
            { 9, DIFF_NORMAL,       false },
        }};

        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &pr : kPresets) {
            std::string title = std::to_string(pr.w) + "x" + std::to_string(pr.w) +
                                " " + kDiffNames[pr.diff] +
                                (pr.mul_only ? ", multiplication only" : "");
            out.push_back({std::move(title),
                           std::make_unique<Params>(pr.w, pr.diff, pr.mul_only)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();

        params.w = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;

        if (*p == 'd') {
            ++p;
            params.diff = DIFFCOUNT + 1; /* ...which is invalid */
            if (*p) {
                for (int i = 0; i < DIFFCOUNT; ++i) {
                    if (*p == kDiffChars[i])
                        params.diff = i;
                }
                ++p;
            }
        }

        if (*p == 'm') {
            ++p;
            params.multiplication_only = true;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &params = static_cast<const Params &>(gp);
        std::string ret = std::to_string(params.w);
        if (full) {
            ret.push_back('d');
            ret.push_back(kDiffChars[params.diff]);
            if (params.multiplication_only)
                ret.push_back('m');
        }
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &params = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Grid size", params.w),
            ConfigField::choices("Difficulty", kDiffConfig, params.diff),
            ConfigField::boolean("Multiplication only", params.multiplication_only),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            cfg[1].selected,
            cfg[2].bval);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        if (params.w < 3 || params.w > 9)
            return "Grid size must be between 3 and 9";
        if (params.diff >= DIFFCOUNT)
            return "Unknown difficulty rating";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.w, a = w * w;
        int diff = params.diff;

        if (w == 3 && diff > DIFF_NORMAL)
            diff = DIFF_NORMAL;

        std::unique_ptr<digit, SFreeDeleter> grid;
        std::vector<int> order(static_cast<std::size_t>(a));
        std::vector<int> revorder(static_cast<std::size_t>(a));
        std::vector<int> singletons(static_cast<std::size_t>(a));
        DisjointSet dsf(a, DisjointSet::Mode::TrackMin);
        std::vector<long> clues(static_cast<std::size_t>(a));
        std::vector<long> cluevals(static_cast<std::size_t>(a));
        std::vector<digit> soln(static_cast<std::size_t>(a));

        while (true) {
            grid.reset(latin_generate(w, rs.raw()));

            for (int i = 0; i < a; ++i)
                order[i] = i;
            rs.shuffle(std::span<int>(order));
            for (int i = 0; i < a; ++i)
                revorder[order[i]] = i;

            std::fill(singletons.begin(), singletons.end(), 1);
            dsf.reinit();

            /* Place dominoes. */
            for (int i = 0; i < a; ++i) {
                if (singletons[i]) {
                    int best = -1;
                    int x = i % w, y = i / w;

                    if (x > 0 && singletons[i - 1] &&
                        (best == -1 || revorder[i - 1] < revorder[best]))
                        best = i - 1;
                    if (x + 1 < w && singletons[i + 1] &&
                        (best == -1 || revorder[i + 1] < revorder[best]))
                        best = i + 1;
                    if (y > 0 && singletons[i - w] &&
                        (best == -1 || revorder[i - w] < revorder[best]))
                        best = i - w;
                    if (y + 1 < w && singletons[i + w] &&
                        (best == -1 || revorder[i + w] < revorder[best]))
                        best = i + w;

                    if (best >= 0 && rs.upto(4)) {
                        singletons[i] = singletons[best] = 0;
                        dsf.merge(i, best);
                    }
                }
            }

            /* Fold in singletons. */
            for (int i = 0; i < a; ++i) {
                if (singletons[i]) {
                    int best = -1;
                    int x = i % w, y = i / w;

                    if (x > 0 && dsf.component_size(i - 1) < kMaxBlk &&
                        (best == -1 || revorder[i - 1] < revorder[best]))
                        best = i - 1;
                    if (x + 1 < w && dsf.component_size(i + 1) < kMaxBlk &&
                        (best == -1 || revorder[i + 1] < revorder[best]))
                        best = i + 1;
                    if (y > 0 && dsf.component_size(i - w) < kMaxBlk &&
                        (best == -1 || revorder[i - w] < revorder[best]))
                        best = i - w;
                    if (y + 1 < w && dsf.component_size(i + w) < kMaxBlk &&
                        (best == -1 || revorder[i + w] < revorder[best]))
                        best = i + w;

                    if (best >= 0) {
                        singletons[i] = singletons[best] = 0;
                        dsf.merge(i, best);
                    }
                }
            }

            if (std::any_of(singletons.begin(), singletons.end(),
                            [](int v) { return v != 0; }))
                continue;

            constexpr int F_ADD = 0x01;
            constexpr int F_SUB = 0x02;
            constexpr int F_MUL = 0x04;
            constexpr int F_DIV = 0x08;
            constexpr int BAD_SHIFT = 4;

            for (int i = 0; i < a; ++i) {
                singletons[i] = 0;
                int j = dsf.minimal(i);
                int k = dsf.component_size(j);
                if (params.multiplication_only) {
                    singletons[j] = F_MUL;
                } else if (j == i && k > 2) {
                    singletons[j] |= F_ADD | F_MUL;
                } else if (j != i && k == 2) {
                    int p = grid.get()[j], q = grid.get()[i];
                    if (p < q) std::swap(p, q);

                    int v = p + q;
                    if (v > 4 && v < 2 * w - 2)
                        singletons[j] |= F_ADD;
                    else
                        singletons[j] |= F_ADD << BAD_SHIFT;

                    v = p * q;
                    int n = 0;
                    for (int f = 1; f <= w; ++f)
                        if (v % f == 0 && v / f <= w && v / f != f)
                            ++n;
                    if (n <= 2 && diff > DIFF_NORMAL)
                        singletons[j] |= F_MUL << BAD_SHIFT;
                    else
                        singletons[j] |= F_MUL;

                    v = p - q;
                    if (v < w - 1)
                        singletons[j] |= F_SUB;

                    if (p % q == 0 && 2 * (p / q) <= w)
                        singletons[j] |= F_DIV;
                }
            }

            rs.shuffle(std::span<int>(order));
            std::fill(clues.begin(), clues.end(), 0L);
            while (true) {
                bool done_something = false;
                for (int k = 0; k < 4; ++k) {
                    long clue;
                    int good;
                    switch (k) {
                    case 0:  clue = C_DIV; good = F_DIV; break;
                    case 1:  clue = C_SUB; good = F_SUB; break;
                    case 2:  clue = C_MUL; good = F_MUL; break;
                    default: clue = C_ADD; good = F_ADD; break;
                    }

                    int i = 0;
                    for (; i < a; ++i) {
                        int j = order[i];
                        if (singletons[j] & good) {
                            clues[j] = clue;
                            singletons[j] = 0;
                            break;
                        }
                    }
                    if (i == a) {
                        int bad = good << BAD_SHIFT;
                        for (i = 0; i < a; ++i) {
                            int j = order[i];
                            if (singletons[j] & bad) {
                                clues[j] = clue;
                                singletons[j] = 0;
                                break;
                            }
                        }
                    }
                    if (i < a)
                        done_something = true;
                }
                if (!done_something)
                    break;
            }

            /* Calculate clue values. */
            for (int i = 0; i < a; ++i) {
                int j = dsf.minimal(i);
                if (j == i) {
                    cluevals[j] = grid.get()[i];
                } else {
                    switch (clues[j]) {
                    case C_ADD:
                        cluevals[j] += grid.get()[i];
                        break;
                    case C_MUL:
                        cluevals[j] *= grid.get()[i];
                        break;
                    case C_SUB:
                        cluevals[j] = std::labs(cluevals[j] - grid.get()[i]);
                        break;
                    case C_DIV: {
                        int d1 = static_cast<int>(cluevals[j]);
                        int d2 = grid.get()[i];
                        if (d1 == 0 || d2 == 0)
                            cluevals[j] = 0;
                        else
                            cluevals[j] = d2 / d1 + d1 / d2;
                        break;
                    }
                    }
                }
            }

            for (int i = 0; i < a; ++i) {
                int j = dsf.minimal(i);
                if (j == i)
                    clues[j] |= cluevals[j];
            }

            if (diff > 0) {
                std::fill(soln.begin(), soln.end(), digit{0});
                int ret = run_solver(w, dsf, clues, soln.data(), diff - 1);
                if (ret <= diff - 1)
                    continue;
            }
            std::fill(soln.begin(), soln.end(), digit{0});
            int ret = run_solver(w, dsf, clues, soln.data(), diff);
            if (ret != diff)
                continue;

            break;
        }

        std::string desc = encode_block_structure(w, dsf);
        desc.push_back(',');
        for (int i = 0; i < a; ++i) {
            int j = dsf.minimal(i);
            if (j == i) {
                switch (clues[j] & CMASK) {
                case C_ADD: desc.push_back('a'); break;
                case C_SUB: desc.push_back('s'); break;
                case C_MUL: desc.push_back('m'); break;
                case C_DIV: desc.push_back('d'); break;
                }
                desc += std::to_string(clues[j] & ~CMASK);
            }
        }

        assert(std::memcmp(soln.data(), grid.get(), static_cast<std::size_t>(a)) == 0);
        std::string aux_str;
        aux_str.reserve(static_cast<std::size_t>(a + 1));
        aux_str.push_back('S');
        for (int i = 0; i < a; ++i)
            aux_str.push_back(static_cast<char>('0' + soln[i]));
        aux = std::move(aux_str);

        return desc;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.w, a = w * w;
        std::string dstr(desc);
        const char *p = dstr.c_str();
        DisjointSet dsf(a, DisjointSet::Mode::TrackMin);

        if (const char *ret = parse_block_structure(p, w, dsf))
            return ret;

        if (*p != ',')
            return "Expected ',' after block structure description";
        ++p;

        for (int i = 0; i < a; ++i) {
            if (dsf.minimal(i) == i) {
                if (*p == 'a' || *p == 'm') {
                    /* ok */
                } else if (*p == 'd' || *p == 's') {
                    if (dsf.component_size(i) != 2)
                        return "Subtraction and division blocks must have area 2";
                } else if (!*p) {
                    return "Too few clues for block structure";
                } else {
                    return "Unrecognised clue type";
                }
                ++p;
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
            }
        }
        if (*p)
            return "Too many clues for block structure";

        return nullptr;
    }

    std::vector<KeyLabel> request_keys(const GameParams &gp) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.w;
        std::vector<KeyLabel> keys;
        keys.reserve(static_cast<std::size_t>(w + 1));
        for (int i = 0; i < w; ++i) {
            int btn = (i < 9) ? ('1' + i) : ('a' + i - 9);
            keys.push_back({std::nullopt, btn});
        }
        keys.push_back({std::nullopt, '\b'});
        return keys;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.w, a = w * w;
        auto state = std::make_unique<State>();
        state->par = params;
        state->clues = std::make_shared<Clues>(w);

        std::string dstr(desc);
        const char *p = dstr.c_str();
        parse_block_structure(p, w, state->clues->dsf);

        assert(*p == ',');
        ++p;

        for (int i = 0; i < a; ++i) {
            if (state->clues->dsf.minimal(i) == i) {
                long clue = 0;
                switch (*p) {
                case 'a': clue = C_ADD; break;
                case 'm': clue = C_MUL; break;
                case 's':
                    clue = C_SUB;
                    assert(state->clues->dsf.component_size(i) == 2);
                    break;
                case 'd':
                    clue = C_DIV;
                    assert(state->clues->dsf.component_size(i) == 2);
                    break;
                default:
                    assert(!"Bad description in new_game");
                }
                ++p;
                clue |= std::atol(p);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
                state->clues->clues[i] = clue;
            } else {
                state->clues->clues[i] = 0;
            }
        }

        state->grid.resize(w, w, 0);
        state->pencil.resize(w, w, 0);
        return state;
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *aux, const char **error) const override {
        if (aux)
            return std::string(aux);

        const auto &state = static_cast<const State &>(gs);
        int w = state.par.w, a = w * w;
        std::vector<digit> soln(static_cast<std::size_t>(a), 0);

        int ret = run_solver(w, state.clues->dsf, state.clues->clues,
                             soln.data(), DIFFCOUNT - 1);

        if (ret == diff_impossible) {
            if (error) *error = "No solution exists for this puzzle";
            return std::nullopt;
        }
        if (ret == diff_ambiguous) {
            if (error) *error = "Multiple solutions exist for this puzzle";
            return std::nullopt;
        }

        std::string out;
        out.reserve(static_cast<std::size_t>(a + 1));
        out.push_back('S');
        for (int i = 0; i < a; ++i)
            out.push_back(static_cast<char>('0' + soln[i]));
        return out;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->hshow = ui->hcursor = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        auto &ui = static_cast<UI &>(gui);
        return {
            ConfigField::boolean("Keep mouse highlight after changing a pencil mark",
                                 ui.pencil_keep_highlight, "pencil-keep-highlight"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        static_cast<UI &>(gui).pencil_keep_highlight = cfg[PREF_PENCIL_KEEP_HIGHLIGHT].bval;
    }

    void changed_state(GameUI &gui, const GameState &, const GameState &new_gs) const override {
        auto &ui = static_cast<UI &>(gui);
        const auto &newstate = static_cast<const State &>(new_gs);
        if (ui.hshow && ui.hpencil && !ui.hcursor &&
            newstate.grid(ui.hx, ui.hy) != 0) {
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
        int w = state.par.w;

        button = STRIP_BUTTON_MODIFIERS(button);
        int tx = ds.from_coord(x);
        int ty = ds.from_coord(y);

        if (tx >= 0 && tx < w && ty >= 0 && ty < w) {
            if (button == LEFT_BUTTON) {
#ifdef STYLUS_BASED
                if (tx == ui.hx && ty == ui.hy) {
                    if (!ui.hshow) {
                        ui.hshow = true;
                        ui.hpencil = false;
                    } else if (!ui.hpencil && state.grid(tx, ty) == 0) {
                        ui.hpencil = true;
                    } else
#else
                if (tx == ui.hx && ty == ui.hy && ui.hshow && !ui.hpencil) {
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
                if (state.grid(tx, ty) == 0) {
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
            return from_c_move(move_cursor(button, &ui.hx, &ui.hy, w, w, false, &ui.hshow));
        }
        if (ui.hshow && button == CURSOR_SELECT) {
            ui.hpencil = !ui.hpencil;
            ui.hcursor = true;
            return MoveResult::ui_update();
        }

        if (ui.hshow &&
            ((button >= '0' && button <= '9' && button - '0' <= w) ||
             button == CURSOR_SELECT2 || button == '\b')) {
            int n = button - '0';
            if (button == CURSOR_SELECT2 || button == '\b')
                n = 0;

            if (ui.hpencil && state.grid(ui.hx, ui.hy))
                return MoveResult::none();

            if ((!ui.hpencil || n == 0) && state.grid(ui.hx, ui.hy) == n &&
                state.pencil(ui.hx, ui.hy) == 0) {
                if (!ui.hcursor) {
                    ui.hshow = false;
                    return MoveResult::ui_update();
                }
                return MoveResult::none();
            }

            std::string move;
            move.push_back((ui.hpencil && n > 0) ? 'P' : 'R');
            move += std::to_string(ui.hx) + "," + std::to_string(ui.hy) + "," + std::to_string(n);

            if (!ui.hcursor && !(ui.hpencil && ui.pencil_keep_highlight))
                ui.hshow = false;

            return MoveResult::move(std::move(move));
        }

        if (button == 'M' || button == 'm')
            return MoveResult::move("M");

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        int w = from.par.w, a = w * w;
        if (move.empty()) return nullptr;

        if (move[0] == 'S') {
            if (static_cast<int>(move.size()) != a + 1)
                return nullptr;
            auto ret = std::make_unique<State>(from);
            ret->completed = ret->cheated = true;
            for (int i = 0; i < a; ++i) {
                if (move[i + 1] < '1' || move[i + 1] > '0' + w)
                    return nullptr;
                ret->grid[i] = static_cast<digit>(move[i + 1] - '0');
                ret->pencil[i] = 0;
            }
            return ret;
        }

        if (move[0] == 'P' || move[0] == 'R') {
            std::string mstr(move);
            int x = 0, y = 0, n = 0;
            if (std::sscanf(mstr.c_str() + 1, "%d,%d,%d", &x, &y, &n) == 3 &&
                x >= 0 && x < w && y >= 0 && y < w && n >= 0 && n <= w) {
                auto ret = std::make_unique<State>(from);
                if (move[0] == 'P' && n > 0) {
                    ret->pencil(x, y) ^= 1 << n;
                } else {
                    ret->grid(x, y) = static_cast<digit>(n);
                    ret->pencil(x, y) = 0;
                    if (!ret->completed && !check_errors(*ret, nullptr))
                        ret->completed = true;
                }
                return ret;
            }
            return nullptr;
        }

        if (move[0] == 'M') {
            auto ret = std::make_unique<State>(from);
            for (int i = 0; i < a; ++i) {
                if (!ret->grid[i])
                    ret->pencil[i] = (1 << (w + 1)) - (1 << 1);
            }
            return ret;
        }

        return nullptr;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &params = static_cast<const Params &>(gp);
        DrawState ds;
        ds.tilesize = tilesize;
        x = y = ds.board_size(params.w);
    }

    void set_size(Drawing, GameDrawState &gds,
                  const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3];
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_GRID] = {0.0f, 0.0f, 0.0f};
        ret[COL_USER] = {0.0f, 0.6f * bg[1], 0.0f};
        ret[COL_HIGHLIGHT] = {0.78f * bg[0], 0.78f * bg[1], 0.78f * bg[2]};
        ret[COL_ERROR] = {1.0f, 0.0f, 0.0f};
        ret[COL_PENCIL] = {0.5f * bg[0], 0.5f * bg[1], bg[2]};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing dr,
                                                 const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.par.w;
        auto ds = std::make_unique<DrawState>();
        ds->tiles.resize(w, w, -1L);
        ds->errors.resize(w, w, 0L);
        ds->minus_sign = fallback_text(dr, kMinusSigns);
        ds->times_sign = fallback_text(dr, kTimesSigns);
        ds->divide_sign = fallback_text(dr, kDivideSigns);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = state.par.w;

        if (!ds.started) {
            int ge = ds.gridextra();
            dr.rect(ds.coord(0) - ge, ds.coord(0) - ge,
                    w * ds.tilesize + 1 + ge * 2, w * ds.tilesize + 1 + ge * 2,
                    COL_GRID);
            dr.update(0, 0, ds.board_size(w), ds.board_size(w));
            ds.started = true;
        }

        check_errors(state, &ds.errors);

        for (int y = 0; y < w; ++y) {
            for (int x = 0; x < w; ++x) {
                long tile = state.grid(x, y)
                    ? static_cast<long>(state.grid(x, y))
                    : (static_cast<long>(state.pencil(x, y)) << DF_PENCIL_SHIFT);

                if (ui.hshow && ui.hx == x && ui.hy == y)
                    tile |= (ui.hpencil ? DF_HIGHLIGHT_PENCIL : DF_HIGHLIGHT);

                if (flashtime > 0.0f &&
                    (flashtime <= kFlashTime / 3.0f ||
                     flashtime >= kFlashTime * 2.0f / 3.0f))
                    tile |= DF_HIGHLIGHT;

                tile |= ds.errors(x, y);

                if (ds.tiles(x, y) != tile) {
                    ds.tiles(x, y) = tile;
                    draw_tile(dr, ds, *state.clues, x, y, tile,
                              state.par.multiplication_only);
                }
            }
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
        if (ui.hshow) {
            int ge = ds.gridextra();
            *x = ds.border() + ui.hx * ds.tilesize + 1 + ge;
            *y = ds.border() + ui.hy * ds.tilesize + 1 + ge;
            *w = *h = ds.tilesize - 1 - 2 * ge;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *gui,
                    float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 900, gui, pw, ph);
        *x = static_cast<float>(pw) / 100.0f;
        *y = static_cast<float>(ph) / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *,
               int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.par.w;
        int ink = print_mono_colour(dr.raw(), 0);

        DrawState ds;
        ds.tilesize = tilesize;
        int border = ds.border();
        int ts = ds.tilesize;

        std::string minus_sign = fallback_text(dr, kMinusSigns);
        std::string times_sign = fallback_text(dr, kTimesSigns);
        std::string divide_sign = fallback_text(dr, kDivideSigns);

        /* Border. */
        print_line_width(dr.raw(), 3 * ts / 40);
        dr.rect_outline(border, border, w * ts, w * ts, ink);

        /* Main grid. */
        for (int x = 1; x < w; ++x) {
            print_line_width(dr.raw(), ts / 40);
            dr.line(border + x * ts, border, border + x * ts, border + w * ts, ink);
        }
        for (int y = 1; y < w; ++y) {
            print_line_width(dr.raw(), ts / 40);
            dr.line(border, border + y * ts, border + w * ts, border + y * ts, ink);
        }

        /* Thick lines between cells. */
        print_line_width(dr.raw(), 3 * ts / 40);
        outline_block_structure(dr, ds, w, state.clues->dsf, ink);

        /* Clues. */
        for (int y = 0; y < w; ++y) {
            for (int x = 0; x < w; ++x) {
                if (state.clues->dsf.minimal(y * w + x) == y * w + x) {
                    long clue = state.clues->clues[y * w + x];
                    long cluetype = clue & CMASK, clueval = clue & ~CMASK;
                    int size = state.clues->dsf.component_size(y * w + x);
                    std::string str = std::to_string(clueval);
                    if (size != 1) {
                        if (cluetype == C_ADD) str += "+";
                        else if (cluetype == C_SUB) str += minus_sign;
                        else if (cluetype == C_MUL) str += times_sign;
                        else str += divide_sign;
                    }
                    dr.text(border + x * ts + 5 * ts / 80,
                            border + y * ts + 20 * ts / 80,
                            FONT_VARIABLE, ts / 4,
                            ALIGN_VNORMAL | ALIGN_HLEFT, ink, str);
                }
            }
        }

        /* Numbers for the solution, if any. */
        for (int y = 0; y < w; ++y) {
            for (int x = 0; x < w; ++x) {
                if (state.grid(x, y)) {
                    char str[2] = { static_cast<char>(state.grid(x, y) + '0'), '\0' };
                    dr.text(border + x * ts + ts / 2,
                            border + y * ts + ts / 2,
                            FONT_VARIABLE, ts / 2,
                            ALIGN_VCENTRE | ALIGN_HCENTRE, ink, str);
                }
            }
        }
    }
};

} // namespace puzzles::keen_game

PUZZLES_REGISTER_GAME(keen, puzzles::keen_game::KeenGame)

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::keen_game;
    KeenGame game;
    const char *progname = argv[0];
    char *id = nullptr;
    bool grade = false;
    bool really_show_working = false;

    while (--argc > 0) {
        char *p = *++argv;
        if (std::strcmp(p, "-v") == 0) {
            really_show_working = true;
        } else if (std::strcmp(p, "-g") == 0) {
            grade = true;
        } else if (*p == '-') {
            std::fprintf(stderr, "%s: unrecognised option `%s'\n", progname, p);
            return 1;
        } else {
            id = p;
        }
    }

    if (!id) {
        std::fprintf(stderr, "usage: %s [-g | -v] <game_id>\n", progname);
        return 1;
    }

    char *desc = std::strchr(id, ':');
    if (!desc) {
        std::fprintf(stderr, "%s: game id expects a colon in it\n", progname);
        return 1;
    }
    *desc++ = '\0';

    auto gp = game.default_params();
    auto &p = static_cast<Params &>(*gp);
    game.decode_params(p, id);
    if (const char *err = game.validate_desc(p, desc)) {
        std::fprintf(stderr, "%s: %s\n", progname, err);
        return 1;
    }

    auto gs = game.new_game(nullptr, p, desc);
    auto &s = static_cast<State &>(*gs);

    int ret = -1;
    int diff = 0;
    solver_show_working = 0;
    for (; diff < DIFFCOUNT; ++diff) {
        s.grid.fill(0);
        ret = run_solver(p.w, s.clues->dsf, s.clues->clues, s.grid.data(), diff);
        if (ret <= diff)
            break;
    }

    if (diff == DIFFCOUNT) {
        if (grade)
            std::printf("Difficulty rating: ambiguous\n");
        else
            std::printf("Unable to find a unique solution\n");
    } else if (grade) {
        if (ret == diff_impossible)
            std::printf("Difficulty rating: impossible (no solution exists)\n");
        else
            std::printf("Difficulty rating: %s\n", kDiffNames[ret]);
    } else {
        solver_show_working = really_show_working ? 1 : 0;
        s.grid.fill(0);
        ret = run_solver(p.w, s.clues->dsf, s.clues->clues, s.grid.data(), diff);
        if (ret != diff) {
            std::printf("Puzzle is inconsistent\n");
        } else {
            for (int y = 0; y < p.w; ++y) {
                for (int x = 0; x < p.w; ++x)
                    std::printf("%s%c", x > 0 ? " " : "", '0' + s.grid(x, y));
                std::putchar('\n');
            }
        }
    }

    return 0;
}

#endif
