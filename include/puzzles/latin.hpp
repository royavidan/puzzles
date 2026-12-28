#ifndef PUZZLES_LATIN_HPP
#define PUZZLES_LATIN_HPP

#include <cstddef>
#include <vector>

#include "puzzles.h"

using digit = unsigned char;

#ifdef STANDALONE_SOLVER
extern int solver_show_working, solver_recurse_depth;
#endif

/* Individual puzzles should use their enumerations for their
 * own difficulty levels, ensuring they don't clash with these. */
enum { diff_impossible = 10, diff_ambiguous, diff_unfinished };

namespace puzzles {

struct LatinSolver {
    struct Scratch {
        std::vector<unsigned char> matrix;
        std::vector<unsigned char> rowidx;
        std::vector<unsigned char> colidx;
        std::vector<unsigned char> set;
        std::vector<int> neighbours;
        std::vector<int> bfsqueue;
#ifdef STANDALONE_SOLVER
        std::vector<int> bfsprev;
#endif

        explicit Scratch(int o)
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

    using UserSolver = int (*)(LatinSolver *solver, void *ctx);
    using Validator = bool (*)(LatinSolver *solver, void *ctx);
    using CtxNew = void *(*)(void *ctx);
    using CtxFree = void (*)(void *ctx);

    int o = 0;                       /* order of latin square */
    std::vector<unsigned char> cube; /* o^3, indexed by x, y, and digit */
    digit *grid = nullptr;           /* o^2, indexed by x and y */
    std::vector<unsigned char> row;  /* o^2: row[y*o+n-1] true if n is in row y */
    std::vector<unsigned char> col;  /* o^2: col[x*o+n-1] true if n is in col x */
#ifdef STANDALONE_SOLVER
    char **names = nullptr;          /* o: names[n-1] gives name of 'digit' n */
#endif

    LatinSolver() = default;

    /* Initialise solver for `grid` of order `order`. Returns false if
     * digits already in the grid are inconsistent. */
    bool init(digit *grid_in, int order);

    /* Place a value at a specific location. */
    void place(int x, int y, int n);

    /* Positional elimination. */
    int elim(int start, int step
#ifdef STANDALONE_SOLVER
             , const char *fmt, ...
#endif
             );

    /* Set elimination. */
    int set(Scratch &scratch, int start, int step1, int step2
#ifdef STANDALONE_SOLVER
            , const char *fmt, ...
#endif
            );

    /* Forcing chains. */
    int forcing(Scratch &scratch);

    /* Looped positional elimination. */
    int diff_simple();

    /* Looped set elimination. */
    int diff_set(Scratch &scratch, bool extreme);

    /* Full solver loop on an already-initialised LatinSolver. */
    int solve(int maxdiff,
              int diff_simple_lvl, int diff_set_0, int diff_set_1,
              int diff_forcing, int diff_recursive,
              UserSolver const *usersolvers, Validator valid,
              void *ctx, CtxNew ctxnew, CtxFree ctxfree);

    /* Convenience: initialise a temporary LatinSolver and run solve(). */
    static int solve_grid(digit *grid_in, int order, int maxdiff,
                          int diff_simple_lvl, int diff_set_0, int diff_set_1,
                          int diff_forcing, int diff_recursive,
                          UserSolver const *usersolvers, Validator valid,
                          void *ctx, CtxNew ctxnew, CtxFree ctxfree);

    static void debug_cube(const unsigned char *cube_data, int order);

private:
    int solve_top(int maxdiff,
                  int diff_simple_lvl, int diff_set_0, int diff_set_1,
                  int diff_forcing, int diff_recursive,
                  UserSolver const *usersolvers, Validator valid,
                  void *ctx, CtxNew ctxnew, CtxFree ctxfree);
    int recurse(int diff_simple_lvl, int diff_set_0, int diff_set_1,
                int diff_forcing, int diff_recursive,
                UserSolver const *usersolvers, Validator valid,
                void *ctx, CtxNew ctxnew, CtxFree ctxfree);
};

/*
 * C++20 Latin square / rectangle generators returning std::vector<digit>.
 */
std::vector<digit> latin_generate_vec(int o, random_state *rs);
std::vector<digit> latin_generate_rect_vec(int w, int h, random_state *rs);

} // namespace puzzles

using usersolver_t = puzzles::LatinSolver::UserSolver;
using validator_t = puzzles::LatinSolver::Validator;
using ctxnew_t = puzzles::LatinSolver::CtxNew;
using ctxfree_t = puzzles::LatinSolver::CtxFree;

#define cubepos(x,y,n) (((x)*solver->o+(y))*solver->o+(n)-1)
#define cube(x,y,n) (solver->cube[cubepos(x,y,n)])

#define gridpos(x,y) ((y)*solver->o+(x))
#define grid(x,y) (solver->grid[gridpos(x,y)])

/* --- Checking --- */
bool latin_check(digit *sq, int order); /* true => not a latin square */
void latin_debug(digit *sq, int order);

#endif // PUZZLES_LATIN_HPP
