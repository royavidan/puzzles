#include <algorithm>
#include <array>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "puzzles.h"
#include "matching.h"

#ifdef STANDALONE_LATIN_TEST
#define STANDALONE_SOLVER
#endif

#include "puzzles/latin.hpp"

/* --------------------------------------------------------
 * Solver.
 */

struct latin_solver_scratch {
    std::vector<unsigned char> matrix;
    std::vector<unsigned char> rowidx;
    std::vector<unsigned char> colidx;
    std::vector<unsigned char> set;
    std::vector<int> neighbours;
    std::vector<int> bfsqueue;
#ifdef STANDALONE_SOLVER
    std::vector<int> bfsprev;
#endif

    explicit latin_solver_scratch(int o)
        : matrix(static_cast<std::size_t>(o) * o),
          rowidx(static_cast<std::size_t>(o)),
          colidx(static_cast<std::size_t>(o)),
          set(static_cast<std::size_t>(o)),
          neighbours(static_cast<std::size_t>(3) * o),
          bfsqueue(static_cast<std::size_t>(o) * o)
#ifdef STANDALONE_SOLVER
          ,
          bfsprev(static_cast<std::size_t>(o) * o)
#endif
    {}
};

static int latin_solver_top(struct latin_solver *solver, int maxdiff,
                            int diff_simple, int diff_set_0, int diff_set_1,
                            int diff_forcing, int diff_recursive,
                            usersolver_t const *usersolvers, validator_t valid,
                            void *ctx, ctxnew_t ctxnew, ctxfree_t ctxfree);

extern "C" {

#ifdef STANDALONE_SOLVER
int solver_show_working, solver_recurse_depth;
#endif

/*
 * Function called when we are certain that a particular square has
 * a particular number in it. The y-coordinate passed in here is
 * transformed.
 */
void latin_solver_place(struct latin_solver *solver, int x, int y, int n)
{
    int o = solver->o;

    assert(n <= o);
    assert(cube(x, y, n));

    /* Rule out all other numbers in this square. */
    for (int i = 1; i <= o; ++i)
        if (i != n)
            cube(x, y, i) = false;

    /* Rule out this number in all other positions in the column. */
    for (int i = 0; i < o; ++i)
        if (i != y)
            cube(x, i, n) = false;

    /* Rule out this number in all other positions in the row. */
    for (int i = 0; i < o; ++i)
        if (i != x)
            cube(i, y, n) = false;

    /* Enter the number in the result grid. */
    solver->grid[y * o + x] = static_cast<digit>(n);

    /* Cross out this number from the list of numbers left to place
     * in its row and column. */
    solver->row[y * o + n - 1] = solver->col[x * o + n - 1] = true;
}

int latin_solver_elim(struct latin_solver *solver, int start, int step
#ifdef STANDALONE_SOLVER
                      , const char *fmt, ...
#endif
                      )
{
    int o = solver->o;
#ifdef STANDALONE_SOLVER
    char **names = solver->names;
#endif
    int fpos = -1, m = 0;

    /* Count the number of set bits within this section of the cube. */
    for (int i = 0; i < o; ++i)
        if (solver->cube[start + i * step]) {
            fpos = start + i * step;
            ++m;
        }

    if (m == 1) {
        assert(fpos >= 0);

        int n = 1 + fpos % o;
        int y = fpos / o;
        int x = y / o;
        y %= o;

        if (!solver->grid[y * o + x]) {
#ifdef STANDALONE_SOLVER
            if (solver_show_working) {
                va_list ap;
                std::printf("%*s", solver_recurse_depth * 4, "");
                va_start(ap, fmt);
                std::vprintf(fmt, ap);
                va_end(ap);
                std::printf(":\n%*s  placing %s at (%d,%d)\n",
                            solver_recurse_depth * 4, "", names[n - 1],
                            x + 1, y + 1);
            }
#endif
            latin_solver_place(solver, x, y, n);
            return +1;
        }
    } else if (m == 0) {
#ifdef STANDALONE_SOLVER
        if (solver_show_working) {
            va_list ap;
            std::printf("%*s", solver_recurse_depth * 4, "");
            va_start(ap, fmt);
            std::vprintf(fmt, ap);
            va_end(ap);
            std::printf(":\n%*s  no possibilities available\n",
                        solver_recurse_depth * 4, "");
        }
#endif
        return -1;
    }

    return 0;
}

int latin_solver_set(struct latin_solver *solver,
                     struct latin_solver_scratch *scratch,
                     int start, int step1, int step2
#ifdef STANDALONE_SOLVER
                     , const char *fmt, ...
#endif
                     )
{
    int o = solver->o;
#ifdef STANDALONE_SOLVER
    char **names = solver->names;
#endif
    unsigned char *grid = scratch->matrix.data();
    unsigned char *rowidx = scratch->rowidx.data();
    unsigned char *colidx = scratch->colidx.data();
    unsigned char *set = scratch->set.data();

    /*
     * Winnow the o-by-o matrix of booleans by finding any definite
     * placements (a row with a solitary 1) and discarding that row
     * and the column containing the 1.
     */
    std::memset(rowidx, true, o);
    std::memset(colidx, true, o);
    for (int i = 0; i < o; ++i) {
        int count = 0, first = -1;
        for (int j = 0; j < o; ++j)
            if (solver->cube[start + i * step1 + j * step2])
                first = j, ++count;

        if (count == 0)
            return -1;
        if (count == 1)
            rowidx[i] = colidx[first] = false;
    }

    /* Convert rowidx/colidx from 0/1 masks to index lists. */
    int n = 0;
    for (int i = 0; i < o; ++i)
        if (rowidx[i])
            rowidx[n++] = static_cast<unsigned char>(i);
    int jcol = 0;
    for (int i = 0; i < o; ++i)
        if (colidx[i])
            colidx[jcol++] = static_cast<unsigned char>(i);
    assert(n == jcol);

    /* Create the smaller matrix. */
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j)
            grid[i * o + j] =
                solver->cube[start + rowidx[i] * step1 + colidx[j] * step2];

    /*
     * Search for a set-theoretic rectangle of zeroes whose width and
     * height add up to n.
     */
    std::memset(set, 0, n);
    int count = 0;
    while (true) {
        if (count > 1 && count < n - 1) {
            int rows = 0;
            for (int i = 0; i < n; ++i) {
                bool ok = true;
                for (int j = 0; j < n; ++j)
                    if (set[j] && grid[i * o + j]) {
                        ok = false;
                        break;
                    }
                if (ok)
                    ++rows;
            }

            if (rows > n - count) {
#ifdef STANDALONE_SOLVER
                if (solver_show_working) {
                    va_list ap;
                    std::printf("%*s", solver_recurse_depth * 4, "");
                    va_start(ap, fmt);
                    std::vprintf(fmt, ap);
                    va_end(ap);
                    std::printf(":\n%*s  contradiction reached\n",
                                solver_recurse_depth * 4, "");
                }
#endif
                return -1;
            }

            if (rows >= n - count) {
                bool progress = false;

                for (int i = 0; i < n; ++i) {
                    bool ok = true;
                    for (int j = 0; j < n; ++j)
                        if (set[j] && grid[i * o + j]) {
                            ok = false;
                            break;
                        }
                    if (!ok) {
                        for (int j = 0; j < n; ++j)
                            if (!set[j] && grid[i * o + j]) {
                                int fpos = start + rowidx[i] * step1 +
                                           colidx[j] * step2;
#ifdef STANDALONE_SOLVER
                                if (solver_show_working) {
                                    if (!progress) {
                                        va_list ap;
                                        std::printf("%*s",
                                                    solver_recurse_depth * 4,
                                                    "");
                                        va_start(ap, fmt);
                                        std::vprintf(fmt, ap);
                                        va_end(ap);
                                        std::printf(":\n");
                                    }

                                    int pn = 1 + fpos % o;
                                    int py = fpos / o;
                                    int px = py / o;
                                    py %= o;

                                    std::printf("%*s  ruling out %s at (%d,%d)\n",
                                                solver_recurse_depth * 4, "",
                                                names[pn - 1], px + 1, py + 1);
                                }
#endif
                                progress = true;
                                solver->cube[fpos] = false;
                            }
                    }
                }

                if (progress)
                    return +1;
            }
        }

        /* Binary increment on `set`. */
        int i = n;
        while (i > 0 && set[i - 1])
            set[--i] = 0, --count;
        if (i > 0)
            set[--i] = 1, ++count;
        else
            break;
    }

    return 0;
}

/*
 * Look for forcing chains via BFS from every two-candidate square.
 */
int latin_solver_forcing(struct latin_solver *solver,
                         struct latin_solver_scratch *scratch)
{
    int o = solver->o;
#ifdef STANDALONE_SOLVER
    char **names = solver->names;
    int *bfsprev = scratch->bfsprev.data();
#endif
    int *bfsqueue = scratch->bfsqueue.data();
    unsigned char *number = scratch->matrix.data();
    int *neighbours = scratch->neighbours.data();

    for (int y = 0; y < o; ++y)
        for (int x = 0; x < o; ++x) {
            int count = 0, t = 0;
            for (int n = 1; n <= o; ++n)
                if (cube(x, y, n))
                    ++count, t += n;
            if (count != 2)
                continue;

            for (int n = 1; n <= o; ++n)
                if (cube(x, y, n)) {
                    int orign = n;

                    std::memset(number, o + 1, o * o);
                    int head = 0, tail = 0;
                    bfsqueue[tail++] = y * o + x;
#ifdef STANDALONE_SOLVER
                    bfsprev[y * o + x] = -1;
#endif
                    number[y * o + x] = static_cast<unsigned char>(t - n);

                    while (head < tail) {
                        int xx = bfsqueue[head++];
                        int yy = xx / o;
                        xx %= o;

                        int currn = number[yy * o + xx];

                        int nneighbours = 0;
                        for (int yt = 0; yt < o; ++yt)
                            neighbours[nneighbours++] = yt * o + xx;
                        for (int xt = 0; xt < o; ++xt)
                            neighbours[nneighbours++] = yy * o + xt;

                        for (int i = 0; i < nneighbours; ++i) {
                            int xt = neighbours[i] % o;
                            int yt = neighbours[i] / o;

                            if (number[yt * o + xt] <= o)
                                continue;
                            if (!cube(xt, yt, currn))
                                continue;
                            if (xt == xx && yt == yy)
                                continue;

                            int cc = 0, tt = 0;
                            for (int nn = 1; nn <= o; ++nn)
                                if (cube(xt, yt, nn))
                                    ++cc, tt += nn;
                            if (cc == 2) {
                                bfsqueue[tail++] = yt * o + xt;
#ifdef STANDALONE_SOLVER
                                bfsprev[yt * o + xt] = yy * o + xx;
#endif
                                number[yt * o + xt] =
                                    static_cast<unsigned char>(tt - currn);
                            }

                            if (currn == orign && (xt == x || yt == y)) {
#ifdef STANDALONE_SOLVER
                                if (solver_show_working) {
                                    const char *sep = "";
                                    int xl = xx, yl = yy;
                                    std::printf("%*sforcing chain, %s at ends of ",
                                                solver_recurse_depth * 4, "",
                                                names[orign - 1]);
                                    while (true) {
                                        std::printf("%s(%d,%d)", sep,
                                                    xl + 1, yl + 1);
                                        xl = bfsprev[yl * o + xl];
                                        if (xl < 0)
                                            break;
                                        yl = xl / o;
                                        xl %= o;
                                        sep = "-";
                                    }
                                    std::printf("\n%*s  ruling out %s at (%d,%d)\n",
                                                solver_recurse_depth * 4, "",
                                                names[orign - 1],
                                                xt + 1, yt + 1);
                                }
#endif
                                cube(xt, yt, orign) = false;
                                return 1;
                            }
                        }
                    }
                }
        }

    return 0;
}

struct latin_solver_scratch *latin_solver_new_scratch(struct latin_solver *solver)
{
    return new latin_solver_scratch(solver->o);
}

void latin_solver_free_scratch(struct latin_solver_scratch *scratch)
{
    delete scratch;
}

bool latin_solver_alloc(struct latin_solver *solver, digit *grid, int o)
{
    solver->o = o;
    solver->cube = snewn(o * o * o, unsigned char);
    solver->grid = grid; /* write straight back to the input */
    std::memset(solver->cube, 1, o * o * o);

    solver->row = snewn(o * o, unsigned char);
    solver->col = snewn(o * o, unsigned char);
    std::memset(solver->row, 0, o * o);
    std::memset(solver->col, 0, o * o);

#ifdef STANDALONE_SOLVER
    solver->names = nullptr;
#endif

    for (int x = 0; x < o; ++x) {
        for (int y = 0; y < o; ++y) {
            int n = grid[y * o + x];
            if (n) {
                if (cube(x, y, n))
                    latin_solver_place(solver, x, y, n);
                else
                    return false; /* puzzle is already inconsistent */
            }
        }
    }

    return true;
}

void latin_solver_free(struct latin_solver *solver)
{
    sfree(solver->cube);
    sfree(solver->row);
    sfree(solver->col);
}

int latin_solver_diff_simple(struct latin_solver *solver)
{
    int o = solver->o;
#ifdef STANDALONE_SOLVER
    char **names = solver->names;
#endif

    /* Row-wise positional elimination. */
    for (int y = 0; y < o; ++y)
        for (int n = 1; n <= o; ++n)
            if (!solver->row[y * o + n - 1]) {
                int ret = latin_solver_elim(solver, cubepos(0, y, n), o * o
#ifdef STANDALONE_SOLVER
                                            , "positional elimination,"
                                              " %s in row %d",
                                            names[n - 1], y + 1
#endif
                                            );
                if (ret != 0)
                    return ret;
            }

    /* Column-wise positional elimination. */
    for (int x = 0; x < o; ++x)
        for (int n = 1; n <= o; ++n)
            if (!solver->col[x * o + n - 1]) {
                int ret = latin_solver_elim(solver, cubepos(x, 0, n), o
#ifdef STANDALONE_SOLVER
                                            , "positional elimination,"
                                              " %s in column %d",
                                            names[n - 1], x + 1
#endif
                                            );
                if (ret != 0)
                    return ret;
            }

    /* Numeric elimination. */
    for (int x = 0; x < o; ++x)
        for (int y = 0; y < o; ++y)
            if (!solver->grid[y * o + x]) {
                int ret = latin_solver_elim(solver, cubepos(x, y, 1), 1
#ifdef STANDALONE_SOLVER
                                            , "numeric elimination at (%d,%d)",
                                            x + 1, y + 1
#endif
                                            );
                if (ret != 0)
                    return ret;
            }
    return 0;
}

int latin_solver_diff_set(struct latin_solver *solver,
                          struct latin_solver_scratch *scratch,
                          bool extreme)
{
    int o = solver->o;
#ifdef STANDALONE_SOLVER
    char **names = solver->names;
#endif

    if (!extreme) {
        /* Row-wise set elimination. */
        for (int y = 0; y < o; ++y) {
            int ret = latin_solver_set(solver, scratch, cubepos(0, y, 1), o * o, 1
#ifdef STANDALONE_SOLVER
                                       , "set elimination, row %d", y + 1
#endif
                                       );
            if (ret != 0)
                return ret;
        }
        /* Column-wise set elimination. */
        for (int x = 0; x < o; ++x) {
            int ret = latin_solver_set(solver, scratch, cubepos(x, 0, 1), o, 1
#ifdef STANDALONE_SOLVER
                                       , "set elimination, column %d", x + 1
#endif
                                       );
            if (ret != 0)
                return ret;
        }
    } else {
        /* Row-vs-column set elimination on a single number. */
        for (int n = 1; n <= o; ++n) {
            int ret = latin_solver_set(solver, scratch, cubepos(0, 0, n), o * o, o
#ifdef STANDALONE_SOLVER
                                       , "positional set elimination on %s",
                                       names[n - 1]
#endif
                                       );
            if (ret != 0)
                return ret;
        }
    }
    return 0;
}

} // extern "C"

/*
 * Returns:
 *  0 for 'didn't do anything' implying it was already solved.
 * -1 for 'impossible' (no solution)
 *  1 for 'single solution'
 * >1 for 'multiple solutions' (first solution found will be set).
 */
static int latin_solver_recurse(
    struct latin_solver *solver, int diff_simple, int diff_set_0,
    int diff_set_1, int diff_forcing, int diff_recursive,
    usersolver_t const *usersolvers, validator_t valid, void *ctx,
    ctxnew_t ctxnew, ctxfree_t ctxfree)
{
    int o = solver->o;
#ifdef STANDALONE_SOLVER
    char **names = solver->names;
#endif

    int best = -1;
    int bestcount = o + 1;

    for (int y = 0; y < o; ++y)
        for (int x = 0; x < o; ++x)
            if (!solver->grid[y * o + x]) {
                int count = 0;
                for (int n = 1; n <= o; ++n)
                    if (cube(x, y, n))
                        ++count;

                assert(count > 1);

                if (count < bestcount) {
                    bestcount = count;
                    best = y * o + x;
                }
            }

    if (best == -1)
        return 0;

    int y = best / o;
    int x = best % o;

    std::vector<digit> list;
    list.reserve(static_cast<std::size_t>(o));
    for (int n = 1; n <= o; ++n)
        if (cube(x, y, n))
            list.push_back(static_cast<digit>(n));

    std::vector<digit> ingrid(solver->grid, solver->grid + o * o);
    std::vector<digit> outgrid(static_cast<std::size_t>(o) * o);

#ifdef STANDALONE_SOLVER
    if (solver_show_working) {
        const char *sep = "";
        std::printf("%*srecursing on (%d,%d) [",
                    solver_recurse_depth * 4, "", x + 1, y + 1);
        for (digit d : list) {
            std::printf("%s%s", sep, names[d - 1]);
            sep = " or ";
        }
        std::printf("]\n");
    }
#endif

    int diff = diff_impossible;

    for (digit d : list) {
        outgrid = ingrid;
        outgrid[y * o + x] = d;

#ifdef STANDALONE_SOLVER
        if (solver_show_working)
            std::printf("%*sguessing %s at (%d,%d)\n",
                        solver_recurse_depth * 4, "", names[d - 1],
                        x + 1, y + 1);
        ++solver_recurse_depth;
#endif

        void *newctx = ctxnew ? ctxnew(ctx) : ctx;
        int ret;
        {
            puzzles::LatinSolverGuard subsolver;
            if (subsolver.alloc(outgrid.data(), o)) {
#ifdef STANDALONE_SOLVER
                subsolver->names = solver->names;
#endif
                ret = latin_solver_top(subsolver.get(), diff_recursive,
                                       diff_simple, diff_set_0, diff_set_1,
                                       diff_forcing, diff_recursive,
                                       usersolvers, valid, newctx,
                                       ctxnew, ctxfree);
            } else {
                ret = diff_impossible;
            }
        }
        if (ctxnew)
            ctxfree(newctx);

#ifdef STANDALONE_SOLVER
        --solver_recurse_depth;
        if (solver_show_working) {
            std::printf("%*sretracting %s at (%d,%d)\n",
                        solver_recurse_depth * 4, "", names[d - 1],
                        x + 1, y + 1);
        }
#endif
        assert(ret != diff_unfinished);

        if (diff == diff_impossible && ret != diff_impossible)
            std::memcpy(solver->grid, outgrid.data(), o * o);

        if (ret == diff_ambiguous)
            diff = diff_ambiguous;
        else if (ret == diff_impossible)
            ; /* do not change diff */
        else if (diff == diff_impossible)
            diff = diff_recursive;
        else
            diff = diff_ambiguous;

        if (diff == diff_ambiguous)
            break;
    }

    if (diff == diff_impossible)
        return -1;
    if (diff == diff_ambiguous)
        return 2;
    assert(diff == diff_recursive);
    return 1;
}

static int latin_solver_top(struct latin_solver *solver, int maxdiff,
                            int diff_simple, int diff_set_0, int diff_set_1,
                            int diff_forcing, int diff_recursive,
                            usersolver_t const *usersolvers, validator_t valid,
                            void *ctx, ctxnew_t ctxnew, ctxfree_t ctxfree)
{
    latin_solver_scratch scratch(solver->o);
    int diff = diff_simple;

    assert(maxdiff <= diff_recursive);

    bool impossible = false;
    while (true) {
        latin_solver_debug(solver->cube, solver->o);

        bool made_progress = false;
        for (int i = 0; i <= maxdiff; ++i) {
            int ret = usersolvers[i] ? usersolvers[i](solver, ctx) : 0;
            if (ret == 0 && i == diff_simple)
                ret = latin_solver_diff_simple(solver);
            if (ret == 0 && i == diff_set_0)
                ret = latin_solver_diff_set(solver, &scratch, false);
            if (ret == 0 && i == diff_set_1)
                ret = latin_solver_diff_set(solver, &scratch, true);
            if (ret == 0 && i == diff_forcing)
                ret = latin_solver_forcing(solver, &scratch);

            if (ret < 0) {
                diff = diff_impossible;
                impossible = true;
                break;
            } else if (ret > 0) {
                diff = std::max(diff, i);
                made_progress = true;
                break;
            }
        }
        if (impossible || !made_progress)
            break;
    }

    if (!impossible) {
        if (maxdiff == diff_recursive) {
            int nsol = latin_solver_recurse(solver,
                                            diff_simple, diff_set_0, diff_set_1,
                                            diff_forcing, diff_recursive,
                                            usersolvers, valid, ctx,
                                            ctxnew, ctxfree);
            if (nsol < 0)
                diff = diff_impossible;
            else if (nsol == 1)
                diff = diff_recursive;
            else if (nsol > 1)
                diff = diff_ambiguous;
        } else {
            int o = solver->o;
            for (int y = 0; y < o; ++y)
                for (int x = 0; x < o; ++x)
                    if (!solver->grid[y * o + x])
                        diff = diff_unfinished;
        }
    }

#ifdef STANDALONE_SOLVER
    if (solver_show_working) {
        if (diff != diff_impossible && diff != diff_unfinished &&
            diff != diff_ambiguous) {
            std::printf("%*sone solution found:\n",
                        solver_recurse_depth * 4, "");
            for (int y = 0; y < solver->o; ++y) {
                std::printf("%*s", solver_recurse_depth * 4 + 1, "");
                for (int x = 0; x < solver->o; ++x) {
                    int val = solver->grid[y * solver->o + x];
                    assert(val);
                    std::printf(" %s", solver->names[val - 1]);
                }
                std::printf("\n");
            }
        } else {
            std::printf("%*s%s found\n",
                        solver_recurse_depth * 4, "",
                        diff == diff_impossible ? "no solution (impossible)" :
                        diff == diff_unfinished ? "no solution (unfinished)" :
                        "multiple solutions");
        }
    }
#endif

    if (diff != diff_impossible && diff != diff_unfinished &&
        diff != diff_ambiguous && valid && !valid(solver, ctx)) {
#ifdef STANDALONE_SOLVER
        if (solver_show_working) {
            std::printf("%*ssolution failed final validation!\n",
                        solver_recurse_depth * 4, "");
        }
#endif
        diff = diff_impossible;
    }

    return diff;
}

extern "C" {

int latin_solver_main(struct latin_solver *solver, int maxdiff,
                      int diff_simple, int diff_set_0, int diff_set_1,
                      int diff_forcing, int diff_recursive,
                      usersolver_t const *usersolvers, validator_t valid,
                      void *ctx, ctxnew_t ctxnew, ctxfree_t ctxfree)
{
#ifdef STANDALONE_SOLVER
    std::vector<char> text;
    std::vector<char *> names;
    bool owned_names = false;
    if (!solver->names) {
        int o = solver->o;
        text.resize(static_cast<std::size_t>(40) * o);
        names.resize(static_cast<std::size_t>(o));
        char *p = text.data();
        for (int i = 0; i < o; ++i) {
            names[i] = p;
            p += 1 + std::sprintf(p, "%d", i + 1);
        }
        solver->names = names.data();
        owned_names = true;
    }
#endif

    int diff = latin_solver_top(solver, maxdiff,
                                diff_simple, diff_set_0, diff_set_1,
                                diff_forcing, diff_recursive,
                                usersolvers, valid, ctx, ctxnew, ctxfree);

#ifdef STANDALONE_SOLVER
    if (owned_names)
        solver->names = nullptr;
#endif

    return diff;
}

int latin_solver(digit *grid, int o, int maxdiff,
                 int diff_simple, int diff_set_0, int diff_set_1,
                 int diff_forcing, int diff_recursive,
                 usersolver_t const *usersolvers, validator_t valid,
                 void *ctx, ctxnew_t ctxnew, ctxfree_t ctxfree)
{
    puzzles::LatinSolverGuard solver;
    if (solver.alloc(grid, o))
        return latin_solver_main(solver.get(), maxdiff,
                                 diff_simple, diff_set_0, diff_set_1,
                                 diff_forcing, diff_recursive,
                                 usersolvers, valid, ctx, ctxnew, ctxfree);
    return diff_impossible;
}

void latin_solver_debug(unsigned char *cube, int o)
{
#ifdef STANDALONE_SOLVER
    if (solver_show_working > 1) {
        struct latin_solver ls{}, *solver = &ls;
        ls.cube = cube;
        ls.o = o;

        std::string dbg;
        dbg.reserve(static_cast<std::size_t>(o) * o * (o + 2) + 2);
        for (int y = 0; y < o; ++y) {
            for (int x = 0; x < o; ++x) {
                for (int i = 1; i <= o; ++i)
                    dbg.push_back(cube(x, y, i) ? static_cast<char>(i + '0') : '.');
                dbg.push_back(' ');
            }
            dbg.push_back('\n');
        }
        dbg.push_back('\n');
        std::printf("%s", dbg.c_str());
    }
#else
    (void)cube;
    (void)o;
#endif
}

void latin_debug(digit *sq, int o)
{
#ifdef STANDALONE_SOLVER
    if (solver_show_working) {
        for (int y = 0; y < o; ++y) {
            for (int x = 0; x < o; ++x)
                std::printf("%2d ", sq[y * o + x]);
            std::printf("\n");
        }
        std::printf("\n");
    }
#else
    (void)sq;
    (void)o;
#endif
}

} // extern "C"

/* --------------------------------------------------------
 * Generation.
 */

namespace puzzles {

std::vector<digit> latin_generate_vec(int o, random_state *rs)
{
    std::vector<digit> sq(static_cast<std::size_t>(o) * o);

    std::vector<digit> row(static_cast<std::size_t>(o));
    for (int i = 0; i < o; ++i)
        row[i] = static_cast<digit>(i);
    shuffle(row.data(), o, sizeof(digit), rs);

    std::vector<unsigned char> scratch(matching_scratch_size(o, o));
    std::vector<int> adjdata(static_cast<std::size_t>(o) * o);
    std::vector<int *> adjlists(static_cast<std::size_t>(o));
    std::vector<int> adjsizes(static_cast<std::size_t>(o));
    std::vector<int> matching(static_cast<std::size_t>(o));

    for (int i = 0; i < o; ++i) {
        for (int j = 0; j < o; ++j) {
            int *adj = adjdata.data() + j * o;
            for (int k = 0; k < o; ++k)
                adj[k] = 1;
            for (int k = 0; k < i; ++k)
                adj[sq[row[k] * o + j] - 1] = 0;
            int *p = adj;
            adjlists[j] = p;
            for (int k = 0; k < o; ++k)
                if (adj[k])
                    *p++ = k;
            adjsizes[j] = static_cast<int>(p - adjlists[j]);
        }

        int matched = matching_with_scratch(scratch.data(), o, o,
                                            adjlists.data(), adjsizes.data(),
                                            rs, matching.data(), nullptr);
        assert(matched == o);
        (void)matched;

        for (int j = 0; j < o; ++j)
            sq[row[i] * o + j] = static_cast<digit>(matching[j] + 1);
    }

    return sq;
}

std::vector<digit> latin_generate_rect_vec(int w, int h, random_state *rs)
{
    int o = std::max(w, h);
    auto latin = latin_generate_vec(o, rs);
    std::vector<digit> rect(static_cast<std::size_t>(w) * h);
    for (int x = 0; x < w; ++x)
        for (int y = 0; y < h; ++y)
            rect[y * w + x] = latin[y * o + x];
    return rect;
}

} // namespace puzzles

extern "C" {

digit *latin_generate(int o, random_state *rs)
{
    auto vec = puzzles::latin_generate_vec(o, rs);
    digit *sq = snewn(o * o, digit);
    std::memcpy(sq, vec.data(), vec.size());
    return sq;
}

digit *latin_generate_rect(int w, int h, random_state *rs)
{
    auto vec = puzzles::latin_generate_rect_vec(w, h, rs);
    digit *rect = snewn(w * h, digit);
    std::memcpy(rect, vec.data(), vec.size());
    return rect;
}

/* --------------------------------------------------------
 * Checking.
 */

/* returns true if sq is not a latin square. */
bool latin_check(digit *sq, int order)
{
    std::array<int, 256> counts{};
    int distinct = 0;

    for (int i = 0; i < order * order; ++i) {
        if (counts[sq[i]]++ == 0)
            ++distinct;
    }

    if (distinct != order)
        return true;

    for (int count : counts) {
        if (count != 0 && count != order)
            return true;
    }
    return false;
}

} // extern "C"
