/*
 * abcd.cpp: Implementation for ABCD Puzzles.
 * (C) 2011 Lennard Sprong
 * Created for Simon Tatham's Portable Puzzle Collection
 * See LICENCE for licence details
 *
 * Objective of the game: Place one letter in each square. The numbers indicate
 * the amount of letters in each row and column.
 * Identical letters may not touch each other.
 */

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

namespace puzzles::abcd_game {

#ifdef STANDALONE_SOLVER
bool solver_verbose = false;
#endif

constexpr int kPreferredTileSize = 36;
constexpr float kFlashTime = 0.7f;
constexpr float kFlashFrame = 0.1f;

constexpr char kEmpty = 127;
constexpr char kMultiple = 126;
constexpr int kNoNumber = -1;

enum Colour {
    COL_OUTERBG,
    COL_INNERBG,
    COL_GRID,
    COL_BORDERLETTER,
    COL_TEXT,
    COL_GUESS,
    COL_ERROR,
    COL_PENCIL,
    COL_HIGHLIGHT,
    COL_LOWLIGHT,
    NCOLOURS
};

enum DrawFlags : int {
    FD_CURSOR   = 1,
    FD_PENCIL   = 2,
    FD_ERROR    = 4,
    FD_ERRVERT  = 8,
    FD_ERRHORZ  = 16,
    FD_ERRDIAGA = 32, // topleft-bottomright
    FD_ERRDIAGB = 64, // bottomleft-topright
    FD_ERRMASK  = 124
};

struct Params : Cloneable<Params, GameParams> {
    int w = 5;
    int h = 5;
    int n = 4;
    bool diag = false;       // disallow diagonal adjacent letters
    bool removenums = false; // incomplete clue set

    Params() = default;
    Params(int w_, int h_, int n_, bool diag_, bool removenums_)
        : w(w_), h(h_), n(n_), diag(diag_), removenums(removenums_) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int n = 0;
    bool diag = false;
    Grid2D<char> grid;               // w * h
    std::vector<uint8_t> clues;      // remaining possibilities / pencil marks, w * h * n
    std::vector<int> numbers;        // n * (w + h)
    bool completed = false;
    bool cheated = false;

    int cuboid(int x, int y, int i) const noexcept { return i + x * n + y * n * w; }
    int hor_clue(int y, int i) const noexcept { return i + y * n; }
    int ver_clue(int x, int i) const noexcept { return i + (x + h) * n; }

    std::string format_letters(bool solve) const;
    void place_letter(int x, int y, char l, std::vector<int> *remaining);
    bool solver_runs(std::vector<int> &remaining, bool horizontal, char c);
    bool validate_adjacency(int sx, int sy, int ex, int ey, int dx, int dy) const;
    int validate_clues(bool horizontal) const;
    int validate_puzzle() const;
    void count_clues(std::vector<int> &cluefs, bool horizontal) const;
};

struct UI : GameUI {
    int hx = 0;
    int hy = 0;
    bool hpencil = false;
    bool hshow = false;
    bool hcursor = false;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    bool diag = false;
    int w = 0;
    int h = 0;
    int n = 0;
    Grid2D<char> grid;
    std::vector<int> cluefs;
    std::vector<int> oldcluefs;
    Grid2D<int> gridfs;
    Grid2D<int> oldgridfs;
    std::vector<uint8_t> clues;
    bool initial = false;
    int flash = -1;

    int outer_coord(int c) const noexcept { return c * tilesize + tilesize / 4; }
    int inner_coord(int c) const noexcept { return outer_coord(c + n); }
    int from_coord(int c) const noexcept { return ((c - tilesize / 4) / tilesize) - n; }
    int cuboid(int x, int y, int i) const noexcept { return i + x * n + y * n * w; }
};

namespace {

struct PresetDef {
    int w, h, n;
    bool diag, removenums;
};

constexpr std::array<PresetDef, 7> kPresets = {{
    {4, 4, 4, false, false},
    {4, 4, 4, false, true},
    {5, 5, 4, false, false},
    {5, 5, 4, false, true},
    {6, 6, 4, false, false},
    {7, 7, 3, false, false},
    {7, 7, 4, false, false},
}};

std::unique_ptr<State> blank_state(int w, int h, int n, bool diag) {
    auto st = std::make_unique<State>();
    st->w = w;
    st->h = h;
    st->n = n;
    st->diag = diag;
    st->grid.resize(w, h, kEmpty);
    st->clues.assign(static_cast<std::size_t>(w) * h * n, 1);
    st->numbers.assign(static_cast<std::size_t>(w + h) * n, 0);
    return st;
}

} // namespace

std::string State::format_letters(bool solve) const {
    std::string ret;
    ret.reserve(static_cast<std::size_t>(w * h + (solve ? 1 : 0)));
    if (solve)
        ret.push_back('S');
    for (int i = 0; i < w * h; ++i)
        ret.push_back(grid[i] != kEmpty ? static_cast<char>('A' + grid[i]) : '.');
    return ret;
}

void State::place_letter(int x, int y, char l, std::vector<int> *remaining) {
    grid(x, y) = l;

    for (int i = 0; i < n; ++i) {
        if (i != l)
            clues[cuboid(x, y, i)] = 0;
    }

    if (diag && x > 0 && y > 0)           clues[cuboid(x - 1, y - 1, l)] = 0;
    if (diag && x < w - 1 && y > 0)       clues[cuboid(x + 1, y - 1, l)] = 0;
    if (diag && x > 0 && y < h - 1)       clues[cuboid(x - 1, y + 1, l)] = 0;
    if (diag && x < w - 1 && y < h - 1)   clues[cuboid(x + 1, y + 1, l)] = 0;
    if (x > 0)        clues[cuboid(x - 1, y, l)] = 0;
    if (x < w - 1)    clues[cuboid(x + 1, y, l)] = 0;
    if (y > 0)        clues[cuboid(x, y - 1, l)] = 0;
    if (y < h - 1)    clues[cuboid(x, y + 1, l)] = 0;

    if (remaining) {
        int hc = hor_clue(y, l);
        int vc = ver_clue(x, l);
        if ((*remaining)[hc] != kNoNumber) (*remaining)[hc]--;
        if ((*remaining)[vc] != kNoNumber) (*remaining)[vc]--;
    }
}

bool State::solver_runs(std::vector<int> &remaining, bool horizontal, char c) {
    int amx = horizontal ? h : w;
    int bmx = horizontal ? w : h;
    std::vector<int> rslen(static_cast<std::size_t>(bmx + 1), 0);
    std::vector<int> rspos(static_cast<std::size_t>(bmx + 1), 0);
    bool action = false;

    for (int a = 0; a < amx; ++a) {
        int x = horizontal ? 0 : a;
        int y = horizontal ? a : 0;

        int req = horizontal ? remaining[hor_clue(y, c)] : remaining[ver_clue(x, c)];
        if (req == kNoNumber || req == 0)
            continue;

        int point = 0;
        std::fill(rslen.begin(), rslen.end(), 0);
        std::fill(rspos.begin(), rspos.end(), 0);

        for (int b = 0; b < bmx; ++b) {
            if (horizontal) x = b; else y = b;
            if (clues[cuboid(x, y, c)] && grid(x, y) == kEmpty) {
                if (rslen[point] == 0)
                    rspos[point] = b;
                rslen[point]++;
            } else if (rslen[point] != 0) {
                point++;
            }
        }
        if (rslen[point] != 0)
            point++;

        int maxletters = 0;
        for (int i = 0; i < point; ++i)
            maxletters += (rslen[i] / 2) + (rslen[i] & 1);

        if (maxletters == req) {
            for (int i = 0; i < point; ++i) {
                if (rslen[i] & 1) {
                    action = true;
                    for (int b = rspos[i]; b < rspos[i] + rslen[i]; b += 2) {
                        int px = horizontal ? b : a;
                        int py = horizontal ? a : b;
#ifdef STANDALONE_SOLVER
                        if (solver_verbose)
                            std::printf("Solver: Run on %s %i confirms %c at %i,%i\n",
                                        horizontal ? "Row" : "Column",
                                        a, 'A' + c, px + 1, py + 1);
#endif
                        place_letter(px, py, c, &remaining);
                    }
                }
            }
        }
    }

    return action;
}

bool State::validate_adjacency(int sx, int sy, int ex, int ey, int dx, int dy) const {
    for (int x = sx; x < ex; ++x)
        for (int y = sy; y < ey; ++y)
            if (grid(x, y) != kEmpty && grid(x, y) == grid(x + dx, y + dy))
                return false;
    return true;
}

int State::validate_clues(bool horizontal) const {
    int amx = horizontal ? h : w;
    int bmx = horizontal ? w : h;
    int error = 0;

    for (int a = 0; a < amx; ++a) {
        for (int i = 0; i < n; ++i) {
            int pos = horizontal ? hor_clue(a, i) : ver_clue(a, i);
            int clue = numbers[pos];
            if (clue == kNoNumber)
                continue;

            int found = 0;
            for (int b = 0; b < bmx; ++b) {
                int x = horizontal ? b : a;
                int y = horizontal ? a : b;
                if (grid(x, y) == i)
                    found++;
            }

            if (found < clue)
                error = (error == 0 ? 1 : error);
            else if (found > clue)
                error = -1;
        }
    }
    return error;
}

int State::validate_puzzle() const {
    int invalid = validate_clues(true);
    if (invalid == -1) return -1;

    int invalid2 = validate_clues(false);
    if (invalid2 == -1) return -1;
    if (invalid == 0) invalid = invalid2;

    if (!validate_adjacency(0, 0, w - 1, h, 1, 0)) return -1;
    if (!validate_adjacency(0, 0, w, h - 1, 0, 1)) return -1;
    if (diag && !validate_adjacency(0, 0, w - 1, h - 1, 1, 1)) return -1;
    if (diag && !validate_adjacency(0, 1, w - 1, h, 1, -1)) return -1;

    if (invalid == 1) return 1;

    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (grid(x, y) == kEmpty)
                return 1;

    return 0;
}

namespace {

int solve_board(const std::vector<int> &numbers, State &st) {
    st.numbers = numbers;
    std::vector<int> remaining = st.numbers;
    bool busy = true;
    int error = 0;

    while (busy && error == 0) {
        busy = false;

        for (char c = 0; c < st.n; ++c) {
            for (int y = 0; y < st.h; ++y) {
                if (remaining[st.hor_clue(y, c)] == 0) {
#ifdef STANDALONE_SOLVER
                    if (solver_verbose)
                        std::printf("Solver: %c satisfied for Row %i \n", 'A' + c, y + 1);
#endif
                    busy = true;
                    remaining[st.hor_clue(y, c)] = kNoNumber;
                    for (int x = 0; x < st.w; ++x)
                        st.clues[st.cuboid(x, y, c)] = 0;
                }
            }

            for (int x = 0; x < st.w; ++x) {
                if (remaining[st.ver_clue(x, c)] == 0) {
#ifdef STANDALONE_SOLVER
                    if (solver_verbose)
                        std::printf("Solver: %c satisfied for Column %i \n", 'A' + c, x + 1);
#endif
                    busy = true;
                    remaining[st.ver_clue(x, c)] = kNoNumber;
                    for (int y = 0; y < st.h; ++y)
                        st.clues[st.cuboid(x, y, c)] = 0;
                }
            }
        }

        for (int y = 0; y < st.h; ++y) {
            for (int x = 0; x < st.w; ++x) {
                if (st.grid(x, y) != kEmpty)
                    continue;

                char let = kEmpty;
                for (char c = 0; c < st.n; ++c) {
                    if (st.clues[st.cuboid(x, y, c)])
                        let = (let == kEmpty ? c : kMultiple);
                }

                if (let == kEmpty) {
                    error = -1;
                } else if (let != kMultiple) {
#ifdef STANDALONE_SOLVER
                    if (solver_verbose)
                        std::printf("Solver: Single possibility %c on %i,%i\n", 'A' + let, x + 1, y + 1);
#endif
                    busy = true;
                    st.place_letter(x, y, let, &remaining);
                }
            }
        }

        if (busy)
            continue;

        for (char c = 0; c < st.n; ++c) {
            if (st.solver_runs(remaining, true, c)) busy = true;
            if (st.solver_runs(remaining, false, c)) busy = true;
        }
    }

#ifdef STANDALONE_SOLVER
    if (solver_verbose) {
        std::string debug = st.format_letters(false);
        std::printf("Solver letters: %s \n", debug.c_str());
    }
#endif

    if (error == 0)
        error = st.validate_puzzle();

#ifdef STANDALONE_SOLVER
    if (solver_verbose) {
        std::printf("Solver result: %s \n\n",
                    error == 0 ? "Success" : error == 1 ? "No solution found" : "Error");
    }
#endif

    return error;
}

void draw_borderletters(Drawing dr, const DrawState &ds, int n, int color) {
    char buf[2] = {0, '\0'};
    int ts = ds.tilesize;
    for (int i = 0; i < n; ++i) {
        buf[0] = static_cast<char>('A' + i);
        dr.text(ds.outer_coord(i) + ts / 2, ds.outer_coord(n - 1) + ts / 2,
                FONT_VARIABLE, ts / 2, ALIGN_HCENTRE | ALIGN_VCENTRE, color, buf);
        if (i == n - 1) continue;
        dr.text(ds.outer_coord(n - 1) + ts / 2, ds.outer_coord(i) + ts / 2,
                FONT_VARIABLE, ts / 2, ALIGN_HCENTRE | ALIGN_VCENTRE, color, buf);
    }
}

} // namespace

void State::count_clues(std::vector<int> &cluefs, bool horizontal) const {
    int amx = horizontal ? h : w;
    int bmx = horizontal ? w : h;

    for (int a = 0; a < amx; ++a) {
        for (int i = 0; i < n; ++i) {
            int pos = horizontal ? hor_clue(a, i) : ver_clue(a, i);
            int clue = numbers[pos];
            if (clue == kNoNumber) continue;

            int found = 0, empty = 0;
            for (int b = 0; b < bmx; ++b) {
                char cell = horizontal ? grid(b, a) : grid(a, b);
                if (cell == i) found++;
                else if (cell == kEmpty) empty++;
            }

            if (found > clue || found + empty < clue)
                cluefs[pos] |= FD_ERROR;
            else
                cluefs[pos] &= ~FD_ERROR;
        }
    }
}

namespace {

void draw_clues(Drawing dr, DrawState &ds, const State &st, int print_color, bool horizontal) {
    int amx = horizontal ? st.h : st.w;
    int ts = ds.tilesize;

    for (int a = 0; a < amx; ++a) {
        for (int i = 0; i < st.n; ++i) {
            int pos = horizontal ? st.hor_clue(a, i) : st.ver_clue(a, i);
            int clue = st.numbers[pos];

            int oo = ds.outer_coord(i);
            int oi = ds.inner_coord(a);
            int ox = horizontal ? oo : oi;
            int oy = horizontal ? oi : oo;

            if (print_color == -1 && ds.cluefs[pos] != ds.oldcluefs[pos]) {
                if (clue != kNoNumber) {
                    dr.rect(ox, oy, ts - 1, ts - 1, COL_OUTERBG);
                    dr.text(ox + ts / 2, oy + ts / 2,
                            FONT_VARIABLE, ts / 2, ALIGN_HCENTRE | ALIGN_VCENTRE,
                            (ds.cluefs[pos] & FD_ERROR) ? COL_ERROR : COL_TEXT,
                            std::to_string(clue));
                }
                dr.update(ox, oy, ts - 1, ts - 1);
                ds.oldcluefs[pos] = ds.cluefs[pos];
            } else if (print_color != -1 && clue != kNoNumber) {
                dr.text(ox + ts / 2, oy + ts / 2,
                        FONT_VARIABLE, ts / 2, ALIGN_HCENTRE | ALIGN_VCENTRE,
                        print_color, std::to_string(clue));
            }
        }
    }
}

void draw_pencil(Drawing dr, const DrawState &ds, const State &st, int x, int y) {
    int ox = ds.inner_coord(x), oy = ds.inner_coord(y);
    int ts = ds.tilesize;
    int nhints = 0;
    for (int i = 0; i < st.n; ++i) {
        if (st.clues[st.cuboid(x, y, i)]) nhints++;
    }

    int hw = 1;
    while (hw * hw < nhints) ++hw;
    if (hw < 3) hw = 3;
    int hh = (nhints + hw - 1) / hw;
    if (hh < 2) hh = 2;
    int hmax = std::max(hw, hh);
    int fontsz = ts / (hmax * (11 - hmax) / 8);

    char str[2] = {0, '\0'};
    int j = 0;
    for (int i = 0; i < st.n; ++i) {
        if (st.clues[st.cuboid(x, y, i)]) {
            int hx = j % hw, hy = j / hw;
            str[0] = static_cast<char>('A' + i);
            dr.text(ox + (4 * hx + 3) * ts / (4 * hw + 2),
                    oy + (4 * hy + 3) * ts / (4 * hh + 2),
                    FONT_VARIABLE, fontsz,
                    ALIGN_VCENTRE | ALIGN_HCENTRE, COL_PENCIL, str);
            ++j;
        }
    }
}

void set_errors_adjacent(DrawState &ds, const State &st,
                         int sx, int sy, int ex, int ey, int dx, int dy, int flag) {
    for (int y = 0; y < st.h; ++y)
        for (int x = 0; x < st.w; ++x)
            ds.gridfs(x, y) &= ~flag;

    for (int x = sx; x < ex; ++x) {
        for (int y = sy; y < ey; ++y) {
            int px = x + dx, py = y + dy;
            if (st.grid(x, y) != kEmpty && st.grid(x, y) == st.grid(px, py)) {
                ds.gridfs(x, y) |= flag;
                ds.gridfs(px, py) |= flag;
            }
        }
    }
}

} // namespace

class AbcdGame final : public Game {
public:
    const char *name() const override { return "ABCD"; }
    const char *winhelp_topic() const override { return "games.abcd"; }
    const char *htmlhelp_topic() const override { return "abcd"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool has_request_keys() const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    bool wants_statusbar() const override { return false; }
    bool is_timed() const override { return false; }
    bool timing_state(const GameState &, GameUI *) const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON | REQUIRE_NUMPAD; }

    std::unique_ptr<GameParams> default_params() const override {
        const auto &p = kPresets[2];
        return std::make_unique<Params>(p.w, p.h, p.n, p.diag, p.removenums);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &pr : kPresets) {
            std::string title = std::to_string(pr.w) + "x" + std::to_string(pr.h) +
                                ", " + std::to_string(pr.n) + " letters " +
                                (pr.diag ? "No diagonals" : pr.removenums ? "Hard" : "Easy");
            out.push_back({std::move(title),
                           std::make_unique<Params>(pr.w, pr.h, pr.n, pr.diag, pr.removenums)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string buf(sv);
        const char *s = buf.c_str();

        ret.w = ret.h = std::atoi(s);
        while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;

        if (*s == 'x') {
            ++s;
            ret.h = std::atoi(s);
        }
        while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;

        if (*s == 'n') {
            ++s;
            ret.n = std::atoi(s);
        }
        while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;

        ret.diag = false;
        if (*s == 'D') {
            ret.diag = true;
            ++s;
        }
        ret.removenums = false;
        if (*s == 'R') {
            ret.removenums = true;
            ++s;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string out = std::to_string(p.w) + "x" + std::to_string(p.h) + "n" + std::to_string(p.n);
        if (p.diag) out.push_back('D');
        if (full && p.removenums) out.push_back('R');
        return out;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::integer("Letters", p.n),
            ConfigField::boolean("Remove clues", p.removenums),
            ConfigField::boolean("Allow diagonal touching", !p.diag),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            std::atoi(cfg[2].sval.c_str()),
            !cfg[4].bval,
            cfg[3].bval);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 2) return "Width must be at least 2";
        if (p.h < 2) return "Height must be at least 2";
        if (p.n < 3 && !p.diag) return "Letters must be at least 3";
        if (p.n < 5 && p.diag) return "Letters for Diagonal mode must be at least 5";
        if (p.n > 9) return "Letters must be no more than 9";
        return nullptr;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h, n = p.n, l = w + h;
        std::string dstr(desc);
        const char *s = dstr.c_str();
        int i = 0;

        while (*s) {
            if (std::isdigit(static_cast<unsigned char>(*s))) {
                int num = std::atoi(s);
                while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
                if ((i < h * n && num > 1 + (w / 2)) || (i >= h * n && num > 1 + (h / 2)))
                    return "Description contains invalid number clue.";
                ++i;
            } else if (*s == '-') {
                ++i;
                ++s;
            } else if (*s == ',') {
                ++s;
            } else {
                return "Invalid character in description.";
            }
        }

        if (i < l * n) return "Description contains not enough clues.";
        if (i > l * n) return "Description contains too many clues.";
        return nullptr;
    }

    std::vector<KeyLabel> request_keys(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::vector<KeyLabel> keys;
        keys.reserve(static_cast<std::size_t>(p.n + 1));
        for (int i = 0; i < p.n; ++i)
            keys.push_back({std::nullopt, 'A' + i});
        keys.push_back({std::nullopt, '\b'});
        return keys;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto st = blank_state(p.w, p.h, p.n, p.diag);
        std::fill(st->clues.begin(), st->clues.end(), 0);

        std::string dstr(desc);
        const char *s = dstr.c_str();
        int i = 0;
        while (*s) {
            if (std::isdigit(static_cast<unsigned char>(*s))) {
                st->numbers[i++] = std::atoi(s);
                while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
            } else if (*s == '-') {
                st->numbers[i++] = kNoNumber;
                ++s;
            } else {
                ++s;
            }
        }
        return st;
    }

    bool can_format_as_text_now(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return p.w < 19 && p.h < 19;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.w, h = st.h, n = st.n;
        int rw = (w + n) * 2 + 1;
        int rh = h + n + 2;
        std::string ret(static_cast<std::size_t>(rw * rh), ' ');

        for (int i = 0; i < rh; ++i)
            ret[rw * (i + 1) - 1] = '\n';

        for (int i = 0; i < n; ++i) {
            ret[rw * (n - 1) + i * 2] = static_cast<char>('A' + i);
            ret[rw * i + (n - 1) * 2] = static_cast<char>('A' + i);
        }

        for (int i = 0; i < w; ++i)
            for (int j = 0; j < n; ++j)
                if (st.numbers[st.ver_clue(i, j)] != kNoNumber)
                    ret[rw * j + n * 2 + i * 2] = static_cast<char>('0' + st.numbers[st.ver_clue(i, j)]);

        for (int i = 0; i < h; ++i)
            for (int j = 0; j < n; ++j)
                if (st.numbers[st.hor_clue(i, j)] != kNoNumber)
                    ret[rw * (i + n + 1) + j * 2] = static_cast<char>('0' + st.numbers[st.hor_clue(i, j)]);

        char corner = st.diag ? '*' : '+';
        ret[rw * n + n * 2 - 1] = corner;
        ret[rw * (n + 1) - 2] = corner;
        ret[rw * (n + h + 1) + n * 2 - 1] = corner;
        ret[rw * (n + h + 2) - 2] = corner;

        for (int i = 0; i < w * 2 - 1; ++i) {
            ret[rw * n + n * 2 + i] = '-';
            ret[rw * (n + h + 1) + n * 2 + i] = '-';
        }

        for (int i = 0; i < h; ++i) {
            ret[rw * (n + i + 1) + n * 2 - 1] = '|';
            ret[rw * (n + i + 2) - 2] = '|';
        }

        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                char c = st.grid(x, y);
                ret[rw * (n + y + 1) + (n + x) * 2] = (c != kEmpty ? static_cast<char>('A' + c) : '.');
            }

        return ret;
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *aux, const char **error) const override {
        if (aux)
            return std::string(aux);

        const auto &st = static_cast<const State &>(gs);
        auto solved = blank_state(st.w, st.h, st.n, st.diag);
        int err = solve_board(st.numbers, *solved);
        if (err == -1) {
            *error = "No solution exists for this puzzle.";
            return std::nullopt;
        }
        if (err == 1) {
            *error = "Solver could not find a unique solution.";
            return std::nullopt;
        }
        return solved->format_letters(true);
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h, n = p.n, l = w + h;
        bool diag = p.diag;
        int attempts = 0;
        std::unique_ptr<State> st;
        std::array<char, 9> letters{};

        while (true) {
            ++attempts;
            st = blank_state(w, h, n, diag);

            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    int count = 0;
                    for (int i = 0; i < n; ++i) {
                        if (st->clues[st->cuboid(x, y, i)])
                            letters[count++] = static_cast<char>(i);
                    }
                    assert(count > 0);
                    int rl = static_cast<int>(rs.upto(static_cast<unsigned long>(count)));
                    st->place_letter(x, y, letters[rl], nullptr);
                }
            }

#ifdef STANDALONE_SOLVER
            if (solver_verbose) {
                std::string debug = st->format_letters(false);
                std::printf("Letters: %s\n", debug.c_str());
            }
#endif

            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    char let = st->grid(x, y);
                    st->numbers[st->hor_clue(y, let)]++;
                    st->numbers[st->ver_clue(x, let)]++;
                }
            }

            auto solved = blank_state(w, h, n, diag);
            if (solve_board(st->numbers, *solved) == 0)
                break;
        }

#ifdef STANDALONE_SOLVER
        std::printf("Valid puzzle generated after %i attempt(s) \n", attempts);
#else
        (void)attempts;
#endif

        if (p.removenums) {
            std::vector<int> indices(static_cast<std::size_t>(l * n));
            std::iota(indices.begin(), indices.end(), 0);
            rs.shuffle(std::span<int>(indices));

            for (int idx : indices) {
                int clue = st->numbers[idx];
                st->numbers[idx] = kNoNumber;

                auto solved = blank_state(w, h, n, diag);
                if (solve_board(st->numbers, *solved) != 0)
                    st->numbers[idx] = clue;
            }
        }

        std::string ret;
        for (int i = 0; i < l * n; ++i) {
            if (st->numbers[i] != kNoNumber)
                ret += std::to_string(st->numbers[i]);
            else
                ret.push_back('-');
            ret.push_back(',');
        }

        aux = st->format_letters(true);

#ifdef STANDALONE_SOLVER
        std::printf("%s", text_format(*st).c_str());
#endif

        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        return std::make_unique<UI>();
    }

    void changed_state(GameUI &gui, const GameState &old_gs, const GameState &new_gs) const override {
        auto &ui = static_cast<UI &>(gui);
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);

        if (ui.hshow && ui.hpencil && !ui.hcursor && newst.grid(ui.hx, ui.hy) != kEmpty)
            ui.hshow = false;

        if (!oldst.completed && newst.completed)
            ui.hshow = false;
    }

    const char *current_key_label(const GameUI &gui, const GameState &, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        if (ui.hshow && button == CURSOR_SELECT)
            return ui.hpencil ? "Ink" : "Pencil";
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui, const GameDrawState &gds,
                              int ox, int oy, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int w = st.w, h = st.h, n = st.n;

        int gx = ds.from_coord(ox);
        int gy = ds.from_coord(oy);
        int hx = ui.hx, hy = ui.hy;

        button = STRIP_BUTTON_MODIFIERS(button);

        if (gx >= 0 && gx < w && gy >= 0 && gy < h) {
            if (button == LEFT_BUTTON) {
                if (hx != gx || hy != gy) {
                    ui.hx = gx;
                    ui.hy = gy;
                    ui.hpencil = false;
                    ui.hshow = true;
                } else if (!ui.hshow) {
                    ui.hpencil = false;
                    ui.hshow = true;
                } else if (!ui.hpencil && st.grid(gx, gy) == kEmpty) {
                    ui.hpencil = true;
                } else {
                    ui.hshow = false;
                }
                ui.hcursor = false;
                return MoveResult::ui_update();
            }
            if (button == RIGHT_BUTTON) {
                if (!ui.hshow || !ui.hpencil || hx != gx || hy != gy) {
                    ui.hx = gx;
                    ui.hy = gy;
                    ui.hpencil = true;
                    ui.hshow = true;
                } else {
                    ui.hshow = false;
                }
                if (st.grid(gx, gy) != kEmpty)
                    ui.hshow = false;
                ui.hcursor = false;
                return MoveResult::ui_update();
            }
        }

        if (IS_CURSOR_MOVE(button)) {
            move_cursor(button, &ui.hx, &ui.hy, w, h, false, nullptr);
            ui.hshow = ui.hcursor = true;
            return MoveResult::ui_update();
        }

        if (ui.hshow && button == CURSOR_SELECT) {
            ui.hpencil = !ui.hpencil;
            ui.hcursor = true;
            return MoveResult::ui_update();
        }

        if (ui.hshow &&
            ((button >= 'a' && button <= 'i' && button - 'a' < n) ||
             (button >= 'A' && button <= 'I' && button - 'A' < n) ||
             (button >= '1' && button <= '9' && button - '1' < n) ||
             button == CURSOR_SELECT2 || button == '\b' || button == '0')) {
            char c = kEmpty;
            if (button >= 'a' && button <= 'i') c = static_cast<char>(button - 'a');
            else if (button >= 'A' && button <= 'I') c = static_cast<char>(button - 'A');
            else if (button >= '1' && button <= '9') c = static_cast<char>(button - '1');

            if (ui.hpencil && st.grid(hx, hy) != kEmpty)
                return MoveResult::no_effect();

            std::string m;
            m.push_back(ui.hpencil ? 'P' : 'R');
            m += std::to_string(hx) + "," + std::to_string(hy) + ",";
            m.push_back(c != kEmpty ? static_cast<char>('A' + c) : '-');

            if (!ui.hcursor && !ui.hpencil)
                ui.hshow = false;
            return MoveResult::move(std::move(m));
        }

        if (button == 'M' || button == 'm') {
            bool found = false;
            for (int y = 0; y < h && !found; ++y)
                for (int x = 0; x < w && !found; ++x) {
                    if (st.grid(x, y) != kEmpty) continue;
                    for (int z = 0; z < n; ++z)
                        if (!st.clues[st.cuboid(x, y, z)]) {
                            found = true;
                            break;
                        }
                }
            if (found)
                return MoveResult::move("M");
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &st = static_cast<const State &>(gs);
        if (move.empty())
            return nullptr;

        int w = st.w, h = st.h, n = st.n;

        if (move[0] == 'S') {
            auto ret = std::make_unique<State>(st);
            if (static_cast<int>(move.size()) - 1 < w * h)
                return nullptr;
            for (int i = 0; i < w * h; ++i) {
                char ch = move[1 + i];
                if (ch < 'A' || ch - 'A' >= n)
                    return nullptr;
                ret->grid[i] = static_cast<char>(ch - 'A');
            }
            ret->completed = ret->cheated = true;
            return ret;
        }

        int x = 0, y = 0;
        char c = 0;
        std::string mstr(move);
        if ((mstr[0] == 'P' || mstr[0] == 'R') &&
            std::sscanf(mstr.c_str() + 1, "%d,%d,%c", &x, &y, &c) == 3 &&
            x >= 0 && x < w && y >= 0 && y < h &&
            (c == '-' || (c >= 'A' && c - 'A' < n))) {
            auto ret = std::make_unique<State>(st);
            if (c == '-') {
                ret->grid(x, y) = kEmpty;
                for (int i = 0; i < n; ++i)
                    ret->clues[ret->cuboid(x, y, i)] = 0;
                return ret;
            }
            char i = static_cast<char>(c - 'A');
            if (mstr[0] == 'P')
                ret->clues[ret->cuboid(x, y, i)] = !ret->clues[ret->cuboid(x, y, i)];
            else
                ret->grid(x, y) = i;

            if (!ret->completed && ret->validate_puzzle() == 0)
                ret->completed = true;
            return ret;
        }

        if (move[0] == 'M') {
            auto ret = std::make_unique<State>(st);
            std::fill(ret->clues.begin(), ret->clues.end(), 1);
            return ret;
        }

        return nullptr;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.hshow) {
            *x = ds.inner_coord(ui.hx);
            *y = ds.inner_coord(ui.hy);
            *w = *h = ds.tilesize;
        }
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        x = (p.w + p.n) * tilesize + (tilesize * 3 / 4);
        y = (p.h + p.n) * tilesize + (tilesize * 3 / 4);
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        ds.tilesize = tilesize;
        ds.initial = false;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_INNERBG, COL_HIGHLIGHT, COL_LOWLIGHT);
        float outer[3] = {0.0f, 0.0f, 0.0f};
        frontend_default_colour(fe, outer);
        ret[COL_OUTERBG] = {outer[0], outer[1], outer[2]};

        ret[COL_TEXT] = {0.0f, 0.0f, 0.0f};
        ret[COL_GRID] = {0.5f, 0.5f, 0.5f};

        ret[COL_BORDERLETTER] = {0.0f, 0.0f, 0.6f * ret[COL_OUTERBG].g};
        ret[COL_GUESS] = {0.0f, 0.6f * ret[COL_INNERBG].g, 0.0f};
        ret[COL_ERROR] = {1.0f, 0.0f, 0.0f};
        ret[COL_PENCIL] = {0.5f * ret[COL_INNERBG].r, 0.5f * ret[COL_INNERBG].g, ret[COL_INNERBG].b};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->diag = st.diag;
        ds->w = st.w;
        ds->h = st.h;
        ds->n = st.n;
        int l = st.w + st.h;
        ds->cluefs.assign(static_cast<std::size_t>(l * st.n), 0);
        ds->oldcluefs.assign(static_cast<std::size_t>(l * st.n), -1);
        ds->gridfs.resize(st.w, st.h, 0);
        ds->oldgridfs.resize(st.w, st.h, -1);
        ds->grid.resize(st.w, st.h, static_cast<char>(-1));
        ds->clues.assign(static_cast<std::size_t>(st.w) * st.h * st.n, 0);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds, const GameState *, const GameState &gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = st.w, h = st.h, n = st.n;
        int ts = ds.tilesize;

        if (!ds.initial) {
            int rx = (w + n) * ts + (ts * 3 / 4);
            int ry = (h + n) * ts + (ts * 3 / 4);
            dr.rect(0, 0, rx, ry, COL_OUTERBG);
            draw_borderletters(dr, ds, n, COL_BORDERLETTER);
            dr.update(0, 0, rx, ry);
            ds.initial = true;
        }

        int flash = -1;
        if (flashtime > 0.0f)
            flash = static_cast<int>(flashtime / kFlashFrame) % 3;

        st.count_clues(ds.cluefs, true);
        st.count_clues(ds.cluefs, false);
        draw_clues(dr, ds, st, -1, true);
        draw_clues(dr, ds, st, -1, false);

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                ds.gridfs(x, y) &= ~(FD_CURSOR | FD_PENCIL);
                if (ui.hy == y && ui.hx == x && ui.hshow)
                    ds.gridfs(x, y) |= ui.hpencil ? FD_PENCIL : FD_CURSOR;
            }
        }

        set_errors_adjacent(ds, st, 0, 0, w - 1, h, 1, 0, FD_ERRHORZ);
        set_errors_adjacent(ds, st, 0, 0, w, h - 1, 0, 1, FD_ERRVERT);
        if (st.diag) {
            set_errors_adjacent(ds, st, 0, 0, w - 1, h - 1, 1, 1, FD_ERRDIAGA);
            set_errors_adjacent(ds, st, 0, 1, w - 1, h, 1, -1, FD_ERRDIAGB);
        }

        char buf[2] = {0, '\0'};
        for (int x = 0; x < w; ++x) {
            for (int y = 0; y < h; ++y) {
                int fs = ds.gridfs(x, y);
                bool dirty = (flash != ds.flash || fs != ds.oldgridfs(x, y) ||
                              st.grid(x, y) != ds.grid(x, y));
                for (int i = 0; i < n && !dirty; ++i) {
                    if (st.clues[st.cuboid(x, y, i)] != ds.clues[ds.cuboid(x, y, i)])
                        dirty = true;
                }
                if (!dirty)
                    continue;

                int tx = ds.inner_coord(x);
                int ty = ds.inner_coord(y);

                int bgcol = (flashtime > 0.0f && (x + y) % 3 == flash)     ? COL_HIGHLIGHT :
                            (flashtime > 0.0f && (x + y + 2) % 3 == flash) ? COL_LOWLIGHT :
                            (flashtime == 0.0f && (fs & FD_CURSOR))        ? COL_HIGHLIGHT :
                                                                             COL_INNERBG;

                dr.rect(tx + 1, ty, ts - 1, ts - 1, bgcol);

                if (flashtime == 0.0f && (fs & FD_PENCIL)) {
                    std::array<int, 6> pcoords = {
                        tx, ty,
                        tx + ts / 2, ty,
                        tx, ty + ts / 2
                    };
                    dr.polygon(pcoords, COL_HIGHLIGHT, COL_HIGHLIGHT);
                }

                if (st.grid(x, y) != kEmpty) {
                    buf[0] = static_cast<char>('A' + st.grid(x, y));
                    dr.text(tx + ts / 2, ty + ts / 2,
                            FONT_VARIABLE, ts / 2, ALIGN_HCENTRE | ALIGN_VCENTRE,
                            (fs & FD_ERRMASK) ? COL_ERROR : COL_GUESS, buf);
                } else {
                    draw_pencil(dr, ds, st, x, y);
                }

                std::array<int, 8> bcoords = {
                    tx, ty - 1,
                    tx + ts, ty - 1,
                    tx + ts, ty + ts - 1,
                    tx, ty + ts - 1
                };
                dr.polygon(bcoords, -1, COL_GRID);

                if (ds.diag && x > 0 && y > 0)
                    dr.line(tx, ty - 1, tx + ts / 6, ty + ts / 6 - 1, COL_GRID);
                if (ds.diag && x < w - 1 && y > 0)
                    dr.line(tx + ts, ty - 1, tx + ts - ts / 6, ty + ts / 6 - 1, COL_GRID);
                if (ds.diag && x > 0 && y < h - 1)
                    dr.line(tx, ty + ts - 1, tx + ts / 6, ty + ts - ts / 6 - 1, COL_GRID);
                if (ds.diag && x < w - 1 && y < h - 1)
                    dr.line(tx + ts, ty + ts - 1, tx + ts - ts / 6, ty + ts - ts / 6 - 1, COL_GRID);

                dr.update(tx, ty, ts, ts);
                ds.oldgridfs(x, y) = fs;
                ds.grid(x, y) = st.grid(x, y);
                for (int i = 0; i < n; ++i)
                    ds.clues[ds.cuboid(x, y, i)] = st.clues[st.cuboid(x, y, i)];
            }
        }

        ds.flash = flash;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs, int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed && !oldst.cheated && !newst.cheated)
            return kFlashTime;
        return 0.0f;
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
        int ink = dr.print_mono_colour( 0);
        int w = st.w, h = st.h, n = st.n;

        DrawState ds;
        ds.diag = st.diag;
        ds.w = w;
        ds.h = h;
        ds.n = n;
        ds.tilesize = tilesize;

        draw_borderletters(dr, ds, n, ink);
        draw_clues(dr, ds, st, ink, true);
        draw_clues(dr, ds, st, ink, false);

        char buf[2] = {0, '\0'};
        for (int x = 0; x < w; ++x) {
            for (int y = 0; y < h; ++y) {
                int tx = ds.inner_coord(x);
                int ty = ds.inner_coord(y);

                if (st.grid(x, y) != kEmpty) {
                    buf[0] = static_cast<char>('A' + st.grid(x, y));
                    dr.text(tx + tilesize / 2, ty + tilesize / 2,
                            FONT_VARIABLE, tilesize / 2, ALIGN_HCENTRE | ALIGN_VCENTRE, ink, buf);
                }

                std::array<int, 8> bcoords = {
                    tx, ty - 1,
                    tx + tilesize, ty - 1,
                    tx + tilesize, ty + tilesize - 1,
                    tx, ty + tilesize - 1
                };
                dr.polygon(bcoords, -1, ink);

                if (ds.diag && x > 0 && y > 0) {
                    dr.line(tx - tilesize / 6, ty - tilesize / 6 - 1,
                            tx + tilesize / 6, ty + tilesize / 6 - 1, ink);
                    dr.line(tx - tilesize / 6, ty + tilesize / 6 - 1,
                            tx + tilesize / 6, ty - tilesize / 6 - 1, ink);
                }
            }
        }
    }
};

} // namespace puzzles::abcd_game

PUZZLES_REGISTER_GAME(abcd, puzzles::abcd_game::AbcdGame)

#ifdef STANDALONE_SOLVER

namespace {
const char *g_quis = nullptr;

[[noreturn]] void usage_exit(const char *msg) {
    if (msg)
        std::fprintf(stderr, "%s: %s\n", g_quis, msg);
    std::fprintf(stderr, "Usage: %s [-v] [--seed SEED] <params> | [game_id [game_id ...]]\n", g_quis);
    std::exit(1);
}
} // namespace

int main(int argc, char *argv[]) {
    using namespace puzzles::abcd_game;
    AbcdGame game;
    std::time_t seed = std::time(nullptr);
    std::unique_ptr<puzzles::GameParams> params;
    char *id = nullptr;
    char *desc = nullptr;

    g_quis = argv[0];

    while (--argc > 0) {
        char *p = *++argv;
        if (std::string_view(p) == "--seed") {
            if (argc == 0)
                usage_exit("--seed needs an argument");
            seed = static_cast<std::time_t>(std::atoi(*++argv));
            --argc;
        } else if (std::string_view(p) == "-v") {
            solver_verbose = true;
        } else if (*p == '-') {
            usage_exit("unrecognised option");
        } else {
            id = p;
        }
    }

    if (id) {
        desc = std::strchr(id, ':');
        if (desc) *desc++ = '\0';

        params = game.default_params();
        game.decode_params(*params, id);
        if (const char *err = game.validate_params(*params, true)) {
            std::fprintf(stderr, "Parameters are invalid\n");
            std::fprintf(stderr, "%s: %s", argv[0], err);
            std::exit(1);
        }
    }

    if (!desc) {
        puzzles::RandomState rs(reinterpret_cast<const char *>(&seed), sizeof(std::time_t));
        if (!params) params = game.default_params();
        std::optional<std::string> aux;
        std::printf("Generating puzzle with parameters %s\n",
                    game.encode_params(*params, true).c_str());
        std::string desc_gen = game.new_desc(*params, puzzles::Random(rs), aux, false);
        std::printf("Game ID: %s", desc_gen.c_str());
    } else {
        if (const char *err = game.validate_desc(*params, desc)) {
            std::fprintf(stderr, "Description is invalid\n");
            std::fprintf(stderr, "%s", err);
            std::exit(1);
        }

        auto input_gs = game.new_game(nullptr, *params, desc);
        const auto &input = static_cast<const State &>(*input_gs);
        const auto &p = static_cast<const Params &>(*params);

        auto solved = blank_state(p.w, p.h, p.n, p.diag);
        int errcode = solve_board(input.numbers, *solved);
        if (errcode == 0)
            std::printf("%s", game.text_format(*solved).c_str());
    }

    return 0;
}

#endif
