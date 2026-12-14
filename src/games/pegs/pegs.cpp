/*
 * pegs.cpp: the classic Peg Solitaire game.
 */

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace puzzles::pegs_game {

constexpr unsigned char kGridHole = 0;
constexpr unsigned char kGridPeg  = 1;
constexpr unsigned char kGridObst = 2;

constexpr int kGridCursor  = 10;
constexpr int kGridJumping = 20;

constexpr int kPreferredTileSize = 33;
constexpr float kFlashFrame = 0.13f;

enum Colour {
    COL_BACKGROUND,
    COL_HIGHLIGHT,
    COL_LOWLIGHT,
    COL_PEG,
    COL_CURSOR,
    NCOLOURS
};

enum BoardType {
    TYPE_CROSS,
    TYPE_OCTAGON,
    TYPE_RANDOM,
    TYPECOUNT
};

constexpr std::array<const char *, TYPECOUNT> kTitleTypes = {"Cross", "Octagon", "Random"};
constexpr std::array<const char *, TYPECOUNT> kLowerTypes = {"cross", "octagon", "random"};
constexpr const char *kTypeConfig = ":Cross:Octagon:Random";

struct Params : Cloneable<Params, GameParams> {
    int w = 7;
    int h = 7;
    int type = TYPE_CROSS;

    Params() = default;
    Params(int w_, int h_, int type_) : w(w_), h(h_), type(type_) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    bool completed = false;
    Grid2D<unsigned char> grid;
};

struct UI : GameUI {
    bool dragging = false;
    int sx = 0, sy = 0;
    int dx = 0, dy = 0;
    int cur_x = 0, cur_y = 0;
    bool cur_visible = false;
    bool cur_jumping = false;
};

struct DrawState : GameDrawState {
    ::drawing *dr = nullptr;
    int tilesize = 0;
    blitter *drag_background = nullptr;
    bool dragging = false;
    int dragx = 0, dragy = 0;
    int w = 0, h = 0;
    Grid2D<unsigned char> grid;
    bool started = false;
    int bgcolour = -1;

    ~DrawState() override {
        if (drag_background)
            blitter_free(dr, drag_background);
    }

    int border() const noexcept { return tilesize / 2; }
    int highlight_w() const noexcept { return tilesize / 16; }
    int coord(int c) const noexcept { return border() + c * tilesize; }
    int from_coord(int c) const noexcept { return (c + tilesize - border()) / tilesize - 1; }
};

namespace {

struct Move {
    int x = 0, y = 0, dx = 0, dy = 0;

    bool operator<(const Move &o) const noexcept {
        return std::tie(y, x, dy, dx) < std::tie(o.y, o.x, o.dy, o.dx);
    }
};

using MoveBuckets = std::array<std::set<Move>, 3>;

void update_moves(const Grid2D<unsigned char> &grid, int x, int y, MoveBuckets &by_cost) {
    int w = grid.width(), h = grid.height();

    for (int dir = 0; dir < 4; ++dir) {
        int dx = (dir & 1) ? 0 : dir - 1;
        int dy = (dir & 1) ? dir - 2 : 0;
        assert(std::abs(dx) + std::abs(dy) == 1);

        for (int pos = 0; pos < 3; ++pos) {
            Move move{x - pos * dx, y - pos * dy, dx, dy};

            if (move.x < 0 || move.x >= w || move.y < 0 || move.y >= h)
                continue;
            if (move.x + 2 * dx < 0 || move.x + 2 * dx >= w ||
                move.y + 2 * dy < 0 || move.y + 2 * dy >= h)
                continue;

            int v1 = grid(move.x, move.y);
            int v2 = grid(move.x + dx, move.y + dy);
            int v3 = grid(move.x + 2 * dx, move.y + 2 * dy);
            if (v1 == kGridPeg && v2 != kGridPeg && v3 != kGridPeg) {
                int cost = (v2 == kGridObst) + (v3 == kGridObst);
                for (int c = 0; c < 3; ++c) {
                    if (c == cost)
                        by_cost[c].insert(move);
                    else
                        by_cost[c].erase(move);
                }
            } else {
                for (auto &bucket : by_cost)
                    bucket.erase(move);
            }
        }
    }
}

void pegs_genmoves(Grid2D<unsigned char> &grid, Random rs) {
    int w = grid.width(), h = grid.height();
    MoveBuckets by_cost;

    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (grid(x, y) == kGridPeg)
                update_moves(grid, x, y, by_cost);

    int nmoves = 0;
    while (true) {
        int maxcost = (nmoves < w * h / 2) ? 2 : 1;
        int chosen_cost = -1;
        for (int c = 0; c <= maxcost; ++c) {
            if (!by_cost[c].empty()) {
                chosen_cost = c;
                break;
            }
        }
        if (chosen_cost < 0)
            break;

        const auto &bucket = by_cost[chosen_cost];
        std::size_t idx = static_cast<std::size_t>(rs.upto(static_cast<unsigned long>(bucket.size())));
        Move move = *std::next(bucket.begin(), static_cast<std::ptrdiff_t>(idx));

        grid(move.x, move.y) = kGridHole;
        grid(move.x + move.dx, move.y + move.dy) = kGridPeg;
        grid(move.x + 2 * move.dx, move.y + 2 * move.dy) = kGridPeg;

        for (int i = 0; i <= 2; ++i)
            update_moves(grid, move.x + i * move.dx, move.y + i * move.dy, by_cost);

        nmoves++;
    }
}

void pegs_generate(Grid2D<unsigned char> &grid, Random rs) {
    int w = grid.width(), h = grid.height();
    while (true) {
        grid.fill(kGridObst);
        grid(w / 2, h / 2) = kGridPeg;
        pegs_genmoves(grid, rs);

        int extremes = 0;
        for (int y = 0; y < h; ++y) {
            if (grid(0, y) != kGridObst) extremes |= 1;
            if (grid(w - 1, y) != kGridObst) extremes |= 2;
        }
        for (int x = 0; x < w; ++x) {
            if (grid(x, 0) != kGridObst) extremes |= 4;
            if (grid(x, h - 1) != kGridObst) extremes |= 8;
        }
        if (extremes == 15)
            break;
    }
}

void draw_tile(Drawing dr, const DrawState &ds, int x, int y, int v, int bgcolour) {
    int ts = ds.tilesize;
    bool cursor = false, jumping = false;

    if (bgcolour >= 0)
        dr.rect(x, y, ts, ts, bgcolour);

    if (v >= kGridJumping) {
        jumping = true;
        v -= kGridJumping;
    }
    if (v >= kGridCursor) {
        cursor = true;
        v -= kGridCursor;
    }

    if (v == kGridHole) {
        int bg = cursor ? COL_HIGHLIGHT : COL_LOWLIGHT;
        assert(!jumping);
        dr.circle(x + ts / 2, y + ts / 2, ts / 4, bg, bg);
    } else if (v == kGridPeg) {
        int bg = (cursor || jumping) ? COL_CURSOR : COL_PEG;
        dr.circle(x + ts / 2, y + ts / 2, ts / 3, bg, bg);
        bg = (!cursor || jumping) ? COL_PEG : COL_CURSOR;
        dr.circle(x + ts / 2, y + ts / 2, ts / 4, bg, bg);
    }

    dr.update(x, y, ts, ts);
}

} // namespace

class PegsGame final : public Game {
public:
    const char *name() const override { return "Pegs"; }
    const char *winhelp_topic() const override { return "games.pegs"; }
    const char *htmlhelp_topic() const override { return "pegs"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(7, 7, TYPE_CROSS);
    }

    std::vector<Preset> presets() const override {
        struct Spec { int w, h, type; };
        static constexpr std::array<Spec, 9> kPresets = {{
            {5, 7, TYPE_CROSS},
            {7, 7, TYPE_CROSS},
            {5, 9, TYPE_CROSS},
            {7, 9, TYPE_CROSS},
            {9, 9, TYPE_CROSS},
            {7, 7, TYPE_OCTAGON},
            {5, 5, TYPE_RANDOM},
            {7, 7, TYPE_RANDOM},
            {9, 9, TYPE_RANDOM},
        }};
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &s : kPresets) {
            std::string title = kTitleTypes[s.type];
            if (s.type == TYPE_CROSS || s.type == TYPE_RANDOM)
                title += " " + std::to_string(s.w) + "x" + std::to_string(s.h);
            out.push_back({std::move(title), std::make_unique<Params>(s.w, s.h, s.type)});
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
        for (int i = 0; i < TYPECOUNT; ++i)
            if (std::strcmp(p, kLowerTypes[i]) == 0)
                params.type = i;
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string out = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (full) {
            assert(p.type >= 0 && p.type < TYPECOUNT);
            out += kLowerTypes[p.type];
        }
        return out;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::choices("Board type", kTypeConfig, p.type),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[2].selected);
    }

    const char *validate_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (full && (p.w <= 3 || p.h <= 3))
            return "Width and height must both be greater than three";
        if (p.w < 1 || p.h < 1)
            return "Width and height must both be at least one";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";

        if (full && p.type == TYPE_CROSS) {
            if (!((p.w == 9 && p.h == 5) ||
                  (p.w == 5 && p.h == 9) ||
                  (p.w == 9 && p.h == 9) ||
                  (p.w == 7 && p.h == 5) ||
                  (p.w == 5 && p.h == 7) ||
                  (p.w == 9 && p.h == 7) ||
                  (p.w == 7 && p.h == 9) ||
                  (p.w == 7 && p.h == 7)))
                return "This board type is only supported at 5x7, 5x9, 7x7, 7x9, and 9x9";
        }

        if (full && p.type == TYPE_OCTAGON) {
            if (p.w != 7 || p.h != 7)
                return "This board type is only supported at 7x7";
        }
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h;
        Grid2D<unsigned char> grid(w, h, kGridObst);

        if (p.type == TYPE_RANDOM) {
            pegs_generate(grid, rs);
        } else {
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    unsigned char v = kGridObst;
                    int cx = std::abs(x - w / 2);
                    int cy = std::abs(y - h / 2);
                    if (p.type == TYPE_CROSS) {
                        if (cx == 0 && cy == 0) v = kGridHole;
                        else if (cx > 1 && cy > 1) v = kGridObst;
                        else v = kGridPeg;
                    } else if (p.type == TYPE_OCTAGON) {
                        if (cx + cy > 1 + std::max(w, h) / 2) v = kGridObst;
                        else v = kGridPeg;
                    }
                    grid(x, y) = v;
                }
            }

            if (p.type == TYPE_OCTAGON) {
                switch (rs.upto(3)) {
                    case 0: {
                        int dx = static_cast<int>(rs.upto(2)) * 2 - 1;
                        int dy = static_cast<int>(rs.upto(2)) * 2 - 1;
                        if (rs.upto(2)) dy *= 3;
                        else dx *= 3;
                        grid(3 + dx, 3 + dy) = kGridHole;
                        break;
                    }
                    case 1: {
                        int dx = 2 * (static_cast<int>(rs.upto(2)) * 2 - 1);
                        int dy = 0;
                        if (!rs.upto(2)) { dy = dx; dx = 0; }
                        grid(3 + dx, 3 + dy) = kGridHole;
                        break;
                    }
                    default: {
                        int dx = static_cast<int>(rs.upto(2)) * 2 - 1;
                        int dy = 0;
                        if (!rs.upto(2)) { dy = dx; dx = 0; }
                        grid(3 + dx, 3 + dy) = kGridHole;
                        break;
                    }
                }
            }
        }

        std::string ret;
        ret.reserve(static_cast<std::size_t>(w * h));
        for (int i = 0; i < w * h; ++i)
            ret.push_back(grid[i] == kGridPeg ? 'P' : grid[i] == kGridHole ? 'H' : 'O');
        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::size_t len = static_cast<std::size_t>(p.w) * static_cast<std::size_t>(p.h);
        if (desc.size() != len)
            return "Game description is wrong length";
        int npeg = 0, nhole = 0;
        for (char c : desc) {
            if (c == 'P') ++npeg;
            else if (c == 'H') ++nhole;
            else if (c != 'O') return "Invalid character in game description";
        }
        if (npeg < 2) return "Too few pegs in game description";
        if (nhole < 1) return "Too few holes in game description";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto st = std::make_unique<State>();
        st->w = p.w;
        st->h = p.h;
        st->grid.resize(p.w, p.h, kGridObst);
        for (int i = 0; i < p.w * p.h; ++i) {
            char c = desc[static_cast<std::size_t>(i)];
            st->grid[i] = (c == 'P') ? kGridPeg : (c == 'H') ? kGridHole : kGridObst;
        }
        return st;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        std::string ret;
        ret.reserve(static_cast<std::size_t>((st.w + 1) * st.h));
        for (int y = 0; y < st.h; ++y) {
            for (int x = 0; x < st.w; ++x) {
                unsigned char v = st.grid(x, y);
                ret.push_back(v == kGridHole ? '-' : v == kGridPeg ? '*' : ' ');
            }
            ret.push_back('\n');
        }
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ui = std::make_unique<UI>();
        ui->cur_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        for (int x = 0; x < st.w; ++x) {
            for (int y = 0; y < st.h; ++y) {
                unsigned char v = st.grid(x, y);
                if (v == kGridPeg || v == kGridHole) {
                    ui->cur_x = x;
                    ui->cur_y = y;
                    return ui;
                }
            }
        }
        assert(!"new_ui found nowhere for cursor");
        return ui;
    }

    void changed_state(GameUI &gui, const GameState &, const GameState &) const override {
        auto &ui = static_cast<UI &>(gui);
        ui.dragging = false;
        ui.cur_jumping = false;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &st = static_cast<const State &>(gs);
        if (IS_CURSOR_SELECT(button)) {
            if (!ui.cur_visible) return "";
            if (ui.cur_jumping) return "Cancel";
            if (st.grid(ui.cur_x, ui.cur_y) == kGridPeg) return "Select";
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int w = st.w, h = st.h;

        if (button == LEFT_BUTTON) {
            assert(!ui.dragging);
            int tx = ds.from_coord(x);
            int ty = ds.from_coord(y);
            if (tx >= 0 && tx < w && ty >= 0 && ty < h) {
                switch (st.grid(tx, ty)) {
                    case kGridPeg:
                        ui.dragging = true;
                        ui.sx = tx;
                        ui.sy = ty;
                        ui.dx = x;
                        ui.dy = y;
                        ui.cur_visible = false;
                        ui.cur_jumping = false;
                        return MoveResult::ui_update();
                    case kGridHole:
                        return MoveResult::no_effect();
                    case kGridObst:
                    default:
                        return MoveResult::unused();
                }
            }
        } else if (button == LEFT_DRAG && ui.dragging) {
            ui.dx = x;
            ui.dy = y;
            return MoveResult::ui_update();
        } else if (button == LEFT_RELEASE && ui.dragging) {
            ui.dragging = false;
            int tx = ds.from_coord(x);
            int ty = ds.from_coord(y);
            if (tx < 0 || tx >= w || ty < 0 || ty >= h)
                return MoveResult::ui_update();
            int dx = tx - ui.sx;
            int dy = ty - ui.sy;
            if (std::max(std::abs(dx), std::abs(dy)) != 2 ||
                std::min(std::abs(dx), std::abs(dy)) != 0)
                return MoveResult::ui_update();
            dx /= 2;
            dy /= 2;
            if (st.grid(tx, ty) != kGridHole ||
                st.grid(tx - dx, ty - dy) != kGridPeg ||
                st.grid(ui.sx, ui.sy) != kGridPeg)
                return MoveResult::ui_update();
            return MoveResult::move(std::to_string(ui.sx) + "," + std::to_string(ui.sy) +
                                    "-" + std::to_string(tx) + "," + std::to_string(ty));
        } else if (IS_CURSOR_MOVE(button)) {
            if (!ui.cur_jumping) {
                int cx = ui.cur_x, cy = ui.cur_y;
                move_cursor(button, &cx, &cy, w, h, false, nullptr);
                ui.cur_visible = true;
                if (st.grid(cx, cy) == kGridHole || st.grid(cx, cy) == kGridPeg) {
                    ui.cur_x = cx;
                    ui.cur_y = cy;
                }
                return MoveResult::ui_update();
            } else {
                assert(st.grid(ui.cur_x, ui.cur_y) == kGridPeg);
                int dx = (button == CURSOR_RIGHT) ? 1 : (button == CURSOR_LEFT) ? -1 : 0;
                int dy = (button == CURSOR_DOWN) ? 1 : (button == CURSOR_UP) ? -1 : 0;
                int mx = ui.cur_x + dx, my = ui.cur_y + dy;
                int jx = mx + dx, jy = my + dy;

                ui.cur_jumping = false;
                if (jx >= 0 && jy >= 0 && jx < w && jy < h &&
                    st.grid(mx, my) == kGridPeg && st.grid(jx, jy) == kGridHole) {
                    std::string m = std::to_string(ui.cur_x) + "," + std::to_string(ui.cur_y) +
                                    "-" + std::to_string(jx) + "," + std::to_string(jy);
                    ui.cur_x = jx;
                    ui.cur_y = jy;
                    return MoveResult::move(std::move(m));
                }
                return MoveResult::ui_update();
            }
        } else if (IS_CURSOR_SELECT(button)) {
            if (!ui.cur_visible) {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
            if (ui.cur_jumping) {
                ui.cur_jumping = false;
                return MoveResult::ui_update();
            }
            if (st.grid(ui.cur_x, ui.cur_y) == kGridPeg) {
                ui.cur_jumping = true;
                return MoveResult::ui_update();
            }
            return MoveResult::no_effect();
        }

        return MoveResult::unused();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &st = static_cast<const State &>(gs);
        int w = st.w, h = st.h;
        int sx = 0, sy = 0, tx = 0, ty = 0;
        std::string mstr(move);
        if (std::sscanf(mstr.c_str(), "%d,%d-%d,%d", &sx, &sy, &tx, &ty) == 4) {
            if (sx < 0 || sx >= w || sy < 0 || sy >= h) return nullptr;
            if (tx < 0 || tx >= w || ty < 0 || ty >= h) return nullptr;
            int dx = tx - sx, dy = ty - sy;
            if (std::max(std::abs(dx), std::abs(dy)) != 2 ||
                std::min(std::abs(dx), std::abs(dy)) != 0)
                return nullptr;
            int mx = sx + dx / 2, my = sy + dy / 2;
            if (st.grid(sx, sy) != kGridPeg ||
                st.grid(mx, my) != kGridPeg ||
                st.grid(tx, ty) != kGridHole)
                return nullptr;

            auto ret = std::make_unique<State>(st);
            ret->grid(sx, sy) = kGridHole;
            ret->grid(mx, my) = kGridHole;
            ret->grid(tx, ty) = kGridPeg;

            if (!ret->completed) {
                int count = static_cast<int>(std::count(ret->grid.begin(), ret->grid.end(), kGridPeg));
                if (count == 1)
                    ret->completed = true;
            }
            return ret;
        }
        return nullptr;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int border = tilesize / 2;
        x = tilesize * p.w + 2 * border;
        y = tilesize * p.h + 2 * border;
    }

    void set_size(Drawing dr, GameDrawState &gds, const GameParams &, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        ds.tilesize = tilesize;
        assert(tilesize > 0);
        assert(!ds.drag_background);
        ds.dr = dr.raw();
        ds.drag_background = blitter_new(dr.raw(), tilesize, tilesize);
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);
        ret[COL_PEG]    = {0.0f, 0.0f, 1.0f};
        ret[COL_CURSOR] = {0.5f, 0.5f, 1.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing dr, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->dr = dr.raw();
        ds->w = st.w;
        ds->h = st.h;
        ds->grid.resize(st.w, st.h, static_cast<unsigned char>(255));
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
        int hw = ds.highlight_w();

        int bgcolour = COL_BACKGROUND;
        if (flashtime > 0.0f) {
            int frame = static_cast<int>(flashtime / kFlashFrame);
            bgcolour = (frame % 2) ? COL_LOWLIGHT : COL_HIGHLIGHT;
        }

        if (ds.dragging) {
            assert(ds.drag_background);
            blitter_load(dr.raw(), ds.drag_background, ds.dragx, ds.dragy);
            dr.update(ds.dragx, ds.dragy, ts, ts);
            ds.dragging = false;
        }

        if (!ds.started) {
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    if (st.grid(x, y) != kGridObst) {
                        std::array<int, 6> coords = {
                            ds.coord(x + 1) + hw - 1, ds.coord(y) - hw,
                            ds.coord(x) - hw, ds.coord(y + 1) + hw - 1,
                            ds.coord(x) - hw, ds.coord(y) - hw
                        };
                        dr.polygon(coords, COL_HIGHLIGHT, COL_HIGHLIGHT);
                        coords[4] = ds.coord(x + 1) + hw - 1;
                        coords[5] = ds.coord(y + 1) + hw - 1;
                        dr.polygon(coords, COL_LOWLIGHT, COL_LOWLIGHT);
                    }
                }
            }
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    if (st.grid(x, y) != kGridObst) {
                        dr.rect(ds.coord(x) - hw, ds.coord(y) - hw,
                                ts + hw, ts + hw, COL_HIGHLIGHT);
                        dr.rect(ds.coord(x), ds.coord(y),
                                ts + hw, ts + hw, COL_LOWLIGHT);
                    }
                }
            }
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    if (st.grid(x, y) != kGridObst) {
                        for (int dx = 0; dx < 2; ++dx) {
                            int dy = 1 - dx;
                            for (int s = 0; s < 2; ++s) {
                                int sn = 2 * s - 1;
                                int c = s ? COL_LOWLIGHT : COL_HIGHLIGHT;
                                int c0 = ds.coord(x) + (s * dx) * (ts - 1);
                                int c1 = ds.coord(y) + (s * dy) * (ts - 1);
                                int c2 = ds.coord(x) + (s * dx + dy) * (ts - 1);
                                int c3 = ds.coord(y) + (s * dy + dx) * (ts - 1);
                                std::array<int, 8> coords = {
                                    c0, c1, c2, c3,
                                    c2 - hw * (dy - sn * dx),
                                    c3 - hw * (dx - sn * dy),
                                    c0 + hw * (dy + sn * dx),
                                    c1 + hw * (dx + sn * dy),
                                };
                                dr.polygon(coords, c, c);
                            }
                        }
                    }
                }
            }
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    if (st.grid(x, y) != kGridObst)
                        dr.rect(ds.coord(x), ds.coord(y), ts, ts, COL_BACKGROUND);
                }
            }

            ds.started = true;
            dr.update(0, 0, ts * w + 2 * ds.border(), ts * h + 2 * ds.border());
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int v = st.grid(x, y);
                if (ui.dragging && ui.sx == x && ui.sy == y && v == kGridPeg)
                    v = kGridHole;
                if (ui.cur_visible && ui.cur_x == x && ui.cur_y == y)
                    v += ui.cur_jumping ? kGridJumping : kGridCursor;

                if (v != kGridObst &&
                    (bgcolour != ds.bgcolour || v != ds.grid(x, y))) {
                    draw_tile(dr, ds, ds.coord(x), ds.coord(y), v, bgcolour);
                    ds.grid(x, y) = static_cast<unsigned char>(v);
                }
            }
        }

        if (ui.dragging) {
            ds.dragging = true;
            ds.dragx = ui.dx - ts / 2;
            ds.dragy = ui.dy - ts / 2;
            blitter_save(dr.raw(), ds.drag_background, ds.dragx, ds.dragy);
            draw_tile(dr, ds, ds.dragx, ds.dragy, kGridPeg, -1);
        }

        ds.bgcolour = bgcolour;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        return (!oldst.completed && newst.completed) ? 2.0f * kFlashFrame : 0.0f;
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
};

} // namespace puzzles::pegs_game

PUZZLES_REGISTER_GAME(pegs, puzzles::pegs_game::PegsGame)
