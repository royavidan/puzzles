/*
 * dominosa.cpp: Domino jigsaw puzzle. Aim to place one of every
 * possible domino within a rectangle in such a way that the number
 * on each square matches the provided clue.
 */

#include "puzzles/dsf.hpp"
#include "puzzles/game.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <climits>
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

namespace puzzles::dominosa_game {

/* nth triangular number */
constexpr int tri(int n) noexcept { return n * (n + 1) / 2; }
/* number of dominoes for value n */
constexpr int dcount(int n) noexcept { return tri(n + 1); }
/* map a pair of numbers to a unique domino index from 0 upwards. */
constexpr int dindex(int n1, int n2) noexcept {
    return tri(std::max(n1, n2)) + std::min(n1, n2);
}

constexpr float kFlashTime = 0.13f;
constexpr int kPreferredTileSize = 32;

enum Difficulty {
    DIFF_TRIVIAL,
    DIFF_BASIC,
    DIFF_HARD,
    DIFF_EXTREME,
    DIFF_AMBIGUOUS,
    DIFFCOUNT
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {
    "Trivial", "Basic", "Hard", "Extreme", "Ambiguous"
};
constexpr std::array<char, DIFFCOUNT> kDiffChars = {'t', 'b', 'h', 'e', 'a'};
constexpr const char *kDiffConfig = ":Trivial:Basic:Hard:Extreme:Ambiguous";

enum Colour {
    COL_BACKGROUND,
    COL_TEXT,
    COL_DOMINO,
    COL_DOMINOCLASH,
    COL_DOMINOTEXT,
    COL_EDGE,
    COL_HIGHLIGHT_1,
    COL_HIGHLIGHT_2,
    NCOLOURS
};

constexpr unsigned short EDGE_L = 0x100;
constexpr unsigned short EDGE_R = 0x200;
constexpr unsigned short EDGE_T = 0x400;
constexpr unsigned short EDGE_B = 0x800;

struct Params : Cloneable<Params, GameParams> {
    int n = 6;
    int diff = DIFF_BASIC;

    Params() = default;
    Params(int n_, int diff_) : n(n_), diff(diff_) {}
};

struct PresetSpec {
    int n;
    int diff;
};

constexpr std::array<PresetSpec, 12> kPresets = {{
    {3, DIFF_TRIVIAL},
    {4, DIFF_TRIVIAL},
    {5, DIFF_TRIVIAL},
    {6, DIFF_TRIVIAL},
    {4, DIFF_BASIC},
    {5, DIFF_BASIC},
    {6, DIFF_BASIC},
    {7, DIFF_BASIC},
    {8, DIFF_BASIC},
    {9, DIFF_BASIC},
    {6, DIFF_HARD},
    {6, DIFF_EXTREME},
}};

struct State : Cloneable<State, GameState> {
    Params params;
    int w = 0;
    int h = 0;
    std::shared_ptr<const std::vector<int>> numbers; /* h x w */
    std::vector<int> grid;
    std::vector<unsigned short> edges;               /* h x w */
    bool completed = false;
    bool cheated = false;
};

struct UI : GameUI {
    int cur_x = 0;
    int cur_y = 0;
    int highlight_1 = -1;
    int highlight_2 = -1;
    bool cur_visible = false;
};

struct DrawState : GameDrawState {
    int w = 0;
    int h = 0;
    int tilesize = 0;
    std::vector<unsigned long> visible;

    int border() const noexcept { return tilesize * 3 / 4; }
    int domino_gutter() const noexcept { return tilesize / 16; }
    int domino_radius() const noexcept { return tilesize / 8; }
    int domino_coffset() const noexcept { return domino_gutter() + domino_radius(); }
    int cursor_radius() const noexcept { return tilesize / 4; }
    int coord(int x) const noexcept { return x * tilesize + border(); }
    int from_coord(int x) const noexcept { return (x - border() + tilesize) / tilesize - 1; }
};

enum TileType : unsigned long {
    TYPE_L = 0,
    TYPE_R = 1,
    TYPE_T = 2,
    TYPE_B = 3,
    TYPE_BLANK = 4,
    TYPE_MASK = 0x0Fu
};

/*
 * These flags must be disjoint with:
 *   - TYPE_*  [0x000 -- 0x00F]
 *   - EDGE_*  [0x100 -- 0xF00]
 * and must fit into an unsigned long (32 bits).
 */
constexpr unsigned long DF_HIGHLIGHT_1   = 0x10u;
constexpr unsigned long DF_HIGHLIGHT_2   = 0x20u;
constexpr unsigned long DF_FLASH         = 0x40u;
constexpr unsigned long DF_CLASH         = 0x80u;

constexpr unsigned long DF_CURSOR        = 0x01000u;
constexpr unsigned long DF_CURSOR_USEFUL = 0x02000u;
constexpr unsigned long DF_CURSOR_XBASE  = 0x10000u;
constexpr unsigned long DF_CURSOR_XMASK  = 0x30000u;
constexpr unsigned long DF_CURSOR_YBASE  = 0x40000u;
constexpr unsigned long DF_CURSOR_YMASK  = 0xC0000u;

/* ----------------------------------------------------------------------
 * Solver.
 */

#ifdef STANDALONE_SOLVER
#define SOLVER_DIAGNOSTICS
bool solver_diagnostics = false;
#elif defined SOLVER_DIAGNOSTICS
constexpr bool solver_diagnostics = true;
#endif

struct SolverPlacement;
struct SolverSquare;

struct SolverDomino {
    int lo = 0, hi = 0, index = 0;
    int nplacements = 0;
    SolverPlacement **placements = nullptr;
#ifdef SOLVER_DIAGNOSTICS
    std::string name;
#endif
};

struct SolverPlacement {
    int index = 0;
    SolverSquare *squares[2] = {nullptr, nullptr};
    SolverDomino *domino = nullptr;
    int spi[2] = {0, 0};
    int dpi = 0;
    bool active = false;
    int noverlaps = 0;
    SolverPlacement *overlaps[6] = {};
#ifdef SOLVER_DIAGNOSTICS
    std::string name;
#endif
};

struct SolverSquare {
    int x = 0, y = 0, index = 0;
    int nplacements = 0;
    SolverPlacement *placements[4] = {};
    int number = 0;
#ifdef SOLVER_DIAGNOSTICS
    std::string name;
#endif
};

struct FindloopDeleter {
    void operator()(findloopstate *fls) const noexcept {
        if (fls) findloop_free_state(fls);
    }
};

struct SolverScratch {
    int n = 0, dc = 0, w = 0, h = 0, wh = 0, pc = 0;
    int max_diff_used = DIFF_TRIVIAL;
    std::vector<SolverDomino> dominoes;
    std::vector<SolverPlacement> placements;
    std::vector<SolverSquare> squares;
    std::vector<SolverPlacement *> domino_placement_lists;
    std::vector<SolverSquare *> squares_by_number;
    std::unique_ptr<findloopstate, FindloopDeleter> fls;
    bool squares_by_number_initialised = false;
    std::vector<int> wh_scratch, pc_scratch, pc_scratch2, dc_scratch;
    std::optional<DisjointSet> dsf_scratch;

    explicit SolverScratch(int n_)
        : n(n_),
          dc(dcount(n_)),
          w(n_ + 2),
          h(n_ + 1),
          wh(w * h),
          pc((w - 1) * h + w * (h - 1)),
          dominoes(static_cast<std::size_t>(dc)),
          placements(static_cast<std::size_t>(pc)),
          squares(static_cast<std::size_t>(wh)),
          domino_placement_lists(static_cast<std::size_t>(pc)),
          fls(findloop_new_state(wh))
    {
        int di = 0;
        for (int hi = 0; hi <= n; ++hi) {
            for (int lo = 0; lo <= hi; ++lo) {
                assert(di == dindex(hi, lo));
                dominoes[di].hi = hi;
                dominoes[di].lo = lo;
                dominoes[di].index = di;
#ifdef SOLVER_DIAGNOSTICS
                dominoes[di].name = std::to_string(hi) + "-" + std::to_string(lo);
#endif
                ++di;
            }
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                SolverSquare &sq = squares[y * w + x];
                sq.x = x;
                sq.y = y;
                sq.index = y * w + x;
                sq.nplacements = 0;
#ifdef SOLVER_DIAGNOSTICS
                sq.name = "(" + std::to_string(x) + "," + std::to_string(y) + ")";
#endif
            }
        }

        int pi = 0;
        for (int y = 0; y < h - 1; ++y) {
            for (int x = 0; x < w; ++x) {
                assert(pi < pc);
                placements[pi].squares[0] = &squares[y * w + x];
                placements[pi].squares[1] = &squares[(y + 1) * w + x];
#ifdef SOLVER_DIAGNOSTICS
                placements[pi].name = "(" + std::to_string(x) + "," +
                                      std::to_string(y) + "-" + std::to_string(y + 1) + ")";
#endif
                ++pi;
            }
        }
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w - 1; ++x) {
                assert(pi < pc);
                placements[pi].squares[0] = &squares[y * w + x];
                placements[pi].squares[1] = &squares[y * w + (x + 1)];
#ifdef SOLVER_DIAGNOSTICS
                placements[pi].name = "(" + std::to_string(x) + "-" +
                                      std::to_string(x + 1) + "," + std::to_string(y) + ")";
#endif
                ++pi;
            }
        }
        assert(pi == pc);

        for (int si = 0; si < wh; ++si)
            squares[si].nplacements = 0;
        for (int i = 0; i < pc; ++i) {
            SolverPlacement *p = &placements[i];
            for (int si = 0; si < 2; ++si) {
                SolverSquare *sq = p->squares[si];
                p->spi[si] = sq->nplacements;
                sq->placements[sq->nplacements++] = p;
            }
        }

        for (int i = 0; i < pc; ++i) {
            SolverPlacement *p = &placements[i];
            p->noverlaps = 0;
            for (int si = 0; si < 2; ++si) {
                SolverSquare *sq = p->squares[si];
                for (int j = 0; j < sq->nplacements; ++j) {
                    SolverPlacement *q = sq->placements[j];
                    if (q != p)
                        p->overlaps[p->noverlaps++] = q;
                }
            }
        }

        for (int i = 0; i < pc; ++i)
            placements[i].index = i;
    }

    SolverScratch(const SolverScratch &) = delete;
    SolverScratch &operator=(const SolverScratch &) = delete;
};

namespace {

void solver_setup_grid(SolverScratch &sc, const std::vector<int> &numbers) {
    for (int i = 0; i < sc.wh; ++i) {
        sc.squares[i].nplacements = 0;
        sc.squares[i].number = numbers[static_cast<std::size_t>(sc.squares[i].index)];
    }

    for (int i = 0; i < sc.pc; ++i) {
        SolverPlacement *p = &sc.placements[i];
        int di = dindex(p->squares[0]->number, p->squares[1]->number);
        p->domino = &sc.dominoes[di];
    }

    for (int i = 0; i < sc.dc; ++i)
        sc.dominoes[i].nplacements = 0;
    for (int i = 0; i < sc.pc; ++i)
        sc.placements[i].domino->nplacements++;
    for (int i = 0, j = 0; i < sc.dc; ++i) {
        sc.dominoes[i].placements = sc.domino_placement_lists.data() + j;
        j += sc.dominoes[i].nplacements;
        sc.dominoes[i].nplacements = 0;
    }
    for (int i = 0; i < sc.pc; ++i) {
        SolverPlacement *p = &sc.placements[i];
        p->dpi = p->domino->nplacements;
        p->domino->placements[p->domino->nplacements++] = p;
        p->active = true;
    }

    for (int i = 0; i < sc.wh; ++i)
        sc.squares[i].nplacements = 0;
    for (int i = 0; i < sc.pc; ++i) {
        SolverPlacement *p = &sc.placements[i];
        for (int j = 0; j < 2; ++j) {
            SolverSquare *sq = p->squares[j];
            p->spi[j] = sq->nplacements;
            sq->placements[sq->nplacements++] = p;
        }
    }

    sc.max_diff_used = DIFF_TRIVIAL;
    sc.squares_by_number_initialised = false;
}

int common_square_index(const SolverPlacement *p, const SolverPlacement *q) noexcept {
    return (p->squares[0] == q->squares[0] || p->squares[0] == q->squares[1]) ? 0 : 1;
}

void rule_out_placement(SolverScratch &, SolverPlacement *p) {
    SolverDomino *d = p->domino;

#ifdef SOLVER_DIAGNOSTICS
    if (solver_diagnostics)
        std::printf("  ruling out placement %s for domino %s\n",
                    p->name.c_str(), d->name.c_str());
#endif

    p->active = false;

    int i = p->dpi;
    assert(d->placements[i] == p);
    if (--d->nplacements != i) {
        d->placements[i] = d->placements[d->nplacements];
        d->placements[i]->dpi = i;
    }

    for (int si = 0; si < 2; ++si) {
        SolverSquare *sq = p->squares[si];
        i = p->spi[si];
        assert(sq->placements[i] == p);
        if (--sq->nplacements != i) {
            sq->placements[i] = sq->placements[sq->nplacements];
            int j = (sq->placements[i]->squares[0] == sq ? 0 : 1);
            sq->placements[i]->spi[j] = i;
        }
    }
}

bool deduce_domino_single_placement(SolverScratch &sc, int di) {
    SolverDomino *d = &sc.dominoes[di];
    if (d->nplacements != 1)
        return false;
    SolverPlacement *p = d->placements[0];
    bool done_something = false;

    for (int oi = 0; oi < p->noverlaps; ++oi) {
        SolverPlacement *q = p->overlaps[oi];
        if (q->active) {
            if (!done_something) {
                done_something = true;
#ifdef SOLVER_DIAGNOSTICS
                if (solver_diagnostics)
                    std::printf("domino %s has unique placement %s\n",
                                d->name.c_str(), p->name.c_str());
#endif
            }
            rule_out_placement(sc, q);
        }
    }
    return done_something;
}

bool deduce_square_single_placement(SolverScratch &sc, int si) {
    SolverSquare *sq = &sc.squares[si];
    if (sq->nplacements != 1)
        return false;
    SolverPlacement *p = sq->placements[0];
    SolverDomino *d = p->domino;

    if (d->nplacements <= 1)
        return false;

#ifdef SOLVER_DIAGNOSTICS
    if (solver_diagnostics)
        std::printf("square %s has unique placement %s (domino %s)\n",
                    sq->name.c_str(), p->name.c_str(), p->domino->name.c_str());
#endif

    while (d->nplacements > 1)
        rule_out_placement(sc, d->placements[0] == p ? d->placements[1] : d->placements[0]);

    return true;
}

bool deduce_square_single_domino(SolverScratch &sc, int si) {
    SolverSquare *sq = &sc.squares[si];
    if (sq->nplacements < 2)
        return false;

    SolverDomino *d = sq->placements[0]->domino;
    for (int i = 1; i < sq->nplacements; ++i)
        if (sq->placements[i]->domino != d)
            return false;

    if (d->nplacements <= sq->nplacements)
        return false;

#ifdef SOLVER_DIAGNOSTICS
    if (solver_diagnostics)
        std::printf("square %s can only contain domino %s\n",
                    sq->name.c_str(), d->name.c_str());
#endif

    for (int i = d->nplacements; i-- > 0;) {
        SolverPlacement *p = d->placements[i];
        if (p->squares[0] != sq && p->squares[1] != sq)
            rule_out_placement(sc, p);
    }

    return true;
}

bool deduce_domino_must_overlap(SolverScratch &sc, int di) {
    SolverDomino *d = &sc.dominoes[di];
    if (d->nplacements < 2)
        return false;

    std::array<SolverPlacement *, 6> intersection{};
    int nintersection = 0;

    SolverPlacement *p = d->placements[0];
    for (int i = 0; i < p->noverlaps; ++i)
        if (p->overlaps[i]->active)
            intersection[nintersection++] = p->overlaps[i];

    for (int j = 1; j < d->nplacements; ++j) {
        p = d->placements[j];
        int old_n = nintersection;
        nintersection = 0;

        for (int k = 0; k < old_n; ++k) {
            bool found = false;
            for (int i = 0; i < p->noverlaps; ++i) {
                if (p->overlaps[i] == intersection[k]) {
                    found = true;
                    break;
                }
            }
            if (found)
                intersection[nintersection++] = intersection[k];
        }
    }

    if (nintersection == 0)
        return false;

    for (int i = 0; i < nintersection; ++i) {
        p = intersection[i];
#ifdef SOLVER_DIAGNOSTICS
        if (solver_diagnostics) {
            std::printf("placement %s of domino %s overlaps all placements "
                        "of domino %s:", p->name.c_str(), p->domino->name.c_str(),
                        d->name.c_str());
            for (int j = 0; j < d->nplacements; ++j)
                std::printf(" %s", d->placements[j]->name.c_str());
            std::printf("\n");
        }
#endif
        rule_out_placement(sc, p);
    }

    return true;
}

bool deduce_local_duplicate(SolverScratch &sc, int pi) {
    SolverPlacement *p = &sc.placements[pi];
    if (!p->active)
        return false;
    SolverDomino *d = p->domino;

    for (int i = 0; i < p->noverlaps; ++i) {
        SolverPlacement *q = p->overlaps[i];
        if (!q->active)
            continue;

        SolverSquare *sq = q->squares[1 - common_square_index(q, p)];
        bool ok = true;
        for (int j = 0; j < sq->nplacements; ++j) {
            if (sq->placements[j] != q && sq->placements[j]->domino != d) {
                ok = false;
                break;
            }
        }
        if (!ok)
            continue;

#ifdef SOLVER_DIAGNOSTICS
        if (solver_diagnostics) {
            std::printf("placement %s of domino %s would force another copy of %s "
                        "in square %s\n", p->name.c_str(), d->name.c_str(),
                        d->name.c_str(), sq->name.c_str());
        }
#endif
        rule_out_placement(sc, p);
        return true;
    }

    return false;
}

bool deduce_local_duplicate_2(SolverScratch &sc, int pi) {
    SolverPlacement *p = &sc.placements[pi];
    if (!p->active)
        return false;

    for (int i = 0; i < p->noverlaps; ++i) {
        SolverPlacement *qi = p->overlaps[i];
        if (!qi->active)
            continue;

        SolverSquare *sqi = qi->squares[1 - common_square_index(qi, p)];
        SolverDomino *di = nullptr;
        bool valid_qi = true;

        for (int k = 0; k < sqi->nplacements; ++k) {
            SolverPlacement *pk = sqi->placements[k];
            if (pk == qi)
                continue;
            if (!di)
                di = pk->domino;
            else if (di != pk->domino) {
                valid_qi = false;
                break;
            }
        }
        if (!valid_qi || !di)
            continue;

        for (int j = 0; j < p->noverlaps; ++j) {
            SolverPlacement *qj = p->overlaps[j];
            if (j == i || !qj->active)
                continue;

            SolverSquare *sqj = qj->squares[1 - common_square_index(qj, p)];
            bool found_di = false;
            bool valid_qj = true;

            for (int k = 0; k < sqj->nplacements; ++k) {
                SolverPlacement *pk = sqj->placements[k];
                if (pk == qj)
                    continue;
                if (pk->domino != di ||
                    pk->squares[0] == sqi || pk->squares[1] == sqi) {
                    valid_qj = false;
                    break;
                }
                found_di = true;
            }
            if (!valid_qj || !found_di)
                continue;

#ifdef SOLVER_DIAGNOSTICS
            if (solver_diagnostics) {
                std::printf("placement %s of domino %s would force squares "
                            "%s and %s to both be domino %s\n",
                            p->name.c_str(), p->domino->name.c_str(),
                            sqi->name.c_str(), sqj->name.c_str(), di->name.c_str());
            }
#endif
            rule_out_placement(sc, p);
            return true;
        }
    }

    return false;
}

struct ParityFindloopCtx {
    SolverScratch *sc = nullptr;
    SolverSquare *sq = nullptr;
    int i = 0;
};

int parity_neighbour(int vertex, void *vctx) {
    auto *ctx = static_cast<ParityFindloopCtx *>(vctx);
    if (vertex >= 0) {
        ctx->sq = &ctx->sc->squares[vertex];
        ctx->i = 0;
    } else {
        assert(ctx->sq);
    }

    if (ctx->i >= ctx->sq->nplacements) {
        ctx->sq = nullptr;
        return -1;
    }

    SolverPlacement *p = ctx->sq->placements[ctx->i++];
    return p->squares[0]->index + p->squares[1]->index - ctx->sq->index;
}

bool deduce_parity(SolverScratch &sc) {
    ParityFindloopCtx pflctx{&sc, nullptr, 0};
    findloop_run(sc.fls.get(), sc.wh, parity_neighbour, &pflctx);

    bool done_something = false;
    for (int pi = 0; pi < sc.pc; ++pi) {
        SolverPlacement *p = &sc.placements[pi];
        if (!p->active)
            continue;
        int size0 = 0, size1 = 0;
        if (!findloop_is_bridge(sc.fls.get(), p->squares[0]->index,
                                p->squares[1]->index, &size0, &size1))
            continue;
        if ((size0 | size1) & 1)
            continue;

#ifdef SOLVER_DIAGNOSTICS
        if (solver_diagnostics) {
            std::printf("placement %s of domino %s would create two odd-sized "
                        "areas\n", p->name.c_str(), p->domino->name.c_str());
        }
#endif
        rule_out_placement(sc, p);
        done_something = true;
    }

    return done_something;
}

bool deduce_set(SolverScratch &sc, bool doubles) {
    std::array<unsigned long, 16> domino_sets{}, adjacent{};
    std::array<SolverDomino *, 16> ds{};
    bool done_something = false;

    if (sc.squares_by_number.empty())
        sc.squares_by_number.resize(static_cast<std::size_t>(sc.wh));
    if (sc.wh_scratch.empty())
        sc.wh_scratch.resize(static_cast<std::size_t>(sc.wh));

    if (!sc.squares_by_number_initialised) {
        for (int i = 0; i < sc.wh; ++i)
            sc.squares_by_number[i] = &sc.squares[i];
        std::sort(sc.squares_by_number.begin(), sc.squares_by_number.end(),
                  [](const SolverSquare *a, const SolverSquare *b) {
                      if (a->number != b->number) return a->number < b->number;
                      return a->index < b->index;
                  });
        sc.squares_by_number_initialised = true;
    }

    SolverSquare **sqp = sc.squares_by_number.data();
    SolverSquare **sqe = sqp + sc.wh;

    for (int num = 0; num <= sc.n; ++num) {
        SolverSquare **sqs = sqp;
        while (sqp < sqe && (*sqp)->number == num)
            ++sqp;
        int nsq = static_cast<int>(sqp - sqs);

        if (nsq > static_cast<int>(domino_sets.size()))
            continue;

        for (int i = 0; i < nsq; ++i)
            sc.wh_scratch[sqs[i]->index] = i;

        for (int i = 0; i < nsq; ++i)
            adjacent[i] = 0;

        for (int i = 0; i < nsq; ++i) {
            SolverSquare *sq = sqs[i];
            unsigned long mask = 0;

            for (int j = 0; j < sq->nplacements; ++j) {
                SolverPlacement *p = sq->placements[j];
                int othernum = p->domino->lo + p->domino->hi - num;
                mask |= 1UL << othernum;
                ds[othernum] = p->domino;

                if (othernum == num) {
                    int i2 = sc.wh_scratch[p->squares[0]->index +
                                           p->squares[1]->index - sq->index];
                    adjacent[i] |= 1UL << i2;
                    adjacent[i2] |= 1UL << i;
                }
            }

            domino_sets[i] = mask;
        }

        unsigned long squares_done = 0;

        for (unsigned long squares = 0; squares < (1UL << nsq); ++squares) {
            if (squares & squares_done)
                continue;

            unsigned long dominoes = 0;
            int nsquares = 0;
            bool got_adj_squares = false;

            for (int bitpos = 0; bitpos < nsq; ++bitpos) {
                if (!(1UL & (squares >> bitpos)))
                    continue;
                if (adjacent[bitpos] & squares)
                    got_adj_squares = true;
                dominoes |= domino_sets[bitpos];
                ++nsquares;
            }

            int ndominoes = 0;
            for (int bitpos = 0; bitpos < nsq; ++bitpos)
                ndominoes += static_cast<int>(1UL & (dominoes >> bitpos));

            bool rule_out_nondoubles = false;
            int min_nused_for_double = 0;
#ifdef SOLVER_DIAGNOSTICS
            const char *rule_out_text = nullptr;
#endif

            if (!got_adj_squares) {
                if (ndominoes != nsquares)
                    continue;
                rule_out_nondoubles = true;
                min_nused_for_double = 1;
#ifdef SOLVER_DIAGNOSTICS
                rule_out_text = "all of them elsewhere";
#endif
            } else {
                if (!doubles)
                    continue;
                if (ndominoes == nsquares - 1) {
                    rule_out_nondoubles = true;
                    min_nused_for_double = 2;
#ifdef SOLVER_DIAGNOSTICS
                    rule_out_text = "all of them elsewhere "
                                    "(including the double if it fails to use both)";
#endif
                } else if (ndominoes == nsquares) {
                    rule_out_nondoubles = false;
                    min_nused_for_double = 1;
#ifdef SOLVER_DIAGNOSTICS
                    rule_out_text = "the double elsewhere";
#endif
                } else {
                    continue;
                }
            }

            if (ndominoes <= 1 || ndominoes >= nsq - 1)
                continue;

            if (rule_out_nondoubles)
                squares_done |= squares;

            bool reported = false;
            for (int bitpos = 0; bitpos < nsq; ++bitpos) {
                if (!(1UL & (dominoes >> bitpos)))
                    continue;
                SolverDomino *d = ds[bitpos];

                for (int i = d->nplacements; i-- > 0;) {
                    SolverPlacement *p = d->placements[i];
                    int nused = 0;
                    for (int si = 0; si < 2; ++si) {
                        SolverSquare *sq2 = p->squares[si];
                        if (sq2->number == num &&
                            (1UL & (squares >> sc.wh_scratch[sq2->index])))
                            ++nused;
                    }

                    if (d->lo == d->hi) {
                        if (nused >= min_nused_for_double)
                            continue;
                    } else {
                        if (nused > 0 || !rule_out_nondoubles)
                            continue;
                    }

                    if (!reported) {
                        reported = true;
                        done_something = true;
                        squares_done |= squares;
#ifdef SOLVER_DIAGNOSTICS
                        if (solver_diagnostics) {
                            const char *sep = "";
                            std::printf("squares {");
                            for (int b = 0; b < nsq; ++b) {
                                if (1UL & (squares >> b)) {
                                    std::printf("%s%s", sep, sqs[b]->name.c_str());
                                    sep = ",";
                                }
                            }
                            std::printf("} can contain only dominoes {");
                            sep = "";
                            for (int b = 0; b < nsq; ++b) {
                                if (1UL & (dominoes >> b)) {
                                    std::printf("%s%s", sep, ds[b]->name.c_str());
                                    sep = ",";
                                }
                            }
                            std::printf("}, so rule out %s\n", rule_out_text);
                        }
#endif
                    }

                    rule_out_placement(sc, p);
                }
            }
        }
    }

    return done_something;
}

bool deduce_forcing_chain(SolverScratch &sc) {
    bool done_something = false;

    if (sc.wh_scratch.empty())
        sc.wh_scratch.resize(static_cast<std::size_t>(sc.wh));
    if (sc.pc_scratch.empty())
        sc.pc_scratch.resize(static_cast<std::size_t>(sc.pc));
    if (sc.pc_scratch2.empty())
        sc.pc_scratch2.resize(static_cast<std::size_t>(sc.pc));
    if (sc.dc_scratch.empty())
        sc.dc_scratch.resize(static_cast<std::size_t>(sc.dc));
    if (!sc.dsf_scratch)
        sc.dsf_scratch.emplace(sc.pc, DisjointSet::Mode::TrackFlip);

    sc.dsf_scratch->reinit();
    for (int si = 0; si < sc.wh; ++si) {
        SolverSquare &sq = sc.squares[si];
        if (sq.nplacements == 2)
            sc.dsf_scratch->merge_flip(sq.placements[0]->index,
                                       sq.placements[1]->index, true);
    }

    for (int pi = 0; pi < sc.pc; ++pi) {
        bool inv = false;
        int c = sc.dsf_scratch->canonify_flip(pi, inv);
        sc.pc_scratch[pi] = c * 2 + (inv ? 1 : 0);
    }

    for (int pi = 0; pi < sc.pc; ++pi)
        sc.pc_scratch2[pi] = pi;
    std::sort(sc.pc_scratch2.begin(), sc.pc_scratch2.end(),
              [&sc](int a, int b) {
                  if (sc.pc_scratch[a] != sc.pc_scratch[b])
                      return sc.pc_scratch[a] < sc.pc_scratch[b];
                  return sc.placements[a].domino->index < sc.placements[b].domino->index;
              });

    for (int j = 0; j < sc.pc;) {
        SolverDomino *duplicated_domino = nullptr;
        int ci = sc.pc_scratch[sc.pc_scratch2[j]];
        int cstart = j;
        while (j < sc.pc && sc.pc_scratch[sc.pc_scratch2[j]] == ci)
            ++j;
        int climit = j;

        for (int k = cstart; k + 1 < climit; ++k) {
            SolverPlacement *p = &sc.placements[sc.pc_scratch2[k]];
            SolverPlacement *q = &sc.placements[sc.pc_scratch2[k + 1]];
            if (p->domino == q->domino) {
                duplicated_domino = p->domino;
                break;
            }
        }

        if (!duplicated_domino)
            continue;

#ifdef SOLVER_DIAGNOSTICS
        if (solver_diagnostics) {
            std::printf("domino %s occurs more than once in forced chain:",
                        duplicated_domino->name.c_str());
            for (int k = cstart; k < climit; ++k)
                std::printf(" %s", sc.placements[sc.pc_scratch2[k]].name.c_str());
            std::printf("\n");
        }
#endif

        for (int k = cstart; k < climit; ++k)
            rule_out_placement(sc, &sc.placements[sc.pc_scratch2[k]]);

        done_something = true;
    }

    if (done_something)
        return true;

    for (int pi = 0; pi < sc.pc; ++pi)
        sc.pc_scratch2[pi] = pi;
    std::sort(sc.pc_scratch2.begin(), sc.pc_scratch2.end(),
              [&sc](int a, int b) {
                  int da = sc.placements[a].domino->index;
                  int db = sc.placements[b].domino->index;
                  if (da != db) return da < db;
                  return sc.pc_scratch[a] < sc.pc_scratch[b];
              });

    int di = 0;
    for (int j = 0; j < sc.pc; ++j) {
        while (di <= sc.placements[sc.pc_scratch2[j]].domino->index) {
            assert(di < sc.dc);
            sc.dc_scratch[di++] = j;
        }
    }
    assert(di == sc.dc);

    for (int si = 0; si < sc.wh; ++si) {
        SolverSquare &sq = sc.squares[si];
        if (sq.nplacements < 2)
            continue;

        std::array<int, 4> exclude{};
        assert(sq.nplacements <= static_cast<int>(exclude.size()));
        int n_exclude = 0;
        for (int j = 0; j < sq.nplacements; ++j)
            exclude[n_exclude++] = sc.pc_scratch[sq.placements[j]->index];

        int listsize = 0;
        for (int j = 0; j < sq.nplacements; ++j) {
            SolverDomino *d = sq.placements[j]->domino;
            int listout = 0, listpos = 0;

            for (int k = sc.dc_scratch[d->index];
                 k < sc.pc && sc.placements[sc.pc_scratch2[k]].domino == d;
                 ++k) {
                int chain = sc.pc_scratch[sc.pc_scratch2[k]];
                if (!sc.placements[sc.pc_scratch2[k]].active)
                    continue;

                bool keep = false;
                if (j == 0) {
                    keep = true;
                } else {
                    while (listpos < listsize && sc.wh_scratch[listpos] < chain)
                        ++listpos;
                    keep = (listpos < listsize && sc.wh_scratch[listpos] == chain);
                }

                for (int m = 0; m < n_exclude; ++m)
                    if (chain == exclude[m])
                        keep = false;

                if (keep)
                    sc.wh_scratch[listout++] = chain;
            }

            listsize = listout;
            if (listsize == 0)
                break;
        }

        for (int listpos = 0; listpos < listsize; ++listpos) {
            int chain = sc.wh_scratch[listpos];
#ifdef SOLVER_DIAGNOSTICS
            if (solver_diagnostics) {
                std::printf("all choices for square %s would be ruled out "
                            "by forced chain:", sq.name.c_str());
                for (int pi = 0; pi < sc.pc; ++pi)
                    if (sc.pc_scratch[pi] == chain)
                        std::printf(" %s", sc.placements[pi].name.c_str());
                std::printf("\n");
            }
#endif
            for (int pi = 0; pi < sc.pc; ++pi)
                if (sc.pc_scratch[pi] == chain)
                    rule_out_placement(sc, &sc.placements[pi]);
            done_something = true;
        }
    }

    for (di = 0; di < sc.dc; ++di) {
        SolverDomino &d = sc.dominoes[di];
        if (d.nplacements <= 2)
            continue;

        bool found = false;
        for (int j = 0; j + 1 < d.nplacements && !found; ++j) {
            int cj = sc.pc_scratch[d.placements[j]->index];
            for (int k = j + 1; k < d.nplacements; ++k) {
                int ck = sc.pc_scratch[d.placements[k]->index];
                if ((cj ^ ck) == 1) {
#ifdef SOLVER_DIAGNOSTICS
                    if (solver_diagnostics) {
                        std::printf("domino %s occurs in both complementary "
                                    "forced chains:", d.name.c_str());
                        for (int i = 0; i < sc.pc; ++i)
                            if (sc.pc_scratch[i] == cj)
                                std::printf(" %s", sc.placements[i].name.c_str());
                        std::printf(" and");
                        for (int i = 0; i < sc.pc; ++i)
                            if (sc.pc_scratch[i] == ck)
                                std::printf(" %s", sc.placements[i].name.c_str());
                        std::printf("\n");
                    }
#endif
                    for (int i = d.nplacements; i-- > 0;)
                        if (i != j && i != k)
                            rule_out_placement(sc, d.placements[i]);

                    done_something = true;
                    found = true;
                    break;
                }
            }
        }
    }

    return done_something;
}

int run_solver(SolverScratch &sc, int max_diff_allowed) {
#ifdef SOLVER_DIAGNOSTICS
    if (solver_diagnostics) {
        std::printf("Initial possible placements:\n");
        for (int di = 0; di < sc.dc; ++di) {
            SolverDomino &d = sc.dominoes[di];
            std::printf("  %s:", d.name.c_str());
            for (int j = 0; j < d.nplacements; ++j)
                std::printf(" %s", d.placements[j]->name.c_str());
            std::printf("\n");
        }
    }
#endif

    bool done_something;
    do {
        done_something = false;

        for (int di = 0; di < sc.dc; ++di)
            if (deduce_domino_single_placement(sc, di))
                done_something = true;
        if (done_something) {
            sc.max_diff_used = std::max(sc.max_diff_used, static_cast<int>(DIFF_TRIVIAL));
            continue;
        }

        for (int si = 0; si < sc.wh; ++si)
            if (deduce_square_single_placement(sc, si))
                done_something = true;
        if (done_something) {
            sc.max_diff_used = std::max(sc.max_diff_used, static_cast<int>(DIFF_TRIVIAL));
            continue;
        }

        if (max_diff_allowed <= DIFF_TRIVIAL)
            continue;

        for (int si = 0; si < sc.wh; ++si)
            if (deduce_square_single_domino(sc, si))
                done_something = true;
        if (done_something) {
            sc.max_diff_used = std::max(sc.max_diff_used, static_cast<int>(DIFF_BASIC));
            continue;
        }

        for (int di = 0; di < sc.dc; ++di)
            if (deduce_domino_must_overlap(sc, di))
                done_something = true;
        if (done_something) {
            sc.max_diff_used = std::max(sc.max_diff_used, static_cast<int>(DIFF_BASIC));
            continue;
        }

        for (int pi = 0; pi < sc.pc; ++pi)
            if (deduce_local_duplicate(sc, pi))
                done_something = true;
        if (done_something) {
            sc.max_diff_used = std::max(sc.max_diff_used, static_cast<int>(DIFF_BASIC));
            continue;
        }

        for (int pi = 0; pi < sc.pc; ++pi)
            if (deduce_local_duplicate_2(sc, pi))
                done_something = true;
        if (done_something) {
            sc.max_diff_used = std::max(sc.max_diff_used, static_cast<int>(DIFF_BASIC));
            continue;
        }

        if (deduce_parity(sc))
            done_something = true;
        if (done_something) {
            sc.max_diff_used = std::max(sc.max_diff_used, static_cast<int>(DIFF_BASIC));
            continue;
        }

        if (max_diff_allowed <= DIFF_BASIC)
            continue;

        if (deduce_set(sc, false))
            done_something = true;
        if (done_something) {
            sc.max_diff_used = std::max(sc.max_diff_used, static_cast<int>(DIFF_HARD));
            continue;
        }

        if (max_diff_allowed <= DIFF_HARD)
            continue;

        if (deduce_set(sc, true))
            done_something = true;
        if (done_something) {
            sc.max_diff_used = std::max(sc.max_diff_used, static_cast<int>(DIFF_EXTREME));
            continue;
        }

        if (deduce_forcing_chain(sc))
            done_something = true;
        if (done_something) {
            sc.max_diff_used = std::max(sc.max_diff_used, static_cast<int>(DIFF_EXTREME));
            continue;
        }
    } while (done_something);

#ifdef SOLVER_DIAGNOSTICS
    if (solver_diagnostics) {
        std::printf("Final possible placements:\n");
        for (int di = 0; di < sc.dc; ++di) {
            SolverDomino &d = sc.dominoes[di];
            std::printf("  %s:", d.name.c_str());
            for (int j = 0; j < d.nplacements; ++j)
                std::printf(" %s", d.placements[j]->name.c_str());
            std::printf("\n");
        }
    }
#endif

    for (int di = 0; di < sc.dc; ++di)
        if (sc.dominoes[di].nplacements == 0)
            return 0;
    for (int di = 0; di < sc.dc; ++di)
        if (sc.dominoes[di].nplacements > 1)
            return 2;
    return 1;
}

std::string solution_move_string(const SolverScratch &sc) {
    std::string ret = "S";
    for (int pass = 0; pass < 2; ++pass) {
        char type = (pass == 0) ? 'E' : 'D';
        for (int i = 0; i < sc.pc; ++i) {
            const SolverPlacement &p = sc.placements[i];
            if (pass == 0) {
                if (p.active) continue;
            } else {
                if (!p.active || p.domino->nplacements > 1) continue;
            }
            ret.push_back(';');
            ret.push_back(type);
            ret += std::to_string(p.squares[0]->index);
            ret.push_back(',');
            ret += std::to_string(p.squares[1]->index);
        }
    }
    return ret;
}

/* ----------------------------------------------------------------------
 * Candidate puzzle generator.
 */

struct AllocVal {
    int lo = 0, hi = 0;
    bool confounder = false;
};

struct AllocLoc {
    int sq[2] = {0, 0};
};

struct AllocScratch {
    int n = 0, w = 0, h = 0, wh = 0, dc = 0;
    std::vector<int> layout;
    std::vector<int> numbers;
    std::vector<AllocVal> vals;
    std::vector<AllocLoc> locs;
    std::vector<int> wh_scratch;
    std::vector<int> wh2_scratch;

    explicit AllocScratch(int n_)
        : n(n_),
          w(n_ + 2),
          h(n_ + 1),
          wh(w * h),
          dc(dcount(n_)),
          layout(static_cast<std::size_t>(wh)),
          numbers(static_cast<std::size_t>(wh)),
          vals(static_cast<std::size_t>(dc)),
          locs(static_cast<std::size_t>(dc)),
          wh_scratch(static_cast<std::size_t>(wh)),
          wh2_scratch(static_cast<std::size_t>(wh * 2))
    {
        for (int hi = 0; hi <= n; ++hi) {
            for (int lo = 0; lo <= hi; ++lo) {
                AllocVal &v = vals[dindex(hi, lo)];
                v.lo = lo;
                v.hi = hi;
            }
        }
    }
};

void alloc_make_layout(AllocScratch &as, Random rs) {
    domino_layout_prealloc(as.w, as.h, rs.raw(),
                           as.layout.data(), as.wh_scratch.data(),
                           as.wh2_scratch.data());

    int pos = 0;
    for (int i = 0; i < as.wh; ++i) {
        if (as.layout[i] > i) {
            assert(pos < as.dc);
            as.locs[pos].sq[0] = i;
            as.locs[pos].sq[1] = as.layout[i];
            ++pos;
        }
    }
    assert(pos == as.dc);
}

void alloc_trivial(AllocScratch &as, Random rs) {
    for (int i = 0; i < as.dc; ++i)
        as.wh_scratch[i] = i;
    rs.shuffle(std::span<int>(as.wh_scratch.data(), static_cast<std::size_t>(as.dc)));

    for (int i = 0; i < as.dc; ++i) {
        const AllocVal &val = as.vals[as.wh_scratch[i]];
        const AllocLoc &loc = as.locs[i];
        int which_lo = static_cast<int>(rs.upto(2));
        int which_hi = 1 - which_lo;
        as.numbers[loc.sq[which_lo]] = val.lo;
        as.numbers[loc.sq[which_hi]] = val.hi;
    }
}

bool alloc_find_neighbour(const AllocScratch &as, int p0, int p1, int &n0, int &n1) noexcept {
    int x0 = p0 % as.w, y0 = p0 / as.w, x1 = p1 % as.w, y1 = p1 / as.w;
    int dy = y1 - y0, dx = x1 - x0;
    int nx0 = x0 + dy, ny0 = y0 - dx, nx1 = x1 + dy, ny1 = y1 - dx;

    if (!(nx0 >= 0 && nx0 < as.w && ny0 >= 0 && ny0 < as.h &&
          nx1 >= 1 && nx1 < as.w && ny1 >= 1 && ny1 < as.h))
        return false;

    int np0 = ny0 * as.w + nx0;
    int np1 = ny1 * as.w + nx1;
    if (as.layout[np0] != np1)
        return false;

    n0 = np0;
    n1 = np1;
    return true;
}

bool alloc_try_unique(AllocScratch &as, Random rs) {
    for (int i = 0; i < as.dc; ++i)
        as.wh_scratch[i] = i;
    rs.shuffle(std::span<int>(as.wh_scratch.data(), static_cast<std::size_t>(as.dc)));
    for (int i = 0; i < as.dc; ++i)
        as.wh2_scratch[i] = i;
    rs.shuffle(std::span<int>(as.wh2_scratch.data(), static_cast<std::size_t>(as.dc)));

    std::fill(as.numbers.begin(), as.numbers.end(), -1);

    for (int i = 0; i < as.dc; ++i) {
        const AllocVal &val = as.vals[as.wh_scratch[i]];
        const AllocLoc &loc = as.locs[as.wh2_scratch[i]];
        bool can_lo_0 = true, can_lo_1 = true;
        int n0 = 0, n1 = 0;

        if (alloc_find_neighbour(as, loc.sq[0], loc.sq[1], n0, n1) &&
            (as.numbers[n0] == val.hi || as.numbers[n1] == val.lo))
            can_lo_0 = false;
        if (alloc_find_neighbour(as, loc.sq[1], loc.sq[0], n0, n1) &&
            (as.numbers[n0] == val.hi || as.numbers[n1] == val.lo))
            can_lo_1 = false;

        int which_lo = 0;
        if (!can_lo_0 && !can_lo_1)
            return false;
        else if (can_lo_0 && can_lo_1)
            which_lo = static_cast<int>(rs.upto(2));
        else
            which_lo = can_lo_0 ? 0 : 1;

        int which_hi = 1 - which_lo;
        as.numbers[loc.sq[which_lo]] = val.lo;
        as.numbers[loc.sq[which_hi]] = val.hi;
    }

    return true;
}

bool alloc_try_hard(AllocScratch &as, Random rs) {
    std::fill(as.numbers.begin(), as.numbers.end(), -1);

    for (int i = 0; i < as.dc; ++i)
        as.wh2_scratch[i] = i;
    rs.shuffle(std::span<int>(as.wh2_scratch.data(), static_cast<std::size_t>(as.dc)));

    for (int i = 0; i <= as.n; ++i)
        as.wh_scratch[i] = dindex(i, i);
    rs.shuffle(std::span<int>(as.wh_scratch.data(), static_cast<std::size_t>(as.n + 1)));
    for (int i = 0; i <= as.n; ++i) {
        const AllocLoc &loc = as.locs[as.wh2_scratch[i]];
        as.numbers[loc.sq[0]] = as.numbers[loc.sq[1]] = i;
    }

    for (int i = 0; i < as.dc; ++i)
        as.vals[i].confounder = false;

    for (int y = 0; y < as.h; ++y) {
        for (int x = 0; x < as.w; ++x) {
            int p = y * as.w + x;
            if (as.numbers[p] == -1)
                continue;

            if (x + 1 < as.w) {
                int p1 = y * as.w + (x + 1);
                if (as.layout[p] != p1 && as.numbers[p1] != -1)
                    as.vals[dindex(as.numbers[p], as.numbers[p1])].confounder = true;
            }
            if (y + 1 < as.h) {
                int p1 = (y + 1) * as.w + x;
                if (as.layout[p] != p1 && as.numbers[p1] != -1)
                    as.vals[dindex(as.numbers[p], as.numbers[p1])].confounder = true;
            }
        }
    }

    int confounders_needed = 0;
    for (int i = 0; i < as.dc; ++i)
        if (!as.vals[i].confounder)
            ++confounders_needed;

    int vals = 0;
    for (int hi = 0; hi <= as.n; ++hi)
        for (int lo = 0; lo < hi; ++lo)
            as.wh_scratch[vals++] = dindex(hi, lo);
    rs.shuffle(std::span<int>(as.wh_scratch.data(), static_cast<std::size_t>(vals)));

    int locs = as.dc;

    while (vals > 0) {
        int oldvals = vals;
        int valout = 0;

        for (int valpos = 0; valpos < vals; ++valpos) {
            int validx = as.wh_scratch[valpos];
            const AllocVal &val = as.vals[validx];
            const AllocLoc *chosen_loc = nullptr;
            int chosen_which_lo = 0;

            for (int locpos = 0; locpos < locs && !chosen_loc; ++locpos) {
                int locidx = as.wh2_scratch[locpos];
                const AllocLoc &loc = as.locs[locidx];
                if (as.numbers[loc.sq[0]] != -1)
                    continue;

                int flip = static_cast<int>(rs.upto(2));

                for (int wi = 0; wi < 2 && !chosen_loc; ++wi) {
                    int which_lo = wi ^ flip;
                    int n0 = 0, n1 = 0;

                    if (alloc_find_neighbour(as, loc.sq[which_lo],
                                             loc.sq[1 - which_lo], n0, n1) &&
                        (as.numbers[n0] == val.hi || as.numbers[n1] == val.lo))
                        break;

                    if (confounders_needed == 0) {
                        chosen_loc = &loc;
                        chosen_which_lo = which_lo;
                        break;
                    }

                    for (int si = 0; si < 2 && !chosen_loc; ++si) {
                        int x = loc.sq[si] % as.w, y = loc.sq[si] / as.w;
                        int num = (si == which_lo ? val.lo : val.hi);
                        for (int d = 0; d < 4; ++d) {
                            int dx = (d == 0) ? +1 : (d == 2) ? -1 : 0;
                            int dy = (d == 1) ? +1 : (d == 3) ? -1 : 0;
                            int x1 = x + dx, y1 = y + dy, p1 = y1 * as.w + x1;
                            if (x1 >= 0 && x1 < as.w && y1 >= 0 && y1 < as.h &&
                                as.numbers[p1] != -1 &&
                                !as.vals[dindex(num, as.numbers[p1])].confounder) {
                                chosen_loc = &loc;
                                chosen_which_lo = which_lo;
                                break;
                            }
                        }
                    }
                }
            }

            if (!chosen_loc) {
                as.wh_scratch[valout++] = validx;
                continue;
            }

            as.numbers[chosen_loc->sq[chosen_which_lo]] = val.lo;
            as.numbers[chosen_loc->sq[1 - chosen_which_lo]] = val.hi;

            for (int si = 0; si < 2; ++si) {
                int p = chosen_loc->sq[si];
                int num = as.numbers[p];
                int x = p % as.w, y = p / as.w;
                for (int d = 0; d < 4; ++d) {
                    int dx = (d == 0) ? +1 : (d == 2) ? -1 : 0;
                    int dy = (d == 1) ? +1 : (d == 3) ? -1 : 0;
                    int x1 = x + dx, y1 = y + dy, p1 = y1 * as.w + x1;
                    if (x1 >= 0 && x1 < as.w && y1 >= 0 && y1 < as.h &&
                        p1 != chosen_loc->sq[1 - si] && as.numbers[p1] != -1) {
                        int di = dindex(num, as.numbers[p1]);
                        if (!as.vals[di].confounder)
                            --confounders_needed;
                        as.vals[di].confounder = true;
                    }
                }
            }
        }

        vals = valout;
        if (oldvals == vals)
            break;
    }

    for (int i = 0; i < as.dc; ++i)
        if (!as.vals[i].confounder)
            return false;
    for (int i = 0; i < as.wh; ++i)
        if (as.numbers[i] == -1)
            return false;
    return true;
}

void draw_text_domino(std::string &board, int start, char corner,
                      int dshort, int nshort, char cshort,
                      int dlong, int nlong, char clong) {
    int go_short = nshort * dshort, go_long = nlong * dlong;

    board[start] = corner;
    board[start + go_short] = corner;
    board[start + go_long] = corner;
    board[start + go_short + go_long] = corner;

    for (int i = 1; i < nshort; ++i) {
        int j = start + i * dshort, k = start + i * dshort + go_long;
        if (board[j] != corner) board[j] = cshort;
        if (board[k] != corner) board[k] = cshort;
    }

    for (int i = 1; i < nlong; ++i) {
        int j = start + i * dlong, k = start + i * dlong + go_short;
        if (board[j] != corner) board[j] = clong;
        if (board[k] != corner) board[k] = clong;
    }
}

void draw_tile(Drawing dr, const DrawState &ds, const State &state,
               int x, int y, unsigned long type) {
    int w = state.w;
    int ts = ds.tilesize;
    int cx = ds.coord(x), cy = ds.coord(y);

    auto clip_guard = dr.scoped_clip(cx, cy, ts, ts);
    dr.rect(cx, cy, ts, ts, COL_BACKGROUND);

    unsigned long flags = type & ~TYPE_MASK;
    unsigned long kind = type & TYPE_MASK;
    int nc = COL_TEXT;

    if (kind != TYPE_BLANK) {
        int bg = (flags & DF_CLASH) ? COL_DOMINOCLASH : COL_DOMINO;
        nc = COL_DOMINOTEXT;
        if (flags & DF_FLASH)
            std::swap(nc, bg);

        int coff = ds.domino_coffset();
        int rad = ds.domino_radius();
        int gut = ds.domino_gutter();

        if (kind == TYPE_L || kind == TYPE_T)
            dr.circle(cx + coff, cy + coff, rad, bg, bg);
        if (kind == TYPE_R || kind == TYPE_T)
            dr.circle(cx + ts - 1 - coff, cy + coff, rad, bg, bg);
        if (kind == TYPE_L || kind == TYPE_B)
            dr.circle(cx + coff, cy + ts - 1 - coff, rad, bg, bg);
        if (kind == TYPE_R || kind == TYPE_B)
            dr.circle(cx + ts - 1 - coff, cy + ts - 1 - coff, rad, bg, bg);

        for (int i = 0; i < 2; ++i) {
            int x1 = cx + (i ? gut : coff);
            int y1 = cy + (i ? coff : gut);
            int x2 = cx + ts - 1 - (i ? gut : coff);
            int y2 = cy + ts - 1 - (i ? coff : gut);
            if (kind == TYPE_L)
                x2 = cx + ts + ts / 16;
            else if (kind == TYPE_R)
                x1 = cx - ts / 16;
            else if (kind == TYPE_T)
                y2 = cy + ts + ts / 16;
            else if (kind == TYPE_B)
                y1 = cy - ts / 16;

            dr.rect(x1, y1, x2 - x1 + 1, y2 - y1 + 1, bg);
        }
    } else {
        int gut = ds.domino_gutter();
        if (flags & EDGE_T)
            dr.rect(cx + gut, cy, ts - 2 * gut, 1, COL_EDGE);
        if (flags & EDGE_B)
            dr.rect(cx + gut, cy + ts - 1, ts - 2 * gut, 1, COL_EDGE);
        if (flags & EDGE_L)
            dr.rect(cx, cy + gut, 1, ts - 2 * gut, COL_EDGE);
        if (flags & EDGE_R)
            dr.rect(cx + ts - 1, cy + gut, 1, ts - 2 * gut, COL_EDGE);
        nc = COL_TEXT;
    }

    if (flags & DF_CURSOR) {
        int curx = static_cast<int>(((flags & DF_CURSOR_XMASK) / DF_CURSOR_XBASE) & 3u);
        int cury = static_cast<int>(((flags & DF_CURSOR_YMASK) / DF_CURSOR_YBASE) & 3u);
        int ox = cx + curx * ts / 2;
        int oy = cy + cury * ts / 2;

        dr.rect_corners(ox, oy, ds.cursor_radius(), nc);
        if (flags & DF_CURSOR_USEFUL)
            dr.rect_corners(ox, oy, ds.cursor_radius() + 1, nc);
    }

    if (flags & DF_HIGHLIGHT_1)
        nc = COL_HIGHLIGHT_1;
    else if (flags & DF_HIGHLIGHT_2)
        nc = COL_HIGHLIGHT_2;

    dr.text(cx + ts / 2, cy + ts / 2, FONT_VARIABLE, ts / 2,
            ALIGN_HCENTRE | ALIGN_VCENTRE, nc,
            std::to_string((*state.numbers)[static_cast<std::size_t>(y * w + x)]));

    dr.update(cx, cy, ts, ts);
}

MoveResult from_c_move_result(char *r) noexcept {
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    return MoveResult::none();
}

} // namespace

class DominosaGame final : public Game {
public:
    const char *name() const override { return "Dominosa"; }
    const char *winhelp_topic() const override { return "games.dominosa"; }
    const char *htmlhelp_topic() const override { return "dominosa"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &gp) const override {
        return static_cast<const Params &>(gp).n < 1000;
    }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(6, DIFF_BASIC);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &spec : kPresets) {
            std::string title = "Order " + std::to_string(spec.n) + ", " +
                                kDiffNames[static_cast<std::size_t>(spec.diff)];
            out.push_back({std::move(title), std::make_unique<Params>(spec.n, spec.diff)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();

        params.n = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;

        while (*p) {
            char c = *p++;
            if (c == 'a') {
                params.diff = DIFF_AMBIGUOUS;
            } else if (c == 'd') {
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
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string out = std::to_string(p.n);
        if (full) {
            out.push_back('d');
            out.push_back(kDiffChars[static_cast<std::size_t>(p.diff)]);
        }
        return out;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Maximum number on dominoes", p.n),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(std::atoi(cfg[0].sval.c_str()), cfg[1].selected);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.n < 1)
            return "Maximum face number must be at least one";
        if (p.n > INT_MAX - 2 || p.n + 2 > INT_MAX / (p.n + 1))
            return "Maximum face number must not be unreasonably large";
        if (p.diff >= DIFFCOUNT)
            return "Unknown difficulty rating";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        int n = params.n, w = n + 2, h = n + 1, wh = w * h, diff = params.diff;

#ifndef OMIT_DIFFICULTY_CAP
        if (diff != DIFF_AMBIGUOUS) {
            if (n == 1 && diff > DIFF_TRIVIAL) diff = DIFF_TRIVIAL;
            if (n == 2 && diff > DIFF_BASIC) diff = DIFF_BASIC;
        }
#endif

        SolverScratch sc(n);
        AllocScratch as(n);

        while (true) {
            alloc_make_layout(as, rs);

            if (diff == DIFF_AMBIGUOUS) {
                alloc_trivial(as, rs);
            } else if (diff < DIFF_HARD) {
                if (!alloc_try_unique(as, rs))
                    continue;
            } else {
                if (!alloc_try_hard(as, rs))
                    continue;

                solver_setup_grid(sc, as.numbers);
                if (run_solver(sc, DIFF_BASIC) < 2)
                    continue;

                bool ok = true;
                for (int di = 0; di < sc.dc; ++di) {
                    if (sc.dominoes[di].nplacements <= 1) {
                        ok = false;
                        break;
                    }
                }
                if (!ok)
                    continue;
            }

            if (diff != DIFF_AMBIGUOUS) {
                solver_setup_grid(sc, as.numbers);
                int solver_result = run_solver(sc, diff);
                if (solver_result > 1)
                    continue;
                if (sc.max_diff_used < diff)
                    continue;
            }

            break;
        }

#ifdef GENERATION_DIAGNOSTICS
        for (int j = 0; j < h; ++j) {
            for (int i = 0; i < w; ++i)
                std::putchar('0' + as.numbers[j * w + i]);
            std::putchar('\n');
        }
        std::putchar('\n');
#endif

        std::string ret;
        for (int i = 0; i < wh; ++i) {
            int k = as.numbers[i];
            if (k < 10) {
                ret.push_back(static_cast<char>('0' + k));
            } else {
                ret.push_back('[');
                ret += std::to_string(k);
                ret.push_back(']');
            }
        }

        std::string auxinfo(static_cast<std::size_t>(wh), '.');
        for (int i = 0; i < wh; ++i) {
            int v = as.layout[i];
            auxinfo[static_cast<std::size_t>(i)] =
                (v == i + 1 ? 'L' : v == i - 1 ? 'R' :
                 v == i + w ? 'T' : v == i - w ? 'B' : '.');
        }
        aux = std::move(auxinfo);

        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        int n = params.n, w = n + 2, h = n + 1, wh = w * h;
        std::vector<int> occurrences(static_cast<std::size_t>(n + 1), 0);
        const char *ret = nullptr;
        std::size_t pos = 0;

        for (int i = 0; i < wh; ++i) {
            if (pos >= desc.size()) {
                if (!ret) ret = "Game description is too short";
            } else {
                int j = -1;
                if (desc[pos] >= '0' && desc[pos] <= '9') {
                    j = desc[pos++] - '0';
                } else if (desc[pos] == '[') {
                    ++pos;
                    std::size_t start = pos;
                    while (pos < desc.size() &&
                           std::isdigit(static_cast<unsigned char>(desc[pos])))
                        ++pos;
                    j = std::atoi(std::string(desc.substr(start, pos - start)).c_str());
                    if (pos >= desc.size() || desc[pos] != ']') {
                        if (!ret) ret = "Missing ']' in game description";
                    } else {
                        ++pos;
                    }
                } else {
                    if (!ret) ret = "Invalid syntax in game description";
                }
                if (j < 0 || j > n) {
                    if (!ret) ret = "Number out of range in game description";
                } else {
                    occurrences[static_cast<std::size_t>(j)]++;
                }
            }
        }

        if (pos < desc.size() && !ret)
            ret = "Game description is too long";

        if (!ret) {
            for (int i = 0; i <= n; ++i) {
                if (occurrences[static_cast<std::size_t>(i)] != n + 2) {
                    ret = "Incorrect number balance in game description";
                    break;
                }
            }
        }

        return ret;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        int n = params.n, w = n + 2, h = n + 1, wh = w * h;

        auto state = std::make_unique<State>();
        state->params = params;
        state->w = w;
        state->h = h;
        state->grid.resize(static_cast<std::size_t>(wh));
        for (int i = 0; i < wh; ++i)
            state->grid[static_cast<std::size_t>(i)] = i;
        state->edges.assign(static_cast<std::size_t>(wh), 0);

        auto nums = std::make_shared<std::vector<int>>(static_cast<std::size_t>(wh));
        std::size_t pos = 0;
        for (int i = 0; i < wh; ++i) {
            assert(pos < desc.size());
            int j = 0;
            if (desc[pos] >= '0' && desc[pos] <= '9') {
                j = desc[pos++] - '0';
            } else {
                assert(desc[pos] == '[');
                ++pos;
                std::size_t start = pos;
                while (pos < desc.size() &&
                       std::isdigit(static_cast<unsigned char>(desc[pos])))
                    ++pos;
                j = std::atoi(std::string(desc.substr(start, pos - start)).c_str());
                assert(pos < desc.size() && desc[pos] == ']');
                ++pos;
            }
            assert(j >= 0 && j <= n);
            (*nums)[static_cast<std::size_t>(i)] = j;
        }
        state->numbers = std::move(nums);
        return state;
    }

    std::optional<std::string> solve(const GameState &orig, const GameState &,
                                     const char *aux, const char **) const override {
        const auto &state = static_cast<const State &>(orig);
        int n = state.params.n, w = n + 2, h = n + 1, wh = w * h;

        if (aux) {
            std::string ret = "S";
            for (int i = 0; i < wh; ++i) {
                if (aux[i] == 'L') {
                    ret += ";D" + std::to_string(i) + "," + std::to_string(i + 1);
                } else if (aux[i] == 'T') {
                    ret += ";D" + std::to_string(i) + "," + std::to_string(i + w);
                }
            }
            return ret;
        }

        SolverScratch sc(n);
        solver_setup_grid(sc, *state.numbers);
        run_solver(sc, DIFFCOUNT);
        return solution_move_string(sc);
    }

    std::string text_format(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.w, h = state.h;
        int cw = 4, ch = 2, gw = cw * w + 2, gh = ch * h + 1, len = gw * gh;
        std::string board(static_cast<std::size_t>(len), ' ');

        for (int r = 0; r < h; ++r) {
            for (int c = 0; c < w; ++c) {
                int cell = r * ch * gw + cw * c;
                int center = cell + gw * ch / 2 + cw / 2;
                int i = r * w + c;
                int num = (*state.numbers)[static_cast<std::size_t>(i)];

                if (num < 100) {
                    board[center] = static_cast<char>('0' + num % 10);
                    if (num >= 10) board[center - 1] = static_cast<char>('0' + num / 10);
                } else {
                    board[center + 1] = static_cast<char>('0' + num % 10);
                    board[center] = static_cast<char>('0' + num / 10 % 10);
                    board[center - 1] = static_cast<char>('0' + num / 100);
                }

                if (state.edges[i] & EDGE_L) board[center - cw / 2] = '|';
                if (state.edges[i] & EDGE_R) board[center + cw / 2] = '|';
                if (state.edges[i] & EDGE_T) board[center - gw] = '-';
                if (state.edges[i] & EDGE_B) board[center + gw] = '-';

                if (state.grid[i] == i || state.grid[i] < i)
                    continue;
                assert(state.grid[i] == i + 1 || state.grid[i] == i + w);
                if (state.grid[i] == i + 1)
                    draw_text_domino(board, cell, '+', gw, ch, '|', +1, 2 * cw, '-');
                else if (state.grid[i] == i + w)
                    draw_text_domino(board, cell, '+', +1, cw, '-', gw, 2 * ch, '|');
            }
            board[r * ch * gw + gw - 1] = '\n';
            board[r * ch * gw + gw + gw - 1] = '\n';
        }
        board[len - 1] = '\n';
        return board;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cur_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    void changed_state(GameUI &gui, const GameState &old_gs,
                       const GameState &new_gs) const override {
        auto &ui = static_cast<UI &>(gui);
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        if (!oldstate.completed && newstate.completed)
            ui.cur_visible = false;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs,
                                  int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &state = static_cast<const State &>(gs);
        if (IS_CURSOR_SELECT(button)) {
            int w = state.w;
            if (!((ui.cur_x ^ ui.cur_y) & 1))
                return "";
            int d1 = (ui.cur_y / 2) * w + (ui.cur_x / 2);
            int d2 = ((ui.cur_y + 1) / 2) * w + ((ui.cur_x + 1) / 2);

            if (button == CURSOR_SELECT2 &&
                (state.grid[d1] != d1 || state.grid[d2] != d2))
                return "";
            if (button == CURSOR_SELECT)
                return (state.grid[d1] == d2) ? "Remove" : "Place";
            int edge = (d2 == d1 + 1) ? EDGE_R : EDGE_B;
            return (state.edges[d1] & edge) ? "Remove" : "Line";
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int w = state.w, h = state.h;

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            int tx = ds.from_coord(x), ty = ds.from_coord(y), t = ty * w + tx;
            if (tx < 0 || tx >= w || ty < 0 || ty >= h)
                return MoveResult::unused();

            int dx = 2 * (x - ds.coord(tx)) - ds.tilesize;
            int dy = 2 * (y - ds.coord(ty)) - ds.tilesize;

            if (button == RIGHT_BUTTON &&
                std::abs(dx) < ds.tilesize * 2 / 5 &&
                std::abs(dy) < ds.tilesize * 2 / 5) {
                int num = (*state.numbers)[static_cast<std::size_t>(t)];
                if (ui.highlight_1 == num) {
                    ui.highlight_1 = -1;
                } else if (ui.highlight_2 == num) {
                    ui.highlight_2 = -1;
                } else if (ui.highlight_1 == -1) {
                    ui.highlight_1 = num;
                } else if (ui.highlight_2 == -1) {
                    ui.highlight_2 = num;
                }
                return MoveResult::ui_update();
            }

            int d1 = 0, d2 = 0;
            if (std::abs(dx) > std::abs(dy) && dx < 0 && tx > 0)
                d1 = t - 1, d2 = t;
            else if (std::abs(dx) > std::abs(dy) && dx > 0 && tx + 1 < w)
                d1 = t, d2 = t + 1;
            else if (std::abs(dy) > std::abs(dx) && dy < 0 && ty > 0)
                d1 = t - w, d2 = t;
            else if (std::abs(dy) > std::abs(dx) && dy > 0 && ty + 1 < h)
                d1 = t, d2 = t + w;
            else
                return MoveResult::no_effect();

            if (button == RIGHT_BUTTON &&
                (state.grid[d1] != d1 || state.grid[d2] != d2))
                return MoveResult::no_effect();

            ui.cur_visible = false;
            std::string mv;
            mv.push_back(button == RIGHT_BUTTON ? 'E' : 'D');
            mv += std::to_string(d1) + "," + std::to_string(d2);
            return MoveResult::move(std::move(mv));
        } else if (IS_CURSOR_MOVE(button)) {
            return from_c_move_result(
                move_cursor(button, &ui.cur_x, &ui.cur_y, 2 * w - 1, 2 * h - 1,
                            false, &ui.cur_visible));
        } else if (IS_CURSOR_SELECT(button)) {
            if (!((ui.cur_x ^ ui.cur_y) & 1))
                return MoveResult::no_effect();
            int d1 = (ui.cur_y / 2) * w + (ui.cur_x / 2);
            int d2 = ((ui.cur_y + 1) / 2) * w + ((ui.cur_x + 1) / 2);

            if (button == CURSOR_SELECT2 &&
                (state.grid[d1] != d1 || state.grid[d2] != d2))
                return MoveResult::no_effect();

            std::string mv;
            mv.push_back(button == CURSOR_SELECT2 ? 'E' : 'D');
            mv += std::to_string(d1) + "," + std::to_string(d2);
            return MoveResult::move(std::move(mv));
        } else {
            int ch = button & ~MOD_NUM_KEYPAD;
            if (ch >= '0' && ch <= '9') {
                int num = ch - '0';
                if (num > state.params.n)
                    return MoveResult::unused();
                if (ui.highlight_1 == num)
                    ui.highlight_1 = -1;
                else if (ui.highlight_2 == num)
                    ui.highlight_2 = -1;
                else if (ui.highlight_1 == -1)
                    ui.highlight_1 = num;
                else if (ui.highlight_2 == -1)
                    ui.highlight_2 = num;
                else
                    return MoveResult::no_effect();
                return MoveResult::ui_update();
            }
        }

        return MoveResult::unused();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move_sv) const override {
        const auto &state = static_cast<const State &>(gs);
        int n = state.params.n, w = n + 2, h = n + 1, wh = w * h;
        auto ret = std::make_unique<State>(state);

        std::string mstr(move_sv);
        const char *move = mstr.c_str();

        while (*move) {
            int d1 = 0, d2 = 0, p = 0;
            if (move[0] == 'S') {
                ret->cheated = true;
                for (int i = 0; i < wh; ++i) {
                    ret->grid[i] = i;
                    ret->edges[i] = 0;
                }
                ++move;
            } else if (move[0] == 'D' &&
                       std::sscanf(move + 1, "%d,%d%n", &d1, &d2, &p) == 2 &&
                       d1 >= 0 && d1 < wh && d2 >= 0 && d2 < wh && d1 < d2 &&
                       (d2 - d1 == 1 || d2 - d1 == w)) {
                if (ret->grid[d1] == d2) {
                    assert(ret->grid[d2] == d1);
                    ret->grid[d1] = d1;
                    ret->grid[d2] = d2;
                } else {
                    int d3 = ret->grid[d1];
                    if (d3 != d1) ret->grid[d3] = d3;
                    d3 = ret->grid[d2];
                    if (d3 != d2) ret->grid[d3] = d3;

                    ret->grid[d1] = d2;
                    ret->grid[d2] = d1;

                    auto clear_edges = [&](int idx) {
                        if (ret->edges[idx] & EDGE_L) {
                            assert(idx - 1 >= 0);
                            ret->edges[idx - 1] &= ~EDGE_R;
                        }
                        if (ret->edges[idx] & EDGE_R) {
                            assert(idx + 1 < wh);
                            ret->edges[idx + 1] &= ~EDGE_L;
                        }
                        if (ret->edges[idx] & EDGE_T) {
                            assert(idx - w >= 0);
                            ret->edges[idx - w] &= ~EDGE_B;
                        }
                        if (ret->edges[idx] & EDGE_B) {
                            assert(idx + w < wh);
                            ret->edges[idx + w] &= ~EDGE_T;
                        }
                        ret->edges[idx] = 0;
                    };
                    clear_edges(d1);
                    clear_edges(d2);
                }
                move += p + 1;
            } else if (move[0] == 'E' &&
                       std::sscanf(move + 1, "%d,%d%n", &d1, &d2, &p) == 2 &&
                       d1 >= 0 && d1 < wh && d2 >= 0 && d2 < wh && d1 < d2 &&
                       ret->grid[d1] == d1 && ret->grid[d2] == d2 &&
                       (d2 - d1 == 1 || d2 - d1 == w)) {
                if (d2 == d1 + 1) {
                    ret->edges[d1] ^= EDGE_R;
                    ret->edges[d2] ^= EDGE_L;
                } else {
                    ret->edges[d1] ^= EDGE_B;
                    ret->edges[d2] ^= EDGE_T;
                }
                move += p + 1;
            } else {
                return nullptr;
            }

            if (*move) {
                if (*move != ';')
                    return nullptr;
                ++move;
            }
        }

        if (!ret->completed) {
            int ok = 0;
            std::vector<bool> used(static_cast<std::size_t>(tri(n + 1)), false);
            for (int i = 0; i < wh; ++i) {
                if (ret->grid[i] > i) {
                    int n1 = (*ret->numbers)[static_cast<std::size_t>(i)];
                    int n2 = (*ret->numbers)[static_cast<std::size_t>(ret->grid[i])];
                    int di = dindex(n1, n2);
                    assert(di >= 0 && di < tri(n + 1));
                    if (!used[static_cast<std::size_t>(di)]) {
                        used[static_cast<std::size_t>(di)] = true;
                        ++ok;
                    }
                }
            }
            if (ok == dcount(n))
                ret->completed = true;
        }

        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *,
                      int &x, int &y) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.n + 2, h = params.n + 1;
        int border = tilesize * 3 / 4;
        x = w * tilesize + 2 * border;
        y = h * tilesize + 2 * border;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &,
                  int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3];
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND]  = {bg[0], bg[1], bg[2]};
        ret[COL_TEXT]        = {0.0f, 0.0f, 0.0f};
        ret[COL_DOMINO]      = {0.0f, 0.0f, 0.0f};
        ret[COL_DOMINOCLASH] = {0.5f, 0.0f, 0.0f};
        ret[COL_DOMINOTEXT]  = {1.0f, 1.0f, 1.0f};
        ret[COL_EDGE]        = {bg[0] * 2 / 3, bg[1] * 2 / 3, bg[2] * 2 / 3};
        ret[COL_HIGHLIGHT_1] = {0.85f, 0.20f, 0.20f};
        ret[COL_HIGHLIGHT_2] = {0.30f, 0.85f, 0.20f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = state.w;
        ds->h = state.h;
        ds->visible.assign(static_cast<std::size_t>(ds->w * ds->h), 0xFFFFu);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds, const GameState *,
                const GameState &new_gs, int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int n = state.params.n, w = state.w, h = state.h, wh = w * h;

        std::vector<unsigned char> used(static_cast<std::size_t>(tri(n + 1)), 0);
        for (int i = 0; i < wh; ++i) {
            if (state.grid[i] > i) {
                int n1 = (*state.numbers)[static_cast<std::size_t>(i)];
                int n2 = (*state.numbers)[static_cast<std::size_t>(state.grid[i])];
                int di = dindex(n1, n2);
                assert(di >= 0 && di < tri(n + 1));
                if (used[static_cast<std::size_t>(di)] < 2)
                    used[static_cast<std::size_t>(di)]++;
            }
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int idx = y * w + x;
                unsigned long c = TYPE_BLANK;

                if (state.grid[idx] == idx - 1) c = TYPE_R;
                else if (state.grid[idx] == idx + 1) c = TYPE_L;
                else if (state.grid[idx] == idx - w) c = TYPE_B;
                else if (state.grid[idx] == idx + w) c = TYPE_T;

                int n1 = (*state.numbers)[static_cast<std::size_t>(idx)];
                if (c != TYPE_BLANK) {
                    int n2 = (*state.numbers)[static_cast<std::size_t>(state.grid[idx])];
                    if (used[static_cast<std::size_t>(dindex(n1, n2))] > 1)
                        c |= DF_CLASH;
                } else {
                    c |= state.edges[idx];
                }

                if (n1 == ui.highlight_1) c |= DF_HIGHLIGHT_1;
                if (n1 == ui.highlight_2) c |= DF_HIGHLIGHT_2;
                if (flashtime != 0.0f) c |= DF_FLASH;

                if (ui.cur_visible) {
                    unsigned curx = static_cast<unsigned>(ui.cur_x - (2 * x - 1));
                    unsigned cury = static_cast<unsigned>(ui.cur_y - (2 * y - 1));
                    if (curx < 3 && cury < 3) {
                        c |= (DF_CURSOR |
                              (curx * DF_CURSOR_XBASE) |
                              (cury * DF_CURSOR_YBASE));
                        if ((ui.cur_x ^ ui.cur_y) & 1)
                            c |= DF_CURSOR_USEFUL;
                    }
                }

                if (ds.visible[idx] != c) {
                    draw_tile(dr, ds, state, x, y, c);
                    ds.visible[idx] = c;
                }
            }
        }
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *gui) const override {
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        auto &ui = *static_cast<UI *>(gui);
        if (!oldstate.completed && newstate.completed &&
            !oldstate.cheated && !newstate.cheated) {
            ui.highlight_1 = ui.highlight_2 = -1;
            return kFlashTime;
        }
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cur_visible) {
            *x = ds.border() + ((2 * ui.cur_x + 1) * ds.tilesize) / 4;
            *y = ds.border() + ((2 * ui.cur_y + 1) * ds.tilesize) / 4;
            *w = *h = ds.tilesize / 2 + 2;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *gui,
                    float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 600, gui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *,
               int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        DrawState ds;
        ds.tilesize = tilesize;

        int c = print_mono_colour(dr.raw(), 1); assert(c == COL_BACKGROUND);
        c = print_mono_colour(dr.raw(), 0); assert(c == COL_TEXT);
        c = print_mono_colour(dr.raw(), 0); assert(c == COL_DOMINO);
        c = print_mono_colour(dr.raw(), 0); assert(c == COL_DOMINOCLASH);
        c = print_mono_colour(dr.raw(), 1); assert(c == COL_DOMINOTEXT);
        c = print_mono_colour(dr.raw(), 0); assert(c == COL_EDGE);
        (void)c;

        int w = state.w, h = state.h;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int idx = y * w + x;
                unsigned long kind = TYPE_BLANK;
                if (state.grid[idx] == idx - 1) kind = TYPE_R;
                else if (state.grid[idx] == idx + 1) kind = TYPE_L;
                else if (state.grid[idx] == idx - w) kind = TYPE_B;
                else if (state.grid[idx] == idx + w) kind = TYPE_T;
                draw_tile(dr, ds, state, x, y, kind);
            }
        }
    }
};

} // namespace puzzles::dominosa_game

PUZZLES_REGISTER_GAME(dominosa, puzzles::dominosa_game::DominosaGame)

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::dominosa_game;
    DominosaGame game;
    const char *progname = argv[0];
    char *id = nullptr;
    int maxdiff = DIFFCOUNT;
    bool grade = false, diagnostics = false;

    while (--argc > 0) {
        char *p = *++argv;
        if (std::strcmp(p, "-v") == 0) {
            diagnostics = true;
        } else if (std::strcmp(p, "-g") == 0) {
            grade = true;
        } else if (std::strncmp(p, "-d", 2) == 0 && p[2] && !p[3]) {
            bool bad = true;
            for (int i = 0; i < DIFFCOUNT; ++i) {
                if (i != DIFF_AMBIGUOUS && kDiffChars[static_cast<std::size_t>(i)] == p[2]) {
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

    auto gp = game.default_params();
    game.decode_params(*gp, id);
    if (const char *err = game.validate_desc(*gp, desc)) {
        std::fprintf(stderr, "%s: %s\n", progname, err);
        return 1;
    }
    auto gs = game.new_game(nullptr, *gp, desc);
    const auto &p = static_cast<const Params &>(*gp);
    const auto &s = static_cast<const State &>(*gs);

    solver_diagnostics = diagnostics;
    SolverScratch sc(p.n);
    solver_setup_grid(sc, *s.numbers);
    int retd = run_solver(sc, maxdiff);
    if (retd == 0) {
        std::printf("Puzzle is inconsistent\n");
    } else if (grade) {
        std::printf("Difficulty rating: %s\n",
                    kDiffNames[static_cast<std::size_t>(sc.max_diff_used)]);
    } else {
        std::string move = solution_move_string(sc);
        auto s2 = game.execute_move(s, move);
        std::string text = game.text_format(*s2);
        std::fputs(text.c_str(), stdout);
        if (retd > 1)
            std::printf("Could not deduce a unique solution\n");
    }

    return 0;
}

#endif
