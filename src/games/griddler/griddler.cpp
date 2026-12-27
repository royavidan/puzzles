/*
 * griddler.cpp: Multi-colour Nonogram / Griddler puzzle.
 *
 * Rectangular grid with 1-6 colours and tiered Easy / Normal / Hard
 * difficulty levels. Adjacent runs of the same colour require at least
 * one empty cell between them; runs of different colours may touch.
 */

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "puzzles/game.hpp"
#include "puzzles/grid2d.hpp"

namespace puzzles::griddler_game {

constexpr int kMaxColours = 5;
constexpr int kMinDim = 3;
constexpr int kMaxDim = 30;

enum {
    DIFF_EASY = 0,
    DIFF_NORMAL = 1,
    DIFF_HARD = 2,
    DIFF_COUNT = 3
};

constexpr const char *kDiffNames[DIFF_COUNT] = {"Easy", "Normal", "Hard"};
constexpr const char *kDiffConfig = ":Easy:Normal:Hard";
constexpr char kDiffChars[DIFF_COUNT] = {'e', 'n', 'h'};

/* Cell states */
constexpr std::uint8_t CELL_UNKNOWN = 0;
constexpr std::uint8_t CELL_EMPTY = 1;
constexpr std::uint8_t CELL_COLOUR_BASE = 2; /* colour c (1..kMaxColours) => 2 + (c - 1) */

inline bool is_colour_cell(std::uint8_t v) { return v >= CELL_COLOUR_BASE; }
inline int cell_colour(std::uint8_t v) { return static_cast<int>(v - CELL_COLOUR_BASE) + 1; }
inline std::uint8_t make_colour_cell(int c) { return static_cast<std::uint8_t>(CELL_COLOUR_BASE + (c - 1)); }

/* Colour palette indices */
enum {
    COL_BACKGROUND = 0,
    COL_EMPTY,
    COL_UNKNOWN,
    COL_GRID,
    COL_GRID_BOLD,
    COL_TEXT,
    COL_CLUE_TEXT_LIGHT,
    COL_CLUE_TEXT_DARK,
    COL_ERROR,
    COL_CURSOR,
    COL_PALETTE_SEL,
    COL_C1,
    COL_C2,
    COL_C3,
    COL_C4,
    COL_C5,
    NCOLOURS
};

struct Clue {
    int len = 0;
    int colour = 1; /* 1..ncolours */
    bool operator==(const Clue &) const = default;
};

struct Params final : public GameParams {
    int w = 10;
    int h = 10;
    int ncolours = 1;
    int diff = DIFF_NORMAL;

    Params() = default;
    Params(int w_, int h_, int nc_, int d_) : w(w_), h(h_), ncolours(nc_), diff(d_) {}

    std::unique_ptr<GameParams> clone() const override {
        return std::make_unique<Params>(*this);
    }
};

struct PresetSpec {
    int w, h, ncolours, diff;
};

constexpr PresetSpec kPresets[] = {
    { 5,  5, 1, DIFF_EASY},
    { 8,  8, 1, DIFF_EASY},
    {10, 10, 1, DIFF_EASY},
    {10, 10, 1, DIFF_NORMAL}, /* default (index 3) */
    {10, 10, 1, DIFF_HARD},
    {10, 10, 2, DIFF_NORMAL},
    {15, 15, 1, DIFF_NORMAL},
    {15, 15, 1, DIFF_HARD},
    {15, 15, 2, DIFF_NORMAL},
    {15, 15, 2, DIFF_HARD},
    {20, 20, 2, DIFF_NORMAL},
    {25, 20, 1, DIFF_NORMAL},
    {25, 20, 2, DIFF_HARD},
    {25, 25, 1, DIFF_HARD},
};
constexpr std::size_t kDefaultPreset = 3;

struct Common {
    int w = 0;
    int h = 0;
    int ncolours = 2;
    int diff = DIFF_NORMAL;
    std::vector<std::vector<Clue>> cols; /* size w */
    std::vector<std::vector<Clue>> rows; /* size h */
    int max_col_clues = 1;
    int max_row_clues = 1;
};

struct State final : public GameState {
    std::shared_ptr<const Common> common;
    Grid2D<std::uint8_t> grid;
    bool completed = false;
    bool cheated = false;

    std::unique_ptr<GameState> clone() const override {
        auto ret = std::make_unique<State>();
        ret->common = common;
        ret->grid = grid;
        ret->completed = completed;
        ret->cheated = cheated;
        return ret;
    }
};

struct UI final : public GameUI {
    int active_colour = 1; /* 1..ncolours, or 0 for empty, -1 for unknown */
    bool dragging = false;
    int drag_start_x = -1;
    int drag_start_y = -1;
    int drag_end_x = -1;
    int drag_end_y = -1;
    std::uint8_t drag_val = CELL_UNKNOWN;
    int cur_x = 0;
    int cur_y = 0;
    bool cur_visible = false;
};

struct DrawState final : public GameDrawState {
    int w = 0;
    int h = 0;
    int tilesize = 0;
    int ox = 0;
    int oy = 0;
    int clue_w = 0;
    int clue_h = 0;
    bool started = false;
    Grid2D<std::uint8_t> visible;
    std::vector<int> col_status; /* 0 = normal, 1 = done, 2 = error */
    std::vector<int> row_status;
    int last_active_colour = -99;
    int last_cur_x = -1;
    int last_cur_y = -1;
    bool last_cur_visible = false;
};

/* ----------------------------------------------------------------------
 * Helper: extract clues from a completed grid line
 */

std::vector<Clue> extract_line_clues(const std::vector<std::uint8_t> &line) {
    std::vector<Clue> out;
    int i = 0;
    int n = static_cast<int>(line.size());
    while (i < n) {
        if (!is_colour_cell(line[static_cast<std::size_t>(i)])) {
            ++i;
            continue;
        }
        int c = cell_colour(line[static_cast<std::size_t>(i)]);
        int j = i;
        while (j < n && line[static_cast<std::size_t>(j)] == line[static_cast<std::size_t>(i)])
            ++j;
        out.push_back(Clue{j - i, c});
        i = j;
    }
    return out;
}

/* ----------------------------------------------------------------------
 * Multi-colour line solver (Easy bounding + Normal exact DP)
 *
 * Bitmask representation per cell:
 *   bit 0 = CELL_EMPTY allowed
 *   bit c (1..ncolours) = colour c allowed
 */

enum class LineResult { NoChange, Changed, Contradiction };

/* Easy deduction: leftmost/rightmost overlap + completed-line cleanup. */
LineResult deduce_line_easy(std::vector<std::uint8_t> &masks,
                            const std::vector<Clue> &clues,
                            int ncolours) {
    const int n = static_cast<int>(masks.size());
    const int k = static_cast<int>(clues.size());
    bool changed = false;

    if (k == 0) {
        for (int i = 0; i < n; ++i) {
            if ((masks[static_cast<std::size_t>(i)] & 1u) == 0)
                return LineResult::Contradiction;
            if (masks[static_cast<std::size_t>(i)] != 1u) {
                masks[static_cast<std::size_t>(i)] = 1u;
                changed = true;
            }
        }
        return changed ? LineResult::Changed : LineResult::NoChange;
    }

    auto can_empty = [&](int i) { return (masks[static_cast<std::size_t>(i)] & 1u) != 0; };
    auto can_col = [&](int i, int c) { return (masks[static_cast<std::size_t>(i)] & (1u << c)) != 0; };

    /* Compute greedy earliest start for each clue (respecting current masks). */
    std::vector<int> earliest(static_cast<std::size_t>(k), 0);
    int pos = 0;
    for (int j = 0; j < k; ++j) {
        int L = clues[static_cast<std::size_t>(j)].len;
        int c = clues[static_cast<std::size_t>(j)].colour;
        if (j > 0 && clues[static_cast<std::size_t>(j - 1)].colour == c)
            ++pos;
        while (pos + L <= n) {
            bool ok = true;
            if (j > 0 && clues[static_cast<std::size_t>(j - 1)].colour == c && !can_empty(pos - 1))
                ok = false;
            for (int t = 0; ok && t < L; ++t) {
                if (!can_col(pos + t, c)) ok = false;
            }
            if (ok) break;
            ++pos;
        }
        if (pos + L > n)
            return LineResult::Contradiction;
        earliest[static_cast<std::size_t>(j)] = pos;
        pos += L;
    }

    /* Compute greedy latest end (exclusive) for each clue. */
    std::vector<int> latest(static_cast<std::size_t>(k), n);
    pos = n;
    for (int j = k - 1; j >= 0; --j) {
        int L = clues[static_cast<std::size_t>(j)].len;
        int c = clues[static_cast<std::size_t>(j)].colour;
        if (j + 1 < k && clues[static_cast<std::size_t>(j + 1)].colour == c)
            --pos;
        while (pos - L >= 0) {
            bool ok = true;
            if (j + 1 < k && clues[static_cast<std::size_t>(j + 1)].colour == c && !can_empty(pos))
                ok = false;
            for (int t = 0; ok && t < L; ++t) {
                if (!can_col(pos - L + t, c)) ok = false;
            }
            if (ok) break;
            --pos;
        }
        if (pos - L < 0)
            return LineResult::Contradiction;
        latest[static_cast<std::size_t>(j)] = pos;
        pos -= L;
    }

    /* Overlap deduction: any cell covered by both [earliest[j], earliest[j]+L)
     * and [latest[j]-L, latest[j]) MUST have colour c. */
    std::vector<std::uint8_t> reachable(static_cast<std::size_t>(n), 1u);
    for (int j = 0; j < k; ++j) {
        int L = clues[static_cast<std::size_t>(j)].len;
        int c = clues[static_cast<std::size_t>(j)].colour;
        int lo = earliest[static_cast<std::size_t>(j)];
        int hi = latest[static_cast<std::size_t>(j)];
        if (hi - lo < L)
            return LineResult::Contradiction;
        for (int i = lo; i < hi; ++i)
            reachable[static_cast<std::size_t>(i)] |= static_cast<std::uint8_t>(1u << c);
        int ov_l = hi - L;
        int ov_r = lo + L;
        for (int i = ov_l; i < ov_r; ++i) {
            std::uint8_t m = static_cast<std::uint8_t>(masks[static_cast<std::size_t>(i)] & (1u << c));
            if (m == 0)
                return LineResult::Contradiction;
            if (m != masks[static_cast<std::size_t>(i)]) {
                masks[static_cast<std::size_t>(i)] = m;
                changed = true;
            }
        }
    }

    /* Any cell outside the reachable range of a colour cannot be that colour. */
    for (int i = 0; i < n; ++i) {
        std::uint8_t m = static_cast<std::uint8_t>(masks[static_cast<std::size_t>(i)] & reachable[static_cast<std::size_t>(i)]);
        if (m == 0)
            return LineResult::Contradiction;
        if (m != masks[static_cast<std::size_t>(i)]) {
            masks[static_cast<std::size_t>(i)] = m;
            changed = true;
        }
    }

    /* Simple counting: if total fixed cells of colour c already equals sum of
     * clue lengths of colour c, eliminate colour c from all other cells. */
    for (int c = 1; c <= ncolours; ++c) {
        int needed = 0;
        for (const auto &cl : clues) {
            if (cl.colour == c) needed += cl.len;
        }
        int fixed = 0;
        int possible = 0;
        for (int i = 0; i < n; ++i) {
            if (masks[static_cast<std::size_t>(i)] == (1u << c)) ++fixed;
            if (masks[static_cast<std::size_t>(i)] & (1u << c)) ++possible;
        }
        if (fixed > needed || possible < needed)
            return LineResult::Contradiction;
        if (fixed == needed) {
            for (int i = 0; i < n; ++i) {
                if (masks[static_cast<std::size_t>(i)] != (1u << c) &&
                    (masks[static_cast<std::size_t>(i)] & (1u << c))) {
                    masks[static_cast<std::size_t>(i)] &= static_cast<std::uint8_t>(~(1u << c));
                    if (masks[static_cast<std::size_t>(i)] == 0)
                        return LineResult::Contradiction;
                    changed = true;
                }
            }
        } else if (possible == needed) {
            for (int i = 0; i < n; ++i) {
                if ((masks[static_cast<std::size_t>(i)] & (1u << c)) &&
                    masks[static_cast<std::size_t>(i)] != (1u << c)) {
                    masks[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(1u << c);
                    changed = true;
                }
            }
        }
    }

    return changed ? LineResult::Changed : LineResult::NoChange;
}

/* Normal deduction: exact multi-colour forward/backward DP line solver. */
LineResult deduce_line_dp(std::vector<std::uint8_t> &masks,
                          const std::vector<Clue> &clues,
                          int ncolours) {
    const int n = static_cast<int>(masks.size());
    const int k = static_cast<int>(clues.size());

    /* Prefix sums of cells that CANNOT be empty / CANNOT be colour c. */
    std::vector<int> bad_empty(static_cast<std::size_t>(n + 1), 0);
    std::array<std::vector<int>, kMaxColours + 1> bad_col;
    for (int c = 1; c <= ncolours; ++c)
        bad_col[static_cast<std::size_t>(c)].assign(static_cast<std::size_t>(n + 1), 0);

    for (int i = 0; i < n; ++i) {
        std::uint8_t m = masks[static_cast<std::size_t>(i)];
        bad_empty[static_cast<std::size_t>(i + 1)] = bad_empty[static_cast<std::size_t>(i)] + ((m & 1u) ? 0 : 1);
        for (int c = 1; c <= ncolours; ++c) {
            bad_col[static_cast<std::size_t>(c)][static_cast<std::size_t>(i + 1)] =
                bad_col[static_cast<std::size_t>(c)][static_cast<std::size_t>(i)] + ((m & (1u << c)) ? 0 : 1);
        }
    }

    auto all_empty = [&](int l, int r) {
        return bad_empty[static_cast<std::size_t>(r)] - bad_empty[static_cast<std::size_t>(l)] == 0;
    };
    auto can_empty = [&](int i) { return (masks[static_cast<std::size_t>(i)] & 1u) != 0; };
    auto all_col = [&](int c, int l, int r) {
        const auto &bc = bad_col[static_cast<std::size_t>(c)];
        return bc[static_cast<std::size_t>(r)] - bc[static_cast<std::size_t>(l)] == 0;
    };

    const std::size_t stride = static_cast<std::size_t>(n + 1);
    std::vector<std::uint8_t> fwd(static_cast<std::size_t>(k + 1) * stride, 0);
    std::vector<std::uint8_t> bwd(static_cast<std::size_t>(k + 1) * stride, 0);
    auto F = [&](int j, int i) -> std::uint8_t & { return fwd[static_cast<std::size_t>(j) * stride + static_cast<std::size_t>(i)]; };
    auto B = [&](int j, int i) -> std::uint8_t & { return bwd[static_cast<std::size_t>(j) * stride + static_cast<std::size_t>(i)]; };

    /* Forward DP: F(j, i) = can clues[0..j-1] fit in [0, i). */
    for (int i = 0; i <= n; ++i)
        F(0, i) = all_empty(0, i) ? 1 : 0;

    for (int j = 1; j <= k; ++j) {
        int L = clues[static_cast<std::size_t>(j - 1)].len;
        int c = clues[static_cast<std::size_t>(j - 1)].colour;
        bool same_prev = (j >= 2 && clues[static_cast<std::size_t>(j - 2)].colour == c);
        for (int i = 1; i <= n; ++i) {
            std::uint8_t ok = 0;
            if (can_empty(i - 1) && F(j, i - 1))
                ok = 1;
            if (!ok && i >= L && all_col(c, i - L, i)) {
                int s = i - L;
                if (j == 1) {
                    if (all_empty(0, s)) ok = 1;
                } else if (same_prev) {
                    if (s >= 1 && can_empty(s - 1) && F(j - 1, s - 1)) ok = 1;
                } else {
                    if (F(j - 1, s)) ok = 1;
                }
            }
            F(j, i) = ok;
        }
    }

    if (!F(k, n))
        return LineResult::Contradiction;

    /* Backward DP: B(j, i) = can clues[j..k-1] fit in [i, n). */
    for (int i = 0; i <= n; ++i)
        B(k, i) = all_empty(i, n) ? 1 : 0;

    for (int j = k - 1; j >= 0; --j) {
        int L = clues[static_cast<std::size_t>(j)].len;
        int c = clues[static_cast<std::size_t>(j)].colour;
        bool same_next = (j + 1 < k && clues[static_cast<std::size_t>(j + 1)].colour == c);
        for (int i = n - 1; i >= 0; --i) {
            std::uint8_t ok = 0;
            if (can_empty(i) && B(j, i + 1))
                ok = 1;
            if (!ok && i + L <= n && all_col(c, i, i + L)) {
                int e = i + L;
                if (j == k - 1) {
                    if (all_empty(e, n)) ok = 1;
                } else if (same_next) {
                    if (e < n && can_empty(e) && B(j + 1, e + 1)) ok = 1;
                } else {
                    if (B(j + 1, e)) ok = 1;
                }
            }
            B(j, i) = ok;
        }
    }

    std::vector<std::uint8_t> possible(static_cast<std::size_t>(n), 0);

    /* Empty possibilities */
    for (int i = 0; i < n; ++i) {
        if (!can_empty(i)) continue;
        for (int j = 0; j <= k; ++j) {
            if (F(j, i) && B(j, i + 1)) {
                possible[static_cast<std::size_t>(i)] |= 1u;
                break;
            }
        }
    }

    /* Colour possibilities via difference arrays */
    std::array<std::vector<int>, kMaxColours + 1> diff_arr;
    for (int c = 1; c <= ncolours; ++c)
        diff_arr[static_cast<std::size_t>(c)].assign(static_cast<std::size_t>(n + 1), 0);

    for (int j = 0; j < k; ++j) {
        int L = clues[static_cast<std::size_t>(j)].len;
        int c = clues[static_cast<std::size_t>(j)].colour;
        bool same_prev = (j > 0 && clues[static_cast<std::size_t>(j - 1)].colour == c);
        bool same_next = (j + 1 < k && clues[static_cast<std::size_t>(j + 1)].colour == c);
        auto &da = diff_arr[static_cast<std::size_t>(c)];

        for (int s = 0; s + L <= n; ++s) {
            if (!all_col(c, s, s + L)) continue;
            bool left_ok = (j == 0) ? all_empty(0, s)
                           : (same_prev ? (s >= 1 && can_empty(s - 1) && F(j, s - 1)) : F(j, s));
            if (!left_ok) continue;
            int e = s + L;
            bool right_ok = (j == k - 1) ? all_empty(e, n)
                            : (same_next ? (e < n && can_empty(e) && B(j + 1, e + 1)) : B(j + 1, e));
            if (!right_ok) continue;
            da[static_cast<std::size_t>(s)] += 1;
            da[static_cast<std::size_t>(e)] -= 1;
        }
    }

    for (int c = 1; c <= ncolours; ++c) {
        int acc = 0;
        const auto &da = diff_arr[static_cast<std::size_t>(c)];
        for (int i = 0; i < n; ++i) {
            acc += da[static_cast<std::size_t>(i)];
            if (acc > 0)
                possible[static_cast<std::size_t>(i)] |= static_cast<std::uint8_t>(1u << c);
        }
    }

    bool changed = false;
    for (int i = 0; i < n; ++i) {
        std::uint8_t m = static_cast<std::uint8_t>(masks[static_cast<std::size_t>(i)] & possible[static_cast<std::size_t>(i)]);
        if (m == 0)
            return LineResult::Contradiction;
        if (m != masks[static_cast<std::size_t>(i)]) {
            masks[static_cast<std::size_t>(i)] = m;
            changed = true;
        }
    }
    return changed ? LineResult::Changed : LineResult::NoChange;
}

/* ----------------------------------------------------------------------
 * Full grid solver (Easy / Normal / Hard)
 */

struct SolveOutcome {
    bool solved = false;
    bool contradiction = false;
    int diff_used = DIFF_EASY;
    Grid2D<std::uint8_t> solution;
};

bool propagate_lines(int w, int h, int ncolours,
                     const std::vector<std::vector<Clue>> &cols,
                     const std::vector<std::vector<Clue>> &rows,
                     Grid2D<std::uint8_t> &masks,
                     bool use_dp,
                     std::vector<std::uint8_t> &row_dirty,
                     std::vector<std::uint8_t> &col_dirty) {
    std::vector<std::uint8_t> line;
    bool any_dirty = true;
    while (any_dirty) {
        any_dirty = false;
        for (int y = 0; y < h; ++y) {
            if (!row_dirty[static_cast<std::size_t>(y)]) continue;
            row_dirty[static_cast<std::size_t>(y)] = 0;
            line.resize(static_cast<std::size_t>(w));
            for (int x = 0; x < w; ++x)
                line[static_cast<std::size_t>(x)] = masks(x, y);
            LineResult r = use_dp
                ? deduce_line_dp(line, rows[static_cast<std::size_t>(y)], ncolours)
                : deduce_line_easy(line, rows[static_cast<std::size_t>(y)], ncolours);
            if (r == LineResult::Contradiction) return false;
            if (r == LineResult::Changed) {
                for (int x = 0; x < w; ++x) {
                    if (masks(x, y) != line[static_cast<std::size_t>(x)]) {
                        masks(x, y) = line[static_cast<std::size_t>(x)];
                        col_dirty[static_cast<std::size_t>(x)] = 1;
                        any_dirty = true;
                    }
                }
            }
        }
        for (int x = 0; x < w; ++x) {
            if (!col_dirty[static_cast<std::size_t>(x)]) continue;
            col_dirty[static_cast<std::size_t>(x)] = 0;
            line.resize(static_cast<std::size_t>(h));
            for (int y = 0; y < h; ++y)
                line[static_cast<std::size_t>(y)] = masks(x, y);
            LineResult r = use_dp
                ? deduce_line_dp(line, cols[static_cast<std::size_t>(x)], ncolours)
                : deduce_line_easy(line, cols[static_cast<std::size_t>(x)], ncolours);
            if (r == LineResult::Contradiction) return false;
            if (r == LineResult::Changed) {
                for (int y = 0; y < h; ++y) {
                    if (masks(x, y) != line[static_cast<std::size_t>(y)]) {
                        masks(x, y) = line[static_cast<std::size_t>(y)];
                        row_dirty[static_cast<std::size_t>(y)] = 1;
                        any_dirty = true;
                    }
                }
            }
        }
    }
    return true;
}

bool is_all_solved(const Grid2D<std::uint8_t> &masks) {
    for (int y = 0; y < masks.height(); ++y) {
        for (int x = 0; x < masks.width(); ++x) {
            if (std::popcount(masks(x, y)) != 1) return false;
        }
    }
    return true;
}

Grid2D<std::uint8_t> masks_to_grid(const Grid2D<std::uint8_t> &masks) {
    Grid2D<std::uint8_t> out(masks.width(), masks.height(), CELL_UNKNOWN);
    for (int y = 0; y < masks.height(); ++y) {
        for (int x = 0; x < masks.width(); ++x) {
            std::uint8_t m = masks(x, y);
            if (std::popcount(m) == 1) {
                int bit = std::countr_zero(m);
                out(x, y) = (bit == 0) ? CELL_EMPTY : make_colour_cell(bit);
            }
        }
    }
    return out;
}

SolveOutcome solve_griddler(int w, int h, int ncolours,
                            const std::vector<std::vector<Clue>> &cols,
                            const std::vector<std::vector<Clue>> &rows,
                            int max_diff) {
    SolveOutcome res;
    std::uint8_t full_mask = static_cast<std::uint8_t>((1u << (ncolours + 1)) - 1u);
    Grid2D<std::uint8_t> masks(w, h, full_mask);
    std::vector<std::uint8_t> rdirty(static_cast<std::size_t>(h), 1);
    std::vector<std::uint8_t> cdirty(static_cast<std::size_t>(w), 1);

    /* Tier 1: Easy */
    if (!propagate_lines(w, h, ncolours, cols, rows, masks, false, rdirty, cdirty)) {
        res.contradiction = true;
        return res;
    }
    if (is_all_solved(masks)) {
        res.solved = true;
        res.diff_used = DIFF_EASY;
        res.solution = masks_to_grid(masks);
        return res;
    }
    if (max_diff < DIFF_NORMAL)
        return res;

    /* Tier 2: Normal (exact multi-colour line DP) */
    std::fill(rdirty.begin(), rdirty.end(), 1);
    std::fill(cdirty.begin(), cdirty.end(), 1);
    if (!propagate_lines(w, h, ncolours, cols, rows, masks, true, rdirty, cdirty)) {
        res.contradiction = true;
        return res;
    }
    if (is_all_solved(masks)) {
        res.solved = true;
        res.diff_used = DIFF_NORMAL;
        res.solution = masks_to_grid(masks);
        return res;
    }
    if (max_diff < DIFF_HARD)
        return res;

    /* Tier 3: Hard (1-step contradiction / bifurcation deduction) */
    res.diff_used = DIFF_HARD;
    int max_rounds = 40;
    while (!is_all_solved(masks) && max_rounds-- > 0) {
        /* Collect unsolved cells ordered by smallest domain, then fewest unknowns in row/col. */
        struct Cand { int x, y, score; };
        std::vector<Cand> cands;
        std::vector<int> row_unk(static_cast<std::size_t>(h), 0);
        std::vector<int> col_unk(static_cast<std::size_t>(w), 0);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (std::popcount(masks(x, y)) > 1) {
                    ++row_unk[static_cast<std::size_t>(y)];
                    ++col_unk[static_cast<std::size_t>(x)];
                }
            }
        }
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int pc = std::popcount(masks(x, y));
                if (pc > 1) {
                    int sc = pc * 100 + std::min(row_unk[static_cast<std::size_t>(y)],
                                                 col_unk[static_cast<std::size_t>(x)]);
                    cands.push_back({x, y, sc});
                }
            }
        }
        std::sort(cands.begin(), cands.end(),
                  [](const Cand &a, const Cand &b) { return a.score < b.score; });

        bool progress = false;
        int limit = std::min<int>(static_cast<int>(cands.size()), 32);
        for (int ci = 0; ci < limit && !progress; ++ci) {
            int cx = cands[static_cast<std::size_t>(ci)].x;
            int cy = cands[static_cast<std::size_t>(ci)].y;
            std::uint8_t orig = masks(cx, cy);
            for (int bit = 0; bit <= ncolours; ++bit) {
                if (!(orig & (1u << bit))) continue;
                Grid2D<std::uint8_t> trial = masks;
                trial(cx, cy) = static_cast<std::uint8_t>(1u << bit);
                std::vector<std::uint8_t> trd(static_cast<std::size_t>(h), 0);
                std::vector<std::uint8_t> tcd(static_cast<std::size_t>(w), 0);
                trd[static_cast<std::size_t>(cy)] = 1;
                tcd[static_cast<std::size_t>(cx)] = 1;
                if (!propagate_lines(w, h, ncolours, cols, rows, trial, true, trd, tcd)) {
                    /* Contradiction! Eliminate this bit. */
                    masks(cx, cy) &= static_cast<std::uint8_t>(~(1u << bit));
                    if (masks(cx, cy) == 0) {
                        res.contradiction = true;
                        return res;
                    }
                    std::fill(rdirty.begin(), rdirty.end(), 0);
                    std::fill(cdirty.begin(), cdirty.end(), 0);
                    rdirty[static_cast<std::size_t>(cy)] = 1;
                    cdirty[static_cast<std::size_t>(cx)] = 1;
                    if (!propagate_lines(w, h, ncolours, cols, rows, masks, true, rdirty, cdirty)) {
                        res.contradiction = true;
                        return res;
                    }
                    progress = true;
                    break;
                }
            }
        }
        if (!progress)
            break;
    }

    if (is_all_solved(masks)) {
        res.solved = true;
        res.solution = masks_to_grid(masks);
    }
    return res;
}

/* ----------------------------------------------------------------------
 * Line validation for UI feedback (0 = incomplete/ok, 1 = done, 2 = error)
 */

int check_line_status(const std::vector<std::uint8_t> &cells,
                      const std::vector<Clue> &clues,
                      int ncolours) {
    const int n = static_cast<int>(cells.size());
    bool any_unknown = false;
    for (auto v : cells) {
        if (v == CELL_UNKNOWN) { any_unknown = true; break; }
    }
    if (!any_unknown) {
        return (extract_line_clues(cells) == clues) ? 1 : 2;
    }
    /* Check if current partial state is still consistent with clues via DP. */
    std::uint8_t full_mask = static_cast<std::uint8_t>((1u << (ncolours + 1)) - 1u);
    std::vector<std::uint8_t> masks(static_cast<std::size_t>(n), full_mask);
    for (int i = 0; i < n; ++i) {
        if (cells[static_cast<std::size_t>(i)] == CELL_EMPTY)
            masks[static_cast<std::size_t>(i)] = 1u;
        else if (is_colour_cell(cells[static_cast<std::size_t>(i)]))
            masks[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(1u << cell_colour(cells[static_cast<std::size_t>(i)]));
    }
    LineResult r = deduce_line_dp(masks, clues, ncolours);
    if (r == LineResult::Contradiction) return 2;
    /* Also mark done if all coloured clues are already placed and no more colour is needed. */
    if (extract_line_clues(cells) == clues) {
        /* Check if marking all remaining unknowns as empty is valid. */
        bool valid_done = true;
        for (int i = 0; i < n; ++i) {
            if (cells[static_cast<std::size_t>(i)] == CELL_UNKNOWN && (masks[static_cast<std::size_t>(i)] & 1u) == 0) {
                valid_done = false;
                break;
            }
        }
        if (valid_done) return 1;
    }
    return 0;
}

bool check_completion(const State &st) {
    const auto &c = *st.common;
    std::vector<std::uint8_t> line;
    for (int y = 0; y < c.h; ++y) {
        line.resize(static_cast<std::size_t>(c.w));
        for (int x = 0; x < c.w; ++x) line[static_cast<std::size_t>(x)] = st.grid(x, y);
        if (extract_line_clues(line) != c.rows[static_cast<std::size_t>(y)])
            return false;
    }
    for (int x = 0; x < c.w; ++x) {
        line.resize(static_cast<std::size_t>(c.h));
        for (int y = 0; y < c.h; ++y) line[static_cast<std::size_t>(y)] = st.grid(x, y);
        if (extract_line_clues(line) != c.cols[static_cast<std::size_t>(x)])
            return false;
    }
    return true;
}

/* ----------------------------------------------------------------------
 * Description encoding / parsing
 */

std::string encode_clues(const std::vector<std::vector<Clue>> &cols,
                         const std::vector<std::vector<Clue>> &rows) {
    std::string out;
    auto append_line = [&](const std::vector<Clue> &line, bool first_line) {
        if (!first_line) out.push_back('/');
        for (std::size_t i = 0; i < line.size(); ++i) {
            if (i > 0) out.push_back('.');
            out += std::to_string(line[i].len);
            out.push_back(static_cast<char>('a' + (line[i].colour - 1)));
        }
    };
    bool first = true;
    for (const auto &col : cols) { append_line(col, first); first = false; }
    for (const auto &row : rows) { append_line(row, first); first = false; }
    return out;
}

const char *parse_desc(const Params &p, std::string_view desc, Common *out) {
    std::vector<std::vector<Clue>> lines;
    std::size_t pos = 0;
    while (true) {
        std::size_t slash = desc.find('/', pos);
        std::string_view seg = (slash == std::string_view::npos)
                                   ? desc.substr(pos)
                                   : desc.substr(pos, slash - pos);
        std::vector<Clue> clues;
        if (!seg.empty()) {
            std::size_t sp = 0;
            while (sp < seg.size()) {
                std::size_t dot = seg.find('.', sp);
                std::string_view tok = (dot == std::string_view::npos)
                                           ? seg.substr(sp)
                                           : seg.substr(sp, dot - sp);
                if (tok.size() < 2)
                    return "Invalid clue token in game description";
                char col_ch = tok.back();
                if (col_ch < 'a' || col_ch >= 'a' + p.ncolours)
                    return "Clue colour out of range";
                int len = 0;
                for (std::size_t i = 0; i + 1 < tok.size(); ++i) {
                    if (!std::isdigit(static_cast<unsigned char>(tok[i])))
                        return "Non-digit in clue length";
                    len = len * 10 + (tok[i] - '0');
                    if (len > kMaxDim)
                        return "Clue length too large";
                }
                if (len <= 0)
                    return "Clue length must be positive";
                clues.push_back(Clue{len, (col_ch - 'a') + 1});
                if (dot == std::string_view::npos) break;
                sp = dot + 1;
            }
        }
        lines.push_back(std::move(clues));
        if (slash == std::string_view::npos) break;
        pos = slash + 1;
    }

    if (static_cast<int>(lines.size()) != p.w + p.h)
        return "Wrong number of row/column clue lists in game description";

    for (int i = 0; i < p.w + p.h; ++i) {
        int lim = (i < p.w) ? p.h : p.w;
        int min_len = 0;
        const auto &cl = lines[static_cast<std::size_t>(i)];
        for (std::size_t j = 0; j < cl.size(); ++j) {
            if (j > 0 && cl[j - 1].colour == cl[j].colour) ++min_len;
            min_len += cl[j].len;
        }
        if (min_len > lim)
            return "Clue runs exceed grid dimension";
    }

    if (out) {
        out->w = p.w;
        out->h = p.h;
        out->ncolours = p.ncolours;
        out->diff = p.diff;
        out->cols.assign(lines.begin(), lines.begin() + p.w);
        out->rows.assign(lines.begin() + p.w, lines.end());
        out->max_col_clues = 1;
        out->max_row_clues = 1;
        for (const auto &c : out->cols)
            out->max_col_clues = std::max(out->max_col_clues, static_cast<int>(c.size()));
        for (const auto &r : out->rows)
            out->max_row_clues = std::max(out->max_row_clues, static_cast<int>(r.size()));
    }
    return nullptr;
}

/* ----------------------------------------------------------------------
 * Drawing coordinate helpers
 */

constexpr int kPreferredTileSize = 24;

void compute_layout(const Common &c, int tilesize,
                    int &clue_w, int &clue_h, int &ox, int &oy,
                    int &total_w, int &total_h) {
    /* Ensure top-left palette area has room for ncolours + 2 swatches */
    int min_pal_cols = std::max(3, (c.ncolours + 2 + 1) / 2);
    clue_w = std::max(c.max_row_clues, min_pal_cols) * tilesize + tilesize / 2;
    clue_h = std::max(c.max_col_clues, 2) * tilesize + tilesize / 2;
    ox = tilesize / 2 + clue_w;
    oy = tilesize / 2 + clue_h;
    total_w = ox + c.w * tilesize + tilesize / 2;
    total_h = oy + c.h * tilesize + tilesize / 2;
}

/* Palette swatch hit-test / rect in the top-left corner */
struct SwatchRect {
    int x, y, w, h;
    int val; /* 1..ncolours, 0 = empty, -1 = unknown */
};

std::vector<SwatchRect> palette_swatches(const Common &c, int tilesize, int clue_w, int clue_h) {
    std::vector<SwatchRect> out;
    int total_items = c.ncolours + 2; /* colours 1..nc, empty (0), unknown (-1) */
    int cols = (total_items <= 4) ? total_items : (total_items + 1) / 2;
    int rows = (total_items + cols - 1) / cols;
    int pad = std::max(2, tilesize / 6);
    int sw = std::min(tilesize, (clue_w - pad * (cols + 1)) / cols);
    int sh = std::min(tilesize, (clue_h - pad * (rows + 1)) / rows);
    int sz = std::max(8, std::min(sw, sh));
    int start_x = tilesize / 2 + (clue_w - (cols * sz + (cols - 1) * pad)) / 2;
    int start_y = tilesize / 2 + (clue_h - (rows * sz + (rows - 1) * pad)) / 2;

    for (int i = 0; i < total_items; ++i) {
        int r = i / cols;
        int col = i % cols;
        int val = (i < c.ncolours) ? (i + 1) : (i == c.ncolours ? 0 : -1);
        out.push_back(SwatchRect{
            start_x + col * (sz + pad),
            start_y + r * (sz + pad),
            sz, sz, val
        });
    }
    return out;
}

/* ----------------------------------------------------------------------
 * GriddlerGame implementation
 */

class GriddlerGame final : public Game {
public:
    const char *name() const override { return "Griddler"; }
    const char *winhelp_topic() const override { return "griddler"; }
    const char *htmlhelp_topic() const override { return "griddler"; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
    bool can_print() const override { return false; }
    bool can_print_in_colour() const override { return false; }
    bool wants_statusbar() const override { return false; }
    bool is_timed() const override { return false; }
    bool timing_state(const GameState &, GameUI *) const override { return false; }
    int flags() const override { return REQUIRE_RBUTTON; }

    std::unique_ptr<GameParams> default_params() const override {
        const auto &s = kPresets[kDefaultPreset];
        return std::make_unique<Params>(s.w, s.h, s.ncolours, s.diff);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.reserve(std::size(kPresets));
        for (const auto &s : kPresets) {
            std::string title = std::to_string(s.w) + "x" + std::to_string(s.h) + " " +
                                std::to_string(s.ncolours) +
                                (s.ncolours == 1 ? " colour " : " colours ") +
                                kDiffNames[s.diff];
            out.push_back(Preset{std::move(title), std::make_unique<Params>(s.w, s.h, s.ncolours, s.diff)});
        }
        return out;
    }

    void decode_params(GameParams &gp, std::string_view str) const override {
        auto &p = static_cast<Params &>(gp);
        std::size_t i = 0;
        auto read_int = [&]() -> int {
            int v = 0;
            while (i < str.size() && std::isdigit(static_cast<unsigned char>(str[i]))) {
                v = v * 10 + (str[i] - '0');
                ++i;
            }
            return v;
        };
        if (i < str.size() && std::isdigit(static_cast<unsigned char>(str[i]))) {
            p.w = read_int();
            if (i < str.size() && str[i] == 'x') {
                ++i;
                p.h = read_int();
            } else {
                p.h = p.w;
            }
        }
        while (i < str.size()) {
            char ch = str[i++];
            if (ch == 'c' && i < str.size() && std::isdigit(static_cast<unsigned char>(str[i]))) {
                p.ncolours = read_int();
            } else if (ch == 'd' && i < str.size()) {
                char dc = str[i++];
                for (int d = 0; d < DIFF_COUNT; ++d) {
                    if (kDiffChars[d] == dc) p.diff = d;
                }
            }
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string s = std::to_string(p.w) + "x" + std::to_string(p.h) +
                        "c" + std::to_string(p.ncolours);
        if (full) {
            s.push_back('d');
            s.push_back(kDiffChars[std::clamp(p.diff, 0, DIFF_COUNT - 1)]);
        }
        return s;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::integer("Colours", p.ncolours),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        auto p = std::make_unique<Params>();
        p->w = std::atoi(cfg[0].sval.c_str());
        p->h = std::atoi(cfg[1].sval.c_str());
        p->ncolours = std::atoi(cfg[2].sval.c_str());
        p->diff = cfg[3].selected;
        return p;
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.w < kMinDim || p.h < kMinDim) return "Width and height must be at least 3";
        if (p.w > kMaxDim || p.h > kMaxDim) return "Width and height must be at most 30";
        if (p.ncolours < 1 || p.ncolours > kMaxColours) return "Colours must be between 1 and 5";
        if (p.diff < 0 || p.diff >= DIFF_COUNT) return "Invalid difficulty";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        const int w = p.w, h = p.h, nc = p.ncolours;

        auto make_candidate = [&](int attempt) -> Grid2D<std::uint8_t> {
            Grid2D<std::uint8_t> g(w, h, CELL_EMPTY);
            /* Higher fill density for Easy so runs overlap strongly;
             * slightly sparser and more varied for Normal / Hard. */
            int fill_pct = (p.diff == DIFF_EASY) ? 68 : (p.diff == DIFF_NORMAL ? 56 : 48);
            if (attempt > 30) fill_pct = 62;

            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    if (static_cast<int>(rs.upto(100)) < fill_pct) {
                        int c = static_cast<int>(rs.upto(static_cast<unsigned long>(nc))) + 1;
                        g(x, y) = make_colour_cell(c);
                    }
                }
            }

            /* Apply organic region smoothing (more passes for Easy, fewer for Hard). */
            int smooth_passes = (p.diff == DIFF_EASY) ? 2 : 1;
            for (int pass = 0; pass < smooth_passes; ++pass) {
                Grid2D<std::uint8_t> next = g;
                for (int y = 0; y < h; ++y) {
                    for (int x = 0; x < w; ++x) {
                        std::array<int, kMaxColours + 2> counts{};
                        for (int dy = -1; dy <= 1; ++dy) {
                            for (int dx = -1; dx <= 1; ++dx) {
                                int nx = x + dx, ny = y + dy;
                                if (nx >= 0 && nx < w && ny >= 0 && ny < h) {
                                    std::uint8_t v = g(nx, ny);
                                    int idx = is_colour_cell(v) ? cell_colour(v) : 0;
                                    counts[static_cast<std::size_t>(idx)] += (dx == 0 && dy == 0) ? 2 : 1;
                                }
                            }
                        }
                        int best = 0;
                        int best_cnt = counts[0];
                        for (int c = 1; c <= nc; ++c) {
                            if (counts[static_cast<std::size_t>(c)] > best_cnt) {
                                best_cnt = counts[static_cast<std::size_t>(c)];
                                best = c;
                            }
                        }
                        next(x, y) = (best == 0) ? CELL_EMPTY : make_colour_cell(best);
                    }
                }
                g = std::move(next);
            }

            /* Ensure every colour appears at least once when grid is big enough. */
            if (w * h >= nc * 2) {
                std::array<bool, kMaxColours + 1> seen{};
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                        if (is_colour_cell(g(x, y)))
                            seen[static_cast<std::size_t>(cell_colour(g(x, y)))] = true;
                for (int c = 1; c <= nc; ++c) {
                    if (!seen[static_cast<std::size_t>(c)]) {
                        int rx = static_cast<int>(rs.upto(static_cast<unsigned long>(w)));
                        int ry = static_cast<int>(rs.upto(static_cast<unsigned long>(h)));
                        g(rx, ry) = make_colour_cell(c);
                    }
                }
            }
            return g;
        };

        auto extract_all = [&](const Grid2D<std::uint8_t> &g,
                               std::vector<std::vector<Clue>> &cols,
                               std::vector<std::vector<Clue>> &rows) {
            cols.resize(static_cast<std::size_t>(w));
            rows.resize(static_cast<std::size_t>(h));
            std::vector<std::uint8_t> line;
            for (int x = 0; x < w; ++x) {
                line.resize(static_cast<std::size_t>(h));
                for (int y = 0; y < h; ++y) line[static_cast<std::size_t>(y)] = g(x, y);
                cols[static_cast<std::size_t>(x)] = extract_line_clues(line);
            }
            for (int y = 0; y < h; ++y) {
                line.resize(static_cast<std::size_t>(w));
                for (int x = 0; x < w; ++x) line[static_cast<std::size_t>(x)] = g(x, y);
                rows[static_cast<std::size_t>(y)] = extract_line_clues(line);
            }
        };

        Grid2D<std::uint8_t> best_grid;
        std::vector<std::vector<Clue>> best_cols, best_rows;
        int best_diff = -1;

        const int max_attempts = (w * h >= 400) ? 40 : 80;
        for (int attempt = 0; attempt < max_attempts; ++attempt) {
            Grid2D<std::uint8_t> g = make_candidate(attempt);
            std::vector<std::vector<Clue>> cols, rows;
            extract_all(g, cols, rows);

            SolveOutcome out = solve_griddler(w, h, nc, cols, rows, p.diff);
            if (!out.solved) continue;

            if (out.diff_used == p.diff) {
                best_grid = std::move(out.solution);
                best_cols = std::move(cols);
                best_rows = std::move(rows);
                best_diff = out.diff_used;
                break;
            }
            if (out.diff_used > best_diff) {
                best_grid = std::move(out.solution);
                best_cols = std::move(cols);
                best_rows = std::move(rows);
                best_diff = out.diff_used;
            }
        }

        /* Guaranteed fallback: a dense block pattern is always Easy-solvable. */
        if (best_diff < 0) {
            best_grid.resize(w, h, CELL_EMPTY);
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    int c = ((x + y) % nc) + 1;
                    if (x < w - 1 || y < h - 1)
                        best_grid(x, y) = make_colour_cell(c);
                }
            }
            extract_all(best_grid, best_cols, best_rows);
        }

        /* Encode solution in aux for instant Solve button. */
        std::string sol_str = "S";
        sol_str.reserve(static_cast<std::size_t>(w * h + 1));
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                std::uint8_t v = best_grid(x, y);
                sol_str.push_back(is_colour_cell(v) ? static_cast<char>('0' + cell_colour(v)) : '.');
            }
        }
        aux = std::move(sol_str);

        return encode_clues(best_cols, best_rows);
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        return parse_desc(static_cast<const Params &>(gp), desc, nullptr);
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &p = static_cast<const Params &>(gp);
        auto common = std::make_shared<Common>();
        const char *err = parse_desc(p, desc, common.get());
        assert(!err);
        (void)err;

        auto st = std::make_unique<State>();
        st->common = std::move(common);
        st->grid.resize(p.w, p.h, CELL_UNKNOWN);
        return st;
    }

    std::optional<std::string> solve(const GameState &gs, const GameState &,
                                     const char *aux, const char **error) const override {
        const auto &st = static_cast<const State &>(gs);
        const auto &c = *st.common;
        if (aux && aux[0] == 'S' &&
            static_cast<int>(std::strlen(aux + 1)) == c.w * c.h) {
            return std::string(aux);
        }
        SolveOutcome out = solve_griddler(c.w, c.h, c.ncolours, c.cols, c.rows, DIFF_HARD);
        if (!out.solved) {
            if (error) *error = "Puzzle is too difficult for the built-in solver";
            return std::nullopt;
        }
        std::string s = "S";
        s.reserve(static_cast<std::size_t>(c.w * c.h + 1));
        for (int y = 0; y < c.h; ++y) {
            for (int x = 0; x < c.w; ++x) {
                std::uint8_t v = out.solution(x, y);
                s.push_back(is_colour_cell(v) ? static_cast<char>('0' + cell_colour(v)) : '.');
            }
        }
        return s;
    }

    std::string text_format(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        const auto &c = *st.common;
        std::string out;
        for (int y = 0; y < c.h; ++y) {
            for (int x = 0; x < c.w; ++x) {
                std::uint8_t v = st.grid(x, y);
                if (v == CELL_UNKNOWN) out.push_back('?');
                else if (v == CELL_EMPTY) out.push_back('.');
                else out.push_back(static_cast<char>('0' + cell_colour(v)));
            }
            out.push_back('\n');
        }
        return out;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        return std::make_unique<UI>();
    }

    bool has_request_keys() const override { return true; }

    std::vector<KeyLabel> request_keys(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::vector<KeyLabel> keys;
        for (int c = 1; c <= p.ncolours; ++c)
            keys.push_back(KeyLabel{std::to_string(c), '0' + c});
        keys.push_back(KeyLabel{"X", '0'});
        keys.push_back(KeyLabel{"?", ' '});
        return keys;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &p = static_cast<const Params &>(gp);
        Common dummy;
        dummy.w = p.w;
        dummy.h = p.h;
        dummy.ncolours = p.ncolours;
        dummy.max_col_clues = std::max(2, (p.h + 1) / 2);
        dummy.max_row_clues = std::max(2, (p.w + 1) / 2);
        int cw, ch, ox, oy;
        compute_layout(dummy, tilesize, cw, ch, ox, oy, x, y);
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &gp,
                  int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &p = static_cast<const Params &>(gp);
        ds.tilesize = tilesize;
        Common dummy;
        dummy.w = p.w;
        dummy.h = p.h;
        dummy.ncolours = p.ncolours;
        dummy.max_col_clues = std::max(2, (p.h + 1) / 2);
        dummy.max_row_clues = std::max(2, (p.w + 1) / 2);
        int tw, th;
        compute_layout(dummy, tilesize, ds.clue_w, ds.clue_h, ds.ox, ds.oy, tw, th);
    }

    int preferred_tilesize() const override { return kPreferredTileSize; }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3];
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND]      = {bg[0], bg[1], bg[2]};
        ret[COL_EMPTY]           = {0.98f, 0.98f, 0.98f};
        ret[COL_UNKNOWN]         = {0.72f, 0.72f, 0.72f};
        ret[COL_GRID]            = {0.45f, 0.45f, 0.45f};
        ret[COL_GRID_BOLD]       = {0.08f, 0.08f, 0.08f};
        ret[COL_TEXT]            = {0.05f, 0.05f, 0.05f};
        ret[COL_CLUE_TEXT_LIGHT] = {1.00f, 1.00f, 1.00f};
        ret[COL_CLUE_TEXT_DARK]  = {0.05f, 0.05f, 0.05f};
        ret[COL_ERROR]           = {0.95f, 0.15f, 0.15f};
        ret[COL_CURSOR]          = {0.95f, 0.25f, 0.25f};
        ret[COL_PALETTE_SEL]     = {0.00f, 0.00f, 0.00f};

        /* 5 distinct, high-contrast game colours: black, red, blue, green, orange */
        ret[COL_C1] = {0.08f, 0.08f, 0.08f}; /* Black */
        ret[COL_C2] = {0.82f, 0.14f, 0.14f}; /* Red */
        ret[COL_C3] = {0.14f, 0.34f, 0.88f}; /* Blue */
        ret[COL_C4] = {0.12f, 0.62f, 0.20f}; /* Green */
        ret[COL_C5] = {0.90f, 0.56f, 0.06f}; /* Orange */
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->w = st.common->w;
        ds->h = st.common->h;
        ds->visible.resize(ds->w, ds->h, 255);
        ds->col_status.assign(static_cast<std::size_t>(ds->w), -1);
        ds->row_status.assign(static_cast<std::size_t>(ds->h), -1);
        return ds;
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &st = static_cast<const State &>(gs);
        const auto &c = *st.common;
        if (!gui) return MoveResult::none();
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        const int ts = ds.tilesize;
        if (ts <= 0) return MoveResult::none();

        /* Keyboard colour selection & cursor controls */
        if (button >= '1' && button <= '0' + c.ncolours) {
            int col = button - '0';
            ui.active_colour = col;
            if (ui.cur_visible) {
                std::uint8_t want = make_colour_cell(col);
                std::uint8_t nv = (st.grid(ui.cur_x, ui.cur_y) == want) ? CELL_UNKNOWN : want;
                return MoveResult::move("P" + std::to_string(ui.cur_x) + "," +
                                        std::to_string(ui.cur_y) + "," +
                                        std::to_string(nv));
            }
            return MoveResult::ui_update();
        }
        if (button == '0' || button == 'x' || button == 'X') {
            ui.active_colour = 0;
            if (ui.cur_visible) {
                std::uint8_t nv = (st.grid(ui.cur_x, ui.cur_y) == CELL_EMPTY) ? CELL_UNKNOWN : CELL_EMPTY;
                return MoveResult::move("P" + std::to_string(ui.cur_x) + "," +
                                        std::to_string(ui.cur_y) + "," +
                                        std::to_string(nv));
            }
            return MoveResult::ui_update();
        }
        if (button == ' ' || button == '\b') {
            if (ui.cur_visible) {
                return MoveResult::move("P" + std::to_string(ui.cur_x) + "," +
                                        std::to_string(ui.cur_y) + "," +
                                        std::to_string(CELL_UNKNOWN));
            }
            ui.active_colour = -1;
            return MoveResult::ui_update();
        }
        if (IS_CURSOR_MOVE(button)) {
            move_cursor(button, &ui.cur_x, &ui.cur_y, c.w, c.h, false, &ui.cur_visible);
            return MoveResult::ui_update();
        }
        if (button == CURSOR_SELECT || button == CURSOR_SELECT2) {
            ui.cur_visible = true;
            std::uint8_t want = (button == CURSOR_SELECT2)
                                    ? CELL_EMPTY
                                    : (ui.active_colour > 0 ? make_colour_cell(ui.active_colour)
                                                            : (ui.active_colour == 0 ? CELL_EMPTY : CELL_UNKNOWN));
            std::uint8_t nv = (st.grid(ui.cur_x, ui.cur_y) == want) ? CELL_UNKNOWN : want;
            return MoveResult::move("P" + std::to_string(ui.cur_x) + "," +
                                    std::to_string(ui.cur_y) + "," +
                                    std::to_string(nv));
        }

        /* Mouse interaction */
        if (button == LEFT_BUTTON) {
            /* Check palette swatches in top-left corner */
            for (const auto &sw : palette_swatches(c, ts, ds.clue_w, ds.clue_h)) {
                if (x >= sw.x && x < sw.x + sw.w && y >= sw.y && y < sw.y + sw.h) {
                    ui.active_colour = sw.val;
                    ui.cur_visible = false;
                    return MoveResult::ui_update();
                }
            }
            /* Check clicking on a clue badge to pick its colour */
            if (x >= ds.ox && x < ds.ox + c.w * ts && y < ds.oy) {
                int gx = (x - ds.ox) / ts;
                const auto &cl = c.cols[static_cast<std::size_t>(gx)];
                int idx = static_cast<int>(cl.size()) - 1 - (ds.oy - ts / 4 - y) / ts;
                if (idx >= 0 && idx < static_cast<int>(cl.size())) {
                    ui.active_colour = cl[static_cast<std::size_t>(idx)].colour;
                    return MoveResult::ui_update();
                }
            }
            if (y >= ds.oy && y < ds.oy + c.h * ts && x < ds.ox) {
                int gy = (y - ds.oy) / ts;
                const auto &cl = c.rows[static_cast<std::size_t>(gy)];
                int idx = static_cast<int>(cl.size()) - 1 - (ds.ox - ts / 4 - x) / ts;
                if (idx >= 0 && idx < static_cast<int>(cl.size())) {
                    ui.active_colour = cl[static_cast<std::size_t>(idx)].colour;
                    return MoveResult::ui_update();
                }
            }
        }

        if (button == LEFT_BUTTON || button == RIGHT_BUTTON || button == MIDDLE_BUTTON) {
            int gx = (x - ds.ox) / ts;
            int gy = (y - ds.oy) / ts;
            if (x < ds.ox || y < ds.oy || gx < 0 || gx >= c.w || gy < 0 || gy >= c.h)
                return MoveResult::none();

            ui.cur_visible = false;
            std::uint8_t cur = st.grid(gx, gy);
            std::uint8_t target = CELL_UNKNOWN;
            if (button == MIDDLE_BUTTON) {
                target = CELL_UNKNOWN;
            } else if (button == RIGHT_BUTTON) {
                target = (cur == CELL_EMPTY) ? CELL_UNKNOWN : CELL_EMPTY;
            } else {
                std::uint8_t brush = (ui.active_colour > 0)
                                         ? make_colour_cell(ui.active_colour)
                                         : (ui.active_colour == 0 ? CELL_EMPTY : CELL_UNKNOWN);
                target = (cur == brush) ? CELL_UNKNOWN : brush;
            }

            ui.dragging = true;
            ui.drag_start_x = ui.drag_end_x = gx;
            ui.drag_start_y = ui.drag_end_y = gy;
            ui.drag_val = target;
            return MoveResult::ui_update();
        }

        if ((button == LEFT_DRAG || button == RIGHT_DRAG || button == MIDDLE_DRAG) && ui.dragging) {
            int gx = std::clamp((x - ds.ox) / ts, 0, c.w - 1);
            int gy = std::clamp((y - ds.oy) / ts, 0, c.h - 1);
            if (gx != ui.drag_end_x || gy != ui.drag_end_y) {
                ui.drag_end_x = gx;
                ui.drag_end_y = gy;
                return MoveResult::ui_update();
            }
            return MoveResult::none();
        }

        if ((button == LEFT_RELEASE || button == RIGHT_RELEASE || button == MIDDLE_RELEASE) && ui.dragging) {
            ui.dragging = false;
            int x0 = ui.drag_start_x, y0 = ui.drag_start_y;
            int x1 = ui.drag_end_x, y1 = ui.drag_end_y;
            /* Constrain drag to horizontal or vertical line (like Pattern) */
            if (std::abs(x1 - x0) >= std::abs(y1 - y0))
                y1 = y0;
            else
                x1 = x0;
            int lx = std::min(x0, x1), rx = std::max(x0, x1);
            int ty = std::min(y0, y1), by = std::max(y0, y1);
            bool any_diff = false;
            for (int yy = ty; yy <= by; ++yy)
                for (int xx = lx; xx <= rx; ++xx)
                    if (st.grid(xx, yy) != ui.drag_val) any_diff = true;
            if (!any_diff)
                return MoveResult::ui_update();
            return MoveResult::move("R" + std::to_string(lx) + "," + std::to_string(ty) + "," +
                                    std::to_string(rx - lx + 1) + "," + std::to_string(by - ty + 1) + "," +
                                    std::to_string(ui.drag_val));
        }

        return MoveResult::none();
    }

    std::unique_ptr<GameState> execute_move(const GameState &from,
                                            std::string_view move) const override {
        const auto &st = static_cast<const State &>(from);
        const auto &c = *st.common;
        if (move.empty()) return nullptr;

        auto ret = std::unique_ptr<State>(static_cast<State *>(st.clone().release()));

        if (move[0] == 'S') {
            if (static_cast<int>(move.size()) != c.w * c.h + 1)
                return nullptr;
            int k = 1;
            for (int y = 0; y < c.h; ++y) {
                for (int x = 0; x < c.w; ++x) {
                    char ch = move[static_cast<std::size_t>(k++)];
                    if (ch == '.') ret->grid(x, y) = CELL_EMPTY;
                    else if (ch >= '1' && ch <= '0' + c.ncolours)
                        ret->grid(x, y) = make_colour_cell(ch - '0');
                    else return nullptr;
                }
            }
            ret->completed = true;
            ret->cheated = true;
            return ret;
        }

        if (move[0] == 'P') {
            int x = 0, y = 0, v = 0;
            if (std::sscanf(move.data() + 1, "%d,%d,%d", &x, &y, &v) != 3)
                return nullptr;
            if (x < 0 || x >= c.w || y < 0 || y >= c.h) return nullptr;
            if (v < 0 || v >= CELL_COLOUR_BASE + c.ncolours) return nullptr;
            ret->grid(x, y) = static_cast<std::uint8_t>(v);
        } else if (move[0] == 'R') {
            int x = 0, y = 0, rw = 0, rh = 0, v = 0;
            if (std::sscanf(move.data() + 1, "%d,%d,%d,%d,%d", &x, &y, &rw, &rh, &v) != 5)
                return nullptr;
            if (x < 0 || y < 0 || rw <= 0 || rh <= 0 || x + rw > c.w || y + rh > c.h)
                return nullptr;
            if (v < 0 || v >= CELL_COLOUR_BASE + c.ncolours) return nullptr;
            for (int yy = y; yy < y + rh; ++yy)
                for (int xx = x; xx < x + rw; ++xx)
                    ret->grid(xx, yy) = static_cast<std::uint8_t>(v);
        } else {
            return nullptr;
        }

        if (!ret->completed && check_completion(*ret))
            ret->completed = true;
        return ret;
    }

    int status(const GameState &gs) const override {
        const auto &st = static_cast<const State &>(gs);
        return st.completed ? 1 : 0;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *, const GameState &new_gs,
                int, const GameUI *gui, float, float) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &st = static_cast<const State &>(new_gs);
        const auto *ui = static_cast<const UI *>(gui);
        const auto &c = *st.common;
        const int ts = ds.tilesize;
        if (ts <= 0) return;

        int total_w = 0, total_h = 0;
        compute_layout(c, ts, ds.clue_w, ds.clue_h, ds.ox, ds.oy, total_w, total_h);

        if (!ds.started) {
            dr.rect(0, 0, total_w, total_h, COL_BACKGROUND);
            ds.started = true;
            ds.visible.fill(255);
            std::fill(ds.col_status.begin(), ds.col_status.end(), -1);
            std::fill(ds.row_status.begin(), ds.row_status.end(), -1);
            ds.last_active_colour = -99;
        }

        /* Draw palette selector in top-left corner if active colour changed */
        int active_col = ui ? ui->active_colour : 1;
        if (active_col != ds.last_active_colour) {
            dr.rect(0, 0, ds.ox - 2, ds.oy - 2, COL_BACKGROUND);
            for (const auto &sw : palette_swatches(c, ts, ds.clue_w, ds.clue_h)) {
                int fill = (sw.val > 0) ? (COL_C1 + sw.val - 1)
                           : (sw.val == 0 ? COL_EMPTY : COL_UNKNOWN);
                dr.rect(sw.x, sw.y, sw.w, sw.h, fill);
                dr.rect_outline(sw.x, sw.y, sw.w, sw.h, COL_GRID_BOLD);
                if (sw.val == 0) {
                    int m = std::max(2, sw.w / 4);
                    dr.line(sw.x + m, sw.y + m, sw.x + sw.w - m - 1, sw.y + sw.h - m - 1, COL_TEXT);
                    dr.line(sw.x + sw.w - m - 1, sw.y + m, sw.x + m, sw.y + sw.h - m - 1, COL_TEXT);
                } else if (sw.val < 0) {
                    dr.text(sw.x + sw.w / 2, sw.y + sw.h / 2, FONT_VARIABLE,
                            std::max(8, sw.h * 2 / 3), ALIGN_HCENTRE | ALIGN_VCENTRE, COL_TEXT, "?");
                }
                if (sw.val == active_col) {
                    dr.rect_outline(sw.x - 2, sw.y - 2, sw.w + 4, sw.h + 4, COL_PALETTE_SEL);
                    dr.rect_outline(sw.x - 1, sw.y - 1, sw.w + 2, sw.h + 2, COL_PALETTE_SEL);
                }
            }
            dr.update(0, 0, ds.ox, ds.oy);
            ds.last_active_colour = active_col;
        }

        /* Determine drag preview rectangle */
        int dlx = -1, drx = -1, dty = -1, dby = -1;
        if (ui && ui->dragging) {
            int x0 = ui->drag_start_x, y0 = ui->drag_start_y;
            int x1 = ui->drag_end_x, y1 = ui->drag_end_y;
            if (std::abs(x1 - x0) >= std::abs(y1 - y0)) y1 = y0;
            else x1 = x0;
            dlx = std::min(x0, x1); drx = std::max(x0, x1);
            dty = std::min(y0, y1); dby = std::max(y0, y1);
        }

        /* Draw column clues */
        std::vector<std::uint8_t> line;
        for (int x = 0; x < c.w; ++x) {
            line.resize(static_cast<std::size_t>(c.h));
            for (int y = 0; y < c.h; ++y) line[static_cast<std::size_t>(y)] = st.grid(x, y);
            int status = check_line_status(line, c.cols[static_cast<std::size_t>(x)], c.ncolours);
            if (status != ds.col_status[static_cast<std::size_t>(x)]) {
                int cx = ds.ox + x * ts;
                dr.rect(cx, 0, ts, ds.oy - 1, COL_BACKGROUND);
                if (status == 2) {
                    dr.rect(cx + 1, ds.oy - 4, ts - 2, 3, COL_ERROR);
                }
                const auto &cl = c.cols[static_cast<std::size_t>(x)];
                int ncl = static_cast<int>(cl.size());
                int pad = std::max(1, ts / 10);
                for (int i = 0; i < ncl; ++i) {
                    int by = ds.oy - ts / 4 - (ncl - i) * ts;
                    int col_idx = COL_C1 + cl[static_cast<std::size_t>(i)].colour - 1;
                    dr.rect(cx + pad, by + pad, ts - 2 * pad, ts - 2 * pad, col_idx);
                    if (status == 1) {
                        dr.rect_outline(cx + pad, by + pad, ts - 2 * pad, ts - 2 * pad, COL_BACKGROUND);
                    }
                    std::string num = std::to_string(cl[static_cast<std::size_t>(i)].len);
                    dr.text(cx + ts / 2, by + ts / 2, FONT_VARIABLE,
                            std::max(8, ts * 5 / 9), ALIGN_HCENTRE | ALIGN_VCENTRE,
                            COL_CLUE_TEXT_LIGHT, num);
                }
                dr.update(cx, 0, ts, ds.oy);
                ds.col_status[static_cast<std::size_t>(x)] = status;
            }
        }

        /* Draw row clues */
        for (int y = 0; y < c.h; ++y) {
            line.resize(static_cast<std::size_t>(c.w));
            for (int x = 0; x < c.w; ++x) line[static_cast<std::size_t>(x)] = st.grid(x, y);
            int status = check_line_status(line, c.rows[static_cast<std::size_t>(y)], c.ncolours);
            if (status != ds.row_status[static_cast<std::size_t>(y)]) {
                int ry = ds.oy + y * ts;
                dr.rect(0, ry, ds.ox - 1, ts, COL_BACKGROUND);
                if (status == 2) {
                    dr.rect(ds.ox - 4, ry + 1, 3, ts - 2, COL_ERROR);
                }
                const auto &cl = c.rows[static_cast<std::size_t>(y)];
                int ncl = static_cast<int>(cl.size());
                int pad = std::max(1, ts / 10);
                for (int i = 0; i < ncl; ++i) {
                    int bx = ds.ox - ts / 4 - (ncl - i) * ts;
                    int col_idx = COL_C1 + cl[static_cast<std::size_t>(i)].colour - 1;
                    dr.rect(bx + pad, ry + pad, ts - 2 * pad, ts - 2 * pad, col_idx);
                    if (status == 1) {
                        dr.rect_outline(bx + pad, ry + pad, ts - 2 * pad, ts - 2 * pad, COL_BACKGROUND);
                    }
                    std::string num = std::to_string(cl[static_cast<std::size_t>(i)].len);
                    dr.text(bx + ts / 2, ry + ts / 2, FONT_VARIABLE,
                            std::max(8, ts * 5 / 9), ALIGN_HCENTRE | ALIGN_VCENTRE,
                            COL_CLUE_TEXT_LIGHT, num);
                }
                dr.update(0, ry, ds.ox, ts);
                ds.row_status[static_cast<std::size_t>(y)] = status;
            }
        }

        /* Draw grid cells */
        int cur_x = (ui && ui->cur_visible) ? ui->cur_x : -1;
        int cur_y = (ui && ui->cur_visible) ? ui->cur_y : -1;
        bool grid_dirty = false;

        for (int y = 0; y < c.h; ++y) {
            for (int x = 0; x < c.w; ++x) {
                std::uint8_t v = st.grid(x, y);
                if (dlx >= 0 && x >= dlx && x <= drx && y >= dty && y <= dby)
                    v = ui->drag_val;
                bool is_cur = (x == cur_x && y == cur_y);
                bool was_cur = (ds.last_cur_visible && x == ds.last_cur_x && y == ds.last_cur_y);
                if (v == ds.visible(x, y) && !is_cur && !was_cur)
                    continue;

                int px = ds.ox + x * ts;
                int py = ds.oy + y * ts;
                int fill = (v == CELL_UNKNOWN) ? COL_UNKNOWN
                           : (v == CELL_EMPTY ? COL_EMPTY : (COL_C1 + cell_colour(v) - 1));
                dr.rect(px + 1, py + 1, ts - 1, ts - 1, fill);
                if (v == CELL_EMPTY) {
                    int m = std::max(3, ts / 4);
                    dr.line(px + m, py + m, px + ts - m, py + ts - m, COL_GRID);
                    dr.line(px + ts - m, py + m, px + m, py + ts - m, COL_GRID);
                }
                if (is_cur) {
                    dr.rect_outline(px + 2, py + 2, ts - 4, ts - 4, COL_CURSOR);
                }
                ds.visible(x, y) = v;
                grid_dirty = true;
            }
        }

        /* Draw grid lines (bold every 5 cells and outer border) */
        if (grid_dirty) {
            int gw = c.w * ts;
            int gh = c.h * ts;
            for (int x = 0; x <= c.w; ++x) {
                int lx = ds.ox + x * ts;
                bool bold = (x == 0 || x == c.w || (x % 5 == 0));
                dr.line(lx, ds.oy, lx, ds.oy + gh, bold ? COL_GRID_BOLD : COL_GRID);
                if (bold && x > 0 && x < c.w)
                    dr.line(lx + 1, ds.oy, lx + 1, ds.oy + gh, COL_GRID_BOLD);
            }
            for (int y = 0; y <= c.h; ++y) {
                int ly = ds.oy + y * ts;
                bool bold = (y == 0 || y == c.h || (y % 5 == 0));
                dr.line(ds.ox, ly, ds.ox + gw, ly, bold ? COL_GRID_BOLD : COL_GRID);
                if (bold && y > 0 && y < c.h)
                    dr.line(ds.ox, ly + 1, ds.ox + gw, ly + 1, COL_GRID_BOLD);
            }
            dr.update(ds.ox, ds.oy, gw + 2, gh + 2);
        }

        ds.last_cur_x = cur_x;
        ds.last_cur_y = cur_y;
        ds.last_cur_visible = (cur_x >= 0);
    }
};

} // namespace puzzles::griddler_game

PUZZLES_REGISTER_GAME(griddler, puzzles::griddler_game::GriddlerGame)

#ifdef STANDALONE_SOLVER

#include <ctime>

int main(int argc, char **argv) {
    using namespace puzzles::griddler_game;
    GriddlerGame game;

    if (argc >= 2 && std::string_view(argv[1]) == "--test-presets") {
        std::time_t seed = 12345;
        puzzles::RandomState rs(reinterpret_cast<const char *>(&seed), sizeof(seed));
        for (const auto &pr : game.presets()) {
            const auto &title = pr.title;
            const auto &gp = pr.params;
            std::optional<std::string> aux;
            std::string desc = game.new_desc(*gp, puzzles::Random(rs), aux, false);
            const char *err = game.validate_desc(*gp, desc);
            if (err) {
                std::fprintf(stderr, "FAIL %s: validate_desc: %s\n", title.c_str(), err);
                return 1;
            }
            auto st = game.new_game(nullptr, *gp, desc);
            const char *serr = nullptr;
            auto sol = game.solve(*st, *st, nullptr, &serr);
            if (!sol) {
                std::fprintf(stderr, "FAIL %s: solve: %s\n", title.c_str(), serr ? serr : "unknown");
                return 1;
            }
            auto solved = game.execute_move(*st, *sol);
            if (!solved || game.status(*solved) != 1) {
                std::fprintf(stderr, "FAIL %s: solution did not complete puzzle\n", title.c_str());
                return 1;
            }
            std::printf("OK: %-26s (%s)\n", title.c_str(), game.encode_params(*gp, true).c_str());
        }
        return 0;
    }

    if (argc < 2) {
        std::fprintf(stderr, "usage: %s --test-presets | <params:desc>\n", argv[0]);
        return 1;
    }

    std::string_view arg(argv[1]);
    auto colon = arg.find(':');
    if (colon == std::string_view::npos) {
        std::fprintf(stderr, "expected <params:desc>\n");
        return 1;
    }
    auto gp = game.default_params();
    game.decode_params(*gp, arg.substr(0, colon));
    std::string_view desc = arg.substr(colon + 1);
    if (const char *err = game.validate_desc(*gp, desc)) {
        std::fprintf(stderr, "invalid desc: %s\n", err);
        return 1;
    }
    auto st = game.new_game(nullptr, *gp, desc);
    const char *serr = nullptr;
    auto sol = game.solve(*st, *st, nullptr, &serr);
    if (!sol) {
        std::fprintf(stderr, "unsolved: %s\n", serr ? serr : "unknown");
        return 1;
    }
    auto solved = game.execute_move(*st, *sol);
    std::printf("%s", game.text_format(*solved).c_str());
    return 0;
}

#endif
