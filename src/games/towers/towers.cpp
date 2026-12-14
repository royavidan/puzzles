/*
 * towers.cpp: the puzzle also known as 'Skyscrapers'.
 */

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"
#include "latin.h"

#undef cubepos
#undef cube
#undef gridpos
#undef grid

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

namespace puzzles::towers_game {

enum Difficulty {
    DIFF_EASY,
    DIFF_HARD,
    DIFF_EXTREME,
    DIFF_UNREASONABLE,
    DIFFCOUNT
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {
    "Easy", "Hard", "Extreme", "Unreasonable"
};
constexpr std::array<char, DIFFCOUNT> kDiffChars = {'e', 'h', 'x', 'u'};
constexpr const char *kDiffConfig = ":Easy:Hard:Extreme:Unreasonable";

enum Colour {
    COL_BACKGROUND,
    COL_GRID,
    COL_USER,
    COL_HIGHLIGHT,
    COL_ERROR,
    COL_PENCIL,
    COL_DONE,
    NCOLOURS
};

enum PrefItem {
    PREF_PENCIL_KEEP_HIGHLIGHT,
    PREF_APPEARANCE,
    N_PREF_ITEMS
};

constexpr int kPreferredTileSize = 48;
constexpr float kFlashTime = 0.4f;

constexpr int  kDfPencilShift     = 16;
constexpr long kDfClueDone        = 0x10000L;
constexpr long kDfError           = 0x8000L;
constexpr long kDfHighlight       = 0x4000L;
constexpr long kDfHighlightPencil = 0x2000L;
constexpr long kDfImmutable       = 0x1000L;
constexpr long kDfPlayArea        = 0x0800L;
constexpr long kDfDigitMask       = 0x00FFL;

#ifdef STANDALONE_SOLVER
constexpr std::array<const char *, 4> kCluePosNames = {
    "above column", "below column", "left of row", "right of row"
};
#endif

struct Params : Cloneable<Params, GameParams> {
    int w = 5;
    int diff = DIFF_EASY;

    Params() = default;
    Params(int w_, int diff_) : w(w_), diff(diff_) {}
};

struct Clues {
    int w = 0;
    std::vector<int> clues;   // 4 * w: top, bottom, left, right
    Grid2D<digit> immutable;  // w * w
};

struct State : Cloneable<State, GameState> {
    Params par;
    std::shared_ptr<const Clues> clues;
    std::vector<uint8_t> clues_done; // 4 * w
    Grid2D<digit> grid;              // w * w
    Grid2D<int> pencil;              // w * w: bitmaps using bits 1<<1..1<<n
    bool completed = false;
    bool cheated = false;
};

struct UI : GameUI {
    int hx = 0;
    int hy = 0;
    bool hpencil = false;
    bool hshow = false;
    bool hcursor = false;
    int three_d = 1;
    bool pencil_keep_highlight = false;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    std::vector<long> tiles;    // (w+2)*(w+2) temp space
    std::vector<long> drawn;    // (w+2)*(w+2)*4: current drawn data
    std::vector<uint8_t> errtmp;

    static int border_for(int ts) noexcept { return ts * 9 / 8; }
    int border() const noexcept { return border_for(tilesize); }
    int coord(int c) const noexcept { return c * tilesize + border(); }
    int from_coord(int c) const noexcept { return (c + tilesize - border()) / tilesize - 1; }
    int x_3d_disp(int height, int w) const noexcept { return height * tilesize / (8 * w); }
    int y_3d_disp(int height, int w) const noexcept { return height * tilesize / (4 * w); }
};

namespace {

constexpr std::array<std::pair<int, int>, 7> kPresets = {{
    {4, DIFF_EASY},
    {5, DIFF_EASY},
    {5, DIFF_HARD},
    {6, DIFF_EASY},
    {6, DIFF_HARD},
    {6, DIFF_EXTREME},
    {6, DIFF_UNREASONABLE},
}};

inline void start_step(int &start, int &step, int index, int w) noexcept {
    if (index < w) {
        start = index;
        step = w;
    } else if (index < 2 * w) {
        start = (w - 1) * w + (index - w);
        step = -w;
    } else if (index < 3 * w) {
        start = w * (index - 2 * w);
        step = 1;
    } else {
        start = w * (index - 3 * w) + (w - 1);
        step = -1;
    }
}

inline void c_start_step(int &start, int &step, int index, int w) noexcept {
    start_step(start, step, (index + 2 * w) % (4 * w), w);
}

inline void clue_pos(int &x, int &y, int index, int w) noexcept {
    if (index < w) {
        x = index;
        y = -1;
    } else if (index < 2 * w) {
        x = index - w;
        y = w;
    } else if (index < 3 * w) {
        x = -1;
        y = index - 2 * w;
    } else {
        x = w;
        y = index - 3 * w;
    }
}

struct SolverCtx {
    int w = 0;
    int diff = 0;
    bool started = false;
    const int *clues = nullptr;
    std::vector<long> iscratch;
    std::vector<int> dscratch;
};

int solver_easy(struct latin_solver *solver, void *vctx) {
    auto *ctx = static_cast<SolverCtx *>(vctx);
    int w = ctx->w;
    int ret = 0;
#ifdef STANDALONE_SOLVER
    char prefix[256];
#endif

    if (!ctx->started) {
        ctx->started = true;
        for (int c = 0; c < 3 * w; c = (c == w - 1 ? 2 * w : c + 1)) {
            int c2 = c + w;
            if (ctx->clues[c] && ctx->clues[c2] && ctx->clues[c] + ctx->clues[c2] == w + 1) {
                int start = 0, step = 0, cstart = 0, cstep = 0;
                start_step(start, step, c, w);
                c_start_step(cstart, cstep, c, w);
                int pos = start + (ctx->clues[c] - 1) * step;
                int cpos = cstart + (ctx->clues[c] - 1) * cstep;
                if (solver->cube[cpos * w + w - 1]) {
#ifdef STANDALONE_SOLVER
                    if (solver_show_working) {
                        std::printf("%*sfacing clues on %s %d are maximal:\n",
                                    solver_recurse_depth * 4, "",
                                    c >= 2 * w ? "row" : "column", c % w + 1);
                        std::printf("%*s  placing %d at (%d,%d)\n",
                                    solver_recurse_depth * 4, "",
                                    w, pos % w + 1, pos / w + 1);
                    }
#endif
                    latin_solver_place(solver, pos % w, pos / w, w);
                    ret = 1;
                } else {
                    ret = -1;
                }
            }
        }
        if (ret) return ret;
    }

    for (int c = 0; c < 4 * w; ++c) {
        int clue = ctx->clues[c];
        if (!clue) continue;
        int start = 0, step = 0, cstart = 0, cstep = 0;
        start_step(start, step, c, w);
        c_start_step(cstart, cstep, c, w);

        std::fill(ctx->dscratch.begin(), ctx->dscratch.begin() + w, w);
        for (int i = 0; i < w; ++i)
            if (solver->grid[start + i * step])
                ctx->dscratch[solver->grid[start + i * step] - 1] = i;

        int n = 0, furthest = w;
        for (int i = w; i >= 1; --i) {
            if (ctx->dscratch[i - 1] == w) {
                break;
            } else if (ctx->dscratch[i - 1] < furthest) {
                furthest = ctx->dscratch[i - 1];
                ++n;
            }
        }
        if (clue == n + 1 && furthest > 1) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working)
                std::snprintf(prefix, sizeof(prefix), "%*sclue %s %d is nearly filled:\n",
                              solver_recurse_depth * 4, "", kCluePosNames[c / w], c % w + 1);
            else
                prefix[0] = '\0';
#endif
            int j = furthest - 1;
            for (int i = 1; i <= w && j > 0; ++i) {
                if (ctx->dscratch[i - 1] < w && ctx->dscratch[i - 1] >= furthest)
                    continue;
                --j;
                if (solver->cube[cstart * w + i - 1]) {
#ifdef STANDALONE_SOLVER
                    if (solver_show_working) {
                        std::printf("%s%*s  ruling out %d at (%d,%d)\n",
                                    prefix, solver_recurse_depth * 4, "",
                                    i, start % w + 1, start / w + 1);
                        prefix[0] = '\0';
                    }
#endif
                    solver->cube[cstart * w + i - 1] = 0;
                    ret = 1;
                }
            }
        }
        if (ret) return ret;

#ifdef STANDALONE_SOLVER
        if (solver_show_working)
            std::snprintf(prefix, sizeof(prefix), "%*slower bounds for clue %s %d:\n",
                          solver_recurse_depth * 4, "", kCluePosNames[c / w], c % w + 1);
        else
            prefix[0] = '\0';
#endif
        int i = 0;
        for (int nv = w; nv > 0; --nv) {
            if (ctx->dscratch[nv - 1] < w) {
                int m = nv + 1;
                for (; m < w; ++m)
                    if (ctx->dscratch[m] < ctx->dscratch[nv - 1])
                        break;
                if (m < w) continue;
            }
            for (int j = 0; j < clue - i - 1; ++j) {
                if (solver->cube[(cstart + j * cstep) * w + nv - 1]) {
#ifdef STANDALONE_SOLVER
                    if (solver_show_working) {
                        int pos = start + j * step;
                        std::printf("%s%*s  ruling out %d at (%d,%d)\n",
                                    prefix, solver_recurse_depth * 4, "",
                                    nv, pos % w + 1, pos / w + 1);
                        prefix[0] = '\0';
                    }
#endif
                    solver->cube[(cstart + j * cstep) * w + nv - 1] = 0;
                    ret = 1;
                }
            }
            ++i;
        }
    }

    return ret;
}

int solver_hard(struct latin_solver *solver, void *vctx) {
    auto *ctx = static_cast<SolverCtx *>(vctx);
    int w = ctx->w;
#ifdef STANDALONE_SOLVER
    char prefix[256];
#endif

    for (int c = 0; c < 4 * w; ++c) {
        int clue = ctx->clues[c];
        if (!clue) continue;
        int start = 0, step = 0;
        c_start_step(start, step, c, w);

        std::fill(ctx->iscratch.begin(), ctx->iscratch.end(), 0L);

        int i = 0;
        ctx->dscratch[0] = 0;
        int best = 0, n = 0;
        long bitmap = 0;

        while (true) {
            if (i < w) {
                int limit = (n == clue ? best : w);
                int pos = start + step * i;
                int j = ctx->dscratch[i] + 1;
                for (; j <= limit; ++j) {
                    if (bitmap & (1L << j)) continue;
                    if (!solver->cube[pos * w + j - 1]) continue;
                    break;
                }
                if (j > limit) {
                    --i;
                    if (i < 0) break;
                    bitmap &= ~(1L << ctx->dscratch[i]);
                    if (ctx->dscratch[i] == best) {
                        --n;
                        best = 0;
                        for (int k = 0; k < i; ++k)
                            if (best < ctx->dscratch[k])
                                best = ctx->dscratch[k];
                    }
                } else {
                    bitmap |= 1L << j;
                    ctx->dscratch[i++] = j;
                    if (j > best) {
                        best = j;
                        ++n;
                    }
                    ctx->dscratch[i] = 0;
                }
            } else {
                if (n == clue) {
                    for (int j = 0; j < w; ++j)
                        ctx->iscratch[j] |= 1L << ctx->dscratch[j];
                }
                --i;
                bitmap &= ~(1L << ctx->dscratch[i]);
                if (ctx->dscratch[i] == best) {
                    --n;
                    best = 0;
                    for (int k = 0; k < i; ++k)
                        if (best < ctx->dscratch[k])
                            best = ctx->dscratch[k];
                }
            }
        }

#ifdef STANDALONE_SOLVER
        if (solver_show_working)
            std::snprintf(prefix, sizeof(prefix), "%*sexhaustive analysis of clue %s %d:\n",
                          solver_recurse_depth * 4, "", kCluePosNames[c / w], c % w + 1);
        else
            prefix[0] = '\0';
#endif
        int ret = 0;
        for (int k = 0; k < w; ++k) {
            int pos = start + step * k;
            for (int j = 1; j <= w; ++j) {
                if (solver->cube[pos * w + j - 1] && !(ctx->iscratch[k] & (1L << j))) {
#ifdef STANDALONE_SOLVER
                    if (solver_show_working) {
                        std::printf("%s%*s  ruling out %d at (%d,%d)\n",
                                    prefix, solver_recurse_depth * 4, "",
                                    j, pos / w + 1, pos % w + 1);
                        prefix[0] = '\0';
                    }
#endif
                    solver->cube[pos * w + j - 1] = 0;
                    ret = 1;
                }
            }
            if (ret) return ret;
        }
    }

    return 0;
}

constexpr usersolver_t kTowersSolvers[DIFFCOUNT] = {
    solver_easy, solver_hard, nullptr, nullptr
};

bool towers_valid(struct latin_solver *solver, void *vctx) {
    auto *ctx = static_cast<SolverCtx *>(vctx);
    int w = ctx->w;
    for (int c = 0; c < 4 * w; ++c) {
        int clue = ctx->clues[c];
        if (!clue) continue;
        int start = 0, step = 0;
        start_step(start, step, c, w);
        int n = 0, best = 0;
        for (int i = 0; i < w; ++i) {
            if (solver->grid[start + i * step] > best) {
                best = solver->grid[start + i * step];
                ++n;
            }
        }
        if (n != clue) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working)
                std::printf("%*sclue %s %d is violated\n",
                            solver_recurse_depth * 4, "", kCluePosNames[c / w], c % w + 1);
#endif
            return false;
        }
    }
    return true;
}

int run_solver(int w, const int *clues, digit *soln, int maxdiff) {
    SolverCtx ctx;
    ctx.w = w;
    ctx.diff = maxdiff;
    ctx.clues = clues;
    ctx.started = false;
    ctx.iscratch.assign(static_cast<std::size_t>(w), 0L);
    ctx.dscratch.assign(static_cast<std::size_t>(w + 1), 0);

    return latin_solver(soln, w, maxdiff,
                        DIFF_EASY, DIFF_HARD, DIFF_EXTREME,
                        DIFF_EXTREME, DIFF_UNREASONABLE,
                        kTowersSolvers, towers_valid, &ctx, nullptr, nullptr);
}

void legacy_prefs_override(UI &ui_out) {
    static bool initialised = false;
    static int three_d = -1;
    if (!initialised) {
        initialised = true;
        three_d = getenv_bool("TOWERS_2D", -1);
    }
    if (three_d != -1)
        ui_out.three_d = three_d;
}

bool check_errors(const State &st, std::vector<uint8_t> *errors) {
    int w = st.par.w;
    int W = w + 2;
    const auto &clues = st.clues->clues;
    bool errs = false;

    assert(w < 32);

    if (errors)
        std::fill(errors->begin(), errors->end(), 0);

    for (int y = 0; y < w; ++y) {
        unsigned long mask = 0, errmask = 0;
        for (int x = 0; x < w; ++x) {
            unsigned long bit = 1UL << st.grid(x, y);
            errmask |= (mask & bit);
            mask |= bit;
        }
        if (mask != (1UL << (w + 1)) - (1UL << 1)) {
            errs = true;
            errmask &= ~1UL;
            if (errors) {
                for (int x = 0; x < w; ++x)
                    if (errmask & (1UL << st.grid(x, y)))
                        (*errors)[(y + 1) * W + (x + 1)] = 1;
            }
        }
    }

    for (int x = 0; x < w; ++x) {
        unsigned long mask = 0, errmask = 0;
        for (int y = 0; y < w; ++y) {
            unsigned long bit = 1UL << st.grid(x, y);
            errmask |= (mask & bit);
            mask |= bit;
        }
        if (mask != (1UL << (w + 1)) - (1UL << 1)) {
            errs = true;
            errmask &= ~1UL;
            if (errors) {
                for (int y = 0; y < w; ++y)
                    if (errmask & (1UL << st.grid(x, y)))
                        (*errors)[(y + 1) * W + (x + 1)] = 1;
            }
        }
    }

    for (int i = 0; i < 4 * w; ++i) {
        if (!clues[i]) continue;
        int start = 0, step = 0;
        start_step(start, step, i, w);
        int best = 0, n = 0;
        for (int j = 0; j < w; ++j) {
            int number = st.grid[start + j * step];
            if (!number) break;
            if (number > best) {
                best = number;
                ++n;
            }
        }
        if (n > clues[i] || (best == w && n < clues[i]) || (best < w && n == clues[i])) {
            if (errors) {
                int cx = 0, cy = 0;
                clue_pos(cx, cy, i, w);
                (*errors)[(cy + 1) * W + (cx + 1)] = 1;
            }
            errs = true;
        }
    }

    return errs;
}

int clue_index(const State &st, int x, int y) noexcept {
    int w = st.par.w;
    if (x == -1 || x == w)
        return w * (x == -1 ? 2 : 3) + y;
    if (y == -1 || y == w)
        return (y == -1 ? 0 : w) + x;
    return -1;
}

bool is_clue(const State &st, int x, int y) noexcept {
    int w = st.par.w;
    if (((x == -1 || x == w) && y >= 0 && y < w) ||
        ((y == -1 || y == w) && x >= 0 && x < w)) {
        if (st.clues->clues[clue_index(st, x, y)] & kDfDigitMask)
            return true;
    }
    return false;
}

void draw_tile(Drawing dr, const DrawState &ds, const UI &ui,
               const Clues &clues, int x, int y, long tile) {
    int w = clues.w;
    int ts = ds.tilesize;
    int tx = ds.coord(x), ty = ds.coord(y);
    int bg = (tile & kDfHighlight) ? COL_HIGHLIGHT : COL_BACKGROUND;

    if (ui.three_d && (tile & kDfPlayArea) && (tile & kDfDigitMask)) {
        int xoff = ds.x_3d_disp(static_cast<int>(tile & kDfDigitMask), w);
        int yoff = ds.y_3d_disp(static_cast<int>(tile & kDfDigitMask), w);

        std::array<int, 8> left_face = {
            tx,          ty - 1,
            tx,          ty + ts - 1,
            tx + xoff,   ty + ts - 1 - yoff,
            tx + xoff,   ty - 1 - yoff
        };
        dr.polygon(left_face, bg, COL_GRID);

        std::array<int, 8> bottom_face = {
            tx + ts,        ty + ts - 1,
            tx,             ty + ts - 1,
            tx + xoff,      ty + ts - 1 - yoff,
            tx + ts + xoff, ty + ts - 1 - yoff
        };
        dr.polygon(bottom_face, bg, COL_GRID);

        tx += xoff;
        ty -= yoff;
    }

    dr.rect(tx, ty, ts, ts, bg);

    if (tile & kDfHighlightPencil) {
        std::array<int, 6> pcoords = {
            tx, ty,
            tx + ts / 2, ty,
            tx, ty + ts / 2
        };
        dr.polygon(pcoords, COL_HIGHLIGHT, COL_HIGHLIGHT);
    }

    if (tile & kDfPlayArea) {
        std::array<int, 8> bcoords = {
            tx,      ty - 1,
            tx + ts, ty - 1,
            tx + ts, ty + ts - 1,
            tx,      ty + ts - 1
        };
        dr.polygon(bcoords, -1, COL_GRID);
    }

    char str[2] = {0, '\0'};
    if (tile & kDfDigitMask) {
        str[0] = static_cast<char>((tile & kDfDigitMask) + '0');
        int color = COL_USER;
        if (tile & kDfError)                      color = COL_ERROR;
        else if (tile & kDfClueDone)              color = COL_DONE;
        else if (x < 0 || y < 0 || x >= w || y >= w) color = COL_GRID;
        else if (tile & kDfImmutable)             color = COL_GRID;

        dr.text(tx + ts / 2, ty + ts / 2, FONT_VARIABLE,
                (tile & kDfPlayArea) ? ts / 2 : ts * 2 / 5,
                ALIGN_VCENTRE | ALIGN_HCENTRE, color, str);
    } else {
        int npencil = 0;
        for (int i = 1; i <= w; ++i)
            if (tile & (1L << (i + kDfPencilShift)))
                ++npencil;

        if (npencil) {
            constexpr int minph = 2;
            int pl = tx + (ui.three_d ? ds.x_3d_disp(w, w) : 0);
            int pr = tx + ts;
            int pt = ty;
            int pb = ty + ts - (ui.three_d ? ds.y_3d_disp(w, w) : 0);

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

            pl = pl + (pr - pl - fontsize * pw) / 2;
            pt = pt + (pb - pt - fontsize * ph) / 2;

            for (int i = 1, j = 0; i <= w; ++i) {
                if (tile & (1L << (i + kDfPencilShift))) {
                    int dx = j % pw, dy = j / pw;
                    str[0] = static_cast<char>(i + '0');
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

struct CDeleter {
    void operator()(void *p) const noexcept { sfree(p); }
};

} // namespace

class TowersGame final : public Game {
public:
    const char *name() const override { return "Towers"; }
    const char *winhelp_topic() const override { return "games.towers"; }
    const char *htmlhelp_topic() const override { return "towers"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_prefs() const override { return true; }
    bool has_request_keys() const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    bool wants_statusbar() const override { return false; }
    int flags() const override { return REQUIRE_RBUTTON | REQUIRE_NUMPAD; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(5, DIFF_EASY);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &[w, diff] : kPresets) {
            std::string title = std::to_string(w) + "x" + std::to_string(w) + " " + kDiffNames[diff];
            out.push_back({std::move(title), std::make_unique<Params>(w, diff)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string buf(sv);
        const char *p = buf.c_str();
        ret.w = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;

        if (*p == 'd') {
            ++p;
            ret.diff = DIFFCOUNT + 1;
            if (*p) {
                for (int i = 0; i < DIFFCOUNT; ++i)
                    if (*p == kDiffChars[i])
                        ret.diff = i;
                ++p;
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string out = std::to_string(p.w);
        if (full) {
            out.push_back('d');
            out.push_back(kDiffChars[p.diff]);
        }
        return out;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Grid size", p.w),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            cfg[1].selected);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 3 || p.w > 9)
            return "Grid size must be between 3 and 9";
        if (p.diff >= DIFFCOUNT)
            return "Unknown difficulty rating";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, a = w * w;
        int diff = p.diff;
        if (diff > DIFF_HARD && w <= 3)
            diff = DIFF_HARD;

        std::vector<digit> grid(static_cast<std::size_t>(a));
        std::vector<digit> soln(static_cast<std::size_t>(a));
        std::vector<digit> soln2(static_cast<std::size_t>(a));
        std::vector<int> clues(static_cast<std::size_t>(4 * w));
        std::vector<int> order(static_cast<std::size_t>(std::max(4 * w, a)));

        while (true) {
            {
                std::unique_ptr<digit, CDeleter> raw(latin_generate(w, rs.raw()));
                std::memcpy(grid.data(), raw.get(), static_cast<std::size_t>(a));
            }

            for (int i = 0; i < 4 * w; ++i) {
                int start = 0, step = 0;
                start_step(start, step, i, w);
                int k = 0, best = 0;
                for (int j = 0; j < w; ++j) {
                    if (grid[start + j * step] > best) {
                        best = grid[start + j * step];
                        ++k;
                    }
                }
                clues[i] = k;
            }

            soln = grid;

            if (diff == DIFF_EASY && w <= 5) {
                std::fill(soln2.begin(), soln2.end(), 0);
                if (run_solver(w, clues.data(), soln2.data(), diff) > diff)
                    continue;
            }

            std::iota(order.begin(), order.begin() + a, 0);
            rs.shuffle(std::span<int>(order.data(), static_cast<std::size_t>(a)));
            for (int i = 0; i < a; ++i) {
                int j = order[i];
                soln2 = grid;
                soln2[j] = 0;
                if (run_solver(w, clues.data(), soln2.data(), diff) <= diff)
                    grid[j] = 0;
            }

            if (diff > DIFF_EASY) {
                std::iota(order.begin(), order.begin() + 4 * w, 0);
                rs.shuffle(std::span<int>(order.data(), static_cast<std::size_t>(4 * w)));
                for (int i = 0; i < 4 * w; ++i) {
                    int j = order[i];
                    int clue = clues[j];
                    soln2 = grid;
                    clues[j] = 0;
                    if (run_solver(w, clues.data(), soln2.data(), diff) > diff)
                        clues[j] = clue;
                }
            }

            soln2 = grid;
            if (run_solver(w, clues.data(), soln2.data(), diff) != diff)
                continue;
            break;
        }

        std::string desc;
        for (int i = 0; i < 4 * w; ++i) {
            if (i > 0) desc.push_back('/');
            if (clues[i]) desc += std::to_string(clues[i]);
        }

        bool any_given = std::any_of(grid.begin(), grid.end(), [](digit d) { return d != 0; });
        if (any_given) {
            int run = 0;
            desc.push_back(',');
            for (int i = 0; i <= a; ++i) {
                int n = (i < a) ? grid[i] : -1;
                if (n == 0) {
                    ++run;
                } else {
                    if (run > 0) {
                        while (run > 0) {
                            int thisrun = std::min(run, 26);
                            desc.push_back(static_cast<char>(thisrun - 1 + 'a'));
                            run -= thisrun;
                        }
                    } else if (i > 0 && n > 0) {
                        desc.push_back('_');
                    }
                    if (n > 0) desc += std::to_string(n);
                    run = 0;
                }
            }
        }

        std::string aux_str;
        aux_str.reserve(static_cast<std::size_t>(a + 1));
        aux_str.push_back('S');
        for (int i = 0; i < a; ++i)
            aux_str.push_back(static_cast<char>('0' + soln[i]));
        aux = std::move(aux_str);

        return desc;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &par = static_cast<const Params &>(gp);
        int w = par.w, a = w * w;
        std::string dstr(desc);
        const char *p = dstr.c_str();

        for (int i = 0; i < 4 * w; ++i) {
            if (!*p) return "Too few clues for grid size";
            if (i > 0) {
                if (*p != '/') return "Expected commas between clues";
                ++p;
            }
            if (std::isdigit(static_cast<unsigned char>(*p))) {
                int clue = std::atoi(p);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
                if (clue <= 0 || clue > w)
                    return "Clue number out of range";
            }
        }
        if (*p == '/') return "Too many clues for grid size";

        if (*p == ',') {
            int squares = 0;
            ++p;
            while (*p) {
                int c = *p++;
                if (c >= 'a' && c <= 'z') {
                    squares += c - 'a' + 1;
                } else if (c == '_') {
                } else if (c > '0' && c <= '9') {
                    int val = std::atoi(p - 1);
                    if (val < 1 || val > w)
                        return "Out-of-range number in grid description";
                    ++squares;
                    while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
                } else {
                    return "Invalid character in game description";
                }
            }
            if (squares < a) return "Not enough data to fill grid";
            if (squares > a) return "Too much data to fit in grid";
        }

        if (*p) return "Rubbish at end of game description";
        return nullptr;
    }

    std::vector<KeyLabel> request_keys(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::vector<KeyLabel> keys;
        keys.reserve(static_cast<std::size_t>(p.w + 1));
        for (int i = 0; i < p.w; ++i)
            keys.push_back({std::nullopt, (i < 9) ? ('1' + i) : ('a' + i - 9)});
        keys.push_back({std::nullopt, '\b'});
        return keys;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &par = static_cast<const Params &>(gp);
        int w = par.w, a = w * w;
        auto st = std::make_unique<State>();
        st->par = par;

        auto cl = std::make_shared<Clues>();
        cl->w = w;
        cl->clues.assign(static_cast<std::size_t>(4 * w), 0);
        cl->immutable.resize(w, w, 0);

        st->grid.resize(w, w, 0);
        st->pencil.resize(w, w, 0);
        st->clues_done.assign(static_cast<std::size_t>(4 * w), 0);

        std::string dstr(desc);
        const char *p = dstr.c_str();
        for (int i = 0; i < 4 * w; ++i) {
            if (i > 0) {
                assert(*p == '/');
                ++p;
            }
            if (*p && std::isdigit(static_cast<unsigned char>(*p))) {
                cl->clues[i] = std::atoi(p);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
            } else {
                cl->clues[i] = 0;
            }
        }

        if (*p == ',') {
            int pos = 0;
            ++p;
            while (*p) {
                int c = *p++;
                if (c >= 'a' && c <= 'z') {
                    pos += c - 'a' + 1;
                } else if (c == '_') {
                } else if (c > '0' && c <= '9') {
                    int val = std::atoi(p - 1);
                    assert(val >= 1 && val <= w);
                    assert(pos < a);
                    st->grid[pos] = cl->immutable[pos] = static_cast<digit>(val);
                    ++pos;
                    while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
                } else {
                    assert(!"Corrupt game description");
                }
            }
            assert(pos == a);
        }
        assert(!*p);

        st->clues = std::move(cl);
        return st;
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *aux, const char **error) const override {
        if (aux)
            return std::string(aux);

        const auto &st = static_cast<const State &>(gs);
        int w = st.par.w, a = w * w;
        std::vector<digit> soln(st.clues->immutable.begin(), st.clues->immutable.end());

        int ret = run_solver(w, st.clues->clues.data(), soln.data(), DIFFCOUNT - 1);
        if (ret == diff_impossible) {
            *error = "No solution exists for this puzzle";
            return std::nullopt;
        }
        if (ret == diff_ambiguous) {
            *error = "Multiple solutions exist for this puzzle";
            return std::nullopt;
        }

        std::string out;
        out.reserve(static_cast<std::size_t>(a + 1));
        out.push_back('S');
        for (int i = 0; i < a; ++i)
            out.push_back(static_cast<char>('0' + soln[i]));
        return out;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.par.w;
        std::string ret;
        ret.reserve(static_cast<std::size_t>(2 * w * w + 10 * w + 8));

        auto clue_ch = [](int c) -> char { return c ? static_cast<char>('0' + c) : ' '; };

        ret += "  ";
        for (int x = 0; x < w; ++x) {
            ret.push_back(' ');
            ret.push_back(clue_ch(st.clues->clues[x]));
        }
        ret.push_back('\n');
        ret.push_back('\n');

        for (int y = 0; y < w; ++y) {
            ret.push_back(clue_ch(st.clues->clues[y + 2 * w]));
            ret.push_back(' ');
            for (int x = 0; x < w; ++x) {
                ret.push_back(' ');
                ret.push_back(clue_ch(st.grid(x, y)));
            }
            ret += "  ";
            ret.push_back(clue_ch(st.clues->clues[y + 3 * w]));
            ret.push_back('\n');
        }

        ret.push_back('\n');
        ret += "  ";
        for (int x = 0; x < w; ++x) {
            ret.push_back(' ');
            ret.push_back(clue_ch(st.clues->clues[x + w]));
        }
        ret.push_back('\n');
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->hshow = ui->hcursor = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        ui->three_d = 1;
        ui->pencil_keep_highlight = false;
        legacy_prefs_override(*ui);
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        auto &ui = static_cast<UI &>(gui);
        return {
            ConfigField::boolean("Keep mouse highlight after changing a pencil mark",
                                 ui.pencil_keep_highlight, "pencil-keep-highlight"),
            ConfigField::choices("Puzzle appearance", ":2D:3D",
                                 ui.three_d, "appearance", ":2d:3d"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        auto &ui = static_cast<UI &>(gui);
        ui.pencil_keep_highlight = cfg[PREF_PENCIL_KEEP_HIGHLIGHT].bval;
        ui.three_d = cfg[PREF_APPEARANCE].selected;
    }

    void changed_state(GameUI &gui, const GameState &, const GameState &new_gs) const override {
        auto &ui = static_cast<UI &>(gui);
        const auto &newst = static_cast<const State &>(new_gs);
        if (ui.hshow && ui.hpencil && !ui.hcursor && newst.grid(ui.hx, ui.hy) != 0)
            ui.hshow = false;
    }

    const char *current_key_label(const GameUI &gui, const GameState &, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        if (ui.hshow && button == CURSOR_SELECT)
            return ui.hpencil ? "Ink" : "Pencil";
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui, const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int w = st.par.w;
        int ts = ds.tilesize;
        bool shift_or_control = (button & (MOD_SHFT | MOD_CTRL)) != 0;

        button = STRIP_BUTTON_MODIFIERS(button);
        int tx = ds.from_coord(x);
        int ty = ds.from_coord(y);

        if (ui.three_d) {
            for (int dy = 0; dy <= 1; ++dy) {
                for (int dx = 0; dx >= -1; --dx) {
                    int cx = tx + dx, cy = ty + dy;
                    if (cx >= 0 && cx < w && cy >= 0 && cy < w) {
                        int height = st.grid(cx, cy);
                        int bx = ds.coord(cx), by = ds.coord(cy);
                        int ox = bx + ds.x_3d_disp(height, w);
                        int oy = by - ds.y_3d_disp(height, w);
                        if ((x - ox >= 0 && x - ox < ts && y - oy >= 0 && y - oy < ts) ||
                            (ox > bx && x >= bx && x <= ox && y <= by &&
                             (by - y) * (ox - bx) <= (by - oy) * (x - bx)) ||
                            (ox > bx && x >= bx + ts && x <= ox + ts && y >= oy + ts &&
                             (by - y + ts) * (ox - bx) >= (by - oy) * (x - bx - ts))) {
                            tx = cx;
                            ty = cy;
                        }
                    }
                }
            }
        }

        if (tx >= 0 && tx < w && ty >= 0 && ty < w) {
            if (button == LEFT_BUTTON) {
#ifdef STYLUS_BASED
                if (tx == ui.hx && ty == ui.hy) {
                    if (!ui.hshow) {
                        ui.hshow = true;
                        ui.hpencil = false;
                    } else if (!ui.hpencil && st.grid(tx, ty) == 0) {
                        ui.hpencil = true;
                    } else {
                        ui.hshow = false;
                    }
                } else {
                    ui.hx = tx;
                    ui.hy = ty;
                    ui.hshow = !st.clues->immutable(tx, ty);
                    ui.hpencil = false;
                }
#else
                if (tx == ui.hx && ty == ui.hy && ui.hshow && !ui.hpencil) {
                    ui.hshow = false;
                } else {
                    ui.hx = tx;
                    ui.hy = ty;
                    ui.hshow = !st.clues->immutable(tx, ty);
                    ui.hpencil = false;
                }
#endif
                ui.hcursor = false;
                return MoveResult::ui_update();
            }
            if (button == RIGHT_BUTTON) {
                if (st.grid(tx, ty) == 0) {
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
        } else if (button == LEFT_BUTTON) {
            if (is_clue(st, tx, ty))
                return MoveResult::move("D" + std::to_string(tx) + "," + std::to_string(ty));
        }

        if (IS_CURSOR_MOVE(button)) {
            if (shift_or_control) {
                int cx = ui.hx, cy = ui.hy;
                switch (button) {
                    case CURSOR_LEFT:  cx = -1; break;
                    case CURSOR_RIGHT: cx =  w; break;
                    case CURSOR_UP:    cy = -1; break;
                    case CURSOR_DOWN:  cy =  w; break;
                }
                if (is_clue(st, cx, cy))
                    return MoveResult::move("D" + std::to_string(cx) + "," + std::to_string(cy));
                return MoveResult::none();
            }
            ui.hcursor = true;
            char *r = move_cursor(button, &ui.hx, &ui.hy, w, w, false, &ui.hshow);
            if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
            if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
            if (r == MOVE_UNUSED)    return MoveResult::unused();
            return MoveResult::none();
        }

        if (ui.hshow && button == CURSOR_SELECT) {
            ui.hpencil = !ui.hpencil;
            ui.hcursor = true;
            return MoveResult::ui_update();
        }

        if (ui.hshow &&
            ((button >= '0' && button <= '9' && button - '0' <= w) ||
             button == CURSOR_SELECT2 || button == '\b')) {
            int n = (button == CURSOR_SELECT2 || button == '\b') ? 0 : (button - '0');

            if (ui.hpencil && st.grid(ui.hx, ui.hy))
                return MoveResult::none();
            if (st.clues->immutable(ui.hx, ui.hy))
                return MoveResult::none();

            if ((!ui.hpencil || n == 0) && st.grid(ui.hx, ui.hy) == n &&
                st.pencil(ui.hx, ui.hy) == 0) {
                if (!ui.hcursor) {
                    ui.hshow = false;
                    return MoveResult::ui_update();
                }
                return MoveResult::none();
            }

            std::string m;
            m.push_back((ui.hpencil && n > 0) ? 'P' : 'R');
            m += std::to_string(ui.hx) + "," + std::to_string(ui.hy) + "," + std::to_string(n);

            if (!ui.hcursor && !(ui.hpencil && ui.pencil_keep_highlight))
                ui.hshow = false;
            return MoveResult::move(std::move(m));
        }

        if (button == 'M' || button == 'm')
            return MoveResult::move("M");

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        if (move.empty())
            return nullptr;

        int w = from.par.w, a = w * w;
        auto ret = std::make_unique<State>(from);

        if (move[0] == 'S') {
            if (static_cast<int>(move.size()) != a + 1)
                return nullptr;
            ret->completed = ret->cheated = true;
            for (int i = 0; i < a; ++i) {
                char ch = move[1 + i];
                if (ch < '1' || ch > '0' + w)
                    return nullptr;
                ret->grid[i] = static_cast<digit>(ch - '0');
                ret->pencil[i] = 0;
            }
            return ret;
        }

        int x = 0, y = 0, n = 0;
        std::string mstr(move);
        if ((mstr[0] == 'P' || mstr[0] == 'R') &&
            std::sscanf(mstr.c_str() + 1, "%d,%d,%d", &x, &y, &n) == 3 &&
            x >= 0 && x < w && y >= 0 && y < w && n >= 0 && n <= w) {
            if (from.clues->immutable(x, y))
                return nullptr;
            if (mstr[0] == 'P' && n > 0) {
                ret->pencil(x, y) ^= (1 << n);
            } else {
                ret->grid(x, y) = static_cast<digit>(n);
                ret->pencil(x, y) = 0;
                if (!ret->completed && !check_errors(*ret, nullptr))
                    ret->completed = true;
            }
            return ret;
        }

        if (move[0] == 'M') {
            int fullmask = (1 << (w + 1)) - (1 << 1);
            for (int i = 0; i < a; ++i)
                if (!ret->grid[i])
                    ret->pencil[i] = fullmask;
            return ret;
        }

        if (mstr[0] == 'D' && std::sscanf(mstr.c_str() + 1, "%d,%d", &x, &y) == 2 &&
            is_clue(from, x, y)) {
            int index = clue_index(from, x, y);
            ret->clues_done[index] = !ret->clues_done[index];
            return ret;
        }

        return nullptr;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        x = y = p.w * tilesize + 2 * DrawState::border_for(tilesize);
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3] = {0.0f, 0.0f, 0.0f};
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_GRID]       = {0.0f, 0.0f, 0.0f};
        ret[COL_USER]       = {0.0f, 0.6f * bg[1], 0.0f};
        ret[COL_HIGHLIGHT]  = {0.78f * bg[0], 0.78f * bg[1], 0.78f * bg[2]};
        ret[COL_ERROR]      = {1.0f, 0.0f, 0.0f};
        ret[COL_PENCIL]     = {0.5f * bg[0], 0.5f * bg[1], bg[2]};
        ret[COL_DONE]       = {bg[0] / 1.5f, bg[1] / 1.5f, bg[2] / 1.5f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int W = st.par.w + 2;
        auto ds = std::make_unique<DrawState>();
        ds->tiles.assign(static_cast<std::size_t>(W * W), 0L);
        ds->drawn.assign(static_cast<std::size_t>(W * W * 4), -1L);
        ds->errtmp.assign(static_cast<std::size_t>(W * W), 0);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds, const GameState *, const GameState &gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = st.par.w;
        int W = w + 2;

        check_errors(st, &ds.errtmp);

        std::fill(ds.tiles.begin(), ds.tiles.end(), 0L);

        for (int i = 0; i < 4 * w; ++i) {
            long tile = st.clues->clues[i];
            int cx = 0, cy = 0;
            clue_pos(cx, cy, i, w);
            if (ds.errtmp[(cy + 1) * W + (cx + 1)])
                tile |= kDfError;
            else if (st.clues_done[i])
                tile |= kDfClueDone;
            ds.tiles[(cy + 1) * W + (cx + 1)] = tile;
        }

        for (int y = 0; y < w; ++y) {
            for (int x = 0; x < w; ++x) {
                long tile = kDfPlayArea;
                if (st.grid(x, y))
                    tile |= st.grid(x, y);
                else
                    tile |= static_cast<long>(st.pencil(x, y)) << kDfPencilShift;

                if (ui.hshow && ui.hx == x && ui.hy == y)
                    tile |= ui.hpencil ? kDfHighlightPencil : kDfHighlight;
                if (st.clues->immutable(x, y))
                    tile |= kDfImmutable;
                if (flashtime > 0.0f &&
                    (flashtime <= kFlashTime / 3.0f || flashtime >= kFlashTime * 2.0f / 3.0f))
                    tile |= kDfHighlight;
                if (ds.errtmp[(y + 1) * W + (x + 1)])
                    tile |= kDfError;

                ds.tiles[(y + 1) * W + (x + 1)] = tile;
            }
        }

        for (int y = 0; y < W; ++y) {
            for (int x = 0; x < W; ++x) {
                int idx = y * W + x;
                long tr = ds.tiles[idx];
                long tl = (x == 0) ? 0L : ds.tiles[y * W + (x - 1)];
                long br = (y == w + 1) ? 0L : ds.tiles[(y + 1) * W + x];
                long bl = (x == 0 || y == w + 1) ? 0L : ds.tiles[(y + 1) * W + (x - 1)];

                if (ds.drawn[idx * 4 + 0] != tl || ds.drawn[idx * 4 + 1] != tr ||
                    ds.drawn[idx * 4 + 2] != bl || ds.drawn[idx * 4 + 3] != br) {
                    {
                        auto clip_guard = dr.scoped_clip(ds.coord(x - 1), ds.coord(y - 1),
                                                         ds.tilesize, ds.tilesize);
                        draw_tile(dr, ds, ui, *st.clues, x - 1, y - 1, tr);
                        if (x > 0)
                            draw_tile(dr, ds, ui, *st.clues, x - 2, y - 1, tl);
                        if (y <= w)
                            draw_tile(dr, ds, ui, *st.clues, x - 1, y, br);
                        if (x > 0 && y <= w)
                            draw_tile(dr, ds, ui, *st.clues, x - 2, y, bl);
                    }
                    dr.update(ds.coord(x - 1), ds.coord(y - 1), ds.tilesize, ds.tilesize);

                    ds.drawn[idx * 4 + 0] = tl;
                    ds.drawn[idx * 4 + 1] = tr;
                    ds.drawn[idx * 4 + 2] = bl;
                    ds.drawn[idx * 4 + 3] = br;
                }
            }
        }
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs, int, GameUI *) const override {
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
        if (ui.hshow) {
            *x = ds.coord(ui.hx);
            *y = ds.coord(ui.hy);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *ui, float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 900, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.par.w;
        int ink = print_mono_colour(dr.raw(), 0);
        int border = DrawState::border_for(tilesize);

        print_line_width(dr.raw(), 3 * tilesize / 40);
        dr.rect_outline(border, border, w * tilesize, w * tilesize, ink);

        for (int x = 1; x < w; ++x) {
            print_line_width(dr.raw(), tilesize / 40);
            dr.line(border + x * tilesize, border,
                    border + x * tilesize, border + w * tilesize, ink);
        }
        for (int y = 1; y < w; ++y) {
            print_line_width(dr.raw(), tilesize / 40);
            dr.line(border, border + y * tilesize,
                    border + w * tilesize, border + y * tilesize, ink);
        }

        for (int i = 0; i < 4 * w; ++i) {
            if (!st.clues->clues[i]) continue;
            int cx = 0, cy = 0;
            clue_pos(cx, cy, i, w);
            dr.text(border + cx * tilesize + tilesize / 2,
                    border + cy * tilesize + tilesize / 2,
                    FONT_VARIABLE, tilesize / 2,
                    ALIGN_VCENTRE | ALIGN_HCENTRE, ink,
                    std::to_string(st.clues->clues[i]));
        }

        char str[2] = {0, '\0'};
        for (int y = 0; y < w; ++y) {
            for (int x = 0; x < w; ++x) {
                if (st.grid(x, y)) {
                    str[0] = static_cast<char>(st.grid(x, y) + '0');
                    dr.text(border + x * tilesize + tilesize / 2,
                            border + y * tilesize + tilesize / 2,
                            FONT_VARIABLE, tilesize / 2,
                            ALIGN_VCENTRE | ALIGN_HCENTRE, ink, str);
                }
            }
        }
    }
};

} // namespace puzzles::towers_game

PUZZLES_REGISTER_GAME(towers, puzzles::towers_game::TowersGame)

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::towers_game;
    TowersGame game;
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
    game.decode_params(*gp, id);
    if (const char *err = game.validate_desc(*gp, desc)) {
        std::fprintf(stderr, "%s: %s\n", progname, err);
        return 1;
    }

    auto gs = game.new_game(nullptr, *gp, desc);
    auto &st = static_cast<State &>(*gs);
    const auto &par = static_cast<const Params &>(*gp);

    int ret = -1;
    int diff = 0;
    solver_show_working = 0;
    for (diff = 0; diff < DIFFCOUNT; ++diff) {
        st.grid = st.clues->immutable;
        ret = run_solver(par.w, st.clues->clues.data(), st.grid.data(), diff);
        if (ret <= diff)
            break;
    }

    if (really_show_working) {
        solver_show_working = really_show_working;
        st.grid = st.clues->immutable;
        ret = run_solver(par.w, st.clues->clues.data(), st.grid.data(),
                         diff < DIFFCOUNT ? diff : DIFFCOUNT - 1);
    }

    if (diff == DIFFCOUNT) {
        if (grade)
            std::printf("Difficulty rating: ambiguous\n");
        else
            std::printf("Unable to find a unique solution\n");
    } else {
        if (grade) {
            if (ret == diff_impossible)
                std::printf("Difficulty rating: impossible (no solution exists)\n");
            else
                std::printf("Difficulty rating: %s\n", kDiffNames[ret]);
        } else {
            if (ret != diff)
                std::printf("Puzzle is inconsistent\n");
            else
                std::fputs(game.text_format(st).c_str(), stdout);
        }
    }

    return 0;
}

#endif
