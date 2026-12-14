/*
 * guess.cpp: Mastermind clone.
 */

#include "puzzles/game.hpp"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::guess_game {

constexpr int kPegPreferSz = 32;

/* next three are multipliers for pegsz. It will look much nicer if
 * (2*kPegHint) + kPegGap = 1.0 as the hints are formatted like that. */
constexpr double kPegGap = 0.10;
constexpr double kPegHint = 0.35;
constexpr double kBorder = 0.5;

enum Colour {
    COL_BACKGROUND,
    COL_FRAME, COL_CURSOR, COL_FLASH, COL_HOLD,
    COL_EMPTY, /* must be COL_1 - 1 */
    COL_1, COL_2, COL_3, COL_4, COL_5, COL_6, COL_7, COL_8, COL_9, COL_10,
    COL_CORRECTPLACE, COL_CORRECTCOLOUR,
    NCOLOURS
};

enum Feedback {
    FEEDBACK_NONE = 0,
    FEEDBACK_CORRECTPLACE = 1,
    FEEDBACK_CORRECTCOLOUR = 2
};

/* Pegs can have these flags OR'ed into them. */
constexpr int kPegCursor = 0x1000;
constexpr int kPegHold = 0x2000;
constexpr int kPegLabelled = 0x4000;
constexpr int kPegFlags = kPegCursor | kPegHold | kPegLabelled;

struct Params : Cloneable<Params, GameParams> {
    int ncolours = 6;
    int npegs = 4;
    int nguesses = 10;
    bool allow_blank = false;
    bool allow_multiple = true;

    Params() = default;
    Params(int nc, int np, int ng, bool blank, bool mult)
        : ncolours(nc), npegs(np), nguesses(ng), allow_blank(blank), allow_multiple(mult) {}
};

struct PegRow {
    std::vector<int> pegs;     /* 0 is 'empty' */
    std::vector<int> feedback; /* may well be unused */

    PegRow() = default;
    explicit PegRow(int n) : pegs(static_cast<std::size_t>(n), 0),
                             feedback(static_cast<std::size_t>(n), 0) {}

    int npegs() const noexcept { return static_cast<int>(pegs.size()); }

    void invalidate() {
        std::fill(pegs.begin(), pegs.end(), -1);
        std::fill(feedback.begin(), feedback.end(), -1);
    }
};

struct State : Cloneable<State, GameState> {
    Params params;
    std::vector<PegRow> guesses; /* length params.nguesses */
    std::vector<bool> holds;
    PegRow solution;
    int next_go = 0; /* from 0 to nguesses-1; if next_go == nguesses then they've lost. */
    int solved = 0;  /* +1 = win, -1 = lose, 0 = still playing */
};

struct UI : GameUI {
    Params params;
    PegRow curr_pegs; /* half-finished current move */
    std::vector<bool> holds;
    int colour_cur = 0; /* position of up-down colour picker cursor */
    int peg_cur = 0;    /* position of left-right peg picker cursor */
    bool display_cur = false;
    bool markable = false;

    int drag_col = 0;
    int drag_x = 0;
    int drag_y = 0; /* x and y are *center* of peg! */
    int drag_opeg = -1; /* peg index, if dragged from a peg (from current guess), otherwise -1 */

    bool show_labels = false; /* label the colours with numbers */
    std::optional<PegRow> hint;
};

struct DrawState : GameDrawState {
    ::drawing *dr = nullptr;
    int nguesses = 0;
    std::vector<PegRow> guesses; /* same size as state->guesses */
    PegRow solution;             /* only displayed if state->solved */
    PegRow colours;              /* length ncolours, not npegs */

    int pegsz = 0, hintsz = 0, gapsz = 0; /* peg size (diameter), etc. */
    int pegrad = 0, hintrad = 0;          /* radius of peg, hint */
    int border = 0;
    int colx = 0, coly = 0;     /* origin of colours vertical bar */
    int guessx = 0, guessy = 0; /* origin of guesses */
    int solnx = 0, solny = 0;   /* origin of solution */
    int hintw = 0;              /* no. of hint tiles we're wide per row */
    int w = 0, h = 0;
    bool started = false;
    int solved = 0;
    int next_go = 0;

    blitter *blit_peg = nullptr;
    int drag_col = 0, blit_ox = 0, blit_oy = 0;

    ~DrawState() override {
        if (blit_peg && dr)
            blitter_free(dr, blit_peg);
    }

    int pegoff() const noexcept { return pegsz + gapsz; }
    int hintoff() const noexcept { return hintsz + gapsz; }
    int cgap() const noexcept { return std::max(gapsz / 2, 1); }

    int col_x(int) const noexcept { return colx; }
    int col_y(int c) const noexcept { return coly + c * pegoff(); }
    int col_w() const noexcept { return pegoff(); }
    int col_h() const noexcept { return colours.npegs() * pegoff(); }

    int guess_x(int, int p) const noexcept { return guessx + p * pegoff(); }
    int guess_y(int g, int) const noexcept { return guessy + g * pegoff(); }
    int guess_w() const noexcept { return solution.npegs() * pegoff(); }
    int guess_h() const noexcept { return nguesses * pegoff(); }

    int hint_ox() const noexcept { return guessx + guess_w() + gapsz; }
    int hint_oy() const noexcept { return guessy + (pegsz - hintoff() - hintsz) / 2; }
    int hint_x(int) const noexcept { return hint_ox(); }
    int hint_y(int g) const noexcept { return hint_oy() + g * pegoff(); }
    int hint_w() const noexcept { return (hintw * hintoff()) - gapsz; }

    int soln_ox() const noexcept { return guessx; }
    int soln_oy() const noexcept { return guessy + guess_h() + gapsz + 2; }
    int soln_w() const noexcept { return guess_w(); }
    int soln_h() const noexcept { return pegoff(); }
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

MoveResult from_c_move(char *r) {
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    return MoveResult::none();
}

bool is_markable(const Params &params, const PegRow &pegs) {
    int nset = 0;
    int nrequired = params.allow_blank ? 1 : params.npegs;
    std::vector<int> colcount(static_cast<std::size_t>(params.ncolours), 0);

    for (int i = 0; i < params.npegs; ++i) {
        int c = pegs.pegs[static_cast<std::size_t>(i)];
        if (c > 0) {
            assert(c <= params.ncolours);
            colcount[static_cast<std::size_t>(c - 1)]++;
            nset++;
        }
    }
    if (nset < nrequired) return false;

    if (!params.allow_multiple) {
        for (int i = 0; i < params.ncolours; ++i) {
            if (colcount[static_cast<std::size_t>(i)] > 1) return false;
        }
    }
    return true;
}

void set_peg(const Params &params, UI &ui, int peg, int col) {
    ui.curr_pegs.pegs[static_cast<std::size_t>(peg)] = col;
    ui.markable = is_markable(params, ui.curr_pegs);
}

int mark_pegs(PegRow &guess, const PegRow &solution, int ncols) {
    int nc_place = 0, nc_colour = 0;
    assert(guess.npegs() == solution.npegs());

    for (int i = 0; i < guess.npegs(); ++i) {
        if (guess.pegs[static_cast<std::size_t>(i)] == solution.pegs[static_cast<std::size_t>(i)])
            nc_place++;
    }

    /* nc_colour = sum(colours, min(#solution, #guess)) - nc_place */
    for (int i = 1; i <= ncols; ++i) {
        int n_guess = 0, n_solution = 0;
        for (int j = 0; j < guess.npegs(); ++j) {
            if (guess.pegs[static_cast<std::size_t>(j)] == i) n_guess++;
            if (solution.pegs[static_cast<std::size_t>(j)] == i) n_solution++;
        }
        nc_colour += std::min(n_guess, n_solution);
    }
    nc_colour -= nc_place;

    assert((nc_colour + nc_place) <= guess.npegs());

    std::fill(guess.feedback.begin(), guess.feedback.end(), FEEDBACK_NONE);
    int j = 0;
    for (int i = 0; i < nc_place; ++i)
        guess.feedback[static_cast<std::size_t>(j++)] = FEEDBACK_CORRECTPLACE;
    for (int i = 0; i < nc_colour; ++i)
        guess.feedback[static_cast<std::size_t>(j++)] = FEEDBACK_CORRECTCOLOUR;

    return nc_place;
}

std::string encode_move(const UI &ui) {
    std::string buf = "G";
    for (int i = 0; i < ui.curr_pegs.npegs(); ++i) {
        if (i > 0) buf.push_back(',');
        buf += std::to_string(ui.curr_pegs.pegs[static_cast<std::size_t>(i)]);
        if (ui.holds[static_cast<std::size_t>(i)]) buf.push_back('_');
    }
    return buf;
}

void compute_hint(const State &state, UI &ui) {
    int mincolour = 1, maxcolour = 0;

    for (int i = 0; i < state.next_go; ++i)
        for (int j = 0; j < state.params.npegs; ++j)
            if (state.guesses[static_cast<std::size_t>(i)].pegs[static_cast<std::size_t>(j)] > maxcolour)
                maxcolour = state.guesses[static_cast<std::size_t>(i)].pegs[static_cast<std::size_t>(j)];
    if (state.params.allow_multiple)
        maxcolour = std::min(maxcolour + 1, state.params.ncolours);
    else
        maxcolour = std::min(maxcolour + state.params.npegs, state.params.ncolours);

    bool increased = true;
    while (increased) {
        increased = false;
        for (int i = 0; i < state.next_go; ++i) {
            if (state.guesses[static_cast<std::size_t>(i)].feedback[0])
                continue;
            bool all_min = true;
            for (int j = 0; j < state.params.npegs; ++j) {
                if (state.guesses[static_cast<std::size_t>(i)].pegs[static_cast<std::size_t>(j)] != mincolour) {
                    all_min = false;
                    break;
                }
            }
            if (all_min) {
                ++mincolour;
                increased = true;
                break;
            }
        }
    }

    if (!ui.hint) {
        ui.hint.emplace(state.params.npegs);
        std::fill(ui.hint->pegs.begin(), ui.hint->pegs.end(), 1);
    }

    PegRow &hint = *ui.hint;
    while (hint.pegs[0] <= state.params.ncolours) {
        bool valid = is_markable(state.params, hint);
        if (valid) {
            for (int i = 0; i < state.next_go && valid; ++i) {
                mark_pegs(hint, state.guesses[static_cast<std::size_t>(i)], maxcolour);
                if (hint.feedback != state.guesses[static_cast<std::size_t>(i)].feedback)
                    valid = false;
            }
        }
        if (valid) {
            ui.curr_pegs.pegs = hint.pegs;
            ui.markable = true;
            ui.peg_cur = state.params.npegs;
            ui.display_cur = true;
            return;
        }
        for (int i = hint.npegs();
             ++hint.pegs[static_cast<std::size_t>(--i)], i && hint.pegs[static_cast<std::size_t>(i)] > maxcolour;
             hint.pegs[static_cast<std::size_t>(i)] = mincolour) {
        }
    }

    if (!ui.display_cur) {
        ui.display_cur = true;
    } else if (state.params.npegs == 1) {
        ui.display_cur = false;
    } else {
        ui.peg_cur = (ui.peg_cur + 1) % state.params.npegs;
    }
}

void draw_peg(Drawing dr, const DrawState &ds, int cx, int cy,
              bool moving, bool labelled, int col) {
    int cgap = ds.cgap();
    if (!moving)
        dr.rect(cx - cgap, cy - cgap, ds.pegsz + cgap * 2, ds.pegsz + cgap * 2,
                COL_BACKGROUND);
    if (ds.pegrad > 0) {
        dr.circle(cx + ds.pegrad, cy + ds.pegrad, ds.pegrad,
                  COL_EMPTY + col, col ? COL_FRAME : COL_EMPTY);
    } else {
        dr.rect(cx, cy, ds.pegsz, ds.pegsz, COL_EMPTY + col);
    }

    if (labelled && col) {
        char buf[2];
        buf[0] = static_cast<char>('0' + (col % 10));
        buf[1] = '\0';
        dr.text(cx + ds.pegrad, cy + ds.pegrad, FONT_VARIABLE, ds.pegrad,
                ALIGN_HCENTRE | ALIGN_VCENTRE, COL_FRAME, buf);
    }

    dr.update(cx - cgap, cy - cgap, ds.pegsz + cgap * 2, ds.pegsz + cgap * 2);
}

void draw_cursor(Drawing dr, const DrawState &ds, int x, int y) {
    int cgap = ds.cgap();
    dr.circle(x + ds.pegrad, y + ds.pegrad, ds.pegrad + cgap, -1, COL_CURSOR);
    dr.update(x - cgap, y - cgap, ds.pegsz + cgap * 2, ds.pegsz + cgap * 2);
}

void guess_redraw(Drawing dr, DrawState &ds, int guess,
                  const PegRow *src, const std::vector<bool> *holds,
                  int cur_col, bool force, bool labelled) {
    PegRow &dest = (guess == -1) ? ds.solution : ds.guesses[static_cast<std::size_t>(guess)];
    int rowx = (guess == -1) ? ds.soln_ox() : ds.guess_x(guess, 0);
    int rowy = (guess == -1) ? ds.soln_oy() : ds.guess_y(guess, 0);
    if (src) assert(src->npegs() == dest.npegs());

    for (int i = 0; i < dest.npegs(); ++i) {
        int scol = src ? src->pegs[static_cast<std::size_t>(i)] : 0;
        if (i == cur_col) scol |= kPegCursor;
        if (holds && (*holds)[static_cast<std::size_t>(i)]) scol |= kPegHold;
        if (labelled) scol |= kPegLabelled;

        if ((dest.pegs[static_cast<std::size_t>(i)] != scol) || force) {
            draw_peg(dr, ds, rowx + ds.pegoff() * i, rowy, false, labelled,
                     scol & ~kPegFlags);
            if (scol & kPegCursor)
                draw_cursor(dr, ds, rowx + ds.pegoff() * i, rowy);
            if (scol & kPegHold) {
                dr.rect(rowx + ds.pegoff() * i,
                        rowy + ds.pegsz + ds.gapsz / 2 - 2, ds.pegsz, 2, COL_HOLD);
            }
            dr.update(rowx + ds.pegoff() * i,
                      rowy + ds.pegsz + ds.gapsz / 2 - 2, ds.pegsz, 2);
        }
        dest.pegs[static_cast<std::size_t>(i)] = scol;
    }
}

void hint_redraw(Drawing dr, DrawState &ds, int guess,
                 const PegRow *src, bool force, bool cursor, bool markable) {
    PegRow &dest = ds.guesses[static_cast<std::size_t>(guess)];
    int emptycol = markable ? COL_FLASH : COL_EMPTY;
    if (src) assert(src->npegs() == dest.npegs());

    int hintlen = (dest.npegs() + 1) / 2;
    bool need_redraw = false;

    for (int i = 0; i < dest.npegs(); ++i) {
        int scol = src ? src->feedback[static_cast<std::size_t>(i)] : 0;
        if (i == 0 && cursor) scol |= kPegCursor;
        if (i == 0 && markable) scol |= kPegHold;
        if ((scol != dest.feedback[static_cast<std::size_t>(i)]) || force)
            need_redraw = true;
        dest.feedback[static_cast<std::size_t>(i)] = scol;
    }

    if (need_redraw) {
        int hinth = ds.hintsz + ds.gapsz + ds.hintsz;
        int hx = ds.hint_x(guess) - ds.gapsz;
        int hy = ds.hint_y(guess) - ds.gapsz;
        int hw = ds.hint_w() + ds.gapsz * 2;
        int hh = hinth + ds.gapsz * 2;

        dr.rect(hx, hy, hw, hh, COL_BACKGROUND);

        for (int i = 0; i < dest.npegs(); ++i) {
            int scol = src ? src->feedback[static_cast<std::size_t>(i)] : 0;
            int col = (scol == FEEDBACK_CORRECTPLACE) ? COL_CORRECTPLACE :
                      (scol == FEEDBACK_CORRECTCOLOUR) ? COL_CORRECTCOLOUR :
                      emptycol;

            int rowx = ds.hint_x(guess);
            int rowy = ds.hint_y(guess);
            if (i < hintlen) {
                rowx += ds.hintoff() * i;
            } else {
                rowx += ds.hintoff() * (i - hintlen);
                rowy += ds.hintoff();
            }
            if (ds.hintrad > 0) {
                dr.circle(rowx + ds.hintrad, rowy + ds.hintrad, ds.hintrad, col,
                          col == emptycol ? emptycol : COL_FRAME);
            } else {
                dr.rect(rowx, rowy, ds.hintsz, ds.hintsz, col);
            }
        }
        if (cursor) {
            int cgap = ds.cgap();
            int x1 = hx + cgap, y1 = hy + cgap;
            int x2 = hx + hw - cgap, y2 = hy + hh - cgap;
            dr.line(x1, y1, x2, y1, COL_CURSOR);
            dr.line(x2, y1, x2, y2, COL_CURSOR);
            dr.line(x2, y2, x1, y2, COL_CURSOR);
            dr.line(x1, y2, x1, y1, COL_CURSOR);
        }

        dr.update(hx, hy, hw, hh);
    }
}

void currmove_redraw(Drawing dr, const DrawState &ds, int guess, int col) {
    int ox = ds.guess_x(guess, 0), oy = ds.guess_y(guess, 0), off = ds.pegsz / 4;
    dr.rect(ox - off - 1, oy, 2, ds.pegsz, col);
    dr.update(ox - off - 1, oy, 2, ds.pegsz);
}

} // namespace

class GuessGame final : public Game {
public:
    const char *name() const override { return "Guess"; }
    const char *winhelp_topic() const override { return "games.guess"; }
    const char *htmlhelp_topic() const override { return "guess"; }
    int preferred_tilesize() const override { return kPegPreferSz; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool has_prefs() const override { return true; }
    bool has_encode_ui() const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        /* AFAIK this is the canonical Mastermind ruleset. */
        return std::make_unique<Params>(6, 4, 10, false, true);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.push_back({"Standard", std::make_unique<Params>(6, 4, 10, false, true)});
        out.push_back({"Super", std::make_unique<Params>(8, 5, 12, false, true)});
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        params = Params{};
        std::string s(sv);
        const char *p = s.c_str();

        while (*p) {
            switch (*p++) {
            case 'c':
                params.ncolours = std::atoi(p);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) p++;
                break;
            case 'p':
                params.npegs = std::atoi(p);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) p++;
                break;
            case 'g':
                params.nguesses = std::atoi(p);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) p++;
                break;
            case 'b':
                params.allow_blank = true;
                break;
            case 'B':
                params.allow_blank = false;
                break;
            case 'm':
                params.allow_multiple = true;
                break;
            case 'M':
                params.allow_multiple = false;
                break;
            default:
                break;
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        return "c" + std::to_string(p.ncolours) +
               "p" + std::to_string(p.npegs) +
               "g" + std::to_string(p.nguesses) +
               (p.allow_blank ? "b" : "B") +
               (p.allow_multiple ? "m" : "M");
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Colours", p.ncolours),
            ConfigField::integer("Pegs per guess", p.npegs),
            ConfigField::integer("Guesses", p.nguesses),
            ConfigField::boolean("Allow blanks", p.allow_blank),
            ConfigField::boolean("Allow duplicates", p.allow_multiple),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            std::atoi(cfg[2].sval.c_str()),
            cfg[3].bval,
            cfg[4].bval);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.ncolours < 2 || p.npegs < 2)
            return "Trivial solutions are uninteresting";
        if (p.ncolours > 10)
            return "Too many colours";
        if (p.nguesses < 1)
            return "Must have at least one guess";
        if (!p.allow_multiple && p.ncolours < p.npegs)
            return "Disallowing multiple colours requires at least as many colours as pegs";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::vector<unsigned char> bmp(static_cast<std::size_t>(p.npegs));
        std::vector<int> colcount(static_cast<std::size_t>(p.ncolours), 0);

        for (int i = 0; i < p.npegs; ++i) {
            int c = 0;
            do {
                c = static_cast<int>(rs.upto(static_cast<unsigned long>(p.ncolours)));
            } while (!p.allow_multiple && colcount[static_cast<std::size_t>(c)]);
            colcount[static_cast<std::size_t>(c)]++;
            bmp[static_cast<std::size_t>(i)] = static_cast<unsigned char>(c + 1);
        }
        obfuscate_bitmap(bmp.data(), p.npegs * 8, false);
        return hex_encode(bmp);
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (desc.size() != static_cast<std::size_t>(p.npegs) * 2)
            return "Game description is wrong length";
        auto bmp = hex_decode(desc, p.npegs);
        obfuscate_bitmap(bmp.data(), p.npegs * 8, true);
        for (int i = 0; i < p.npegs; ++i) {
            if (bmp[static_cast<std::size_t>(i)] < 1 ||
                bmp[static_cast<std::size_t>(i)] > p.ncolours)
                return "Game description is corrupted";
        }
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto st = std::make_unique<State>();
        st->params = p;
        st->guesses.assign(static_cast<std::size_t>(p.nguesses), PegRow(p.npegs));
        st->holds.assign(static_cast<std::size_t>(p.npegs), false);
        st->solution = PegRow(p.npegs);

        auto bmp = hex_decode(desc, p.npegs);
        obfuscate_bitmap(bmp.data(), p.npegs * 8, true);
        for (int i = 0; i < p.npegs; ++i)
            st->solution.pegs[static_cast<std::size_t>(i)] = static_cast<int>(bmp[static_cast<std::size_t>(i)]);

        st->next_go = 0;
        st->solved = 0;
        return st;
    }

    std::optional<std::string> solve(const GameState &, const GameState &,
                                     const char *, const char **) const override {
        return std::string("S");
    }

    std::unique_ptr<GameUI> new_ui(const GameState &gs) const override {
        auto ui = std::make_unique<UI>();
        if (reinterpret_cast<std::uintptr_t>(&gs) != 0) {
            const auto &st = static_cast<const State &>(gs);
            ui->params = st.params;
            ui->curr_pegs = PegRow(st.params.npegs);
            ui->holds.assign(static_cast<std::size_t>(st.params.npegs), false);
        }
        ui->display_cur = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        ui->drag_opeg = -1;
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        const auto &ui = static_cast<const UI &>(gui);
        return {
            ConfigField::boolean("Label colours with numbers", ui.show_labels, "show-labels"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        static_cast<UI &>(gui).show_labels = cfg[0].bval;
    }

    std::optional<std::string> encode_ui(const GameUI &gui) const override {
        const auto &ui = static_cast<const UI &>(gui);
        std::string ret;
        for (int i = 0; i < ui.curr_pegs.npegs(); ++i) {
            if (i > 0) ret.push_back(',');
            ret += std::to_string(ui.curr_pegs.pegs[static_cast<std::size_t>(i)]);
            if (ui.holds[static_cast<std::size_t>(i)]) ret.push_back('_');
        }
        return ret;
    }

    void decode_ui(GameUI &gui, std::string_view encoding, const GameState &) const override {
        auto &ui = static_cast<UI &>(gui);
        std::string enc(encoding);
        const char *p = enc.c_str();
        for (int i = 0; i < ui.curr_pegs.npegs(); ++i) {
            int val = std::atoi(p);
            if (val < 0 || val > ui.params.ncolours)
                val = 0; /* Remove invalid pegs. */
            ui.curr_pegs.pegs[static_cast<std::size_t>(i)] = val;
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) p++;
            if (*p == '_') {
                /* NB: old versions didn't store holds */
                ui.holds[static_cast<std::size_t>(i)] = true;
                p++;
            } else {
                ui.holds[static_cast<std::size_t>(i)] = false;
            }
            if (*p == ',') p++;
        }
        ui.markable = is_markable(ui.params, ui.curr_pegs);
    }

    void changed_state(GameUI &gui, const GameState &old_gs,
                       const GameState &new_gs) const override {
        auto &ui = static_cast<UI &>(gui);
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);

        if (newstate.next_go < oldstate.next_go)
            ui.hint.reset();

        for (int i = 0; i < newstate.solution.npegs(); ++i) {
            auto idx = static_cast<std::size_t>(i);
            ui.holds[idx] = newstate.solved ? false : newstate.holds[idx];
            if (newstate.solved || newstate.next_go == 0 || !ui.holds[idx]) {
                ui.curr_pegs.pegs[idx] = 0;
            } else {
                ui.curr_pegs.pegs[idx] =
                    newstate.guesses[static_cast<std::size_t>(newstate.next_go - 1)].pegs[idx];
            }
        }
        ui.markable = is_markable(newstate.params, ui.curr_pegs);
        if (!ui.markable && ui.peg_cur == newstate.solution.npegs())
            ui.peg_cur = 0;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &state = static_cast<const State &>(gs);
        if (state.solved) return "";
        if (button == CURSOR_SELECT) {
            if (ui.peg_cur == state.params.npegs) return "Submit";
            return "Place";
        }
        if (button == CURSOR_SELECT2 && ui.peg_cur != state.params.npegs)
            return "Hold";
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &from = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);

        int over_col = 0;           /* one-indexed */
        int over_guess = -1;        /* zero-indexed */
        int over_past_guess_y = -1; /* zero-indexed */
        int over_past_guess_x = -1; /* zero-indexed */
        bool over_hint = false;
        MoveResult ret = MoveResult::none();

        int guess_ox = ds.guess_x(from.next_go, 0);
        int guess_oy = ds.guess_y(from.next_go, 0);

        if (button == 'l' || button == 'L') {
            ui.show_labels = !ui.show_labels;
            return MoveResult::ui_update();
        }

        if (from.solved) return MoveResult::none();

        if (x >= ds.colx && x < (ds.colx + ds.col_w()) &&
            y >= ds.coly && y < (ds.coly + ds.col_h())) {
            over_col = ((y - ds.coly) / ds.pegoff()) + 1;
            assert(over_col >= 1 && over_col <= ds.colours.npegs());
        } else if (x >= guess_ox &&
                   y >= guess_oy && y < (guess_oy + ds.guess_h())) {
            if (x < (guess_ox + ds.guess_w())) {
                over_guess = (x - guess_ox) / ds.pegoff();
                assert(over_guess >= 0 && over_guess < ds.solution.npegs());
            } else {
                over_hint = true;
            }
        } else if (x >= guess_ox && x < (guess_ox + ds.guess_w()) &&
                   y >= ds.guessy && y < guess_oy) {
            over_past_guess_y = (y - ds.guessy) / ds.pegoff();
            over_past_guess_x = (x - guess_ox) / ds.pegoff();
            assert(over_past_guess_y >= 0 && over_past_guess_y < from.next_go);
            assert(over_past_guess_x >= 0 && over_past_guess_x < ds.solution.npegs());
        }

        assert(ds.blit_peg);

        /* mouse input */
        if (button == LEFT_BUTTON) {
            if (over_col > 0) {
                ui.drag_col = over_col;
                ui.drag_opeg = -1;
            } else if (over_guess > -1) {
                int col = ui.curr_pegs.pegs[static_cast<std::size_t>(over_guess)];
                if (col) {
                    ui.drag_col = col;
                    ui.drag_opeg = over_guess;
                }
            } else if (over_past_guess_y > -1) {
                int col = from.guesses[static_cast<std::size_t>(over_past_guess_y)]
                              .pegs[static_cast<std::size_t>(over_past_guess_x)];
                if (col) {
                    ui.drag_col = col;
                    ui.drag_opeg = -1;
                }
            }
            if (ui.drag_col) {
                ui.drag_x = x;
                ui.drag_y = y;
                ret = MoveResult::ui_update();
            }
        } else if (button == LEFT_DRAG && ui.drag_col) {
            ui.drag_x = x;
            ui.drag_y = y;
            ret = MoveResult::ui_update();
        } else if (button == LEFT_RELEASE && ui.drag_col) {
            if (over_guess > -1) {
                set_peg(from.params, ui, over_guess, ui.drag_col);
            } else if (ui.drag_opeg > -1) {
                set_peg(from.params, ui, ui.drag_opeg, 0);
            }
            ui.drag_col = 0;
            ui.drag_opeg = -1;
            ui.display_cur = false;
            ret = MoveResult::ui_update();
        } else if (button == RIGHT_BUTTON) {
            if (over_guess > -1) {
                ui.holds[static_cast<std::size_t>(over_guess)] =
                    !ui.holds[static_cast<std::size_t>(over_guess)];
                ret = MoveResult::ui_update();
            }
        } else if (button == LEFT_RELEASE && over_hint && ui.markable) {
            ret = MoveResult::move(encode_move(ui));
        }

        /* keyboard input */
        if (IS_CURSOR_MOVE(button)) {
            int maxcur = from.params.npegs + (ui.markable ? 1 : 0);
            ret = from_c_move(move_cursor(button, &ui.peg_cur, &ui.colour_cur,
                                          maxcur, from.params.ncolours,
                                          false, &ui.display_cur));
        } else if (button == 'h' || button == 'H' || button == '?') {
            compute_hint(from, ui);
            ret = MoveResult::ui_update();
        } else if (button == CURSOR_SELECT) {
            ui.display_cur = true;
            if (ui.peg_cur == from.params.npegs) {
                ret = MoveResult::move(encode_move(ui));
            } else {
                set_peg(from.params, ui, ui.peg_cur, ui.colour_cur + 1);
                ret = MoveResult::ui_update();
            }
        } else if (((button >= '1' && button <= '0' + from.params.ncolours) ||
                    (button == '0' && from.params.ncolours == 10)) &&
                   ui.peg_cur < from.params.npegs) {
            ui.display_cur = true;
            set_peg(from.params, ui, ui.peg_cur,
                    button == '0' ? 10 : button - '0');
            if (ui.peg_cur + 1 < from.params.npegs + (ui.markable ? 1 : 0))
                ui.peg_cur++;
            ret = MoveResult::ui_update();
        } else if (button == 'D' || button == 'd' || button == '\b') {
            if (ui.peg_cur == from.params.npegs)
                return MoveResult::none();
            if (!ui.display_cur || ui.curr_pegs.pegs[static_cast<std::size_t>(ui.peg_cur)] != 0) {
                ui.display_cur = true;
                set_peg(from.params, ui, ui.peg_cur, 0);
                ret = MoveResult::ui_update();
            } else {
                ret = MoveResult::no_effect();
            }
        } else if (button == CURSOR_SELECT2) {
            if (ui.peg_cur == from.params.npegs)
                return MoveResult::none();
            ui.display_cur = true;
            ui.holds[static_cast<std::size_t>(ui.peg_cur)] =
                !ui.holds[static_cast<std::size_t>(ui.peg_cur)];
            ret = MoveResult::ui_update();
        }
        return ret;
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs, std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);

        if (move == "S") {
            auto ret = std::make_unique<State>(from);
            ret->solved = -1;
            return ret;
        }
        if (!move.empty() && move[0] == 'G') {
            if (from.solved) return nullptr;
            std::string mstr(move);
            const char *p = mstr.c_str() + 1;

            auto ret = std::make_unique<State>(from);
            int min_colour = from.params.allow_blank ? 0 : 1;

            for (int i = 0; i < from.solution.npegs(); ++i) {
                int val = std::atoi(p);
                if (val < min_colour || val > from.params.ncolours)
                    return nullptr;
                auto idx = static_cast<std::size_t>(i);
                ret->guesses[static_cast<std::size_t>(from.next_go)].pegs[idx] = val;
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) p++;
                if (*p == '_') {
                    ret->holds[idx] = true;
                    p++;
                } else {
                    ret->holds[idx] = false;
                }
                if (*p == ',') p++;
            }

            int nc_place = mark_pegs(ret->guesses[static_cast<std::size_t>(from.next_go)],
                                     ret->solution, ret->params.ncolours);

            if (nc_place == ret->solution.npegs()) {
                ret->solved = +1;
            } else {
                ret->next_go = from.next_go + 1;
                if (ret->next_go >= ret->params.nguesses)
                    ret->solved = -1;
            }
            return ret;
        }
        return nullptr;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int hintw = (p.npegs + 1) / 2;

        double hmul = kBorder * 2.0 +          /* border */
                      1.0 * 2.0 +              /* vertical colour bar */
                      1.0 * p.npegs +          /* guess pegs */
                      kPegGap * p.npegs +      /* guess gaps */
                      kPegHint * hintw +       /* hint pegs */
                      kPegGap * (hintw - 1);   /* hint gaps */

        double vmul_c = kBorder * 2.0 +
                        1.0 * p.ncolours +
                        kPegGap * (p.ncolours - 1);

        double vmul_g = kBorder * 2.0 +
                        1.0 * (p.nguesses + 1) +
                        kPegGap * (p.nguesses + 1);

        double vmul = std::max(vmul_c, vmul_g);

        x = static_cast<int>(std::ceil(static_cast<double>(tilesize) * hmul));
        y = static_cast<int>(std::ceil(static_cast<double>(tilesize) * vmul));
    }

    void set_size(Drawing dr, GameDrawState &gds,
                  const GameParams &gp, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &p = static_cast<const Params &>(gp);

        ds.dr = dr.raw();
        ds.pegsz = tilesize;
        ds.hintsz = static_cast<int>(static_cast<double>(ds.pegsz) * kPegHint);
        ds.gapsz = static_cast<int>(static_cast<double>(ds.pegsz) * kPegGap);
        ds.border = static_cast<int>(static_cast<double>(ds.pegsz) * kBorder);

        ds.pegrad = (ds.pegsz - 1) / 2;
        ds.hintrad = (ds.hintsz - 1) / 2;

        int colh = ((ds.pegsz + ds.gapsz) * p.ncolours) - ds.gapsz;
        int guessh = ((ds.pegsz + ds.gapsz) * p.nguesses) + ds.gapsz + ds.pegsz;

        compute_size(gp, tilesize, nullptr, ds.w, ds.h);
        ds.colx = ds.border;
        ds.coly = (ds.h - colh) / 2;

        ds.guessx = ds.solnx = ds.border + ds.pegsz * 2;
        ds.guessy = (ds.h - guessh) / 2;
        ds.solny = ds.guessy + ((ds.pegsz + ds.gapsz) * p.nguesses) + ds.gapsz;

        assert(ds.pegsz > 0);
        assert(!ds.blit_peg); /* set_size is never called twice */
        ds.blit_peg = blitter_new(dr.raw(), ds.pegsz + 2, ds.pegsz + 2);
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3] = {0.0f, 0.0f, 0.0f};
        frontend_default_colour(fe, bg);

        ret[COL_1] = {1.0f, 0.0f, 0.0f};             /* red */
        ret[COL_2] = {1.0f, 1.0f, 0.0f};             /* yellow */
        ret[COL_3] = {0.0f, 1.0f, 0.0f};             /* green */
        ret[COL_4] = {0.2f, 0.3f, 1.0f};             /* blue */
        ret[COL_5] = {1.0f, 0.5f, 0.0f};             /* orange */
        ret[COL_6] = {0.5f, 0.0f, 0.7f};             /* purple */
        ret[COL_7] = {0.5f, 0.3f, 0.3f};             /* brown */
        ret[COL_8] = {0.4f, 0.8f, 1.0f};             /* light blue */
        ret[COL_9] = {0.7f, 1.0f, 0.7f};             /* light green */
        ret[COL_10] = {1.0f, 0.6f, 1.0f};            /* pink */

        ret[COL_FRAME] = {0.0f, 0.0f, 0.0f};
        ret[COL_CURSOR] = {0.0f, 0.0f, 0.0f};
        ret[COL_FLASH] = {0.5f, 1.0f, 1.0f};
        ret[COL_HOLD] = {1.0f, 0.5f, 0.5f};
        ret[COL_CORRECTPLACE] = {0.0f, 0.0f, 0.0f};
        ret[COL_CORRECTCOLOUR] = {1.0f, 1.0f, 1.0f};

        float maxc = std::max({bg[0], bg[1], bg[2]});
        if (maxc * 1.2f > 1.0f) {
            for (float &c : bg) c /= (maxc * 1.2f);
        }
        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_EMPTY] = {bg[0] * 2.0f / 3.0f, bg[1] * 2.0f / 3.0f, bg[2] * 2.0f / 3.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing dr, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->dr = dr.raw();
        ds->nguesses = st.params.nguesses;
        ds->guesses.resize(static_cast<std::size_t>(st.params.nguesses));
        for (int i = 0; i < st.params.nguesses; ++i) {
            ds->guesses[static_cast<std::size_t>(i)] = PegRow(st.params.npegs);
            ds->guesses[static_cast<std::size_t>(i)].invalidate();
        }
        ds->solution = PegRow(st.params.npegs);
        ds->solution.invalidate();
        ds->colours = PegRow(st.params.ncolours);
        ds->colours.invalidate();
        ds->hintw = (st.params.npegs + 1) / 2;
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        bool new_move = (state.next_go != ds.next_go) || !ds.started;

        if (!ds.started) {
            dr.rect(ds.soln_ox(), ds.soln_oy() - ds.gapsz - 1, ds.soln_w(), 2, COL_FRAME);
            dr.update(0, 0, ds.w, ds.h);
        }

        if (ds.drag_col != 0) {
            blitter_load(dr.raw(), ds.blit_peg, ds.blit_ox, ds.blit_oy);
            dr.update(ds.blit_ox, ds.blit_oy, ds.pegsz, ds.pegsz);
        }

        /* draw the colours */
        for (int i = 0; i < state.params.ncolours; ++i) {
            int val = i + 1;
            if (ui.display_cur && ui.colour_cur == i)
                val |= kPegCursor;
            if (ui.show_labels)
                val |= kPegHold;
            if (ds.colours.pegs[static_cast<std::size_t>(i)] != val) {
                draw_peg(dr, ds, ds.col_x(i), ds.col_y(i), false, ui.show_labels, i + 1);
                if (val & kPegCursor)
                    draw_cursor(dr, ds, ds.col_x(i), ds.col_y(i));
                ds.colours.pegs[static_cast<std::size_t>(i)] = val;
            }
        }

        /* draw the guesses (so far) and the hints (postponing the
         * next_go'th to not overrender the top of the circular cursor) */
        for (int i = state.params.nguesses - 1; i >= 0; --i) {
            if (i < state.next_go || state.solved) {
                guess_redraw(dr, ds, i, &state.guesses[static_cast<std::size_t>(i)],
                             nullptr, -1, false, ui.show_labels);
                hint_redraw(dr, ds, i, &state.guesses[static_cast<std::size_t>(i)],
                            i == (state.next_go - 1), false, false);
            } else if (i > state.next_go) {
                guess_redraw(dr, ds, i, nullptr, nullptr, -1, false, ui.show_labels);
                hint_redraw(dr, ds, i, nullptr, false, false, false);
            }
        }
        if (!state.solved) {
            guess_redraw(dr, ds, state.next_go, &ui.curr_pegs,
                         &ui.holds, ui.display_cur ? ui.peg_cur : -1, false,
                         ui.show_labels);
            hint_redraw(dr, ds, state.next_go, nullptr, true,
                        ui.display_cur && ui.peg_cur == state.params.npegs,
                        ui.markable);
        }

        /* draw the 'current move' and 'able to mark' sign. */
        if (new_move)
            currmove_redraw(dr, ds, ds.next_go, COL_BACKGROUND);
        if (!state.solved)
            currmove_redraw(dr, ds, state.next_go, COL_HOLD);

        /* draw the solution (or the big rectangle) */
        if ((!state.solved != !ds.solved) || !ds.started) {
            dr.rect(ds.soln_ox(), ds.soln_oy(), ds.soln_w(), ds.soln_h(),
                    state.solved ? COL_BACKGROUND : COL_EMPTY);
            dr.update(ds.soln_ox(), ds.soln_oy(), ds.soln_w(), ds.soln_h());
        }
        if (state.solved)
            guess_redraw(dr, ds, -1, &state.solution, nullptr, -1, !ds.solved,
                         ui.show_labels);
        ds.solved = state.solved;
        ds.next_go = state.next_go;

        if (ui.drag_col != 0) {
            int ox = ui.drag_x - (ds.pegsz / 2);
            int oy = ui.drag_y - (ds.pegsz / 2);
            ds.blit_ox = ox - 1;
            ds.blit_oy = oy - 1;
            blitter_save(dr.raw(), ds.blit_peg, ds.blit_ox, ds.blit_oy);
            draw_peg(dr, ds, ox, oy, true, ui.show_labels, ui.drag_col);
        }
        ds.drag_col = ui.drag_col;
        ds.started = true;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &gs, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        const auto &state = static_cast<const State &>(gs);
        if (ui.display_cur && !state.solved) {
            int cgap = ds.cgap();
            *x = ds.guess_x(state.next_go, ui.peg_cur) - cgap;
            *y = ds.guess_y(state.next_go, ui.peg_cur) - cgap;
            *w = *h = 2 * (ds.pegrad + cgap) + 1;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).solved;
    }
};

} // namespace puzzles::guess_game

PUZZLES_REGISTER_GAME(guess, puzzles::guess_game::GuessGame)
