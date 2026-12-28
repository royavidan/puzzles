/*
 * sticks.cpp: Implementation of Tatebo-Yokobo puzzles.
 * (C) 2018 Lennard Sprong
 * Created for Simon Tatham's Portable Puzzle Collection
 * See LICENCE for licence details
 *
 * Objective: Fill each white cell with a horizontal or vertical line
 * going through the center of the cell, with the following rules:
 * - A number overlapping a line indicates the length of that line.
 * - A line can't overlap more than one number.
 * - Numbers in black cells indicate the amount of lines connected to the cell.
 *
 * This puzzle type was invented by Nikoli.
 */

#include "puzzles/dsf.hpp"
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
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef STANDALONE_SOLVER
#include <cstdarg>
#include <ctime>
#endif

namespace puzzles::sticks_game {

#ifdef STANDALONE_SOLVER
bool solver_verbose = false;

void solver_printf(const char *fmt, ...) {
    if (!solver_verbose) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    std::printf("%s", buf);
}
#endif

constexpr int kPreferredTileSize = 48;
constexpr float kFlashFrame = 0.1f;
constexpr float kFlashTime = kFlashFrame * 5.0f;

enum Colour {
    COL_BACKGROUND,
    COL_GRID,
    COL_LINE,
    COL_NUMBER,
    COL_ERROR,
    COL_CURSOR,
    NCOLOURS
};

enum Symmetry {
    SYMM_NONE,
    SYMM_REF2,
    SYMM_ROT2,
    SYMM_REF4,
    SYMM_ROT4,
    SYMM_MAX
};

enum CellFlag : char {
    F_HOR    = 0x01,
    F_VER    = 0x02,
    F_BLOCK  = 0x04,
    F_ERROR  = 0x08,
    F_CURSOR = 0x10
};

enum SolveStatus {
    STATUS_COMPLETE,
    STATUS_UNFINISHED,
    STATUS_INVALID
};

struct Params : Cloneable<Params, GameParams> {
    int w = 7;
    int h = 7;
    int blackpc = 20;
    int symm = SYMM_ROT2;

    Params() = default;
    Params(int w_, int h_, int blackpc_, int symm_)
        : w(w_), h(h_), blackpc(blackpc_), symm(symm_) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    Grid2D<char> grid;
    Grid2D<int> numbers;
    bool completed = false;
    bool cheated = false;

    void sticks_make_dsf(DisjointSet &dsf, std::vector<int> *lengths) const;
    int sticks_max_size_horizontal(DisjointSet &dsf,
                                   const std::vector<int> &lengths, int idx) const;
    int sticks_max_size_vertical(DisjointSet &dsf,
                                 const std::vector<int> &lengths, int idx) const;
    int sticks_validate(DisjointSet *dsf_in = nullptr,
                        std::vector<int> *lengths_in = nullptr);
    bool sticks_try(DisjointSet &dsf, std::vector<int> &lengths);
    int sticks_solve_game();
    void set_blacks(const Params &params, Random rs);
};

struct UI : GameUI {
    enum class DragType { None, Start, Line, Clear };

    int cx = 0;
    int cy = 0;
    bool cursor = false;

    int min_x = 0, min_y = 0, max_x = 0, max_y = 0;
    DragType dragtype = DragType::None;
    std::vector<std::pair<int, char>> drags;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    Grid2D<int> grid;

    int coord(int x) const noexcept { return x * tilesize + tilesize / 2; }
    int from_coord(int x) const noexcept { return (x - tilesize / 2) / tilesize; }
};

namespace {

int eat_num(const char *&s) {
    int val = std::atoi(s);
    while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
    return val;
}

} // namespace

void State::sticks_make_dsf(DisjointSet &dsf, std::vector<int> *lengths) const {
    if (lengths)
        std::fill(lengths->begin(), lengths->end(), -1);

    dsf.reinit();

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i = y * w + x;
            if (x < w - 1 && (grid[i] & F_HOR) && (grid[i + 1] & F_HOR))
                dsf.merge(i, i + 1);
            if (y < h - 1 && (grid[i] & F_VER) && (grid[i + w] & F_VER))
                dsf.merge(i, i + w);
        }
    }

    if (lengths) {
        for (int i = 0; i < w * h; ++i) {
            if (numbers[i] != -1) {
                int c = dsf.canonify(i);
                (*lengths)[c] = ((*lengths)[c] != -1) ? -2 : i;
            }
        }
    }
}

int State::sticks_max_size_horizontal(DisjointSet &dsf,
                                      const std::vector<int> &lengths, int idx) const {
    int y = idx / w;
    int ret = 1;

    for (int action = -1; action < 2; action += 2) {
        int x = (idx % w) + action;
        while (x >= 0 && x < w) {
            if (grid(x, y) & (F_BLOCK | F_VER))
                break;

            int c = dsf.canonify(y * w + x);
            if (lengths[c] != -1 && lengths[c] != idx)
                break;

            if (action == -1 && x > 1 && (grid(x - 1, y) & F_HOR)) {
                int other = lengths[dsf.canonify(y * w + x - 1)];
                if (other != -1 && other != idx)
                    break;
            }

            if (action == 1 && x < w - 1 && (grid(x + 1, y) & F_HOR)) {
                int other = lengths[dsf.canonify(y * w + x + 1)];
                if (other != -1 && other != idx)
                    break;
            }

            ++ret;
            x += action;
        }
    }

    return ret;
}

int State::sticks_max_size_vertical(DisjointSet &dsf,
                                    const std::vector<int> &lengths, int idx) const {
    int x = idx % w;
    int ret = 1;

    for (int action = -1; action < 2; action += 2) {
        int y = (idx / w) + action;
        while (y >= 0 && y < h) {
            if (grid(x, y) & (F_BLOCK | F_HOR))
                break;

            int c = dsf.canonify(y * w + x);
            if (lengths[c] != -1 && lengths[c] != idx)
                break;

            if (action == -1 && y > 1 && (grid(x, y - 1) & F_VER)) {
                int other = lengths[dsf.canonify((y - 1) * w + x)];
                if (other != -1 && other != idx)
                    break;
            }

            if (action == 1 && y < h - 1 && (grid(x, y + 1) & F_VER)) {
                int other = lengths[dsf.canonify((y + 1) * w + x)];
                if (other != -1 && other != idx)
                    break;
            }

            ++ret;
            y += action;
        }
    }

    return ret;
}

int State::sticks_validate(DisjointSet *dsf_in,
                           std::vector<int> *lengths_in) {
    bool hastemp = (dsf_in != nullptr);

    std::optional<DisjointSet> local_dsf;
    std::vector<int> local_lengths;
    if (!hastemp) {
        local_dsf.emplace(w * h, DisjointSet::Mode::TrackMin);
        local_lengths.resize(static_cast<std::size_t>(w * h));
        dsf_in = &*local_dsf;
        lengths_in = &local_lengths;
    }

    DisjointSet &dsf = *dsf_in;
    std::vector<int> &lengths = *lengths_in;

    int ret = STATUS_COMPLETE;
    sticks_make_dsf(dsf, &lengths);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i = y * w + x;
            grid[i] &= ~F_ERROR;

            if (!grid[i]) {
                if (ret == STATUS_COMPLETE)
                    ret = STATUS_UNFINISHED;
                continue;
            }

            if (numbers[i] == -1)
                continue;

            bool error = false;

            if (grid[i] & F_BLOCK) {
                int conn = 0, other = 0;
                if (x == 0 || (grid[i - 1] & (F_VER | F_BLOCK))) ++other;
                if (x == w - 1 || (grid[i + 1] & (F_VER | F_BLOCK))) ++other;
                if (y == 0 || (grid[i - w] & (F_HOR | F_BLOCK))) ++other;
                if (y == h - 1 || (grid[i + w] & (F_HOR | F_BLOCK))) ++other;

                if (x != 0 && (grid[i - 1] & F_HOR)) ++conn;
                if (x != w - 1 && (grid[i + 1] & F_HOR)) ++conn;
                if (y != 0 && (grid[i - w] & F_VER)) ++conn;
                if (y != h - 1 && (grid[i + w] & F_VER)) ++conn;

                if (conn > numbers[i] || other > 4 - numbers[i])
                    error = true;
            } else {
                int c = dsf.canonify(i);
                if (lengths[c] < 0) {
                    error = true;
                } else {
                    int s = dsf.component_size(c);
                    int l = numbers[lengths[c]];
                    if (s > l) {
                        error = true;
                    } else if (s < l && (grid[i] & F_HOR)) {
                        if (sticks_max_size_horizontal(dsf, lengths, i) < l)
                            error = true;
                    } else if (s < l && (grid[i] & F_VER)) {
                        if (sticks_max_size_vertical(dsf, lengths, i) < l)
                            error = true;
                    }
                }
            }

            if (error) {
                if (!hastemp)
                    grid[i] |= F_ERROR;
                ret = STATUS_INVALID;
            }
        }
    }

    return ret;
}

bool State::sticks_try(DisjointSet &dsf, std::vector<int> &lengths) {
    int s = w * h;
    for (int i = 0; i < s; ++i) {
        if (grid[i]) continue;

        grid[i] = F_HOR;
        if (sticks_validate(&dsf, &lengths) == STATUS_INVALID) {
            grid[i] = F_VER;
            return true;
        }

        grid[i] = F_VER;
        if (sticks_validate(&dsf, &lengths) == STATUS_INVALID) {
            grid[i] = F_HOR;
            return true;
        }

        grid[i] = 0;
    }
    return false;
}

int State::sticks_solve_game() {
    int s = w * h;
    DisjointSet dsf(s, DisjointSet::Mode::TrackMin);
    std::vector<int> lengths(static_cast<std::size_t>(s));

    for (int i = 0; i < s; ++i)
        if (!(grid[i] & F_BLOCK))
            grid[i] = 0;

    int ret = STATUS_UNFINISHED;
    while ((ret = sticks_validate(&dsf, &lengths)) == STATUS_UNFINISHED) {
        if (sticks_try(dsf, lengths))
            continue;
        break;
    }
    return ret;
}

void State::set_blacks(const Params &params, Random rs) {
    int wodd = (w % 2) ? 1 : 0;
    int hodd = (h % 2) ? 1 : 0;
    int degree = 0, rotate = 0;

    switch (params.symm) {
        case SYMM_NONE: degree = 1; rotate = 0; break;
        case SYMM_ROT2: degree = 2; rotate = 1; break;
        case SYMM_REF2: degree = 2; rotate = 0; break;
        case SYMM_ROT4: degree = 4; rotate = 1; break;
        case SYMM_REF4: degree = 4; rotate = 0; break;
        default: assert(!"Unknown symmetry type");
    }
    if (params.symm == SYMM_ROT4 && h != w)
        assert(!"4-fold symmetry unavailable without square grid");

    int rw = 0, rh = 0;
    if (degree == 4) {
        rw = w / 2;
        rh = h / 2;
        if (!rotate) rw += wodd;
        rh += hodd;
    } else if (degree == 2) {
        rw = w;
        rh = h / 2 + hodd;
    } else {
        rw = w;
        rh = h;
    }

    grid.fill(0);
    int nblack = (rw * rh * params.blackpc) / 100;
    for (int i = 0; i < nblack; ++i) {
        int x = 0, y = 0;
        do {
            x = static_cast<int>(rs.upto(static_cast<unsigned long>(rw)));
            y = static_cast<int>(rs.upto(static_cast<unsigned long>(rh)));
        } while (grid(x, y) & F_BLOCK);
        grid(x, y) |= F_BLOCK;
    }

    if (params.symm == SYMM_NONE)
        return;

    std::array<int, 4> xs{}, ys{};
    for (int x = 0; x < rw; ++x) {
        for (int y = 0; y < rh; ++y) {
            if (degree == 4) {
                xs[0] = x;
                ys[0] = y;
                xs[1] = w - 1 - (rotate ? y : x);
                ys[1] = rotate ? x : y;
                xs[2] = rotate ? (w - 1 - x) : x;
                ys[2] = h - 1 - y;
                xs[3] = rotate ? y : (w - 1 - x);
                ys[3] = h - 1 - (rotate ? x : y);
            } else {
                xs[0] = x;
                ys[0] = y;
                xs[1] = rotate ? (w - 1 - x) : x;
                ys[1] = h - 1 - y;
            }
            for (int i = 1; i < degree; ++i)
                grid(xs[i], ys[i]) = grid(xs[0], ys[0]);
        }
    }

    if (degree == 4 && rotate && wodd &&
        rs.upto(100) <= static_cast<unsigned long>(params.blackpc)) {
        grid(w / 2 + wodd - 1, h / 2 + hodd - 1) |= F_BLOCK;
    }
}

class SticksGame final : public Game {
public:
    const char *name() const override { return "Sticks"; }
    const char *winhelp_topic() const override { return "games.sticks"; }
    const char *htmlhelp_topic() const override { return "sticks"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool timing_state(const GameState &, GameUI *) const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(7, 7, 20, SYMM_ROT2);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.push_back({"7x7", std::make_unique<Params>(7, 7, 20, SYMM_ROT2)});
        out.push_back({"10x10", std::make_unique<Params>(10, 10, 20, SYMM_ROT2)});
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string str(sv);
        const char *s = str.c_str();
        params.w = eat_num(s);
        if (*s == 'x') {
            ++s;
            params.h = eat_num(s);
        }
        if (*s == 'b') {
            ++s;
            params.blackpc = eat_num(s);
        }
        if (*s == 's') {
            ++s;
            params.symm = eat_num(s);
        } else {
            if (params.symm == SYMM_ROT4 && params.w != params.h)
                params.symm = SYMM_ROT2;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string out = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (full)
            out += "b" + std::to_string(p.blackpc) + "s" + std::to_string(p.symm);
        return out;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::integer("%age of black squares", p.blackpc),
            ConfigField::choices("Symmetry",
                                 ":None:2-way mirror:2-way rotational"
                                 ":4-way mirror:4-way rotational",
                                 p.symm),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            std::atoi(cfg[2].sval.c_str()),
            cfg[3].selected);
    }

    const char *validate_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 2 || p.h < 2)
            return "Width and height must be at least 2";
        if (full) {
            if (p.blackpc < 5 || p.blackpc > 100)
                return "Percentage of black squares must be between 5% and 100%";
            if (p.w != p.h && p.symm == SYMM_ROT4)
                return "4-fold symmetry is only available with square grids";
            if (p.symm < 0 || p.symm >= SYMM_MAX)
                return "Unknown symmetry type";
        }
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h, wh = w * h;
        DisjointSet dsf(wh, DisjointSet::Mode::TrackMin);

        State st;
        st.w = w;
        st.h = h;
        st.grid.resize(w, h, 0);
        st.numbers.resize(w, h, -1);

        st.set_blacks(p, rs);

        do {
            for (int i = 0; i < wh; ++i) {
                if (!(st.grid[i] & F_BLOCK))
                    st.grid[i] = rs.upto(2) ? F_HOR : F_VER;
                else
                    st.grid[i] = F_BLOCK;
            }

            st.sticks_make_dsf(dsf, nullptr);
            st.numbers.fill(-1);

            for (int i = 0; i < wh; ++i) {
                if (st.grid[i] & F_BLOCK) {
                    int n = 0;
                    if (i % w > 0 && (st.grid[i - 1] & F_HOR)) ++n;
                    if (i % w < w - 1 && (st.grid[i + 1] & F_HOR)) ++n;
                    if (i / w > 0 && (st.grid[i - w] & F_VER)) ++n;
                    if (i / w < h - 1 && (st.grid[i + w] & F_VER)) ++n;
                    st.numbers[i] = n;
                } else if (dsf.minimal(i) == i) {
                    int n = dsf.component_size(i);
                    if (n == 1)
                        st.numbers[i] = 1;
                    else if (st.grid[i] & F_HOR)
                        st.numbers[i + static_cast<int>(rs.upto(static_cast<unsigned long>(n)))] = n;
                    else if (st.grid[i] & F_VER)
                        st.numbers[i + w * static_cast<int>(rs.upto(static_cast<unsigned long>(n)))] = n;
                }
            }
        } while (st.sticks_solve_game() != STATUS_COMPLETE);

        std::vector<int> spaces(static_cast<std::size_t>(wh));
        std::iota(spaces.begin(), spaces.end(), 0);
        rs.shuffle(std::span<int>(spaces));

        for (int i : spaces) {
            int temp = st.numbers[i];
            if (temp == -1) continue;
            st.numbers[i] = -1;
            if (st.sticks_solve_game() != STATUS_COMPLETE)
                st.numbers[i] = temp;
        }

        std::string ret;
        int run = 0;
        auto flush_run = [&]() {
            while (run > 26) {
                ret.push_back('z');
                run -= 26;
            }
            ret.push_back(static_cast<char>('a' + (run - 1)));
            run = 0;
        };

        for (int i = 0; i < wh; ++i) {
            if (st.numbers[i] != -1 || (st.grid[i] & F_BLOCK)) {
                if (run)
                    flush_run();
                else if (i != 0 && !(st.grid[i] & F_BLOCK))
                    ret.push_back('_');
                if (st.grid[i] & F_BLOCK)
                    ret.push_back('B');
                if (st.numbers[i] != -1)
                    ret += std::to_string(st.numbers[i]);
            } else {
                ++run;
            }
        }
        if (run) flush_run();

        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int s = p.w * p.h;
        int pos = 0;
        std::size_t i = 0;

        while (i < desc.size()) {
            char c = desc[i];
            if (c >= 'a' && c <= 'z') {
                pos += (c - 'a') + 1;
            } else if (c == 'B') {
                if (i + 1 >= desc.size() || !std::isdigit(static_cast<unsigned char>(desc[i + 1])))
                    ++pos;
            } else if (std::isdigit(static_cast<unsigned char>(c))) {
                while (i < desc.size() && std::isdigit(static_cast<unsigned char>(desc[i]))) ++i;
                ++pos;
                continue;
            } else if (c != '_') {
                return "Description contains invalid characters";
            }
            ++i;
        }

        if (pos < s) return "Description is too short";
        if (pos > s) return "Description is too long";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto st = std::make_unique<State>();
        st->w = p.w;
        st->h = p.h;
        st->grid.resize(p.w, p.h, 0);
        st->numbers.resize(p.w, p.h, -1);

        if (desc.empty())
            return st;

        std::string dstr(desc);
        const char *q = dstr.c_str();
        int pos = 0;
        while (*q) {
            if (*q >= 'a' && *q < 'z') {
                pos += (*q - 'a') + 1;
            } else if (*q == 'z') {
                pos += 26;
            } else if (*q == 'B') {
                st->grid[pos] = F_BLOCK;
                if (!std::isdigit(static_cast<unsigned char>(*(q + 1))))
                    ++pos;
            } else if (std::isdigit(static_cast<unsigned char>(*q))) {
                st->numbers[pos] = std::atoi(q);
                while (*q && std::isdigit(static_cast<unsigned char>(*q))) ++q;
                ++pos;
                continue;
            } else if (*q != '_') {
                assert(!"Description contains invalid characters");
            }
            ++q;
        }

        return st;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &,
                                     const char *, const char **error) const override {
        State solved = static_cast<const State &>(orig_gs);
        solved.sticks_solve_game();

        if (solved.sticks_validate() != STATUS_INVALID) {
            int s = solved.w * solved.h;
            std::string ret;
            ret.reserve(static_cast<std::size_t>(s + 1));
            ret.push_back('S');
            for (int i = 0; i < s; ++i)
                ret.push_back((solved.grid[i] & F_VER) ? '1' : (solved.grid[i] & F_HOR) ? '0' : '-');
            return ret;
        }

        if (error) *error = "Puzzle is invalid.";
        return std::nullopt;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        std::string ret;
        ret.reserve(static_cast<std::size_t>(st.w * 2 * st.h));
        for (int y = 0; y < st.h; ++y) {
            for (int x = 0; x < st.w; ++x) {
                char tile = st.grid(x, y);
                ret.push_back((tile & F_HOR) ? '-' : (tile & F_VER) ? '|' : (tile & F_BLOCK) ? '#' : '.');
                ret.push_back(x != st.w - 1 ? ' ' : '\n');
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
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int tilesize = ds.tilesize;
        double drag_delta = tilesize * 0.4;
        int w = st.w, h = st.h;

        int shift = button & MOD_SHFT;
        int control = button & MOD_CTRL;
        button &= ~MOD_MASK;

        if (IS_MOUSE_DOWN(button) || IS_MOUSE_DRAG(button))
            ui.cursor = false;

        if (IS_CURSOR_MOVE(button)) {
            int prev_x = ui.cx, prev_y = ui.cy;
            move_cursor(button, &ui.cx, &ui.cy, w, h, false, &ui.cursor);

            if (shift | control) {
                char c = (shift && control) ? 'C' :
                         control ? ((button == CURSOR_LEFT || button == CURSOR_RIGHT) ? 'A' : 'B') :
                                   ((button == CURSOR_LEFT || button == CURSOR_RIGHT) ? 'B' : 'A');
                std::string buf;
                int i1 = prev_y * w + prev_x;
                int i2 = ui.cy * w + ui.cx;

                auto append_if_valid = [&](int idx) {
                    if (!((st.grid[idx] & F_BLOCK) ||
                          (c == 'A' && (st.grid[idx] & F_HOR)) ||
                          (c == 'B' && (st.grid[idx] & F_VER)) ||
                          (c == 'C' && !st.grid[idx]))) {
                        buf.push_back(c);
                        buf += std::to_string(idx);
                        buf.push_back(';');
                    }
                };

                append_if_valid(i1);
                if (i1 != i2) append_if_valid(i2);
                if (!buf.empty())
                    return MoveResult::move(std::move(buf));
            }
            return MoveResult::ui_update();
        }

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            ui.min_x = ui.max_x = ox;
            ui.min_y = ui.max_y = oy;
            ui.drags.clear();
            ui.dragtype = UI::DragType::Start;
            return MoveResult::ui_update();
        }

        if (IS_MOUSE_DRAG(button) &&
            (ui.dragtype == UI::DragType::Start || ui.dragtype == UI::DragType::Line)) {
            ui.min_x = std::min(ui.min_x, ox);
            ui.max_x = std::max(ui.max_x, ox);
            ui.min_y = std::min(ui.min_y, oy);
            ui.max_y = std::max(ui.max_y, oy);

            int dx = ui.max_x - ui.min_x;
            int dy = ui.max_y - ui.min_y;
            char dragmove = 0;

            if (dx > dy && dx > drag_delta)
                dragmove = F_HOR;
            else if (dy > dx && dy > drag_delta)
                dragmove = F_VER;
            else
                return MoveResult::none();

            int hx = ds.from_coord((ui.min_x + ui.max_x) / 2);
            int hy = ds.from_coord((ui.min_y + ui.max_y) / 2);

            ui.min_x = ui.max_x = ox;
            ui.min_y = ui.max_y = oy;

            if (hx < 0 || hx >= w || hy < 0 || hy >= h)
                return MoveResult::none();

            int i = hy * w + hx;
            if (st.grid[i] & F_BLOCK)
                return MoveResult::none();

            if (ui.dragtype == UI::DragType::Start && (st.grid[i] & dragmove)) {
                ui.dragtype = UI::DragType::Clear;
                dragmove = 0;
            } else {
                ui.dragtype = UI::DragType::Line;
                for (auto &[idx, mv] : ui.drags) {
                    if (idx == i) {
                        mv = dragmove;
                        return MoveResult::ui_update();
                    }
                }
            }

            ui.drags.emplace_back(i, dragmove);
            return MoveResult::ui_update();
        }

        if (button == MIDDLE_BUTTON) {
            int hx = ds.from_coord(ox), hy = ds.from_coord(oy);
            ui.drags.clear();
            ui.dragtype = UI::DragType::Clear;
            if (hx >= 0 && hx < w && hy >= 0 && hy < h) {
                int i = hy * w + hx;
                if (st.grid[i] & (F_HOR | F_VER))
                    ui.drags.emplace_back(i, static_cast<char>(0));
            }
            return MoveResult::ui_update();
        }

        if (IS_MOUSE_DRAG(button) && ui.dragtype == UI::DragType::Clear) {
            int hx = ds.from_coord(ox), hy = ds.from_coord(oy);
            if (hx < 0 || hx >= w || hy < 0 || hy >= h)
                return MoveResult::none();
            int i = hy * w + hx;
            if (!(st.grid[i] & (F_HOR | F_VER)))
                return MoveResult::none();
            for (const auto &[idx, _] : ui.drags)
                if (idx == i)
                    return MoveResult::none();
            ui.drags.emplace_back(i, static_cast<char>(0));
            return MoveResult::ui_update();
        }

        if (IS_MOUSE_RELEASE(button) && ui.dragtype == UI::DragType::Start) {
            int hx = ds.from_coord((ui.min_x + ui.max_x) / 2);
            int hy = ds.from_coord((ui.min_y + ui.max_y) / 2);
            if (hx < 0 || hx >= w || hy < 0 || hy >= h) {
                ui.dragtype = UI::DragType::None;
                return MoveResult::ui_update();
            }

            int i = hy * w + hx;
            char old = st.grid[i];
            char mv = 0;
            if (button == LEFT_RELEASE)
                mv = (old == 0 ? F_VER : (old & F_VER) ? F_HOR : 0);
            else if (button == RIGHT_RELEASE)
                mv = (old == 0 ? F_HOR : (old & F_HOR) ? F_VER : 0);
            ui.drags.assign(1, {i, mv});
        }

        if (IS_MOUSE_RELEASE(button))
            ui.dragtype = UI::DragType::None;

        if (IS_MOUSE_RELEASE(button) && !ui.drags.empty()) {
            std::string buf;
            for (const auto &[j, mv] : ui.drags) {
                if (st.grid[j] & F_BLOCK) continue;
                char c = (mv & F_HOR) ? 'A' : (mv & F_VER) ? 'B' : 'C';
                buf.push_back(c);
                buf += std::to_string(j);
                buf.push_back(';');
            }
            ui.drags.clear();
            if (!buf.empty())
                return MoveResult::move(std::move(buf));
            return MoveResult::ui_update();
        }

        if (ui.cursor && (button == CURSOR_SELECT || button == CURSOR_SELECT2 ||
                          button == '\b' || button == '0' || button == '1' || button == '2')) {
            int i = ui.cy * w + ui.cx;
            if (st.grid[i] & F_BLOCK)
                return MoveResult::none();

            char old = st.grid[i];
            char c = 'C';
            if (button == '0' || button == '2')
                c = 'A';
            else if (button == '1')
                c = 'B';
            else if (button == CURSOR_SELECT2)
                c = (old == 0 ? 'A' : (old & F_HOR) ? 'B' : 'C');
            else if (button == CURSOR_SELECT)
                c = (old == 0 ? 'B' : (old & F_VER) ? 'A' : 'C');

            if (((old & F_HOR) && c == 'A') ||
                ((old & F_VER) && c == 'B') ||
                (old == 0 && c == 'C'))
                return MoveResult::none();

            std::string buf;
            buf.push_back(c);
            buf += std::to_string(i);
            buf.push_back(';');
            return MoveResult::move(std::move(buf));
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.w, h = st.h, s = w * h;
        bool cheated = false;

        auto ret = std::make_unique<State>(st);
        std::string mstr(move);
        const char *p = mstr.c_str();

        while (*p) {
            int i = 0;
            char c = 0;
            if (*p == 'S') {
                for (i = 0; i < s; ++i) {
                    ++p;
                    if (!*p || !(*p == '1' || *p == '0' || *p == '-'))
                        return nullptr;
                    if (st.grid[i] & F_BLOCK)
                        continue;
                    ret->grid[i] = (*p == '1') ? F_VER : (*p == '0') ? F_HOR : 0;
                }
                cheated = true;
            } else if (std::sscanf(p, "%c%d", &c, &i) == 2 &&
                       i >= 0 && i < s && (c == 'A' || c == 'B' || c == 'C')) {
                if (!(st.grid[i] & F_BLOCK))
                    ret->grid[i] = (c == 'A') ? F_HOR : (c == 'B') ? F_VER : 0;
            } else {
                return nullptr;
            }

            while (*p && *p != ';') ++p;
            if (*p == ';') ++p;
        }

        if (ret->sticks_validate() == STATUS_COMPLETE)
            ret->completed = true;
        if (cheated)
            ret->cheated = ret->completed;
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        x = (p.w + 1) * tilesize;
        y = (p.h + 1) * tilesize;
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
        ret[COL_LINE]       = {0.0f, 0.7f, 0.0f};
        ret[COL_NUMBER]     = {1.0f, 1.0f, 1.0f};
        ret[COL_ERROR]      = {1.0f, 0.0f, 0.0f};
        ret[COL_CURSOR]     = {0.0f, 0.0f, 1.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->grid.resize(st.w, st.h, -1);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = st.w, h = st.h;
        int ts = ds.tilesize;

        bool flash = (flashtime > 0.0f) && ((static_cast<int>(flashtime / kFlashFrame) & 1) == 0);

        if (ds.grid[0] == -1) {
            dr.rect(0, 0, (w + 1) * ts, (h + 1) * ts, COL_BACKGROUND);
            dr.update(0, 0, (w + 1) * ts, (h + 1) * ts);
            dr.rect(ds.coord(0) - ts / 10, ds.coord(0) - ts / 10,
                    ts * w + 2 * (ts / 10) - 1,
                    ts * h + 2 * (ts / 10) - 1, COL_GRID);
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int idx = y * w + x;
                int tile = static_cast<unsigned char>(st.grid[idx]);

                if (!(tile & F_BLOCK)) {
                    for (const auto &[didx, dmv] : ui.drags)
                        if (didx == idx)
                            tile = static_cast<unsigned char>(dmv);
                }

                if (flash) tile &= ~(F_HOR | F_VER);
                if (ui.cursor && ui.cx == x && ui.cy == y) tile |= F_CURSOR;

                if (ds.grid[idx] == tile)
                    continue;

                ds.grid[idx] = tile;
                int tx = ds.coord(x), ty = ds.coord(y);
                dr.update(tx, ty, ts, ts);

                dr.rect(tx, ty, ts, ts, COL_GRID);
                dr.rect(tx, ty, ts - 1, ts - 1, (tile & F_BLOCK) ? COL_GRID : COL_BACKGROUND);

                if (tile & F_HOR)
                    dr.rect(tx, ty + (ts * 2) / 5, ts - 1, ts / 5, COL_LINE);
                if (tile & F_VER)
                    dr.rect(tx + (ts * 2) / 5, ty, ts / 5, ts - 1, COL_LINE);

                if (st.numbers[idx] != -1) {
                    int cx = static_cast<int>((x + 0.5) * ts + ts / 2);
                    int cy = static_cast<int>((y + 0.5) * ts + ts / 2);
                    int col = (tile & F_ERROR) ? COL_ERROR : (tile & F_BLOCK) ? COL_NUMBER : COL_GRID;
                    dr.text(cx, cy, (tile & F_BLOCK) ? FONT_FIXED : FONT_VARIABLE,
                            static_cast<int>(ts * 0.7), ALIGN_HCENTRE | ALIGN_VCENTRE,
                            col, std::to_string(st.numbers[idx]));
                }

                if (tile & F_CURSOR) {
                    int cw = ts / 12;
                    dr.rect(tx, ty, cw, ts - 1, COL_CURSOR);
                    dr.rect(tx, ty, ts - 1, cw, COL_CURSOR);
                    dr.rect(tx + ts - 1 - cw, ty, cw, ts - 1, COL_CURSOR);
                    dr.rect(tx, ty + ts - 1 - cw, ts - 1, cw, COL_CURSOR);
                }
            }
        }
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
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
        if (ui.cursor) {
            *x = ds.coord(ui.cx);
            *y = ds.coord(ui.cy);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }
};

} // namespace puzzles::sticks_game

PUZZLES_REGISTER_GAME(sticks, puzzles::sticks_game::SticksGame)

#ifdef STANDALONE_SOLVER

static const char *quis = nullptr;

static void usage_exit(const char *msg) {
    if (msg)
        std::fprintf(stderr, "%s: %s\n", quis, msg);
    std::fprintf(stderr, "Usage: %s [-v] [--seed SEED] <params> | [game_id [game_id ...]]\n", quis);
    std::exit(1);
}

int main(int argc, char *argv[]) {
    using namespace puzzles::sticks_game;
    SticksGame game;

    std::time_t seed = std::time(nullptr);
    std::unique_ptr<puzzles::GameParams> params;
    char *id = nullptr;
    char *desc = nullptr;

    quis = argv[0];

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
            return 1;
        }
    }

    if (!desc) {
        puzzles::RandomState rs(reinterpret_cast<const char *>(&seed), sizeof(std::time_t));
        if (!params) params = game.default_params();
        std::optional<std::string> aux;
        std::string enc = game.encode_params(*params, true);
        std::printf("Generating puzzle with parameters %s\n", enc.c_str());
        std::string desc_gen = game.new_desc(*params, puzzles::Random(rs), aux, false);
        std::printf("Game ID: %s", desc_gen.c_str());
    } else {
        if (const char *err = game.validate_desc(*params, desc)) {
            std::fprintf(stderr, "Description is invalid\n");
            std::fprintf(stderr, "%s", err);
            return 1;
        }

        auto input = game.new_game(nullptr, *params, desc);
        auto solved_gs = input->clone();
        auto &solved = static_cast<State &>(*solved_gs);

        int errcode = solved.sticks_solve_game();
        if (errcode == STATUS_INVALID)
            std::printf("Puzzle is INVALID.\n");
        std::string fmt = game.text_format(solved);
        std::printf("%s", fmt.c_str());
        if (errcode == STATUS_UNFINISHED)
            std::printf("Solution not found.\n");
    }

    return 0;
}

#endif
