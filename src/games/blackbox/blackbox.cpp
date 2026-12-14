/*
 * blackbox.cpp: implementation of 'Black Box'.
 */

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <array>
#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::blackbox_game {

constexpr int kPreferredTileSize = 32;
constexpr float kFlashFrame = 0.2f;
constexpr float kCurAnim = 0.2f;

enum Colour {
    COL_BACKGROUND, COL_COVER, COL_LOCK,
    COL_TEXT, COL_FLASHTEXT,
    COL_HIGHLIGHT, COL_LOWLIGHT, COL_GRID,
    COL_BALL, COL_WRONG, COL_BUTTON,
    COL_CURSOR,
    NCOLOURS
};

constexpr unsigned int kBallCorrect = 0x01;
constexpr unsigned int kBallGuess   = 0x02;
constexpr unsigned int kBallLock    = 0x04;

constexpr unsigned int kLaserFlagMask = 0x1f800;
constexpr unsigned int kLaserOmitted  = 0x0800;
constexpr unsigned int kLaserReflect  = 0x1000;
constexpr unsigned int kLaserHit      = 0x2000;
constexpr unsigned int kLaserWrong    = 0x4000;
constexpr unsigned int kLaserFlashed  = 0x8000;
constexpr unsigned int kLaserEmpty    = ~0u;

constexpr unsigned int kFlagCursor    = 0x10000; /* disjoint from both sets */

enum Dir { DIR_UP = 0, DIR_RIGHT = 1, DIR_DOWN = 2, DIR_LEFT = 3 };
enum LookWhere { LOOK_LEFT, LOOK_FORWARD, LOOK_RIGHT };

struct Offset { int x, y; };
constexpr std::array<Offset, 4> kOffsets = {{
    {  0, -1 }, /* up */
    {  1,  0 }, /* right */
    {  0,  1 }, /* down */
    { -1,  0 }, /* left */
}};

struct Params : Cloneable<Params, GameParams> {
    int w = 8;
    int h = 8;
    int minballs = 5;
    int maxballs = 5;

    Params() = default;
    Params(int w_, int h_, int minb, int maxb)
        : w(w_), h(h_), minballs(minb), maxballs(maxb) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0, h = 0;
    int minballs = 0, maxballs = 0, nballs = 0, nlasers = 0;
    Grid2D<unsigned int> grid;   /* (w+2)x(h+2), to allow for laser firing range */
    std::vector<unsigned int> exits; /* one per laser */
    bool done = false;
    int laserno = 1;             /* number of next laser to be fired */
    int nguesses = 0, nright = 0, nwrong = 0, nmissed = 0;
    bool reveal = false, justwrong = false;

    bool range_check(int r) const noexcept { return r >= 0 && r < nlasers; }
    bool can_reveal() const noexcept {
        return nguesses >= minballs && nguesses <= maxballs && !reveal && !justwrong;
    }
};

struct UI : GameUI {
    unsigned int flash_laserno = kLaserEmpty;
    int errors = 0;
    bool newmove = false;
    int cur_x = 1, cur_y = 1;
    bool cur_visible = false;
    int flash_laser = 0; /* 0 = never, 1 = always, 2 = if anim. */
};

struct DrawState : GameDrawState {
    int tilesize = 0, crad = 0, rrad = 0, w = 0, h = 0;
    Grid2D<unsigned int> grid;
    bool started = false, reveal = false, isflash = false;
    unsigned int flash_laserno = kLaserEmpty;

    int to_draw(int c) const noexcept { return tilesize * c + tilesize / 2; }
    int from_draw(int c) const noexcept { return (c + tilesize / 2) / tilesize - 1; }
};

namespace {

std::string hex_encode(const std::vector<unsigned char> &bin) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string ret;
    ret.reserve(bin.size() * 2);
    for (unsigned char b : bin) {
        ret.push_back(kHex[b >> 4]);
        ret.push_back(kHex[b & 0xF]);
    }
    return ret;
}

std::vector<unsigned char> hex_decode(std::string_view hex, int len) {
    std::vector<unsigned char> ret(static_cast<std::size_t>(len), 0);
    for (int i = 0; i < len * 2 && i < static_cast<int>(hex.size()); ++i) {
        int c = static_cast<unsigned char>(hex[static_cast<std::size_t>(i)]);
        int v = 0;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        ret[static_cast<std::size_t>(i / 2)] =
            static_cast<unsigned char>((ret[static_cast<std::size_t>(i / 2)] << 4) | v);
    }
    return ret;
}

void step_offset(int &gx, int &gy, int dir) noexcept {
    int off = (4 + (dir % 4)) % 4;
    gx += kOffsets[static_cast<std::size_t>(off)].x;
    gy += kOffsets[static_cast<std::size_t>(off)].y;
}

bool range2grid(const State &state, int rangeno, int &x, int &y, int &direction) noexcept {
    if (rangeno < 0)
        return false;

    if (rangeno < state.w) {
        x = rangeno + 1;
        y = 0;
        direction = DIR_DOWN;
        return true;
    }
    rangeno -= state.w;
    if (rangeno < state.h) {
        x = state.w + 1;
        y = rangeno + 1;
        direction = DIR_LEFT;
        return true;
    }
    rangeno -= state.h;
    if (rangeno < state.w) {
        x = state.w - rangeno;
        y = state.h + 1;
        direction = DIR_UP;
        return true;
    }
    rangeno -= state.w;
    if (rangeno < state.h) {
        x = 0;
        y = state.h - rangeno;
        direction = DIR_RIGHT;
        return true;
    }
    return false;
}

bool grid2range(const State &state, int x, int y, int &rangeno) noexcept {
    int x1 = state.w + 1, y1 = state.h + 1;

    if (x > 0 && x < x1 && y > 0 && y < y1) return false; /* in arena */
    if (x < 0 || x > x1 || y < 0 || y > y1) return false; /* outside grid */
    if ((x == 0 || x == x1) && (y == 0 || y == y1)) return false; /* 4 corners */

    if (y == 0) {
        rangeno = x - 1;
    } else if (x == x1) {
        rangeno = y - 1 + state.w;
    } else if (y == y1) {
        rangeno = (state.w - x) + state.w + state.h;
    } else {
        rangeno = (state.h - y) + state.w + state.w + state.h;
    }
    return true;
}

bool isball(const State &state, int gx, int gy, int direction, int lookwhere) noexcept {
    step_offset(gx, gy, direction);
    if (lookwhere == LOOK_LEFT)
        step_offset(gx, gy, direction - 1);
    else if (lookwhere == LOOK_RIGHT)
        step_offset(gx, gy, direction + 1);
    else
        assert(lookwhere == LOOK_FORWARD);

    if (gx < 1 || gy < 1 || gx > state.w || gy > state.h)
        return false;
    return (state.grid(gx, gy) & kBallCorrect) != 0;
}

unsigned int fire_laser_internal(const State &state, int x, int y, int direction) {
    int lno = 0;
    bool tmp = grid2range(state, x, y, lno);
    assert(tmp);
    (void)tmp;

    if (isball(state, x, y, direction, LOOK_FORWARD))
        return kLaserHit;

    if (isball(state, x, y, direction, LOOK_LEFT) ||
        isball(state, x, y, direction, LOOK_RIGHT))
        return kLaserReflect;

    step_offset(x, y, direction);

    while (true) {
        int exitno = 0;
        if (grid2range(state, x, y, exitno))
            return (lno == exitno) ? kLaserReflect : static_cast<unsigned int>(exitno);

        assert(!(state.grid(x, y) & kBallCorrect));

        if (isball(state, x, y, direction, LOOK_FORWARD))
            return kLaserHit;

        if (isball(state, x, y, direction, LOOK_LEFT)) {
            direction = (direction + 1) % 4;
            continue;
        }
        if (isball(state, x, y, direction, LOOK_RIGHT)) {
            direction = (direction + 3) % 4;
            continue;
        }
        step_offset(x, y, direction);
    }
}

unsigned int laser_exit(const State &state, int entryno) {
    int x = 0, y = 0, direction = 0;
    bool tmp = range2grid(state, entryno, x, y, direction);
    assert(tmp);
    (void)tmp;
    return fire_laser_internal(state, x, y, direction);
}

void fire_laser(State &state, int entryno) {
    int x = 0, y = 0, direction = 0;
    bool tmp = range2grid(state, entryno, x, y, direction);
    assert(tmp);
    (void)tmp;

    unsigned int exitno = fire_laser_internal(state, x, y, direction);

    if (exitno == kLaserHit || exitno == kLaserReflect) {
        state.grid(x, y) = state.exits[static_cast<std::size_t>(entryno)] = exitno;
    } else {
        unsigned int newno = static_cast<unsigned int>(state.laserno++);
        int xend = 0, yend = 0, unused = 0;
        tmp = range2grid(state, static_cast<int>(exitno), xend, yend, unused);
        assert(tmp);
        state.grid(x, y) = state.grid(xend, yend) = newno;
        state.exits[static_cast<std::size_t>(entryno)] = exitno;
        state.exits[static_cast<std::size_t>(exitno)] = static_cast<unsigned int>(entryno);
    }
}

int check_guesses(State &state, bool cagey) {
    if (cagey) {
        State guesses = state;
        for (int x = 1; x <= state.w; ++x) {
            for (int y = 1; y <= state.h; ++y) {
                guesses.grid(x, y) &= ~kBallCorrect;
                if (guesses.grid(x, y) & kBallGuess)
                    guesses.grid(x, y) |= kBallCorrect;
            }
        }

        int n = 0;
        for (int i = 0; i < guesses.nlasers; ++i) {
            auto idx = static_cast<std::size_t>(i);
            if (guesses.exits[idx] != kLaserEmpty &&
                guesses.exits[idx] != laser_exit(guesses, i))
                n++;
        }
        if (n) {
            random_state *rs = random_new(
                reinterpret_cast<const char *>(guesses.grid.data()),
                static_cast<int>(guesses.grid.size() * sizeof(unsigned int)));
            n = static_cast<int>(random_upto(rs, static_cast<unsigned long>(n)));
            random_free(rs);
            for (int i = 0; i < guesses.nlasers; ++i) {
                auto idx = static_cast<std::size_t>(i);
                if (guesses.exits[idx] != kLaserEmpty &&
                    guesses.exits[idx] != laser_exit(guesses, i) &&
                    n-- == 0) {
                    state.exits[idx] |= kLaserWrong;
                    unsigned int tmp = laser_exit(state, i);
                    if (state.range_check(static_cast<int>(tmp)))
                        state.exits[static_cast<std::size_t>(tmp)] |= kLaserWrong;
                    state.justwrong = true;
                    return 0;
                }
            }
        }

        n = 0;
        for (int i = 0; i < guesses.nlasers; ++i) {
            auto idx = static_cast<std::size_t>(i);
            if (guesses.exits[idx] == kLaserEmpty &&
                laser_exit(state, i) != laser_exit(guesses, i))
                n++;
        }
        if (n) {
            random_state *rs = random_new(
                reinterpret_cast<const char *>(guesses.grid.data()),
                static_cast<int>(guesses.grid.size() * sizeof(unsigned int)));
            n = static_cast<int>(random_upto(rs, static_cast<unsigned long>(n)));
            random_free(rs);
            for (int i = 0; i < guesses.nlasers; ++i) {
                auto idx = static_cast<std::size_t>(i);
                if (guesses.exits[idx] == kLaserEmpty &&
                    laser_exit(state, i) != laser_exit(guesses, i) &&
                    n-- == 0) {
                    fire_laser(state, i);
                    state.exits[idx] |= kLaserOmitted;
                    unsigned int tmp = laser_exit(state, i);
                    if (state.range_check(static_cast<int>(tmp)))
                        state.exits[static_cast<std::size_t>(tmp)] |= kLaserOmitted;
                    state.justwrong = true;
                    return 0;
                }
            }
        }
    }

    State solution = state;
    for (int i = 0; i < solution.nlasers; ++i) {
        int x = 0, y = 0, unused = 0;
        bool tmpb = range2grid(solution, i, x, y, unused);
        assert(tmpb);
        (void)tmpb;
        solution.grid(x, y) = 0;
        solution.exits[static_cast<std::size_t>(i)] = kLaserEmpty;
    }

    State guesses = solution;
    for (int x = 1; x <= state.w; ++x) {
        for (int y = 1; y <= state.h; ++y) {
            guesses.grid(x, y) &= ~kBallCorrect;
            if (guesses.grid(x, y) & kBallGuess)
                guesses.grid(x, y) |= kBallCorrect;
        }
    }

    for (int i = 0; i < solution.nlasers; ++i) {
        auto idx = static_cast<std::size_t>(i);
        if (solution.exits[idx] == kLaserEmpty)
            fire_laser(solution, i);
        if (guesses.exits[idx] == kLaserEmpty)
            fire_laser(guesses, i);
    }

    int ret = 1;
    for (int i = 0; i < solution.nlasers; ++i) {
        auto idx = static_cast<std::size_t>(i);
        int x = 0, y = 0, unused = 0;
        bool tmpb = range2grid(solution, i, x, y, unused);
        assert(tmpb);
        (void)tmpb;

        if (solution.exits[idx] != guesses.exits[idx]) {
            if (state.exits[idx] == kLaserEmpty) {
                state.exits[idx] = solution.exits[idx];
                if (state.exits[idx] == kLaserReflect ||
                    state.exits[idx] == kLaserHit) {
                    state.grid(x, y) = state.exits[idx];
                } else {
                    int ex = 0, ey = 0;
                    unsigned int newno = static_cast<unsigned int>(state.laserno++);
                    tmpb = range2grid(state, static_cast<int>(state.exits[idx]), ex, ey, unused);
                    assert(tmpb);
                    state.grid(x, y) = newno;
                    state.grid(ex, ey) = newno;
                }
                state.exits[idx] |= kLaserOmitted;
            } else {
                state.exits[idx] |= kLaserWrong;
            }
            ret = 0;
        }
    }

    if (ret != 0 &&
        state.nguesses >= state.minballs &&
        state.nguesses <= state.maxballs) {
        for (int x = 1; x <= state.w; ++x) {
            for (int y = 1; y <= state.h; ++y) {
                if (state.grid(x, y) & kBallGuess)
                    state.grid(x, y) |= kBallCorrect;
                else
                    state.grid(x, y) &= ~kBallCorrect;
            }
        }
    }

    state.nright = state.nwrong = state.nmissed = 0;
    for (int x = 1; x <= state.w; ++x) {
        for (int y = 1; y <= state.h; ++y) {
            unsigned int bs = state.grid(x, y) & (kBallGuess | kBallCorrect);
            if (bs == (kBallGuess | kBallCorrect))
                state.nright++;
            else if (bs == kBallGuess)
                state.nwrong++;
            else if (bs == kBallCorrect)
                state.nmissed++;
        }
    }
    state.reveal = true;
    return ret;
}

void draw_square_cursor(Drawing dr, const DrawState &ds, int dx, int dy) {
    int coff = ds.tilesize / 8;
    dr.rect_outline(dx + coff, dy + coff,
                    ds.tilesize - coff * 2, ds.tilesize - coff * 2,
                    COL_CURSOR);
}

void draw_arena_tile(Drawing dr, const State &gs, DrawState &ds, const UI &ui,
                     int ax, int ay, bool force, bool isflash) {
    int gx = ax + 1, gy = ay + 1;
    unsigned int gs_tile = gs.grid(gx, gy);
    unsigned int ds_tile = ds.grid(gx, gy);
    int dx = ds.to_draw(gx), dy = ds.to_draw(gy);

    if (ui.cur_visible && ui.cur_x == gx && ui.cur_y == gy)
        gs_tile |= kFlagCursor;

    if (gs_tile != ds_tile || gs.reveal != ds.reveal || force) {
        int bg = gs.reveal ? COL_BACKGROUND :
                 (gs_tile & kBallLock) ? COL_LOCK : COL_COVER;

        dr.rect(dx, dy, ds.tilesize, ds.tilesize, bg);
        dr.rect_outline(dx, dy, ds.tilesize, ds.tilesize, COL_GRID);

        int bcol = bg;
        if (gs.reveal) {
            if (gs_tile & kBallGuess)
                bcol = isflash ? bg : COL_BALL;
            else if (gs_tile & kBallCorrect)
                bcol = isflash ? bg : COL_WRONG;
        } else {
            if (gs_tile & kBallGuess)
                bcol = COL_BALL;
        }
        int ocol = ((gs_tile & kFlagCursor) && bcol != bg) ? COL_CURSOR : bcol;

        dr.circle(dx + ds.tilesize / 2, dy + ds.tilesize / 2, ds.crad - 1, ocol, ocol);
        dr.circle(dx + ds.tilesize / 2, dy + ds.tilesize / 2, ds.crad - 3, bcol, bcol);

        if ((gs_tile & kFlagCursor) && bcol == bg)
            draw_square_cursor(dr, ds, dx, dy);

        if (gs.reveal && (gs_tile & kBallGuess) && !(gs_tile & kBallCorrect)) {
            int x1 = dx + 3, y1 = dy + 3;
            int x2 = dx + ds.tilesize - 3, y2 = dy + ds.tilesize - 3;
            std::array<int, 8> c1 = {x1 - 1, y1 + 1, x1 + 1, y1 - 1, x2 + 1, y2 - 1, x2 - 1, y2 + 1};
            dr.polygon(c1, COL_WRONG, COL_WRONG);
            std::array<int, 8> c2 = {x2 + 1, y1 + 1, x2 - 1, y1 - 1, x1 - 1, y2 - 1, x1 + 1, y2 + 1};
            dr.polygon(c2, COL_WRONG, COL_WRONG);
        }
        dr.update(dx, dy, ds.tilesize, ds.tilesize);
    }
    ds.grid(gx, gy) = gs_tile;
}

void draw_laser_tile(Drawing dr, const State &gs, DrawState &ds, const UI &ui,
                     int lno, bool force) {
    int gx = 0, gy = 0, unused = 0;
    bool tmp = range2grid(gs, lno, gx, gy, unused);
    assert(tmp);
    (void)tmp;

    unsigned int gs_tile = gs.grid(gx, gy);
    unsigned int ds_tile = ds.grid(gx, gy);
    int dx = ds.to_draw(gx), dy = ds.to_draw(gy);

    auto lidx = static_cast<std::size_t>(lno);
    unsigned int wrong = gs.exits[lidx] & kLaserWrong;
    unsigned int omitted = gs.exits[lidx] & kLaserOmitted;
    unsigned int exitno = gs.exits[lidx] & ~kLaserFlagMask;

    bool reflect = (gs_tile & kLaserReflect) != 0;
    bool hit = (gs_tile & kLaserHit) != 0;
    unsigned int laserval = gs_tile & ~kLaserFlagMask;

    if (static_cast<unsigned int>(lno) == ds.flash_laserno)
        gs_tile |= kLaserFlashed;
    else if (!(gs.exits[lidx] & (kLaserHit | kLaserReflect)) && exitno == ds.flash_laserno)
        gs_tile |= kLaserFlashed;

    bool flash = (gs_tile & kLaserFlashed) != 0;
    gs_tile |= wrong | omitted;

    if (ui.cur_visible && ui.cur_x == gx && ui.cur_y == gy)
        gs_tile |= kFlagCursor;

    if (gs_tile != ds_tile || force) {
        dr.rect(dx, dy, ds.tilesize, ds.tilesize, COL_BACKGROUND);
        dr.rect_outline(dx, dy, ds.tilesize, ds.tilesize, COL_GRID);

        if (gs_tile & ~(kLaserWrong | kLaserOmitted | kFlagCursor)) {
            int tcol = flash ? COL_FLASHTEXT : omitted ? COL_WRONG : COL_TEXT;
            std::string str = (reflect || hit) ? (reflect ? "R" : "H")
                                               : std::to_string(laserval);

            if (wrong) {
                dr.circle(dx + ds.tilesize / 2, dy + ds.tilesize / 2,
                          ds.rrad, COL_WRONG, COL_WRONG);
                dr.circle(dx + ds.tilesize / 2, dy + ds.tilesize / 2,
                          ds.rrad - ds.tilesize / 16, COL_BACKGROUND, COL_WRONG);
            }
            dr.text(dx + ds.tilesize / 2, dy + ds.tilesize / 2,
                    FONT_VARIABLE, ds.tilesize / 2,
                    ALIGN_VCENTRE | ALIGN_HCENTRE, tcol, str);
        }
        if (gs_tile & kFlagCursor)
            draw_square_cursor(dr, ds, dx, dy);

        dr.update(dx, dy, ds.tilesize, ds.tilesize);
    }
    ds.grid(gx, gy) = gs_tile;
}

} // namespace

class BlackBoxGame final : public Game {
public:
    const char *name() const override { return "Black Box"; }
    const char *winhelp_topic() const override { return "games.blackbox"; }
    const char *htmlhelp_topic() const override { return "blackbox"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool has_encode_ui() const override { return true; }
    bool wants_statusbar() const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(8, 8, 5, 5);
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<std::array<int, 4>, 5> kPresets = {{
            { 5, 5, 3, 3 },
            { 8, 8, 5, 5 },
            { 8, 8, 3, 6 },
            { 10, 10, 5, 5 },
            { 10, 10, 4, 10 },
        }};
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &pr : kPresets) {
            std::string title = std::to_string(pr[0]) + "x" + std::to_string(pr[1]) + ", " +
                                (pr[2] == pr[3]
                                     ? std::to_string(pr[2]) + " balls"
                                     : std::to_string(pr[2]) + "-" + std::to_string(pr[3]) + " balls");
            out.push_back({std::move(title), std::make_unique<Params>(pr[0], pr[1], pr[2], pr[3])});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        params = Params{};
        std::string s(sv);
        const char *p = s.c_str();

        while (*p) {
            switch (*p++) {
            case 'w':
                params.w = std::atoi(p);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) p++;
                break;
            case 'h':
                params.h = std::atoi(p);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) p++;
                break;
            case 'm':
                params.minballs = std::atoi(p);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) p++;
                break;
            case 'M':
                params.maxballs = std::atoi(p);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) p++;
                break;
            default:
                break;
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        return "w" + std::to_string(p.w) + "h" + std::to_string(p.h) +
               "m" + std::to_string(p.minballs) + "M" + std::to_string(p.maxballs);
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string balls = (p.minballs == p.maxballs)
                                ? std::to_string(p.minballs)
                                : std::to_string(p.minballs) + "-" + std::to_string(p.maxballs);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::text("No. of balls", std::move(balls)),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        auto ret = std::make_unique<Params>();
        ret->w = std::atoi(cfg[0].sval.c_str());
        ret->h = std::atoi(cfg[1].sval.c_str());
        if (std::sscanf(cfg[2].sval.c_str(), "%d-%d", &ret->minballs, &ret->maxballs) < 2)
            ret->minballs = ret->maxballs = std::atoi(cfg[2].sval.c_str());
        return ret;
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 2 || p.h < 2)
            return "Width and height must both be at least two";
        if (p.w > 255 || p.h > 255)
            return "Widths and heights greater than 255 are not supported";
        if (p.minballs < 0)
            return "Negative number of balls";
        if (p.minballs < 1)
            return "Number of balls must be at least one";
        if (p.minballs > p.maxballs)
            return "Minimum number of balls may not be greater than maximum";
        if (p.minballs >= p.w * p.h)
            return "Too many balls to fit in grid";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        int nballs = p.minballs;
        if (p.maxballs > p.minballs)
            nballs += static_cast<int>(rs.upto(static_cast<unsigned long>(p.maxballs - p.minballs + 1)));

        Grid2D<char> grid(p.w, p.h, 0);
        std::vector<unsigned char> bmp(static_cast<std::size_t>(nballs * 2 + 2), 0);
        bmp[0] = static_cast<unsigned char>(p.w);
        bmp[1] = static_cast<unsigned char>(p.h);

        for (int i = 0; i < nballs; ++i) {
            int x = 0, y = 0;
            do {
                x = static_cast<int>(rs.upto(static_cast<unsigned long>(p.w)));
                y = static_cast<int>(rs.upto(static_cast<unsigned long>(p.h)));
            } while (grid(x, y));
            grid(x, y) = 1;
            bmp[static_cast<std::size_t>((i + 1) * 2 + 0)] = static_cast<unsigned char>(x);
            bmp[static_cast<std::size_t>((i + 1) * 2 + 1)] = static_cast<unsigned char>(y);
        }

        obfuscate_bitmap(bmp.data(), (nballs * 2 + 2) * 8, false);
        return hex_encode(bmp);
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        int dlen = static_cast<int>(desc.size());
        int nballs = ((dlen / 2) - 2) / 2;

        if (dlen < 4 || dlen % 4 || nballs < p.minballs || nballs > p.maxballs)
            return "Game description is wrong length";

        auto bmp = hex_decode(desc, nballs * 2 + 2);
        obfuscate_bitmap(bmp.data(), (nballs * 2 + 2) * 8, true);

        if (bmp[0] != p.w || bmp[1] != p.h)
            return "Game description is corrupted";
        for (int i = 0; i < nballs; ++i) {
            int x = bmp[static_cast<std::size_t>((i + 1) * 2 + 0)];
            int y = bmp[static_cast<std::size_t>((i + 1) * 2 + 1)];
            if (x < 0 || y < 0 || x >= p.w || y >= p.h)
                return "Game description is corrupted";
        }
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto st = std::make_unique<State>();
        int dlen = static_cast<int>(desc.size());

        st->minballs = p.minballs;
        st->maxballs = p.maxballs;
        st->nballs = ((dlen / 2) - 2) / 2;

        auto bmp = hex_decode(desc, st->nballs * 2 + 2);
        obfuscate_bitmap(bmp.data(), (st->nballs * 2 + 2) * 8, true);

        st->w = bmp[0];
        st->h = bmp[1];
        st->nlasers = 2 * (st->w + st->h);
        st->grid.resize(st->w + 2, st->h + 2, 0u);
        st->exits.assign(static_cast<std::size_t>(st->nlasers), kLaserEmpty);

        for (int i = 0; i < st->nballs; ++i) {
            st->grid(bmp[static_cast<std::size_t>((i + 1) * 2 + 0)] + 1,
                     bmp[static_cast<std::size_t>((i + 1) * 2 + 1)] + 1) = kBallCorrect;
        }
        return st;
    }

    std::optional<std::string> solve(const GameState &, const GameState &,
                                     const char *, const char **) const override {
        return std::string("S");
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cur_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    std::optional<std::string> encode_ui(const GameUI &gui) const override {
        const auto &ui = static_cast<const UI &>(gui);
        return "E" + std::to_string(ui.errors);
    }

    void decode_ui(GameUI &gui, std::string_view encoding, const GameState &) const override {
        auto &ui = static_cast<UI &>(gui);
        std::string enc(encoding);
        std::sscanf(enc.c_str(), "E%d", &ui.errors);
    }

    void changed_state(GameUI &gui, const GameState &, const GameState &new_gs) const override {
        auto &ui = static_cast<UI &>(gui);
        const auto &newstate = static_cast<const State &>(new_gs);
        if (newstate.justwrong && ui.newmove)
            ui.errors++;
        ui.newmove = false;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &state = static_cast<const State &>(gs);
        if (IS_CURSOR_SELECT(button) && ui.cur_visible && !state.reveal) {
            int gx = ui.cur_x, gy = ui.cur_y, rangeno = -1;
            if (gx == 0 && gy == 0 && button == CURSOR_SELECT) return "Check";
            if (gx >= 1 && gx <= state.w && gy >= 1 && gy <= state.h) {
                if (button == CURSOR_SELECT && !(state.grid(gx, gy) & kBallLock))
                    return (state.grid(gx, gy) & kBallGuess) ? "Clear" : "Ball";
                if (button == CURSOR_SELECT2)
                    return (state.grid(gx, gy) & kBallLock) ? "Unlock" : "Lock";
            }
            if (grid2range(state, gx, gy, rangeno)) {
                if (button == CURSOR_SELECT &&
                    state.exits[static_cast<std::size_t>(rangeno)] == kLaserEmpty)
                    return "Fire";
                if (button == CURSOR_SELECT2) {
                    int n = 0;
                    if (gy == 0 || gy > state.h) {
                        for (int y = 1; y <= state.h; ++y)
                            n += !!(state.grid(gx, y) & kBallLock);
                        return n > state.h / 2 ? "Unlock" : "Lock";
                    } else {
                        for (int x = 1; x <= state.w; ++x)
                            n += !!(state.grid(x, gy) & kBallLock);
                        return n > state.w / 2 ? "Unlock" : "Lock";
                    }
                }
            }
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        int gx = -1, gy = -1, rangeno = -1, wouldflash = 0;
        enum class Action {
            None, ToggleBall, ToggleLock, Fire, Reveal,
            ToggleColumnLock, ToggleRowLock
        } action = Action::None;
        MoveResult nullret = MoveResult::none();

        if (IS_CURSOR_MOVE(button)) {
            int cx = ui.cur_x, cy = ui.cur_y;
            move_cursor(button, &cx, &cy, state.w + 2, state.h + 2, false, nullptr);
            if ((cx == 0 && cy == 0 && !state.can_reveal()) ||
                (cx == 0 && cy == state.h + 1) ||
                (cx == state.w + 1 && cy == 0) ||
                (cx == state.w + 1 && cy == state.h + 1))
                return MoveResult::none();
            ui.cur_x = cx;
            ui.cur_y = cy;
            ui.cur_visible = true;
            return MoveResult::ui_update();
        }

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON) {
            gx = ds.from_draw(x);
            gy = ds.from_draw(y);
            ui.cur_visible = false;
            wouldflash = 1;
        } else if (button == LEFT_RELEASE) {
            ui.flash_laser = 0;
            return MoveResult::ui_update();
        } else if (IS_CURSOR_SELECT(button)) {
            if (ui.cur_visible) {
                gx = ui.cur_x;
                gy = ui.cur_y;
                ui.flash_laser = 0;
                wouldflash = 2;
            } else {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
            button = (button == CURSOR_SELECT2) ? RIGHT_BUTTON : LEFT_BUTTON;
        }

        if (gx != -1 && gy != -1) {
            if (gx == 0 && gy == 0 && button == LEFT_BUTTON)
                action = Action::Reveal;
            if (gx >= 1 && gx <= state.w && gy >= 1 && gy <= state.h) {
                if (button == LEFT_BUTTON) {
                    if (!(state.grid(gx, gy) & kBallLock))
                        action = Action::ToggleBall;
                } else {
                    action = Action::ToggleLock;
                }
            }
            if (grid2range(state, gx, gy, rangeno)) {
                if (button == LEFT_BUTTON)
                    action = Action::Fire;
                else if (gy == 0 || gy > state.h)
                    action = Action::ToggleColumnLock;
                else
                    action = Action::ToggleRowLock;
            }
        }

        std::string buf;
        switch (action) {
        case Action::ToggleBall:
            buf = "T" + std::to_string(gx) + "," + std::to_string(gy);
            break;
        case Action::ToggleLock:
            buf = "LB" + std::to_string(gx) + "," + std::to_string(gy);
            break;
        case Action::ToggleColumnLock:
            buf = "LC" + std::to_string(gx);
            break;
        case Action::ToggleRowLock:
            buf = "LR" + std::to_string(gy);
            break;
        case Action::Fire:
            if (state.reveal && state.exits[static_cast<std::size_t>(rangeno)] == kLaserEmpty)
                return nullret;
            ui.flash_laserno = static_cast<unsigned int>(rangeno);
            ui.flash_laser = wouldflash;
            nullret = MoveResult::ui_update();
            if (state.exits[static_cast<std::size_t>(rangeno)] != kLaserEmpty)
                return MoveResult::ui_update();
            buf = "F" + std::to_string(rangeno);
            break;
        case Action::Reveal:
            if (!state.can_reveal()) return nullret;
            if (ui.cur_visible) ui.cur_x = ui.cur_y = 1;
            buf = "R";
            break;
        default:
            return nullret;
        }
        if (state.reveal) return nullret;
        ui.newmove = true;
        return MoveResult::move(std::move(buf));
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        auto ret = std::make_unique<State>(from);
        int gx = -1, gy = -1, rangeno = -1;

        if (ret->justwrong) {
            ret->justwrong = false;
            for (auto &ex : ret->exits) {
                if (ex != kLaserEmpty)
                    ex &= ~(kLaserOmitted | kLaserWrong);
            }
        }

        if (move == "S") {
            check_guesses(*ret, false);
            return ret;
        }

        if (from.reveal || move.empty()) return nullptr;
        std::string mstr(move);

        switch (mstr[0]) {
        case 'T':
            std::sscanf(mstr.c_str() + 1, "%d,%d", &gx, &gy);
            if (gx < 1 || gy < 1 || gx > ret->w || gy > ret->h)
                return nullptr;
            if (ret->grid(gx, gy) & kBallGuess) {
                ret->nguesses--;
                ret->grid(gx, gy) &= ~kBallGuess;
            } else {
                ret->nguesses++;
                ret->grid(gx, gy) |= kBallGuess;
            }
            break;

        case 'F':
            std::sscanf(mstr.c_str() + 1, "%d", &rangeno);
            if (!ret->range_check(rangeno)) return nullptr;
            if (ret->exits[static_cast<std::size_t>(rangeno)] != kLaserEmpty)
                return nullptr;
            fire_laser(*ret, rangeno);
            break;

        case 'R':
            if (ret->nguesses < ret->minballs || ret->nguesses > ret->maxballs)
                return nullptr;
            check_guesses(*ret, true);
            break;

        case 'L': {
            if (mstr.size() < 2) return nullptr;
            int lcount = 0;
            switch (mstr[1]) {
            case 'B':
                std::sscanf(mstr.c_str() + 2, "%d,%d", &gx, &gy);
                if (gx < 1 || gy < 1 || gx > ret->w || gy > ret->h)
                    return nullptr;
                ret->grid(gx, gy) ^= kBallLock;
                break;
            case 'C':
                std::sscanf(mstr.c_str() + 2, "%d", &gx);
                if (gx < 1 || gx > ret->w) return nullptr;
                for (int y = 1; y <= ret->h; ++y)
                    if (ret->grid(gx, y) & kBallLock) lcount++;
                for (int y = 1; y <= ret->h; ++y) {
                    if (lcount > ret->h / 2) ret->grid(gx, y) &= ~kBallLock;
                    else                     ret->grid(gx, y) |= kBallLock;
                }
                break;
            case 'R':
                std::sscanf(mstr.c_str() + 2, "%d", &gy);
                if (gy < 1 || gy > ret->h) return nullptr;
                for (int x = 1; x <= ret->w; ++x)
                    if (ret->grid(x, gy) & kBallLock) lcount++;
                for (int x = 1; x <= ret->w; ++x) {
                    if (lcount > ret->w / 2) ret->grid(x, gy) &= ~kBallLock;
                    else                     ret->grid(x, gy) |= kBallLock;
                }
                break;
            default:
                return nullptr;
            }
            break;
        }

        default:
            return nullptr;
        }

        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        x = (p.w + 3) * tilesize;
        y = (p.h + 3) * tilesize;
    }

    void set_size(Drawing, GameDrawState &gds,
                  const GameParams &, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        ds.tilesize = tilesize;
        ds.crad = (tilesize - 1) / 2;
        ds.rrad = (3 * tilesize) / 8;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);

        ret[COL_BALL] = {0.0f, 0.0f, 0.0f};
        ret[COL_WRONG] = {1.0f, 0.0f, 0.0f};
        ret[COL_BUTTON] = {0.0f, 1.0f, 0.0f};
        ret[COL_CURSOR] = {1.0f, 0.0f, 0.0f};
        ret[COL_TEXT] = {0.0f, 0.0f, 0.0f};
        ret[COL_FLASHTEXT] = {0.0f, 1.0f, 0.0f};

        const RGB &bg = ret[COL_BACKGROUND];
        ret[COL_GRID]  = {bg.r * 0.9f, bg.g * 0.9f, bg.b * 0.9f};
        ret[COL_LOCK]  = {bg.r * 0.7f, bg.g * 0.7f, bg.b * 0.7f};
        ret[COL_COVER] = {bg.r * 0.5f, bg.g * 0.5f, bg.b * 0.5f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = st.w;
        ds->h = st.h;
        ds->grid.resize(st.w + 2, st.h + 2, 0u);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui,
                float animtime, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        int ts = ds.tilesize;
        bool isflash = false, force = false;

        if (flashtime > 0.0f) {
            int frame = static_cast<int>(flashtime / kFlashFrame);
            isflash = (frame % 2) == 0;
        }

        if (!ds.started) {
            int x0 = ds.to_draw(0) - 1, y0 = ds.to_draw(0) - 1;
            int x1 = ds.to_draw(state.w + 2), y1 = ds.to_draw(state.h + 2);

            dr.line(x0 + ts, y0 + ts, x0 + ts, y0,      COL_HIGHLIGHT);
            dr.line(x0 + ts, y0,      x1 - ts, y0,      COL_HIGHLIGHT);
            dr.line(x1 - ts, y0,      x1 - ts, y0 + ts, COL_LOWLIGHT);
            dr.line(x1 - ts, y0 + ts, x1,      y0 + ts, COL_HIGHLIGHT);
            dr.line(x1,      y0 + ts, x1,      y1 - ts, COL_LOWLIGHT);
            dr.line(x1,      y1 - ts, x1 - ts, y1 - ts, COL_LOWLIGHT);
            dr.line(x1 - ts, y1 - ts, x1 - ts, y1,      COL_LOWLIGHT);
            dr.line(x1 - ts, y1,      x0 + ts, y1,      COL_LOWLIGHT);
            dr.line(x0 + ts, y1,      x0 + ts, y1 - ts, COL_HIGHLIGHT);
            dr.line(x0 + ts, y1 - ts, x0,      y1 - ts, COL_LOWLIGHT);
            dr.line(x0,      y1 - ts, x0,      y0 + ts, COL_HIGHLIGHT);
            dr.line(x0,      y0 + ts, x0 + ts, y0 + ts, COL_HIGHLIGHT);

            dr.update(0, 0, ts * (state.w + 3), ts * (state.h + 3));
            force = true;
            ds.started = true;
        }

        if (isflash != ds.isflash) force = true;

        for (int x = 0; x < state.w; ++x)
            for (int y = 0; y < state.h; ++y)
                draw_arena_tile(dr, state, ds, ui, x, y, force, isflash);

        ds.flash_laserno = kLaserEmpty;
        if (ui.flash_laser == 1)
            ds.flash_laserno = ui.flash_laserno;
        else if (ui.flash_laser == 2 && animtime > 0.0f)
            ds.flash_laserno = ui.flash_laserno;

        for (int i = 0; i < 2 * (state.w + state.h); ++i)
            draw_laser_tile(dr, state, ds, ui, i, force);

        if (state.can_reveal()) {
            int outline = (ui.cur_visible && ui.cur_x == 0 && ui.cur_y == 0)
                              ? COL_CURSOR : COL_BALL;
            auto guard = dr.scoped_clip(ds.to_draw(0) - 1, ds.to_draw(0) - 1, ts + 1, ts + 1);
            dr.circle(ds.to_draw(0) + ds.crad - 1, ds.to_draw(0) + ds.crad - 1,
                      ds.crad - 1, outline, outline);
            dr.circle(ds.to_draw(0) + ds.crad - 1, ds.to_draw(0) + ds.crad - 1,
                      ds.crad - 3, COL_BUTTON, COL_BUTTON);
        } else {
            dr.rect(ds.to_draw(0) - 1, ds.to_draw(0) - 1, ts, ts, COL_BACKGROUND);
        }
        dr.update(ds.to_draw(0), ds.to_draw(0), ts, ts);
        ds.reveal = state.reveal;
        ds.isflash = isflash;

        std::string buf;
        if (ds.reveal) {
            if (state.nwrong == 0 && state.nmissed == 0 && state.nright >= state.minballs)
                buf = "CORRECT!";
            else
                buf = std::to_string(state.nwrong) + " wrong and " +
                      std::to_string(state.nmissed) + " missed balls.";
        } else if (state.justwrong) {
            buf = "Wrong! Guess again.";
        } else if (state.nguesses > state.maxballs) {
            buf = std::to_string(state.nguesses - state.maxballs) + " too many balls marked.";
        } else if (state.nguesses <= state.maxballs && state.nguesses >= state.minballs) {
            buf = "Click button to verify guesses.";
        } else if (state.maxballs == state.minballs) {
            buf = "Balls marked: " + std::to_string(state.nguesses) + " / " +
                  std::to_string(state.minballs);
        } else {
            buf = "Balls marked: " + std::to_string(state.nguesses) + " / " +
                  std::to_string(state.minballs) + "-" + std::to_string(state.maxballs) + ".";
        }
        if (ui.errors) {
            buf += " (" + std::to_string(ui.errors) + " error" + (ui.errors > 1 ? "s" : "") + ")";
        }
        dr.status_bar(buf);
    }

    float anim_length(const GameState &, const GameState &, int, GameUI *gui) const override {
        return (static_cast<const UI *>(gui)->flash_laser == 2) ? kCurAnim : 0.0f;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.reveal && newst.reveal)
            return 4.0f * kFlashFrame;
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cur_visible) {
            *x = ds.to_draw(ui.cur_x);
            *y = ds.to_draw(ui.cur_y);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        if (state.reveal) {
            if (state.nwrong == 0 && state.nmissed == 0 && state.nright >= state.minballs)
                return +1;
            return -1;
        }
        return 0;
    }
};

} // namespace puzzles::blackbox_game

PUZZLES_REGISTER_GAME(blackbox, puzzles::blackbox_game::BlackBoxGame)
