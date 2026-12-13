/*
 * flood.cpp: puzzle in which you make a grid all the same colour by
 * repeatedly flood-filling the top left corner, and try to do so in
 * as few moves as possible.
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
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::flood_game {

constexpr int kFillX = 0;
constexpr int kFillY = 0;
constexpr int kMaxColours = 10;
constexpr int kRecursionDepth = 3;

constexpr int kPreferredTileSize = 32;
constexpr float kVictoryFlashFrame = 0.03f;
constexpr float kDefeatFlashFrame = 0.10f;

enum Colour {
    COL_BACKGROUND, COL_SEPARATOR,
    COL_1, COL_2, COL_3, COL_4, COL_5, COL_6, COL_7, COL_8, COL_9, COL_10,
    COL_HIGHLIGHT, COL_LOWLIGHT,
    NCOLOURS
};

enum TileFlag : int {
    BORDER_L     = 0x001,
    BORDER_R     = 0x002,
    BORDER_U     = 0x004,
    BORDER_D     = 0x008,
    CORNER_UL    = 0x010,
    CORNER_UR    = 0x020,
    CORNER_DL    = 0x040,
    CORNER_DR    = 0x080,
    CURSOR       = 0x100,
    BADFLASH     = 0x200,
    SOLNNEXT     = 0x400,
    COLOUR_SHIFT = 11
};

struct Params : Cloneable<Params, GameParams> {
    int w = 12;
    int h = 12;
    int colours = 6;
    int leniency = 5;

    Params() = default;
    Params(int w_, int h_, int colours_, int leniency_)
        : w(w_), h(h_), colours(colours_), leniency(leniency_) {}
};

struct Soln {
    std::vector<char> moves;
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int colours = 0;
    int moves = 0;
    int movelimit = 0;
    bool complete = false;
    Grid2D<char> grid;
    bool cheated = false;
    int solnpos = 0;
    std::shared_ptr<Soln> soln;
};

struct UI : GameUI {
    enum class FlashType { Victory, Defeat };

    bool cursor_visible = false;
    int cx = kFillX;
    int cy = kFillY;
    FlashType flash_type = FlashType::Victory;
};

struct DrawState : GameDrawState {
    bool started = false;
    int tilesize = 0;
    Grid2D<int> grid;

    int border() const noexcept { return tilesize / 2; }
    int sep_width() const noexcept { return tilesize / 32; }
    int cursor_inset() const noexcept { return tilesize / 8; }
    int highlight_w() const noexcept { return tilesize / 10; }
    int coord(int c) const noexcept { return c * tilesize + border(); }
    int from_coord(int c) const noexcept { return (c - border() + tilesize) / tilesize - 1; }
};

struct SolverScratch {
    std::array<std::vector<int>, 2> queue;
    std::vector<int> dist;
    std::vector<char> grid;
    std::vector<char> grid2;
    std::vector<char> rgrids;

    SolverScratch(int w, int h) {
        std::size_t wh = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
        queue[0].resize(wh);
        queue[1].resize(wh);
        dist.resize(wh);
        grid.resize(wh);
        grid2.resize(wh);
        rgrids.resize(wh * kRecursionDepth);
    }
};

namespace {

/*
 * Search a grid to find the most distant square(s). Return their
 * distance and the number of them, and also the number of squares in
 * the current controlled set (i.e. at distance zero).
 */
void search(int w, int h, const char *grid, int x0, int y0,
            SolverScratch &scratch,
            int &rdist, int &rnumber, int &rcontrol) {
    int wh = w * h;
    std::fill(scratch.dist.begin(), scratch.dist.end(), -1);
    scratch.queue[0][0] = y0 * w + x0;
    scratch.queue[1][0] = y0 * w + x0;
    scratch.dist[y0 * w + x0] = 0;
    int currdist = 0;
    int qcurr = 0;
    int qtail = 0;
    int qhead = 1;
    int qnext = 1;
    int remaining = wh - 1;

    while (true) {
        if (qtail == qhead) {
            if (currdist == 0)
                rcontrol = qhead;
            currdist++;
            qcurr ^= 1;
            qhead = qnext;
            qtail = 0;
            qnext = 0;
        } else if (remaining == 0 && qnext == 0) {
            break;
        } else {
            int pos = scratch.queue[qcurr][qtail++];
            int y = pos / w;
            int x = pos % w;
            for (int dir = 0; dir < 4; ++dir) {
                int y1 = y + (dir == 1 ? 1 : dir == 3 ? -1 : 0);
                int x1 = x + (dir == 0 ? 1 : dir == 2 ? -1 : 0);
                if (0 <= x1 && x1 < w && 0 <= y1 && y1 < h) {
                    int pos1 = y1 * w + x1;
                    if (scratch.dist[pos1] == -1 &&
                        ((grid[pos1] == grid[pos] &&
                          scratch.dist[pos] == currdist) ||
                         (grid[pos1] != grid[pos] &&
                          scratch.dist[pos] == currdist - 1))) {
                        scratch.queue[qcurr][qhead++] = pos1;
                        scratch.queue[qcurr ^ 1][qnext++] = pos1;
                        scratch.dist[pos1] = currdist;
                        remaining--;
                    }
                }
            }
        }
    }

    rdist = currdist;
    rnumber = qhead;
    if (currdist == 0)
        rcontrol = qhead;
}

void fill(int w, int h, char *grid, int x0, int y0, char newcolour, int *queue) {
    char oldcolour = grid[y0 * w + x0];
    assert(oldcolour != newcolour);
    grid[y0 * w + x0] = newcolour;
    queue[0] = y0 * w + x0;
    int qtail = 0;
    int qhead = 1;

    while (qtail < qhead) {
        int pos = queue[qtail++];
        int y = pos / w;
        int x = pos % w;
        for (int dir = 0; dir < 4; ++dir) {
            int y1 = y + (dir == 1 ? 1 : dir == 3 ? -1 : 0);
            int x1 = x + (dir == 0 ? 1 : dir == 2 ? -1 : 0);
            if (0 <= x1 && x1 < w && 0 <= y1 && y1 < h) {
                int pos1 = y1 * w + x1;
                if (grid[pos1] == oldcolour) {
                    grid[pos1] = newcolour;
                    queue[qhead++] = pos1;
                }
            }
        }
    }
}

bool completed(int w, int h, const char *grid) {
    int wh = w * h;
    for (int i = 1; i < wh; ++i)
        if (grid[i] != grid[0])
            return false;
    return true;
}

char choosemove_recurse(int w, int h, const char *grid, int x0, int y0,
                        int maxmove, SolverScratch &scratch,
                        int depth, int &rbestdist, int &rbestnumber, int &rbestcontrol) {
    int wh = w * h;
    assert(0 <= depth && depth < kRecursionDepth);
    char *tmpgrid = scratch.rgrids.data() + depth * wh;

    int bestdist = wh + 1;
    int bestnumber = 0;
    int bestcontrol = 0;
    char bestmove = -1;

    for (char move = 0; move < maxmove; ++move) {
        if (grid[y0 * w + x0] == move)
            continue;
        std::memcpy(tmpgrid, grid, static_cast<std::size_t>(wh));
        fill(w, h, tmpgrid, x0, y0, move, scratch.queue[0].data());
        if (completed(w, h, tmpgrid)) {
            rbestdist = -1;
            rbestnumber = depth;
            rbestcontrol = wh;
            return move;
        }
        int dist = 0, number = 0, control = 0;
        if (depth < kRecursionDepth - 1) {
            choosemove_recurse(w, h, tmpgrid, x0, y0, maxmove, scratch,
                               depth + 1, dist, number, control);
        } else {
            search(w, h, tmpgrid, x0, y0, scratch, dist, number, control);
        }
        if (dist < bestdist ||
            (dist == bestdist &&
             (number < bestnumber ||
              (number == bestnumber && control > bestcontrol)))) {
            bestdist = dist;
            bestnumber = number;
            bestcontrol = control;
            bestmove = move;
        }
    }

    rbestdist = bestdist;
    rbestnumber = bestnumber;
    rbestcontrol = bestcontrol;
    return bestmove;
}

char choosemove(int w, int h, const char *grid, int x0, int y0,
                int maxmove, SolverScratch &scratch) {
    int tmp0 = 0, tmp1 = 0, tmp2 = 0;
    return choosemove_recurse(w, h, grid, x0, y0, maxmove, scratch,
                              0, tmp0, tmp1, tmp2);
}

void draw_tile(Drawing dr, const DrawState &ds, int x, int y, int tile) {
    int ts = ds.tilesize;
    int sw = ds.sep_width();
    int ci = ds.cursor_inset();
    int tx = ds.coord(x);
    int ty = ds.coord(y);

    int colour = (tile & BADFLASH) ? COL_SEPARATOR : (tile >> COLOUR_SHIFT) + COL_1;
    dr.rect(tx, ty, ts, ts, colour);

    if (sw > 0) {
        if (tile & BORDER_L) dr.rect(tx, ty, sw, ts, COL_SEPARATOR);
        if (tile & BORDER_R) dr.rect(tx + ts - sw, ty, sw, ts, COL_SEPARATOR);
        if (tile & BORDER_U) dr.rect(tx, ty, ts, sw, COL_SEPARATOR);
        if (tile & BORDER_D) dr.rect(tx, ty + ts - sw, ts, sw, COL_SEPARATOR);

        if (tile & CORNER_UL) dr.rect(tx, ty, sw, sw, COL_SEPARATOR);
        if (tile & CORNER_UR) dr.rect(tx + ts - sw, ty, sw, sw, COL_SEPARATOR);
        if (tile & CORNER_DL) dr.rect(tx, ty + ts - sw, sw, sw, COL_SEPARATOR);
        if (tile & CORNER_DR) dr.rect(tx + ts - sw, ty + ts - sw, sw, sw, COL_SEPARATOR);
    }

    if (tile & CURSOR)
        dr.rect_outline(tx + ci, ty + ci, ts - 1 - ci * 2, ts - 1 - ci * 2, COL_SEPARATOR);

    if (tile & SOLNNEXT)
        dr.circle(tx + ts / 2, ty + ts / 2, ts / 6, COL_SEPARATOR, COL_SEPARATOR);

    dr.update(tx, ty, ts, ts);
}

} // namespace

class FloodGame final : public Game {
public:
    const char *name() const override { return "Flood"; }
    const char *winhelp_topic() const override { return "games.flood"; }
    const char *htmlhelp_topic() const override { return "flood"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool wants_statusbar() const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(12, 12, 6, 5);
    }

    std::vector<Preset> presets() const override {
        struct Spec { int w, h, c, m; const char *name; };
        static constexpr std::array<Spec, 7> kPresets = {{
            {12, 12, 6, 5, "12x12 Easy"},
            {12, 12, 6, 2, "12x12 Medium"},
            {12, 12, 6, 0, "12x12 Hard"},
            {16, 16, 6, 2, "16x16 Medium"},
            {16, 16, 6, 0, "16x16 Hard"},
            {12, 12, 3, 0, "12x12, 3 colours"},
            {12, 12, 4, 0, "12x12, 4 colours"},
        }};
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &s : kPresets)
            out.push_back({s.name, std::make_unique<Params>(s.w, s.h, s.c, s.m)});
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string str(sv);
        const char *s = str.c_str();
        ret.w = ret.h = std::atoi(s);
        while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        if (*s == 'x') {
            ++s;
            ret.h = std::atoi(s);
            while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
        }
        while (*s) {
            if (*s == 'c') {
                ++s;
                ret.colours = std::atoi(s);
                while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
            } else if (*s == 'm') {
                ++s;
                ret.leniency = std::atoi(s);
                while (*s && std::isdigit(static_cast<unsigned char>(*s))) ++s;
            } else {
                ++s;
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string out = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (full)
            out += "c" + std::to_string(p.colours) + "m" + std::to_string(p.leniency);
        return out;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::integer("Colours", p.colours),
            ConfigField::integer("Extra moves permitted", p.leniency),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            std::atoi(cfg[2].sval.c_str()),
            std::atoi(cfg[3].sval.c_str()));
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (static_cast<long long>(p.w) * p.h < 2)
            return "Grid must contain at least two squares";
        if (p.w < 1 || p.h < 1)
            return "Width and height must be at least one";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";
        if (p.colours < 3 || p.colours > kMaxColours)
            return "Must have between 3 and 10 colours";
        if (p.leniency < 0)
            return "Leniency must be non-negative";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int w = p.w, h = p.h, wh = w * h;
        SolverScratch scratch(w, h);

        do {
            for (int i = 0; i < wh; ++i)
                scratch.grid[i] = static_cast<char>(rs.upto(static_cast<unsigned long>(p.colours)));
        } while (completed(w, h, scratch.grid.data()));

        scratch.grid2 = scratch.grid;
        int moves = 0;
        while (!completed(w, h, scratch.grid2.data())) {
            char move = choosemove(w, h, scratch.grid2.data(), kFillX, kFillY,
                                   p.colours, scratch);
            fill(w, h, scratch.grid2.data(), kFillX, kFillY, move, scratch.queue[0].data());
            moves++;
        }

        moves += p.leniency;

        std::string desc;
        desc.reserve(static_cast<std::size_t>(wh) + 16);
        for (int i = 0; i < wh; ++i) {
            char colour = scratch.grid[i];
            desc.push_back(static_cast<char>((colour > 9 ? 'A' : '0') + colour));
        }
        desc.push_back(',');
        desc += std::to_string(moves);
        return desc;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int wh = p.w * p.h;
        std::size_t pos = 0;
        for (int i = 0; i < wh; ++i) {
            if (pos >= desc.size())
                return "Not enough data in grid description";
            char c = desc[pos++];
            if (c >= '0' && c <= '9')
                c -= '0';
            else if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(10 + (c - 'A'));
            else
                return "Bad character in grid description";
            if (static_cast<unsigned char>(c) >= kMaxColours)
                return "Colour out of range in grid description";
        }
        if (pos >= desc.size() || desc[pos] != ',')
            return "Expected ',' after grid description";
        ++pos;
        for (; pos < desc.size(); ++pos) {
            if (desc[pos] < '0' || desc[pos] > '9')
                return "Badly formatted move limit after grid description";
        }
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto st = std::make_unique<State>();
        st->w = p.w;
        st->h = p.h;
        st->grid.resize(p.w, p.h, 0);

        int wh = p.w * p.h;
        std::size_t pos = 0;
        for (int i = 0; i < wh; ++i) {
            assert(pos < desc.size());
            char c = desc[pos++];
            if (c >= '0' && c <= '9')
                c -= '0';
            else if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(10 + (c - 'A'));
            else
                assert(!"bad colour");
            assert(c >= 0 && c < kMaxColours);
            st->grid[i] = c;
            if (c >= st->colours)
                st->colours = c + 1;
        }
        assert(pos < desc.size() && desc[pos] == ',');
        ++pos;

        std::string limit_str(desc.substr(pos));
        st->movelimit = std::atoi(limit_str.c_str());
        return st;
    }

    std::optional<std::string> solve(const GameState &, const GameState &curr_gs,
                                     const char *, const char **error) const override {
        const auto &curr = static_cast<const State &>(curr_gs);
        int w = curr.w;
        int h = curr.h;
        int wh = w * h;

        if (curr.complete) {
            if (error) *error = "Puzzle is already solved";
            return std::nullopt;
        }

        std::vector<char> moves;
        moves.reserve(static_cast<std::size_t>(wh));
        SolverScratch scratch(w, h);
        std::copy(curr.grid.begin(), curr.grid.end(), scratch.grid2.begin());

        while (!completed(w, h, scratch.grid2.data())) {
            char move = choosemove(w, h, scratch.grid2.data(), kFillX, kFillY,
                                   curr.colours, scratch);
            fill(w, h, scratch.grid2.data(), kFillX, kFillY, move, scratch.queue[0].data());
            assert(static_cast<int>(moves.size()) < wh);
            moves.push_back(move);
        }

        std::string ret;
        for (std::size_t i = 0; i < moves.size(); ++i) {
            ret.push_back(i == 0 ? 'S' : ',');
            ret += std::to_string(static_cast<int>(moves[i]));
        }
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        std::string ret;
        ret.reserve(static_cast<std::size_t>(st.h * (st.w + 1)));
        for (int y = 0; y < st.h; ++y) {
            for (int x = 0; x < st.w; ++x) {
                char colour = st.grid(x, y);
                ret.push_back(static_cast<char>((colour > 9 ? 'A' : '0') + colour));
            }
            ret.push_back('\n');
        }
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cursor_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        ui->cx = kFillX;
        ui->cy = kFillY;
        return ui;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &st = static_cast<const State &>(gs);
        if (button == CURSOR_SELECT && st.grid[0] != st.grid(ui.cx, ui.cy))
            return "Fill";
        if (button == CURSOR_SELECT2 && st.soln &&
            st.solnpos < static_cast<int>(st.soln->moves.size()))
            return "Advance";
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int w = st.w, h = st.h;
        int tx = -1, ty = -1, move = -1;
        MoveResult nullret = MoveResult::no_effect();

        if (button == LEFT_BUTTON) {
            tx = ds.from_coord(x);
            ty = ds.from_coord(y);
            if (ui.cursor_visible) {
                ui.cursor_visible = false;
                nullret = MoveResult::ui_update();
            }
        } else if (IS_CURSOR_MOVE(button)) {
            char *res = move_cursor(button, &ui.cx, &ui.cy, w, h, false, &ui.cursor_visible);
            if (res == MOVE_UI_UPDATE) return MoveResult::ui_update();
            if (res == MOVE_UNUSED) return MoveResult::unused();
            return MoveResult::no_effect();
        } else if (button == CURSOR_SELECT) {
            tx = ui.cx;
            ty = ui.cy;
        } else if (button == CURSOR_SELECT2) {
            if (st.soln && st.solnpos < static_cast<int>(st.soln->moves.size()))
                move = st.soln->moves[st.solnpos];
        } else {
            return MoveResult::unused();
        }

        if (tx >= 0 && tx < w && ty >= 0 && ty < h &&
            st.grid[0] != st.grid(tx, ty))
            move = st.grid(tx, ty);

        if (move >= 0 && !st.complete)
            return MoveResult::move("M" + std::to_string(move));

        return nullret;
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &st = static_cast<const State &>(gs);
        std::string mstr(move);
        int c = 0;

        if (!mstr.empty() && mstr[0] == 'M' &&
            std::sscanf(mstr.c_str() + 1, "%d", &c) == 1 &&
            c >= 0 && c < st.colours &&
            c != st.grid(kFillX, kFillY) &&
            !st.complete) {
            std::vector<int> queue(static_cast<std::size_t>(st.w * st.h));
            auto ret = std::make_unique<State>(st);
            fill(ret->w, ret->h, ret->grid.data(), kFillX, kFillY, static_cast<char>(c), queue.data());
            ret->moves++;
            ret->complete = completed(ret->w, ret->h, ret->grid.data());

            if (ret->soln) {
                if (c == ret->soln->moves[ret->solnpos] &&
                    ret->solnpos + 1 < static_cast<int>(ret->soln->moves.size())) {
                    ret->solnpos++;
                } else {
                    ret->soln.reset();
                    ret->solnpos = 0;
                }
            }
            return ret;
        } else if (!mstr.empty() && mstr[0] == 'S') {
            auto sol = std::make_shared<Soln>();
            const char *p = mstr.c_str() + 1;
            int nmoves = 1;
            for (const char *q = p; *q; ++q)
                if (*q == ',') ++nmoves;

            sol->moves.resize(static_cast<std::size_t>(nmoves));
            for (int i = 0; i < nmoves; ++i) {
                if (!*p) return nullptr;
                int v = std::atoi(p);
                if (v < 0 || v >= st.colours ||
                    (i == 0 ? v == st.grid(kFillX, kFillY) : v == sol->moves[i - 1]))
                    return nullptr;
                sol->moves[i] = static_cast<char>(v);
                p += std::strspn(p, "0123456789");
                if (*p) {
                    if (*p != ',') return nullptr;
                    ++p;
                }
            }

            auto ret = std::make_unique<State>(st);
            ret->cheated = true;
            ret->soln = std::move(sol);
            ret->solnpos = 0;
            return ret;
        }

        return nullptr;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int border = tilesize / 2;
        x = border * 2 + tilesize * p.w;
        y = border * 2 + tilesize * p.h;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);
        ret[COL_SEPARATOR] = {0.0f, 0.0f, 0.0f};
        ret[COL_1]  = {1.0f, 0.0f, 0.0f}; /* red */
        ret[COL_2]  = {1.0f, 1.0f, 0.0f}; /* yellow */
        ret[COL_3]  = {0.0f, 1.0f, 0.0f}; /* green */
        ret[COL_4]  = {0.2f, 0.3f, 1.0f}; /* blue */
        ret[COL_5]  = {1.0f, 0.5f, 0.0f}; /* orange */
        ret[COL_6]  = {0.5f, 0.0f, 0.7f}; /* purple */
        ret[COL_7]  = {0.5f, 0.3f, 0.3f}; /* brown */
        ret[COL_8]  = {0.4f, 0.8f, 1.0f}; /* light blue */
        ret[COL_9]  = {0.7f, 1.0f, 0.7f}; /* light green */
        ret[COL_10] = {1.0f, 0.6f, 1.0f}; /* pink */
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
        int w = st.w, h = st.h, wh = w * h;

        if (!ds.started) {
            int hw = ds.highlight_w(), ts = ds.tilesize, sw = ds.sep_width();
            std::array<int, 10> coords = {
                ds.coord(w) + hw - 1, ds.coord(h) + hw - 1,
                ds.coord(w) + hw - 1, ds.coord(0) - hw,
                ds.coord(w) + hw - 1 - ts, ds.coord(0) - hw + ts,
                ds.coord(0) - hw + ts, ds.coord(h) + hw - 1 - ts,
                ds.coord(0) - hw, ds.coord(h) + hw - 1
            };
            dr.polygon(coords, COL_HIGHLIGHT, COL_HIGHLIGHT);

            coords[0] = ds.coord(0) - hw;
            coords[1] = ds.coord(0) - hw;
            dr.polygon(coords, COL_LOWLIGHT, COL_LOWLIGHT);

            dr.rect(ds.coord(0) - sw, ds.coord(0) - sw,
                    ts * w + 2 * sw, ts * h + 2 * sw, COL_SEPARATOR);
            ds.started = true;
        }

        int flashframe = -1;
        if (flashtime > 0.0f) {
            float frame = (ui.flash_type == UI::FlashType::Victory)
                              ? kVictoryFlashFrame
                              : kDefeatFlashFrame;
            flashframe = static_cast<int>(flashtime / frame);
        }

        Grid2D<char> grid = st.grid;
        int solnmove = 0;

        if (st.soln && st.solnpos < static_cast<int>(st.soln->moves.size())) {
            solnmove = st.soln->moves[st.solnpos];
            std::vector<int> queue(static_cast<std::size_t>(wh));
            fill(w, h, grid.data(), kFillX, kFillY, static_cast<char>(solnmove), queue.data());
            fill(w, h, grid.data(), kFillX, kFillY, static_cast<char>(st.colours), queue.data());
            for (int i = 0; i < wh; ++i)
                if (grid[i] == st.colours && st.grid[i] != solnmove)
                    grid[i] = st.grid[i];
        }

        if (flashframe >= 0 && ui.flash_type == UI::FlashType::Victory) {
            for (int x = 0; x < w; ++x) {
                for (int y = 0; y < h; ++y) {
                    int flashpos = flashframe - (std::abs(x - kFillX) + std::abs(y - kFillY));
                    if (flashpos >= 0 && flashpos < st.colours)
                        grid(x, y) = static_cast<char>(flashpos);
                }
            }
        }

        for (int x = 0; x < w; ++x) {
            for (int y = 0; y < h; ++y) {
                int pos = y * w + x;
                int tile = (grid[pos] == st.colours)
                               ? ((solnmove << COLOUR_SHIFT) | SOLNNEXT)
                               : (static_cast<int>(grid[pos]) << COLOUR_SHIFT);

                if (x == 0 || grid[pos - 1] != grid[pos]) tile |= BORDER_L;
                if (x == w - 1 || grid[pos + 1] != grid[pos]) tile |= BORDER_R;
                if (y == 0 || grid[pos - w] != grid[pos]) tile |= BORDER_U;
                if (y == h - 1 || grid[pos + w] != grid[pos]) tile |= BORDER_D;
                if (x == 0 || y == 0 || grid[pos - w - 1] != grid[pos]) tile |= CORNER_UL;
                if (x == w - 1 || y == 0 || grid[pos - w + 1] != grid[pos]) tile |= CORNER_UR;
                if (x == 0 || y == h - 1 || grid[pos + w - 1] != grid[pos]) tile |= CORNER_DL;
                if (x == w - 1 || y == h - 1 || grid[pos + w + 1] != grid[pos]) tile |= CORNER_DR;
                if (ui.cursor_visible && ui.cx == x && ui.cy == y) tile |= CURSOR;
                if (flashframe >= 0 && ui.flash_type == UI::FlashType::Defeat && flashframe != 1)
                    tile |= BADFLASH;

                if (ds.grid[pos] != tile) {
                    draw_tile(dr, ds, x, y, tile);
                    ds.grid[pos] = tile;
                }
            }
        }

        const char *prefix =
            (st.complete && st.moves <= st.movelimit)
                ? (st.cheated ? "Auto-solved. " : "COMPLETED! ")
                : (st.moves >= st.movelimit ? "FAILED! " : (st.cheated ? "Auto-solver used. " : ""));
        dr.status_bar(std::string(prefix) + std::to_string(st.moves) +
                      " / " + std::to_string(st.movelimit) + " moves");
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int dir, GameUI *gui) const override {
        if (dir == +1) {
            int old_status = status(old_gs);
            int new_status = status(new_gs);
            if (old_status != new_status) {
                assert(old_status == 0);
                auto &ui = *static_cast<UI *>(gui);
                const auto &newst = static_cast<const State &>(new_gs);
                if (new_status == +1) {
                    int frames = newst.w + newst.h + newst.colours - 2;
                    ui.flash_type = UI::FlashType::Victory;
                    return kVictoryFlashFrame * frames;
                } else {
                    ui.flash_type = UI::FlashType::Defeat;
                    return kDefeatFlashFrame * 3;
                }
            }
        }
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cursor_visible) {
            *x = ds.coord(ui.cx);
            *y = ds.coord(ui.cy);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        if (st.complete && st.moves <= st.movelimit) return +1;
        if (st.moves >= st.movelimit) return -1;
        return 0;
    }
};

} // namespace puzzles::flood_game

PUZZLES_REGISTER_GAME(flood, puzzles::flood_game::FloodGame)
