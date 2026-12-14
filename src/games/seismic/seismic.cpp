/*
 * seismic.cpp: Implementation of Hakyuu (Ripple Effect) and Tectonic puzzles.
 * (C) 2013 Lennard Sprong
 * Created for Simon Tatham's Portable Puzzle Collection
 * See LICENCE for licence details
 *
 * Objective of the game:
 * The grid is divided into regions. A region of size N should contain
 * one of each number between 1 and N. Identical numbers Z on the same
 * row/column must have at least Z other cells between them.
 */

#include "puzzles/dsf.hpp"
#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace puzzles::seismic_game {

#ifdef STANDALONE_SOLVER
bool solver_verbose = false;
#endif

enum Difficulty {
    DIFF_EASY,
    DIFF_HARD,
    DIFFCOUNT
};

constexpr std::array<const char *, DIFFCOUNT> kDiffNames = {"Easy", "Hard"};
constexpr const char *kDiffChars = "eh";
constexpr const char *kDiffConfig = ":Easy:Hard";

enum Mode {
    MODE_SEISMIC,
    MODE_TECTONIC
};

enum Colour {
    COL_BACKGROUND,
    COL_HIGHLIGHT,
    COL_LOWLIGHT,
    COL_BORDER,
    COL_NUM_FIXED,
    COL_NUM_GUESS,
    COL_NUM_ERROR,
    COL_NUM_PENCIL,
    COL_ERRORDIST,
    NCOLOURS
};

constexpr int kPreferredTileSize = 48;
constexpr int kGridExtra = 1;
constexpr float kFlashTime = 0.7f;
constexpr float kFlashFrame = 0.1f;
constexpr int kPrintSquareSize = 900;

constexpr char FM_FIXED = 0x01;
constexpr char FM_ERRORDUP = 0x02;
constexpr char FM_ERRORDIST = 0x04;
constexpr char FM_ERRORMASK = FM_ERRORDUP | FM_ERRORDIST;

constexpr int num_bit(int x) noexcept { return 1 << (x - 1); }
constexpr int area_bits(int x) noexcept { return num_bit(x + 1) - 1; }
constexpr int kAllMarks = area_bits(9);

struct Params : Cloneable<Params, GameParams> {
    int w = 6;
    int h = 6;
    int diff = DIFF_EASY;
    int mode = MODE_SEISMIC;

    Params() = default;
    Params(int w_, int h_, int diff_, int mode_)
        : w(w_), h(h_), diff(diff_), mode(mode_) {}
};

struct PresetDef {
    int w, h, diff, mode;
};

constexpr std::array<PresetDef, 12> kPresets = {{
    {4, 4, DIFF_EASY, MODE_SEISMIC},
    {4, 4, DIFF_EASY, MODE_TECTONIC},
    {4, 4, DIFF_HARD, MODE_SEISMIC},
    {4, 4, DIFF_HARD, MODE_TECTONIC},
    {6, 6, DIFF_EASY, MODE_SEISMIC},
    {6, 6, DIFF_EASY, MODE_TECTONIC},
    {6, 6, DIFF_HARD, MODE_SEISMIC},
    {6, 6, DIFF_HARD, MODE_TECTONIC},
    {7, 7, DIFF_EASY, MODE_SEISMIC},
    {7, 7, DIFF_EASY, MODE_TECTONIC},
    {7, 7, DIFF_HARD, MODE_SEISMIC},
    {7, 7, DIFF_HARD, MODE_TECTONIC},
}};

constexpr int kDefaultPreset = 4;

struct State : Cloneable<State, GameState> {
    int w = 0;
    int h = 0;
    int mode = MODE_SEISMIC;
    Grid2D<char> grid;
    Grid2D<char> flags;
    Grid2D<int> marks;
    mutable DisjointSet dsf;
    bool completed = false;
    bool cheated = false;

    State(int w_, int h_, int mode_)
        : w(w_), h(h_), mode(mode_),
          grid(w_, h_, 0), flags(w_, h_, 0), marks(w_, h_, 0),
          dsf(w_ * h_) {}
};

struct UI : GameUI {
    int hx = 0;
    int hy = 0;
    bool cshow = false;
    bool ckey = false;
    bool cpencil = false;
};

struct DrawState : GameDrawState {
    int tilesize = 0;
};

namespace {

enum ValidationStatus { STATUS_COMPLETE, STATUS_UNFINISHED, STATUS_INVALID };
enum DescStatus { DESC_VALID, DESC_INVALID_WALLS, DESC_INVALID_REGION, DESC_INVALID_CLUESIZE };

int seismic_unset(State &state, int x, int y, char n) {
    if (x < 0 || y < 0 || x >= state.w || y >= state.h)
        return 0;

    int idx = y * state.w + x;
    if (state.marks[idx] & num_bit(n)) {
        state.marks[idx] &= ~num_bit(n);
        return 1;
    }
    return 0;
}

int seismic_place_number(State &state, int x, int y, char n) {
    int ret = 0;
    int w = state.w;
    int h = state.h;
    int i = y * w + x;

    if (x < 0 || y < 0 || x >= w || y >= h)
        return 0;

    if (state.grid[i] != n) {
        state.grid[i] = n;
        ret += 1;
    }
    if (state.marks[i] != num_bit(n)) {
        state.marks[i] = num_bit(n);
        ret += 1;
    }

    if (state.mode == MODE_SEISMIC) {
        for (int j = 1; j <= n; ++j) {
            ret += seismic_unset(state, x + j, y, n);
            ret += seismic_unset(state, x - j, y, n);
            ret += seismic_unset(state, x, y + j, n);
            ret += seismic_unset(state, x, y - j, n);
        }
    } else {
        for (int dx = -1; dx <= 1; ++dx) {
            for (int dy = -1; dy <= 1; ++dy) {
                if (!dx && !dy) continue;
                ret += seismic_unset(state, x + dx, y + dy, n);
            }
        }
    }

    int c1 = state.dsf.canonify(i);
    for (int j = 0; j < w * h; ++j) {
        if (j == i) continue;
        if (c1 == state.dsf.canonify(j))
            ret += seismic_unset(state, j % w, j / w, n);
    }

    return ret;
}

void seismic_solver_init(State &state) {
    int w = state.w;
    int s = w * state.h;

    for (int i = 0; i < s; ++i)
        state.marks[i] = area_bits(state.dsf.component_size(i));

    for (int i = 0; i < s; ++i) {
        if (state.grid[i] != 0)
            seismic_place_number(state, i % w, i / w, state.grid[i]);
    }
}

int seismic_solver_marks(State &state) {
    int w = state.w;
    int s = w * state.h;
    int ret = 0;

    for (int i = 0; i < s; ++i) {
        if (state.grid[i] != 0) continue;
        for (int j = 1; j <= 9; ++j) {
            if (state.marks[i] == num_bit(j))
                ret += seismic_place_number(state, i % w, i / w, static_cast<char>(j));
        }
    }
    return ret;
}

int seismic_solver_areas(State &state) {
    int s = state.w * state.h;
    int ret = 0;
    std::vector<int> singles(static_cast<std::size_t>(s), 0);
    std::vector<int> doubles(static_cast<std::size_t>(s), 0);

    for (int i = 0; i < s; ++i) {
        int c = state.dsf.canonify(i);
        doubles[c] |= state.marks[i] & singles[c];
        singles[c] |= state.marks[i];
    }

    for (int i = 0; i < s; ++i) {
        int c = state.dsf.canonify(i);
        int prev = state.marks[i];
        int unique = singles[c] ^ doubles[c];
        if (state.marks[i] & unique)
            state.marks[i] &= unique;
        if (prev != state.marks[i])
            ++ret;
    }

    return ret;
}

int seismic_solver_attempt(State &state) {
    int ret = 0;
    int w = state.w;
    int s = w * state.h;
    Grid2D<char> saved_grid = state.grid;
    Grid2D<int> saved_marks = state.marks;
    std::vector<int> areas(static_cast<std::size_t>(s), 0);

    for (int i = 0; i < s; ++i) {
        if (state.grid[i] != 0) continue;

        for (int n = 1; n <= 9; ++n) {
            if (!(state.marks[i] & num_bit(n))) continue;

            saved_grid = state.grid;
            saved_marks = state.marks;
            std::fill(areas.begin(), areas.end(), 0);

            bool valid = true;
            seismic_place_number(state, i % w, i / w, static_cast<char>(n));

            for (int j = 0; j < s; ++j)
                areas[state.dsf.canonify(j)] |= state.marks[j];

            for (int j = 0; j < s && valid; ++j) {
                if (j != state.dsf.canonify(j)) continue;
                if (areas[j] != area_bits(state.dsf.component_size(j)))
                    valid = false;
            }

            state.grid = saved_grid;
            state.marks = saved_marks;

            if (!valid)
                ret += seismic_unset(state, i % w, i / w, static_cast<char>(n));
        }
    }

    return ret;
}

int seismic_validate_game(State &state) {
    int w = state.w;
    int h = state.h;
    int s = w * h;
    int ret = STATUS_COMPLETE;

    std::vector<int> singles(static_cast<std::size_t>(s), 0);
    std::vector<int> doubles(static_cast<std::size_t>(s), 0);
    std::vector<int> ranges(static_cast<std::size_t>(s), 0);

    for (int i = 0; i < s; ++i) {
        int x = i % w, y = i / w;
        if (state.grid[i] == 0) continue;

        int n = num_bit(state.grid[i]);
        int c = state.dsf.canonify(i);
        doubles[c] |= n & singles[c];
        singles[c] |= n;

        if (state.mode == MODE_SEISMIC) {
            for (int j = 1; j <= state.grid[i]; ++j) {
                if (x + j < w) ranges[i + j] |= n;
                if (x - j >= 0) ranges[i - j] |= n;
                if (y - j >= 0) ranges[i - j * w] |= n;
                if (y + j < h) ranges[i + j * w] |= n;
            }
        } else {
            for (int dx = -1; dx <= 1; ++dx) {
                for (int dy = -1; dy <= 1; ++dy) {
                    if (!dx && !dy) continue;
                    if (x + dx >= 0 && x + dx < w && y + dy >= 0 && y + dy < h)
                        ranges[i + dx + dy * w] |= n;
                }
            }
        }
    }

    for (int i = 0; i < s; ++i) {
        if (state.grid[i] == 0) continue;

        int c = state.dsf.canonify(i);
        if (doubles[c] & num_bit(state.grid[i])) {
            ret = STATUS_INVALID;
            state.flags[i] |= FM_ERRORDUP;
        } else {
            state.flags[i] &= static_cast<char>(~FM_ERRORDUP);
        }

        if (ranges[i] & num_bit(state.grid[i])) {
            ret = STATUS_INVALID;
            state.flags[i] |= FM_ERRORDIST;
        } else {
            state.flags[i] &= static_cast<char>(~FM_ERRORDIST);
        }
    }

    if (ret != STATUS_INVALID) {
        for (int i = 0; i < s && ret != STATUS_UNFINISHED; ++i) {
            if (state.grid[i] == 0)
                ret = STATUS_UNFINISHED;
        }
    }

    return ret;
}

int seismic_solve_game(State &state, int maxdiff) {
    int diff = DIFF_EASY;

    seismic_solver_init(state);

    while (true) {
        if (seismic_validate_game(state) != STATUS_UNFINISHED)
            break;

        if (seismic_solver_marks(state))
            continue;

        if (seismic_solver_areas(state))
            continue;

        if (maxdiff < DIFF_HARD)
            break;
        diff = std::max<int>(diff, DIFF_HARD);

        if (seismic_solver_attempt(state))
            continue;

        break;
    }

    if (seismic_validate_game(state) != STATUS_COMPLETE)
        return -1;

    return diff;
}

bool seismic_gen_numbers(State &state, Random rs) {
    int w = state.w;
    int s = w * state.h;
    std::vector<int> spaces(static_cast<std::size_t>(s));

    for (int i = 0; i < s; ++i) {
        state.marks[i] = kAllMarks;
        spaces[i] = i;
    }

    rs.shuffle(std::span<int>(spaces));

    for (int j = 0; j < s; ++j) {
        int i = spaces[j];
        int k = 1;
        for (; k <= 9; ++k) {
            if (state.marks[i] & num_bit(k)) {
                seismic_place_number(state, i % w, i / w, static_cast<char>(k));
                break;
            }
        }
        if (k > 9)
            return false;
    }

    return true;
}

bool tectonic_gen_numbers(State &state, Random rs) {
    int w = state.w;
    int s = w * state.h;
    std::array<int, 5> spaces = {1, 2, 3, 4, 5};
    std::array<int, 5> counts = {0, 0, 0, 0, 0};

    for (int i = 0; i < s; ++i)
        state.marks[i] = area_bits(5);

    for (int i = 0; i < s; ++i) {
        rs.shuffle(std::span<int>(spaces));
        for (int j = 0; j < 5; ++j) {
            int k = spaces[j];
            if (state.marks[i] & num_bit(k)) {
                seismic_place_number(state, i % w, i / w, static_cast<char>(k));
                counts[k - 1]++;
                break;
            }
        }
    }

    for (int j = 0; j < 5; ++j) {
        int imax = -1;
        int cmax = -1;
        for (int k = 0; k < 5; ++k) {
            if (counts[k] > cmax) {
                imax = k;
                cmax = counts[k];
            }
        }
        spaces[j] = imax + 1;
        counts[imax] = -1;
    }

    for (int i = 0; i < s; ++i)
        state.grid[i] = static_cast<char>(spaces[state.grid[i] - 1]);

    return true;
}

bool seismic_gen_areas(State &state, Random rs) {
    int w = state.w;
    int h = state.h;
    int hs = (w - 1) * h;
    int ws = hs + w * (h - 1);

    std::vector<int> cells(static_cast<std::size_t>(w * h));
    std::vector<int> spaces;
    spaces.reserve(static_cast<std::size_t>(ws));

    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w - 1; ++x)
            spaces.push_back(y * w + x);

    for (int y = 0; y < h - 1; ++y)
        for (int x = 0; x < w; ++x)
            spaces.push_back(w * h + y * w + x);

    for (int i = 0; i < w * h; ++i) {
        assert(i == state.dsf.canonify(i));
        cells[i] = num_bit(state.grid[i]);
    }

    rs.shuffle(std::span<int>(spaces));

    for (int sp : spaces) {
        int i1 = sp % (w * h);
        int i2 = (sp >= w * h) ? (i1 + w) : (i1 + 1);

        int c1 = cells[state.dsf.canonify(i1)];
        int c2 = cells[state.dsf.canonify(i2)];

        if (c1 & c2)
            continue;

        int c = c1 | c2;
        state.dsf.merge(i1, i2);
        cells[state.dsf.canonify(i1)] |= c;
    }

    for (int i = 0; i < w * h; ++i) {
        if (cells[state.dsf.canonify(i)] != area_bits(state.dsf.component_size(i)))
            return false;
    }

    return true;
}

bool seismic_gen_clues(State &state, Random rs, int diff) {
    int s = state.w * state.h;
    std::vector<int> spaces(static_cast<std::size_t>(s));
    for (int i = 0; i < s; ++i)
        spaces[i] = i;

    rs.shuffle(std::span<int>(spaces));
    Grid2D<char> saved_grid = state.grid;

    for (int i : spaces) {
        state.grid[i] = 0;
        int status = seismic_solve_game(state, diff);
        state.grid = saved_grid;

        if (status != -1) {
            state.grid[i] = 0;
            saved_grid[i] = 0;
        }
    }

    return true;
}

bool seismic_gen_diff(const State &state, int diff) {
    State solved = state;
    if (seismic_solve_game(solved, diff) == -1)
        return false;

    if (diff <= 0)
        return true;

    State easier = state;
    if (seismic_solve_game(easier, diff - 1) != -1)
        return false;

    return true;
}

bool seismic_gen_puzzle(State &state, Random rs, int diff) {
    if (state.mode == MODE_TECTONIC && !tectonic_gen_numbers(state, rs))
        return false;
    if (state.mode == MODE_SEISMIC && !seismic_gen_numbers(state, rs))
        return false;
    if (!seismic_gen_areas(state, rs))
        return false;
    if (!seismic_gen_clues(state, rs, diff))
        return false;
    if (!seismic_gen_diff(state, diff))
        return false;
    return true;
}

int seismic_read_desc(const Params &params, std::string_view desc,
                      std::unique_ptr<State> &retstate) {
    int w = params.w;
    int h = params.h;
    int hs = (w - 1) * h;
    int ws = hs + w * (h - 1);
    int valid = DESC_VALID;

    std::string dstr(desc);
    const char *p = dstr.c_str();
    std::vector<bool> walls(static_cast<std::size_t>(ws), false);
    auto state = std::make_unique<State>(w, h, params.mode);

    int erun = 0, wrun = 0;
    for (int i = 0; i < ws; ++i) {
        if (erun == 0 && wrun == 0) {
            if (std::isdigit(static_cast<unsigned char>(*p))) {
                wrun = std::atoi(p);
                while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
            } else if (*p >= 'a' && *p <= 'y') {
                erun = *p - 'a' + 1;
                wrun = 1;
                ++p;
            } else if (*p == 'z') {
                erun = 'z' - 'a' + 1;
                ++p;
            } else {
                valid = DESC_INVALID_WALLS;
            }
        }
        if (erun > 0) {
            walls[i] = false;
            --erun;
        } else if (erun == 0 && wrun > 0) {
            walls[i] = true;
            --wrun;
        }
    }

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w - 1; ++x) {
            int i = y * (w - 1) + x;
            if (!walls[i])
                state->dsf.merge(y * w + x, y * w + x + 1);
        }
    }

    for (int y = 0; y < h - 1; ++y) {
        for (int x = 0; x < w; ++x) {
            int i = hs + y * w + x;
            if (!walls[i])
                state->dsf.merge(y * w + x, (y + 1) * w + x);
        }
    }

    if (*p) ++p;
    erun = 0;
    for (int i = 0; i < w * h; ++i) {
        char c = 0;
        if (erun == 0) {
            if (*p) {
                c = *p++;
                if (c >= 'a' && c <= 'z')
                    erun = c - 'a' + 1;
            } else {
                c = 'S';
            }
        }

        if (erun > 0) {
            c = 'S';
            --erun;
        }

        if (c >= '1' && c <= '9') {
            state->grid[i] = static_cast<char>(c - '0');
            state->flags[i] = FM_FIXED;
        } else {
            state->grid[i] = 0;
            state->flags[i] = 0;
        }
    }

    retstate = std::move(state);
    return valid;
}

} // namespace

class SeismicGame final : public Game {
public:
    const char *name() const override { return "Seismic"; }
    const char *winhelp_topic() const override { return "games.seismic"; }
    const char *htmlhelp_topic() const override { return "seismic"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool has_request_keys() const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    bool wants_statusbar() const override { return false; }
    bool is_timed() const override { return false; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        const auto &p = kPresets[kDefaultPreset];
        return std::make_unique<Params>(p.w, p.h, p.diff, p.mode);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(kPresets.size());
        for (const auto &p : kPresets) {
            std::string title = std::string(p.mode == MODE_SEISMIC ? "Seismic" : "Tectonic") +
                                ": " + std::to_string(p.w) + "x" + std::to_string(p.h) +
                                " " + kDiffNames[p.diff];
            out.push_back({std::move(title),
                           std::make_unique<Params>(p.w, p.h, p.diff, p.mode)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();

        params.w = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            params.h = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        } else {
            params.h = params.w;
        }

        if (*p == 'T') {
            params.mode = MODE_TECTONIC;
            ++p;
        }

        if (*p == 'd') {
            ++p;
            params.diff = DIFFCOUNT + 1;
            if (*p) {
                for (int i = 0; i < DIFFCOUNT; ++i) {
                    if (*p == kDiffChars[i])
                        params.diff = i;
                }
                ++p;
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &params = static_cast<const Params &>(gp);
        std::string out = std::to_string(params.w) + "x" + std::to_string(params.h);
        if (params.mode == MODE_TECTONIC)
            out.push_back('T');
        if (full) {
            out.push_back('d');
            out.push_back(kDiffChars[params.diff]);
        }
        return out;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
            ConfigField::choices("Game mode", ":Seismic:Tectonic", p.mode),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[2].selected,
            cfg[3].selected);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < 4 || p.h < 4)
            return "Width and height must be at least 4";
        if (p.diff >= DIFFCOUNT)
            return "Unknown difficulty rating";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        int w = params.w;
        int h = params.h;
        int diff = params.diff;
        int hs = (w - 1) * h;
        int ws = hs + w * (h - 1);

        State state(w, h, params.mode);
        do {
            state.grid.fill(0);
            state.dsf.reinit();
        } while (!seismic_gen_puzzle(state, rs, diff));

        std::vector<bool> walls;
        walls.reserve(static_cast<std::size_t>(ws));
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w - 1; ++x)
                walls.push_back(state.dsf.canonify(y * w + x) !=
                                state.dsf.canonify(y * w + x + 1));

        for (int y = 0; y < h - 1; ++y)
            for (int x = 0; x < w; ++x)
                walls.push_back(state.dsf.canonify(y * w + x) !=
                                state.dsf.canonify((y + 1) * w + x));

        std::string ret;
        ret.reserve(static_cast<std::size_t>(ws + w * h));

        int erun = 0, wrun = 0;
        for (int i = 0; i < ws; ++i) {
            if (!walls[i] && wrun > 0) {
                ret += std::to_string(wrun);
                wrun = 0;
                erun = 0;
            } else if (walls[i] && erun > 0) {
                ret.push_back(static_cast<char>('a' + erun - 1));
                erun = 0;
                wrun = -1;
            }

            if (!walls[i])
                ++erun;
            else
                ++wrun;
        }
        if (wrun > 0)
            ret += std::to_string(wrun);
        if (erun > 0)
            ret.push_back(static_cast<char>('a' + erun - 1));

        ret.push_back(',');

        erun = 0;
        for (int i = 0; i < w * h; ++i) {
            char c = state.grid[i];
            if (erun > 0 && c != 0) {
                while (erun >= 26) {
                    ret.push_back('z');
                    erun -= 26;
                }
                if (erun > 0)
                    ret.push_back(static_cast<char>('a' + erun - 1));
                erun = 0;
            }
            if (c > 0)
                ret.push_back(static_cast<char>('0' + c));
            else
                ++erun;
        }
        while (erun >= 26) {
            ret.push_back('z');
            erun -= 26;
        }
        if (erun > 0)
            ret.push_back(static_cast<char>('a' + erun - 1));

        return ret;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        int s = params.w * params.h;
        std::unique_ptr<State> state;

        int valid = seismic_read_desc(params, desc, state);
        if (valid == DESC_VALID) {
            for (int i = 0; i < s; ++i) {
                int size = state->dsf.component_size(i);
                if (size > 9)
                    valid = DESC_INVALID_REGION;
                if (state->grid[i] > size)
                    valid = DESC_INVALID_CLUESIZE;
            }
        }

        if (valid == DESC_INVALID_WALLS)
            return "Region description contains invalid characters";
        if (valid == DESC_INVALID_REGION)
            return "A region is too large";
        if (valid == DESC_INVALID_CLUESIZE)
            return "A clue is too large";
        return nullptr;
    }

    std::vector<KeyLabel> request_keys(const GameParams &gp) const override {
        const auto &params = static_cast<const Params &>(gp);
        int n = (params.mode == MODE_TECTONIC) ? 5 : 9;
        std::vector<KeyLabel> keys;
        keys.reserve(static_cast<std::size_t>(n + 1));
        for (int i = 0; i < n; ++i)
            keys.push_back({std::nullopt, '1' + i});
        keys.push_back({std::nullopt, '\b'});
        return keys;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        std::unique_ptr<State> state;
        seismic_read_desc(params, desc, state);
        return state;
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *, const char **) const override {
        const auto &state = static_cast<const State &>(gs);
        int s = state.w * state.h;
        State solved = state;
        seismic_solve_game(solved, DIFFCOUNT);

        std::string ret;
        ret.reserve(static_cast<std::size_t>(s + 1));
        ret.push_back('S');
        for (int i = 0; i < s; ++i)
            ret.push_back(solved.grid[i] == 0 ? '-' : static_cast<char>('0' + solved.grid[i]));
        return ret;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.w, h = state.h;
        std::string ret;
        ret.reserve(static_cast<std::size_t>((w * 2 + 2) * (h * 2 + 1)));

        ret.push_back('+');
        for (int x = 0; x < w; ++x) {
            ret.push_back('-');
            ret.push_back('+');
        }
        ret.push_back('\n');

        for (int y = 0; y < h; ++y) {
            ret.push_back('|');
            for (int x = 0; x < w; ++x) {
                char c = state.grid(x, y);
                ret.push_back(c > 0 ? static_cast<char>(c + '0') : '.');
                ret.push_back(x == w - 1 ||
                              state.dsf.canonify(y * w + x) !=
                              state.dsf.canonify(y * w + x + 1)
                              ? '|' : ' ');
            }
            ret.push_back('\n');

            ret.push_back('+');
            for (int x = 0; x < w; ++x) {
                ret.push_back(y == h - 1 ||
                              state.dsf.canonify(y * w + x) !=
                              state.dsf.canonify((y + 1) * w + x)
                              ? '-' : ' ');
                ret.push_back('+');
            }
            ret.push_back('\n');
        }
        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        return std::make_unique<UI>();
    }

    const char *current_key_label(const GameUI &gui, const GameState &, int button) const override {
        const auto &ui = static_cast<const UI &>(gui);
        if (ui.cshow && button == CURSOR_SELECT)
            return ui.cpencil ? "Ink" : "Pencil";
        return "";
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int ox, int oy, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int w = state.w;
        int h = state.h;
        int tilesize = ds.tilesize;

        int gx = (ox - tilesize / 2) / tilesize;
        int gy = (oy - tilesize / 2) / tilesize;
        int hx = ui.hx;
        int hy = ui.hy;

        button &= ~MOD_MASK;

        if (gx >= 0 && gx < w && gy >= 0 && gy < h) {
            if (button == LEFT_BUTTON) {
                if (hx != gx || hy != gy) {
                    ui.hx = gx;
                    ui.hy = gy;
                    ui.cpencil = false;
                    ui.cshow = true;
                } else if (!ui.cshow) {
                    ui.cpencil = false;
                    ui.cshow = true;
                } else if (!ui.cpencil && state.grid(gx, gy) == 0) {
                    ui.cpencil = true;
                } else {
                    ui.cshow = false;
                }

                if (state.flags(gx, gy) & FM_FIXED)
                    ui.cshow = false;

                ui.ckey = false;
                return MoveResult::ui_update();
            } else if (button == RIGHT_BUTTON) {
                if (!ui.cshow || !ui.cpencil || hx != gx || hy != gy) {
                    ui.hx = gx;
                    ui.hy = gy;
                    ui.cpencil = true;
                    ui.cshow = true;
                } else {
                    ui.cshow = false;
                }

                if (state.grid(gx, gy) != 0)
                    ui.cshow = false;

                ui.ckey = false;
                return MoveResult::ui_update();
            }
        }

        if (IS_CURSOR_MOVE(button)) {
            move_cursor(button, &ui.hx, &ui.hy, w, h, false, nullptr);
            ui.cshow = ui.ckey = true;
            return MoveResult::ui_update();
        }

        if (ui.cshow && button == CURSOR_SELECT) {
            ui.cpencil = !ui.cpencil;
            ui.ckey = true;
            return MoveResult::ui_update();
        }

        if (ui.cshow &&
            ((button >= '1' && button <= '9') ||
             button == CURSOR_SELECT2 || button == '\b' || button == '0')) {
            char c = (button >= '1' && button <= '9') ? static_cast<char>(button - '0') : 0;

            if (c > state.dsf.component_size(hy * w + hx))
                return MoveResult::none();
            if (ui.cpencil && state.grid(hx, hy) != 0)
                return MoveResult::none();
            if (!ui.cpencil && state.grid(hx, hy) == c)
                return MoveResult::none();
            if (state.flags(hx, hy) & FM_FIXED)
                return MoveResult::none();

            std::string mv;
            mv.push_back(ui.cpencil ? 'P' : 'R');
            mv += std::to_string(hx) + "," + std::to_string(hy) + ",";
            mv.push_back(c != 0 ? static_cast<char>('0' + c) : '-');

            if (!ui.ckey && !ui.cpencil)
                ui.cshow = false;

            return MoveResult::move(std::move(mv));
        }

        if (button == 'M' || button == 'm') {
            bool found = false;
            for (int i = 0; i < w * h; ++i) {
                if (state.grid[i] == 0 &&
                    state.marks[i] != area_bits(state.dsf.component_size(i))) {
                    found = true;
                    break;
                }
            }
            if (found)
                return MoveResult::move("M");
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move) const override {
        const auto &oldstate = static_cast<const State &>(gs);
        int w = oldstate.w;
        int h = oldstate.h;
        if (move.empty())
            return nullptr;

        std::string mstr(move);
        int x = 0, y = 0;
        char c = 0;

        if ((mstr[0] == 'P' || mstr[0] == 'R') &&
            std::sscanf(mstr.c_str() + 1, "%d,%d,%c", &x, &y, &c) == 3 &&
            x >= 0 && x < w && y >= 0 && y < h &&
            ((c >= '1' && c <= '9') || c == '-')) {
            if (oldstate.flags(x, y) & FM_FIXED)
                return nullptr;

            auto state = std::make_unique<State>(oldstate);
            if (mstr[0] == 'R') {
                state->grid(x, y) = (c == '-') ? 0 : static_cast<char>(c - '0');
            } else {
                if (c == '-')
                    state->marks(x, y) = 0;
                else
                    state->marks(x, y) ^= num_bit(c - '0');
            }

            if (seismic_validate_game(*state) == STATUS_COMPLETE)
                state->completed = true;
            return state;
        }

        if (mstr[0] == 'S') {
            auto state = std::make_unique<State>(oldstate);
            const char *p = mstr.c_str() + 1;
            int i = 0;
            while (*p && i < w * h) {
                if (!(state->flags[i] & FM_FIXED)) {
                    char ch = *p;
                    state->grid[i] = (ch >= '1' && ch <= '9') ? static_cast<char>(ch - '0') : 0;
                }
                ++p;
                ++i;
            }
            state->completed = (seismic_validate_game(*state) == STATUS_COMPLETE);
            state->cheated = state->completed;
            return state;
        }

        if (mstr[0] == 'M') {
            auto state = std::make_unique<State>(oldstate);
            for (int i = 0; i < w * h; ++i) {
                if (state->grid[i] == 0)
                    state->marks[i] = area_bits(state->dsf.component_size(i));
            }
            return state;
        }

        return nullptr;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        if (ui.cshow) {
            *x = static_cast<int>((ui.hx + 0.5) * ds.tilesize);
            *y = static_cast<int>((ui.hy + 0.5) * ds.tilesize);
            *w = *h = ds.tilesize;
        }
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *,
                      int &x, int &y) const override {
        const auto &params = static_cast<const Params &>(gp);
        x = (params.w + 1) * tilesize;
        y = (params.h + 1) * tilesize;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, COL_HIGHLIGHT, COL_LOWLIGHT);
        ret[COL_BORDER] = {0.0f, 0.0f, 0.0f};
        ret[COL_NUM_FIXED] = {0.0f, 0.0f, 0.0f};
        ret[COL_NUM_GUESS] = {0.0f, 0.5f, 0.0f};
        ret[COL_NUM_ERROR] = {1.0f, 0.0f, 0.0f};
        ret[COL_NUM_PENCIL] = {0.0f, 0.5f, 0.5f};
        ret[COL_ERRORDIST] = {1.0f, 0.0f, 0.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &) const override {
        return std::make_unique<DrawState>();
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float flashtime) const override {
        const auto &ds = static_cast<const DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        int w = state.w;
        int h = state.h;
        int tilesize = ds.tilesize;
        bool cshow = ui.cshow;
        char buf[2] = {0, '\0'};

        int flash = -1;
        if (flashtime > 0.0f) {
            flash = static_cast<int>(flashtime / kFlashFrame) % 3;
            cshow = false;
        }

        dr.rect(0, 0, (w + 1) * tilesize, (h + 1) * tilesize, COL_BACKGROUND);
        dr.update(0, 0, (w + 1) * tilesize, (h + 1) * tilesize);

        dr.rect(static_cast<int>(0.5 * tilesize) - kGridExtra * 2,
                static_cast<int>(0.5 * tilesize) - kGridExtra * 2,
                w * tilesize + kGridExtra * 2,
                h * tilesize + kGridExtra * 2,
                COL_BORDER);

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int i1 = y * w + x;
                char c = state.grid[i1];
                int p = state.marks[i1];

                int color;
                if (flash == -1) {
                    color = COL_BACKGROUND;
                    if (cshow && !ui.cpencil && ui.hx == x && ui.hy == y)
                        color = COL_HIGHLIGHT;
                } else {
                    color = ((x + y) % 3 == flash) ? COL_BACKGROUND :
                            ((x + y + 1) % 3 == flash) ? COL_LOWLIGHT : COL_HIGHLIGHT;
                }

                int tx = static_cast<int>((x + 0.5) * tilesize);
                int ty = static_cast<int>((y + 0.5) * tilesize);
                int cx = tx, cy = ty;
                int cw = tilesize - 1;
                int ch = tilesize - 1;

                if (x == 0 || state.dsf.canonify(i1) != state.dsf.canonify(y * w + x - 1)) {
                    cx += kGridExtra;
                    cw -= kGridExtra;
                }
                if (x == w - 1 || state.dsf.canonify(i1) != state.dsf.canonify(y * w + x + 1))
                    cw -= kGridExtra * 2;
                if (y == 0 || state.dsf.canonify(i1) != state.dsf.canonify((y - 1) * w + x)) {
                    cy += kGridExtra;
                    ch -= kGridExtra;
                }
                if (y == h - 1 || state.dsf.canonify(i1) != state.dsf.canonify((y + 1) * w + x))
                    ch -= kGridExtra * 2;

                dr.rect(cx, cy, cw, ch, color);

                if (cshow && ui.cpencil && ui.hx == x && ui.hy == y) {
                    std::array<int, 6> coords = {
                        cx, cy,
                        cx + tilesize / 2, cy,
                        cx, cy + tilesize / 2
                    };
                    dr.polygon(coords, COL_LOWLIGHT, COL_LOWLIGHT);
                }

                if (x > 0 && y > 0 &&
                    state.dsf.canonify(i1) != state.dsf.canonify((y - 1) * w + x - 1))
                    dr.rect(1 + tx - kGridExtra, 1 + ty - kGridExtra,
                            kGridExtra, kGridExtra, COL_BORDER);
                if (x + 1 < w && y > 0 &&
                    state.dsf.canonify(i1) != state.dsf.canonify((y - 1) * w + x + 1))
                    dr.rect(tx + tilesize - 2 * kGridExtra, 1 + ty - kGridExtra,
                            kGridExtra, kGridExtra, COL_BORDER);
                if (x > 0 && y + 1 < h &&
                    state.dsf.canonify(i1) != state.dsf.canonify((y + 1) * w + x - 1))
                    dr.rect(1 + tx - kGridExtra, ty + tilesize - 2 * kGridExtra,
                            kGridExtra, kGridExtra, COL_BORDER);
                if (x + 1 < w && y + 1 < h &&
                    state.dsf.canonify(i1) != state.dsf.canonify((y + 1) * w + x + 1))
                    dr.rect(tx + tilesize - 2 * kGridExtra, ty + tilesize - 2 * kGridExtra,
                            kGridExtra, kGridExtra, COL_BORDER);

                if (c == 0) {
                    int nhints = 0;
                    for (int i = 0; i < 9; ++i)
                        if (p & (1 << i)) ++nhints;

                    int hw = 1;
                    while (hw * hw < nhints) ++hw;
                    if (hw < 3) hw = 3;
                    int hh = (nhints + hw - 1) / hw;
                    if (hh < 2) hh = 2;
                    int hmax = std::max(hw, hh);
                    int fontsz = tilesize / (hmax * (11 - hmax) / 8);

                    for (int i = 0, j = 0; i < 9; ++i) {
                        if (p & (1 << i)) {
                            int phx = j % hw, phy = j / hw;
                            buf[0] = static_cast<char>(i + '1');
                            dr.text(cx + (4 * phx + 3) * tilesize / (4 * hw + 2),
                                    cy + (4 * phy + 3) * tilesize / (4 * hh + 2),
                                    FONT_VARIABLE, fontsz,
                                    ALIGN_VCENTRE | ALIGN_HCENTRE, COL_NUM_PENCIL, buf);
                            ++j;
                        }
                    }
                } else {
                    int text_col = (state.flags[i1] & FM_FIXED) ? COL_NUM_FIXED :
                                   (state.flags[i1] & FM_ERRORMASK) ? COL_NUM_ERROR :
                                   COL_NUM_GUESS;
                    buf[0] = static_cast<char>(c + '0');
                    dr.text((x + 1) * tilesize, (y + 1) * tilesize,
                            FONT_VARIABLE, tilesize / 2,
                            ALIGN_HCENTRE | ALIGN_VCENTRE, text_col, buf);
                }
            }
        }
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        if (!oldstate.completed && newstate.completed &&
            !oldstate.cheated && !newstate.cheated)
            return kFlashTime;
        return 0.0f;
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }

    bool timing_state(const GameState &, GameUI *) const override {
        return true;
    }

    void print_size(const GameParams &gp, const GameUI *ui,
                    float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, kPrintSquareSize, ui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *, int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        int w = state.w;
        int h = state.h;
        int ink = print_mono_colour(dr.raw(), 0);
        int line = print_grey_colour(dr.raw(), 0.90f);
        char buf[2] = {0, '\0'};

        for (int x = 1; x < w; ++x)
            for (int y = 0; y < h; ++y)
                dr.line(static_cast<int>((x + 0.5) * tilesize),
                        static_cast<int>((y + 0.5) * tilesize),
                        static_cast<int>((x + 0.5) * tilesize),
                        static_cast<int>((y + 1.5) * tilesize), line);

        for (int x = 0; x < w; ++x)
            for (int y = 1; y < h; ++y)
                dr.line(static_cast<int>((x + 0.5) * tilesize),
                        static_cast<int>((y + 0.5) * tilesize),
                        static_cast<int>((x + 1.5) * tilesize),
                        static_cast<int>((y + 0.5) * tilesize), line);

        print_line_width(dr.raw(), tilesize / 30);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int i1 = y * w + x;

                if (x == 0)
                    dr.line(static_cast<int>((x + 0.5) * tilesize),
                            static_cast<int>((y + 0.5) * tilesize),
                            static_cast<int>((x + 0.5) * tilesize),
                            static_cast<int>((y + 1.5) * tilesize), ink);

                if (x == w - 1 || state.dsf.canonify(i1) != state.dsf.canonify(y * w + x + 1))
                    dr.line(static_cast<int>((x + 1.5) * tilesize),
                            static_cast<int>((y + 0.5) * tilesize),
                            static_cast<int>((x + 1.5) * tilesize),
                            static_cast<int>((y + 1.5) * tilesize), ink);

                if (y == 0)
                    dr.line(static_cast<int>((x + 0.5) * tilesize),
                            static_cast<int>((y + 0.5) * tilesize),
                            static_cast<int>((x + 1.5) * tilesize),
                            static_cast<int>((y + 0.5) * tilesize), ink);

                if (y == h - 1 || state.dsf.canonify(i1) != state.dsf.canonify((y + 1) * w + x))
                    dr.line(static_cast<int>((x + 0.5) * tilesize),
                            static_cast<int>((y + 1.5) * tilesize),
                            static_cast<int>((x + 1.5) * tilesize),
                            static_cast<int>((y + 1.5) * tilesize), ink);

                if (state.grid[i1] > 0) {
                    buf[0] = static_cast<char>(state.grid[i1] + '0');
                    dr.text((x + 1) * tilesize, (y + 1) * tilesize,
                            FONT_VARIABLE, tilesize / 2,
                            ALIGN_HCENTRE | ALIGN_VCENTRE, ink, buf);
                }
            }
        }
    }
};

} // namespace puzzles::seismic_game

PUZZLES_REGISTER_GAME(seismic, puzzles::seismic_game::SeismicGame)

#ifdef STANDALONE_SOLVER

namespace {

const char *quis = nullptr;

[[noreturn]] void usage_exit(const char *msg) {
    if (msg)
        std::fprintf(stderr, "%s: %s\n", quis, msg);
    std::fprintf(stderr,
                 "Usage: %s [-v] [--seed SEED] <params> | [game_id [game_id ...]]\n",
                 quis);
    std::exit(1);
}

} // namespace

int main(int argc, char *argv[]) {
    using namespace puzzles;
    using namespace puzzles::seismic_game;

    SeismicGame game;
    std::time_t seed = std::time(nullptr);
    std::unique_ptr<GameParams> params;
    char *id = nullptr;
    char *desc = nullptr;

    quis = argv[0];

    while (--argc > 0) {
        char *p = *++argv;
        if (std::strcmp(p, "--seed") == 0) {
            if (argc == 0)
                usage_exit("--seed needs an argument");
            seed = static_cast<std::time_t>(std::atoi(*++argv));
            --argc;
        } else if (std::strcmp(p, "-v") == 0) {
            solver_verbose = true;
        } else if (*p == '-') {
            usage_exit("unrecognised option");
        } else {
            id = p;
        }
    }

    if (id) {
        desc = std::strchr(id, ':');
        if (desc)
            *desc++ = '\0';

        params = game.default_params();
        game.decode_params(*params, id);
        if (const char *err = game.validate_params(*params, true)) {
            std::fprintf(stderr, "Parameters are invalid\n");
            std::fprintf(stderr, "%s: %s", argv[0], err);
            return 1;
        }
    }

    if (!desc) {
        random_state *rs = random_new(reinterpret_cast<const char *>(&seed),
                                      static_cast<int>(sizeof(std::time_t)));
        if (!params)
            params = game.default_params();
        std::string enc = game.encode_params(*params, true);
        std::printf("Generating puzzle with parameters %s\n", enc.c_str());

        std::optional<std::string> aux;
        std::string desc_gen = game.new_desc(*params, Random(rs), aux, false);
        random_free(rs);

        if (!solver_verbose) {
            auto st = game.new_game(nullptr, *params, desc_gen);
            std::string fmt = game.text_format(*st);
            std::fputs(fmt.c_str(), stdout);
        }

        std::printf("Game ID: %s\n", desc_gen.c_str());
    } else {
        if (const char *err = game.validate_desc(*params, desc)) {
            std::fprintf(stderr, "Description is invalid\n");
            std::fprintf(stderr, "%s", err);
            return 1;
        }

        auto gs = game.new_game(nullptr, *params, desc);
        auto &input = static_cast<State &>(*gs);
        int maxdiff = seismic_solve_game(input, DIFFCOUNT);

        std::string fmt = game.text_format(input);
        std::fputs(fmt.c_str(), stdout);
        if (maxdiff < 0)
            std::printf("No solution found.\n");
        else
            std::printf("Difficulty: %s\n", kDiffNames[maxdiff]);
    }

    return 0;
}

#endif
