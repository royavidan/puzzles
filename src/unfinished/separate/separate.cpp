/*
 * separate.cpp: Implementation of `Block Puzzle', a Japanese-only
 * Nikoli puzzle seen at
 *   http://www.nikoli.co.jp/ja/puzzles/block_puzzle/
 *
 * You have an mxn grid in which every square contains a letter, there
 * are k distinct letters with k dividing mn, and every letter occurs
 * the same number of times; your aim is to find a partition of the
 * grid into disjoint k-ominoes such that each k-omino contains
 * exactly one of each letter.
 */

#include "puzzles/dsf.hpp"
#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::separate_game {

enum Colour {
    COL_BACKGROUND,
    NCOLOURS
};

struct Params : Cloneable<Params, GameParams> {
    int w = 5;
    int h = 5;
    int k = 5;

    Params() = default;
    Params(int w_, int h_, int k_) : w(w_), h(h_), k(k_) {}
};

struct State : Cloneable<State, GameState> {
    int FIXME = 0;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    int FIXME = 0;
};

namespace {

/* ----------------------------------------------------------------------
 * Solver and generator.
 */

struct SolverScratch {
    int w;
    int h;
    int k;
    DisjointSet dsf;
    std::vector<int> size;
    std::vector<int> contents;
    Grid2D<std::uint8_t> disconnect;
    std::vector<int> tmp;

    SolverScratch(int w_, int h_, int k_)
        : w(w_), h(h_), k(k_),
          dsf(w_ * h_),
          size(static_cast<std::size_t>(w_ * h_), 1),
          contents(static_cast<std::size_t>(w_ * h_ * k_), -1),
          disconnect(w_ * h_, w_ * h_, 0),
          tmp(static_cast<std::size_t>(w_ * h_), 0) {}

    void init() {
        dsf.reinit();
        std::fill(size.begin(), size.end(), 1);
        disconnect.fill(0);
    }

    void connect(int yx1, int yx2) {
        int wh = w * h;
        yx1 = dsf.canonify(yx1);
        yx2 = dsf.canonify(yx2);
        assert(yx1 != yx2);

        dsf.merge(yx1, yx2);
        int yxnew = dsf.canonify(yx2);

        size[yxnew] = size[yx1] + size[yx2];

        for (int i = 0; i < k; ++i) {
            assert(contents[yx1 * k + i] < 0 || contents[yx2 * k + i] < 0);
            contents[yxnew * k + i] = contents[yx1 * k + i] + contents[yx2 * k + i] + 1;
        }

        for (int i = 0; i < wh; ++i)
            disconnect(i, yxnew) = (disconnect(i, yx1) || disconnect(i, yx2)) ? 1 : 0;
        for (int i = 0; i < wh; ++i)
            disconnect(yxnew, i) = (disconnect(yx1, i) || disconnect(yx2, i)) ? 1 : 0;
    }

    void mark_disconnected(int yx1, int yx2) {
        yx1 = dsf.canonify(yx1);
        yx2 = dsf.canonify(yx2);
        assert(yx1 != yx2);
        assert(!disconnect(yx2, yx1));
        assert(!disconnect(yx1, yx2));
        disconnect(yx2, yx1) = 1;
        disconnect(yx1, yx2) = 1;
    }
};

int solver_attempt(SolverScratch &sc, const std::vector<unsigned char> &grid,
                   std::vector<std::uint8_t> *gen_lock) {
    int w = sc.w, h = sc.h, k = sc.k;
    int wh = w * h;
    bool done_something_overall = false;

    std::fill(sc.contents.begin(), sc.contents.end(), -1);
    for (int i = 0; i < wh; ++i)
        sc.contents[sc.dsf.canonify(i) * k + grid[i]] = i;

    while (true) {
        bool done_something = false;

        /*
         * Go over the grid looking for reasons to add to the
         * disconnect matrix.
         */
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                for (int dir = 0; dir < 2; ++dir) {
                    int x2 = x + dir, y2 = y + 1 - dir;
                    if (x2 >= w || y2 >= h)
                        continue;

                    int yx = sc.dsf.canonify(y * w + x);
                    int yx2 = sc.dsf.canonify(y2 * w + x2);
                    if (yx == yx2)
                        continue;

                    if (sc.disconnect(yx2, yx))
                        continue;

                    int i = 0;
                    for (; i < k; ++i)
                        if (sc.contents[yx * k + i] >= 0 &&
                            sc.contents[yx2 * k + i] >= 0)
                            break;
                    if (i == k)
                        continue;

#ifdef SOLVER_DIAGNOSTICS
                    std::printf("Disconnecting %d and %d (%c)\n", yx, yx2, 'A' + i);
#endif
                    sc.mark_disconnected(yx, yx2);
                    done_something = done_something_overall = true;

                    if (gen_lock) {
                        (*gen_lock)[sc.contents[yx * k + i]] = 1;
                        (*gen_lock)[sc.contents[yx2 * k + i]] = 1;
                    }
                }
            }
        }

        /*
         * Look for dsf components below maximum size with only one
         * way to extend, and extend them.
         */
        std::fill(sc.tmp.begin(), sc.tmp.end(), -1);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int yx = sc.dsf.canonify(y * w + x);
                if (sc.size[yx] == k)
                    continue;

                for (int dir = 0; dir < 4; ++dir) {
                    int x2 = x + (dir == 0 ? -1 : dir == 2 ? 1 : 0);
                    int y2 = y + (dir == 1 ? -1 : dir == 3 ? 1 : 0);
                    if (y2 < 0 || y2 >= h || x2 < 0 || x2 >= w)
                        continue;

                    int yx2 = y2 * w + x2;
                    int yx2c = sc.dsf.canonify(yx2);
                    if (yx2c != yx && !sc.disconnect(yx, yx2c)) {
                        if (sc.tmp[yx] == -1)
                            sc.tmp[yx] = yx2;
                        else if (sc.tmp[yx] != yx2)
                            sc.tmp[yx] = -2;
                    }
                }
            }
        }

        for (int i = 0; i < wh; ++i) {
            if (sc.tmp[i] >= 0) {
                if (sc.dsf.equivalent(i, sc.tmp[i]))
                    continue;

#ifdef SOLVER_DIAGNOSTICS
                std::printf("Connecting %d and %d\n", i, sc.tmp[i]);
#endif
                sc.connect(i, sc.tmp[i]);
                done_something = done_something_overall = true;
                break;
            }
        }

        if (!done_something)
            break;
    }

    int i = 0;
    for (; i < wh; ++i)
        if (sc.size[sc.dsf.canonify(i)] != k)
            break;
    if (i == wh)
        return 2;
    return done_something_overall ? 1 : 0;
}

std::vector<unsigned char> generate(int w, int h, int k, Random rs) {
    int wh = w * h;
    int n = wh / k;
    SolverScratch sc(w, h, k);
    std::vector<unsigned char> grid(static_cast<std::size_t>(wh), 0);
    std::vector<int> permutation(static_cast<std::size_t>(wh), 0);
    std::vector<std::uint8_t> gen_lock(static_cast<std::size_t>(wh), 0);
    int m = 0;

    do {
        std::unique_ptr<DSF, decltype(&dsf_free)> dsf(
            divvy_rectangle(w, h, k, rs.raw()), &dsf_free);

        for (int i = 0, j = 0; i < wh; ++i) {
            if (dsf_canonify(dsf.get(), i) == i) {
                sc.tmp[i] = j;
                permutation[j * k + k - 1] = 0;
                ++j;
            }
        }
        for (int i = 0; i < wh; ++i) {
            int j = sc.tmp[dsf_canonify(dsf.get(), i)];
            int idx = permutation[j * k + k - 1]++;
            permutation[j * k + idx] = i;
        }

        std::fill(gen_lock.begin(), gen_lock.end(), 0);
        sc.init();
        int retries = k * k;

        while (true) {
            for (int i = 0; i < n; ++i) {
                for (int j = 0; j < k; ++j)
                    sc.tmp[j] = j;
                for (int j = 0; j < k; ++j) {
                    int index = permutation[i * k + j];
                    int letter = grid[index];
                    if (gen_lock[index])
                        sc.tmp[letter] = -1;
                }
                int count = 0;
                for (int j = 0; j < k; ++j)
                    if (sc.tmp[j] >= 0)
                        sc.tmp[count++] = sc.tmp[j];
                rs.shuffle(std::span<int>(sc.tmp.data(), static_cast<std::size_t>(count)));
                for (int j = 0; j < k; ++j) {
                    int index = permutation[i * k + j];
                    if (!gen_lock[index])
                        grid[index] = static_cast<unsigned char>(sc.tmp[--count]);
                }
                assert(count == 0);
            }

            m = solver_attempt(sc, grid, &gen_lock);
            if (m == 2 || (m == 0 && retries-- <= 0))
                break;
            if (m == 1)
                retries = k * k;
        }
    } while (m == 0);

    return grid;
}

} // namespace

class SeparateGame final : public Game {
public:
    const char *name() const override { return "Separate"; }
    int preferred_tilesize() const override { return 20; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(5, 5, 5);
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();
        params.w = params.h = params.k = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            params.h = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        }
        if (*p == 'n') {
            ++p;
            params.k = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        }
    }

    std::string encode_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        return std::to_string(p.w) + "x" + std::to_string(p.h) + "n" + std::to_string(p.k);
    }

    const char *validate_params(const GameParams &, bool) const override {
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto grid = generate(p.w, p.h, p.k, rs);
        std::string desc;
        desc.reserve(grid.size());
        for (unsigned char c : grid)
            desc.push_back(static_cast<char>('A' + c));
        return desc;
    }

    const char *validate_desc(const GameParams &, std::string_view) const override {
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &,
                                        std::string_view) const override {
        return std::make_unique<State>();
    }

    MoveResult interpret_move(const GameState &, GameUI *, const GameDrawState &,
                              int, int, int) const override {
        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &, std::string_view) const override {
        return nullptr;
    }

    void compute_size(const GameParams &, int tilesize, const GameUI *, int &x, int &y) const override {
        x = y = 10 * tilesize;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3];
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &) const override {
        return std::make_unique<DrawState>();
    }

    void redraw(Drawing, GameDrawState &, const GameState *, const GameState &,
                int, const GameUI *, float, float) const override {}

    int status(const GameState &) const override { return 0; }

    bool timing_state(const GameState &, GameUI *) const override { return true; }
};

} // namespace puzzles::separate_game

PUZZLES_REGISTER_GAME(separate, puzzles::separate_game::SeparateGame)
