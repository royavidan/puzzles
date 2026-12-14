/*
 * clusters.cpp: Implementation of Clusters puzzle.
 * (C) 2017 Lennard Sprong
 * Created for Simon Tatham's Portable Puzzle Collection
 * See LICENCE for licence details
 *
 * Objective: Fill the grid with red and blue tiles, with the following rules:
 * - Tiles which are adjacent to 1 other tile of the same color are denoted
 *   with a dot. All of these tiles are given.
 * - All other tiles must be adjacent to 2 or more tiles of the same color.
 *
 * This puzzle type was invented by Inaba Naoki.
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
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::clusters_game {

constexpr int kPreferredTileSize = 32;
constexpr float kFlashFrame = 0.1f;
constexpr float kFlashTime = kFlashFrame * 3.0f;
constexpr int kMaxAttempts = 100;

enum Colour {
    COL_BACKGROUND,
    COL_GRID,
    COL_0,
    COL_1,
    COL_0_DOT,
    COL_1_DOT,
    COL_ERROR,
    COL_CURSOR,
    NCOLOURS
};

constexpr std::uint8_t F_COLOR_0 = 0x01;
constexpr std::uint8_t F_COLOR_1 = 0x02;
constexpr std::uint8_t F_SINGLE  = 0x04;
constexpr std::uint8_t F_ERROR   = 0x08;
constexpr std::uint8_t F_CURSOR  = 0x10;
constexpr std::uint8_t COLMASK   = F_COLOR_0 | F_COLOR_1;

enum { STATUS_COMPLETE, STATUS_UNFINISHED, STATUS_INVALID };

struct Params : Cloneable<Params, GameParams> {
    int w = 7;
    int h = 7;

    Params() = default;
    Params(int w_, int h_) : w(w_), h(h_) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    Grid2D<std::uint8_t> grid;
    bool completed = false;
    bool cheated = false;
};

struct UI : GameUI {
    int cx = 0;
    int cy = 0;
    bool cursor = false;
    std::vector<int> drag;
    int dragtype = -1;
};

struct DrawState : GameDrawState {
    bool started = false;
    int tilesize = 0;
    Grid2D<int> grid;

    int coord(int x) const noexcept { return x * tilesize + tilesize / 2; }
    int from_coord(int x) const noexcept { return (x - tilesize / 2) / tilesize; }
};

namespace {

int clusters_count(const State &state, int x, int y, int col,
                   int &count, int &othercount, int &emptycount) noexcept {
    if (!state.grid.in_bounds(x, y))
        return 0;

    int othercol = state.grid(x, y) & COLMASK;
    if (othercol == col) ++count;
    else if (!othercol) ++emptycount;
    else ++othercount;

    return 1;
}

int clusters_validate(State &state) noexcept {
    int ret = STATUS_COMPLETE;

    for (int y = 0; y < state.h; ++y) {
        for (int x = 0; x < state.w; ++x) {
            std::uint8_t &cell = state.grid(x, y);
            if (!cell) {
                if (ret == STATUS_COMPLETE) ret = STATUS_UNFINISHED;
                continue;
            }
            int col = cell & COLMASK;
            int count = 0, othercount = 0, emptycount = 0;
            int maxcount = 0;
            maxcount += clusters_count(state, x - 1, y, col, count, othercount, emptycount);
            maxcount += clusters_count(state, x + 1, y, col, count, othercount, emptycount);
            maxcount += clusters_count(state, x, y - 1, col, count, othercount, emptycount);
            maxcount += clusters_count(state, x, y + 1, col, count, othercount, emptycount);

            bool error = false;
            if (othercount == maxcount)
                error = true;
            else if ((cell & F_SINGLE) && count > 1)
                error = true;
            else if (!(cell & F_SINGLE) && othercount == maxcount - 1)
                error = true;

            if (error) {
                ret = STATUS_INVALID;
                cell |= F_ERROR;
            } else {
                cell &= static_cast<std::uint8_t>(~F_ERROR);
            }
        }
    }

    return ret;
}

int clusters_solver_try(State &state) noexcept {
    int s = state.w * state.h;
    int ret = 0;

    for (int i = 0; i < s; ++i) {
        if (state.grid[i] != 0)
            continue;

        for (int d = 0; d <= 1; ++d) {
            state.grid[i] = d ? F_COLOR_1 : F_COLOR_0;
            if (clusters_validate(state) == STATUS_INVALID) {
                state.grid[i] = d ? F_COLOR_0 : F_COLOR_1;
                ++ret;
                break;
            } else {
                state.grid[i] = 0;
            }
        }
    }

    return ret;
}

int clusters_solve_game(State &state, int maxdiff, std::vector<std::uint8_t> *temp_ptr);

int clusters_solver_recurse(State &state, std::vector<std::uint8_t> &temp) {
    int s = state.w * state.h;
    int ret = 0;

    for (int i = 0; i < s; ++i) {
        if (state.grid[i] != 0)
            continue;

        for (int d = 0; d <= 1; ++d) {
            std::copy(state.grid.begin(), state.grid.end(), temp.begin());
            state.grid[i] = d ? F_COLOR_1 : F_COLOR_0;
            int tempresult = clusters_solve_game(state, 0, &temp);
            std::copy(temp.begin(), temp.end(), state.grid.begin());
            if (tempresult == STATUS_INVALID) {
                state.grid[i] = d ? F_COLOR_0 : F_COLOR_1;
                ++ret;
                break;
            }
        }
    }

    return ret;
}

int clusters_solve_game(State &state, int maxdiff, std::vector<std::uint8_t> *temp_ptr) {
    std::vector<std::uint8_t> local_temp;
    if (!temp_ptr) {
        local_temp.resize(static_cast<std::size_t>(state.w * state.h));
        temp_ptr = &local_temp;
    }

    int ret = STATUS_UNFINISHED;
    while ((ret = clusters_validate(state)) == STATUS_UNFINISHED) {
        if (clusters_solver_try(state))
            continue;
        if (maxdiff < 1)
            break;
        if (clusters_solver_recurse(state, *temp_ptr))
            continue;
        break;
    }

    return ret;
}

int clusters_generate(State &state, std::vector<std::uint8_t> &temp, Random rs, bool force) {
    int w = state.w;
    int h = state.h;
    int s = w * h;

    for (int i = 0; i < s; ++i) {
        if (force || !state.grid[i])
            state.grid[i] = rs.upto(2) ? F_COLOR_0 : F_COLOR_1;
    }

    bool reset = true;
    while (reset) {
        reset = false;
        for (int i = 0; i < s; ++i) {
            int col = state.grid[i] & COLMASK;
            int count = 0, etc = 0;
            int x = i % w;
            int y = i / w;

            clusters_count(state, x - 1, y, col, count, etc, etc);
            clusters_count(state, x + 1, y, col, count, etc, etc);
            clusters_count(state, x, y - 1, col, count, etc, etc);
            clusters_count(state, x, y + 1, col, count, etc, etc);

            temp[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(count);
        }

        for (int i = 0; i < s; ++i) {
            if (temp[static_cast<std::size_t>(i)] == 0) {
                state.grid[i] ^= COLMASK;
                reset = true;
                break;
            }
        }
    }

    for (int i = 0; i < s; ++i) {
        if (temp[static_cast<std::size_t>(i)] == 1)
            state.grid[i] |= F_SINGLE;
        else
            state.grid[i] = 0;
    }

    for (int i = 0; i < s; ++i) {
        int x = i % w;
        int y = i / w;

        if (x > 0 && (state.grid[i] & F_SINGLE) && state.grid[i] == state.grid[i - 1]) {
            state.grid[i] = 0;
            state.grid[i - 1] = 0;
        } else if (y > 0 && (state.grid[i] & F_SINGLE) && state.grid[i] == state.grid[i - w]) {
            state.grid[i] = 0;
            state.grid[i - w] = 0;
        }
    }

    return clusters_solve_game(state, 1, &temp);
}

void draw_err_rectangle(Drawing dr, int x, int y, int tilesize) {
    int thick = tilesize / 7;
    int margin = tilesize / 20;
    int s = tilesize - 1;

    dr.rect(x + margin, y + margin, s - 2 * margin, thick, COL_ERROR);
    dr.rect(x + margin, y + margin, thick, s - 2 * margin, COL_ERROR);
    dr.rect(x + margin, y + s - margin - thick, s - 2 * margin, thick, COL_ERROR);
    dr.rect(x + s - margin - thick, y + margin, thick, s - 2 * margin, COL_ERROR);
}

} // namespace

class ClustersGame final : public Game {
public:
    const char *name() const override { return "Clusters"; }
    const char *winhelp_topic() const override { return "games.clusters"; }
    const char *htmlhelp_topic() const override { return "clusters"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool timing_state(const GameState &, GameUI *) const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(7, 7);
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<std::pair<int, int>, 4> kPresets = {
            {{7, 7}, {8, 8}, {9, 9}, {10, 10}}
        };
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (auto [w, h] : kPresets) {
            out.push_back({std::to_string(w) + "x" + std::to_string(h),
                           std::make_unique<Params>(w, h)});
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
    }

    std::string encode_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        return std::to_string(p.w) + "x" + std::to_string(p.h);
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()));
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w * p.h >= 10000)
            return "Puzzle is too large";
        if (p.w * p.h < 2)
            return "Puzzle is too small";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h, s = w * h;

        State state;
        state.w = w;
        state.h = h;
        state.grid.resize(w, h, 0);
        std::vector<std::uint8_t> temp(static_cast<std::size_t>(s), 0);

        int attempts = 0;
        bool force = false;
        while (clusters_generate(state, temp, rs, force) != STATUS_COMPLETE) {
            ++attempts;
            force = (attempts % kMaxAttempts == 0);
        }

        std::string ret;
        int run = 0;
        for (int i = 0; i < s + 1; ++i) {
            if (i == s || state.grid[i] == (F_COLOR_0 | F_SINGLE)) {
                while (run > 24) {
                    ret.push_back('z');
                    run -= 25;
                }
                ret.push_back(static_cast<char>('a' + run));
                run = 0;
            } else if (state.grid[i] == (F_COLOR_1 | F_SINGLE)) {
                while (run > 24) {
                    ret.push_back('Z');
                    run -= 25;
                }
                ret.push_back(static_cast<char>('A' + run));
                run = 0;
            } else {
                ++run;
            }
        }
        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int s = p.w * p.h;
        int pos = 0;

        for (char ch : desc) {
            if (ch >= 'a' && ch < 'z')
                pos += 1 + (ch - 'a');
            else if (ch >= 'A' && ch < 'Z')
                pos += 1 + (ch - 'A');
            else if (ch == 'Z' || ch == 'z')
                pos += 25;
            else
                return "Description contains invalid characters";
        }

        if (pos < s + 1)
            return "Description too short";
        if (pos > s + 1)
            return "Description too long";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h, s = w * h;

        auto state = std::make_unique<State>();
        state->w = w;
        state->h = h;
        state->grid.resize(w, h, 0);

        int pos = 0;
        for (char ch : desc) {
            if (ch >= 'a' && ch < 'z') {
                pos += (ch - 'a');
                if (pos < s)
                    state->grid[pos] = F_COLOR_0 | F_SINGLE;
                ++pos;
            } else if (ch >= 'A' && ch < 'Z') {
                pos += (ch - 'A');
                if (pos < s)
                    state->grid[pos] = F_COLOR_1 | F_SINGLE;
                ++pos;
            } else if (ch == 'Z' || ch == 'z') {
                pos += 25;
            } else {
                assert(!"Description contains invalid characters");
            }
        }
        assert(pos == s + 1);
        return state;
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *, const char **error) const override {
        State solved = static_cast<const State &>(gs);
        clusters_solve_game(solved, 1, nullptr);
        int result = clusters_validate(solved);

        if (result == STATUS_INVALID) {
            if (error) *error = "Puzzle is invalid.";
            return std::nullopt;
        }

        int s = solved.w * solved.h;
        std::string ret;
        ret.reserve(static_cast<std::size_t>(s + 1));
        ret.push_back('S');
        for (int i = 0; i < s; ++i) {
            ret.push_back((solved.grid[i] & F_COLOR_1) ? '1'
                        : (solved.grid[i] & F_COLOR_0) ? '0' : '-');
        }
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        std::string ret;
        ret.reserve(static_cast<std::size_t>((st.w * 2 + 1) * st.h));

        for (int y = 0; y < st.h; ++y) {
            for (int x = 0; x < st.w; ++x) {
                std::uint8_t c = st.grid(x, y);
                char ch = static_cast<char>(
                    ((c & F_COLOR_0) ? 'r' : (c & F_COLOR_1) ? 'b' : '.') +
                    ((c & F_SINGLE) ? ('A' - 'a') : 0));
                ret.push_back(ch);
                ret.push_back(' ');
            }
            ret.push_back('\n');
        }
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ui = std::make_unique<UI>();
        ui->drag.reserve(static_cast<std::size_t>(st.w * st.h));
        return ui;
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int ox, int oy, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        int hx = ui.cx;
        int hy = ui.cy;
        int gx = ds.from_coord(ox);
        int gy = ds.from_coord(oy);
        int w = state.w, h = state.h;

        int shift = button & MOD_SHFT;
        int control = button & MOD_CTRL;
        button &= ~MOD_MASK;

        if (IS_MOUSE_DOWN(button)) {
            ui.dragtype = -1;
            ui.drag.clear();
        }

        if (IS_MOUSE_DOWN(button) || IS_MOUSE_DRAG(button)) {
            if (ox >= ds.tilesize / 2 && gx < w && oy >= ds.tilesize / 2 && gy < h) {
                hx = gx;
                hy = gy;
                ui.cursor = false;
            } else {
                return MoveResult::none();
            }
        }

        if (IS_CURSOR_MOVE(button)) {
            int oldx = ui.cx, oldy = ui.cy;
            move_cursor(button, &ui.cx, &ui.cy, w, h, false, &ui.cursor);

            if (shift | control) {
                char c = (shift && control) ? 'C' : control ? 'B' : 'A';
                std::string buf;

                int i1 = oldy * w + oldx;
                int i2 = ui.cy * w + ui.cx;
                auto unchanged = [&](int idx) {
                    std::uint8_t cell = state.grid[idx];
                    return (cell & F_SINGLE) ||
                           (c == 'A' && (cell & F_COLOR_0)) ||
                           (c == 'B' && (cell & F_COLOR_1)) ||
                           (c == 'C' && !cell);
                };

                if (!unchanged(i1))
                    buf += c + std::to_string(i1) + ";";
                if (i1 != i2 && !unchanged(i2))
                    buf += c + std::to_string(i2) + ";";

                if (!buf.empty())
                    return MoveResult::move(std::move(buf));
            }
            return MoveResult::ui_update();
        }

        if (IS_MOUSE_DOWN(button)) {
            int i = hy * w + hx;
            std::uint8_t old = state.grid[i];

            if (button == LEFT_BUTTON)
                ui.dragtype = (old == 0 ? F_COLOR_1 : (old & F_COLOR_1) ? F_COLOR_0 : 0);
            else if (button == RIGHT_BUTTON)
                ui.dragtype = (old == 0 ? F_COLOR_0 : (old & F_COLOR_0) ? F_COLOR_1 : 0);
            else
                ui.dragtype = 0;

            ui.drag.clear();
            if (ui.dragtype || old)
                ui.drag.push_back(i);

            return MoveResult::ui_update();
        }

        if (IS_MOUSE_DRAG(button) && ui.dragtype != -1) {
            int i = hy * w + hx;
            if (state.grid[i] == 0 && ui.dragtype == 0)
                return MoveResult::none();
            if (state.grid[i] & ui.dragtype)
                return MoveResult::none();
            if (std::find(ui.drag.begin(), ui.drag.end(), i) != ui.drag.end())
                return MoveResult::none();

            ui.drag.push_back(i);
            return MoveResult::ui_update();
        }

        if (IS_MOUSE_RELEASE(button) && !ui.drag.empty()) {
            char c = (ui.dragtype & F_COLOR_0) ? 'A'
                   : (ui.dragtype & F_COLOR_1) ? 'B' : 'C';
            std::string buf;
            for (int j : ui.drag) {
                if (state.grid[j] & F_SINGLE) continue;
                buf += c + std::to_string(j) + ";";
            }
            ui.drag.clear();

            if (!buf.empty())
                return MoveResult::move(std::move(buf));
            return MoveResult::ui_update();
        }

        if (ui.cursor && (button == CURSOR_SELECT || button == CURSOR_SELECT2 ||
                          button == '\b' || button == '0' || button == '1' ||
                          button == '2')) {
            int i = hy * w + hx;
            if (state.grid[i] & F_SINGLE)
                return MoveResult::none();

            char c = 'C';
            std::uint8_t old = state.grid[i];

            if (button == '0' || button == '2')
                c = 'A';
            else if (button == '1')
                c = 'B';
            else if (button == CURSOR_SELECT2)
                c = (old == 0 ? 'A' : (old & F_COLOR_0) ? 'B' : 'C');
            else if (button == CURSOR_SELECT)
                c = (old == 0 ? 'B' : (old & F_COLOR_1) ? 'A' : 'C');

            if (((old & F_COLOR_0) && c == 'A') ||
                ((old & F_COLOR_1) && c == 'B') ||
                (old == 0 && c == 'C'))
                return MoveResult::none();

            return MoveResult::move(std::string(1, c) + std::to_string(i) + ";");
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &state = static_cast<const State &>(gs);
        int s = state.w * state.h;
        auto ret = std::make_unique<State>(state);

        std::string mstr(move);
        const char *p = mstr.c_str();

        while (*p) {
            char c = 0;
            int i = 0;
            if (*p == 'S') {
                for (int k = 0; k < s; ++k) {
                    ++p;
                    if (!*p || !(*p == '1' || *p == '0' || *p == '-'))
                        return nullptr;
                    if (state.grid[k] & F_SINGLE)
                        continue;
                    if (*p == '1')
                        ret->grid[k] = F_COLOR_1;
                    else if (*p == '0')
                        ret->grid[k] = F_COLOR_0;
                    else
                        ret->grid[k] = 0;
                }
                ret->cheated = true;
            } else if (std::sscanf(p, "%c%d", &c, &i) == 2 && i >= 0 && i < s &&
                       (c == 'A' || c == 'B' || c == 'C')) {
                if (!(state.grid[i] & F_SINGLE))
                    ret->grid[i] = (c == 'A' ? F_COLOR_0 : c == 'B' ? F_COLOR_1 : 0);
            } else {
                return nullptr;
            }

            while (*p && *p != ';') ++p;
            if (*p == ';') ++p;
        }

        if (clusters_validate(*ret) == STATUS_COMPLETE)
            ret->completed = true;
        return ret;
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
        float bg[3] = {};
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_GRID]       = {0.0f, 0.0f, 0.0f};
        ret[COL_0]          = {0.8f, 0.5f, 0.5f};
        ret[COL_1]          = {0.1f, 0.1f, 0.8f};
        ret[COL_0_DOT]      = {0.1f, 0.1f, 0.1f};
        ret[COL_1_DOT]      = {1.0f, 1.0f, 1.0f};
        ret[COL_ERROR]      = {0.9f, 0.0f, 0.0f};
        ret[COL_CURSOR]     = {0.0f, 0.7f, 0.0f};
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
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = state.w, h = state.h, ts = ds.tilesize;

        bool flash = flashtime > 0.0f && (static_cast<int>(flashtime / kFlashFrame) & 1) == 0;

        if (!ds.started) {
            dr.rect(0, 0, (w + 1) * ts, (h + 1) * ts, COL_BACKGROUND);
            dr.update(0, 0, (w + 1) * ts, (h + 1) * ts);

            dr.rect(ds.coord(0) - ts / 10, ds.coord(0) - ts / 10,
                    ts * w + 2 * (ts / 10) - 1,
                    ts * h + 2 * (ts / 10) - 1, COL_GRID);
            ds.started = true;
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int idx = y * w + x;
                int tile = state.grid[idx];

                if (!(tile & F_SINGLE)) {
                    for (int d : ui.drag) {
                        if (d == idx)
                            tile = ui.dragtype;
                    }
                }

                if (flash) tile ^= COLMASK;
                if (ui.cursor && ui.cx == x && ui.cy == y) tile |= F_CURSOR;

                if (ds.grid[idx] == tile)
                    continue;

                ds.grid[idx] = tile;
                int cx = ds.coord(x), cy = ds.coord(y);
                dr.update(cx, cy, ts, ts);

                int color = (tile & F_COLOR_1) ? COL_1
                          : (tile & F_COLOR_0) ? COL_0 : COL_BACKGROUND;
                dr.rect(cx, cy, ts, ts, COL_GRID);
                dr.rect(cx, cy, ts - 1, ts - 1, color);

                if (tile & F_SINGLE) {
                    int dot = (tile & F_COLOR_1) ? COL_1_DOT : COL_0_DOT;
                    dr.circle(static_cast<int>((x + 0.5) * ts + ts / 2),
                              static_cast<int>((y + 0.5) * ts + ts / 2),
                              ts / 5, dot, dot);
                }

                if (tile & F_ERROR)
                    draw_err_rectangle(dr, cx, cy, ts);

                if (tile & F_CURSOR) {
                    dr.rect(cx, cy, ts / 12, ts - 1, COL_CURSOR);
                    dr.rect(cx, cy, ts - 1, ts / 12, COL_CURSOR);
                    dr.rect(cx + ts - 1 - ts / 12, cy, ts / 12, ts - 1, COL_CURSOR);
                    dr.rect(cx, cy + ts - 1 - ts / 12, ts - 1, ts / 12, COL_CURSOR);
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

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }
};

} // namespace puzzles::clusters_game

PUZZLES_REGISTER_GAME(clusters, puzzles::clusters_game::ClustersGame)
