/*
 * signpost.cpp: implementation of the janko game 'arrow path'
 */

#include "puzzles/dsf.hpp"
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
#include <numeric>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::signpost_game {

constexpr int kPreferredTileSize = 48;
constexpr float kFlashSpin = 0.7f;
constexpr int kNBackgrounds = 16;

enum Colour {
    COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT,
    COL_GRID, COL_CURSOR, COL_ERROR, COL_DRAG_ORIGIN,
    COL_ARROW, COL_ARROW_BG_DIM,
    COL_NUMBER, COL_NUMBER_SET, COL_NUMBER_SET_MID,
    COL_B0,
    COL_M0   = COL_B0 + 1 * kNBackgrounds,
    COL_D0   = COL_B0 + 2 * kNBackgrounds,
    COL_X0   = COL_B0 + 3 * kNBackgrounds,
    NCOLOURS = COL_B0 + 4 * kNBackgrounds
};

enum Dir { DIR_N = 0, DIR_NE, DIR_E, DIR_SE, DIR_S, DIR_SW, DIR_W, DIR_NW, DIR_MAX };

constexpr std::array<const char *, 8> kDirStrings = {
    "N ", "NE", "E ", "SE", "S ", "SW", "W ", "NW"
};
constexpr std::array<int, DIR_MAX> kDx = {  0,  1, 1, 1, 0, -1, -1, -1 };
constexpr std::array<int, DIR_MAX> kDy = { -1, -1, 0, 1, 1,  1,  0, -1 };

constexpr int dir_opposite(int d) noexcept { return (d + 4) % 8; }

enum : unsigned int {
    FLAG_IMMUTABLE = 1u << 0,
    FLAG_ERROR     = 1u << 1,
};

enum : unsigned int {
    F_CUR           = 0x001u,
    F_DRAG_SRC      = 0x002u,
    F_ERROR         = 0x004u,
    F_IMMUTABLE     = 0x008u,
    F_ARROW_POINT   = 0x010u,
    F_ARROW_INPOINT = 0x020u,
    F_DIM           = 0x040u,
};

struct Params : Cloneable<Params, GameParams> {
    int w = 4;
    int h = 4;
    bool force_corner_start = true;

    Params() = default;
    Params(int w_, int h_, bool force_) : w(w_), h(h_), force_corner_start(force_) {}
};

struct HeadMeta;

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int n = 0;
    bool completed = false;
    bool used_solve = false;
    bool impossible = false;
    std::vector<int> dirs;
    std::vector<int> nums;
    std::vector<unsigned int> flags;
    std::vector<int> next;
    std::vector<int> prev;
    mutable DisjointSet dsf{0};
    std::vector<int> numsi;

    State() = default;
    State(int w_, int h_)
        : w(w_), h(h_), n(w_ * h_),
          dirs(static_cast<std::size_t>(n), 0),
          nums(static_cast<std::size_t>(n), 0),
          flags(static_cast<std::size_t>(n), 0u),
          next(static_cast<std::size_t>(n), -1),
          prev(static_cast<std::size_t>(n), -1),
          dsf(n),
          numsi(static_cast<std::size_t>(n + 1), -1) {}

    bool in_grid(int x, int y) const noexcept {
        return x >= 0 && x < w && y >= 0 && y < h;
    }
    bool is_real_num(int num) const noexcept {
        return num > 0 && num <= n;
    }
    int colour_of(int a) const noexcept { return a / (n + 1); }
    int start_of(int c) const noexcept { return c * (n + 1); }

    void clear_board() {
        std::fill(dirs.begin(), dirs.end(), 0);
        std::fill(nums.begin(), nums.end(), 0);
        std::fill(flags.begin(), flags.end(), 0u);
        std::fill(next.begin(), next.end(), -1);
        std::fill(prev.begin(), prev.end(), -1);
        std::fill(numsi.begin(), numsi.end(), -1);
    }

    int whichdiri(int fromi, int toi) const noexcept;
    bool ispointing(int fromx, int fromy, int tox, int toy) const noexcept;
    bool ispointingi(int fromi, int toi) const noexcept;
    bool move_couldfit(int num, int d, int x, int y) const;
    bool isvalidmove(bool clever, int fromx, int fromy, int tox, int toy) const;
    void makelink(int from, int to) noexcept;
    std::string format_state_text() const;
    void strip_nums();
    bool check_nums(const State &copy, bool only_immutable) const;
    std::string generate_desc(bool issolve) const;
    int cell_adj(int i, std::vector<int> &ai, std::vector<int> &ad) const;
    bool new_game_fill(Random rs, int headi, int taili);
    void head_number(int i, HeadMeta &head);
    void connect_numbers();
    int lowest_start(const std::vector<HeadMeta> &heads) const;
    void update_numbers();
    bool check_completion(bool mark_errors);
    int solve_single(State &copy, std::vector<int> &from) const;
    int solve_state();
    bool new_game_strip(Random rs);
    void unlink_cell(int si);
};

struct UI : GameUI {
    int cx = 0;
    int cy = 0;
    bool cshow = false;

    bool dragging = false;
    bool drag_is_from = false;
    int sx = 0, sy = 0;
    int dx = 0, dy = 0;

    bool gear_mode = false;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
    bool started = false;
    bool solved = false;
    int w = 0, h = 0, n = 0;
    std::vector<int> nums;
    std::vector<int> dirp;
    std::vector<unsigned int> f;
    double angle_offset = 0.0;

    bool dragging = false;
    int dx = 0, dy = 0;
    ::drawing *dr_owner = nullptr;
    blitter *dragb = nullptr;

    ~DrawState() override {
        if (dragb && dr_owner)
            dr_owner->blitter_free( dragb);
    }

    int border() const noexcept { return tilesize / 2; }
    int blitter_size() const noexcept { return tilesize; }
    int arrow_halfsz() const noexcept { return 7 * tilesize / 32; }
    int coord(int c) const noexcept { return c * tilesize + border(); }
    int from_coord(int c) const noexcept { return (c - border() + tilesize) / tilesize - 1; }
};

namespace {

struct PresetDef {
    int w, h;
    bool force_corner_start;
};

constexpr PresetDef kPresets[] = {
    { 4, 4, true  },
    { 4, 4, false },
    { 5, 5, true  },
    { 5, 5, false },
    { 6, 6, true  },
    { 7, 7, true  },
};

int whichdir(int fromx, int fromy, int tox, int toy) noexcept {
    int dx = tox - fromx;
    int dy = toy - fromy;
    if (dx && dy && std::abs(dx) != std::abs(dy)) return -1;
    if (dx) dx /= std::abs(dx);
    if (dy) dy /= std::abs(dy);
    for (int i = 0; i < DIR_MAX; ++i)
        if (dx == kDx[i] && dy == kDy[i]) return i;
    return -1;
}

} // namespace

struct HeadMeta {
    int i = 0;
    int sz = 0;
    int start = 0;
    int preference = 0;
    const char *why = nullptr;
};

int State::whichdiri(int fromi, int toi) const noexcept {
    return whichdir(fromi % w, fromi / w, toi % w, toi / w);
}

bool State::ispointing(int fromx, int fromy, int tox, int toy) const noexcept {
    int dir = dirs[fromy * w + fromx];
    if (fromx == tox && fromy == toy) return false;
    if (nums[fromy * w + fromx] == n) return false;

    while (in_grid(fromx, fromy)) {
        if (fromx == tox && fromy == toy) return true;
        fromx += kDx[dir];
        fromy += kDy[dir];
    }
    return false;
}

bool State::ispointingi(int fromi, int toi) const noexcept {
    return ispointing(fromi % w, fromi / w, toi % w, toi / w);
}

bool State::move_couldfit(int num, int d, int x, int y) const {
    assert(d != 0);
    int i = y * w + x;
    int gap = 0;
    for (int k = num + d; is_real_num(k) && numsi[k] == -1; k += d)
        ++gap;

    if (gap == 0)
        return nums[i] != num + d;
    if (prev[i] == -1 && next[i] == -1)
        return true;

    return dsf.component_size(i) <= gap;
}

bool State::isvalidmove(bool clever, int fromx, int fromy, int tox, int toy) const {
    if (!in_grid(fromx, fromy) || !in_grid(tox, toy))
        return false;
    if (!ispointing(fromx, fromy, tox, toy))
        return false;

    int from = fromy * w + fromx;
    int to = toy * w + tox;
    int nfrom = nums[from];
    int nto = nums[to];

    if (((nfrom == n) && (flags[from] & FLAG_IMMUTABLE)) ||
        ((nto   == 1) && (flags[to]   & FLAG_IMMUTABLE)))
        return false;

    if (dsf.equivalent(from, to))
        return false;

    if (is_real_num(nfrom) && is_real_num(nto)) {
        if (nfrom != nto - 1) return false;
    } else if (clever && is_real_num(nfrom)) {
        if (!move_couldfit(nfrom, +1, tox, toy)) return false;
    } else if (clever && is_real_num(nto)) {
        if (!move_couldfit(nto, -1, fromx, fromy)) return false;
    }
    return true;
}

void State::makelink(int from, int to) noexcept {
    if (next[from] != -1)
        prev[next[from]] = -1;
    next[from] = to;

    if (prev[to] != -1)
        next[prev[to]] = -1;
    prev[to] = from;
}

std::string State::format_state_text() const {
    std::string ret;
    ret.reserve(static_cast<std::size_t>(h * 2 * (4 * w + 1) + h + 2));

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int i = y * w + x;
            ret.push_back(kDirStrings[dirs[i]][0]);
            ret.push_back(kDirStrings[dirs[i]][1]);
            ret.push_back((flags[i] & FLAG_IMMUTABLE) ? 'I' : ' ');
            ret.push_back(' ');
        }
        ret.push_back('\n');
        for (int x = 0; x < w; ++x) {
            int i = y * w + x;
            int num = nums[i];
            if (num == 0) {
                ret += "   ";
            } else {
                int val = num % (n + 1);
                int set = num / (n + 1);
                assert(val <= 99);
                if (set != 0)
                    ret.push_back(static_cast<char>(set + 'a' - 1));
                ret.push_back((val >= 10) ? static_cast<char>('0' + (val / 10)) : ' ');
                ret.push_back(static_cast<char>('0' + (val % 10)));
                if (set == 0)
                    ret.push_back(' ');
            }
            ret.push_back(' ');
        }
        ret += "\n\n";
    }
    return ret;
}

namespace {

void debug_state(const char *desc, const State &state) {
#ifdef DEBUGGING
    if (state.n >= 100) {
        debug(("[ no game_text_format for this size ]"));
        return;
    }
    std::string dbg = state.format_state_text();
    debug(("%s\n%s", desc, dbg.c_str()));
#else
    (void)desc;
    (void)state;
#endif
}

std::unique_ptr<State> unpick_desc(const Params &params, std::string_view desc,
                                   const char **mout) {
    auto state = std::make_unique<State>(params.w, params.h);
    const char *msg = nullptr;
    int num = 0, i = 0;

    for (char c : desc) {
        if (i >= state->n) {
            msg = "Game description longer than expected";
            break;
        }
        if (std::isdigit(static_cast<unsigned char>(c))) {
            num = num * 10 + (c - '0');
            if (num > state->n) {
                msg = "Number too large";
                break;
            }
        } else if (c >= 'a' && c - 'a' < DIR_MAX) {
            state->nums[i] = num;
            state->flags[i] = num ? FLAG_IMMUTABLE : 0u;
            num = 0;
            state->dirs[i] = c - 'a';
            ++i;
        } else {
            msg = "Game description contains unexpected characters";
            break;
        }
    }
    if (!msg && i < state->n)
        msg = "Game description shorter than expected";

    if (mout) *mout = msg;
    if (msg) return nullptr;
    return state;
}

} // namespace

void State::strip_nums() {
    for (int i = 0; i < n; ++i) {
        if (!(flags[i] & FLAG_IMMUTABLE))
            nums[i] = 0;
    }
    std::fill(next.begin(), next.end(), -1);
    std::fill(prev.begin(), prev.end(), -1);
    std::fill(numsi.begin(), numsi.end(), -1);
    dsf.reinit();
}

bool State::check_nums(const State &copy, bool only_immutable) const {
    bool ret = true;
    assert(copy.n == n);
    for (int i = 0; i < copy.n; ++i) {
        if (only_immutable && !(copy.flags[i] & FLAG_IMMUTABLE)) continue;
        assert(copy.nums[i] >= 0 && copy.nums[i] <= copy.n);
        if (copy.nums[i] != nums[i]) {
            debug(("check_nums: (%d,%d) copy=%d, orig=%d.",
                   i % w, i / w, copy.nums[i], nums[i]));
            ret = false;
        }
    }
    return ret;
}

std::string State::generate_desc(bool issolve) const {
    std::string ret;
    if (issolve) ret.push_back('S');
    for (int i = 0; i < n; ++i) {
        if (nums[i]) ret += std::to_string(nums[i]);
        ret.push_back(static_cast<char>(dirs[i] + 'a'));
    }
    return ret;
}

namespace {

void debug_desc(const char *what, const State &state) {
#ifdef DEBUGGING
    std::string desc = state.generate_desc(false);
    debug(("%s game state: %dx%d:%s", what, state.w, state.h, desc.c_str()));
#else
    (void)what;
    (void)state;
#endif
}

} // namespace

int State::cell_adj(int i, std::vector<int> &ai, std::vector<int> &ad) const {
    int count = 0;
    int sx = i % w, sy = i / w;

    for (int a = 0; a < DIR_MAX; ++a) {
        int x = sx, y = sy;
        int dx = kDx[a], dy = kDy[a];
        while (true) {
            x += dx;
            y += dy;
            if (x < 0 || y < 0 || x >= w || y >= h) break;
            int newi = y * w + x;
            if (nums[newi] == 0) {
                ai[count] = newi;
                ad[count] = a;
                ++count;
            }
        }
    }
    return count;
}

bool State::new_game_fill(Random rs, int headi, int taili) {
    std::vector<int> aidx(static_cast<std::size_t>(n));
    std::vector<int> adir(static_cast<std::size_t>(n));

    debug(("new_game_fill: headi=%d, taili=%d.", headi, taili));

    std::fill(nums.begin(), nums.end(), 0);
    nums[headi] = 1;
    nums[taili] = n;
    dirs[taili] = 0;

    int nfilled = 2;
    assert(n > 1);

    while (nfilled < n) {
        int an = cell_adj(headi, aidx, adir);
        do {
            if (an == 0) return false;
            int j = static_cast<int>(rs.upto(static_cast<unsigned long>(an)));
            dirs[headi] = adir[j];
            nums[aidx[j]] = nums[headi] + 1;
            ++nfilled;
            headi = aidx[j];
            an = cell_adj(headi, aidx, adir);
        } while (an == 1);

        if (nfilled == n) break;

        an = cell_adj(taili, aidx, adir);
        do {
            if (an == 0) return false;
            int j = static_cast<int>(rs.upto(static_cast<unsigned long>(an)));
            dirs[aidx[j]] = dir_opposite(adir[j]);
            nums[aidx[j]] = nums[taili] - 1;
            ++nfilled;
            taili = aidx[j];
            an = cell_adj(taili, aidx, adir);
        } while (an == 1);
    }

    dirs[headi] = whichdiri(headi, taili);
    return dirs[headi] != -1;
}

void State::head_number(int i, HeadMeta &head) {
    assert(prev[i] == -1 && next[i] != -1);

    head.i = i;
    head.sz = dsf.component_size(i);
    head.why = nullptr;
    head.preference = 0;

    int off = 0, j = i;
    while (j != -1) {
        if (flags[j] & FLAG_IMMUTABLE) {
            int ss = nums[j] - off;
            if (!head.preference) {
                head.start = ss;
                head.preference = 1;
                head.why = "contains cell with immutable number";
            } else if (head.start != ss) {
                debug(("head_number: chain with non-sequential numbers!"));
                impossible = true;
            }
        }
        ++off;
        j = next[j];
        assert(j != i);
    }

    if (!head.preference) {
        if (nums[i] == 0 && nums[next[i]] > n) {
            head.start = start_of(colour_of(nums[next[i]]));
            head.preference = 1;
            head.why = "adding blank cell to head of numbered region";
        } else if (nums[i] <= n) {
            head.start = 0;
            head.preference = 0;
            head.why = "lowest available colour group";
        } else {
            int c = colour_of(nums[i]);
            int cnt = 1;
            int sz = dsf.component_size(i);
            j = i;
            bool decided = false;
            while (next[j] != -1) {
                j = next[j];
                if (nums[j] == 0 && next[j] == -1) {
                    head.start = start_of(c);
                    head.preference = 1;
                    head.why = "adding blank cell to end of numbered region";
                    decided = true;
                    break;
                }
                if (colour_of(nums[j]) == c) {
                    ++cnt;
                } else {
                    int start_alternate = start_of(colour_of(nums[j]));
                    if (cnt < sz - cnt) {
                        head.start = start_alternate;
                        head.preference = 1;
                        head.why = "joining two coloured regions, swapping to larger colour";
                    } else {
                        head.start = start_of(c);
                        head.preference = 1;
                        head.why = "joining two coloured regions, taking largest";
                    }
                    decided = true;
                    break;
                }
            }
            if (!decided) {
                if (c == 0) {
                    head.start = 0;
                    head.preference = 0;
                } else {
                    head.start = start_of(c);
                    head.preference = 1;
                }
                head.why = "got to end of coloured region";
            }
        }
    }

    assert(head.why != nullptr);
    if (head.preference) {
        debug(("Chain at (%d,%d) numbered for preference at %d (colour %d): %s.",
               head.i % w, head.i / w,
               head.start, colour_of(head.start), head.why));
    } else {
        debug(("Chain at (%d,%d) using next available colour: %s.",
               head.i % w, head.i / w, head.why));
    }
}

void State::connect_numbers() {
    dsf.reinit();
    for (int i = 0; i < n; ++i) {
        if (next[i] != -1) {
            assert(prev[next[i]] == i);
            int di = dsf.canonify(i);
            int dni = dsf.canonify(next[i]);
            if (di == dni) {
                debug(("connect_numbers: chain forms a loop."));
                impossible = true;
            }
            dsf.merge(di, dni);
        }
    }
}

int State::lowest_start(const std::vector<HeadMeta> &heads) const {
    for (int c = 1; c < n; ++c) {
        bool used = false;
        for (const auto &hm : heads) {
            if (colour_of(hm.start) == c) {
                used = true;
                break;
            }
        }
        if (!used) return c;
    }
    assert(!"No available colours!");
    return 0;
}

void State::update_numbers() {
    for (int k = 0; k < n; ++k)
        numsi[k] = -1;

    for (int i = 0; i < n; ++i) {
        if (flags[i] & FLAG_IMMUTABLE) {
            assert(nums[i] > 0 && nums[i] <= n);
            numsi[nums[i]] = i;
        } else if (prev[i] == -1 && next[i] == -1) {
            nums[i] = 0;
        }
    }
    connect_numbers();

    std::vector<HeadMeta> heads;
    heads.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        if (prev[i] != -1 || next[i] == -1) continue;
        HeadMeta hm;
        head_number(i, hm);
        heads.push_back(hm);
    }

    std::sort(heads.begin(), heads.end(), [](const HeadMeta &a, const HeadMeta &b) {
        if ((a.preference != 0) != (b.preference != 0))
            return a.preference != 0;
        if (a.start != b.start) return a.start < b.start;
        if (a.sz != b.sz) return a.sz > b.sz;
        return a.i > b.i;
    });

    int nheads = static_cast<int>(heads.size());
    for (int k = nheads - 1; k >= 0; --k) {
        if (k != 0 && heads[k].start == heads[k - 1].start) {
            heads[k].start = start_of(lowest_start(heads));
            heads[k].preference = -1;
        } else if (!heads[k].preference) {
            assert(heads[k].start == 0);
            heads[k].start = start_of(lowest_start(heads));
        }
    }

    debug(("Region colouring after duplicate removal:"));

    for (const auto &hm : heads) {
        debug(("  Chain at (%d,%d) sz %d numbered at %d (colour %d): %s%s",
               hm.i % w, hm.i / w, hm.sz,
               hm.start, colour_of(hm.start), hm.why,
               hm.preference == 0 ? " (next available)" :
               hm.preference < 0 ? " (duplicate, next available)" : ""));

        int nnum = hm.start;
        int j = hm.i;
        while (j != -1) {
            if (!(flags[j] & FLAG_IMMUTABLE)) {
                if (nnum > 0 && nnum <= n)
                    numsi[nnum] = j;
                nums[j] = nnum;
            }
            ++nnum;
            j = next[j];
            assert(j != hm.i);
        }
    }
}

bool State::check_completion(bool mark_errors) {
    bool error = false;

    if (mark_errors) {
        for (int j = 0; j < n; ++j)
            flags[j] &= ~FLAG_ERROR;
    }

    for (int j = 0; j < n; ++j) {
        if (nums[j] > 0 && nums[j] <= n) {
            for (int k = j + 1; k < n; ++k) {
                if (nums[k] == nums[j]) {
                    if (mark_errors) {
                        flags[j] |= FLAG_ERROR;
                        flags[k] |= FLAG_ERROR;
                    }
                    error = true;
                }
            }
        }
    }

    bool complete = true;
    for (int k = 1; k < n; ++k) {
        if (numsi[k] == -1 || numsi[k + 1] == -1) {
            complete = false;
        } else if (!ispointingi(numsi[k], numsi[k + 1])) {
            if (mark_errors) {
                flags[numsi[k]] |= FLAG_ERROR;
                flags[numsi[k + 1]] |= FLAG_ERROR;
            }
            error = true;
        } else if (mark_errors) {
            makelink(numsi[k], numsi[k + 1]);
        }
    }

    for (int k = 1; k < n; ++k) {
        if (nums[k] < 0 ||
            (nums[k] == 0 && (next[k] != -1 || prev[k] != -1))) {
            error = true;
            if (mark_errors) flags[k] |= FLAG_ERROR;
        }
    }

    return !error && complete;
}

int State::solve_single(State &copy, std::vector<int> &from) const {
    int nlinks = 0;
    std::fill(from.begin(), from.end(), -1);

    for (int i = 0; i < n; ++i) {
        if (next[i] != -1) continue;
        if (nums[i] == n) continue;

        int d = dirs[i];
        int poss = -1;
        int sx = i % w, sy = i / w;
        int x = sx, y = sy;
        while (true) {
            x += kDx[d];
            y += kDy[d];
            if (!in_grid(x, y)) break;
            if (!isvalidmove(true, sx, sy, x, y)) continue;

            int j = y * w + x;
            if (prev[j] != -1) continue;

            if (nums[i] > 0 && nums[j] > 0 &&
                nums[i] <= n && nums[j] <= n &&
                nums[j] == nums[i] + 1) {
                debug(("Solver: forcing link through existing consecutive numbers."));
                poss = j;
                from[j] = i;
                break;
            }

            poss = (poss == -1) ? j : -2;
            from[j] = (from[j] == -1) ? i : -2;
        }

        if (poss == -2) {
            // multiple possible next squares
        } else if (poss == -1) {
            debug(("Solver: nowhere possible for (%d,%d) to link to.", sx, sy));
            copy.impossible = true;
            return -1;
        } else {
            debug(("Solver: linking (%d,%d) to only possible next (%d,%d).",
                   sx, sy, poss % w, poss / w));
            copy.makelink(i, poss);
            ++nlinks;
        }
    }

    for (int i = 0; i < n; ++i) {
        if (prev[i] != -1) continue;
        if (nums[i] == 1) continue;

        int x = i % w, y = i / w;
        if (from[i] == -1) {
            debug(("Solver: nowhere possible to link to (%d,%d)", x, y));
            copy.impossible = true;
            return -1;
        } else if (from[i] != -2) {
            debug(("Solver: linking only possible prev (%d,%d) to (%d,%d).",
                   from[i] % w, from[i] / w, x, y));
            copy.makelink(from[i], i);
            ++nlinks;
        }
    }

    return nlinks;
}

int State::solve_state() {
    State copy = *this;
    std::vector<int> scratch(static_cast<std::size_t>(n));

    debug_state("Before solver: ", *this);

    while (true) {
        update_numbers();
        if (solve_single(copy, scratch)) {
            *this = copy;
            if (impossible) break;
            continue;
        }
        break;
    }

    update_numbers();
    int ret = impossible ? -1 : (check_completion(false) ? 1 : 0);
    debug(("Solver finished: %s",
           ret < 0 ? "impossible" : ret > 0 ? "solved" : "not solved"));
    debug_state("After solver: ", *this);
    return ret;
}

bool State::new_game_strip(Random rs) {
    State copy = *this;
    debug(("new_game_strip."));

    copy.strip_nums();
    debug_desc("Stripped", copy);

    if (copy.solve_state() > 0) {
        debug(("new_game_strip: soluble immediately after strip."));
        return true;
    }

    std::vector<int> scratch(static_cast<std::size_t>(n));
    std::iota(scratch.begin(), scratch.end(), 0);
    rs.shuffle(std::span<int>(scratch));

    bool solved = false;
    for (int i = 0; i < n; ++i) {
        int j = scratch[i];
        if (copy.nums[j] > 0 && copy.nums[j] <= n) continue;
        assert(nums[j] <= n);
        debug(("new_game_strip: testing add IMMUTABLE number %d at square (%d,%d).",
               nums[j], j % w, j / w));
        copy.nums[j] = nums[j];
        copy.flags[j] |= FLAG_IMMUTABLE;
        flags[j] |= FLAG_IMMUTABLE;
        debug_state("Copy of state: ", copy);
        copy.strip_nums();
        if (copy.solve_state() > 0) {
            solved = true;
            break;
        }
        assert(check_nums(copy, true));
    }

    if (solved) {
        debug(("new_game_strip: now solved."));
        for (int i = 0; i < n; ++i) {
            int j = scratch[i];
            if ((flags[j] & FLAG_IMMUTABLE) &&
                nums[j] != 1 && nums[j] != n) {
                debug(("new_game_strip: testing remove IMMUTABLE number %d at square (%d,%d).",
                       nums[j], j % w, j / w));
                flags[j] &= ~FLAG_IMMUTABLE;
                copy = *this;
                copy.strip_nums();
                if (copy.solve_state() > 0) {
                    assert(check_nums(copy, false));
                    debug(("new_game_strip: OK, removing number"));
                } else {
                    assert(nums[j] <= n);
                    debug(("new_game_strip: cannot solve, putting IMMUTABLE back."));
                    copy.nums[j] = nums[j];
                    flags[j] |= FLAG_IMMUTABLE;
                }
            }
        }
    }

    debug(("new_game_strip: %ssuccessful.", solved ? "" : "not "));
    return solved;
}

void State::unlink_cell(int si) {
    debug(("Unlinking (%d,%d).", si % w, si / w));
    if (prev[si] != -1) {
        debug((" ... removing prev link from (%d,%d).",
               prev[si] % w, prev[si] / w));
        next[prev[si]] = -1;
        prev[si] = -1;
    }
    if (next[si] != -1) {
        debug((" ... removing next link to (%d,%d).",
               next[si] % w, next[si] / w));
        prev[next[si]] = -1;
        next[si] = -1;
    }
}

namespace {

void legacy_prefs_override(UI &ui_out) {
    static bool initialised = false;
    static int gear_mode = -1;
    if (!initialised) {
        initialised = true;
        gear_mode = getenv_bool("SIGNPOST_GEARS", -1);
    }
    if (gear_mode != -1)
        ui_out.gear_mode = (gear_mode != 0);
}

void draw_arrow(Drawing dr, int cx, int cy, int sz, double ang, int cfill, int cout) {
    double s = std::sin(ang), c = std::cos(ang);
    int xdx3 = static_cast<int>(sz * (c / 3.0 + 1.0) + 0.5) - sz;
    int xdy3 = static_cast<int>(sz * (s / 3.0 + 1.0) + 0.5) - sz;
    int xdx  = static_cast<int>(sz * (c + 1.0) + 0.5) - sz;
    int xdy  = static_cast<int>(sz * (s + 1.0) + 0.5) - sz;
    int ydx  = -xdy;
    int ydy  = xdx;

    std::array<int, 14> coords = {
        cx - ydx,        cy - ydy,
        cx + xdx,        cy + xdy,
        cx + xdx3,       cy + xdy3,
        cx + xdx3 + ydx, cy + xdy3 + ydy,
        cx - xdx3 + ydx, cy - xdy3 + ydy,
        cx - xdx3,       cy - xdy3,
        cx - xdx,        cy - xdy,
    };
    dr.polygon(coords, cfill, cout);
}

void draw_arrow_dir(Drawing dr, int cx, int cy, int sz, int dir,
                    int cfill, int cout, double angle_offset) {
    double ang = 2.0 * PI * static_cast<double>(dir) / 8.0 + angle_offset;
    draw_arrow(dr, cx, cy, sz, ang, cfill, cout);
}

void draw_star(Drawing dr, int cx, int cy, int rad, int npoints,
               int cfill, int cout, double angle_offset) {
    assert(npoints > 0);
    std::vector<int> coords(static_cast<std::size_t>(npoints * 4));
    for (int n = 0; n < npoints * 2; ++n) {
        double a = 2.0 * PI * (static_cast<double>(n) / (static_cast<double>(npoints) * 2.0)) + angle_offset;
        double r = (n % 2) ? static_cast<double>(rad) / 2.0 : static_cast<double>(rad);
        coords[2 * n + 0] = cx + static_cast<int>( r * std::sin(a));
        coords[2 * n + 1] = cy + static_cast<int>(-r * std::cos(a));
    }
    dr.polygon(coords, cfill, cout);
}

int num2col(const DrawState &ds, int num) noexcept {
    int set = num / (ds.n + 1);
    if (num <= 0 || set == 0) return COL_B0;
    return COL_B0 + 1 + ((set - 1) % 15);
}

void tile_redraw(Drawing dr, const DrawState &ds, int tx, int ty,
                 int dir, int /*dirp*/, int num, unsigned int f,
                 double angle_offset, int print_ink) {
    int ts = ds.tilesize;
    int cb = ts / 16;
    bool empty = (num == 0 && !(f & F_ARROW_POINT) && !(f & F_ARROW_INPOINT));

    auto dim = [](int bg) noexcept {
        return bg == COL_BACKGROUND ? COL_ARROW_BG_DIM : bg + COL_D0 - COL_B0;
    };
    auto mid = [](int fg, int bg) noexcept {
        return fg == COL_NUMBER_SET ? COL_NUMBER_SET_MID : bg + COL_M0 - COL_B0;
    };
    auto dimbg = [](int bg) noexcept {
        return bg == COL_BACKGROUND ? COL_BACKGROUND : bg + COL_X0 - COL_B0;
    };

    int arrowcol = 0, sarrowcol = -1, setcol = -1, textcol = 0;
    if (print_ink >= 0) {
        arrowcol = textcol = print_ink;
    } else {
        setcol = empty ? COL_BACKGROUND : num2col(ds, num);

        if (f & F_DRAG_SRC) arrowcol = COL_DRAG_ORIGIN;
        else if (f & F_DIM) arrowcol = dim(setcol);
        else if (f & F_ARROW_POINT) arrowcol = mid(COL_ARROW, setcol);
        else arrowcol = COL_ARROW;

        if ((f & F_ERROR) && !(f & F_IMMUTABLE)) {
            textcol = COL_ERROR;
        } else {
            textcol = (f & F_IMMUTABLE) ? COL_NUMBER_SET : COL_NUMBER;
            if (f & F_DIM) textcol = dim(setcol);
            else if (((f & F_ARROW_POINT) || num == ds.n) &&
                     ((f & F_ARROW_INPOINT) || num == 1))
                textcol = mid(textcol, setcol);
        }

        sarrowcol = (f & F_DIM) ? dim(setcol) : COL_ARROW;
    }

    if (print_ink < 0) {
        dr.rect(tx, ty, ts, ts, (f & F_DIM) ? dimbg(setcol) : setcol);
    }

    int asz = ds.arrow_halfsz();
    int acx = tx + ts / 2 + asz;
    int acy = ty + ts / 2 + asz;

    if (num == ds.n && (f & F_IMMUTABLE))
        draw_star(dr, acx, acy, asz, 5, arrowcol, arrowcol, angle_offset);
    else
        draw_arrow_dir(dr, acx, acy, asz, dir, arrowcol, arrowcol, angle_offset);
    if (print_ink < 0 && (f & F_CUR))
        dr.rect_corners(acx, acy, asz + 1, COL_CURSOR);

    if (print_ink < 0) {
        acx = tx + ts / 2 - asz;
        acy = ty + ts / 2 + asz;
        if (!(f & F_ARROW_INPOINT) && num != 1)
            dr.circle(acx, acy, asz / 4, sarrowcol, sarrowcol);
    }

    if (!empty) {
        int set = (num <= 0) ? 0 : num / (ds.n + 1);
        std::string label;
        if (set == 0 || num <= 0) {
            label = std::to_string(num);
        } else {
            int n = num % (ds.n + 1);
            std::string prefix;
            do {
                --set;
                prefix.push_back(static_cast<char>((set % 26) + 'a'));
                set /= 26;
            } while (set);
            std::reverse(prefix.begin(), prefix.end());
            label = prefix;
            if (n != 0) label += "+" + std::to_string(n);
        }
        int textsz = std::min(2 * asz, (ts - 2 * cb) / static_cast<int>(label.size()));
        dr.text(tx + cb, ty + ts / 4, FONT_VARIABLE, textsz,
                ALIGN_VCENTRE | ALIGN_HLEFT, textcol, label);
    }

    if (print_ink < 0) {
        dr.rect_outline(tx, ty, ts, ts, COL_GRID);
        dr.update(tx, ty, ts, ts);
    }
}

void draw_drag_indicator(Drawing dr, const DrawState &ds,
                         const State &state, const UI &ui, bool validdrag) {
    int w = ds.w;
    int fx = ds.from_coord(ui.dx), fy = ds.from_coord(ui.dy);
    double ang = 0.0;

    if (validdrag && state.in_grid(fx, fy)) {
        int dir = ui.drag_is_from ? state.dirs[ui.sy * w + ui.sx] : state.dirs[fy * w + fx];
        ang = (2.0 * PI * dir) / 8.0;
    } else {
        int ox = ds.coord(ui.sx) + ds.tilesize / 2;
        int oy = ds.coord(ui.sy) + ds.tilesize / 2;
        double xdiff = std::abs(ox - ui.dx);
        double ydiff = std::abs(oy - ui.dy);

        if (xdiff == 0) {
            ang = (oy > ui.dy) ? 0.0 : PI;
        } else if (ydiff == 0) {
            ang = (ox > ui.dx) ? 3.0 * PI / 2.0 : PI / 2.0;
        } else {
            double tana = 0.0, offset = 0.0;
            if (ui.dx > ox && ui.dy < oy) {
                tana = xdiff / ydiff; offset = 0.0;
            } else if (ui.dx > ox && ui.dy > oy) {
                tana = ydiff / xdiff; offset = PI / 2.0;
            } else if (ui.dx < ox && ui.dy > oy) {
                tana = xdiff / ydiff; offset = PI;
            } else {
                tana = ydiff / xdiff; offset = 3.0 * PI / 2.0;
            }
            ang = std::atan(tana) + offset;
        }
        if (!ui.drag_is_from) ang += PI;
    }
    draw_arrow(dr, ui.dx, ui.dy, ds.arrow_halfsz(), ang, COL_ARROW, COL_ARROW);
}

MoveResult from_cursor_ret(char *r) noexcept {
    if (r == MOVE_UI_UPDATE) return MoveResult::ui_update();
    if (r == MOVE_UNUSED) return MoveResult::unused();
    return MoveResult::no_effect();
}

} // namespace

class SignpostGame final : public Game {
public:
    const char *name() const override { return "Signpost"; }
    const char *winhelp_topic() const override { return "games.signpost"; }
    const char *htmlhelp_topic() const override { return "signpost"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return p.w * p.h < 100;
    }
    bool has_prefs() const override { return true; }
    bool can_print() const override { return true; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(4, 4, true);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        for (const auto &p : kPresets) {
            std::string title = std::to_string(p.w) + "x" + std::to_string(p.h) +
                                (p.force_corner_start ? "" : ", free ends");
            out.push_back({std::move(title),
                           std::make_unique<Params>(p.w, p.h, p.force_corner_start)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();
        ret.w = ret.h = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            ret.h = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        }
        ret.force_corner_start = false;
        if (*p == 'c') {
            ++p;
            ret.force_corner_start = true;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string out = std::to_string(p.w) + "x" + std::to_string(p.h);
        if (full && p.force_corner_start) out.push_back('c');
        return out;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::boolean("Start and end in corners", p.force_corner_start),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[2].bval);
    }

    const char *validate_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 1) return "Width must be at least one";
        if (p.h < 1) return "Height must be at least one";
        if (p.w > INT_MAX / p.h)
            return "Width times height must not be unreasonably large";
        if (full && p.w == 1 && p.h == 1)
            return "Width and height cannot both be one";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w == 1 && p.h == 1) return "1a";

        State state(p.w, p.h);
        int headi = 0, taili = 0;

        while (true) {
            state.clear_board();
            do {
                if (p.force_corner_start) {
                    headi = 0;
                    taili = state.n - 1;
                } else {
                    do {
                        headi = static_cast<int>(rs.upto(static_cast<unsigned long>(state.n)));
                        taili = static_cast<int>(rs.upto(static_cast<unsigned long>(state.n)));
                    } while (headi == taili);
                }
            } while (!state.new_game_fill(rs, headi, taili));

            debug_state("Filled game:", state);
            assert(state.nums[headi] <= state.n && state.nums[taili] <= state.n);
            state.flags[headi] |= FLAG_IMMUTABLE;
            state.flags[taili] |= FLAG_IMMUTABLE;

            if (state.new_game_strip(rs)) break;
        }

        state.strip_nums();
        {
            State tosolve = state;
            assert(tosolve.solve_state() > 0);
        }
        return state.generate_desc(false);
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const char *ret = nullptr;
        unpick_desc(static_cast<const Params &>(gp), desc, &ret);
        return ret;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        auto state = unpick_desc(static_cast<const Params &>(gp), desc, nullptr);
        assert(state && "new_game failed to unpick");
        state->update_numbers();
        state->check_completion(true);
        return state;
    }

    std::optional<std::string> solve(const GameState &orig_gs, const GameState &curr_gs,
                                     const char *, const char **error) const override {
        State tosolve = static_cast<const State &>(curr_gs);
        if (tosolve.solve_state() > 0)
            return tosolve.generate_desc(true);

        tosolve = static_cast<const State &>(orig_gs);
        int result = tosolve.solve_state();
        if (result < 0) {
            if (error) *error = "Puzzle is impossible.";
            return std::nullopt;
        }
        if (result == 0) {
            if (error) *error = "Unable to solve puzzle.";
            return std::nullopt;
        }
        return tosolve.generate_desc(true);
    }

    std::string text_format(const GameState &gs) const override {
        return static_cast<const State &>(gs).format_state_text();
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        ui->cshow = getenv_bool("PUZZLES_SHOW_CURSOR", false);
        legacy_prefs_override(*ui);
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        const auto &ui = static_cast<const UI &>(gui);
        return {
            ConfigField::choices("Victory rotation effect",
                                 ":Unidirectional:Meshing gears",
                                 ui.gear_mode ? 1 : 0,
                                 "flash-type", ":unidirectional:gears"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        static_cast<UI &>(gui).gear_mode = (cfg[0].selected != 0);
    }

    void changed_state(GameUI &gui, const GameState &old_gs,
                       const GameState &new_gs) const override {
        if (!static_cast<const State &>(old_gs).completed &&
            static_cast<const State &>(new_gs).completed) {
            auto &ui = static_cast<UI &>(gui);
            ui.cshow = false;
            ui.dragging = false;
        }
    }

    const char *current_key_label(const GameUI &gui, const GameState &gs,
                                  int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &st = static_cast<const State &>(gs);
        if (IS_CURSOR_SELECT(button) && ui.cshow) {
            if (ui.dragging) {
                if (ui.drag_is_from) {
                    if (st.isvalidmove(false, ui.sx, ui.sy, ui.cx, ui.cy))
                        return "To here";
                } else {
                    if (st.isvalidmove(false, ui.cx, ui.cy, ui.sx, ui.sy))
                        return "From here";
                }
                return "Cancel";
            }
            return button == CURSOR_SELECT ? "From here" : "To here";
        }
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int mx, int my, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int x = ds.from_coord(mx), y = ds.from_coord(my), w = st.w;

        if (IS_CURSOR_MOVE(button)) {
            char *r = move_cursor(button, &ui.cx, &ui.cy, st.w, st.h, false, &ui.cshow);
            if (ui.dragging) {
                ui.dx = ds.coord(ui.cx) + ds.tilesize / 2;
                ui.dy = ds.coord(ui.cy) + ds.tilesize / 2;
            }
            return from_cursor_ret(r);
        }
        if (IS_CURSOR_SELECT(button)) {
            if (!ui.cshow) {
                ui.cshow = true;
            } else if (ui.dragging) {
                ui.dragging = false;
                if (ui.sx == ui.cx && ui.sy == ui.cy) return MoveResult::ui_update();
                int fx = ui.drag_is_from ? ui.sx : ui.cx;
                int fy = ui.drag_is_from ? ui.sy : ui.cy;
                int tx = ui.drag_is_from ? ui.cx : ui.sx;
                int ty = ui.drag_is_from ? ui.cy : ui.sy;
                if (!st.isvalidmove(false, fx, fy, tx, ty))
                    return MoveResult::ui_update();
                return MoveResult::move("L" + std::to_string(fx) + "," + std::to_string(fy) +
                                        "-" + std::to_string(tx) + "," + std::to_string(ty));
            } else {
                ui.dragging = true;
                ui.sx = ui.cx;
                ui.sy = ui.cy;
                ui.dx = ds.coord(ui.cx) + ds.tilesize / 2;
                ui.dy = ds.coord(ui.cy) + ds.tilesize / 2;
                ui.drag_is_from = (button == CURSOR_SELECT);
            }
            return MoveResult::ui_update();
        }
        if (IS_MOUSE_DOWN(button)) {
            if (ui.cshow) {
                ui.cshow = false;
                ui.dragging = false;
            }
            assert(!ui.dragging);
            if (!st.in_grid(x, y)) return MoveResult::none();

            if (button == LEFT_BUTTON) {
                if (st.nums[y * w + x] == st.n && (st.flags[y * w + x] & FLAG_IMMUTABLE))
                    return MoveResult::none();
            } else if (button == RIGHT_BUTTON) {
                if (st.nums[y * w + x] == 1 && (st.flags[y * w + x] & FLAG_IMMUTABLE))
                    return MoveResult::none();
            }

            ui.dragging = true;
            ui.drag_is_from = (button == LEFT_BUTTON);
            ui.sx = x;
            ui.sy = y;
            ui.dx = mx;
            ui.dy = my;
            ui.cshow = false;
            return MoveResult::ui_update();
        }
        if (IS_MOUSE_DRAG(button) && ui.dragging) {
            ui.dx = mx;
            ui.dy = my;
            return MoveResult::ui_update();
        }
        if (IS_MOUSE_RELEASE(button) && ui.dragging) {
            ui.dragging = false;
            if (ui.sx == x && ui.sy == y) return MoveResult::ui_update();

            if (!st.in_grid(x, y)) {
                int si = ui.sy * w + ui.sx;
                if (st.prev[si] == -1 && st.next[si] == -1)
                    return MoveResult::ui_update();
                char cmd = ui.drag_is_from ? 'C' : 'X';
                return MoveResult::move(std::string(1, cmd) + std::to_string(ui.sx) + "," +
                                        std::to_string(ui.sy));
            }

            int fx = ui.drag_is_from ? ui.sx : x;
            int fy = ui.drag_is_from ? ui.sy : y;
            int tx = ui.drag_is_from ? x : ui.sx;
            int ty = ui.drag_is_from ? y : ui.sy;
            if (!st.isvalidmove(false, fx, fy, tx, ty))
                return MoveResult::ui_update();
            return MoveResult::move("L" + std::to_string(fx) + "," + std::to_string(fy) +
                                    "-" + std::to_string(tx) + "," + std::to_string(ty));
        }
        if ((button == 'x' || button == 'X') && ui.cshow) {
            int si = ui.cy * w + ui.cx;
            if (st.prev[si] == -1 && st.next[si] == -1)
                return MoveResult::ui_update();
            char cmd = (button == 'x') ? 'C' : 'X';
            return MoveResult::move(std::string(1, cmd) + std::to_string(ui.cx) + "," +
                                    std::to_string(ui.cy));
        }
        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move) const override {
        const auto &st = static_cast<const State &>(gs);
        std::string mstr(move);
        debug(("move: %s", mstr.c_str()));

        std::unique_ptr<State> ret;
        int sx = 0, sy = 0, ex = 0, ey = 0;
        char c = '\0';

        if (!mstr.empty() && mstr[0] == 'S') {
            Params p(st.w, st.h, false);
            if (const char *valid = validate_desc(p, move.substr(1))) {
                debug(("execute_move: move not valid: %s", valid));
                return nullptr;
            }
            ret = std::make_unique<State>(st);
            auto tmp_gs = new_game(nullptr, p, move.substr(1));
            const auto &tmp = static_cast<const State &>(*tmp_gs);
            ret->prev = tmp.prev;
            ret->next = tmp.next;
            ret->used_solve = true;
        } else if (std::sscanf(mstr.c_str(), "L%d,%d-%d,%d", &sx, &sy, &ex, &ey) == 4) {
            if (!st.isvalidmove(false, sx, sy, ex, ey)) return nullptr;
            ret = std::make_unique<State>(st);
            ret->makelink(sy * st.w + sx, ey * st.w + ex);
        } else if (std::sscanf(mstr.c_str(), "%c%d,%d", &c, &sx, &sy) == 3) {
            if (c != 'C' && c != 'X') return nullptr;
            if (!st.in_grid(sx, sy)) return nullptr;
            int si = sy * st.w + sx;
            if (st.prev[si] == -1 && st.next[si] == -1) return nullptr;

            ret = std::make_unique<State>(st);
            int sset = st.nums[si] / (st.n + 1);
            if (c == 'C' || (c == 'X' && sset == 0)) {
                ret->unlink_cell(si);
            } else {
                for (int i = 0; i < st.n; ++i) {
                    if (st.nums[i] == 0) continue;
                    if (st.nums[i] / (st.n + 1) != sset) continue;
                    ret->unlink_cell(i);
                }
            }
        } else if (move == "H") {
            ret = std::make_unique<State>(st);
            ret->solve_state();
        }

        if (ret) {
            ret->update_numbers();
            if (ret->check_completion(true)) ret->completed = true;
        }
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *,
                      int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        int border = tilesize / 2;
        x = tilesize * p.w + 2 * border;
        y = tilesize * p.h + 2 * border;
    }

    void set_size(Drawing dr, GameDrawState &gds, const GameParams &,
                  int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        ds.tilesize = tilesize;
        assert(ds.tilesize > 0);
        assert(!ds.dragb);
        ds.dr_owner = dr.raw();
        ds.dragb = dr.blitter_new( ds.blitter_size(), ds.blitter_size());
    }

    std::vector<RGB> colours(frontend *fe) const override {
        static constexpr std::array<unsigned long, 8> kBgCols = {
            0xffffff, 0xffa07a, 0x98fb98, 0x7fffd4,
            0x9370db, 0xffa500, 0x87cefa, 0xffff00,
        };

        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);

        ret[COL_NUMBER]      = {0.0f, 0.0f, 0.0f};
        ret[COL_ARROW]       = {0.0f, 0.0f, 0.0f};
        ret[COL_CURSOR]      = {ret[COL_BACKGROUND].r / 2.0f,
                                ret[COL_BACKGROUND].g / 2.0f,
                                ret[COL_BACKGROUND].b / 2.0f};
        ret[COL_GRID]        = {ret[COL_BACKGROUND].r / 1.3f,
                                ret[COL_BACKGROUND].g / 1.3f,
                                ret[COL_BACKGROUND].b / 1.3f};
        ret[COL_NUMBER_SET]  = {0.0f, 0.0f, 0.9f};
        ret[COL_ERROR]       = {1.0f, 0.0f, 0.0f};
        ret[COL_DRAG_ORIGIN] = {0.2f, 1.0f, 0.2f};

        for (int c = 0; c < 8; ++c) {
            ret[COL_B0 + c] = {
                static_cast<float>((kBgCols[c] & 0xff0000) >> 16) / 256.0f,
                static_cast<float>((kBgCols[c] & 0x00ff00) >> 8) / 256.0f,
                static_cast<float>(kBgCols[c] & 0x0000ff) / 256.0f,
            };
        }
        for (int c = 0; c < 8; ++c) {
            ret[COL_B0 + 8 + c] = {
                (ret[COL_B0 + c].r + ret[COL_B0 + c + 1].r) / 2.0f,
                (ret[COL_B0 + c].g + ret[COL_B0 + c + 1].g) / 2.0f,
                (ret[COL_B0 + c].b + ret[COL_B0 + c + 1].b) / 2.0f,
            };
        }

        auto average = [&](int r, int a, int b, float w) {
            ret[r] = {
                ret[a].r + w * (ret[b].r - ret[a].r),
                ret[a].g + w * (ret[b].g - ret[a].g),
                ret[a].b + w * (ret[b].b - ret[a].b),
            };
        };
        average(COL_ARROW_BG_DIM, COL_BACKGROUND, COL_ARROW, 0.1f);
        average(COL_NUMBER_SET_MID, COL_B0, COL_NUMBER_SET, 0.3f);
        for (int c = 0; c < kNBackgrounds; ++c) {
            average(COL_M0 + c, COL_B0 + c, COL_NUMBER, 0.3f);
            average(COL_D0 + c, COL_B0 + c, COL_NUMBER, 0.1f);
            average(COL_X0 + c, COL_BACKGROUND, COL_B0 + c, 0.5f);
        }
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = st.w;
        ds->h = st.h;
        ds->n = st.n;
        ds->nums.assign(static_cast<std::size_t>(st.n), 0);
        ds->dirp.assign(static_cast<std::size_t>(st.n), -1);
        ds->f.assign(static_cast<std::size_t>(st.n), 0u);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto *st = &static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        bool force = false;
        double angle_offset = (flashtime > 0.0f) ? 2.0 * PI * (flashtime / kFlashSpin) : 0.0;
        if (angle_offset != ds.angle_offset) {
            ds.angle_offset = angle_offset;
            force = true;
        }

        if (ds.dragging) {
            assert(ds.dragb);
            dr.blitter_load( ds.dragb, ds.dx, ds.dy);
            dr.update(ds.dx, ds.dy, ds.blitter_size(), ds.blitter_size());
            ds.dragging = false;
        }

        std::unique_ptr<GameState> postdrop;
        if (ui.dragging) {
            UI uicopy = ui;
            MoveResult mr = interpret_move(*st, &uicopy, ds, ui.dx, ui.dy, LEFT_RELEASE);
            if (mr.kind == MoveResult::Kind::Move && !mr.move_str.empty()) {
                postdrop = execute_move(*st, mr.move_str);
                if (postdrop)
                    st = static_cast<const State *>(postdrop.get());
            }
        }

        if (!ds.started) {
            int aw = ds.tilesize * st->w;
            int ah = ds.tilesize * st->h;
            dr.rect_outline(ds.border() - 1, ds.border() - 1, aw + 2, ah + 2, COL_GRID);
            dr.update(0, 0, aw + 2 * ds.border(), ah + 2 * ds.border());
        }

        int w = ds.w;
        for (int x = 0; x < st->w; ++x) {
            for (int y = 0; y < st->h; ++y) {
                int i = y * w + x;
                unsigned int f = 0;
                int dirp = -1;

                if (ui.cshow && x == ui.cx && y == ui.cy)
                    f |= F_CUR;

                if (ui.dragging) {
                    if (x == ui.sx && y == ui.sy)
                        f |= F_DRAG_SRC;
                    else if (ui.drag_is_from) {
                        if (!st->ispointing(ui.sx, ui.sy, x, y)) f |= F_DIM;
                    } else {
                        if (!st->ispointing(x, y, ui.sx, ui.sy)) f |= F_DIM;
                    }
                }

                if (st->impossible || st->nums[i] < 0 || (st->flags[i] & FLAG_ERROR))
                    f |= F_ERROR;
                if (st->flags[i] & FLAG_IMMUTABLE)
                    f |= F_IMMUTABLE;
                if (st->next[i] != -1)
                    f |= F_ARROW_POINT;
                if (st->prev[i] != -1) {
                    f |= F_ARROW_INPOINT;
                    dirp = whichdir(x, y, st->prev[i] % w, st->prev[i] / w);
                }

                if (st->nums[i] != ds.nums[i] || f != ds.f[i] ||
                    dirp != ds.dirp[i] || force || !ds.started) {
                    int sign = ui.gear_mode ? 1 - 2 * ((x ^ y) & 1) : 1;
                    tile_redraw(dr, ds, ds.coord(x), ds.coord(y),
                                st->dirs[i], dirp, st->nums[i], f,
                                sign * angle_offset, -1);
                    ds.nums[i] = st->nums[i];
                    ds.f[i] = f;
                    ds.dirp[i] = dirp;
                }
            }
        }

        if (ui.dragging) {
            ds.dragging = true;
            ds.dx = ui.dx - ds.blitter_size() / 2;
            ds.dy = ui.dy - ds.blitter_size() / 2;
            dr.blitter_save( ds.dragb, ds.dx, ds.dy);
            draw_drag_indicator(dr, ds, *st, ui, postdrop != nullptr);
        }
        if (!ds.started) ds.started = true;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldst = static_cast<const State &>(old_gs);
        const auto &newst = static_cast<const State &>(new_gs);
        if (!oldst.completed && newst.completed && !newst.used_solve)
            return kFlashSpin;
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cshow) {
            *x = ds.coord(ui.cx);
            *y = ds.coord(ui.cy);
            *w = *h = ds.tilesize;
        }
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *ui,
                    float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 1300, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *,
               int tilesize) const override {
        const auto &st = static_cast<const State &>(gs);
        int ink = dr.print_mono_colour( 0);

        DrawState ds;
        ds.tilesize = tilesize;
        ds.n = st.n;

        dr.print_line_width( tilesize / 40);
        for (int x = 1; x < st.w; ++x)
            dr.line(ds.coord(x), ds.coord(0), ds.coord(x), ds.coord(st.h), ink);
        for (int y = 1; y < st.h; ++y)
            dr.line(ds.coord(0), ds.coord(y), ds.coord(st.w), ds.coord(y), ink);
        dr.print_line_width( 2 * tilesize / 40);
        dr.rect_outline(ds.coord(0), ds.coord(0), tilesize * st.w, tilesize * st.h, ink);

        dr.print_line_width( 0);
        for (int y = 0; y < st.h; ++y)
            for (int x = 0; x < st.w; ++x)
                tile_redraw(dr, ds, ds.coord(x), ds.coord(y),
                            st.dirs[y * st.w + x], 0,
                            st.nums[y * st.w + x], 0, 0.0, ink);
    }
};

} // namespace puzzles::signpost_game

PUZZLES_REGISTER_GAME(signpost, puzzles::signpost_game::SignpostGame)

#ifdef STANDALONE_SOLVER

namespace {

const char *g_quis = nullptr;

void usage(FILE *out) {
    std::fprintf(out, "usage: %s [--stdin] [--soak] [--seed SEED] <params>|<game id>\n", g_quis);
}

void cycle_seed(std::string &seedstr, random_state *rs) {
    char newseed[16];
    newseed[15] = '\0';
    newseed[0] = static_cast<char>('1' + rs->upto(9));
    for (int j = 1; j < 15; ++j)
        newseed[j] = static_cast<char>('0' + rs->upto(10));
    seedstr = newseed;
}

void start_soak(const puzzles::signpost_game::SignpostGame &game,
                const puzzles::signpost_game::Params &p, std::string seedstr) {
    using namespace puzzles::signpost_game;
    std::time_t tt_start = std::time(nullptr);
    std::time_t tt_now = tt_start;
    long n = 0, nnums = 0;

    std::printf("Soak-generating a %dx%d grid.\n", p.w, p.h);

    while (true) {
        puzzles::RandomState rs(seedstr.c_str(), static_cast<int>(seedstr.size()));
        std::optional<std::string> aux;
        std::string desc = game.new_desc(p, puzzles::Random(rs), aux, false);

        auto gs = game.new_game(nullptr, p, desc);
        const auto &st = *static_cast<const State *>(gs.get());
        for (int i = 0; i < st.n; ++i)
            if (st.flags[i] & FLAG_IMMUTABLE) ++nnums;

        cycle_seed(seedstr, &rs);

        ++n;
        std::time_t tt_last = std::time(nullptr);
        if (tt_last > tt_now) {
            tt_now = tt_last;
            std::printf("%ld total, %3.1f/s, %3.1f nums/grid (%3.1f%%).\n",
                        n,
                        static_cast<double>(n) / static_cast<double>(tt_now - tt_start),
                        static_cast<double>(nnums) / static_cast<double>(n),
                        (static_cast<double>(nnums) * 100.0) /
                            (static_cast<double>(n) * static_cast<double>(p.w) * static_cast<double>(p.h)));
        }
    }
}

void process_desc(const puzzles::signpost_game::SignpostGame &game, char *id) {
    std::printf("%s\n  ", id);

    char *desc = std::strchr(id, ':');
    if (!desc) {
        std::fprintf(stderr, "%s: expecting game description.", g_quis);
        std::exit(1);
    }
    *desc++ = '\0';

    auto p = game.default_params();
    game.decode_params(*p, id);
    if (const char *err = game.validate_params(*p, true)) {
        std::fprintf(stderr, "%s: %s", g_quis, err);
        return;
    }
    if (const char *err = game.validate_desc(*p, desc)) {
        std::fprintf(stderr, "%s: %s\nDescription: %s\n", g_quis, err, desc);
        return;
    }

    auto s = game.new_game(nullptr, *p, desc);
    const char *err = nullptr;
    auto solvestr = game.solve(*s, *s, nullptr, &err);
    if (!solvestr)
        std::fprintf(stderr, "%s\n", err ? err : "Unknown error");
    else
        std::printf("Puzzle is soluble.\n");
}

} // namespace

int main(int argc, char *argv[]) {
    using namespace puzzles::signpost_game;
    SignpostGame game;
    char *id = nullptr;
    bool soak = false, verbose = false, stdin_desc = false;
    int n = 1;
    std::string seedstr;

    std::setvbuf(stdout, nullptr, _IONBF, 0);

    g_quis = argv[0];
    while (--argc > 0) {
        char *p = *++argv;
        if (std::string_view(p) == "-v" || std::string_view(p) == "--verbose") {
            verbose = true;
        } else if (std::string_view(p) == "--stdin") {
            stdin_desc = true;
        } else if (std::string_view(p) == "-e" || std::string_view(p) == "--seed") {
            seedstr = *++argv;
            --argc;
        } else if (std::string_view(p) == "-n" || std::string_view(p) == "--number") {
            n = std::atoi(*++argv);
            --argc;
        } else if (std::string_view(p) == "-s" || std::string_view(p) == "--soak") {
            soak = true;
        } else if (*p == '-') {
            std::fprintf(stderr, "%s: unrecognised option `%s'\n", g_quis, p);
            usage(stderr);
            return 1;
        } else {
            id = p;
        }
    }

    if (seedstr.empty())
        seedstr = std::to_string(static_cast<unsigned long>(std::time(nullptr)));

    if (id || !stdin_desc) {
        if (id && std::strchr(id, ':')) {
            process_desc(game, id);
        } else {
            auto p = game.default_params();
            if (id) {
                if (char *cmdseed = std::strchr(id, '#')) {
                    *cmdseed++ = '\0';
                    seedstr = cmdseed;
                }
                game.decode_params(*p, id);
            }
            if (const char *err = game.validate_params(*p, true)) {
                std::fprintf(stderr, "%s: %s", g_quis, err);
                return 1;
            }
            if (soak) {
                start_soak(game, static_cast<const Params &>(*p), seedstr);
            } else {
                std::string pstring = game.encode_params(*p, false);
                for (int i = 0; i < n; ++i) {
                    puzzles::RandomState rs(seedstr.c_str(), static_cast<int>(seedstr.size()));
                    if (verbose) std::printf("%s#%s\n", pstring.c_str(), seedstr.c_str());
                    std::optional<std::string> aux;
                    std::string desc = game.new_desc(*p, puzzles::Random(rs), aux, false);
                    std::printf("%s:%s\n", pstring.c_str(), desc.c_str());
                    cycle_seed(seedstr, &rs);
                }
            }
        }
    }

    if (stdin_desc) {
        char buf[4096];
        while (std::fgets(buf, sizeof(buf), stdin)) {
            buf[std::strcspn(buf, "\r\n")] = '\0';
            process_desc(game, buf);
        }
    }

    return 0;
}

#endif
