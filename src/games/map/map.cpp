/*
 * map.cpp: Game involving four-colouring a map.
 */

#include "puzzles/dsf.hpp"
#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace puzzles::map_game {

#if defined STANDALONE_SOLVER
#define SOLVER_DIAGNOSTICS
bool verbose = false;
#elif defined SOLVER_DIAGNOSTICS
constexpr bool verbose = true;
#endif

constexpr int kFour = 4;
constexpr int kThree = kFour - 1;
constexpr int kFive = kFour + 1;

enum Difficulty {
    DIFF_EASY,
    DIFF_NORMAL,
    DIFF_HARD,
    DIFF_RECURSE,
    DIFFCOUNT
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {
    "Easy", "Normal", "Hard", "Unreasonable"
};
constexpr std::array<char, DIFFCOUNT> kDiffChars = { 'e', 'n', 'h', 'u' };
constexpr const char *kDiffConfig = ":Easy:Normal:Hard:Unreasonable";

enum Edge { TE, BE, LE, RE };

enum Colour {
    COL_BACKGROUND,
    COL_GRID,
    COL_0, COL_1, COL_2, COL_3,
    COL_ERROR, COL_ERRTEXT,
    NCOLOURS
};

enum PrefItem {
    PREF_FLASH_TYPE,
    PREF_SHOW_NUMBERS,
    PREF_STIPPLE_STYLE,
    N_PREF_ITEMS
};

enum FlashType {
    FLASH_CYCLIC,
    FLASH_EACH_TO_WHITE,
    FLASH_ALL_TO_WHITE
};

constexpr unsigned long kErrBase      = 0x00800000UL;
constexpr unsigned long kErrMask      = 0xFF800000UL;
constexpr unsigned long kPencilTBase  = 0x00080000UL;
constexpr unsigned long kPencilBBase  = 0x00008000UL;
constexpr unsigned long kPencilMask   = 0x007F8000UL;
constexpr unsigned long kShowNumbers  = 0x00004000UL;

constexpr std::array<RGB, kFour> kMapColours = {{
#ifdef VIVID_COLOURS
    {0.75f, 0.25f, 0.25f},
    {0.30f, 0.70f, 0.30f},
    {0.30f, 0.30f, 0.70f},
    {0.85f, 0.85f, 0.10f},
#else
    {0.70f, 0.50f, 0.40f},
    {0.80f, 0.70f, 0.40f},
    {0.50f, 0.60f, 0.40f},
    {0.55f, 0.45f, 0.35f},
#endif
}};

constexpr std::array<int, kFour> kMapHatching = {
    HATCH_VERT, HATCH_SLASH, HATCH_HORIZ, HATCH_BACKSLASH
};

struct Params : Cloneable<Params, GameParams> {
#ifdef PORTRAIT_SCREEN
    int w = 16;
    int h = 18;
#else
    int w = 20;
    int h = 15;
#endif
    int n = 30;
    int diff = DIFF_NORMAL;

    Params() = default;
    Params(int w_, int h_, int n_, int diff_) : w(w_), h(h_), n(n_), diff(diff_) {}
};

struct MapData {
    std::vector<int> map;             // 4 * w * h (TE, BE, LE, RE quadrants)
    std::vector<int> graph;           // sorted edge list (v1 * n + v2)
    int n = 0;
    std::vector<std::uint8_t> immutable;
    std::vector<int> edgex;
    std::vector<int> edgey;
    std::vector<int> regionx;
    std::vector<int> regiony;
};

struct State : Cloneable<State, GameState> {
    Params p;
    std::shared_ptr<MapData> map;
    std::vector<int> colouring;
    std::vector<int> pencil;
    bool completed = false;
    bool cheated = false;
};

struct UI : GameUI {
    int drag_colour = -2;
    int drag_pencil = 0;
    int dragx = -1;
    int dragy = -1;
    bool show_numbers = false;
    bool large_stipples = false;

    int cur_x = 0;
    int cur_y = 0;
    int cur_lastmove = 0;
    bool cur_visible = false;
    bool cur_moved = false;

    int flash_type = FLASH_CYCLIC;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    Grid2D<unsigned long> drawn;
    Grid2D<unsigned long> todraw;
    bool started = false;
    int dragx = -1;
    int dragy = -1;
    bool drag_visible = false;
    ::drawing *dr = nullptr;
    blitter *bl = nullptr;

    ~DrawState() override {
        if (bl)
            blitter_free(dr, bl);
    }

    int border() const noexcept { return tilesize; }
    int coord(int x) const noexcept { return x * tilesize + border(); }
    int from_coord(int x) const noexcept { return (x - border() + tilesize) / tilesize - 1; }
};

namespace {

/* ----------------------------------------------------------------------
 * Cumulative frequency table functions.
 */

void cf_add(std::vector<int> &table, int sym, int count) noexcept {
    int bit = 1;
    while (sym != 0) {
        if (sym & bit) {
            table[sym] += count;
            sym &= ~bit;
        }
        bit <<= 1;
    }
    table[0] += count;
}

int cf_clookup(const std::vector<int> &table, int n, int sym) noexcept {
    if (sym == 0)
        return 0;
    assert(0 < sym && sym <= n);

    int count = table[0];
    int bit = 1;
    while (bit < n) bit <<= 1;
    int limit = n;

    while (bit > 0) {
        int index = ((sym + bit - 1) & ~(bit * 2 - 1)) + bit;
        if (index < limit) {
            count -= table[index];
            limit = index;
        }
        bit >>= 1;
    }
    return count;
}

int cf_slookup(const std::vector<int> &table, int n, int sym) noexcept {
    assert(0 <= sym && sym < n);
    int count = table[sym];
    for (int bit = 1; sym + bit < n && !(sym & bit); bit <<= 1)
        count -= table[sym + bit];
    return count;
}

int cf_whichsym(const std::vector<int> &table, int n, int count) noexcept {
    assert(count >= 0 && count < table[0]);
    int bit = 1;
    while (bit < n) bit <<= 1;
    int sym = 0;
    int top = table[0];

    while (bit > 0) {
        if (sym + bit < n) {
            if (count >= top - table[sym + bit])
                sym += bit;
            else
                top -= table[sym + bit];
        }
        bit >>= 1;
    }
    return sym;
}

/* ----------------------------------------------------------------------
 * Map generation.
 */

constexpr int kWeightIncreased = 2;
constexpr int kWeightDecreased = 4;
constexpr int kWeightUnchanged = 3;

int extend_options(int w, int h, int n, const std::vector<int> &map,
                   int x, int y, int index) {
    if (map[y * w + x] >= 0) {
        assert(index < 0);
        return 0;
    }

    std::array<int, 8> col{};
    for (int dy = -1; dy <= +1; ++dy) {
        for (int dx = -1; dx <= +1; ++dx) {
            int idx = (dy < 0 ? 6 - dx : dy > 0 ? 2 + dx : 2 * (1 + dx));
            if (x + dx >= 0 && x + dx < w && y + dy >= 0 && y + dy < h)
                col[idx] = map[(y + dy) * w + (x + dx)];
            else
                col[idx] = -1;
        }
    }

    int total = 0;
    for (int c = 0; c < n; ++c) {
        int neighbours = 0;
        for (int i = 0; i < 8; i += 2)
            if (col[i] == c)
                ++neighbours;
        if (!neighbours)
            continue;

        int runs = 0;
        for (int i = 0; i < 8; ++i)
            if (col[i] == c && col[(i + 1) & 7] != c)
                ++runs;
        if (runs > 1)
            continue;

        assert(runs == 1);
        assert(neighbours > 0 && neighbours < 4);
        int count = (neighbours == 1 ? kWeightIncreased :
                     neighbours == 2 ? kWeightUnchanged : kWeightDecreased);

        total += count;
        if (index >= 0 && index < count)
            return c;
        index -= count;
    }

    assert(index < 0);
    return total;
}

void genmap(int w, int h, int n, std::vector<int> &map, Random rs) {
    int wh = w * h;
    assert(n <= wh);

    std::vector<int> tmp(static_cast<std::size_t>(wh));
    for (int i = 0; i < wh; ++i) {
        map[i] = -1;
        tmp[i] = i;
    }

    int k = wh;
    for (int i = 0; i < n; ++i) {
        int j = static_cast<int>(rs.upto(static_cast<unsigned long>(k)));
        map[tmp[j]] = i;
        tmp[j] = tmp[--k];
    }

    std::fill(tmp.begin(), tmp.end(), 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            cf_add(tmp, y * w + x, extend_options(w, h, n, map, x, y, -1));

    while (tmp[0] > 0) {
        int pick = static_cast<int>(rs.upto(static_cast<unsigned long>(tmp[0])));
        int sq = cf_whichsym(tmp, wh, pick);
        pick -= cf_clookup(tmp, wh, sq);
        int x = sq % w;
        int y = sq / w;
        map[sq] = extend_options(w, h, n, map, x, y, pick);

        for (int yy = std::max(y - 1, 0); yy < std::min(y + 2, h); ++yy) {
            for (int xx = std::max(x - 1, 0); xx < std::min(x + 2, w); ++xx) {
                cf_add(tmp, yy * w + xx,
                       -cf_slookup(tmp, wh, yy * w + xx) +
                       extend_options(w, h, n, map, xx, yy, -1));
            }
        }
    }

    std::fill(tmp.begin(), tmp.begin() + n, -1);
    k = 0;
    for (int i = 0; i < wh; ++i) {
        assert(map[i] >= 0);
        if (tmp[map[i]] < 0)
            tmp[map[i]] = k++;
        map[i] = tmp[map[i]];
    }
}

/* ----------------------------------------------------------------------
 * Graph helpers.
 */

std::vector<int> gengraph(int w, int h, int n, const std::vector<int> &map) {
    std::vector<std::uint8_t> adj(static_cast<std::size_t>(n) * static_cast<std::size_t>(n), 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int v = map[y * w + x];
            if (x + 1 < w) {
                int vx = map[y * w + (x + 1)];
                if (vx != v)
                    adj[v * n + vx] = adj[vx * n + v] = 1;
            }
            if (y + 1 < h) {
                int vy = map[(y + 1) * w + x];
                if (vy != v)
                    adj[v * n + vy] = adj[vy * n + v] = 1;
            }
        }
    }

    std::vector<int> graph;
    for (int i = 0; i < n * n; ++i)
        if (adj[i])
            graph.push_back(i);
    return graph;
}

int graph_edge_index(const std::vector<int> &graph, int n, int i, int j) noexcept {
    int v = i * n + j;
    auto it = std::lower_bound(graph.begin(), graph.end(), v);
    if (it != graph.end() && *it == v)
        return static_cast<int>(it - graph.begin());
    return -1;
}

bool graph_adjacent(const std::vector<int> &graph, int n, int i, int j) noexcept {
    return graph_edge_index(graph, n, i, j) >= 0;
}

int graph_vertex_start(const std::vector<int> &graph, int n, int i) noexcept {
    int v = i * n;
    auto it = std::lower_bound(graph.begin(), graph.end(), v);
    return static_cast<int>(it - graph.begin());
}

/* ----------------------------------------------------------------------
 * Four-colouring generator.
 */

bool fourcolour_recurse(const std::vector<int> &graph, int n,
                        std::vector<int> &colouring,
                        std::vector<int> &scratch, Random rs) {
    int ngraph = static_cast<int>(graph.size());
    int nfree = kFive;
    int nvert = 0;
    for (int i = 0; i < n; ++i) {
        if (colouring[i] < 0 && scratch[i * kFive + kFour] <= nfree) {
            if (nfree > scratch[i * kFive + kFour]) {
                nfree = scratch[i * kFive + kFour];
                nvert = 0;
            }
            ++nvert;
        }
    }

    if (nvert == 0)
        return true;

    int pick = static_cast<int>(rs.upto(static_cast<unsigned long>(nvert)));
    int i = 0;
    for (; i < n; ++i) {
        if (colouring[i] < 0 && scratch[i * kFive + kFour] == nfree)
            if (pick-- == 0)
                break;
    }
    assert(i < n);
    int start = graph_vertex_start(graph, n, i);

    std::array<int, kFour> cs{};
    int ci = 0;
    for (int c = 0; c < kFour; ++c)
        if (scratch[i * kFive + c] == 0)
            cs[ci++] = c;
    rs.shuffle(std::span<int>(cs.data(), static_cast<std::size_t>(ci)));

    while (ci-- > 0) {
        int c = cs[ci];
        colouring[i] = c;

        for (int j = start; j < ngraph && graph[j] < n * (i + 1); ++j) {
            int k = graph[j] - i * n;
            if (scratch[k * kFive + c] == 0)
                --scratch[k * kFive + kFour];
            ++scratch[k * kFive + c];
        }

        if (fourcolour_recurse(graph, n, colouring, scratch, rs))
            return true;

        for (int j = start; j < ngraph && graph[j] < n * (i + 1); ++j) {
            int k = graph[j] - i * n;
            --scratch[k * kFive + c];
            if (scratch[k * kFive + c] == 0)
                ++scratch[k * kFive + kFour];
        }
        colouring[i] = -1;
    }
    return false;
}

void fourcolour(const std::vector<int> &graph, int n,
                std::vector<int> &colouring, Random rs) {
    std::vector<int> scratch(static_cast<std::size_t>(n * kFive));
    for (int i = 0; i < n * kFive; ++i)
        scratch[i] = (i % kFive == kFour ? kFour : 0);

    colouring.assign(static_cast<std::size_t>(n), -1);
    bool ok = fourcolour_recurse(graph, n, colouring, scratch, rs);
    assert(ok);
    (void)ok;
}

/* ----------------------------------------------------------------------
 * Non-recursive / bounded-difficulty solver.
 */

struct SolverScratch {
    std::vector<unsigned char> possible;
    const std::vector<int> &graph;
    int n = 0;
    std::vector<int> bfsqueue;
    std::vector<int> bfscolour;
#ifdef SOLVER_DIAGNOSTICS
    std::vector<int> bfsprev;
#endif
    int depth = 0;

    SolverScratch(const std::vector<int> &g, int n_, int depth_ = 0)
        : possible(static_cast<std::size_t>(n_), 0),
          graph(g),
          n(n_),
          bfsqueue(static_cast<std::size_t>(n_), 0),
          bfscolour(static_cast<std::size_t>(n_), 0),
#ifdef SOLVER_DIAGNOSTICS
          bfsprev(static_cast<std::size_t>(n_), 0),
#endif
          depth(depth_) {}
};

int bitcount4(int word) noexcept {
    static_assert(kFour <= 4);
    word = ((word & 0xA) >> 1) + (word & 0x5);
    word = ((word & 0xC) >> 2) + (word & 0x3);
    return word;
}

#ifdef SOLVER_DIAGNOSTICS
constexpr std::array<char, kFour> kColNames = { 'R', 'Y', 'G', 'B' };

const char *colourset(char *buf, int set) {
    char *p = buf;
    const char *sep = "";
    for (int i = 0; i < kFour; ++i) {
        if (set & (1 << i)) {
            p += std::sprintf(p, "%s%c", sep, kColNames[i]);
            sep = ",";
        }
    }
    return buf;
}
#endif

bool place_colour(SolverScratch &sc, std::vector<int> &colouring, int index, int colour
#ifdef SOLVER_DIAGNOSTICS
                  , const char *verb
#endif
                  ) {
    const auto &graph = sc.graph;
    int n = sc.n;
    int ngraph = static_cast<int>(graph.size());

    if (!(sc.possible[index] & (1 << colour))) {
#ifdef SOLVER_DIAGNOSTICS
        if (verbose)
            std::printf("%*scannot place %c in region %d\n", 2 * sc.depth, "",
                        kColNames[colour], index);
#endif
        return false;
    }

    sc.possible[index] = static_cast<unsigned char>(1 << colour);
    colouring[index] = colour;

#ifdef SOLVER_DIAGNOSTICS
    if (verbose)
        std::printf("%*s%s %c in region %d\n", 2 * sc.depth, "",
                    verb, kColNames[colour], index);
#endif

    for (int j = graph_vertex_start(graph, n, index);
         j < ngraph && graph[j] < n * (index + 1); ++j) {
        int k = graph[j] - index * n;
#ifdef SOLVER_DIAGNOSTICS
        if (verbose && (sc.possible[k] & (1 << colour)))
            std::printf("%*s  ruling out %c in region %d\n", 2 * sc.depth, "",
                        kColNames[colour], k);
#endif
        sc.possible[k] &= static_cast<unsigned char>(~(1 << colour));
    }
    return true;
}

int map_solver(SolverScratch &sc, std::vector<int> &colouring, int difficulty) {
    const auto &graph = sc.graph;
    int n = sc.n;
    int ngraph = static_cast<int>(graph.size());

    if (sc.depth == 0) {
        std::fill(sc.possible.begin(), sc.possible.end(), static_cast<unsigned char>((1 << kFour) - 1));
        for (int i = 0; i < n; ++i) {
            if (colouring[i] >= 0) {
                if (!place_colour(sc, colouring, i, colouring[i]
#ifdef SOLVER_DIAGNOSTICS
                                  , "initial clue:"
#endif
                                  )) {
#ifdef SOLVER_DIAGNOSTICS
                    if (verbose)
                        std::printf("%*sinitial clue set is inconsistent\n", 2 * sc.depth, "");
#endif
                    return 0;
                }
            }
        }
    }

    while (true) {
        bool done_something = false;

        if (difficulty < DIFF_EASY)
            break;

        for (int i = 0; i < n; ++i) {
            if (colouring[i] >= 0)
                continue;
            int p = sc.possible[i];
            if (p == 0) {
#ifdef SOLVER_DIAGNOSTICS
                if (verbose)
                    std::printf("%*sregion %d has no possible colours left\n", 2 * sc.depth, "", i);
#endif
                return 0;
            }
            if ((p & (p - 1)) == 0) {
                int c = 0;
                for (; c < kFour; ++c)
                    if (p == (1 << c))
                        break;
                assert(c < kFour);
                bool ret = place_colour(sc, colouring, i, c
#ifdef SOLVER_DIAGNOSTICS
                                        , "placing"
#endif
                                        );
                assert(ret);
                (void)ret;
                done_something = true;
            }
        }

        if (done_something)
            continue;
        if (difficulty < DIFF_NORMAL)
            break;

        for (int i = 0; i < ngraph; ++i) {
            int j1 = graph[i] / n, j2 = graph[i] % n;
#ifdef SOLVER_DIAGNOSTICS
            bool started = false;
#endif
            if (j1 > j2)
                continue;
            if (colouring[j1] >= 0 || colouring[j2] >= 0)
                continue;
            if (sc.possible[j1] != sc.possible[j2])
                continue;

            int v = sc.possible[j1];
            int v2 = v & -v;
            v2 = v & ~v2;
            if (v2 == 0 || (v2 & (v2 - 1)) != 0)
                continue;

            for (int j = graph_vertex_start(graph, n, j1);
                 j < ngraph && graph[j] < n * (j1 + 1); ++j) {
                int k = graph[j] - j1 * n;
                if (graph_adjacent(graph, n, k, j2) && (sc.possible[k] & v)) {
#ifdef SOLVER_DIAGNOSTICS
                    if (verbose) {
                        char buf[80];
                        if (!started)
                            std::printf("%*sadjacent regions %d,%d share colours %s\n",
                                        2 * sc.depth, "", j1, j2, colourset(buf, v));
                        started = true;
                        std::printf("%*s  ruling out %s in region %d\n", 2 * sc.depth, "",
                                    colourset(buf, sc.possible[k] & v), k);
                    }
#endif
                    sc.possible[k] &= static_cast<unsigned char>(~v);
                    done_something = true;
                }
            }
        }

        if (done_something)
            continue;
        if (difficulty < DIFF_HARD)
            break;

        for (int i = 0; i < n; ++i) {
            if (colouring[i] >= 0 || bitcount4(sc.possible[i]) != 2)
                continue;
            for (int c = 0; c < kFour; ++c) {
                if (!(sc.possible[i] & (1 << c)))
                    continue;

                int origc = 1 << c;
                std::fill(sc.bfscolour.begin(), sc.bfscolour.end(), -1);
#ifdef SOLVER_DIAGNOSTICS
                std::fill(sc.bfsprev.begin(), sc.bfsprev.end(), -1);
#endif
                int head = 0, tail = 0;
                sc.bfsqueue[tail++] = i;
                sc.bfscolour[i] = sc.possible[i] & ~origc;

                while (head < tail) {
                    int j = sc.bfsqueue[head++];
                    int currc = sc.bfscolour[j];

                    for (int gi = graph_vertex_start(graph, n, j);
                         gi < ngraph && graph[gi] < n * (j + 1); ++gi) {
                        int k = graph[gi] - j * n;
                        if (sc.bfscolour[k] < 0 &&
                            colouring[k] < 0 &&
                            bitcount4(sc.possible[k]) == 2 &&
                            (sc.possible[k] & currc)) {
                            sc.bfsqueue[tail++] = k;
                            sc.bfscolour[k] = sc.possible[k] & ~currc;
#ifdef SOLVER_DIAGNOSTICS
                            sc.bfsprev[k] = j;
#endif
                        }
                        if (currc == origc &&
                            graph_adjacent(graph, n, k, i) &&
                            (sc.possible[k] & currc)) {
#ifdef SOLVER_DIAGNOSTICS
                            if (verbose) {
                                char buf[80];
                                const char *sep = "";
                                std::printf("%*sforcing chain, colour %s, ",
                                            2 * sc.depth, "", colourset(buf, origc));
                                for (int r = j; r != -1; r = sc.bfsprev[r]) {
                                    std::printf("%s%d", sep, r);
                                    sep = "-";
                                }
                                std::printf("\n%*s  ruling out %s in region %d\n",
                                            2 * sc.depth, "", colourset(buf, origc), k);
                            }
#endif
                            sc.possible[k] &= static_cast<unsigned char>(~origc);
                            done_something = true;
                        }
                    }
                }
                assert(tail <= n);
            }
        }

        if (!done_something)
            break;
    }

    int uncoloured = 0;
    for (; uncoloured < n; ++uncoloured)
        if (colouring[uncoloured] < 0)
            break;
    if (uncoloured == n) {
#ifdef SOLVER_DIAGNOSTICS
        if (verbose)
            std::printf("%*sone solution found\n", 2 * sc.depth, "");
#endif
        return 1;
    }

    if (difficulty < DIFF_RECURSE) {
#ifdef SOLVER_DIAGNOSTICS
        if (verbose)
            std::printf("%*sunable to proceed further without recursion\n", 2 * sc.depth, "");
#endif
        return 2;
    }

    int best = -1, bestc = kFive;
    for (int i = 0; i < n; ++i) {
        if (colouring[i] >= 0)
            continue;
        int c = bitcount4(sc.possible[i]);
        assert(c > 1);
        if (c < bestc) {
            best = i;
            bestc = c;
        }
    }
    assert(best >= 0);

#ifdef SOLVER_DIAGNOSTICS
    if (verbose)
        std::printf("%*srecursing on region %d\n", 2 * sc.depth, "", best);
#endif

    SolverScratch rsc(graph, n, sc.depth + 1);
    std::vector<int> origcolouring = colouring;
    std::vector<int> subcolouring(static_cast<std::size_t>(n));
    bool we_already_got_one = false;
    int ret = 0;

    for (int i = 0; i < kFour; ++i) {
        if (!(sc.possible[best] & (1 << i)))
            continue;

        rsc.possible = sc.possible;
        subcolouring = origcolouring;

        place_colour(rsc, subcolouring, best, i
#ifdef SOLVER_DIAGNOSTICS
                     , "trying"
#endif
                     );

        int subret = map_solver(rsc, subcolouring, difficulty);

#ifdef SOLVER_DIAGNOSTICS
        if (verbose) {
            std::printf("%*sretracting %c in region %d; found %s\n",
                        2 * sc.depth, "", kColNames[i], best,
                        subret == 0 ? "no solutions" :
                        subret == 1 ? "one solution" : "multiple solutions");
        }
#endif

        if (subret == 2 || (subret == 1 && we_already_got_one)) {
            ret = 2;
            break;
        }
        if (subret == 1) {
            colouring = subcolouring;
            we_already_got_one = true;
            ret = 1;
        }
    }

#ifdef SOLVER_DIAGNOSTICS
    if (verbose && sc.depth == 0) {
        std::printf("%*s%s found\n", 2 * sc.depth, "",
                    ret == 0 ? "no solutions" :
                    ret == 1 ? "one solution" : "multiple solutions");
    }
#endif
    return ret;
}

const char *parse_edge_list(const Params &params, const char **desc, std::vector<int> &map) {
    int w = params.w, h = params.h, wh = w * h, n = params.n;
    const char *p = *desc;
    DisjointSet dsf(wh);

    int pos = -1;
    bool state = false;

    while (*p && *p != ',') {
        if (*p < 'a' || *p > 'z')
            return "Unexpected character in edge list";
        int k = (*p == 'z') ? 25 : (*p - 'a' + 1);
        while (k-- > 0) {
            int x = 0, y = 0, dx = 0, dy = 0;
            if (pos < 0) {
                ++pos;
                continue;
            } else if (pos < w * (h - 1)) {
                y = pos / w;
                x = pos % w;
                dx = 0;
                dy = 1;
            } else if (pos < 2 * wh - w - h) {
                x = (pos - w * (h - 1)) / h;
                y = (pos - w * (h - 1)) % h;
                dx = 1;
                dy = 0;
            } else {
                return "Too much data in edge list";
            }
            if (!state)
                dsf.merge(y * w + x, (y + dy) * w + (x + dx));
            ++pos;
        }
        if (*p != 'z')
            state = !state;
        ++p;
    }

    assert(pos <= 2 * wh - w - h);
    if (pos < 2 * wh - w - h)
        return "Too little data in edge list";

    pos = 0;
    for (int i = 0; i < wh; ++i)
        map[i] = -1;
    for (int i = 0; i < wh; ++i) {
        int k = dsf.canonify(i);
        if (map[k] < 0)
            map[k] = pos++;
        map[i] = map[k];
    }
    if (pos != n)
        return "Edge list defines the wrong number of regions";

    *desc = p;
    return nullptr;
}

void legacy_prefs_override(UI &ui_out) {
    static bool initialised = false;
    static int flash_type = -1;

    if (!initialised) {
        initialised = true;
        if (std::getenv("MAP_ALTERNATIVE_FLASH") != nullptr)
            flash_type = FLASH_EACH_TO_WHITE;
    }
    if (flash_type != -1)
        ui_out.flash_type = flash_type;
}

int epsilon_x(int button) noexcept {
    return button == CURSOR_RIGHT ? +1 : button == CURSOR_LEFT ? -1 : 0;
}

int epsilon_y(int button) noexcept {
    return button == CURSOR_DOWN ? +1 : button == CURSOR_UP ? -1 : 0;
}

int region_from_logical_coords(const State &st, int tx, int ty, int x_eps, int y_eps) noexcept {
    int w = st.p.w, h = st.p.h, wh = w * h;
    if (tx < 0 || tx >= w || ty < 0 || ty >= h)
        return -1;
    int q = 2 * (x_eps > y_eps) + (-x_eps > y_eps);
    int quadrant = (q == 0 ? BE : q == 1 ? LE : q == 2 ? RE : TE);
    return st.map->map[quadrant * wh + ty * w + tx];
}

int region_from_coords(const State &st, const DrawState &ds, int x, int y) noexcept {
    int tx = ds.from_coord(x), ty = ds.from_coord(y);
    return region_from_logical_coords(
        st, tx, ty, x - ds.coord(tx) - ds.tilesize / 2, y - ds.coord(ty) - ds.tilesize / 2);
}

int region_from_ui_cursor(const State &st, const UI &ui) noexcept {
    assert(ui.cur_visible);
    return region_from_logical_coords(st, ui.cur_x, ui.cur_y,
                                      epsilon_x(ui.cur_lastmove),
                                      epsilon_y(ui.cur_lastmove));
}

float flash_duration(const UI &ui) noexcept {
    return ui.flash_type == FLASH_EACH_TO_WHITE ? 0.50f : 0.30f;
}

void draw_error(Drawing dr, const DrawState &ds, int x, int y) {
    int ts = ds.tilesize;
    std::array<int, 8> coords = {
        x - ts * 2 / 5, y,
        x, y - ts * 2 / 5,
        x + ts * 2 / 5, y,
        x, y + ts * 2 / 5
    };
    dr.polygon(coords, COL_ERROR, COL_GRID);

    int xext = ts / 16;
    int yext = ts * 2 / 5 - (xext * 2 + 2);
    dr.rect(x - xext, y - yext, xext * 2 + 1, yext * 2 + 1 - xext * 3, COL_ERRTEXT);
    dr.rect(x - xext, y + yext - xext * 2 + 1, xext * 2 + 1, xext * 2, COL_ERRTEXT);
}

void draw_square(Drawing dr, const DrawState &ds, const Params &params,
                 const MapData &map, int x, int y, unsigned long v, bool large_stipples) {
    int w = params.w, h = params.h, wh = w * h;
    int ts = ds.tilesize;

    unsigned long errs = v & kErrMask;
    v &= ~kErrMask;
    unsigned long pencil = v & kPencilMask;
    v &= ~kPencilMask;
    unsigned long show_numbers = v & kShowNumbers;
    v &= ~kShowNumbers;
    int tv = static_cast<int>(v / kFive);
    int bv = static_cast<int>(v % kFive);

    {
        auto clip_guard = dr.scoped_clip(ds.coord(x), ds.coord(y), ts, ts);

        dr.rect(ds.coord(x), ds.coord(y), ts, ts, tv == kFour ? COL_BACKGROUND : COL_0 + tv);

        if (map.map[TE * wh + y * w + x] != map.map[BE * wh + y * w + x]) {
            std::array<int, 6> coords = {
                ds.coord(x) - 1, ds.coord(y + 1) + 1,
                (map.map[LE * wh + y * w + x] == map.map[TE * wh + y * w + x])
                    ? ds.coord(x + 1) + 1 : ds.coord(x) - 1,
                ds.coord(y) - 1,
                ds.coord(x + 1) + 1, ds.coord(y + 1) + 1
            };
            dr.polygon(coords, bv == kFour ? COL_BACKGROUND : COL_0 + bv, COL_GRID);
        }

        static_assert(kFour == 4);
        for (int yo = 0; yo < 4; ++yo) {
            for (int xo = 0; xo < 4; ++xo) {
                int te = map.map[TE * wh + y * w + x];
                int e = (yo < xo && yo < 3 - xo ? TE :
                         yo > xo && yo > 3 - xo ? BE :
                         xo < 2 ? LE : RE);
                int ee = map.map[e * wh + y * w + x];

                if (xo != (yo * 2 + 1) % 5)
                    continue;
                int c = yo;

                if (!(pencil & ((ee == te ? kPencilTBase : kPencilBBase) << c)))
                    continue;
                if (yo == xo && map.map[TE * wh + y * w + x] != map.map[LE * wh + y * w + x])
                    continue;
                if (yo == 3 - xo && map.map[TE * wh + y * w + x] != map.map[RE * wh + y * w + x])
                    continue;

                dr.circle(ds.coord(x) + (xo + 1) * ts / 5,
                          ds.coord(y) + (yo + 1) * ts / 5,
                          large_stipples ? ts / 4 : ts / 7,
                          COL_0 + c, COL_0 + c);
            }
        }

        if (x <= 0 || map.map[RE * wh + y * w + (x - 1)] != map.map[LE * wh + y * w + x])
            dr.rect(ds.coord(x), ds.coord(y), 1, ts, COL_GRID);
        if (y <= 0 || map.map[BE * wh + (y - 1) * w + x] != map.map[TE * wh + y * w + x])
            dr.rect(ds.coord(x), ds.coord(y), ts, 1, COL_GRID);
        if (x <= 0 || y <= 0 ||
            map.map[RE * wh + (y - 1) * w + (x - 1)] != map.map[TE * wh + y * w + x] ||
            map.map[BE * wh + (y - 1) * w + (x - 1)] != map.map[LE * wh + y * w + x])
            dr.rect(ds.coord(x), ds.coord(y), 1, 1, COL_GRID);

        for (int yo = 0; yo < 3; ++yo)
            for (int xo = 0; xo < 3; ++xo)
                if (errs & (kErrBase << (yo * 3 + xo)))
                    draw_error(dr, ds, (ds.coord(x) * 2 + ts * xo) / 2,
                               (ds.coord(y) * 2 + ts * yo) / 2);

        if (show_numbers) {
            int oldj = -1;
            for (int i = 0; i < 2; ++i) {
                int j = map.map[(i ? BE : TE) * wh + y * w + x];
                if (oldj == j)
                    continue;
                oldj = j;

                int xo = map.regionx[j] - 2 * x;
                int yo = map.regiony[j] - 2 * y;
                if (xo >= 0 && xo <= 2 && yo >= 0 && yo <= 2) {
                    dr.text((ds.coord(x) * 2 + ts * xo) / 2,
                            (ds.coord(y) * 2 + ts * yo) / 2,
                            FONT_VARIABLE, 3 * ts / 5,
                            ALIGN_HCENTRE | ALIGN_VCENTRE,
                            COL_GRID, std::to_string(j));
                }
            }
        }
    }

    dr.update(ds.coord(x), ds.coord(y), ts, ts);
}

} // namespace

class MapGame final : public Game {
public:
    const char *name() const override { return "Map"; }
    const char *winhelp_topic() const override { return "games.map"; }
    const char *htmlhelp_topic() const override { return "map"; }
    int preferred_tilesize() const override { return 20; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool has_prefs() const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>();
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<std::array<int, 4>, 6> kPresets = {{
#ifdef PORTRAIT_SCREEN
            {16, 18, 30, DIFF_EASY},
            {16, 18, 30, DIFF_NORMAL},
            {16, 18, 30, DIFF_HARD},
            {16, 18, 30, DIFF_RECURSE},
            {25, 30, 75, DIFF_NORMAL},
            {25, 30, 75, DIFF_HARD},
#else
            {20, 15, 30, DIFF_EASY},
            {20, 15, 30, DIFF_NORMAL},
            {20, 15, 30, DIFF_HARD},
            {20, 15, 30, DIFF_RECURSE},
            {30, 25, 75, DIFF_NORMAL},
            {30, 25, 75, DIFF_HARD},
#endif
        }};

        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &pr : kPresets) {
            std::string title = std::to_string(pr[0]) + "x" + std::to_string(pr[1]) + ", " +
                                std::to_string(pr[2]) + " regions, " + kDiffNames[pr[3]];
            out.push_back({std::move(title), std::make_unique<Params>(pr[0], pr[1], pr[2], pr[3])});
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
        if (*p == 'n') {
            ++p;
            params.n = std::atoi(p);
            while (*p && (*p == '.' || std::isdigit(static_cast<unsigned char>(*p)))) ++p;
        } else {
            if (params.h > 0 && params.w > 0 && params.w <= INT_MAX / params.h)
                params.n = params.w * params.h / 8;
        }
        if (*p == 'd') {
            ++p;
            for (int i = 0; i < DIFFCOUNT; ++i)
                if (*p == kDiffChars[i])
                    params.diff = i;
            if (*p) ++p;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.w) + "x" + std::to_string(p.h) + "n" + std::to_string(p.n);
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
            ConfigField::integer("Regions", p.n),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            std::atoi(cfg[2].sval.c_str()),
            cfg[3].selected);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 2 || p.h < 2)
            return "Width and height must be at least two";
        if (p.w > INT_MAX / 2 / p.h)
            return "Width times height must not be unreasonably large";
        if (p.n < 5)
            return "Must have at least five regions";
        if (p.n > p.w * p.h)
            return "Too many regions to fit in grid";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.w, h = params.h, n = params.n, wh = w * h;

        aux = std::nullopt;
        std::vector<int> map(static_cast<std::size_t>(wh));
        std::vector<int> graph;
        std::vector<int> colouring(static_cast<std::size_t>(n));
        std::vector<int> colouring2(static_cast<std::size_t>(n));
        std::vector<int> regions(static_cast<std::size_t>(n));

        int mindiff = params.diff;
        int tries = 50;

        while (true) {
            genmap(w, h, n, map, rs);
            graph = gengraph(w, h, n, map);
            fourcolour(graph, n, colouring, rs);

            std::string aux_str;
            for (int i = 0; i < n; ++i) {
                if (colouring[i] < 0)
                    continue;
                aux_str += (i ? ";" : "S;");
                aux_str += std::to_string(colouring[i]) + ":" + std::to_string(i);
            }
            aux = std::move(aux_str);

            std::array<int, kFour> cfreq{};
            for (int i = 0; i < n; ++i) {
                regions[i] = i;
                ++cfreq[colouring[i]];
            }
            rs.shuffle(std::span<int>(regions));

            SolverScratch sc(graph, n);
            for (int i = 0; i < n; ++i) {
                int j = regions[i];
                if (cfreq[colouring[j]] == 1)
                    continue;

                colouring2 = colouring;
                colouring2[j] = -1;
                int solveret = map_solver(sc, colouring2, params.diff);
                assert(solveret >= 0);
                if (solveret == 1) {
                    --cfreq[colouring[j]];
                    colouring[j] = -1;
                }
            }

            colouring2 = colouring;
            if (map_solver(sc, colouring2, mindiff - 1) == 1) {
                if (mindiff > 0 && (n < 9 || n > 2 * wh / 3)) {
                    if (tries-- <= 0)
                        mindiff = 0;
                }
                continue;
            }
            break;
        }

        std::string ret;
        int run = 1;
        bool pv = false;
        for (int i = 0; i < w * (h - 1) + (w - 1) * h; ++i) {
            int x = 0, y = 0, dx = 0, dy = 0;
            if (i < w * (h - 1)) {
                y = i / w;
                x = i % w;
                dx = 0;
                dy = 1;
            } else {
                x = (i - w * (h - 1)) / h;
                y = (i - w * (h - 1)) % h;
                dx = 1;
                dy = 0;
            }
            bool v = (map[y * w + x] != map[(y + dy) * w + (x + dx)]);
            if (pv != v) {
                ret.push_back(static_cast<char>('a' - 1 + run));
                run = 1;
                pv = v;
            } else {
                if (run == 25) {
                    ret.push_back('z');
                    run = 0;
                }
                ++run;
            }
        }
        ret.push_back(static_cast<char>('a' - 1 + run));
        ret.push_back(',');

        run = 0;
        for (int i = 0; i < n; ++i) {
            if (colouring[i] < 0) {
                if (run == 26) {
                    ret.push_back('z');
                    run = 0;
                }
                ++run;
            } else {
                if (run > 0)
                    ret.push_back(static_cast<char>('a' - 1 + run));
                ret.push_back(static_cast<char>('0' + colouring[i]));
                run = 0;
            }
        }
        if (run > 0)
            ret.push_back(static_cast<char>('a' - 1 + run));
        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view sv) const override {
        const auto &params = static_cast<const Params &>(gp);
        int wh = params.w * params.h, n = params.n;
        std::string dstr(sv);
        const char *desc = dstr.c_str();

        std::vector<int> map(static_cast<std::size_t>(wh));
        if (const char *err = parse_edge_list(params, &desc, map))
            return err;

        if (*desc != ',')
            return "Expected comma before clue list";
        ++desc;

        int area = 0;
        while (*desc) {
            if (*desc >= '0' && *desc < '0' + kFour)
                ++area;
            else if (*desc >= 'a' && *desc <= 'z')
                area += *desc - 'a' + 1;
            else
                return "Unexpected character in clue list";
            ++desc;
        }
        if (area < n) return "Too little data in clue list";
        if (area > n) return "Too much data in clue list";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view sv) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.w, h = params.h, wh = w * h, n = params.n;
        std::string dstr(sv);
        const char *p = dstr.c_str();

        auto st = std::make_unique<State>();
        st->p = params;
        st->colouring.assign(static_cast<std::size_t>(n), -1);
        st->pencil.assign(static_cast<std::size_t>(n), 0);

        st->map = std::make_shared<MapData>();
        st->map->n = n;
        st->map->map.resize(static_cast<std::size_t>(wh * 4), 0);
        st->map->immutable.assign(static_cast<std::size_t>(n), 0);

        const char *err = parse_edge_list(params, &p, st->map->map);
        assert(!err);
        (void)err;

        for (int i = wh; i < 4 * wh; ++i)
            st->map->map[i] = st->map->map[i % wh];

        assert(*p == ',');
        ++p;

        int pos = 0;
        while (*p) {
            if (*p >= '0' && *p < '0' + kFour) {
                st->colouring[pos] = *p - '0';
                st->map->immutable[pos] = 1;
                ++pos;
            } else {
                assert(*p >= 'a' && *p <= 'z');
                pos += *p - 'a' + 1;
            }
            ++p;
        }
        assert(pos == n);

        st->map->graph = gengraph(w, h, n, st->map->map);
        int ngraph = static_cast<int>(st->map->graph.size());

        // Smooth jagged region outlines with diagonally divided squares.
        {
            std::unique_ptr<random_state, decltype(&random_free)> rs(
                random_new(dstr.c_str(), static_cast<int>(dstr.size())), &random_free);
            std::vector<int> squares(static_cast<std::size_t>(wh));
            for (int i = 0; i < wh; ++i)
                squares[i] = i;
            Random(rs.get()).shuffle(std::span<int>(squares));

            bool done_something = false;
            do {
                done_something = false;
                for (int i = 0; i < wh; ++i) {
                    int y = squares[i] / w, x = squares[i] % w;
                    int c = st->map->map[y * w + x];

                    if (x == 0 || x == w - 1 || y == 0 || y == h - 1)
                        continue;
                    if (st->map->map[TE * wh + y * w + x] != st->map->map[BE * wh + y * w + x])
                        continue;

                    int tc = st->map->map[BE * wh + (y - 1) * w + x];
                    int bc = st->map->map[TE * wh + (y + 1) * w + x];
                    int lc = st->map->map[RE * wh + y * w + (x - 1)];
                    int rc = st->map->map[LE * wh + y * w + (x + 1)];

                    if (tc != bc && (tc == c || bc == c)) {
                        if ((lc == tc && rc == bc) || (lc == bc && rc == tc)) {
                            st->map->map[TE * wh + y * w + x] = tc;
                            st->map->map[BE * wh + y * w + x] = bc;
                            st->map->map[LE * wh + y * w + x] = lc;
                            st->map->map[RE * wh + y * w + x] = rc;
                            done_something = true;
                        }
                    }
                }
            } while (done_something);
        }

        // Find canonical edge midpoints and region centres.
        {
            int total = ngraph + n;
            std::vector<float> ax(static_cast<std::size_t>(total), 0.0f);
            std::vector<float> ay(static_cast<std::size_t>(total), 0.0f);
            std::vector<int> an(static_cast<std::size_t>(total), 0);
            std::vector<int> bestx(static_cast<std::size_t>(total), -1);
            std::vector<int> besty(static_cast<std::size_t>(total), -1);
            std::vector<float> best(static_cast<std::size_t>(total), static_cast<float>(2 * (w + h) + 1));

            for (int pass = 0; pass < 2; ++pass) {
                for (int y = 0; y < h; ++y) {
                    for (int x = 0; x < w; ++x) {
                        std::array<int, 4> ex{}, ey{}, ea{}, eb{};
                        int en = 0;

                        if (x + 1 < w) {
                            ea[en] = st->map->map[RE * wh + y * w + x];
                            eb[en] = st->map->map[LE * wh + y * w + (x + 1)];
                            ex[en] = (x + 1) * 2;
                            ey[en] = y * 2 + 1;
                            ++en;
                        }
                        if (y + 1 < h) {
                            ea[en] = st->map->map[BE * wh + y * w + x];
                            eb[en] = st->map->map[TE * wh + (y + 1) * w + x];
                            ex[en] = x * 2 + 1;
                            ey[en] = (y + 1) * 2;
                            ++en;
                        }
                        ea[en] = st->map->map[TE * wh + y * w + x];
                        eb[en] = st->map->map[BE * wh + y * w + x];
                        ex[en] = x * 2 + 1;
                        ey[en] = y * 2 + 1;
                        ++en;

                        if (x + 1 < w && y + 1 < h) {
                            std::array<int, 8> oct = {
                                st->map->map[RE * wh + y * w + x],
                                st->map->map[LE * wh + y * w + (x + 1)],
                                st->map->map[BE * wh + y * w + (x + 1)],
                                st->map->map[TE * wh + (y + 1) * w + (x + 1)],
                                st->map->map[LE * wh + (y + 1) * w + (x + 1)],
                                st->map->map[RE * wh + (y + 1) * w + x],
                                st->map->map[TE * wh + (y + 1) * w + x],
                                st->map->map[BE * wh + y * w + x],
                            };
                            int othercol = -1, nchanges = 0, i = 0;
                            for (; i < 8; ++i) {
                                if (oct[i] != oct[0]) {
                                    if (othercol < 0) othercol = oct[i];
                                    else if (othercol != oct[i]) break;
                                }
                                if (oct[i] != oct[(i + 1) & 7])
                                    ++nchanges;
                            }
                            if (i == 8 && othercol >= 0 && nchanges == 2) {
                                ea[en] = oct[0];
                                eb[en] = othercol;
                                ex[en] = (x + 1) * 2;
                                ey[en] = (y + 1) * 2;
                                ++en;
                            }
                            if (othercol < 0) {
                                ea[en] = eb[en] = oct[0];
                                ex[en] = (x + 1) * 2;
                                ey[en] = (y + 1) * 2;
                                ++en;
                            }
                        }

                        for (int i = 0; i < en; ++i) {
                            int emin = std::min(ea[i], eb[i]);
                            int emax = std::max(ea[i], eb[i]);
                            int gindex = (emin != emax)
                                ? graph_edge_index(st->map->graph, n, emin, emax)
                                : (ngraph + emin);
                            assert(gindex >= 0);

                            if (pass == 0) {
                                ax[gindex] += static_cast<float>(ex[i]);
                                ay[gindex] += static_cast<float>(ey[i]);
                                ++an[gindex];
                            } else {
                                assert(an[gindex] > 0);
                                float dx = static_cast<float>(ex[i]) - ax[gindex];
                                float dy = static_cast<float>(ey[i]) - ay[gindex];
                                float d = std::sqrt(dx * dx + dy * dy);
                                if (d < best[gindex]) {
                                    best[gindex] = d;
                                    bestx[gindex] = ex[i];
                                    besty[gindex] = ey[i];
                                }
                            }
                        }
                    }
                }
                if (pass == 0) {
                    for (int i = 0; i < total; ++i) {
                        if (an[i] > 0) {
                            ax[i] /= static_cast<float>(an[i]);
                            ay[i] /= static_cast<float>(an[i]);
                        }
                    }
                }
            }

            st->map->edgex.assign(bestx.begin(), bestx.begin() + ngraph);
            st->map->edgey.assign(besty.begin(), besty.begin() + ngraph);
            st->map->regionx.assign(bestx.begin() + ngraph, bestx.end());
            st->map->regiony.assign(besty.begin() + ngraph, besty.end());

            for (int i = 0; i < ngraph; ++i) {
                if (st->map->edgex[i] < 0) {
                    int e = st->map->graph[i];
                    int iprime = graph_edge_index(st->map->graph, n, e % n, e / n);
                    assert(st->map->edgex[iprime] >= 0);
                    st->map->edgex[i] = st->map->edgex[iprime];
                    st->map->edgey[i] = st->map->edgey[iprime];
                }
            }
        }

        return st;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &curr_gs,
                                     const char *aux, const char **error) const override {
        if (aux)
            return std::string(aux);

        const auto &st = static_cast<const State &>(orig_gs);
        const auto &curr = static_cast<const State &>(curr_gs);
        std::vector<int> colouring = st.colouring;
        SolverScratch sc(st.map->graph, st.map->n);
        int sret = map_solver(sc, colouring, DIFFCOUNT - 1);

        if (sret != 1) {
            if (error) {
                *error = (sret == 0) ? "Puzzle is inconsistent"
                                     : "Unable to find a unique solution for this puzzle";
            }
            return std::nullopt;
        }

        std::string ret = "S";
        for (int i = 0; i < st.map->n; ++i) {
            assert(colouring[i] >= 0);
            if (colouring[i] == curr.colouring[i])
                continue;
            assert(!st.map->immutable[i]);
            ret += ";" + std::to_string(colouring[i]) + ":" + std::to_string(i);
        }
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cur_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        legacy_prefs_override(*ui);
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        const auto &ui = static_cast<const UI &>(gui);
        return {
            ConfigField::choices("Victory flash effect", ":Cyclic:Each to white:All to white",
                                 ui.flash_type, "flash-type", ":cyclic:each-white:all-white"),
            ConfigField::boolean("Number regions", ui.show_numbers, "show-numbers"),
            ConfigField::choices("Display style for stipple marks", ":Small:Large",
                                 ui.large_stipples ? 1 : 0, "stipple-style", ":small:large"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        auto &ui = static_cast<UI &>(gui);
        ui.flash_type = cfg[PREF_FLASH_TYPE].selected;
        ui.show_numbers = cfg[PREF_SHOW_NUMBERS].bval;
        ui.large_stipples = (cfg[PREF_STIPPLE_STYLE].selected != 0);
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &st = static_cast<const State &>(gs);

        if (IS_CURSOR_SELECT(button) && ui.cur_visible) {
            if (ui.drag_colour == -2) return "Pick";
            int r = region_from_ui_cursor(st, ui);
            if (st.map->immutable[r]) return "Cancel";
            if (!ui.cur_moved) return ui.drag_pencil ? "Cancel" : "Clear";
            if (button == CURSOR_SELECT2) {
                if (st.colouring[r] >= 0) return "Cancel";
                if (ui.drag_colour >= 0) return "Stipple";
            }
            if (ui.drag_pencil) return "Stipple";
            return ui.drag_colour >= 0 ? "Fill" : "Clear";
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        auto handle_drop = [&](int drop_region, bool alt_button) -> MoveResult {
            int r = drop_region;
            int c = ui.drag_colour;
            int p = ui.drag_pencil;

            ui.drag_colour = -2;

            if (r < 0 || st.map->immutable[r])
                return MoveResult::ui_update();
            if (st.colouring[r] == c && st.pencil[r] == p)
                return MoveResult::ui_update();

            if (alt_button) {
                if (st.colouring[r] >= 0)
                    return MoveResult::ui_update();
                if (c >= 0) {
                    p = st.pencil[r] ^ (1 << c);
                    c = -1;
                }
            }

            std::string buf;
            int oldp = st.pencil[r];
            if (c != st.colouring[r]) {
                buf.push_back(';');
                buf.push_back(c < 0 ? 'C' : static_cast<char>('0' + c));
                buf += ":" + std::to_string(r);
                if (c >= 0)
                    oldp = 0;
            }
            if (p != oldp) {
                for (int i = 0; i < kFour; ++i)
                    if ((oldp ^ p) & (1 << i))
                        buf += ";p" + std::to_string(i) + ":" + std::to_string(r);
            }
            return MoveResult::move(buf.substr(1));
        };

        if (button == 'l' || button == 'L') {
            ui.show_numbers = !ui.show_numbers;
            return MoveResult::ui_update();
        }

        if (IS_CURSOR_MOVE(button)) {
            move_cursor(button, &ui.cur_x, &ui.cur_y, st.p.w, st.p.h, false, nullptr);
            ui.cur_visible = true;
            ui.cur_moved = true;
            ui.cur_lastmove = button;
            return MoveResult::ui_update();
        }

        if (IS_CURSOR_SELECT(button)) {
            if (!ui.cur_visible) {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
            if (ui.drag_colour == -2) {
                int r = region_from_ui_cursor(st, ui);
                if (r >= 0) {
                    ui.drag_colour = st.colouring[r];
                    ui.drag_pencil = (ui.drag_colour >= 0) ? 0 : st.pencil[r];
                } else {
                    ui.drag_colour = -1;
                    ui.drag_pencil = 0;
                }
                ui.cur_moved = false;
                return MoveResult::ui_update();
            } else {
                bool alt_button = (button == CURSOR_SELECT2);
                if (!ui.cur_moved) ui.drag_colour = -1;
                return handle_drop(region_from_ui_cursor(st, ui), alt_button);
            }
        }

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            int r = region_from_coords(st, ds, x, y);
            if (r >= 0) {
                ui.drag_colour = st.colouring[r];
                ui.drag_pencil = (ui.drag_colour >= 0) ? 0 : st.pencil[r];
            } else {
                ui.drag_colour = -1;
                ui.drag_pencil = 0;
            }
            ui.dragx = x;
            ui.dragy = y;
            ui.cur_visible = false;
            return MoveResult::ui_update();
        }

        if ((button == LEFT_DRAG || button == RIGHT_DRAG) && ui.drag_colour > -2) {
            ui.dragx = x;
            ui.dragy = y;
            return MoveResult::ui_update();
        }

        if ((button == LEFT_RELEASE || button == RIGHT_RELEASE) && ui.drag_colour > -2) {
            return handle_drop(region_from_coords(st, ds, x, y), button == RIGHT_RELEASE);
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view sv) const override {
        const auto &st = static_cast<const State &>(gs);
        int n = st.p.n;
        auto ret = std::make_unique<State>(st);
        std::string mstr(sv);
        const char *move = mstr.c_str();

        while (*move) {
            bool pencil = false;
            int c = *move;
            if (c == 'p') {
                pencil = true;
                c = *++move;
            }
            int k = 0, adv = 0;
            if ((c == 'C' || (c >= '0' && c < '0' + kFour)) &&
                std::sscanf(move + 1, ":%d%n", &k, &adv) == 1 &&
                k >= 0 && k < n) {
                move += 1 + adv;
                if (pencil) {
                    if (ret->colouring[k] >= 0)
                        return nullptr;
                    if (c == 'C')
                        ret->pencil[k] = 0;
                    else
                        ret->pencil[k] ^= 1 << (c - '0');
                } else {
                    ret->colouring[k] = (c == 'C' ? -1 : c - '0');
                    ret->pencil[k] = 0;
                }
            } else if (*move == 'S') {
                ++move;
                ret->cheated = true;
            } else {
                return nullptr;
            }

            if (*move && *move != ';')
                return nullptr;
            if (*move)
                ++move;
        }

        if (!ret->completed) {
            bool ok = true;
            for (int i = 0; i < n; ++i) {
                if (ret->colouring[i] < 0) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                for (int edge : ret->map->graph) {
                    if (ret->colouring[edge / n] == ret->colouring[edge % n]) {
                        ok = false;
                        break;
                    }
                }
            }
            if (ok)
                ret->completed = true;
        }
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        x = p.w * tilesize + 2 * tilesize + 1;
        y = p.h * tilesize + 2 * tilesize + 1;
    }

    void set_size(Drawing dr, GameDrawState &gds, const GameParams &, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        ds.tilesize = tilesize;
        ds.dr = dr.raw();
        assert(!ds.bl);
        ds.bl = blitter_new(dr.raw(), tilesize + 3, tilesize + 3);
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3];
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_GRID] = {0.0f, 0.0f, 0.0f};
        for (int i = 0; i < kFour; ++i)
            ret[COL_0 + i] = kMapColours[i];
        ret[COL_ERROR] = {1.0f, 0.0f, 0.0f};
        ret[COL_ERRTEXT] = {1.0f, 1.0f, 1.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->drawn.resize(st.p.w, st.p.h, 0xFFFFUL);
        ds->todraw.resize(st.p.w, st.p.h, 0UL);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = st.p.w, h = st.p.h, wh = w * h, n = st.p.n;
        int ts = ds.tilesize;

        if (ds.drag_visible) {
            blitter_load(dr.raw(), ds.bl, ds.dragx, ds.dragy);
            dr.update(ds.dragx, ds.dragy, ts + 3, ts + 3);
            ds.drag_visible = false;
        }

        if (!ds.started) {
            dr.rect(ds.coord(0), ds.coord(0), w * ts + 1, h * ts + 1, COL_GRID);
            dr.update(ds.coord(0), ds.coord(0), w * ts + 1, h * ts + 1);
            ds.started = true;
        }

        int flash = -1;
        if (flashtime > 0.0f) {
            if (ui.flash_type == FLASH_EACH_TO_WHITE)
                flash = static_cast<int>(flashtime * kFour / flash_duration(ui));
            else
                flash = 1 + static_cast<int>(flashtime * kThree / flash_duration(ui));
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int tr = st.map->map[TE * wh + y * w + x];
                int br = st.map->map[BE * wh + y * w + x];
                int tv = st.colouring[tr];
                int bv = st.colouring[br];

                if (tv < 0) tv = kFour;
                if (bv < 0) bv = kFour;

                if (flash >= 0) {
                    if (ui.flash_type == FLASH_EACH_TO_WHITE) {
                        if (tv == flash) tv = kFour;
                        if (bv == flash) bv = kFour;
                    } else if (ui.flash_type == FLASH_ALL_TO_WHITE) {
                        if (flash % 2) tv = bv = kFour;
                    } else {
                        if (tv != kFour) tv = (tv + flash) % kFour;
                        if (bv != kFour) bv = (bv + flash) % kFour;
                    }
                }

                unsigned long v = static_cast<unsigned long>(tv * kFive + bv);
                for (int i = 0; i < kFour; ++i) {
                    if (st.colouring[tr] < 0 && (st.pencil[tr] & (1 << i)))
                        v |= kPencilTBase << i;
                    if (st.colouring[br] < 0 && (st.pencil[br] & (1 << i)))
                        v |= kPencilBBase << i;
                }
                if (ui.show_numbers)
                    v |= kShowNumbers;

                ds.todraw(x, y) = v;
            }
        }

        int ngraph = static_cast<int>(st.map->graph.size());
        for (int i = 0; i < ngraph; ++i) {
            int v1 = st.map->graph[i] / n;
            int v2 = st.map->graph[i] % n;
            if (st.colouring[v1] < 0 || st.colouring[v2] < 0)
                continue;
            if (st.colouring[v1] != st.colouring[v2])
                continue;

            int ex = st.map->edgex[i], ey = st.map->edgey[i];
            int xo = ex % 2, x = ex / 2;
            int yo = ey % 2, y = ey / 2;

            ds.todraw(x, y) |= kErrBase << (yo * 3 + xo);
            if (xo == 0) {
                assert(x > 0);
                ds.todraw(x - 1, y) |= kErrBase << (yo * 3 + 2);
            }
            if (yo == 0) {
                assert(y > 0);
                ds.todraw(x, y - 1) |= kErrBase << (2 * 3 + xo);
            }
            if (xo == 0 && yo == 0) {
                assert(x > 0 && y > 0);
                ds.todraw(x - 1, y - 1) |= kErrBase << (2 * 3 + 2);
            }
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                unsigned long v = ds.todraw(x, y);
                if (ds.drawn(x, y) != v) {
                    draw_square(dr, ds, st.p, *st.map, x, y, v, ui.large_stipples);
                    ds.drawn(x, y) = v;
                }
            }
        }

        if (ui.drag_colour > -2 || ui.cur_visible) {
            int bg = COL_BACKGROUND;
            bool iscur = false;
            if (ui.drag_colour >= 0) {
                bg = COL_0 + ui.drag_colour;
            } else if (ui.drag_colour == -1) {
                bg = COL_BACKGROUND;
            } else {
                int r = region_from_ui_cursor(st, ui);
                int c = (r < 0) ? -1 : st.colouring[r];
                bg = (c < 0) ? COL_BACKGROUND : COL_0 + c;
                iscur = true;
            }

            int cursor_x = ui.cur_visible
                ? ds.coord(ui.cur_x) + ts / 2 + epsilon_x(ui.cur_lastmove)
                : ui.dragx;
            int cursor_y = ui.cur_visible
                ? ds.coord(ui.cur_y) + ts / 2 + epsilon_y(ui.cur_lastmove)
                : ui.dragy;

            ds.dragx = cursor_x - ts / 2 - 2;
            ds.dragy = cursor_y - ts / 2 - 2;
            blitter_save(dr.raw(), ds.bl, ds.dragx, ds.dragy);
            dr.circle(cursor_x, cursor_y, iscur ? ts / 4 : ts / 2, bg, COL_GRID);
            for (int i = 0; i < kFour; ++i) {
                if (ui.drag_pencil & (1 << i)) {
                    dr.circle(cursor_x + ((i * 4 + 2) % 10 - 3) * ts / 10,
                              cursor_y + (i * 2 - 3) * ts / 10,
                              ts / 8, COL_0 + i, COL_0 + i);
                }
            }
            dr.update(ds.dragx, ds.dragy, ts + 3, ts + 3);
            ds.drag_visible = true;
        }
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *gui) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        if (!oldst.completed && newst.completed && !oldst.cheated && !newst.cheated)
            return flash_duration(ui);
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cur_visible) {
            *x = ds.coord(ui.cur_x);
            *y = ds.coord(ui.cur_y);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *gui, float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 400, gui, pw, ph);
        *x = static_cast<float>(pw) / 100.0f;
        *y = static_cast<float>(ph) / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.p.w, h = st.p.h, wh = w * h, n = st.p.n;
        auto coord = [tilesize](int v) noexcept { return v * tilesize + tilesize; };

        int ink = print_mono_colour(dr.raw(), 0);
        std::array<int, kFour> c{};
        for (int i = 0; i < kFour; ++i)
            c[i] = print_rgb_hatched_colour(dr.raw(), kMapColours[i].r,
                                            kMapColours[i].g, kMapColours[i].b,
                                            kMapHatching[i]);

        print_line_width(dr.raw(), tilesize / 16);

        std::vector<int> coords;
        for (int r = 0; r < n; ++r) {
            int x = w, y = 0;
            for (; y < h; ++y) {
                for (x = 0; x < w; ++x) {
                    if (st.map->map[wh * 0 + y * w + x] == r ||
                        st.map->map[wh * 1 + y * w + x] == r ||
                        st.map->map[wh * 2 + y * w + x] == r ||
                        st.map->map[wh * 3 + y * w + x] == r)
                        break;
                }
                if (x < w)
                    break;
            }
            assert(y < h && x < w);

            if (st.map->map[wh * TE + y * w + x] != r &&
                st.map->map[wh * LE + y * w + x] != r)
                ++x;

            int lastdir = -1, ox = x, oy = y;
            coords.clear();

            do {
                std::array<int, 8> octants = {
                    x < w && y > 0 ? st.map->map[wh * LE + (y - 1) * w + x] : -1,
                    x < w && y > 0 ? st.map->map[wh * BE + (y - 1) * w + x] : -1,
                    x < w && y < h ? st.map->map[wh * TE + y * w + x] : -1,
                    x < w && y < h ? st.map->map[wh * LE + y * w + x] : -1,
                    x > 0 && y < h ? st.map->map[wh * RE + y * w + (x - 1)] : -1,
                    x > 0 && y < h ? st.map->map[wh * TE + y * w + (x - 1)] : -1,
                    x > 0 && y > 0 ? st.map->map[wh * BE + (y - 1) * w + (x - 1)] : -1,
                    x > 0 && y > 0 ? st.map->map[wh * RE + (y - 1) * w + (x - 1)] : -1,
                };

                int d1 = -1, d2 = -1;
                for (int i = 0; i < 8; ++i) {
                    if ((octants[i] == r) ^ (octants[(i + 1) % 8] == r)) {
                        assert(d2 == -1);
                        if (d1 == -1) d1 = i;
                        else d2 = i;
                    }
                }
                assert(d1 != -1 && d2 != -1);
                if (d1 == lastdir)
                    d1 = d2;

                coords.push_back(coord(x));
                coords.push_back(coord(y));

                x += (d1 % 4 == 3 ? 0 : d1 < 4 ? +1 : -1);
                y += (d1 % 4 == 1 ? 0 : d1 > 1 && d1 < 5 ? +1 : -1);
                assert(x >= 0 && x <= w && y >= 0 && y <= h);

                lastdir = d1 ^ 4;
            } while (x != ox || y != oy);

            dr.polygon(coords, st.colouring[r] >= 0 ? c[st.colouring[r]] : -1, ink);
        }
    }
};

} // namespace puzzles::map_game

PUZZLES_REGISTER_GAME(map, puzzles::map_game::MapGame)

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::map_game;
    MapGame game;
    const char *progname = argv[0];
    char *id = nullptr;
    bool grade = false;
    bool really_verbose = false;

    while (--argc > 0) {
        char *p = *++argv;
        if (std::strcmp(p, "-v") == 0) {
            really_verbose = true;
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
    auto &s = static_cast<State &>(*gs);
    SolverScratch sc(s.map->graph, s.map->n);

    int ret = -1;
    int diff = 0;
    for (; diff < DIFFCOUNT; ++diff) {
        for (int i = 0; i < s.map->n; ++i)
            if (!s.map->immutable[i])
                s.colouring[i] = -1;
        ret = map_solver(sc, s.colouring, diff);
        if (ret < 2)
            break;
    }

    if (diff == DIFFCOUNT) {
        if (grade)
            std::printf("Difficulty rating: harder than Hard, or ambiguous\n");
        else
            std::printf("Unable to find a unique solution\n");
    } else if (grade) {
        if (ret == 0)
            std::printf("Difficulty rating: impossible (no solution exists)\n");
        else if (ret == 1)
            std::printf("Difficulty rating: %s\n", kDiffNames[diff]);
    } else {
        verbose = really_verbose;
        for (int i = 0; i < s.map->n; ++i)
            if (!s.map->immutable[i])
                s.colouring[i] = -1;
        ret = map_solver(sc, s.colouring, diff);
        if (ret == 0) {
            std::printf("Puzzle is inconsistent\n");
        } else {
            int col = 0;
            for (int i = 0; i < s.map->n; ++i) {
                std::printf("%5d <- %c%c", i, kColNames[s.colouring[i]],
                            (col < 6 && i + 1 < s.map->n ? ' ' : '\n'));
                if (++col == 7)
                    col = 0;
            }
        }
    }

    return 0;
}

#endif
