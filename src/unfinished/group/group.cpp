/*
 * group.cpp: a Latin-square puzzle, but played with groups' Cayley
 * tables. That is, you are given a Cayley table of a group with
 * most elements blank and a few clues, and you must fill it in
 * so as to preserve the group axioms.
 */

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
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::group_game {

enum Difficulty {
    DIFF_TRIVIAL,
    DIFF_NORMAL,
    DIFF_HARD,
    DIFF_EXTREME,
    DIFF_UNREASONABLE,
    DIFFCOUNT
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {
    "Trivial", "Normal", "Hard", "Extreme", "Unreasonable"
};
constexpr std::array<char, DIFFCOUNT> kDiffChars = {'t', 'n', 'h', 'x', 'u'};
constexpr const char *kDiffConfig = ":Trivial:Normal:Hard:Extreme:Unreasonable";

enum Colour {
    COL_BACKGROUND,
    COL_GRID,
    COL_USER,
    COL_HIGHLIGHT,
    COL_ERROR,
    COL_PENCIL,
    COL_DIAGONAL,
    NCOLOURS
};

constexpr int kPreferredTileSize = 48;
constexpr float kFlashTime = 0.4f;

constexpr long DF_DIVIDER_TOP      = 0x1000;
constexpr long DF_DIVIDER_BOT      = 0x2000;
constexpr long DF_DIVIDER_LEFT     = 0x4000;
constexpr long DF_DIVIDER_RIGHT    = 0x8000;
constexpr long DF_HIGHLIGHT        = 0x0400;
constexpr long DF_HIGHLIGHT_PENCIL = 0x0200;
constexpr long DF_IMMUTABLE        = 0x0100;
constexpr long DF_LEGEND           = 0x0080;
constexpr long DF_DIGIT_MASK       = 0x001F;

constexpr int EF_DIGIT_SHIFT = 5;
constexpr long EF_DIGIT_MASK = (1L << EF_DIGIT_SHIFT) - 1;
constexpr int EF_LEFT_SHIFT = 0;
constexpr int EF_RIGHT_SHIFT = 3 * EF_DIGIT_SHIFT;
constexpr unsigned long EF_LEFT_MASK = (1UL << (3 * EF_DIGIT_SHIFT)) - 1UL;
constexpr unsigned long EF_RIGHT_MASK = EF_LEFT_MASK << EF_RIGHT_SHIFT;
constexpr unsigned long EF_LATIN = 1UL << (6 * EF_DIGIT_SHIFT);

/*
 * In identity mode, we number the elements e,a,b,c,d,f,g,h,...
 * Otherwise, they're a,b,c,d,e,f,g,h,... in the obvious way.
 */
constexpr int e_to_front(int c, bool id) noexcept {
    return (id && c <= 5) ? (c % 5) + 1 : c;
}
constexpr int e_from_front(int c, bool id) noexcept {
    return (id && c <= 5) ? ((c + 3) % 5) + 1 : c;
}
constexpr int from_char(int c, bool id) noexcept {
    return e_to_front((c - ('A' - 1)) & ~0x20, id);
}
constexpr bool is_char(int c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}
constexpr char to_char(int c, bool id) noexcept {
    return static_cast<char>(e_from_front(c, id) + ('a' - 1));
}

struct Params : Cloneable<Params, GameParams> {
    int w = 6;
    int diff = DIFF_NORMAL;
    bool id = true;

    Params() = default;
    Params(int w_, int diff_, bool id_) : w(w_), diff(diff_), id(id_) {}
};

struct Common {
    Grid2D<std::uint8_t> immutable;
};

struct State : Cloneable<State, GameState> {
    Params par;
    Grid2D<digit> grid;
    Grid2D<int> pencil;                // bitmaps using bits 1<<1..1<<n
    std::shared_ptr<Common> common;
    bool completed = false;
    bool cheated = false;
    std::vector<digit> sequence;       // sequence of group elements shown
    std::vector<int> dividers;         // thick lines between rows/cols
};

struct UI : GameUI {
    int hx = 0, hy = 0;
    int ohx = 0, ohy = 0;
    int odx = 0, ody = 0, odn = 1;
    bool hpencil = false;
    bool hshow = false;
    bool hcursor = false;
    int drag = 0;                      // 0=none 1=row 2=col
    int dragnum = 0;
    int dragpos = 0;
    int edgepos = 0;
    bool pencil_keep_highlight = false;
};

struct DrawState : GameDrawState {
    Params par;
    int w = 0;
    int tilesize = 0;
    bool started = false;
    Grid2D<long> tiles;
    std::vector<long> legend;
    Grid2D<long> pencil;
    Grid2D<long> errors;
    Grid2D<long> errtmp;
    std::vector<digit> sequence;

    int border() const noexcept { return tilesize / 2; }
    int legend_size() const noexcept { return tilesize; }
    int grid_extra() const noexcept { return std::max(tilesize / 32, 1); }
    int coord(int c) const noexcept { return c * tilesize + border() + legend_size(); }
    int from_coord(int c) const noexcept {
        return (c + (tilesize - border() - legend_size())) / tilesize - 1;
    }
    int board_size() const noexcept { return w * tilesize + 2 * border() + legend_size(); }
};

namespace {

constexpr std::array<std::tuple<int, int, bool>, 7> kPresets = {{
    { 6, DIFF_NORMAL, true  },
    { 6, DIFF_NORMAL, false },
    { 8, DIFF_NORMAL, true  },
    { 8, DIFF_NORMAL, false },
    { 8, DIFF_HARD,   true  },
    { 8, DIFF_HARD,   false },
    {12, DIFF_NORMAL, true  },
}};

/* ----------------------------------------------------------------------
 * Solver.
 */

int find_identity(struct latin_solver *solver) {
    int w = solver->o;
    digit *g = solver->grid;

    for (int i = 0; i < w; ++i)
        for (int j = 0; j < w; ++j) {
            if (g[i * w + j] == i + 1)
                return j + 1;
            if (g[i * w + j] == j + 1)
                return i + 1;
        }
    return 0;
}

int solver_normal(struct latin_solver *solver, void *) {
    int w = solver->o;
#ifdef STANDALONE_SOLVER
    char **names = solver->names;
#endif
    digit *g = solver->grid;

    /*
     * Deduce using associativity: (ab)c = a(bc).
     */
    for (int i = 0; i < w; ++i)
        for (int j = 0; j < w; ++j)
            for (int k = 0; k < w; ++k) {
                if (!g[i * w + j] || !g[j * w + k])
                    continue;
                if (g[(g[i * w + j] - 1) * w + k] &&
                    !g[i * w + (g[j * w + k] - 1)]) {
                    int x = g[j * w + k] - 1, y = i;
                    int n = g[(g[i * w + j] - 1) * w + k];
#ifdef STANDALONE_SOLVER
                    if (solver_show_working) {
                        std::printf("%*sassociativity on %s,%s,%s: %s*%s = %s*%s\n",
                                    solver_recurse_depth * 4, "",
                                    names[i], names[j], names[k],
                                    names[g[i * w + j] - 1], names[k],
                                    names[i], names[g[j * w + k] - 1]);
                        std::printf("%*s  placing %s at (%d,%d)\n",
                                    solver_recurse_depth * 4, "",
                                    names[n - 1], x + 1, y + 1);
                    }
#endif
                    if (solver->cube[(x * w + y) * w + n - 1]) {
                        latin_solver_place(solver, x, y, n);
                        return 1;
                    } else {
#ifdef STANDALONE_SOLVER
                        if (solver_show_working)
                            std::printf("%*s  contradiction!\n",
                                        solver_recurse_depth * 4, "");
                        return -1;
#endif
                    }
                }
                if (!g[(g[i * w + j] - 1) * w + k] &&
                    g[i * w + (g[j * w + k] - 1)]) {
                    int x = k, y = g[i * w + j] - 1;
                    int n = g[i * w + (g[j * w + k] - 1)];
#ifdef STANDALONE_SOLVER
                    if (solver_show_working) {
                        std::printf("%*sassociativity on %s,%s,%s: %s*%s = %s*%s\n",
                                    solver_recurse_depth * 4, "",
                                    names[i], names[j], names[k],
                                    names[g[i * w + j] - 1], names[k],
                                    names[i], names[g[j * w + k] - 1]);
                        std::printf("%*s  placing %s at (%d,%d)\n",
                                    solver_recurse_depth * 4, "",
                                    names[n - 1], x + 1, y + 1);
                    }
#endif
                    if (solver->cube[(x * w + y) * w + n - 1]) {
                        latin_solver_place(solver, x, y, n);
                        return 1;
                    } else {
#ifdef STANDALONE_SOLVER
                        if (solver_show_working)
                            std::printf("%*s  contradiction!\n",
                                        solver_recurse_depth * 4, "");
                        return -1;
#endif
                    }
                }
            }

    /*
     * Fill in the row and column for the group identity, if it's not
     * already known and if we've just found out what it is.
     */
    int i = find_identity(solver);
    if (i) {
        bool done_something = false;
        for (int j = 1; j <= w; ++j) {
            if (!g[(i - 1) * w + (j - 1)] || !g[(j - 1) * w + (i - 1)])
                done_something = true;
        }
        if (done_something) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working) {
                std::printf("%*s%s is the group identity\n",
                            solver_recurse_depth * 4, "", names[i - 1]);
            }
#endif
            for (int j = 1; j <= w; ++j) {
                if (!g[(j - 1) * w + (i - 1)]) {
                    if (!solver->cube[cubepos(i - 1, j - 1, j)]) {
#ifdef STANDALONE_SOLVER
                        if (solver_show_working) {
                            std::printf("%*s  but %s cannot go at (%d,%d) - "
                                        "contradiction!\n",
                                        solver_recurse_depth * 4, "",
                                        names[j - 1], i, j);
                        }
#endif
                        return -1;
                    }
#ifdef STANDALONE_SOLVER
                    if (solver_show_working) {
                        std::printf("%*s  placing %s at (%d,%d)\n",
                                    solver_recurse_depth * 4, "",
                                    names[j - 1], i, j);
                    }
#endif
                    latin_solver_place(solver, i - 1, j - 1, j);
                }
                if (!g[(i - 1) * w + (j - 1)]) {
                    if (!solver->cube[cubepos(j - 1, i - 1, j)]) {
#ifdef STANDALONE_SOLVER
                        if (solver_show_working) {
                            std::printf("%*s  but %s cannot go at (%d,%d) - "
                                        "contradiction!\n",
                                        solver_recurse_depth * 4, "",
                                        names[j - 1], j, i);
                        }
#endif
                        return -1;
                    }
#ifdef STANDALONE_SOLVER
                    if (solver_show_working) {
                        std::printf("%*s  placing %s at (%d,%d)\n",
                                    solver_recurse_depth * 4, "",
                                    names[j - 1], j, i);
                    }
#endif
                    latin_solver_place(solver, j - 1, i - 1, j);
                }
            }
            return 1;
        }
    }

    return 0;
}

int solver_hard(struct latin_solver *solver, void *) {
    bool done_something = false;
    int w = solver->o;
#ifdef STANDALONE_SOLVER
    char **names = solver->names;
#endif

    /*
     * In identity-hidden mode, systematically rule out possibilities
     * for the group identity.
     */
    for (int i = 0; i < w; ++i) {
        bool i_can_be_id = true;
#ifdef STANDALONE_SOLVER
        char title[80];
        title[0] = '\0';
#endif

        for (int j = 0; j < w; ++j) {
            if (solver->grid[gridpos(i, j)] && solver->grid[gridpos(i, j)] != j + 1) {
#ifdef STANDALONE_SOLVER
                if (solver_show_working)
                    std::sprintf(title, "%s cannot be the identity: "
                                 "%s%s = %s =/= %s", names[i], names[i], names[j],
                                 names[solver->grid[gridpos(i, j)] - 1], names[j]);
#endif
                i_can_be_id = false;
                break;
            }
            if (solver->grid[gridpos(j, i)] && solver->grid[gridpos(j, i)] != j + 1) {
#ifdef STANDALONE_SOLVER
                if (solver_show_working)
                    std::sprintf(title, "%s cannot be the identity: "
                                 "%s%s = %s =/= %s", names[i], names[j], names[i],
                                 names[solver->grid[gridpos(j, i)] - 1], names[j]);
#endif
                i_can_be_id = false;
                break;
            }
        }

        if (!i_can_be_id) {
            /* Now rule out ij=j or ji=j for all j. */
            for (int j = 0; j < w; ++j) {
                if (solver->cube[cubepos(i, j, j + 1)]) {
#ifdef STANDALONE_SOLVER
                    if (solver_show_working) {
                        if (title[0]) {
                            std::printf("%*s%s\n", solver_recurse_depth * 4, "", title);
                            title[0] = '\0';
                        }
                        std::printf("%*s  ruling out %s at (%d,%d)\n",
                                    solver_recurse_depth * 4, "", names[j], i, j);
                    }
#endif
                    solver->cube[cubepos(i, j, j + 1)] = 0;
                    done_something = true;
                }
                if (solver->cube[cubepos(j, i, j + 1)]) {
#ifdef STANDALONE_SOLVER
                    if (solver_show_working) {
                        if (title[0]) {
                            std::printf("%*s%s\n", solver_recurse_depth * 4, "", title);
                            title[0] = '\0';
                        }
                        std::printf("%*s  ruling out %s at (%d,%d)\n",
                                    solver_recurse_depth * 4, "", names[j], j, i);
                    }
#endif
                    solver->cube[cubepos(j, i, j + 1)] = 0;
                    done_something = true;
                }
            }
        }
    }

    return done_something ? 1 : 0;
}

constexpr std::array<usersolver_t, DIFFCOUNT> kGroupSolvers = {
    nullptr, solver_normal, solver_hard, nullptr, nullptr
};

bool group_valid(struct latin_solver *solver, void *) {
    int w = solver->o;
#ifdef STANDALONE_SOLVER
    char **names = solver->names;
#endif

    for (int i = 0; i < w; ++i)
        for (int j = 0; j < w; ++j)
            for (int k = 0; k < w; ++k) {
                int ij = solver->grid[gridpos(i, j)] - 1;
                int jk = solver->grid[gridpos(j, k)] - 1;
                int ij_k = solver->grid[gridpos(ij, k)] - 1;
                int i_jk = solver->grid[gridpos(i, jk)] - 1;
                if (ij_k != i_jk) {
#ifdef STANDALONE_SOLVER
                    if (solver_show_working) {
                        std::printf("%*sfailure of associativity: "
                                    "(%s%s)%s = %s%s = %s but "
                                    "%s(%s%s) = %s%s = %s\n",
                                    solver_recurse_depth * 4, "",
                                    names[i], names[j], names[k],
                                    names[ij], names[k], names[ij_k],
                                    names[i], names[j], names[k],
                                    names[i], names[jk], names[i_jk]);
                    }
#endif
                    return false;
                }
            }

    return true;
}

int solve_grid(const Params &params, digit *g, int maxdiff) {
    int w = params.w;
    int ret;
    struct latin_solver solver{};

#ifdef STANDALONE_SOLVER
    std::array<char, 100> text{};
    std::array<char *, 50> names{};
    char *p = text.data();
    for (int i = 0; i < w; ++i) {
        names[i] = p;
        *p++ = to_char(i + 1, params.id);
        *p++ = '\0';
    }
    solver.names = names.data();
#endif

    if (latin_solver_alloc(&solver, g, w))
        ret = latin_solver_main(&solver, maxdiff,
                                DIFF_TRIVIAL, DIFF_HARD, DIFF_EXTREME,
                                DIFF_EXTREME, DIFF_UNREASONABLE,
                                kGroupSolvers.data(), group_valid,
                                nullptr, nullptr, nullptr);
    else
        ret = diff_impossible;

    latin_solver_free(&solver);
    return ret;
}

/* ----------------------------------------------------------------------
 * Grid generation.
 */

std::string encode_grid(const digit *g, int area) {
    std::string out;
    int run = 0;
    for (int i = 0; i <= area; ++i) {
        int n = (i < area ? g[i] : -1);
        if (!n) {
            ++run;
        } else {
            if (run) {
                while (run > 0) {
                    int c = 'a' - 1 + run;
                    if (run > 26)
                        c = 'z';
                    out.push_back(static_cast<char>(c));
                    run -= c - ('a' - 1);
                }
            } else {
                if (!out.empty() && n > 0)
                    out.push_back('_');
            }
            if (n > 0)
                out += std::to_string(n);
            run = 0;
        }
    }
    return out;
}

/* ----- data generated by group.gap begins ----- */

struct GroupDef {
    unsigned long autosize;
    int order, ngens;
    const char *gens;
};

struct GroupList {
    int ngroups;
    const GroupDef *groups;
};

constexpr GroupDef kGroupData[] = {
    /* order 2 */
    {1L, 2, 1, "BA"},
    /* order 3 */
    {2L, 3, 1, "BCA"},
    /* order 4 */
    {2L, 4, 1, "BCDA"},
    {6L, 4, 2, "BADC" "CDAB"},
    /* order 5 */
    {4L, 5, 1, "BCDEA"},
    /* order 6 */
    {6L, 6, 2, "CFEBAD" "BADCFE"},
    {2L, 6, 1, "DCFEBA"},
    /* order 7 */
    {6L, 7, 1, "BCDEFGA"},
    /* order 8 */
    {4L, 8, 1, "BCEFDGHA"},
    {8L, 8, 2, "BDEFGAHC" "EGBHDCFA"},
    {8L, 8, 2, "EGBHDCFA" "BAEFCDHG"},
    {24L, 8, 2, "BDEFGAHC" "CHDGBEAF"},
    {168L, 8, 3, "BAEFCDHG" "CEAGBHDF" "DFGAHBCE"},
    /* order 9 */
    {6L, 9, 1, "BDECGHFIA"},
    {48L, 9, 2, "BDEAGHCIF" "CEFGHAIBD"},
    /* order 10 */
    {20L, 10, 2, "CJEBGDIFAH" "BADCFEHGJI"},
    {4L, 10, 1, "DCFEHGJIBA"},
    /* order 11 */
    {10L, 11, 1, "BCDEFGHIJKA"},
    /* order 12 */
    {12L, 12, 2, "GLDKJEHCBIAF" "BCEFAGIJDKLH"},
    {4L, 12, 1, "EHIJKCBLDGFA"},
    {24L, 12, 2, "BEFGAIJKCDLH" "FJBKHLEGDCIA"},
    {12L, 12, 2, "GLDKJEHCBIAF" "BAEFCDIJGHLK"},
    {12L, 12, 2, "FDIJGHLBKAEC" "GIDKFLHCJEAB"},
    /* order 13 */
    {12L, 13, 1, "BCDEFGHIJKLMA"},
    /* order 14 */
    {42L, 14, 2, "ELGNIBKDMFAHCJ" "BADCFEHGJILKNM"},
    {6L, 14, 1, "FEHGJILKNMBADC"},
    /* order 15 */
    {8L, 15, 1, "EGHCJKFMNIOBLDA"},
    /* order 16 */
    {8L, 16, 1, "MKNPFOADBGLCIEHJ"},
    {96L, 16, 2, "ILKCONFPEDJHGMAB" "BDFGHIAKLMNCOEPJ"},
    {32L, 16, 2, "MIHPFDCONBLAKJGE" "BEFGHJKALMNOCDPI"},
    {32L, 16, 2, "IFACOGLMDEJBNPKH" "BEFGHJKALMNOCDPI"},
    {16L, 16, 2, "MOHPFKCINBLADJGE" "BDFGHIEKLMNJOAPC"},
    {16L, 16, 2, "MIHPFDJONBLEKCGA" "BDFGHIEKLMNJOAPC"},
    {32L, 16, 2, "MOHPFDCINBLEKJGA" "BAFGHCDELMNIJKPO"},
    {16L, 16, 2, "MIHPFKJONBLADCGE" "GDPHNOEKFLBCIAMJ"},
    {32L, 16, 2, "MIBPFDJOGHLEKCNA" "CLEIJGMPKAOHNFDB"},
    {192L, 16, 3,
     "MCHPFAIJNBLDEOGK" "BEFGHJKALMNOCDPI" "GKLBNOEDFPHJIAMC"},
    {64L, 16, 3, "MCHPFAIJNBLDEOGK" "LOGFPKJIBNMEDCHA" "CMAIJHPFDEONBLKG"},
    {192L, 16, 3,
     "IPKCOGMLEDJBNFAH" "BEFGHJKALMNOCDPI" "CMEIJBPFKAOGHLDN"},
    {48L, 16, 3, "IPDJONFLEKCBGMAH" "FJBLMEOCGHPKAIND" "DGIEKLHNJOAMPBCF"},
    {20160L, 16, 4,
     "EHJKAMNBOCDPFGIL" "BAFGHCDELMNIJKPO" "CFAIJBLMDEOGHPKN"
     "DGIAKLBNCOEFPHJM"},
    /* order 17 */
    {16L, 17, 1, "EFGHIJKLMNOPQABCD"},
    /* order 18 */
    {54L, 18, 2, "MKIQOPNAGLRECDBJHF" "BAEFCDJKLGHIOPMNRQ"},
    {6L, 18, 1, "ECJKGHFOPDMNLRIQBA"},
    {12L, 18, 2, "ECJKGHBOPAMNFRDQLI" "KNOPQCFREIGHLJAMBD"},
    {432L, 18, 3,
     "IFNAKLQCDOPBGHREMJ" "NOQCFRIGHKLJAMPBDE" "BAEFCDJKLGHIOPMNRQ"},
    {48L, 18, 2, "ECJKGHBOPAMNFRDQLI" "FDKLHIOPBMNAREQCJG"},
    /* order 19 */
    {18L, 19, 1, "EFGHIJKLMNOPQRSABCD"},
    /* order 20 */
    {40L, 20, 2, "GTDKREHOBILSFMPCJQAN" "EABICDFMGHJQKLNTOPRS"},
    {8L, 20, 1, "EHIJLCMNPGQRSKBTDOFA"},
    {20L, 20, 2, "DJSHQNCLTRGPEBKAIFOM" "EABICDFMGHJQKLNTOPRS"},
    {40L, 20, 2, "GTDKREHOBILSFMPCJQAN" "ECBIAGFMDKJQHONTLSRP"},
    {24L, 20, 2, "IGFMDKJQHONTLSREPCBA" "FDIJGHMNKLQROPTBSAEC"},
    /* order 21 */
    {42L, 21, 2, "ITLSBOUERDHAGKCJNFMQP" "EJHLMKOPNRSQAUTCDBFGI"},
    {12L, 21, 1, "EGHCJKFMNIPQLSTOUBRDA"},
    /* order 22 */
    {110L, 22, 2, "ETGVIBKDMFOHQJSLUNAPCR" "BADCFEHGJILKNMPORQTSVU"},
    {10L, 22, 1, "FEHGJILKNMPORQTSVUBADC"},
    /* order 23 */
    {22L, 23, 1, "EFGHIJKLMNOPQRSTUVWABCD"},
    /* order 24 */
    {24L, 24, 2, "QXEJWPUMKLRIVBFTSACGHNDO" "HRNOPSWCTUVBLDIJXFGAKQME"},
    {8L, 24, 1, "MQBTUDRWFGHXJELINOPKSAVC"},
    {24L, 24, 2, "IOQRBEUVFWGHKLAXMNPSCDTJ" "NJXOVGDKSMTFIPQELCURBWAH"},
    {48L, 24, 2, "QUEJWVXFKLRIPGMNSACBOTDH" "HSNOPWLDTUVBRIAKXFGCQEMJ"},
    {24L, 24, 2, "QXEJWPUMKLRIVBFTSACGHNDO" "TWHNXLRIOPUMSACQVBFDEJGK"},
    {48L, 24, 2, "QUEJWVXFKLRIPGMNSACBOTDH" "BAFGHCDEMNOPIJKLTUVQRSXW"},
    {48L, 24, 3,
     "QXKJWVUMESRIPGFTLDCBONAH" "JUEQRPXFKLWCVBMNSAIGHTDO"
     "HSNOPWLDTUVBRIAKXFGCQEMJ"},
    {24L, 24, 3,
     "QUKJWPXFESRIVBMNLDCGHTAO" "JXEQRVUMKLWCPGFTSAIBONDH"
     "TRONXLWCHVUMSAIJPGFDEQBK"},
    {16L, 24, 2, "MRGTULWIOPFXSDJQBVNEKCHA" "VKXHOQASNTPBCWDEUFGIJLMR"},
    {16L, 24, 2, "MRGTULWIOPFXSDJQBVNEKCHA" "RMLWIGTUSDJQOPFXEKCBVNAH"},
    {48L, 24, 2, "IULQRGXMSDCWOPNTEKJBVFAH" "GLMOPRSDTUBVWIEKFXHJQANC"},
    {24L, 24, 2, "UJPXMRCSNHGTLWIKFVBEDQOA" "NRUFVLWIPXMOJEDQHGTCSABK"},
    {24L, 24, 2, "MIBTUAQRFGHXCDEWNOPJKLVS" "OKXVFWSCGUTNDRQJBPMALIHE"},
    {144L, 24, 3,
     "QXKJWVUMESRIPGFTLDCBONAH" "JUEQRPXFKLWCVBMNSAIGHTDO"
     "BAFGHCDEMNOPIJKLTUVQRSXW"},
    {336L, 24, 3,
     "QTKJWONXESRIHVUMLDCPGFAB" "JNEQRHTUKLWCOPXFSAIVBMDG"
     "HENOPJKLTUVBQRSAXFGWCDMI"},
    /* order 25 */
    {20L, 25, 1, "EHILMNPQRSFTUVBJWXDOYGAKC"},
    {480L, 25, 2, "EHILMNPQRSCTUVBFWXDJYGOKA" "BDEGHIKLMNAPQRSCTUVFWXJYO"},
    /* order 26 */
    {156L, 26, 2,
     "EXGZIBKDMFOHQJSLUNWPYRATCV" "BADCFEHGJILKNMPORQTSVUXWZY"},
    {12L, 26, 1, "FEHGJILKNMPORQTSVUXWZYBADC"},
};

constexpr std::array<GroupList, 27> kGroups = {{
    {0, nullptr},               /* trivial case: 0 */
    {0, nullptr},               /* trivial case: 1 */
    {1, kGroupData + 0},        /* 2 */
    {1, kGroupData + 1},        /* 3 */
    {2, kGroupData + 2},        /* 4 */
    {1, kGroupData + 4},        /* 5 */
    {2, kGroupData + 5},        /* 6 */
    {1, kGroupData + 7},        /* 7 */
    {5, kGroupData + 8},        /* 8 */
    {2, kGroupData + 13},       /* 9 */
    {2, kGroupData + 15},       /* 10 */
    {1, kGroupData + 17},       /* 11 */
    {5, kGroupData + 18},       /* 12 */
    {1, kGroupData + 23},       /* 13 */
    {2, kGroupData + 24},       /* 14 */
    {1, kGroupData + 26},       /* 15 */
    {14, kGroupData + 27},      /* 16 */
    {1, kGroupData + 41},       /* 17 */
    {5, kGroupData + 42},       /* 18 */
    {1, kGroupData + 47},       /* 19 */
    {5, kGroupData + 48},       /* 20 */
    {2, kGroupData + 53},       /* 21 */
    {2, kGroupData + 55},       /* 22 */
    {1, kGroupData + 57},       /* 23 */
    {15, kGroupData + 58},      /* 24 */
    {2, kGroupData + 73},       /* 25 */
    {2, kGroupData + 75},       /* 26 */
}};

/* ----- data generated by group.gap ends ----- */

const char *validate_grid_desc(const char **pdesc, int range, int area) {
    const char *desc = *pdesc;
    int squares = 0;
    while (*desc && *desc != ',') {
        int n = *desc++;
        if (n >= 'a' && n <= 'z') {
            squares += n - 'a' + 1;
        } else if (n == '_') {
            /* do nothing */
        } else if (n > '0' && n <= '9') {
            int val = std::atoi(desc - 1);
            if (val < 1 || val > range)
                return "Out-of-range number in game description";
            ++squares;
            while (*desc >= '0' && *desc <= '9')
                ++desc;
        } else {
            return "Invalid character in game description";
        }
    }

    if (squares < area)
        return "Not enough data to fill grid";
    if (squares > area)
        return "Too much data to fit in grid";
    *pdesc = desc;
    return nullptr;
}

const char *spec_to_grid(const char *desc, digit *g, int area) {
    int i = 0;
    while (*desc && *desc != ',') {
        int n = *desc++;
        if (n >= 'a' && n <= 'z') {
            int run = n - 'a' + 1;
            assert(i + run <= area);
            while (run-- > 0)
                g[i++] = 0;
        } else if (n == '_') {
            /* do nothing */
        } else if (n > '0' && n <= '9') {
            assert(i < area);
            g[i++] = static_cast<digit>(std::atoi(desc - 1));
            while (*desc >= '0' && *desc <= '9')
                ++desc;
        } else {
            assert(!"We can't get here");
        }
    }
    assert(i == area);
    return desc;
}

bool check_errors(const State &state, Grid2D<long> *errors) {
    int w = state.par.w;
    const digit *g = state.grid.data();
    bool errs = false;

    if (errors)
        errors->fill(0);

    const unsigned long full_mask = (1UL << (w + 1)) - (1UL << 1);

    for (int y = 0; y < w; ++y) {
        unsigned long mask = 0, errmask = 0;
        for (int x = 0; x < w; ++x) {
            unsigned long bit = 1UL << g[y * w + x];
            errmask |= (mask & bit);
            mask |= bit;
        }

        if (mask != full_mask) {
            errs = true;
            errmask &= ~1UL;
            if (errors) {
                for (int x = 0; x < w; ++x)
                    if (errmask & (1UL << g[y * w + x]))
                        (*errors)(x, y) |= static_cast<long>(EF_LATIN);
            }
        }
    }

    for (int x = 0; x < w; ++x) {
        unsigned long mask = 0, errmask = 0;
        for (int y = 0; y < w; ++y) {
            unsigned long bit = 1UL << g[y * w + x];
            errmask |= (mask & bit);
            mask |= bit;
        }

        if (mask != full_mask) {
            errs = true;
            errmask &= ~1UL;
            if (errors) {
                for (int y = 0; y < w; ++y)
                    if (errmask & (1UL << g[y * w + x]))
                        (*errors)(x, y) |= static_cast<long>(EF_LATIN);
            }
        }
    }

    for (int i = 1; i < w; ++i)
        for (int j = 1; j < w; ++j)
            for (int k = 1; k < w; ++k)
                if (g[i * w + j] && g[j * w + k] &&
                    g[(g[i * w + j] - 1) * w + k] &&
                    g[i * w + (g[j * w + k] - 1)] &&
                    g[(g[i * w + j] - 1) * w + k] != g[i * w + (g[j * w + k] - 1)]) {
                    if (errors) {
                        int a = i + 1, b = j + 1, c = k + 1;
                        int ab = g[i * w + j], bc = g[j * w + k];
                        int left = (ab - 1) * w + (c - 1);
                        int right = (a - 1) * w + (bc - 1);
                        if (!(static_cast<unsigned long>((*errors)[left]) & EF_LEFT_MASK) &&
                            !(static_cast<unsigned long>((*errors)[right]) & EF_RIGHT_MASK)) {
                            long err = a;
                            err = (err << EF_DIGIT_SHIFT) | b;
                            err = (err << EF_DIGIT_SHIFT) | c;
                            (*errors)[left] |= err << EF_LEFT_SHIFT;
                            (*errors)[right] |= err << EF_RIGHT_SHIFT;
                        }
                    }
                    errs = true;
                }

    return errs;
}

int find_in_sequence(const std::vector<digit> &seq, digit n) {
    for (int i = 0; i < static_cast<int>(seq.size()); ++i)
        if (seq[i] == n)
            return i;
    assert(!"Should never get here");
    return -1;
}

void draw_tile(Drawing dr, const DrawState &ds, int x, int y,
               long tile, long pencil, long error) {
    int w = ds.w;
    int ts = ds.tilesize;
    int tx = ds.border() + ds.legend_size() + x * ts + 1;
    int ty = ds.border() + ds.legend_size() + y * ts + 1;

    int cx = tx;
    int cy = ty;
    int cw = ts - 1;
    int ch = ts - 1;

    if (tile & DF_LEGEND) {
        cx += ts / 10;
        cy += ts / 10;
        cw -= ts / 5;
        ch -= ts / 5;
        tile |= DF_IMMUTABLE;
    }

    {
        auto clip_guard = dr.scoped_clip(cx, cy, cw, ch);

        /* background needs erasing */
        dr.rect(cx, cy, cw, ch,
                (tile & DF_HIGHLIGHT) ? COL_HIGHLIGHT :
                (x == y) ? COL_DIAGONAL : COL_BACKGROUND);

        /* dividers */
        if (tile & DF_DIVIDER_TOP)
            dr.rect(cx, cy, cw, 1, COL_GRID);
        if (tile & DF_DIVIDER_BOT)
            dr.rect(cx, cy + ch - 1, cw, 1, COL_GRID);
        if (tile & DF_DIVIDER_LEFT)
            dr.rect(cx, cy, 1, ch, COL_GRID);
        if (tile & DF_DIVIDER_RIGHT)
            dr.rect(cx + cw - 1, cy, 1, ch, COL_GRID);

        /* pencil-mode highlight */
        if (tile & DF_HIGHLIGHT_PENCIL) {
            std::array<int, 6> coords = {
                cx, cy,
                cx + cw / 2, cy,
                cx, cy + ch / 2
            };
            dr.polygon(coords, COL_HIGHLIGHT, COL_HIGHLIGHT);
        }

        /* new number needs drawing? */
        if (tile & DF_DIGIT_MASK) {
            char str[2] = {to_char(static_cast<int>(tile & DF_DIGIT_MASK), ds.par.id), '\0'};
            dr.text(tx + ts / 2, ty + ts / 2,
                    FONT_VARIABLE, ts / 2, ALIGN_VCENTRE | ALIGN_HCENTRE,
                    (static_cast<unsigned long>(error) & EF_LATIN) ? COL_ERROR :
                    (tile & DF_IMMUTABLE) ? COL_GRID : COL_USER, str);

            if (static_cast<unsigned long>(error) & EF_LEFT_MASK) {
                int a = static_cast<int>((error >> (EF_LEFT_SHIFT + 2 * EF_DIGIT_SHIFT)) & EF_DIGIT_MASK);
                int b = static_cast<int>((error >> (EF_LEFT_SHIFT + 1 * EF_DIGIT_SHIFT)) & EF_DIGIT_MASK);
                int c = static_cast<int>((error >> (EF_LEFT_SHIFT)) & EF_DIGIT_MASK);
                char buf[10];
                std::sprintf(buf, "(%c%c)%c", to_char(a, ds.par.id),
                             to_char(b, ds.par.id), to_char(c, ds.par.id));
                dr.text(tx + ts / 2, ty + ts / 6,
                        FONT_VARIABLE, ts / 6, ALIGN_VCENTRE | ALIGN_HCENTRE,
                        COL_ERROR, buf);
            }
            if (static_cast<unsigned long>(error) & EF_RIGHT_MASK) {
                int a = static_cast<int>((error >> (EF_RIGHT_SHIFT + 2 * EF_DIGIT_SHIFT)) & EF_DIGIT_MASK);
                int b = static_cast<int>((error >> (EF_RIGHT_SHIFT + 1 * EF_DIGIT_SHIFT)) & EF_DIGIT_MASK);
                int c = static_cast<int>((error >> (EF_RIGHT_SHIFT)) & EF_DIGIT_MASK);
                char buf[10];
                std::sprintf(buf, "%c(%c%c)", to_char(a, ds.par.id),
                             to_char(b, ds.par.id), to_char(c, ds.par.id));
                dr.text(tx + ts / 2, ty + ts - ts / 6,
                        FONT_VARIABLE, ts / 6, ALIGN_VCENTRE | ALIGN_HCENTRE,
                        COL_ERROR, buf);
            }
        } else {
            int npencil = 0;
            for (int i = 1; i <= w; ++i)
                if (pencil & (1L << i))
                    ++npencil;
            if (npencil) {
                int minph = 2;
                int ge = ds.grid_extra();
                int pl = tx + ge;
                int pr = pl + ts - ge;
                int pt = ty + ge;
                int pb = pt + ts - ge;

                float bestsize = 0.0f;
                int pbest = 0;
                for (int pw = 3; pw < std::max(npencil, 4); ++pw) {
                    int ph = std::max((npencil + pw - 1) / pw, minph);
                    float fw = (pr - pl) / static_cast<float>(pw);
                    float fh = (pb - pt) / static_cast<float>(ph);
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

                for (int i = 1, j = 0; i <= w; ++i) {
                    if (pencil & (1L << i)) {
                        int dx = j % pw, dy = j / pw;
                        char str[2] = {to_char(i, ds.par.id), '\0'};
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

} // namespace

class GroupGame final : public Game {
public:
    const char *name() const override { return "Group"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_prefs() const override { return true; }
    bool has_request_keys() const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    int flags() const override { return REQUIRE_RBUTTON | REQUIRE_NUMPAD; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(6, DIFF_NORMAL, true);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &[w, diff, id] : kPresets) {
            std::string title = std::to_string(w) + "x" + std::to_string(w) + " " +
                                kDiffNames[diff] + (id ? "" : ", identity hidden");
            out.push_back({std::move(title), std::make_unique<Params>(w, diff, id)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();

        params.w = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        params.diff = DIFF_NORMAL;
        params.id = true;

        while (*p) {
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
            } else if (*p == 'i') {
                params.id = false;
                ++p;
            } else {
                ++p;
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.w);
        if (full) {
            ret.push_back('d');
            ret.push_back(kDiffChars[p.diff]);
        }
        if (!p.id)
            ret.push_back('i');
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Grid size", p.w),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
            ConfigField::boolean("Show identity", p.id),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            cfg[1].selected,
            cfg[2].bval);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 3 || p.w > 26)
            return "Grid size must be between 3 and 26";
        if (p.diff >= DIFFCOUNT)
            return "Unknown difficulty rating";
        if (!p.id && p.diff == DIFF_TRIVIAL)
            return "Trivial puzzles must have an identity";
        if (!p.id && p.w == 3)
            return "3x3 puzzles must have an identity";
        return nullptr;
    }

    std::vector<KeyLabel> request_keys(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::vector<KeyLabel> keys(static_cast<std::size_t>(p.w));
        for (int i = 0; i < p.w; ++i) {
            keys[i].label = std::nullopt;
            keys[i].button = to_char(i + 1, p.id);
        }
        return keys;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, a = w * w;
        int diff = p.diff;

        if (w < 5 && diff == DIFF_UNREASONABLE)
            --diff;
        if ((w < 5 || ((w == 6 || w == 8) && p.id)) && diff == DIFF_EXTREME)
            --diff;
        if ((w < 6 || (w == 6 && p.id)) && diff == DIFF_HARD)
            --diff;
        if ((w < 4 || (w == 4 && p.id)) && diff == DIFF_NORMAL)
            --diff;

        std::vector<digit> g(static_cast<std::size_t>(a));
        std::vector<digit> soln(static_cast<std::size_t>(a));
        std::vector<digit> soln2(static_cast<std::size_t>(a));
        std::vector<int> indices(static_cast<std::size_t>(a));

        while (true) {
            assert(w >= 2);
            assert(w < static_cast<int>(kGroups.size()));
            const GroupDef *group = kGroups[w].groups + rs.upto(static_cast<unsigned long>(kGroups[w].ngroups));
            assert(group->order == w);

            std::fill(soln.begin(), soln.end(), digit{0});
            for (int i = 0; i < w; ++i)
                soln[i] = static_cast<digit>(i + 1);

            int qh = 0, qt = 0;
            g[qt++] = 1;
            while (qh < qt) {
                int i = g[qh++];
                digit *row = soln.data() + (i - 1) * w;

                for (int j = 0; j < group->ngens; ++j) {
                    const char *gen = group->gens + j * w;
                    int nri = gen[row[0] - 1] - 'A' + 1;
                    digit *newrow = soln.data() + (nri - 1) * w;
                    if (!newrow[0]) {
                        for (int k = 0; k < w; ++k)
                            newrow[k] = static_cast<digit>(gen[row[k] - 1] - 'A' + 1);
                        g[qt++] = static_cast<digit>(nri);
                    }
                }
            }

            /* Shuffle the canonical table. */
            for (int i = 0; i < w; ++i)
                soln2[i] = static_cast<digit>(i);
            if (p.id)
                rs.shuffle(std::span<digit>(soln2.data() + 1, static_cast<std::size_t>(w - 1)));
            else
                rs.shuffle(std::span<digit>(soln2.data(), static_cast<std::size_t>(w)));
            for (int i = 0; i < w; ++i)
                for (int j = 0; j < w; ++j)
                    g[soln2[i] * w + soln2[j]] = static_cast<digit>(soln2[soln[i * w + j] - 1] + 1);

            soln = g;
            if (!p.id) {
                int j = 1 + static_cast<int>(rs.upto(static_cast<unsigned long>(w - 1)));
                for (int i = 0; i < w; ++i) {
                    g[soln2[0] * w + i] = g[i * w + soln2[0]] = 0;
                    g[soln2[j] * w + i] = g[i * w + soln2[j]] = 0;
                }

                soln2 = g;
                if (solve_grid(p, soln2.data(), diff) > diff)
                    continue;
            }

            int k = 0;
            for (int i = (p.id ? 1 : 0); i < w; ++i)
                for (int j = (p.id ? 1 : 0); j < w; ++j)
                    if (g[i * w + j])
                        indices[k++] = i * w + j;
            rs.shuffle(std::span<int>(indices.data(), static_cast<std::size_t>(k)));

            for (int i = 0; i < k; ++i) {
                soln2 = g;
                soln2[indices[i]] = 0;
                if (solve_grid(p, soln2.data(), diff) <= diff)
                    g[indices[i]] = 0;
            }

            if (diff > 0) {
                soln2 = g;
                if (solve_grid(p, soln2.data(), diff - 1) < diff)
                    continue;
            }

            break;
        }

        std::string sol_str;
        sol_str.reserve(static_cast<std::size_t>(a + 1));
        sol_str.push_back('S');
        for (int i = 0; i < a; ++i)
            sol_str.push_back(to_char(soln[i], p.id));
        aux = std::move(sol_str);

        return encode_grid(g.data(), a);
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string s(desc);
        const char *ptr = s.c_str();
        return validate_grid_desc(&ptr, p.w, p.w * p.w);
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, a = w * w;
        auto st = std::make_unique<State>();
        st->par = p;
        st->grid.resize(w, w, 0);
        st->pencil.resize(w, w, 0);
        st->common = std::make_shared<Common>();
        st->common->immutable.resize(w, w, 0);
        st->sequence.resize(static_cast<std::size_t>(w));
        st->dividers.assign(static_cast<std::size_t>(w), -1);
        for (int i = 0; i < w; ++i)
            st->sequence[i] = static_cast<digit>(i);

        std::string dstr(desc);
        spec_to_grid(dstr.c_str(), st->grid.data(), a);
        for (int i = 0; i < a; ++i)
            if (st->grid[i] != 0)
                st->common->immutable[i] = 1;

        return st;
    }

    std::optional<std::string> solve(const GameState &orig, const GameState &,
                                     const char *aux, const char **error) const override {
        if (aux)
            return std::string(aux);

        const auto &st = static_cast<const State &>(orig);
        int w = st.par.w, a = w * w;
        std::vector<digit> soln(st.grid.begin(), st.grid.end());

        int ret = solve_grid(st.par, soln.data(), DIFFCOUNT - 1);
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
            out.push_back(to_char(soln[i], st.par.id));
        return out;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.par.w;
        std::string ret;
        ret.reserve(static_cast<std::size_t>(2 * w * w));

        for (int y = 0; y < w; ++y) {
            for (int x = 0; x < w; ++x) {
                digit d = st.grid(x, y);
                ret.push_back(d == 0 ? '.' : to_char(d, st.par.id));
                ret.push_back(x == w - 1 ? '\n' : ' ');
            }
        }
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        return std::make_unique<UI>();
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        auto &ui = static_cast<UI &>(gui);
        return {
            ConfigField::boolean("Keep mouse highlight after changing a pencil mark",
                                 ui.pencil_keep_highlight, "pencil-keep-highlight"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        static_cast<UI &>(gui).pencil_keep_highlight = cfg[0].bval;
    }

    void changed_state(GameUI &gui, const GameState &old_gs,
                       const GameState &new_gs) const override {
        auto &ui = static_cast<UI &>(gui);
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        int w = newstate.par.w;

        if (ui.hshow && ui.hpencil && !ui.hcursor &&
            newstate.grid(ui.hx, ui.hy) != 0) {
            ui.hshow = false;
        }
        if (ui.hshow && ui.odn > 1) {
            for (int i = 0; i < ui.odn; ++i) {
                if (oldstate.sequence[ui.ohx + i * ui.odx] !=
                    newstate.sequence[ui.ohx + i * ui.odx]) {
                    ui.hshow = false;
                    break;
                }
                if (oldstate.sequence[ui.ohy + i * ui.ody] !=
                    newstate.sequence[ui.ohy + i * ui.ody]) {
                    ui.hshow = false;
                    break;
                }
            }
        } else if (ui.hshow &&
                   (newstate.sequence[ui.ohx] != ui.hx ||
                    newstate.sequence[ui.ohy] != ui.hy)) {
            for (int i = 0; i < w; ++i) {
                if (newstate.sequence[i] == ui.hx)
                    ui.ohx = i;
                if (newstate.sequence[i] == ui.hy)
                    ui.ohy = i;
            }
        }
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs,
                                  int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &st = static_cast<const State &>(gs);
        if (ui.hshow && button == CURSOR_SELECT)
            return ui.hpencil ? "Ink" : "Pencil";
        if (ui.hshow && button == CURSOR_SELECT2) {
            for (int i = 0; i < ui.odn; ++i) {
                int x = st.sequence[ui.ohx + i * ui.odx];
                int y = st.sequence[ui.ohy + i * ui.ody];
                if (ui.hpencil && st.grid(x, y)) return "";
                if (st.common->immutable(x, y)) return "";
            }
            return "Clear";
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int w = st.par.w;

        button = STRIP_BUTTON_MODIFIERS(button);

        int tx = ds.from_coord(x);
        int ty = ds.from_coord(y);

        if (ui.drag) {
            if (IS_MOUSE_DRAG(button)) {
                int tcoord = ((ui.drag & ~4) == 1 ? ty : tx);
                ui.drag |= 4;
                if (tcoord >= 0 && tcoord < w) {
                    ui.dragpos = tcoord;
                    return MoveResult::ui_update();
                }
            } else if (IS_MOUSE_RELEASE(button)) {
                if (ui.drag & 4) {
                    ui.drag = 0;
                    if (st.sequence[ui.dragpos] == ui.dragnum)
                        return MoveResult::ui_update();
                    return MoveResult::move("D" + std::to_string(ui.dragnum) + "," +
                                            std::to_string(ui.dragpos));
                } else {
                    ui.drag = 0;
                    if (ui.edgepos > 0 && ui.edgepos < w) {
                        return MoveResult::move(
                            "V" + std::to_string(st.sequence[ui.edgepos - 1]) + "," +
                            std::to_string(st.sequence[ui.edgepos]));
                    }
                    return MoveResult::ui_update();
                }
            }
        } else if (IS_MOUSE_DOWN(button)) {
            if (tx >= 0 && tx < w && ty >= 0 && ty < w) {
                int otx = tx, oty = ty;
                tx = st.sequence[tx];
                ty = st.sequence[ty];
                if (button == LEFT_BUTTON) {
                    if (tx == ui.hx && ty == ui.hy && ui.hshow && !ui.hpencil) {
                        ui.hshow = false;
                    } else {
                        ui.hx = tx;
                        ui.hy = ty;
                        ui.ohx = otx;
                        ui.ohy = oty;
                        ui.odx = ui.ody = 0;
                        ui.odn = 1;
                        ui.hshow = !st.common->immutable(tx, ty);
                        ui.hpencil = false;
                    }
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
                            ui.ohx = otx;
                            ui.ohy = oty;
                            ui.odx = ui.ody = 0;
                            ui.odn = 1;
                            ui.hshow = true;
                        }
                    } else {
                        ui.hshow = false;
                    }
                    ui.hcursor = false;
                    return MoveResult::ui_update();
                }
            } else if (tx >= 0 && tx < w && ty == -1) {
                ui.drag = 2;
                ui.dragnum = st.sequence[tx];
                ui.dragpos = tx;
                ui.edgepos = ds.from_coord(x + ds.tilesize / 2);
                return MoveResult::ui_update();
            } else if (ty >= 0 && ty < w && tx == -1) {
                ui.drag = 1;
                ui.dragnum = st.sequence[ty];
                ui.dragpos = ty;
                ui.edgepos = ds.from_coord(y + ds.tilesize / 2);
                return MoveResult::ui_update();
            }
        } else if (IS_MOUSE_DRAG(button)) {
            if (!ui.hpencil &&
                tx >= 0 && tx < w && ty >= 0 && ty < w &&
                std::abs(tx - ui.ohx) == std::abs(ty - ui.ohy)) {
                ui.odn = std::abs(tx - ui.ohx) + 1;
                ui.odx = (tx < ui.ohx ? -1 : +1);
                ui.ody = (ty < ui.ohy ? -1 : +1);
            } else {
                ui.odx = ui.ody = 0;
                ui.odn = 1;
            }
            return MoveResult::ui_update();
        }

        if (IS_CURSOR_MOVE(button)) {
            int cx = find_in_sequence(st.sequence, static_cast<digit>(ui.hx));
            int cy = find_in_sequence(st.sequence, static_cast<digit>(ui.hy));
            move_cursor(button, &cx, &cy, w, w, false, nullptr);
            ui.hx = st.sequence[cx];
            ui.hy = st.sequence[cy];
            ui.hshow = true;
            ui.hcursor = true;
            ui.ohx = cx;
            ui.ohy = cy;
            ui.odx = ui.ody = 0;
            ui.odn = 1;
            return MoveResult::ui_update();
        }
        if (ui.hshow && button == CURSOR_SELECT) {
            ui.hpencil = !ui.hpencil;
            ui.hcursor = true;
            return MoveResult::ui_update();
        }

        if (ui.hshow &&
            ((is_char(button) && from_char(button, st.par.id) <= w) ||
             button == CURSOR_SELECT2 || button == '\b')) {
            int n = (button == CURSOR_SELECT2 || button == '\b')
                        ? 0 : from_char(button, st.par.id);

            for (int i = 0; i < ui.odn; ++i) {
                int sx = st.sequence[ui.ohx + i * ui.odx];
                int sy = st.sequence[ui.ohy + i * ui.ody];

                if (ui.hpencil && st.grid(sx, sy))
                    return MoveResult::none();

                if (!ui.hpencil && st.grid(sx, sy) == n)
                    ; /* OK even if it is immutable */
                else if (st.common->immutable(sx, sy))
                    return MoveResult::none();
            }

            std::string movebuf;
            movebuf.push_back(ui.hpencil && n > 0 ? 'P' : 'R');
            movebuf += std::to_string(ui.hx) + "," + std::to_string(ui.hy) + "," + std::to_string(n);
            for (int i = 1; i < ui.odn; ++i) {
                movebuf += "+" + std::to_string(st.sequence[ui.ohx + i * ui.odx]) +
                           "," + std::to_string(st.sequence[ui.ohy + i * ui.ody]);
            }

            if (!ui.hcursor && !(ui.hpencil && ui.pencil_keep_highlight))
                ui.hshow = false;

            return MoveResult::move(std::move(movebuf));
        }

        if (button == 'M' || button == 'm')
            return MoveResult::move("M");

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        int w = from.par.w, a = w * w;
        std::string mstr(move);
        if (mstr.empty())
            return nullptr;

        const char *m = mstr.c_str();
        int x = 0, y = 0, n = 0, pos = 0;

        if (m[0] == 'S') {
            auto ret = std::make_unique<State>(from);
            ret->completed = ret->cheated = true;

            for (int i = 0; i < a; ++i) {
                if (!is_char(m[i + 1]) || from_char(m[i + 1], from.par.id) > w)
                    return nullptr;
                ret->grid[i] = static_cast<digit>(from_char(m[i + 1], from.par.id));
                ret->pencil[i] = 0;
            }
            if (m[a + 1] != '\0')
                return nullptr;

            return ret;
        }
        if ((m[0] == 'P' || m[0] == 'R') &&
            std::sscanf(m + 1, "%d,%d,%d%n", &x, &y, &n, &pos) == 3 &&
            n >= 0 && n <= w) {
            const char *mp = m + 1 + pos;
            bool pencil = (m[0] == 'P');
            auto ret = std::make_unique<State>(from);

            while (true) {
                if (x < 0 || x >= w || y < 0 || y >= w)
                    return nullptr;
                if (from.common->immutable(x, y) &&
                    !(!pencil && from.grid(x, y) == n))
                    return nullptr;

                if (pencil && n > 0) {
                    ret->pencil(x, y) ^= 1 << n;
                } else {
                    ret->grid(x, y) = static_cast<digit>(n);
                    ret->pencil(x, y) = 0;
                }

                if (!*mp)
                    break;
                if (*mp != '+')
                    return nullptr;
                if (std::sscanf(mp, "+%d,%d%n", &x, &y, &pos) < 2)
                    return nullptr;
                mp += pos;
            }

            if (!ret->completed && !check_errors(*ret, nullptr))
                ret->completed = true;

            return ret;
        }
        if (m[0] == 'M') {
            auto ret = std::make_unique<State>(from);
            int all_marks = (1 << (w + 1)) - (1 << 1);
            for (int i = 0; i < a; ++i) {
                if (!ret->grid[i])
                    ret->pencil[i] = all_marks;
            }
            return ret;
        }
        if (m[0] == 'D' && std::sscanf(m + 1, "%d,%d", &x, &y) == 2) {
            auto ret = std::make_unique<State>(from);
            for (int i = 0, j = 0; i < w; ++i) {
                if (i == y) {
                    ret->sequence[i] = static_cast<digit>(x);
                } else {
                    if (from.sequence[j] == x)
                        ++j;
                    ret->sequence[i] = from.sequence[j++];
                }
            }
            for (int k = 0; k < w; ++k) {
                int i = ret->sequence[k];
                int j = (k + 1 < w ? ret->sequence[k + 1] : -1);
                if (ret->dividers[i] != j)
                    ret->dividers[i] = -1;
            }
            return ret;
        }
        int i = 0, j = 0;
        if (m[0] == 'V' && std::sscanf(m + 1, "%d,%d", &i, &j) == 2) {
            auto ret = std::make_unique<State>(from);
            if (ret->dividers[i] == j)
                ret->dividers[i] = -1;
            else
                ret->dividers[i] = j;
            return ret;
        }
        return nullptr;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        DrawState ds;
        ds.w = p.w;
        ds.tilesize = tilesize;
        x = y = ds.board_size();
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
        ret[COL_USER]       = {0.0f, 0.6f * bg[1], 0.0f};
        ret[COL_HIGHLIGHT]  = {0.78f * bg[0], 0.78f * bg[1], 0.78f * bg[2]};
        ret[COL_ERROR]      = {1.0f, 0.0f, 0.0f};
        ret[COL_PENCIL]     = {0.5f * bg[0], 0.5f * bg[1], bg[2]};
        ret[COL_DIAGONAL]   = {0.95f * bg[0], 0.95f * bg[1], 0.95f * bg[2]};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.par.w;
        auto ds = std::make_unique<DrawState>();
        ds->w = w;
        ds->par = st.par;
        ds->tiles.resize(w, w, -1L);
        ds->legend.assign(static_cast<std::size_t>(w), -1L);
        ds->pencil.resize(w, w, -1L);
        ds->errors.resize(w, w, 0L);
        ds->errtmp.resize(w, w, 0L);
        ds->sequence.resize(static_cast<std::size_t>(w));
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = st.par.w;

        if (!ds.started) {
            int ge = ds.grid_extra();
            dr.rect(ds.coord(0) - ge, ds.coord(0) - ge,
                    w * ds.tilesize + 1 + ge * 2, w * ds.tilesize + 1 + ge * 2,
                    COL_GRID);
            dr.update(0, 0, ds.board_size(), ds.board_size());
            ds.started = true;
        }

        check_errors(st, &ds.errtmp);

        int drag_x = ui.drag ? ui.dragnum : -1;
        int drag_y = ui.drag ? ui.dragpos : -1;
        for (int i = 0, j = 0; i < w; ++i) {
            if (i == drag_y) {
                ds.sequence[i] = static_cast<digit>(drag_x);
            } else {
                if (st.sequence[j] == drag_x)
                    ++j;
                ds.sequence[i] = st.sequence[j++];
            }
        }

        /* Draw the table legend. */
        for (int x = 0; x < w; ++x) {
            int sx = ds.sequence[x];
            long tile = (sx + 1) | DF_LEGEND;
            if (ds.legend[x] != tile) {
                ds.legend[x] = tile;
                draw_tile(dr, ds, -1, x, tile, 0, 0);
                draw_tile(dr, ds, x, -1, tile, 0, 0);
            }
        }

        for (int y = 0; y < w; ++y) {
            int sy = ds.sequence[y];
            for (int x = 0; x < w; ++x) {
                long tile = 0L, pencil = 0L;
                int sx = ds.sequence[x];

                if (st.grid(sx, sy))
                    tile = st.grid(sx, sy);
                else
                    pencil = static_cast<long>(st.pencil(sx, sy));

                if (st.common->immutable(sx, sy))
                    tile |= DF_IMMUTABLE;

                if ((ui.drag == 5 && ui.dragnum == sy) ||
                    (ui.drag == 6 && ui.dragnum == sx)) {
                    tile |= DF_HIGHLIGHT;
                } else if (ui.hshow) {
                    int dist = std::abs(x - ui.ohx);
                    bool highlight = false;
                    if (ui.odn > 1) {
                        if (dist >= 0 && dist < ui.odn &&
                            x == ui.ohx + dist * ui.odx &&
                            y == ui.ohy + dist * ui.ody)
                            highlight = true;
                    } else {
                        highlight = (ui.hx == sx && ui.hy == sy);
                    }
                    if (highlight)
                        tile |= (ui.hpencil ? DF_HIGHLIGHT_PENCIL : DF_HIGHLIGHT);
                }

                if (flashtime > 0.0f &&
                    (flashtime <= kFlashTime / 3.0f ||
                     flashtime >= kFlashTime * 2.0f / 3.0f))
                    tile |= DF_HIGHLIGHT;

                if (y <= 0 || st.dividers[ds.sequence[y - 1]] == sy)
                    tile |= DF_DIVIDER_TOP;
                if (y + 1 >= w || st.dividers[sy] == ds.sequence[y + 1])
                    tile |= DF_DIVIDER_BOT;
                if (x <= 0 || st.dividers[ds.sequence[x - 1]] == sx)
                    tile |= DF_DIVIDER_LEFT;
                if (x + 1 >= w || st.dividers[sx] == ds.sequence[x + 1])
                    tile |= DF_DIVIDER_RIGHT;

                long error = ds.errtmp(sx, sy);

                if (ds.tiles(x, y) != tile ||
                    ds.pencil(x, y) != pencil ||
                    ds.errors(x, y) != error) {
                    ds.tiles(x, y) = tile;
                    ds.pencil(x, y) = pencil;
                    ds.errors(x, y) = error;
                    draw_tile(dr, ds, x, y, tile, pencil, error);
                }
            }
        }
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed &&
            !oldst.cheated && !newst.cheated)
            return kFlashTime;
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.hshow) {
            *x = ds.border() + ds.legend_size() + ui.hx * ds.tilesize + 1;
            *y = ds.border() + ds.legend_size() + ui.hy * ds.tilesize + 1;
            *w = ds.tilesize - 1;
            *h = ds.tilesize - 1;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    bool timing_state(const GameState &gs, GameUI *) const override {
        return !static_cast<const State &>(gs).completed;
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
        int border = tilesize / 2;
        int legend = tilesize;

        /* Border */
        print_line_width(dr.raw(), 3 * tilesize / 40);
        dr.rect_outline(border + legend, border + legend,
                        w * tilesize, w * tilesize, ink);

        /* Legend on table */
        for (int x = 0; x < w; ++x) {
            char str[2] = {to_char(x + 1, st.par.id), '\0'};
            dr.text(border + legend + x * tilesize + tilesize / 2,
                    border + tilesize / 2,
                    FONT_VARIABLE, tilesize / 2,
                    ALIGN_VCENTRE | ALIGN_HCENTRE, ink, str);
            dr.text(border + tilesize / 2,
                    border + legend + x * tilesize + tilesize / 2,
                    FONT_VARIABLE, tilesize / 2,
                    ALIGN_VCENTRE | ALIGN_HCENTRE, ink, str);
        }

        /* Main grid */
        for (int x = 1; x < w; ++x) {
            print_line_width(dr.raw(), tilesize / 40);
            dr.line(border + legend + x * tilesize, border + legend,
                    border + legend + x * tilesize, border + legend + w * tilesize, ink);
        }
        for (int y = 1; y < w; ++y) {
            print_line_width(dr.raw(), tilesize / 40);
            dr.line(border + legend, border + legend + y * tilesize,
                    border + legend + w * tilesize, border + legend + y * tilesize, ink);
        }

        /* Numbers */
        for (int y = 0; y < w; ++y)
            for (int x = 0; x < w; ++x)
                if (st.grid(x, y)) {
                    char str[2] = {to_char(st.grid(x, y), st.par.id), '\0'};
                    dr.text(border + legend + x * tilesize + tilesize / 2,
                            border + legend + y * tilesize + tilesize / 2,
                            FONT_VARIABLE, tilesize / 2,
                            ALIGN_VCENTRE | ALIGN_HCENTRE, ink, str);
                }
    }
};

} // namespace puzzles::group_game

PUZZLES_REGISTER_GAME(group, puzzles::group_game::GroupGame)

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::group_game;
    GroupGame game;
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
    std::vector<digit> g(static_cast<std::size_t>(par.w * par.w));

    int ret = -1;
    int diff = 0;
    solver_show_working = 0;
    for (diff = 0; diff < DIFFCOUNT; ++diff) {
        std::copy(st.grid.begin(), st.grid.end(), g.begin());
        ret = solve_grid(st.par, g.data(), diff);
        if (ret <= diff)
            break;
    }

    if (diff == DIFFCOUNT) {
        if (really_show_working) {
            solver_show_working = 1;
            std::copy(st.grid.begin(), st.grid.end(), g.begin());
            ret = solve_grid(st.par, g.data(), DIFFCOUNT - 1);
        }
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
            solver_show_working = really_show_working ? 1 : 0;
            std::copy(st.grid.begin(), st.grid.end(), g.begin());
            ret = solve_grid(st.par, g.data(), diff);
            if (ret != diff) {
                std::printf("Puzzle is inconsistent\n");
            } else {
                std::copy(g.begin(), g.end(), st.grid.begin());
                std::fputs(game.text_format(st).c_str(), stdout);
            }
        }
    }

    return 0;
}

#endif
