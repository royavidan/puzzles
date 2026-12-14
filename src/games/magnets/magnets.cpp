/*
 * magnets.cpp: implementation of janko.at 'magnets puzzle' game.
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
#include <ctime>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace puzzles::magnets_game {

#ifdef STANDALONE_SOLVER
static bool verbose = false;
#endif

enum Colour {
    COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT,
    COL_TEXT, COL_ERROR, COL_CURSOR, COL_DONE,
    COL_NEUTRAL, COL_NEGATIVE, COL_POSITIVE, COL_NOT,
    NCOLOURS
};

enum CellState { EMPTY = 0, NEUTRAL = EMPTY, POSITIVE = 1, NEGATIVE = 2 };

#if defined DEBUGGING || defined STANDALONE_SOLVER
constexpr std::array<const char *, 3> kCellNames = { "neutral", "positive", "negative" };
constexpr const char *cell_name(int w) noexcept {
    return (w < 0 || w > 2) ? "(out of range)" : kCellNames[w];
}
#endif

constexpr char grid2char(int g) noexcept {
    return (g >= 0 && g <= 2) ? ".+-"[g] : '?';
}

constexpr int char2grid(char c) noexcept {
    return (c == '+') ? POSITIVE : (c == '-') ? NEGATIVE : NEUTRAL;
}

constexpr int opposite(int x) noexcept {
    return (x * 2) % 3;
}

constexpr float kFlashTime = 0.7f;
constexpr int kPreferredTileSize = 32;

enum Difficulty {
    DIFF_EASY,
    DIFF_TRICKY,
    DIFFCOUNT
};

constexpr std::array<const char *, DIFFCOUNT + 1> kDiffNames = {
    "Easy", "Tricky", "(count)"
};
constexpr std::array<char, DIFFCOUNT> kDiffChars = { 'e', 't' };
constexpr const char *kDiffConfig = ":Easy:Tricky";

constexpr unsigned int GS_ERROR       = 1;
constexpr unsigned int GS_SET         = 2;
constexpr unsigned int GS_NOTPOSITIVE = 4;
constexpr unsigned int GS_NOTNEGATIVE = 8;
constexpr unsigned int GS_NOTNEUTRAL  = 16;
constexpr unsigned int GS_MARK        = 32;
constexpr unsigned int GS_NOTMASK     = GS_NOTPOSITIVE | GS_NOTNEGATIVE | GS_NOTNEUTRAL;

constexpr unsigned int not_flag(int w) noexcept {
    return (w == NEUTRAL)  ? GS_NOTNEUTRAL  :
           (w == POSITIVE) ? GS_NOTPOSITIVE :
           (w == NEGATIVE) ? GS_NOTNEGATIVE : 0;
}

constexpr unsigned long DS_WHICH_MASK = 0xf;
constexpr unsigned long DS_ERROR      = 0x10;
constexpr unsigned long DS_CURSOR     = 0x20;
constexpr unsigned long DS_SET        = 0x40;
constexpr unsigned long DS_NOTPOS     = 0x80;
constexpr unsigned long DS_NOTNEG     = 0x100;
constexpr unsigned long DS_NOTNEU     = 0x200;
constexpr unsigned long DS_FLASH      = 0x400;

struct SFreeDeleter {
    void operator()(void *p) const noexcept { sfree(p); }
};

MoveResult from_c_move(char *r) {
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_NO_EFFECT) return MoveResult::no_effect();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    if (r == nullptr) return MoveResult::none();
    std::unique_ptr<char, SFreeDeleter> owned(r);
    return MoveResult::move(std::string(owned.get()));
}

struct Params : Cloneable<Params, GameParams> {
    int w = 6;
    int h = 5;
    int diff = DIFF_TRICKY;
    bool stripclues = true;

    Params() = default;
    Params(int w_, int h_, int diff_, bool strip_)
        : w(w_), h(h_), diff(diff_), stripclues(strip_) {}
};

struct Common {
    std::vector<int> dominoes; /* size w*h */
    std::vector<int> rowcount; /* size 3*h */
    std::vector<int> colcount; /* size 3*w */

    Common(int w, int h)
        : dominoes(static_cast<std::size_t>(w * h), 0),
          rowcount(static_cast<std::size_t>(h * 3), 0),
          colcount(static_cast<std::size_t>(w * 3), 0) {}
};

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int wh = 0;
    Grid2D<int> grid;
    Grid2D<unsigned int> flags;
    bool solved = false;
    bool completed = false;
    bool numbered = false;
    std::vector<bool> counts_done;
    std::shared_ptr<Common> common;

    bool in_grid(int x, int y) const noexcept {
        return x >= 0 && x < w && y >= 0 && y < h;
    }

    bool possible(int idx, int which) const noexcept {
        return !(flags[idx] & not_flag(which));
    }
};

struct UI : GameUI {
    int cur_x = 0;
    int cur_y = 0;
    bool cur_visible = false;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    bool started = false;
    bool solved = false;
    int w = 0;
    int h = 0;
    std::vector<unsigned long> what;
    std::vector<unsigned long> colwhat;
    std::vector<unsigned long> rowwhat;

    int border() const noexcept { return tilesize / 8; }
    int coord(int x) const noexcept { return (x + 1) * tilesize + border(); }
    int from_coord(int x) const noexcept { return (x - border()) / tilesize - 1; }
};

namespace {

constexpr int kDefaultPreset = 2;
struct PresetDef { int w; int h; int diff; bool stripclues; };
constexpr std::array<PresetDef, 8> kPresets = {{
    {  6, 5, DIFF_EASY,   false },
    {  6, 5, DIFF_TRICKY, false },
    {  6, 5, DIFF_TRICKY, true  },
    {  8, 7, DIFF_EASY,   false },
    {  8, 7, DIFF_TRICKY, false },
    {  8, 7, DIFF_TRICKY, true  },
    { 10, 9, DIFF_TRICKY, false },
    { 10, 9, DIFF_TRICKY, true  },
}};

void clear_state(State &ret) {
    ret.solved = false;
    ret.completed = false;
    ret.numbered = false;

    std::fill(ret.common->rowcount.begin(), ret.common->rowcount.end(), 0);
    std::fill(ret.common->colcount.begin(), ret.common->colcount.end(), 0);
    std::fill(ret.counts_done.begin(), ret.counts_done.end(), false);

    ret.grid.fill(EMPTY);
    ret.flags.fill(0);
    for (int i = 0; i < ret.wh; ++i)
        ret.common->dominoes[i] = i;
}

std::unique_ptr<State> new_state(int w, int h) {
    auto ret = std::make_unique<State>();
    ret->w = w;
    ret->h = h;
    ret->wh = w * h;
    ret->grid.resize(w, h, EMPTY);
    ret->flags.resize(w, h, 0);
    ret->counts_done.assign(static_cast<std::size_t>((h + w) * 2), false);
    ret->common = std::make_shared<Common>(w, h);
    clear_state(*ret);
    return ret;
}

char n2c(int num) noexcept {
    if (num == -1) return '.';
    if (num < 10) return static_cast<char>('0' + num);
    if (num < 10 + 26) return static_cast<char>('a' + num - 10);
    return static_cast<char>('A' + num - 10 - 26);
}

int c2n(char c) noexcept {
    if (std::isdigit(static_cast<unsigned char>(c)))
        return c - '0';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z')
        return c - 'A' + 10 + 26;
    return -1;
}

const char *readrow(const char *desc, int n, std::vector<int> &array, int off,
                    const char *&prob) {
    char c = 0;
    for (int i = 0; i < n; ++i) {
        c = *desc++;
        if (c == 0) {
            prob = "Game description too short";
            return nullptr;
        }
        int num;
        if (c == '.') {
            num = -1;
        } else {
            num = c2n(c);
            if (num < 0) {
                prob = "Game description contained unexpected characters";
                return nullptr;
            }
        }
        array[i * 3 + off] = num;
    }
    c = *desc++;
    if (c != ',') {
        prob = (c == 0) ? "Game description too short"
                        : "Game description contained unexpected characters";
        return nullptr;
    }
    return desc;
}

std::unique_ptr<State> new_game_int(const Params &params, const char *desc,
                                    const char *&prob) {
    auto state = new_state(params.w, params.h);
    prob = nullptr;

    desc = readrow(desc, state->w, state->common->colcount, POSITIVE, prob);
    if (prob) return nullptr;
    desc = readrow(desc, state->h, state->common->rowcount, POSITIVE, prob);
    if (prob) return nullptr;
    desc = readrow(desc, state->w, state->common->colcount, NEGATIVE, prob);
    if (prob) return nullptr;
    desc = readrow(desc, state->h, state->common->rowcount, NEGATIVE, prob);
    if (prob) return nullptr;

    auto &colcount = state->common->colcount;
    for (int x = 0; x < state->w; ++x) {
        if (colcount[x * 3 + POSITIVE] < 0 || colcount[x * 3 + NEGATIVE] < 0) {
            colcount[x * 3 + NEUTRAL] = -1;
        } else {
            colcount[x * 3 + NEUTRAL] =
                state->h - colcount[x * 3 + POSITIVE] - colcount[x * 3 + NEGATIVE];
            if (colcount[x * 3 + NEUTRAL] < 0) {
                prob = "Column counts inconsistent";
                return nullptr;
            }
        }
    }
    auto &rowcount = state->common->rowcount;
    for (int y = 0; y < state->h; ++y) {
        if (rowcount[y * 3 + POSITIVE] < 0 || rowcount[y * 3 + NEGATIVE] < 0) {
            rowcount[y * 3 + NEUTRAL] = -1;
        } else {
            rowcount[y * 3 + NEUTRAL] =
                state->w - rowcount[y * 3 + POSITIVE] - rowcount[y * 3 + NEGATIVE];
            if (rowcount[y * 3 + NEUTRAL] < 0) {
                prob = "Row counts inconsistent";
                return nullptr;
            }
        }
    }

    for (int y = 0; y < state->h; ++y) {
        for (int x = 0; x < state->w; ++x) {
            int idx = y * state->w + x;
            char c;
            do {
                c = *desc++;
            } while (c == ',');

            if (c == 'L') state->common->dominoes[idx] = idx + 1;
            else if (c == 'R') state->common->dominoes[idx] = idx - 1;
            else if (c == 'T') state->common->dominoes[idx] = idx + state->w;
            else if (c == 'B') state->common->dominoes[idx] = idx - state->w;
            else if (c == '*') state->common->dominoes[idx] = idx;
            else {
                prob = (c == 0) ? "Game description too short"
                                : "Game description contained unexpected characters";
                return nullptr;
            }
        }
    }

    for (int idx = 0; idx < state->wh; ++idx) {
        int other = state->common->dominoes[idx];
        if (other < 0 || other >= state->wh ||
            (other % state->w != idx % state->w &&
             other / state->w != idx / state->w) ||
            state->common->dominoes[other] != idx) {
            prob = "Domino descriptions inconsistent";
            return nullptr;
        }
        if (other == idx) {
            state->grid[idx] = NEUTRAL;
            state->flags[idx] |= GS_SET;
        }
    }
    state->numbered = true;
    return state;
}

std::string generate_desc(const State &st) {
    int w = st.w, h = st.h;
    std::string desc;
    desc.reserve(static_cast<std::size_t>(st.wh + 2 * (w + h) + 4));

    for (int x = 0; x < w; ++x) desc.push_back(n2c(st.common->colcount[x * 3 + POSITIVE]));
    desc.push_back(',');
    for (int y = 0; y < h; ++y) desc.push_back(n2c(st.common->rowcount[y * 3 + POSITIVE]));
    desc.push_back(',');
    for (int x = 0; x < w; ++x) desc.push_back(n2c(st.common->colcount[x * 3 + NEGATIVE]));
    desc.push_back(',');
    for (int y = 0; y < h; ++y) desc.push_back(n2c(st.common->rowcount[y * 3 + NEGATIVE]));
    desc.push_back(',');

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int idx = y * w + x;
            int other = st.common->dominoes[idx];
            if (other == idx) desc.push_back('*');
            else if (other == idx + 1) desc.push_back('L');
            else if (other == idx - 1) desc.push_back('R');
            else if (other == idx + w) desc.push_back('T');
            else if (other == idx - w) desc.push_back('B');
            else assert(!"mad domino orientation");
        }
    }
    return desc;
}

void append_hborder(const State &state, std::string &out) {
    out += " +";
    out.append(static_cast<std::size_t>(state.w * 2 - 1), '-');
    out += "+\n";
}

std::string format_text(const State &state) {
    std::string ret;
    ret.reserve(static_cast<std::size_t>((state.w * 2 + 4) * (state.h * 2 + 4) + 2));

    ret.push_back('+');
    for (int x = 0; x < state.w; ++x) {
        ret.push_back(' ');
        ret.push_back(n2c(state.common->colcount[x * 3 + POSITIVE]));
    }
    ret.push_back('\n');

    append_hborder(state, ret);

    for (int y = 0; y < state.h; ++y) {
        ret.push_back(n2c(state.common->rowcount[y * 3 + POSITIVE]));
        ret.push_back('|');
        for (int x = 0; x < state.w; ++x) {
            int i = y * state.w + x;
            char ch = (state.common->dominoes[i] == i) ? '#' :
                      (state.grid[i] == POSITIVE)      ? '+' :
                      (state.grid[i] == NEGATIVE)      ? '-' :
                      (state.flags[i] & GS_SET)        ? '*' : ' ';
            ret.push_back(ch);
            if (x < state.w - 1)
                ret.push_back(state.common->dominoes[i] == i + 1 ? ' ' : '|');
        }
        ret.push_back('|');
        ret.push_back(n2c(state.common->rowcount[y * 3 + NEGATIVE]));
        ret.push_back('\n');

        if (y < state.h - 1) {
            ret += " |";
            for (int x = 0; x < state.w; ++x) {
                int i = y * state.w + x;
                ret.push_back(state.common->dominoes[i] == i + state.w ? ' ' : '-');
                if (x < state.w - 1)
                    ret.push_back('+');
            }
            ret += "|\n";
        }
    }

    append_hborder(state, ret);

    ret.push_back(' ');
    for (int x = 0; x < state.w; ++x) {
        ret.push_back(' ');
        ret.push_back(n2c(state.common->colcount[x * 3 + NEGATIVE]));
    }
    ret += " -\n";
    return ret;
}

void game_debug(const State &state, const char *desc) {
#ifdef DEBUGGING
    std::string fmt = format_text(state);
    debug(("%s:\n%s\n", desc, fmt.c_str()));
#else
    (void)state;
    (void)desc;
#endif
}

enum RowOrCol { ROW, COLUMN };

struct RowCol {
    int i = 0;
    int di = 0;
    int n = 0;
    int roworcol = ROW;
    int num = 0;
    int *targets = nullptr;
    const char *name = nullptr;
};

RowCol mkrowcol(const State &state, int num, int roworcol) {
    RowCol rc;
    rc.roworcol = roworcol;
    rc.num = num;
    if (roworcol == ROW) {
        rc.i = num * state.w;
        rc.di = 1;
        rc.n = state.w;
        rc.targets = &state.common->rowcount[num * 3];
        rc.name = "row";
    } else if (roworcol == COLUMN) {
        rc.i = num;
        rc.di = state.w;
        rc.n = state.h;
        rc.targets = &state.common->colcount[num * 3];
        rc.name = "column";
    } else {
        assert(!"unknown roworcol");
    }
    return rc;
}

int count_rowcol(const State &state, int num, int roworcol, int which) {
    int count = 0;
    RowCol rc = mkrowcol(state, num, roworcol);
    for (int j = 0; j < rc.n; ++j, rc.i += rc.di) {
        if (which < 0) {
            if (state.grid[rc.i] == EMPTY && !(state.flags[rc.i] & GS_SET))
                ++count;
        } else if (state.grid[rc.i] == which) {
            ++count;
        }
    }
    return count;
}

void check_rowcol(const State &state, int num, int roworcol, int which,
                  bool &wrong, bool &incomplete) {
    int target = mkrowcol(state, num, roworcol).targets[which];
    if (target == -1) return;
    int count = count_rowcol(state, num, roworcol, which);
    if (count < target) incomplete = true;
    if (count > target) wrong = true;
}

int check_completion(State &state) {
    int w = state.w, h = state.h;
    bool wrong = false, incomplete = false;

    for (int which = POSITIVE, j = 0; j < 2; which = opposite(which), ++j) {
        for (int i = 0; i < w; ++i)
            check_rowcol(state, i, COLUMN, which, wrong, incomplete);
        for (int i = 0; i < h; ++i)
            check_rowcol(state, i, ROW, which, wrong, incomplete);
    }

    for (int i = 0; i < state.wh; ++i)
        state.flags[i] &= ~GS_ERROR;

    constexpr std::array<int, 4> kDx = { 0, 0, -1, 1 };
    constexpr std::array<int, 4> kDy = { -1, 1, 0, 0 };

    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            int idx = y * w + x;
            if (state.common->dominoes[idx] == idx)
                continue;
            if (!(state.flags[idx] & GS_SET))
                incomplete = true;
            int which = state.grid[idx];
            if (which != NEUTRAL) {
                for (int d = 0; d < 4; ++d) {
                    int xx = x + kDx[d], yy = y + kDy[d];
                    if (state.in_grid(xx, yy) && state.grid(xx, yy) == which) {
                        wrong = true;
                        state.flags(xx, yy) |= GS_ERROR;
                        state.flags[idx] |= GS_ERROR;
                    }
                }
            }
        }
    }
    return wrong ? -1 : incomplete ? 0 : 1;
}

constexpr std::array<int, 4> kDx = { -1, 1, 0, 0 };
constexpr std::array<int, 4> kDy = { 0, 0, -1, 1 };

void solve_clearflags(State &state) {
    for (int i = 0; i < state.wh; ++i) {
        state.flags[i] &= ~GS_NOTMASK;
        if (state.common->dominoes[i] != i)
            state.flags[i] &= ~GS_SET;
    }
}

int solve_unflag(State &state, int i, int which, const char *why, const RowCol *rc) {
    int ret = 0;
#if defined DEBUGGING || defined STANDALONE_SOLVER
    int w = state.w;
#endif
    assert(i >= 0 && i < state.wh);
    int ii = state.common->dominoes[i];
    if (ii == i) return 0;

    if (rc)
        debug(("solve_unflag: (%d,%d) for %s %d", i % w, i / w, rc->name, rc->num));

    if ((state.flags[i] & GS_SET) && (state.grid[i] == which)) {
        debug(("solve_unflag: (%d,%d) already %s, cannot unflag (for %s).",
               i % w, i / w, cell_name(which), why));
        return -1;
    }
    if ((state.flags[ii] & GS_SET) && (state.grid[ii] == opposite(which))) {
        debug(("solve_unflag: (%d,%d) opposite already %s, cannot unflag (for %s).",
               ii % w, ii / w, cell_name(opposite(which)), why));
        return -1;
    }
    if (state.possible(i, which)) {
        state.flags[i] |= not_flag(which);
        ++ret;
        debug(("solve_unflag: (%d,%d) CANNOT be %s (%s)",
               i % w, i / w, cell_name(which), why));
    }
    if (state.possible(ii, opposite(which))) {
        state.flags[ii] |= not_flag(opposite(which));
        ++ret;
        debug(("solve_unflag: (%d,%d) CANNOT be %s (%s, other half)",
               ii % w, ii / w, cell_name(opposite(which)), why));
    }
#ifdef STANDALONE_SOLVER
    if (verbose && ret) {
        std::printf("(%d,%d)", i % w, i / w);
        if (rc) std::printf(" in %s %d", rc->name, rc->num);
        std::printf(" cannot be %s (%s); opposite (%d,%d) not %s.\n",
                    cell_name(which), why, ii % w, ii / w, cell_name(opposite(which)));
    }
#else
    (void)why;
#endif
    return ret;
}

int solve_unflag_surrounds(State &state, int i, int which) {
    int x = i % state.w, y = i / state.w;
    assert(state.in_grid(x, y));
    for (int j = 0; j < 4; ++j) {
        int xx = x + kDx[j], yy = y + kDy[j];
        if (!state.in_grid(xx, yy)) continue;
        int ii = yy * state.w + xx;
        if (solve_unflag(state, ii, which, "adjacent to set cell", nullptr) < 0)
            return -1;
    }
    return 0;
}

int solve_set(State &state, int i, int which, const char *why, const RowCol *rc) {
#if defined DEBUGGING || defined STANDALONE_SOLVER
    int w = state.w;
#endif
    int ii = state.common->dominoes[i];

    if (state.flags[i] & GS_SET) {
        if (state.grid[i] == which)
            return 0;
        debug(("solve_set: (%d,%d) is held and %s, cannot set to %s",
               i % w, i / w, cell_name(state.grid[i]), cell_name(which)));
        return -1;
    }
    if ((state.flags[ii] & GS_SET) && state.grid[ii] != opposite(which)) {
        debug(("solve_set: (%d,%d) opposite is held and %s, cannot set to %s",
               ii % w, ii / w, cell_name(state.grid[ii]), cell_name(opposite(which))));
        return -1;
    }
    if (!state.possible(i, which)) {
        debug(("solve_set: (%d,%d) NOT %s, cannot set.", i % w, i / w, cell_name(which)));
        return -1;
    }
    if (!state.possible(ii, opposite(which))) {
        debug(("solve_set: (%d,%d) NOT %s, cannot set (%d,%d).",
               ii % w, ii / w, cell_name(opposite(which)), i % w, i / w));
        return -1;
    }

#ifdef STANDALONE_SOLVER
    if (verbose) {
        std::printf("(%d,%d)", i % w, i / w);
        if (rc) std::printf(" in %s %d", rc->name, rc->num);
        std::printf(" set to %s (%s), opposite (%d,%d) set to %s.\n",
                    cell_name(which), why, ii % w, ii / w, cell_name(opposite(which)));
    }
#else
    (void)why;
    (void)rc;
#endif
    if (rc)
        debug(("solve_set: (%d,%d) for %s %d", i % w, i / w, rc->name, rc->num));
    debug(("solve_set: (%d,%d) setting to %s (%s), surrounds first:",
           i % w, i / w, cell_name(which), why));

    if (which != NEUTRAL) {
        if (solve_unflag_surrounds(state, i, which) < 0) return -1;
        if (solve_unflag_surrounds(state, ii, opposite(which)) < 0) return -1;
    }

    state.grid[i] = which;
    state.grid[ii] = opposite(which);
    state.flags[i] |= GS_SET;
    state.flags[ii] |= GS_SET;

    debug(("solve_set: (%d,%d) set to %s (%s)", i % w, i / w, cell_name(which), why));
    return 1;
}

void solve_counts(const State &state, RowCol rc, int *counts, int *unset) {
    assert(counts);
    for (int i = 0; i < 4; ++i) {
        counts[i] = 0;
        if (unset) unset[i] = 0;
    }

    for (int i = rc.i, j = 0; j < rc.n; i += rc.di, ++j) {
        if (state.flags[i] & GS_SET) {
            assert(state.grid[i] < 3);
            ++counts[state.grid[i]];
        } else if (unset) {
            for (int which = 0; which <= 2; ++which)
                if (state.possible(i, which))
                    ++unset[which];
        }
    }
}

int solve_checkfull(State &state, RowCol rc, int *counts) {
    int starti = rc.i, didsth = 0;
    int unset[4];

    assert(state.numbered);
    solve_counts(state, rc, counts, unset);

    for (int which = 0; which <= 2; ++which) {
        int target = rc.targets[which];
        if (target == -1) continue;

        if (target < counts[which]) {
            debug(("%s %d has too many (%d) %s squares (target %d), impossible!",
                   rc.name, rc.num, counts[which], cell_name(which), target));
            return -1;
        }
        if (target == counts[which]) {
            for (rc.i = starti; rc.i < starti + rc.n * rc.di; rc.i += rc.di) {
                if (state.flags[rc.i] & GS_SET) continue;
                if (!state.possible(rc.i, which)) continue;
                if (solve_unflag(state, rc.i, which, "row/col full", &rc) < 0)
                    return -1;
                didsth = 1;
            }
        } else if ((target - counts[which]) == unset[which]) {
            for (rc.i = starti; rc.i < starti + rc.n * rc.di; rc.i += rc.di) {
                if (state.flags[rc.i] & GS_SET) continue;
                if (!state.possible(rc.i, which)) continue;
                if (solve_set(state, rc.i, which, "row/col needs all unset", &rc) < 0)
                    return -1;
                didsth = 1;
            }
        }
    }
    return didsth;
}

int solve_startflags(State &state) {
    for (int x = 0; x < state.w; ++x) {
        for (int y = 0; y < state.h; ++y) {
            int i = y * state.w + x;
            if (state.common->dominoes[i] == i) continue;
            if (state.grid[i] != NEUTRAL || (state.flags[i] & GS_SET)) {
                if (solve_set(state, i, state.grid[i], "initial set-and-hold", nullptr) < 0)
                    return -1;
            }
        }
    }
    return 0;
}

using RowColFn = int (*)(State &, RowCol, int *);

int solve_rowcols(State &state, RowColFn fn) {
    int didsth = 0;
    int counts[4];

    for (int x = 0; x < state.w; ++x) {
        RowCol rc = mkrowcol(state, x, COLUMN);
        solve_counts(state, rc, counts, nullptr);
        int ret = fn(state, rc, counts);
        if (ret < 0) return ret;
        didsth += ret;
    }
    for (int y = 0; y < state.h; ++y) {
        RowCol rc = mkrowcol(state, y, ROW);
        solve_counts(state, rc, counts, nullptr);
        int ret = fn(state, rc, counts);
        if (ret < 0) return ret;
        didsth += ret;
    }
    return didsth;
}

int solve_force(State &state) {
    int didsth = 0;
    for (int i = 0; i < state.wh; ++i) {
        if (state.flags[i] & GS_SET) continue;
        if (state.common->dominoes[i] == i) continue;

        unsigned int f = state.flags[i] & GS_NOTMASK;
        int which = -1;
        if (f == (GS_NOTPOSITIVE | GS_NOTNEGATIVE)) which = NEUTRAL;
        if (f == (GS_NOTPOSITIVE | GS_NOTNEUTRAL))  which = NEGATIVE;
        if (f == (GS_NOTNEGATIVE | GS_NOTNEUTRAL))  which = POSITIVE;
        if (which != -1) {
            if (solve_set(state, i, which, "forced by flags", nullptr) < 0)
                return -1;
            didsth = 1;
        }
    }
    return didsth;
}

int solve_neither(State &state) {
    int didsth = 0;
    for (int i = 0; i < state.wh; ++i) {
        if (state.flags[i] & GS_SET) continue;
        int j = state.common->dominoes[i];
        if (i == j) continue;

        if (((state.flags[i] & GS_NOTPOSITIVE) && (state.flags[j] & GS_NOTPOSITIVE)) ||
            ((state.flags[i] & GS_NOTNEGATIVE) && (state.flags[j] & GS_NOTNEGATIVE))) {
            if (solve_set(state, i, NEUTRAL, "neither tile magnet", nullptr) < 0)
                return -1;
            didsth = 1;
        }
    }
    return didsth;
}

int solve_advancedfull(State &state, RowCol rc, int *counts) {
    int nfound = 0, ret = 0;
    bool clearpos = false, clearneg = false;

    if (rc.targets[POSITIVE] == -1 && rc.targets[NEGATIVE] == -1)
        return 0;
    if ((rc.targets[POSITIVE] >= 0 && counts[POSITIVE] == rc.targets[POSITIVE]) &&
        (rc.targets[NEGATIVE] >= 0 && counts[NEGATIVE] == rc.targets[NEGATIVE]))
        return 0;

    for (int i = rc.i, j = 0; j < rc.n; i += rc.di, ++j)
        state.flags[i] &= ~GS_MARK;

    for (int i = rc.i, j = 0; j < rc.n; i += rc.di, ++j) {
        if (state.flags[i] & GS_SET) continue;
        if (state.common->dominoes[i] != i + rc.di) continue;
        if (((state.flags[i] & GS_NOTMASK) != GS_NOTNEUTRAL) ||
            ((state.flags[i + rc.di] & GS_NOTMASK) != GS_NOTNEUTRAL))
            continue;

        debug(("Domino in %s %d at (%d,%d) must be polarised.",
               rc.name, rc.num, i % state.w, i / state.w));
        state.flags[i] |= GS_MARK;
        state.flags[i + rc.di] |= GS_MARK;
        ++nfound;
    }
    if (nfound == 0) return 0;

    counts[POSITIVE] += nfound;
    counts[NEGATIVE] += nfound;

    if (rc.targets[POSITIVE] >= 0 && counts[POSITIVE] == rc.targets[POSITIVE]) {
        debug(("%s %d has now filled POSITIVE:", rc.name, rc.num));
        clearpos = true;
    }
    if (rc.targets[NEGATIVE] >= 0 && counts[NEGATIVE] == rc.targets[NEGATIVE]) {
        debug(("%s %d has now filled NEGATIVE:", rc.name, rc.num));
        clearneg = true;
    }
    if (!clearpos && !clearneg) return 0;

    for (int i = rc.i, j = 0; j < rc.n; i += rc.di, ++j) {
        if (state.flags[i] & GS_SET) continue;
        if (state.flags[i] & GS_MARK) continue;

        if (clearpos && !(state.flags[i] & GS_NOTPOSITIVE)) {
            if (solve_unflag(state, i, POSITIVE, "row/col full (+ve) [tricky]", &rc) < 0)
                return -1;
            ++ret;
        }
        if (clearneg && !(state.flags[i] & GS_NOTNEGATIVE)) {
            if (solve_unflag(state, i, NEGATIVE, "row/col full (-ve) [tricky]", &rc) < 0)
                return -1;
            ++ret;
        }
    }
    return ret;
}

int solve_nonneutral(State &state, RowCol rc, int *counts) {
    int ret = 0;
    if (rc.targets[NEUTRAL] != counts[NEUTRAL] + 1)
        return 0;

    for (int i = rc.i, j = 0; j < rc.n; i += rc.di, ++j) {
        if (state.flags[i] & GS_SET) continue;
        if (state.common->dominoes[i] != i + rc.di) continue;
        if (!(state.flags[i] & GS_NOTNEUTRAL)) {
            if (solve_unflag(state, i, NEUTRAL, "single neutral in row/col [tricky]", &rc) < 0)
                return -1;
            ++ret;
        }
    }
    return ret;
}

int solve_oddlength(State &state, RowCol rc, int *counts) {
    int start = -1, length = 0, startodd = -1;
    bool inempty = false;

    if (rc.targets[NEUTRAL] != counts[NEUTRAL])
        return 0;

    int tpos = rc.targets[POSITIVE] - counts[POSITIVE];
    int tneg = rc.targets[NEGATIVE] - counts[NEGATIVE];
    int extra;
    if (tpos == tneg + 1) extra = POSITIVE;
    else if (tneg == tpos + 1) extra = NEGATIVE;
    else return 0;

    for (int i = rc.i, j = 0; j < rc.n; i += rc.di, ++j) {
        if (state.flags[i] & GS_SET) {
            if (inempty) {
                if (length % 2) {
                    if (startodd != -1) {
                        debug(("%s %d has >1 odd-length sections, starting at %d,%d and %d,%d.",
                               rc.name, rc.num, startodd % state.w, startodd / state.w,
                               start % state.w, start / state.w));
                        return 0;
                    }
                    startodd = start;
                }
                inempty = false;
            }
        } else {
            if (inempty) {
                ++length;
            } else {
                start = i;
                length = 1;
                inempty = true;
            }
        }
    }
    if (inempty && (length % 2)) {
        if (startodd != -1) {
            debug(("%s %d has >1 odd-length sections, starting at %d,%d and %d,%d.",
                   rc.name, rc.num, startodd % state.w, startodd / state.w,
                   start % state.w, start / state.w));
            return 0;
        }
        startodd = start;
    }
    if (startodd != -1)
        return solve_set(state, startodd, extra, "odd-length section start", &rc);

    return 0;
}

int solve_countdominoes_neutral(State &state, RowCol rc, int *counts) {
    int ndom = 0, ret = 0;
    bool nonn = false;

    if (rc.targets[POSITIVE] == -1 && rc.targets[NEGATIVE] == -1)
        return 0;

    for (int i = rc.i, j = 0; j < rc.n; i += rc.di, ++j) {
        if (state.flags[i] & GS_SET) continue;
        assert(state.grid[i] == EMPTY);
        if (state.common->dominoes[i] == i || state.common->dominoes[i] == i - rc.di)
            continue;
        ++ndom;
    }

    if (rc.targets[POSITIVE] != -1 && (rc.targets[POSITIVE] - counts[POSITIVE] == ndom))
        nonn = true;
    if (rc.targets[NEGATIVE] != -1 && (rc.targets[NEGATIVE] - counts[NEGATIVE] == ndom))
        nonn = true;
    if (!nonn) return 0;

    for (int i = rc.i, j = 0; j < rc.n; i += rc.di, ++j) {
        if (state.flags[i] & GS_SET) continue;
        if (!(state.flags[i] & GS_NOTNEUTRAL)) {
            if (solve_unflag(state, i, NEUTRAL, "all dominoes +/- [tricky]", &rc) < 0)
                return -1;
            ++ret;
        }
    }
    return ret;
}

int solve_domino_count(const State &state, RowCol rc, int i, int which) {
    if (state.common->dominoes[i] == i || state.common->dominoes[i] == i - rc.di)
        return 0;
    if (state.flags[i] & GS_SET)
        return 0;

    int nposs = 0;
    if (state.possible(i, which))
        ++nposs;
    if (state.common->dominoes[i] == i + rc.di && state.possible(i + rc.di, which))
        ++nposs;
    return nposs;
}

int solve_countdominoes_nonneutral(State &state, RowCol rc, int *counts) {
    int ndom = 0, didsth = 0;

    for (int which = POSITIVE, w = 0; w < 2; which = opposite(which), ++w) {
        if (rc.targets[which] == -1) continue;

        for (int i = rc.i, j = 0; j < rc.n; i += rc.di, ++j) {
            if (solve_domino_count(state, rc, i, which) > 0)
                ++ndom;
        }

        if ((rc.targets[which] - counts[which]) != ndom)
            continue;

        for (int i = rc.i, j = 0; j < rc.n; i += rc.di, ++j) {
            if (solve_domino_count(state, rc, i, which) == 1) {
                int toset;
                if (state.possible(i, which)) {
                    toset = i;
                } else {
                    assert(state.common->dominoes[i] == i + rc.di);
                    assert(state.possible(i + rc.di, which));
                    toset = i + rc.di;
                }
                if (solve_set(state, toset, which, "all empty dominoes need +/- [tricky]", &rc) < 0)
                    return -1;
                ++didsth;
            }
        }
    }
    return didsth;
}

int solve_state(State &state, int diff) {
    debug(("solve_state, difficulty %s", kDiffNames[diff]));

    solve_clearflags(state);
    if (solve_startflags(state) < 0) return -1;

    while (true) {
        int ret = solve_force(state);
        if (ret > 0) continue;
        if (ret < 0) return -1;

        ret = solve_neither(state);
        if (ret > 0) continue;
        if (ret < 0) return -1;

        ret = solve_rowcols(state, solve_checkfull);
        if (ret < 0) return -1;
        if (ret > 0) continue;

        ret = solve_rowcols(state, solve_oddlength);
        if (ret < 0) return -1;
        if (ret > 0) continue;

        if (diff < DIFF_TRICKY) break;

        ret = solve_rowcols(state, solve_advancedfull);
        if (ret < 0) return -1;
        if (ret > 0) continue;

        ret = solve_rowcols(state, solve_nonneutral);
        if (ret < 0) return -1;
        if (ret > 0) continue;

        ret = solve_rowcols(state, solve_countdominoes_neutral);
        if (ret < 0) return -1;
        if (ret > 0) continue;

        ret = solve_rowcols(state, solve_countdominoes_nonneutral);
        if (ret < 0) return -1;
        if (ret > 0) continue;

        break;
    }
    return check_completion(state);
}

std::string game_state_diff(const State &src, const State &dst, bool issolve) {
    assert(src.w == dst.w && src.h == dst.h);
    std::string ret;
    if (issolve) ret += "S;";

    for (int x = 0; x < dst.w; ++x) {
        for (int y = 0; y < dst.h; ++y) {
            int i = y * dst.w + x;
            if (src.common->dominoes[i] == i) continue;

            if ((src.grid[i] != dst.grid[i]) ||
                ((src.flags[i] & GS_SET) != (dst.flags[i] & GS_SET))) {
                char c = (dst.grid[i] == EMPTY && !(dst.flags[i] & GS_SET))
                    ? ' ' : grid2char(dst.grid[i]);
                ret.push_back(c);
                ret += std::to_string(x) + "," + std::to_string(y) + ";";
            }
        }
    }
    debug(("game_state_diff returns %s", ret.c_str()));
    return ret;
}

void solve_from_aux(State &state, std::string_view aux) {
    assert(static_cast<int>(aux.size()) == state.wh);
    for (int i = 0; i < state.wh; ++i) {
        state.grid[i] = char2grid(aux[i]);
        state.flags[i] |= GS_SET;
    }
}

int solve_unnumbered(State &state) {
    while (true) {
        int ret = solve_force(state);
        if (ret > 0) continue;
        if (ret < 0) return -1;

        ret = solve_neither(state);
        if (ret > 0) continue;
        if (ret < 0) return -1;

        break;
    }
    for (int i = 0; i < state.wh; ++i)
        if (!(state.flags[i] & GS_SET)) return 0;
    return 1;
}

int lay_dominoes(State &state, Random rs, std::vector<int> &scratch) {
    for (int i = 0; i < state.wh; ++i) {
        scratch[i] = i;
        state.grid[i] = EMPTY;
        state.flags[i] = (state.common->dominoes[i] == i) ? GS_SET : 0;
    }
    rs.shuffle(std::span<int>(scratch));

    int n_initial_neutral = (state.wh > 100) ? 5 : (state.wh / 10);
    int ret = 0, nlaid = 0;

    for (int n = 0; n < state.wh; ++n) {
        int i = scratch[n];
        if (state.flags[i] & GS_SET) continue;

        debug(("Laying domino at i:%d, (%d,%d)\n", i, i % state.w, i / state.w));
        assert(!(state.flags[i] & GS_NOTNEUTRAL));

        if (n < n_initial_neutral) {
            ret = solve_set(state, i, NEUTRAL, "layout initial neutral", nullptr);
        } else {
            if (!(state.flags[i] & GS_NOTPOSITIVE))
                ret = solve_set(state, i, POSITIVE, "layout", nullptr);
            else if (!(state.flags[i] & GS_NOTNEGATIVE))
                ret = solve_set(state, i, NEGATIVE, "layout", nullptr);
            else
                ret = solve_set(state, i, NEUTRAL, "layout", nullptr);
        }
        if (!ret) {
            ret = -1;
            break;
        }

        ++nlaid;
        ret = solve_unnumbered(state);
        if (ret != 0)
            break;
    }

    (void)nlaid;
    game_debug(state, "Final layout");
    return ret;
}

void gen_game(State &st, Random rs) {
    std::vector<int> scratch(static_cast<std::size_t>(st.wh));

#ifdef STANDALONE_SOLVER
    if (verbose) std::printf("Generating new game...\n");
#endif

    clear_state(st);
    {
        std::unique_ptr<int, SFreeDeleter> raw(domino_layout(st.w, st.h, rs.raw()));
        st.common->dominoes.assign(raw.get(), raw.get() + st.wh);
    }

    int ret;
    do {
        ret = lay_dominoes(st, rs, scratch);
    } while (ret == -1);

    std::fill(st.common->colcount.begin(), st.common->colcount.end(), 0);
    std::fill(st.common->rowcount.begin(), st.common->rowcount.end(), 0);
    for (int x = 0; x < st.w; ++x) {
        for (int y = 0; y < st.h; ++y) {
            int val = st.grid(x, y);
            ++st.common->colcount[x * 3 + val];
            ++st.common->rowcount[y * 3 + val];
        }
    }
    st.numbered = true;
}

std::string generate_aux(const State &st) {
    std::string aux;
    aux.reserve(static_cast<std::size_t>(st.wh));
    for (int i = 0; i < st.wh; ++i)
        aux.push_back(grid2char(st.grid[i]));
    return aux;
}

int check_difficulty(const Params &params, State &st, Random rs) {
    st.grid.fill(EMPTY);

    if (params.diff > DIFF_EASY) {
        if (solve_state(st, params.diff - 1) > 0) {
            debug(("Puzzle is too easy."));
            return -1;
        }
    }
    if (solve_state(st, params.diff) <= 0) {
        debug(("Puzzle is not soluble at requested difficulty."));
        return -1;
    }
    if (!params.stripclues) return 0;

    Grid2D<int> grid_correct = st.grid;
    int slen = st.w * 2 + st.h * 2;
    std::vector<int> scratch(static_cast<std::size_t>(slen));
    for (int i = 0; i < slen; ++i) scratch[i] = i;
    rs.shuffle(std::span<int>(scratch));

    for (int i = 0; i < slen; ++i) {
        int num = scratch[i];
        int which, roworcol;

        if (num < st.w + st.h) { which = POSITIVE; }
        else { which = NEGATIVE; num -= st.w + st.h; }

        if (num < st.w) { roworcol = COLUMN; }
        else { roworcol = ROW; num -= st.w; }

        RowCol rc = mkrowcol(st, num, roworcol);
        int target = rc.targets[which];
        int targetn = rc.targets[NEUTRAL];
        rc.targets[which] = -1;
        rc.targets[NEUTRAL] = -1;

        game_debug(st, "removed clue, new board:");
        st.grid.fill(EMPTY);
        int ret = solve_state(st, params.diff);
        assert(ret != -1);

        if (ret == 0 || st.grid != grid_correct) {
            debug(("...now impossible/different, put clue back."));
            rc.targets[which] = target;
            rc.targets[NEUTRAL] = targetn;
        }
    }

    return 0;
}

bool is_clue(const State &state, int x, int y) noexcept {
    int h = state.h, w = state.w;
    return (((x == -1 || x == w) && y >= 0 && y < h) ||
            ((y == -1 || y == h) && x >= 0 && x < w));
}

int clue_index(const State &state, int x, int y) noexcept {
    int h = state.h, w = state.w;
    if (y == -1) return x;
    if (x == w)  return w + y;
    if (y == h)  return 2 * w + h - x - 1;
    if (x == -1) return 2 * (w + h) - y - 1;
    return -1;
}

void draw_num(Drawing dr, const DrawState &ds, int rowcol, int which,
              int idx, int colbg, int col, int num) {
    if (num < 0) return;

    std::string buf = std::to_string(num);
    int ts = ds.tilesize;
    int border = ds.border();
    int tsz = (buf.size() == 1)
        ? (7 * ts / 10)
        : (9 * ts / 10) / static_cast<int>(buf.size());

    int cx, cy;
    if (rowcol == ROW) {
        cx = border;
        if (which == NEGATIVE) cx += ts * (ds.w + 1);
        cy = border + ts * (idx + 1);
    } else {
        cx = border + ts * (idx + 1);
        cy = border;
        if (which == NEGATIVE) cy += ts * (ds.h + 1);
    }

    dr.rect(cx, cy, ts, ts, colbg);
    dr.text(cx + ts / 2, cy + ts / 2, FONT_VARIABLE, tsz,
            ALIGN_VCENTRE | ALIGN_HCENTRE, col, buf);
    dr.update(cx, cy, ts, ts);
}

void draw_sym(Drawing dr, const DrawState &ds, int x, int y, int which, int col) {
    int ts = ds.tilesize;
    int cx = ds.coord(x), cy = ds.coord(y);
    int ccx = cx + ts / 2, ccy = cy + ts / 2;
    int roff = ts / 4, rsz = 2 * roff + 1;
    int soff = ts / 16, ssz = 2 * soff + 1;

    if (which == POSITIVE || which == NEGATIVE) {
        dr.rect(ccx - roff, ccy - soff, rsz, ssz, col);
        if (which == POSITIVE)
            dr.rect(ccx - soff, ccy - roff, ssz, rsz, col);
    } else if (col == COL_NOT) {
        dr.text(ccx, ccy, FONT_VARIABLE, 7 * ts / 10,
                ALIGN_VCENTRE | ALIGN_HCENTRE, col, "?");
    } else {
        dr.line(ccx - roff, ccy - roff, ccx + roff, ccy + roff, col);
        dr.line(ccx + roff, ccy - roff, ccx - roff, ccy + roff, col);
    }
}

enum DominoType { TYPE_L, TYPE_R, TYPE_T, TYPE_B, TYPE_BLANK };

void draw_tile_col(Drawing dr, const DrawState &ds, const std::vector<int> &dominoes,
                   int x, int y, int which, int bg, int fg, int perc) {
    int ts = ds.tilesize;
    int cx = ds.coord(x), cy = ds.coord(y);
    int gutter = (ts / 16) + ((100 - perc) * (7 * ts / 16)) / 100;
    int radius = (perc * (ts / 8)) / 100;
    int coffset = gutter + radius;

    int idx = y * ds.w + x;
    int other = dominoes[idx];
    DominoType type = TYPE_BLANK;

    if (other == idx) return;
    else if (other == idx + 1) type = TYPE_L;
    else if (other == idx - 1) type = TYPE_R;
    else if (other == idx + ds.w) type = TYPE_T;
    else if (other == idx - ds.w) type = TYPE_B;
    else assert(!"mad domino orientation");

    if (type == TYPE_L || type == TYPE_T)
        dr.circle(cx + coffset, cy + coffset, radius, bg, bg);
    if (type == TYPE_R || type == TYPE_T)
        dr.circle(cx + ts - 1 - coffset, cy + coffset, radius, bg, bg);
    if (type == TYPE_L || type == TYPE_B)
        dr.circle(cx + coffset, cy + ts - 1 - coffset, radius, bg, bg);
    if (type == TYPE_R || type == TYPE_B)
        dr.circle(cx + ts - 1 - coffset, cy + ts - 1 - coffset, radius, bg, bg);

    for (int i = 0; i < 2; ++i) {
        int x1 = cx + (i ? gutter : coffset);
        int y1 = cy + (i ? coffset : gutter);
        int x2 = cx + ts - 1 - (i ? gutter : coffset);
        int y2 = cy + ts - 1 - (i ? coffset : gutter);
        if (type == TYPE_L) x2 = cx + ts;
        else if (type == TYPE_R) x1 = cx;
        else if (type == TYPE_T) y2 = cy + ts;
        else if (type == TYPE_B) y1 = cy;

        dr.rect(x1, y1, x2 - x1 + 1, y2 - y1 + 1, bg);
    }

    if (fg != -1) draw_sym(dr, ds, x, y, which, fg);
}

void draw_tile(Drawing dr, const DrawState &ds, const std::vector<int> &dominoes,
               int x, int y, unsigned long flags) {
    int ts = ds.tilesize;
    int cx = ds.coord(x), cy = ds.coord(y);
    int which = static_cast<int>(flags & DS_WHICH_MASK);
    int perc = 100;
    flags &= ~DS_WHICH_MASK;

    dr.rect(cx, cy, ts, ts, COL_BACKGROUND);

    int bg;
    if (flags & DS_CURSOR)       bg = COL_CURSOR;
    else if (which == POSITIVE)  bg = COL_POSITIVE;
    else if (which == NEGATIVE)  bg = COL_NEGATIVE;
    else if (flags & DS_SET)     bg = COL_NEUTRAL;
    else                         bg = COL_LOWLIGHT;

    int fg;
    if (which == EMPTY && !(flags & DS_SET)) {
        int notwhich = -1;
        fg = -1;
        if (flags & DS_NOTPOS) notwhich = POSITIVE;
        if (flags & DS_NOTNEG) notwhich = NEGATIVE;
        if (flags & DS_NOTNEU) notwhich = NEUTRAL;
        if (notwhich != -1) {
            which = notwhich;
            fg = COL_NOT;
        }
    } else {
        fg = (flags & DS_ERROR) ? COL_ERROR :
             (flags & DS_CURSOR) ? COL_TEXT : COL_BACKGROUND;
    }

    dr.rect(cx, cy, ts, ts, COL_BACKGROUND);

    if (flags & DS_FLASH) {
        draw_tile_col(dr, ds, dominoes, x, y, which, COL_HIGHLIGHT, -1, perc);
        perc = 3 * perc / 4;
    }
    draw_tile_col(dr, ds, dominoes, x, y, which, bg, fg, perc);

    dr.update(cx, cy, ts, ts);
}

int get_count_color(const State &state, int rowcol, int which, int index, int target) {
    int count = count_rowcol(state, index, rowcol, which);
    if ((count > target) ||
        (count < target && !count_rowcol(state, index, rowcol, -1))) {
        return COL_ERROR;
    }
    int idx = (rowcol == COLUMN)
        ? clue_index(state, index, which == POSITIVE ? -1 : state.h)
        : clue_index(state, which == POSITIVE ? -1 : state.w, index);

    return state.counts_done[idx] ? COL_DONE : COL_TEXT;
}

} // namespace

class MagnetsGame final : public Game {
public:
    const char *name() const override { return "Magnets"; }
    const char *winhelp_topic() const override { return "games.magnets"; }
    const char *htmlhelp_topic() const override { return "magnets"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool can_print() const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        const auto &d = kPresets[kDefaultPreset];
        return std::make_unique<Params>(d.w, d.h, d.diff, d.stripclues);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &pr : kPresets) {
            std::string title = std::to_string(pr.w) + "x" + std::to_string(pr.h) +
                                " " + kDiffNames[pr.diff] +
                                (pr.stripclues ? ", strip clues" : "");
            out.push_back({std::move(title),
                           std::make_unique<Params>(pr.w, pr.h, pr.diff, pr.stripclues)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string s(sv);
        const char *str = s.c_str();

        ret.w = ret.h = std::atoi(str);
        while (*str && std::isdigit(static_cast<unsigned char>(*str))) ++str;
        if (*str == 'x') {
            ++str;
            ret.h = std::atoi(str);
            while (*str && std::isdigit(static_cast<unsigned char>(*str))) ++str;
        }

        ret.diff = DIFF_EASY;
        if (*str == 'd') {
            ++str;
            for (int i = 0; i < DIFFCOUNT; ++i)
                if (*str == kDiffChars[i])
                    ret.diff = i;
            if (*str) ++str;
        }

        ret.stripclues = false;
        if (*str == 'S') {
            ++str;
            ret.stripclues = true;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &params = static_cast<const Params &>(gp);
        std::string ret = std::to_string(params.w) + "x" + std::to_string(params.h);
        if (full) {
            ret.push_back('d');
            ret.push_back(kDiffChars[params.diff]);
            if (params.stripclues)
                ret.push_back('S');
        }
        return ret;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &params = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", params.w),
            ConfigField::integer("Height", params.h),
            ConfigField::choices("Difficulty", kDiffConfig, params.diff),
            ConfigField::boolean("Strip clues", params.stripclues),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[2].selected,
            cfg[3].bval);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        if (params.w < 2) return "Width must be at least two";
        if (params.h < 2) return "Height must be at least two";
        if (params.w > INT_MAX / params.h)
            return "Width times height must not be unreasonably large";
        if (params.diff >= DIFF_TRICKY) {
            if (params.w < 5 && params.h < 5)
                return "Either width or height must be at least five for Tricky";
        } else {
            if (params.w < 3 && params.h < 3)
                return "Either width or height must be at least three";
        }
        if (params.diff < 0 || params.diff >= DIFFCOUNT)
            return "Unknown difficulty level";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux_r, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        auto st = new_state(params.w, params.h);
        std::string aux;

        do {
            gen_game(*st, rs);
            aux = generate_aux(*st);
        } while (check_difficulty(params, *st, rs) < 0);

        aux_r = std::move(aux);
        return generate_desc(*st);
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        std::string dstr(desc);
        const char *prob = nullptr;
        auto st = new_game_int(params, dstr.c_str(), prob);
        return st ? nullptr : prob;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        std::string dstr(desc);
        const char *prob = nullptr;
        auto st = new_game_int(params, dstr.c_str(), prob);
        assert(st);
        return st;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &curr_gs,
                                     const char *aux, const char **error) const override {
        const auto &state = static_cast<const State &>(orig_gs);
        const auto &currstate = static_cast<const State &>(curr_gs);

        auto solved = std::make_unique<State>(currstate);
        if (aux && static_cast<int>(std::strlen(aux)) == state.wh) {
            solve_from_aux(*solved, aux);
            return game_state_diff(currstate, *solved, true);
        }

        if (solve_state(*solved, DIFFCOUNT) > 0)
            return game_state_diff(currstate, *solved, true);

        solved = std::make_unique<State>(state);
        int ret = solve_state(*solved, DIFFCOUNT);
        if (ret > 0)
            return game_state_diff(currstate, *solved, true);

        if (error)
            *error = (ret < 0) ? "Puzzle is impossible." : "Unable to solve puzzle.";
        return std::nullopt;
    }

    std::string text_format(const GameState &gs) const override {
        return format_text(static_cast<const State &>(gs));
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cur_visible = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        return ui;
    }

    void changed_state(GameUI &gui, const GameState &old_gs,
                       const GameState &new_gs) const override {
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        if (!oldstate.completed && newstate.completed)
            static_cast<UI &>(gui).cur_visible = false;
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs,
                                  int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &state = static_cast<const State &>(gs);

        if (IS_CURSOR_SELECT(button)) {
            if (!ui.cur_visible) return "";
            int idx = ui.cur_y * state.w + ui.cur_x;
            if (button == CURSOR_SELECT) {
                if (state.grid[idx] == NEUTRAL && (state.flags[idx] & GS_SET))
                    return "";
                switch (state.grid[idx]) {
                case EMPTY:    return "+";
                case POSITIVE: return "-";
                case NEGATIVE: return "Clear";
                }
            }
            if (button == CURSOR_SELECT2) {
                if (state.grid[idx] != NEUTRAL) return "";
                if (state.flags[idx] & GS_SET) return "?";
                if (state.flags[idx] & GS_NOTNEUTRAL) return "Clear";
                return "X";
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

        int gx = ds.from_coord(x), gy = ds.from_coord(y);
        MoveResult nullret = MoveResult::none();
        enum { CYCLE_MAGNET, CYCLE_NEUTRAL } action;

        if (IS_CURSOR_MOVE(button)) {
            return from_c_move(move_cursor(button, &ui.cur_x, &ui.cur_y,
                                           state.w, state.h, false, &ui.cur_visible));
        } else if (IS_CURSOR_SELECT(button)) {
            if (!ui.cur_visible) {
                ui.cur_visible = true;
                return MoveResult::ui_update();
            }
            action = (button == CURSOR_SELECT) ? CYCLE_MAGNET : CYCLE_NEUTRAL;
            gx = ui.cur_x;
            gy = ui.cur_y;
        } else if (state.in_grid(gx, gy) &&
                   (button == LEFT_BUTTON || button == RIGHT_BUTTON)) {
            if (ui.cur_visible) {
                ui.cur_visible = false;
                nullret = MoveResult::ui_update();
            }
            action = (button == LEFT_BUTTON) ? CYCLE_MAGNET : CYCLE_NEUTRAL;
        } else if (button == LEFT_BUTTON && is_clue(state, gx, gy)) {
            return MoveResult::move("D" + std::to_string(gx) + "," + std::to_string(gy));
        } else {
            return MoveResult::none();
        }

        int idx = gy * state.w + gx;
        if (state.common->dominoes[idx] == idx) return nullret;
        int curr = state.grid[idx];
        char movech = 0;

        if (action == CYCLE_MAGNET) {
            if (state.grid[idx] == NEUTRAL && (state.flags[idx] & GS_SET))
                return nullret;
            movech = (curr == EMPTY) ? '+' : (curr == POSITIVE) ? '-' : ' ';
        } else {
            if (state.grid[idx] != NEUTRAL)
                return nullret;
            if (state.flags[idx] & GS_SET)
                movech = '?';
            else if (state.flags[idx] & GS_NOTNEUTRAL)
                movech = ' ';
            else
                movech = '.';
        }

        std::string mv;
        mv.push_back(movech);
        mv += std::to_string(gx) + "," + std::to_string(gy);
        return MoveResult::move(std::move(mv));
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move_sv) const override {
        const auto &state = static_cast<const State &>(gs);
        if (move_sv.empty()) return nullptr;

        std::string mstr(move_sv);
        const char *move = mstr.c_str();
        auto ret = std::make_unique<State>(state);

        while (*move) {
            char c = *move++;
            int x = 0, y = 0, n = 0;
            if (c == 'S') {
                ret->solved = true;
                n = 0;
            } else if (c == '+' || c == '-' || c == '.' || c == ' ' || c == '?') {
                if (std::sscanf(move, "%d,%d%n", &x, &y, &n) != 2 ||
                    !state.in_grid(x, y))
                    return nullptr;

                int idx = y * state.w + x;
                int idx2 = state.common->dominoes[idx];
                if (idx == idx2) return nullptr;

                ret->flags[idx] &= ~GS_NOTMASK;
                ret->flags[idx2] &= ~GS_NOTMASK;

                if (c == ' ' || c == '?') {
                    ret->grid[idx] = EMPTY;
                    ret->grid[idx2] = EMPTY;
                    ret->flags[idx] &= ~GS_SET;
                    ret->flags[idx2] &= ~GS_SET;
                    if (c == '?') {
                        ret->flags[idx] |= GS_NOTNEUTRAL;
                        ret->flags[idx2] |= GS_NOTNEUTRAL;
                    }
                } else {
                    ret->grid[idx] = char2grid(c);
                    ret->grid[idx2] = opposite(char2grid(c));
                    ret->flags[idx] |= GS_SET;
                    ret->flags[idx2] |= GS_SET;
                }
            } else if (c == 'D' && std::sscanf(move, "%d,%d%n", &x, &y, &n) == 2 &&
                       is_clue(*ret, x, y)) {
                int ci = clue_index(*ret, x, y);
                ret->counts_done[ci] = !ret->counts_done[ci];
            } else {
                return nullptr;
            }

            move += n;
            if (*move == ';') ++move;
            else if (*move) return nullptr;
        }

        if (check_completion(*ret) == 1)
            ret->completed = true;

        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &params = static_cast<const Params &>(gp);
        int border = tilesize / 8;
        x = tilesize * (params.w + 2) + 2 * border;
        y = tilesize * (params.h + 2) + 2 * border;
    }

    void set_size(Drawing, GameDrawState &gds,
                  const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);
        ret[COL_TEXT] = {0.0f, 0.0f, 0.0f};
        ret[COL_NEGATIVE] = {0.0f, 0.0f, 0.0f};
        ret[COL_CURSOR] = {0.9f, 0.9f, 0.9f};
        ret[COL_DONE] = {
            ret[COL_BACKGROUND].r / 1.5f,
            ret[COL_BACKGROUND].g / 1.5f,
            ret[COL_BACKGROUND].b / 1.5f
        };
        ret[COL_POSITIVE] = {0.8f, 0.0f, 0.0f};
        ret[COL_NEUTRAL] = {0.10f, 0.60f, 0.10f};
        ret[COL_ERROR] = {1.0f, 0.0f, 0.0f};
        ret[COL_NOT] = {0.2f, 0.2f, 1.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing,
                                                 const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = state.w;
        ds->h = state.h;
        ds->what.assign(static_cast<std::size_t>(state.wh), 0UL);
        ds->colwhat.assign(static_cast<std::size_t>(state.w * 3), 0UL);
        ds->rowwhat.assign(static_cast<std::size_t>(state.h * 3), 0UL);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = state.w, h = state.h;
        bool flash = (static_cast<int>(flashtime * 5.0f / kFlashTime) % 2) != 0;

        if (!ds.started) {
            draw_sym(dr, ds, -1, -1, POSITIVE, COL_TEXT);
            draw_sym(dr, ds, state.w, state.h, NEGATIVE, COL_TEXT);
            dr.update(0, 0,
                      ds.tilesize * (ds.w + 2) + 2 * ds.border(),
                      ds.tilesize * (ds.h + 2) + 2 * ds.border());
        }

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int idx = y * w + x;
                unsigned long c = static_cast<unsigned long>(state.grid[idx]);

                if (state.flags[idx] & GS_ERROR) c |= DS_ERROR;
                if (state.flags[idx] & GS_SET)   c |= DS_SET;
                if (x == ui.cur_x && y == ui.cur_y && ui.cur_visible) c |= DS_CURSOR;
                if (flash) c |= DS_FLASH;
                if (state.flags[idx] & GS_NOTPOSITIVE) c |= DS_NOTPOS;
                if (state.flags[idx] & GS_NOTNEGATIVE) c |= DS_NOTNEG;
                if (state.flags[idx] & GS_NOTNEUTRAL)  c |= DS_NOTNEU;

                if (ds.what[idx] != c || !ds.started) {
                    draw_tile(dr, ds, state.common->dominoes, x, y, c);
                    ds.what[idx] = c;
                }
            }
        }

        for (int which = POSITIVE, j = 0; j < 2; which = opposite(which), ++j) {
            for (int i = 0; i < w; ++i) {
                int index = i * 3 + which;
                int target = state.common->colcount[index];
                int color = get_count_color(state, COLUMN, which, i, target);
                if (static_cast<unsigned long>(color) != ds.colwhat[index] || !ds.started) {
                    draw_num(dr, ds, COLUMN, which, i, COL_BACKGROUND, color, target);
                    ds.colwhat[index] = static_cast<unsigned long>(color);
                }
            }
            for (int i = 0; i < h; ++i) {
                int index = i * 3 + which;
                int target = state.common->rowcount[index];
                int color = get_count_color(state, ROW, which, i, target);
                if (static_cast<unsigned long>(color) != ds.rowwhat[index] || !ds.started) {
                    draw_num(dr, ds, ROW, which, i, COL_BACKGROUND, color, target);
                    ds.rowwhat[index] = static_cast<unsigned long>(color);
                }
            }
        }

        ds.started = true;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        if (!oldstate.completed && newstate.completed &&
            !oldstate.solved && !newstate.solved)
            return kFlashTime;
        return 0.0f;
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

    void print_size(const GameParams &gp, const GameUI *gui,
                    float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 600, gui, pw, ph);
        *x = static_cast<float>(pw) / 100.0f;
        *y = static_cast<float>(ph) / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *,
               int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.w, h = state.h;
        int ink = print_mono_colour(dr.raw(), 0);
        int paper = print_mono_colour(dr.raw(), 1);

        DrawState ds;
        ds.tilesize = tilesize;
        ds.w = w;
        ds.h = h;
        int ts = ds.tilesize;

        print_line_width(dr.raw(), ts / 12);

        draw_sym(dr, ds, -1, -1, POSITIVE, ink);
        draw_sym(dr, ds, state.w, state.h, NEGATIVE, ink);
        for (int which = POSITIVE, j = 0; j < 2; which = opposite(which), ++j) {
            for (int i = 0; i < w; ++i)
                draw_num(dr, ds, COLUMN, which, i, paper, ink,
                         state.common->colcount[i * 3 + which]);
            for (int i = 0; i < h; ++i)
                draw_num(dr, ds, ROW, which, i, paper, ink,
                         state.common->rowcount[i * 3 + which]);
        }

        for (int x = 0; x < w; ++x) {
            for (int y = 0; y < h; ++y) {
                int i = y * w + x;
                if (state.common->dominoes[i] == i + 1 ||
                    state.common->dominoes[i] == i + w) {
                    int dx = (state.common->dominoes[i] == i + 1) ? 2 : 1;
                    int dy = 3 - dx;
                    int cx = ds.coord(x), cy = ds.coord(y);

                    print_line_width(dr.raw(), 0);

                    for (int yy = 0; yy < 2; ++yy)
                        for (int xx = 0; xx < 2; ++xx)
                            dr.circle(cx + xx * dx * ts + (1 - 2 * xx) * 3 * ts / 16,
                                      cy + yy * dy * ts + (1 - 2 * yy) * 3 * ts / 16,
                                      ts / 8, ink, ink);
                    dr.rect(cx + ts / 16, cy + 3 * ts / 16,
                            dx * ts - 2 * (ts / 16), dy * ts - 6 * (ts / 16), ink);
                    dr.rect(cx + 3 * ts / 16, cy + ts / 16,
                            dx * ts - 6 * (ts / 16), dy * ts - 2 * (ts / 16), ink);

                    for (int yy = 0; yy < 2; ++yy)
                        for (int xx = 0; xx < 2; ++xx)
                            dr.circle(cx + xx * dx * ts + (1 - 2 * xx) * 3 * ts / 16,
                                      cy + yy * dy * ts + (1 - 2 * yy) * 3 * ts / 16,
                                      3 * ts / 32, paper, paper);
                    dr.rect(cx + 3 * ts / 32, cy + 3 * ts / 16,
                            dx * ts - 2 * (3 * ts / 32), dy * ts - 6 * (ts / 16), paper);
                    dr.rect(cx + 3 * ts / 16, cy + 3 * ts / 32,
                            dx * ts - 6 * (ts / 16), dy * ts - 2 * (3 * ts / 32), paper);
                }
            }
        }

        for (int x = 0; x < w; ++x) {
            for (int y = 0; y < h; ++y) {
                int i = y * w + x;
                if (state.grid[i] != NEUTRAL || (state.flags[i] & GS_SET))
                    draw_sym(dr, ds, x, y, state.grid[i], ink);
            }
        }
    }
};

} // namespace puzzles::magnets_game

PUZZLES_REGISTER_GAME(magnets, puzzles::magnets_game::MagnetsGame)

#ifdef STANDALONE_SOLVER

namespace {

const char *quis = nullptr;
bool csv = false;

void usage(FILE *out) {
    std::fprintf(out, "usage: %s [-v] [--print] <params>|<game id>\n", quis);
}

void doprint(const puzzles::magnets_game::State &state) {
    std::printf("%s", puzzles::magnets_game::format_text(state).c_str());
}

void pnum(int n, int ntot, const char *desc) {
    std::printf("%2.1f%% (%d) %s",
                static_cast<double>(n) * 100.0 / static_cast<double>(ntot), n, desc);
}

void start_soak(const puzzles::magnets_game::Params &p, puzzles::Random rs) {
    using namespace puzzles::magnets_game;
    std::time_t tt_start = std::time(nullptr);
    std::time_t tt_now = tt_start;
    int n = 0, nsolved = 0, nimpossible = 0, ntricky = 0;
    long nn_total = 0, nn_solved = 0, nn_tricky = 0;

    if (csv)
        std::printf("time, w, h,  #generated, #solved, #tricky, #impossible,  "
                    "#neutral, #neutral/solved, #neutral/tricky\n");
    else
        std::printf("Soak-testing a %dx%d grid.\n", p.w, p.h);

    auto s = new_state(p.w, p.h);

    while (true) {
        gen_game(*s, rs);

        long nn = 0;
        for (int i = 0; i < s->wh; ++i)
            if (s->grid[i] == NEUTRAL) ++nn;

        std::string aux = generate_aux(*s);
        s->grid.fill(EMPTY);
        auto s2 = std::make_unique<State>(*s);

        int ret = solve_state(*s, DIFFCOUNT);

        ++n;
        nn_total += nn;
        if (ret > 0) {
            ++nsolved;
            nn_solved += nn;
            if (solve_state(*s2, DIFF_EASY) <= 0) {
                ++ntricky;
                nn_tricky += nn;
            }
        } else if (ret < 0) {
            std::string desc = generate_desc(*s);
            solve_from_aux(*s, aux);
            std::printf("Game considered impossible:\n  %dx%d:%s\n",
                        p.w, p.h, desc.c_str());
            doprint(*s);
            ++nimpossible;
        }

        std::time_t tt_last = std::time(nullptr);
        if (tt_last > tt_now) {
            tt_now = tt_last;
            if (csv) {
                std::printf("%d,%d,%d, %d,%d,%d,%d, %ld,%ld,%ld\n",
                            static_cast<int>(tt_now - tt_start), p.w, p.h,
                            n, nsolved, ntricky, nimpossible,
                            nn_total, nn_solved, nn_tricky);
            } else {
                std::printf("%d total, %3.1f/s, ",
                            n, static_cast<double>(n) / static_cast<double>(tt_now - tt_start));
                pnum(nsolved, n, "solved"); std::printf(", ");
                pnum(ntricky, n, "tricky");
                if (nimpossible > 0)
                    pnum(nimpossible, n, "impossible");
                std::printf("\n");

                std::printf("  overall %3.1f%% neutral (%3.1f%% for solved, %3.1f%% for tricky)\n",
                            static_cast<double>(nn_total * 100) / static_cast<double>(p.w * p.h * n),
                            static_cast<double>(nn_solved * 100) / static_cast<double>(p.w * p.h * nsolved),
                            static_cast<double>(nn_tricky * 100) / static_cast<double>(p.w * p.h * ntricky));
            }
        }
    }
}

} // namespace

int main(int argc, char *argv[]) {
    using namespace puzzles::magnets_game;
    MagnetsGame game;
    bool print = false, soak = false, solved = false;
    char *id = nullptr;
    std::time_t seed = std::time(nullptr);

    std::setvbuf(stdout, nullptr, _IONBF, 0);

    quis = argv[0];
    while (--argc > 0) {
        char *arg = *++argv;
        if (std::strcmp(arg, "-v") == 0 || std::strcmp(arg, "--verbose") == 0) {
            verbose = true;
        } else if (std::strcmp(arg, "--csv") == 0) {
            csv = true;
        } else if (std::strcmp(arg, "-e") == 0 || std::strcmp(arg, "--seed") == 0) {
            seed = std::atoi(*++argv);
            --argc;
        } else if (std::strcmp(arg, "-p") == 0 || std::strcmp(arg, "--print") == 0) {
            print = true;
        } else if (std::strcmp(arg, "-s") == 0 || std::strcmp(arg, "--soak") == 0) {
            soak = true;
        } else if (*arg == '-') {
            std::fprintf(stderr, "%s: unrecognised option `%s'\n", quis, arg);
            usage(stderr);
            return 1;
        } else {
            id = arg;
        }
    }

    random_state *rs_raw = random_new(reinterpret_cast<const char *>(&seed), sizeof(std::time_t));
    puzzles::Random rs(rs_raw);

    if (!id) {
        std::fprintf(stderr, "usage: %s [-v] [--soak] <params> | <game_id>\n", quis);
        random_free(rs_raw);
        return 0;
    }

    char *desc_c = std::strchr(id, ':');
    if (desc_c) *desc_c++ = '\0';

    auto gp = game.default_params();
    auto &p = static_cast<Params &>(*gp);
    game.decode_params(p, id);
    if (const char *err = game.validate_params(p, true)) {
        std::fprintf(stderr, "%s: %s\n", quis, err);
        random_free(rs_raw);
        return 0;
    }

    if (soak) {
        if (desc_c) {
            std::fprintf(stderr, "%s: --soak needs parameters, not description.\n", quis);
            random_free(rs_raw);
            return 0;
        }
        start_soak(p, rs);
        random_free(rs_raw);
        return 0;
    }

    std::string desc_str;
    std::optional<std::string> aux;
    if (desc_c) {
        desc_str = desc_c;
    } else {
        desc_str = game.new_desc(p, rs, aux, false);
    }

    if (const char *err = game.validate_desc(p, desc_str)) {
        std::fprintf(stderr, "%s: %s\nDescription: %s\n", quis, err, desc_str.c_str());
        random_free(rs_raw);
        return 0;
    }

    auto gs = game.new_game(nullptr, p, desc_str);
    auto &s = static_cast<State &>(*gs);
    std::printf("%s:%s (seed %ld)\n", id, desc_str.c_str(), static_cast<long>(seed));
    if (aux) {
        if (verbose || print) {
            doprint(s);
            solve_from_aux(s, *aux);
            solved = true;
        }
    } else {
        doprint(s);
        verbose = true;
        int ret = solve_state(s, DIFFCOUNT);
        if (ret < 0) std::printf("Puzzle is impossible.\n");
        else if (ret == 0) std::printf("Puzzle is ambiguous.\n");
        else std::printf("Puzzle was solved.\n");
        verbose = false;
        solved = true;
    }
    if (solved) doprint(s);

    random_free(rs_raw);
    return 0;
}

#endif
