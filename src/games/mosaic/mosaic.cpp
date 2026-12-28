/*
 * mosaic.cpp: A puzzle based on a square grid, with some of the tiles
 * having clues as to how many black squares are around them.
 * The purpose of the game is to find what should be on all tiles (black or
 * unmarked).
 *
 * The game is also known as: ArtMosaico, Count and Darken, Cuenta Y Sombrea,
 * Fill-a-Pix, Fill-In, Komsu Karala, Magipic, Majipiku, Mosaico, Mosaik,
 * Mozaiek, Nampre Puzzle, Nurie-Puzzle, Oekaki-Pix, Voisimage.
 *
 * Implementation is loosely based on https://github.com/mordechaim/Mosaic, UI
 * interaction is based on the range puzzle in the collection.
 */

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace puzzles::mosaic_game {

constexpr int kDefaultSize = 10;
constexpr bool kDefaultAggressiveness = true;
constexpr int kMaxTiles = 10000;
constexpr const char *kMaxTilesError = "Maximum size is 10000 tiles";
constexpr int kDefaultTileSize = 32;
constexpr float kFlashTime = 0.5f;

enum Colour {
    COL_BACKGROUND = 0,
    COL_UNMARKED,
    COL_GRID,
    COL_MARKED,
    COL_BLANK,
    COL_TEXT_SOLVED,
    COL_ERROR,
    COL_CURSOR,
    NCOLOURS,
    COL_TEXT_DARK = COL_MARKED,
    COL_TEXT_LIGHT = COL_BLANK
};

enum CellState {
    STATE_UNMARKED = 0,
    STATE_MARKED = 1,
    STATE_BLANK = 2,
    STATE_SOLVED = 4,
    STATE_ERROR = 8,
    STATE_UNMARKED_ERROR = STATE_ERROR | STATE_UNMARKED,
    STATE_MARKED_ERROR = STATE_ERROR | STATE_MARKED,
    STATE_BLANK_ERROR = STATE_ERROR | STATE_BLANK,
    STATE_BLANK_SOLVED = STATE_SOLVED | STATE_BLANK,
    STATE_MARKED_SOLVED = STATE_MARKED | STATE_SOLVED,
    STATE_OK_NUM = STATE_BLANK | STATE_MARKED
};

/* Extra flags in DrawState entries, not in main game state */
constexpr int DRAWFLAG_CURSOR    = 0x100;
constexpr int DRAWFLAG_CURSOR_U  = 0x200;
constexpr int DRAWFLAG_CURSOR_L  = 0x400;
constexpr int DRAWFLAG_CURSOR_UL = 0x800;
constexpr int DRAWFLAG_MARGIN_R  = 0x1000;
constexpr int DRAWFLAG_MARGIN_D  = 0x2000;

struct Params : Cloneable<Params, GameParams> {
    int width = kDefaultSize;
    int height = kDefaultSize;
    bool aggressive = kDefaultAggressiveness;

    Params() = default;
    Params(int w, int h, bool agg) : width(w), height(h), aggressive(agg) {}
};

struct BoardCell {
    signed char clue = -1;
    bool shown = false;
};

struct BoardState {
    Grid2D<BoardCell> actual_board;
};

struct SolutionCell {
    signed char cell = 0;
    bool solved = false;
    bool needed = false;
};

struct DescCell {
    char clue = 0;
    bool shown = false;
    bool value = false;
    bool full = false;
    bool empty = false;
};

struct State : Cloneable<State, GameState> {
    bool cheating = false;
    int not_completed_clues = 0;
    int width = 0;
    int height = 0;
    Grid2D<char> cells_contents;
    std::shared_ptr<BoardState> board;
};

struct UI : GameUI {
    bool solved = false;
    bool in_progress = false;
    int last_x = -1;
    int last_y = -1;
    int last_state = 0;
    int cur_x = 0;
    int cur_y = 0;
    bool cur_visible = false;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    Grid2D<int> state;

    int coord_from_cell(int d) const noexcept {
        return (d * tilesize) + tilesize / 2 - 1;
    }
};

namespace {

MoveResult move_cursor_result(int button, int &x, int &y, int maxw, int maxh,
                              bool wrap, bool *visible) {
    char *r = move_cursor(button, &x, &y, maxw, maxh, wrap, visible);
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    return MoveResult::none();
}

bool get_pixel(const Grid2D<unsigned char> &image, int x, int y) noexcept {
    return image.in_bounds(x, y) ? (image(x, y) != 0) : false;
}

void populate_cell(const Grid2D<unsigned char> &image, int x, int y, bool edge, DescCell &desc) {
    int w = image.width();
    int h = image.height();
    int clue = 0;
    bool x_edge = false;
    bool y_edge = false;

    if (edge) {
        if (x > 0) {
            clue += get_pixel(image, x - 1, y);
            if (y > 0) clue += get_pixel(image, x - 1, y - 1);
            if (y < h - 1) clue += get_pixel(image, x - 1, y + 1);
        } else {
            x_edge = true;
        }
        if (y > 0) {
            clue += get_pixel(image, x, y - 1);
        } else {
            y_edge = true;
        }
        if (x < w - 1) {
            clue += get_pixel(image, x + 1, y);
            if (y > 0) clue += get_pixel(image, x + 1, y - 1);
            if (y < h - 1) clue += get_pixel(image, x + 1, y + 1);
        } else {
            x_edge = true;
        }
        if (y < h - 1) {
            clue += get_pixel(image, x, y + 1);
        } else {
            y_edge = true;
        }
    } else {
        clue += get_pixel(image, x - 1, y - 1);
        clue += get_pixel(image, x - 1, y);
        clue += get_pixel(image, x - 1, y + 1);
        clue += get_pixel(image, x, y - 1);
        clue += get_pixel(image, x, y + 1);
        clue += get_pixel(image, x + 1, y - 1);
        clue += get_pixel(image, x + 1, y);
        clue += get_pixel(image, x + 1, y + 1);
    }

    desc.value = get_pixel(image, x, y);
    clue += desc.value;
    if (clue == 0) {
        desc.empty = true;
        desc.full = false;
    } else {
        desc.empty = false;
        desc.full = false;
        if (clue == 9) {
            desc.full = true;
        } else if (edge && ((x_edge && y_edge && clue == 4) ||
                            ((x_edge || y_edge) && clue == 6))) {
            desc.full = true;
        }
    }
    desc.shown = true;
    desc.clue = static_cast<char>(clue);
}

void count_around(const Grid2D<SolutionCell> &sol, int x, int y,
                  int &marked, int &blank, int &total) {
    total = blank = marked = 0;
    for (int i = -1; i <= 1; ++i) {
        for (int j = -1; j <= 1; ++j) {
            if (sol.in_bounds(x + i, y + j)) {
                ++total;
                const auto &curr = sol(x + i, y + j);
                if ((curr.cell & STATE_BLANK) != 0)
                    ++blank;
                else if ((curr.cell & STATE_MARKED) != 0)
                    ++marked;
            }
        }
    }
}

void count_around_state(const State &state, int x, int y,
                        int &marked, int &blank, int &total) {
    total = blank = marked = 0;
    for (int i = -1; i <= 1; ++i) {
        for (int j = -1; j <= 1; ++j) {
            if (state.cells_contents.in_bounds(x + i, y + j)) {
                ++total;
                char curr = state.cells_contents(x + i, y + j);
                if ((curr & STATE_BLANK) != 0)
                    ++blank;
                else if ((curr & STATE_MARKED) != 0)
                    ++marked;
            }
        }
    }
}

void mark_around(Grid2D<SolutionCell> &sol, int x, int y, signed char mark) {
    for (int i = -1; i <= 1; ++i) {
        for (int j = -1; j <= 1; ++j) {
            if (sol.in_bounds(x + i, y + j)) {
                auto &curr = sol(x + i, y + j);
                if (curr.cell == STATE_UNMARKED)
                    curr.cell = mark;
            }
        }
    }
}

char solve_cell(const Grid2D<DescCell> *desc, const Grid2D<BoardCell> *board,
                Grid2D<SolutionCell> &sol, int x, int y) {
    DescCell curr{};
    if (desc) {
        curr = (*desc)(x, y);
    } else {
        const auto &bc = (*board)(x, y);
        curr.shown = bc.shown;
        curr.clue = bc.clue;
        curr.full = false;
        curr.empty = false;
    }

    auto &sc = sol(x, y);
    if (sc.solved)
        return 0;

    int marked = 0, total = 0, blank = 0;
    count_around(sol, x, y, marked, blank, total);

    if (curr.full && curr.shown) {
        sc.solved = true;
        if (marked + blank < total)
            sc.needed = true;
        mark_around(sol, x, y, STATE_MARKED);
        return 1;
    }
    if (curr.empty && curr.shown) {
        sc.solved = true;
        if (marked + blank < total)
            sc.needed = true;
        mark_around(sol, x, y, STATE_BLANK);
        return 1;
    }
    if (curr.shown) {
        if (!sc.solved) {
            if (marked == curr.clue) {
                sc.solved = true;
                if (total != marked + blank)
                    sc.needed = true;
                mark_around(sol, x, y, STATE_BLANK);
            } else if (curr.clue == (total - blank)) {
                sc.solved = true;
                if (total != marked + blank)
                    sc.needed = true;
                mark_around(sol, x, y, STATE_MARKED);
            } else if (total == marked + blank) {
                return -1;
            } else {
                return 0;
            }
            return 1;
        }
        return 0;
    } else if (total == marked + blank) {
        sc.solved = true;
        return 1;
    } else {
        return 0;
    }
}

bool solve_check(const Params &params, const Grid2D<DescCell> &desc,
                 Random *rs, Grid2D<SolutionCell> *sol_return) {
    int board_size = params.height * params.width;
    Grid2D<SolutionCell> sol(params.width, params.height);

    std::vector<std::pair<int, int>> needed;
    for (int y = 0; y < params.height; ++y) {
        for (int x = 0; x < params.width; ++x) {
            if (desc(x, y).shown)
                needed.emplace_back(x, y);
        }
    }
    std::reverse(needed.begin(), needed.end());

    int shown = static_cast<int>(needed.size());
    if (rs && shown > 0)
        rs->shuffle(std::span<std::pair<int, int>>(needed));

    bool made_progress = true, error = false;
    int solved = 0;
    while (solved < shown && made_progress && !error) {
        made_progress = false;
        for (const auto &[nx, ny] : needed) {
            char curr = solve_cell(&desc, nullptr, sol, nx, ny);
            if (curr < 0) {
                error = true;
                break;
            }
            if (curr > 0) {
                ++solved;
                made_progress = true;
            }
        }
    }

    solved = 0;
    if (made_progress) {
        for (int i = 0; i < board_size; ++i) {
            if ((sol[i].cell & (STATE_MARKED | STATE_BLANK)) > 0)
                ++solved;
        }
    }
    if (sol_return)
        *sol_return = std::move(sol);
    return solved == board_size;
}

bool solve_game_actual(int width, int height, const Grid2D<BoardCell> &board,
                       Grid2D<SolutionCell> &sol_return) {
    int board_size = width * height;
    Grid2D<SolutionCell> sol(width, height);
    bool made_progress = true, error = false;
    int solved = 0;

    while (solved < board_size && made_progress && !error) {
        made_progress = false;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                char curr = solve_cell(nullptr, &board, sol, x, y);
                if (curr < 0) {
                    error = true;
                    break;
                }
                if (curr > 0)
                    made_progress = true;
                solved += curr;
            }
        }
    }
    sol_return = std::move(sol);
    return solved == board_size;
}

void hide_clues(const Params &params, Grid2D<DescCell> &desc, Random rs) {
    Grid2D<SolutionCell> sol;
    solve_check(params, desc, &rs, &sol);

    std::vector<std::pair<int, int>> needed;
    for (int y = 0; y < params.height; ++y) {
        for (int x = 0; x < params.width; ++x) {
            if (sol(x, y).needed && params.aggressive) {
                needed.emplace_back(x, y);
            } else if (!sol(x, y).needed) {
                desc(x, y).shown = false;
            }
        }
    }
    std::reverse(needed.begin(), needed.end());

    if (params.aggressive && !needed.empty()) {
        rs.shuffle(std::span<std::pair<int, int>>(needed));
        for (const auto &[nx, ny] : needed) {
            desc(nx, ny).shown = false;
            if (!solve_check(params, desc, nullptr, nullptr))
                desc(nx, ny).shown = true;
        }
    }
}

bool start_point_check(int size, const Grid2D<DescCell> &desc) {
    for (int i = 0; i < size; ++i) {
        if (desc[i].empty || desc[i].full)
            return true;
    }
    return false;
}

void generate_image(Random rs, Grid2D<unsigned char> &image) {
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            image(x, y) = static_cast<unsigned char>(rs.bits(1));
}

void update_board_state_around(State &state, int x, int y) {
    for (int i = -1; i <= 1; ++i) {
        for (int j = -1; j <= 1; ++j) {
            if (state.board->actual_board.in_bounds(x + i, y + j)) {
                const auto &curr = state.board->actual_board(x + i, y + j);
                if (curr.shown) {
                    char &curr_state = state.cells_contents(x + i, y + j);
                    int marked = 0, blank = 0, total = 0;
                    count_around_state(state, x + i, y + j, marked, blank, total);
                    if (curr.clue == marked && (total - marked - blank) == 0) {
                        curr_state &= STATE_MARKED | STATE_BLANK;
                        curr_state |= STATE_SOLVED;
                    } else if (curr.clue < marked || curr.clue > (total - blank)) {
                        curr_state &= STATE_MARKED | STATE_BLANK;
                        curr_state |= STATE_ERROR;
                    } else {
                        curr_state &= STATE_MARKED | STATE_BLANK;
                    }
                }
            }
        }
    }
}

void compute_drag_step(int src_x, int src_y, int x, int y,
                       int &dir_x, int &dir_y, int &diff) noexcept {
    if (src_x == x && src_y != y) {
        dir_x = 0;
        diff = src_y - y;
        if (diff < 0) {
            dir_y = -1;
            diff = -diff;
        } else {
            dir_y = 1;
        }
    } else {
        dir_y = 0;
        diff = src_x - x;
        if (diff < 0) {
            dir_x = -1;
            diff = -diff;
        } else {
            dir_x = 1;
        }
    }
}

void draw_cell(Drawing dr, int cell, int ts, signed char clue_val, int x, int y) {
    int start_x = ((x * ts) + ts / 2) - 1;
    int start_y = ((y * ts) + ts / 2) - 1;
    int color = COL_UNMARKED, text_color = COL_TEXT_DARK;

    {
        auto clip_guard = dr.scoped_clip(start_x - 1, start_y - 1, ts, ts);
        if (!(cell & DRAWFLAG_MARGIN_R))
            dr.rect(start_x - 1, start_y - 1, ts, 1,
                    (cell & (DRAWFLAG_CURSOR | DRAWFLAG_CURSOR_U)) ? COL_CURSOR : COL_GRID);
        if (!(cell & DRAWFLAG_MARGIN_D))
            dr.rect(start_x - 1, start_y - 1, 1, ts,
                    (cell & (DRAWFLAG_CURSOR | DRAWFLAG_CURSOR_L)) ? COL_CURSOR : COL_GRID);
        if (cell & DRAWFLAG_CURSOR_UL)
            dr.rect(start_x - 1, start_y - 1, 1, 1, COL_CURSOR);

        if (!(cell & (DRAWFLAG_MARGIN_R | DRAWFLAG_MARGIN_D))) {
            if (cell & STATE_MARKED) {
                color = COL_MARKED;
                text_color = COL_TEXT_LIGHT;
            } else if (cell & STATE_BLANK) {
                text_color = COL_TEXT_DARK;
                color = COL_BLANK;
            } else {
                text_color = COL_TEXT_DARK;
                color = COL_UNMARKED;
            }
            if (cell & STATE_ERROR)
                text_color = COL_ERROR;
            else if (cell & STATE_SOLVED)
                text_color = COL_TEXT_SOLVED;

            dr.rect(start_x, start_y, ts - 1, ts - 1, color);
            if (clue_val >= 0) {
                dr.text(start_x + ts / 2, start_y + ts / 2, FONT_VARIABLE,
                        ts * 3 / 5, ALIGN_VCENTRE | ALIGN_HCENTRE, text_color,
                        std::to_string(static_cast<int>(clue_val)));
            }
        }
    }

    dr.update(start_x - 1, start_y - 1, ts, ts);
}

} // namespace

class MosaicGame final : public Game {
public:
    const char *name() const override { return "Mosaic"; }
    const char *winhelp_topic() const override { return "games.mosaic"; }
    const char *htmlhelp_topic() const override { return "mosaic"; }
    int preferred_tilesize() const override { return kDefaultTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool wants_statusbar() const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(kDefaultSize, kDefaultSize, kDefaultAggressiveness);
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<int, 6> kSizes = {3, 5, 10, 15, 25, 50};
        static constexpr std::array<bool, 6> kAggressive = {true, true, true, true, true, false};
        std::vector<Preset> out;
        out.reserve(kSizes.size());
        for (std::size_t i = 0; i < kSizes.size(); ++i) {
            out.push_back({
                "Size: " + std::to_string(kSizes[i]) + "x" + std::to_string(kSizes[i]),
                std::make_unique<Params>(kSizes[i], kSizes[i], kAggressive[i])
            });
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &p = static_cast<Params &>(gp);
        std::string s(sv);
        const char *str = s.c_str();
        p.width = p.height = std::atoi(str);
        while (*str && std::isdigit(static_cast<unsigned char>(*str))) ++str;
        if (*str == 'x') {
            ++str;
            p.height = std::atoi(str);
            while (*str && std::isdigit(static_cast<unsigned char>(*str))) ++str;
        }
        if (*str == 'h') {
            ++str;
            p.aggressive = (std::atoi(str) != 0);
            while (*str && std::isdigit(static_cast<unsigned char>(*str))) ++str;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string ret = std::to_string(p.width) + "x" + std::to_string(p.height);
        if (full && p.aggressive != kDefaultAggressiveness)
            ret += "h" + std::to_string(p.aggressive ? 1 : 0);
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Height", p.height),
            ConfigField::integer("Width", p.width),
            ConfigField::boolean("Aggressive generation (longer)", p.aggressive),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            static_cast<int>(std::atol(cfg[1].sval.c_str())),
            static_cast<int>(std::atol(cfg[0].sval.c_str())),
            cfg[2].bval);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.height < 3 || p.width < 3)
            return "Minimal size is 3x3";
        if (p.height > kMaxTiles / p.width)
            return kMaxTilesError;
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        Grid2D<unsigned char> image(p.width, p.height, 0);
        Grid2D<DescCell> desc(p.width, p.height);
        bool valid = false;

        while (!valid) {
            generate_image(rs, image);
            for (int y = 0; y < p.height; ++y) {
                for (int x = 0; x < p.width; ++x) {
                    bool edge = (x * y == 0 || y == p.height - 1 || x == p.width - 1);
                    populate_cell(image, x, y, edge, desc(x, y));
                }
            }
            valid = start_point_check((p.height - 1) * (p.width - 1), desc);
            if (valid) {
                valid = solve_check(p, desc, &rs, nullptr);
                if (valid)
                    hide_clues(p, desc, rs);
            }
        }

        std::string compressed;
        compressed.reserve(static_cast<std::size_t>(p.width * p.height));
        char space_count = 'a' - 1;
        for (int y = 0; y < p.height; ++y) {
            for (int x = 0; x < p.width; ++x) {
                const auto &cell = desc(x, y);
                if (cell.shown) {
                    if (space_count >= 'a') {
                        compressed.push_back(space_count);
                        space_count = 'a' - 1;
                    }
                    compressed.push_back(static_cast<char>('0' + cell.clue));
                } else {
                    if (space_count < 'z') {
                        ++space_count;
                    } else {
                        compressed.push_back(space_count);
                        space_count = 'a';
                    }
                }
            }
        }
        if (space_count >= 'a')
            compressed.push_back(space_count);

        return compressed;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int size_dest = p.height * p.width;
        int length = 0;

        for (char c : desc) {
            if (c >= 'a' && c <= 'z') {
                length += c - 'a';
            } else if (c < '0' || c > '9') {
                return "Invalid character in game description";
            }
            ++length;
        }
        if (length != size_dest)
            return "Desc size mismatch";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto st = std::make_unique<State>();
        st->cheating = false;
        st->not_completed_clues = 0;
        st->width = p.width;
        st->height = p.height;
        st->cells_contents.resize(p.width, p.height, 0);
        st->board = std::make_shared<BoardState>();
        st->board->actual_board.resize(p.width, p.height);

        int dest_loc = 0;
        for (char c : desc) {
            if (c >= '0' && c <= '9') {
                st->board->actual_board[dest_loc].shown = true;
                st->not_completed_clues++;
                st->board->actual_board[dest_loc].clue = static_cast<signed char>(c - '0');
                ++dest_loc;
            } else {
                int total_spaces = (c != ' ') ? (c - 'a' + 1) : 1;
                for (int s = 0; s < total_spaces; ++s) {
                    st->board->actual_board[dest_loc].shown = false;
                    st->board->actual_board[dest_loc].clue = -1;
                    ++dest_loc;
                }
            }
        }
        return st;
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *, const char **error) const override {
        const auto &st = static_cast<const State &>(gs);
        Grid2D<SolutionCell> sol;
        if (!solve_game_actual(st.width, st.height, st.board->actual_board, sol)) {
            if (error) *error = "Could not solve this board";
            return std::nullopt;
        }

        int size = st.width * st.height;
        std::string ret;
        ret.reserve(static_cast<std::size_t>(size / 4 + 4));
        ret.push_back('s');

        int i = 0;
        while (i < size) {
            unsigned int curr_ret = 0;
            int bits = 0;
            while (bits < 8 && i < size) {
                curr_ret <<= 1;
                curr_ret |= (sol[i].cell == STATE_MARKED) ? 1u : 0u;
                ++i;
                ++bits;
            }
            curr_ret <<= (8 - bits);
            static constexpr char kHex[] = "0123456789abcdef";
            ret.push_back(kHex[(curr_ret >> 4) & 0xFu]);
            ret.push_back(kHex[curr_ret & 0xFu]);
        }
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        std::string out;
        out.reserve(static_cast<std::size_t>(st.height * (st.width * 3 + 1)));
        for (int y = 0; y < st.height; ++y) {
            for (int x = 0; x < st.width; ++x) {
                const auto &bc = st.board->actual_board(x, y);
                if (bc.shown) {
                    out.push_back('|');
                    out.push_back(static_cast<char>('0' + bc.clue));
                    out.push_back('|');
                } else {
                    out += "| |";
                }
            }
            out.push_back('\n');
        }
        return out;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cur_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &st = static_cast<const State &>(gs);
        if (IS_CURSOR_SELECT(button)) {
            if (!ui.cur_visible || st.not_completed_clues == 0)
                return "";
            char cell = st.cells_contents(ui.cur_x, ui.cur_y);
            switch (cell & STATE_OK_NUM) {
                case STATE_UNMARKED:
                    return button == CURSOR_SELECT ? "Black" : "White";
                case STATE_MARKED:
                    return button == CURSOR_SELECT ? "White" : "Empty";
                case STATE_BLANK:
                    return button == CURSOR_SELECT ? "Empty" : "Black";
            }
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        if (st.not_completed_clues == 0 && !IS_CURSOR_MOVE(button))
            return MoveResult::none();

        int src_x = ui.last_x, src_y = ui.last_y;
        int offset_x = x - (ds.tilesize / 2);
        int offset_y = y - (ds.tilesize / 2);
        int game_x = offset_x / ds.tilesize;
        int game_y = offset_y / ds.tilesize;

        if ((IS_MOUSE_DOWN(button) || IS_MOUSE_DRAG(button) || IS_MOUSE_RELEASE(button)) &&
            (offset_x < 0 || offset_y < 0))
            return MoveResult::none();

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            if (st.cells_contents.in_bounds(game_x, game_y)) {
                ui.last_state = st.cells_contents(game_x, game_y) & (STATE_BLANK | STATE_MARKED);
                ui.last_state = (ui.last_state + ((button == RIGHT_BUTTON) ? 2 : 1)) %
                                (STATE_BLANK | STATE_MARKED);
            }
            char move_type = (button == RIGHT_BUTTON) ? 'T' : 't';
            ui.cur_visible = false;
            if (st.cells_contents.in_bounds(game_x, game_y)) {
                ui.last_x = game_x;
                ui.last_y = game_y;
                return MoveResult::move(std::string(1, move_type) +
                                        std::to_string(game_x) + "," + std::to_string(game_y));
            }
            ui.last_x = -1;
            ui.last_y = -1;
            return MoveResult::none();
        } else if (button == LEFT_DRAG || button == RIGHT_DRAG ||
                   button == LEFT_RELEASE || button == RIGHT_RELEASE) {
            bool is_drag = (button == LEFT_DRAG || button == RIGHT_DRAG);
            char move_type = is_drag ? 'd' : 'e';
            ui.cur_visible = false;
            if (st.cells_contents.in_bounds(game_x, game_y) &&
                ui.last_x >= 0 && ui.last_y >= 0 &&
                (game_y == ui.last_y || game_x == ui.last_x)) {
                std::string move_desc = std::string(1, move_type) +
                    std::to_string(game_x) + "," + std::to_string(game_y) + "," +
                    std::to_string(ui.last_x) + "," + std::to_string(ui.last_y) + "," +
                    std::to_string(ui.last_state);

                int dir_x = 0, dir_y = 0, diff = 0;
                compute_drag_step(src_x, src_y, game_x, game_y, dir_x, dir_y, diff);
                bool changed = false;
                for (int i = 0; i < diff; ++i) {
                    int cx = game_x + dir_x * i;
                    int cy = game_y + dir_y * i;
                    if (st.cells_contents.in_bounds(cx, cy) &&
                        (st.cells_contents(cx, cy) & STATE_OK_NUM) == 0 &&
                        ui.last_state > 0) {
                        changed = true;
                        break;
                    }
                }
                if (is_drag) {
                    ui.last_x = game_x;
                    ui.last_y = game_y;
                }
                if (changed)
                    return MoveResult::move(std::move(move_desc));
            } else {
                ui.last_x = -1;
                ui.last_y = -1;
            }
            return MoveResult::none();
        } else if (IS_CURSOR_MOVE(button)) {
            return move_cursor_result(button, ui.cur_x, ui.cur_y,
                                      st.width, st.height, false, &ui.cur_visible);
        } else if (IS_CURSOR_SELECT(button)) {
            if (!ui.cur_visible) {
                ui.cur_x = 0;
                ui.cur_y = 0;
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
            char move_type = (button == CURSOR_SELECT2) ? 'T' : 't';
            return MoveResult::move(std::string(1, move_type) +
                                    std::to_string(ui.cur_x) + "," + std::to_string(ui.cur_y));
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &st = static_cast<const State &>(gs);
        auto new_state = std::make_unique<State>(st);
        if (move.empty())
            return nullptr;

        std::string mstr(move);
        const char *p = mstr.c_str();
        char move_type = *p++;
        int nparams = 0;
        if (move_type == 't' || move_type == 'T')
            nparams = 2;
        else if (move_type == 'd' || move_type == 'e')
            nparams = 5;

        std::array<int, 5> move_params{};
        for (int i = 0; i < nparams; ++i) {
            move_params[i] = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
            if (i + 1 < nparams) {
                if (*p != ',')
                    return nullptr;
                ++p;
            }
        }

        if (move_type == 't' || move_type == 'T') {
            int steps = (move_type == 'T') ? 2 : 1;
            int x = move_params[0], y = move_params[1];
            if (x == -1 || y == -1)
                return new_state;
            if (!new_state->cells_contents.in_bounds(x, y))
                return nullptr;
            char &cell = new_state->cells_contents(x, y);
            if (cell >= STATE_OK_NUM)
                cell &= STATE_OK_NUM;
            cell = static_cast<char>((cell + steps) % STATE_OK_NUM);
            update_board_state_around(*new_state, x, y);
        } else if (move_type == 's') {
            new_state->not_completed_clues = 0;
            new_state->cheating = true;
            int size = st.height * st.width;
            int sol_location = 0;
            int bits = 0;
            std::size_t i = 1;
            while (i < mstr.size()) {
                unsigned int sol_value = 0;
                while (bits < 8 && i < mstr.size()) {
                    sol_value <<= 4;
                    char sol_char = mstr[i];
                    if (sol_char >= '0' && sol_char <= '9')
                        sol_value |= static_cast<unsigned int>(sol_char - '0');
                    else
                        sol_value |= static_cast<unsigned int>((sol_char - 'a') + 10);
                    bits += 4;
                    ++i;
                }
                while (bits > 0 && sol_location < size) {
                    new_state->cells_contents[sol_location] =
                        (sol_value & 0x80) ? STATE_MARKED_SOLVED : STATE_BLANK_SOLVED;
                    sol_value <<= 1;
                    --bits;
                    ++sol_location;
                }
            }
            return new_state;
        } else if (move_type == 'd' || move_type == 'e') {
            int x = move_params[0], y = move_params[1];
            int src_x = move_params[2], src_y = move_params[3];
            int last_state = move_params[4];
            int dir_x = 0, dir_y = 0, diff = 0;
            compute_drag_step(src_x, src_y, x, y, dir_x, dir_y, diff);
            for (int i = 0; i < diff; ++i) {
                int cx = x + dir_x * i;
                int cy = y + dir_y * i;
                if (!new_state->cells_contents.in_bounds(cx, cy))
                    return nullptr;
                char &cell = new_state->cells_contents(cx, cy);
                if ((cell & STATE_OK_NUM) == 0) {
                    cell = static_cast<char>(last_state);
                    update_board_state_around(*new_state, cx, cy);
                }
            }
        }

        int clues_left = 0;
        for (int y = 0; y < st.height; ++y) {
            for (int x = 0; x < st.width; ++x) {
                if (new_state->board->actual_board(x, y).shown &&
                    (new_state->cells_contents(x, y) & STATE_SOLVED) == 0) {
                    ++clues_left;
                }
            }
        }
        new_state->not_completed_clues = clues_left;
        return new_state;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        x = (p.width + 1) * tilesize;
        y = (p.height + 1) * tilesize;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3];
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND]  = {bg[0], bg[1], bg[2]};
        ret[COL_GRID]        = {0.0f, 102 / 255.0f, 99 / 255.0f};
        ret[COL_ERROR]       = {1.0f, 0.0f, 0.0f};
        ret[COL_BLANK]       = {236 / 255.0f, 236 / 255.0f, 236 / 255.0f};
        ret[COL_MARKED]      = {20 / 255.0f, 20 / 255.0f, 20 / 255.0f};
        ret[COL_UNMARKED]    = {148 / 255.0f, 196 / 255.0f, 190 / 255.0f};
        ret[COL_TEXT_SOLVED] = {100 / 255.0f, 100 / 255.0f, 100 / 255.0f};
        ret[COL_CURSOR]      = {255 / 255.0f, 200 / 255.0f, 200 / 255.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->state.resize(st.width + 1, st.height + 1, -1);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        bool flashing = (flashtime > 0.0f &&
                         (flashtime <= kFlashTime / 3.0f || flashtime > 2.0f * kFlashTime / 3.0f));

        for (int y = 0; y <= st.height; ++y) {
            for (int x = 0; x <= st.width; ++x) {
                bool inbounds = (x < st.width && y < st.height);
                int cell = inbounds ? st.cells_contents(x, y) : 0;
                if (x == st.width) cell |= DRAWFLAG_MARGIN_R;
                if (y == st.height) cell |= DRAWFLAG_MARGIN_D;
                if (flashing) cell ^= (STATE_BLANK | STATE_MARKED);
                if (ui.cur_visible) {
                    if (ui.cur_x == x && ui.cur_y == y) cell |= DRAWFLAG_CURSOR;
                    if (ui.cur_x == x - 1 && ui.cur_y == y) cell |= DRAWFLAG_CURSOR_L;
                    if (ui.cur_x == x && ui.cur_y == y - 1) cell |= DRAWFLAG_CURSOR_U;
                    if (ui.cur_x == x - 1 && ui.cur_y == y - 1) cell |= DRAWFLAG_CURSOR_UL;
                }

                signed char clue_val = -1;
                if (inbounds && st.board->actual_board(x, y).shown)
                    clue_val = st.board->actual_board(x, y).clue;

                if (ds.state(x, y) != cell) {
                    draw_cell(dr, cell, ds.tilesize, clue_val, x, y);
                    ds.state(x, y) = cell;
                }
            }
        }

        if (st.not_completed_clues == 0 && !st.cheating)
            dr.status_bar("COMPLETED!");
        else if (st.not_completed_clues == 0 && st.cheating)
            dr.status_bar("Auto solved");
        else
            dr.status_bar("Clues left: " + std::to_string(st.not_completed_clues));
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs, int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.cheating && oldst.not_completed_clues > 0 && newst.not_completed_clues == 0)
            return kFlashTime;
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cur_visible) {
            *x = ds.coord_from_cell(ui.cur_x);
            *y = ds.coord_from_cell(ui.cur_y);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).not_completed_clues == 0 ? +1 : 0;
    }
};

} // namespace puzzles::mosaic_game

PUZZLES_REGISTER_GAME(mosaic, puzzles::mosaic_game::MosaicGame)
