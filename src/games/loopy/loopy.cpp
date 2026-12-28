/*
 * loopy.cpp:
 *
 * An implementation of the Nikoli game 'Loop the loop'.
 * (c) Mike Pinna, 2005, 2006
 * Substantially rewritten to allowing for more general types of grid.
 * (c) Lambros Lambrou 2008
 */

#include "puzzles/dsf.hpp"
#include "puzzles/game.hpp"
#include "puzzles/grid.hpp"
#include "loopgen.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::loopy_game {

constexpr int kPreferredTileSize = 32;
constexpr float kFlashTime = 0.5f;
constexpr char kGridDescSep = '_';
constexpr int kMaxFaceSize = 14;
constexpr int kRedrawObjectsLimit = 16;

constexpr int border_for(int tilesize) noexcept { return tilesize / 2; }

enum Colour {
    COL_BACKGROUND,
    COL_FOREGROUND,
    COL_LINEUNKNOWN,
    COL_HIGHLIGHT,
    COL_MISTAKE,
    COL_SATISFIED,
    COL_FAINT,
    NCOLOURS
};

enum PrefItem {
    PREF_DRAW_FAINT_LINES,
    PREF_AUTO_FOLLOW,
    N_PREF_ITEMS
};

enum Difficulty {
    DIFF_EASY,
    DIFF_NORMAL,
    DIFF_TRICKY,
    DIFF_HARD,
    DIFF_MAX
};

constexpr std::array<const char *, DIFF_MAX> kDiffNames = {
    "Easy", "Normal", "Tricky", "Hard"
};
constexpr std::array<char, DIFF_MAX> kDiffChars = {'e', 'n', 't', 'h'};
constexpr const char *kDiffConfig = ":Easy:Normal:Tricky:Hard";

enum LineState : char { LINE_YES = 0, LINE_UNKNOWN = 1, LINE_NO = 2 };
enum LineDrawState : char {
    DS_LINE_YES = 0,
    DS_LINE_UNKNOWN = 1,
    DS_LINE_NO = 2,
    DS_LINE_ERROR = 3
};

constexpr LineState opp_line(LineState s) noexcept {
    return static_cast<LineState>(2 - static_cast<int>(s));
}

constexpr char clue_to_char(signed char c) noexcept {
    return (c < 0) ? ' ' : (c < 10 ? static_cast<char>(c + '0')
                                   : static_cast<char>(c - 10 + 'A'));
}

#define GRIDLIST(A)                                             \
    A("Squares",SQUARE,3,3)                                     \
    A("Triangular",TRIANGULAR,3,3)                              \
    A("Honeycomb",HONEYCOMB,3,3)                                \
    A("Snub-Square",SNUBSQUARE,3,3)                             \
    A("Cairo",CAIRO,3,4)                                        \
    A("Great-Hexagonal",GREATHEXAGONAL,3,3)                     \
    A("Octagonal",OCTAGONAL,3,3)                                \
    A("Kites",KITE,3,3)                                         \
    A("Floret",FLORET,1,2)                                      \
    A("Dodecagonal",DODECAGONAL,2,2)                            \
    A("Great-Dodecagonal",GREATDODECAGONAL,2,2)                 \
    A("Penrose (kite/dart)",PENROSE_P2,3,3)                     \
    A("Penrose (rhombs)",PENROSE_P3,3,3)                        \
    A("Great-Great-Dodecagonal",GREATGREATDODECAGONAL,2,2)      \
    A("Kagome",KAGOME,3,3)                                      \
    A("Compass-Dodecagonal",COMPASSDODECAGONAL,2,2)             \
    A("Hats",HATS,6,6)                                          \
    A("Spectres",SPECTRES,6,6)

#define GRID_NAME(title,type,amin,omin) title,
#define GRID_CONFIG(title,type,amin,omin) ":" title
#define GRID_LOOPYTYPE(title,type,amin,omin) LOOPY_GRID_ ## type,
#define GRID_GRIDTYPE(title,type,amin,omin) GRID_ ## type,
#define GRID_SIZES(title,type,amin,omin) \
    {amin, omin, \
     "Width and height for this grid type must both be at least " #amin, \
     "At least one of width and height for this grid type must be at least " #omin},

enum LoopyGridType { GRIDLIST(GRID_LOOPYTYPE) NUM_GRID_TYPES };

constexpr std::array<const char *, NUM_GRID_TYPES> kGridNames = {
    GRIDLIST(GRID_NAME)
};
constexpr const char *kGridConfigs = GRIDLIST(GRID_CONFIG);
constexpr std::array<grid_type, NUM_GRID_TYPES> kGridTypes = {
    GRIDLIST(GRID_GRIDTYPE)
};

struct GridSizeLimit {
    int amin, omin;
    const char *aerr, *oerr;
};

constexpr std::array<GridSizeLimit, NUM_GRID_TYPES> kGridSizeLimits = {{
    GRIDLIST(GRID_SIZES)
}};

#undef GRID_NAME
#undef GRID_CONFIG
#undef GRID_LOOPYTYPE
#undef GRID_GRIDTYPE
#undef GRID_SIZES
#undef GRIDLIST

struct Params : Cloneable<Params, GameParams> {
#ifdef SLOW_SYSTEM
    int w = 7;
    int h = 7;
#else
    int w = 10;
    int h = 10;
#endif
    int diff = DIFF_EASY;
    int type = 0;

    Params() = default;
    Params(int w_, int h_, int diff_, int type_)
        : w(w_), h(h_), diff(diff_), type(type_) {}
};

struct PresetSpec {
    int w, h, diff, type;
};

constexpr std::array kPresetsTop = std::to_array<PresetSpec>({
#ifdef SMALL_SCREEN
    {  7,  7, DIFF_EASY,   LOOPY_GRID_SQUARE },
    {  7,  7, DIFF_NORMAL, LOOPY_GRID_SQUARE },
    {  7,  7, DIFF_HARD,   LOOPY_GRID_SQUARE },
    {  7,  7, DIFF_HARD,   LOOPY_GRID_TRIANGULAR },
    {  5,  5, DIFF_HARD,   LOOPY_GRID_SNUBSQUARE },
    {  7,  7, DIFF_HARD,   LOOPY_GRID_CAIRO },
    {  5,  5, DIFF_HARD,   LOOPY_GRID_KITE },
    {  6,  6, DIFF_HARD,   LOOPY_GRID_PENROSE_P2 },
    {  6,  6, DIFF_HARD,   LOOPY_GRID_PENROSE_P3 },
#else
    {  7,  7, DIFF_EASY,   LOOPY_GRID_SQUARE },
    { 10, 10, DIFF_EASY,   LOOPY_GRID_SQUARE },
    {  7,  7, DIFF_NORMAL, LOOPY_GRID_SQUARE },
    { 10, 10, DIFF_NORMAL, LOOPY_GRID_SQUARE },
    {  7,  7, DIFF_HARD,   LOOPY_GRID_SQUARE },
    { 10, 10, DIFF_HARD,   LOOPY_GRID_SQUARE },
    { 12, 10, DIFF_HARD,   LOOPY_GRID_TRIANGULAR },
    {  7,  7, DIFF_HARD,   LOOPY_GRID_SNUBSQUARE },
    {  9,  9, DIFF_HARD,   LOOPY_GRID_CAIRO },
    {  5,  5, DIFF_HARD,   LOOPY_GRID_KITE },
    { 10, 10, DIFF_HARD,   LOOPY_GRID_PENROSE_P2 },
    { 10, 10, DIFF_HARD,   LOOPY_GRID_PENROSE_P3 },
#endif
});

constexpr std::array kPresetsMore = std::to_array<PresetSpec>({
#ifdef SMALL_SCREEN
    {  7,  7, DIFF_HARD,   LOOPY_GRID_HONEYCOMB },
    {  5,  4, DIFF_HARD,   LOOPY_GRID_GREATHEXAGONAL },
    {  5,  4, DIFF_HARD,   LOOPY_GRID_KAGOME },
    {  5,  5, DIFF_HARD,   LOOPY_GRID_OCTAGONAL },
    {  3,  3, DIFF_HARD,   LOOPY_GRID_FLORET },
    {  3,  3, DIFF_HARD,   LOOPY_GRID_DODECAGONAL },
    {  3,  3, DIFF_HARD,   LOOPY_GRID_GREATDODECAGONAL },
    {  3,  2, DIFF_HARD,   LOOPY_GRID_GREATGREATDODECAGONAL },
    {  3,  3, DIFF_HARD,   LOOPY_GRID_COMPASSDODECAGONAL },
    {  6,  6, DIFF_HARD,   LOOPY_GRID_HATS },
    {  6,  6, DIFF_HARD,   LOOPY_GRID_SPECTRES },
#else
    { 10, 10, DIFF_HARD,   LOOPY_GRID_HONEYCOMB },
    {  5,  4, DIFF_HARD,   LOOPY_GRID_GREATHEXAGONAL },
    {  5,  4, DIFF_HARD,   LOOPY_GRID_KAGOME },
    {  7,  7, DIFF_HARD,   LOOPY_GRID_OCTAGONAL },
    {  5,  5, DIFF_HARD,   LOOPY_GRID_FLORET },
    {  5,  4, DIFF_HARD,   LOOPY_GRID_DODECAGONAL },
    {  5,  4, DIFF_HARD,   LOOPY_GRID_GREATDODECAGONAL },
    {  5,  3, DIFF_HARD,   LOOPY_GRID_GREATGREATDODECAGONAL },
    {  5,  4, DIFF_HARD,   LOOPY_GRID_COMPASSDODECAGONAL },
    { 10, 10, DIFF_HARD,   LOOPY_GRID_HATS },
    { 10, 10, DIFF_HARD,   LOOPY_GRID_SPECTRES },
#endif
});

struct State : Cloneable<State, GameState> {
    std::shared_ptr<grid> game_grid;
    std::vector<signed char> clues;
    std::vector<char> lines;
    std::vector<bool> line_errors;
    bool exactly_one_loop = false;
    bool solved = false;
    bool cheated = false;
    int grid_type = 0;

    std::string state_to_text() const;
    std::string encode_solve_move() const;
    int dot_order(int dot, char line_type) const;
    int face_order(int face, char line_type) const;
    void find_unknowns(grid_edge *const *edge_list, int expected_count, int *e) const;
    void add_full_clues(Random rs);
    bool game_has_unique_soln(int diff) const;
    State remove_clues(Random rs, int diff) const;
    bool check_completion();
};

struct UI : GameUI {
    enum Autofollow { AF_OFF, AF_FIXED, AF_ADAPTIVE };
    bool draw_faint_lines = true;
    int autofollow = AF_OFF;
};

struct DrawState : GameDrawState {
    bool started = false;
    int tilesize = 0;
    bool flashing = false;
    std::vector<int> textx;
    std::vector<int> texty;
    std::vector<char> lines;
    std::vector<bool> clue_error;
    std::vector<bool> clue_satisfied;

    void grid_to_screen(const grid *g, int grid_x, int grid_y, int &x, int &y) const noexcept;
    void face_text_pos(const grid *g, grid_face *f, int &xret, int &yret);
    void face_text_bbox(const grid *g, grid_face *f, int &x, int &y, int &w, int &h);
    void edge_bbox(const grid *g, const grid_edge *e, int &x, int &y, int &w, int &h) const noexcept;
    void dot_bbox(const grid *g, const grid_dot *d, int &x, int &y, int &w, int &h) const noexcept;
};

enum SolverStatus {
    SOLVER_SOLVED,
    SOLVER_MISTAKE,
    SOLVER_AMBIGUOUS,
    SOLVER_INCOMPLETE
};

struct SolverState {
    State state;
    SolverStatus solver_status = SOLVER_INCOMPLETE;
    std::vector<int> looplen;
    int diff = DIFF_EASY;

    std::vector<char> dot_yes_count;
    std::vector<char> dot_no_count;
    std::vector<char> face_yes_count;
    std::vector<char> face_no_count;
    std::vector<bool> dot_solved;
    std::vector<bool> face_solved;
    DisjointSet dotdsf;

    std::vector<char> dlines;
    std::optional<DisjointSet> linedsf;

    SolverState(const State &st, int diff_)
        : state(st),
          solver_status(SOLVER_INCOMPLETE),
          looplen(static_cast<std::size_t>(st.game_grid->num_dots), 1),
          diff(diff_),
          dot_yes_count(static_cast<std::size_t>(st.game_grid->num_dots), 0),
          dot_no_count(static_cast<std::size_t>(st.game_grid->num_dots), 0),
          face_yes_count(static_cast<std::size_t>(st.game_grid->num_faces), 0),
          face_no_count(static_cast<std::size_t>(st.game_grid->num_faces), 0),
          dot_solved(static_cast<std::size_t>(st.game_grid->num_dots), false),
          face_solved(static_cast<std::size_t>(st.game_grid->num_faces), false),
          dotdsf(st.game_grid->num_dots)
    {
        int num_edges = st.game_grid->num_edges;
        if (diff >= DIFF_NORMAL)
            dlines.assign(static_cast<std::size_t>(2 * num_edges), 0);
        if (diff >= DIFF_HARD)
            linedsf.emplace(num_edges, DisjointSet::Mode::TrackFlip);
    }

    bool solver_set_line(int i, LineState line_new);
    bool merge_dots(int edge_index);
    bool merge_lines(int i, int j, bool inverse);
    bool dot_setall(int dot, char old_type, LineState new_type);
    bool face_setall(int face, char old_type, LineState new_type);
    bool dline_set_opp_atleastone(const grid_dot *d, int edge);
    bool face_setall_identical(int face_index, LineState line_new);
    int parity_deductions(grid_edge *const *edge_list, int total_parity, int unknown_count);
    int trivial_deductions();
    int dline_deductions();
    int linedsf_deductions();
    int loop_deductions();
    SolverState solve_game_rec() const;
};

namespace {

std::shared_ptr<Grid> make_loopy_grid(const Params &params, const char *grid_desc) {
    return Grid::create(kGridTypes[static_cast<std::size_t>(params.type)],
                        params.w, params.h, grid_desc);
}

std::optional<std::string> extract_grid_desc(std::string_view &desc) {
    auto sep = desc.find(kGridDescSep);
    if (sep == std::string_view::npos)
        return std::nullopt;
    std::string gd(desc.substr(0, sep));
    desc.remove_prefix(sep + 1);
    return gd;
}

} // namespace

std::string State::state_to_text() const {
    int num_faces = game_grid->num_faces;
    std::string out;
    int empty_count = 0;

    for (int i = 0; i < num_faces; ++i) {
        if (clues[i] < 0) {
            if (empty_count > 25) {
                out.push_back(static_cast<char>(empty_count + 'a' - 1));
                empty_count = 0;
            }
            ++empty_count;
        } else {
            if (empty_count) {
                out.push_back(static_cast<char>(empty_count + 'a' - 1));
                empty_count = 0;
            }
            out.push_back(clue_to_char(clues[i]));
        }
    }

    if (empty_count)
        out.push_back(static_cast<char>(empty_count + 'a' - 1));
    return out;
}

std::string State::encode_solve_move() const {
    int num_edges = game_grid->num_edges;
    std::string ret = "S";
    for (int i = 0; i < num_edges; ++i) {
        if (lines[i] == LINE_YES)
            ret += std::to_string(i) + "y";
        else if (lines[i] == LINE_NO)
            ret += std::to_string(i) + "n";
    }
    return ret;
}

namespace {

void legacy_prefs_override(UI &ui_out) {
    static bool initialised = false;
    static int draw_faint_lines = -1;
    static int autofollow = -1;

    if (!initialised) {
        initialised = true;
        draw_faint_lines = getenv_bool("LOOPY_FAINT_LINES", -1);
        if (const char *env = std::getenv("LOOPY_AUTOFOLLOW")) {
            if (std::string_view(env) == "off")
                autofollow = UI::AF_OFF;
            else if (std::string_view(env) == "fixed")
                autofollow = UI::AF_FIXED;
            else if (std::string_view(env) == "adaptive")
                autofollow = UI::AF_ADAPTIVE;
        }
    }

    if (draw_faint_lines != -1)
        ui_out.draw_faint_lines = (draw_faint_lines != 0);
    if (autofollow != -1)
        ui_out.autofollow = autofollow;
}

} // namespace

int State::dot_order(int dot, char line_type) const {
    int n = 0;
    const grid_dot *d = game_grid->dots[dot];
    for (int i = 0; i < d->order; ++i) {
        if (lines[d->edges[i]->index] == line_type)
            ++n;
    }
    return n;
}

int State::face_order(int face, char line_type) const {
    int n = 0;
    const grid_face *f = game_grid->faces[face];
    for (int i = 0; i < f->order; ++i) {
        if (lines[f->edges[i]->index] == line_type)
            ++n;
    }
    return n;
}

bool SolverState::solver_set_line(int i, LineState line_new) {
    assert(line_new != LINE_UNKNOWN);
    if (state.lines[i] == line_new)
        return false;
    state.lines[i] = line_new;

    const grid_edge *e = state.game_grid->edges[i];
    if (line_new == LINE_YES) {
        dot_yes_count[e->dot1->index]++;
        dot_yes_count[e->dot2->index]++;
        if (e->face1) face_yes_count[e->face1->index]++;
        if (e->face2) face_yes_count[e->face2->index]++;
    } else {
        dot_no_count[e->dot1->index]++;
        dot_no_count[e->dot2->index]++;
        if (e->face1) face_no_count[e->face1->index]++;
        if (e->face2) face_no_count[e->face2->index]++;
    }
    return true;
}

bool SolverState::merge_dots(int edge_index) {
    const grid_edge *e = state.game_grid->edges[edge_index];
    int i = dotdsf.canonify(e->dot1->index);
    int j = dotdsf.canonify(e->dot2->index);
    if (i == j)
        return true;

    int len = looplen[i] + looplen[j];
    dotdsf.merge(i, j);
    i = dotdsf.canonify(i);
    looplen[i] = len;
    return false;
}

bool SolverState::merge_lines(int i, int j, bool inverse) {
    assert(i < state.game_grid->num_edges);
    assert(j < state.game_grid->num_edges);

    bool inv_tmp = false;
    i = linedsf->canonify_flip(i, inv_tmp);
    inverse ^= inv_tmp;
    j = linedsf->canonify_flip(j, inv_tmp);
    inverse ^= inv_tmp;

    linedsf->merge_flip(i, j, inverse);
    return (i != j);
}

bool SolverState::dot_setall(int dot, char old_type, LineState new_type) {
    if (old_type == new_type)
        return false;
    bool retval = false;
    const grid_dot *d = state.game_grid->dots[dot];
    for (int i = 0; i < d->order; ++i) {
        int line_index = d->edges[i]->index;
        if (state.lines[line_index] == old_type) {
            bool r = solver_set_line(line_index, new_type);
            assert(r);
            (void)r;
            retval = true;
        }
    }
    return retval;
}

bool SolverState::face_setall(int face, char old_type, LineState new_type) {
    if (old_type == new_type)
        return false;
    bool retval = false;
    const grid_face *f = state.game_grid->faces[face];
    for (int i = 0; i < f->order; ++i) {
        int line_index = f->edges[i]->index;
        if (state.lines[line_index] == old_type) {
            bool r = solver_set_line(line_index, new_type);
            assert(r);
            (void)r;
            retval = true;
        }
    }
    return retval;
}

namespace {

/* ----------------------------------------------------------------------
 * DLine helpers and solver deductions
 */

int dline_index_from_dot(const grid_dot *d, int i) noexcept {
    const grid_edge *e = d->edges[i];
    return 2 * e->index + ((e->dot1 == d) ? 1 : 0);
}

int dline_index_from_face(const grid_face *f, int i) noexcept {
    const grid_edge *e = f->edges[i];
    const grid_dot *d = f->dots[i];
    return 2 * e->index + ((e->dot1 == d) ? 1 : 0);
}

bool is_atleastone(const std::vector<char> &dlines, int index) noexcept {
    return (dlines[index] & 1) != 0;
}

bool set_atleastone(std::vector<char> &dlines, int index) noexcept {
    if (dlines[index] & 1) return false;
    dlines[index] |= 1;
    return true;
}

bool is_atmostone(const std::vector<char> &dlines, int index) noexcept {
    return (dlines[index] & 2) != 0;
}

bool set_atmostone(std::vector<char> &dlines, int index) noexcept {
    if (dlines[index] & 2) return false;
    dlines[index] |= 2;
    return true;
}

} // namespace

bool SolverState::dline_set_opp_atleastone(const grid_dot *d, int edge) {
    int N = d->order;
    for (int opp = 0; opp < N; ++opp) {
        if (opp == edge || opp == edge + 1 || opp == edge - 1) continue;
        if (opp == 0 && edge == N - 1) continue;
        if (opp == N - 1 && edge == 0) continue;
        int opp2 = (opp + 1 == N) ? 0 : opp + 1;
        if (state.lines[d->edges[opp]->index] != LINE_UNKNOWN) continue;
        if (state.lines[d->edges[opp2]->index] != LINE_UNKNOWN) continue;
        return set_atleastone(dlines, dline_index_from_dot(d, opp));
    }
    return false;
}

bool SolverState::face_setall_identical(int face_index, LineState line_new) {
    bool retval = false;
    const grid_face *f = state.game_grid->faces[face_index];
    int N = f->order;
    for (int i = 0; i < N; ++i) {
        int line1_index = f->edges[i]->index;
        if (state.lines[line1_index] != LINE_UNKNOWN) continue;
        for (int j = i + 1; j < N; ++j) {
            int line2_index = f->edges[j]->index;
            if (state.lines[line2_index] != LINE_UNKNOWN) continue;
            bool inv1 = false, inv2 = false;
            int can1 = linedsf->canonify_flip(line1_index, inv1);
            int can2 = linedsf->canonify_flip(line2_index, inv2);
            if (can1 == can2 && inv1 == inv2) {
                solver_set_line(line1_index, line_new);
                solver_set_line(line2_index, line_new);
            }
        }
    }
    return retval;
}

void State::find_unknowns(grid_edge *const *edge_list,
                          int expected_count, int *e) const {
    int c = 0;
    while (c < expected_count) {
        int line_index = (*edge_list)->index;
        if (lines[line_index] == LINE_UNKNOWN)
            e[c++] = line_index;
        ++edge_list;
    }
}

int SolverState::parity_deductions(grid_edge *const *edge_list,
                                   int total_parity, int unknown_count) {
    int min_diff = DIFF_MAX;
    DisjointSet &ldsf = *linedsf;

    if (unknown_count == 2) {
        int e[2];
        state.find_unknowns(edge_list, 2, e);
        if (merge_lines(e[0], e[1], total_parity != 0))
            min_diff = std::min(min_diff, static_cast<int>(DIFF_HARD));
    } else if (unknown_count == 3) {
        int e[3], can[3];
        bool inv[3];
        state.find_unknowns(edge_list, 3, e);
        for (int k = 0; k < 3; ++k)
            can[k] = ldsf.canonify_flip(e[k], inv[k]);
        if (can[0] == can[1]) {
            if (solver_set_line(e[2], (total_parity ^ inv[0] ^ inv[1]) ? LINE_YES : LINE_NO))
                min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
        }
        if (can[0] == can[2]) {
            if (solver_set_line(e[1], (total_parity ^ inv[0] ^ inv[2]) ? LINE_YES : LINE_NO))
                min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
        }
        if (can[1] == can[2]) {
            if (solver_set_line(e[0], (total_parity ^ inv[1] ^ inv[2]) ? LINE_YES : LINE_NO))
                min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
        }
    } else if (unknown_count == 4) {
        int e[4], can[4];
        bool inv[4];
        state.find_unknowns(edge_list, 4, e);
        for (int k = 0; k < 4; ++k)
            can[k] = ldsf.canonify_flip(e[k], inv[k]);
        if (can[0] == can[1]) {
            if (merge_lines(e[2], e[3], (total_parity ^ inv[0] ^ inv[1]) != 0))
                min_diff = std::min(min_diff, static_cast<int>(DIFF_HARD));
        } else if (can[0] == can[2]) {
            if (merge_lines(e[1], e[3], (total_parity ^ inv[0] ^ inv[2]) != 0))
                min_diff = std::min(min_diff, static_cast<int>(DIFF_HARD));
        } else if (can[0] == can[3]) {
            if (merge_lines(e[1], e[2], (total_parity ^ inv[0] ^ inv[3]) != 0))
                min_diff = std::min(min_diff, static_cast<int>(DIFF_HARD));
        } else if (can[1] == can[2]) {
            if (merge_lines(e[0], e[3], (total_parity ^ inv[1] ^ inv[2]) != 0))
                min_diff = std::min(min_diff, static_cast<int>(DIFF_HARD));
        } else if (can[1] == can[3]) {
            if (merge_lines(e[0], e[2], (total_parity ^ inv[1] ^ inv[3]) != 0))
                min_diff = std::min(min_diff, static_cast<int>(DIFF_HARD));
        } else if (can[2] == can[3]) {
            if (merge_lines(e[0], e[1], (total_parity ^ inv[2] ^ inv[3]) != 0))
                min_diff = std::min(min_diff, static_cast<int>(DIFF_HARD));
        }
    }
    return min_diff;
}

int SolverState::trivial_deductions() {
    const grid *g = state.game_grid.get();
    int min_diff = DIFF_MAX;

    for (int i = 0; i < g->num_faces; ++i) {
        const grid_face *f = g->faces[i];
        if (face_solved[i])
            continue;

        int current_yes = face_yes_count[i];
        int current_no = face_no_count[i];

        if (current_yes + current_no == f->order) {
            face_solved[i] = true;
            continue;
        }
        if (state.clues[i] < 0)
            continue;

        if (state.clues[i] < current_yes) {
            solver_status = SOLVER_MISTAKE;
            return DIFF_EASY;
        }
        if (state.clues[i] == current_yes) {
            if (face_setall(i, LINE_UNKNOWN, LINE_NO))
                min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
            face_solved[i] = true;
            continue;
        }

        if (f->order - state.clues[i] < current_no) {
            solver_status = SOLVER_MISTAKE;
            return DIFF_EASY;
        }
        if (f->order - state.clues[i] == current_no) {
            if (face_setall(i, LINE_UNKNOWN, LINE_YES))
                min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
            face_solved[i] = true;
            continue;
        }

        if (f->order - state.clues[i] == current_no + 1 &&
            f->order - current_yes - current_no > 2) {
            int found_e1 = -1, found_e2 = -1;
            for (int j = 0; j < f->order && found_e1 < 0; ++j) {
                int e1 = f->edges[j]->index;
                int e2 = f->edges[j + 1 < f->order ? j + 1 : 0]->index;

                int d = 0;
                if (g->edges[e1]->dot1 == g->edges[e2]->dot1 ||
                    g->edges[e1]->dot1 == g->edges[e2]->dot2) {
                    d = g->edges[e1]->dot1->index;
                } else {
                    assert(g->edges[e1]->dot2 == g->edges[e2]->dot1 ||
                           g->edges[e1]->dot2 == g->edges[e2]->dot2);
                    d = g->edges[e1]->dot2->index;
                }

                if (state.lines[e1] == LINE_UNKNOWN && state.lines[e2] == LINE_UNKNOWN) {
                    for (int k = 0; k < g->dots[d]->order; ++k) {
                        if (state.lines[g->dots[d]->edges[k]->index] == LINE_YES) {
                            found_e1 = e1;
                            found_e2 = e2;
                            break;
                        }
                    }
                }
            }

            if (found_e1 >= 0) {
                for (int j = 0; j < f->order; ++j) {
                    int e = f->edges[j]->index;
                    if (state.lines[e] == LINE_UNKNOWN && e != found_e1 && e != found_e2) {
                        bool r = solver_set_line(e, LINE_YES);
                        assert(r);
                        (void)r;
                        min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
                    }
                }
            }
        }
    }

    for (int i = 0; i < g->num_dots; ++i) {
        const grid_dot *d = g->dots[i];
        if (dot_solved[i])
            continue;

        int yes = dot_yes_count[i];
        int no = dot_no_count[i];
        int unknown = d->order - yes - no;

        if (yes == 0) {
            if (unknown == 0) {
                dot_solved[i] = true;
            } else if (unknown == 1) {
                dot_setall(i, LINE_UNKNOWN, LINE_NO);
                min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
                dot_solved[i] = true;
            }
        } else if (yes == 1) {
            if (unknown == 0) {
                solver_status = SOLVER_MISTAKE;
                return DIFF_EASY;
            } else if (unknown == 1) {
                dot_setall(i, LINE_UNKNOWN, LINE_YES);
                min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
            }
        } else if (yes == 2) {
            if (unknown > 0) {
                dot_setall(i, LINE_UNKNOWN, LINE_NO);
                min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
            }
            dot_solved[i] = true;
        } else {
            solver_status = SOLVER_MISTAKE;
            return DIFF_EASY;
        }
    }

    return min_diff;
}

int SolverState::dline_deductions() {
    const grid *g = state.game_grid.get();
    int min_diff = DIFF_MAX;

    for (int i = 0; i < g->num_faces; ++i) {
        int maxs[kMaxFaceSize][kMaxFaceSize];
        int mins[kMaxFaceSize][kMaxFaceSize];
        const grid_face *f = g->faces[i];
        int N = f->order;
        int clue = state.clues[i];
        assert(N <= kMaxFaceSize);
        if (face_solved[i] || clue < 0)
            continue;

        for (int j = 0; j < N; ++j) {
            auto line1 = static_cast<LineState>(state.lines[f->edges[j]->index]);
            int k = (j + 1 >= N) ? 0 : j + 1;
            maxs[j][k] = (line1 == LINE_NO) ? 0 : 1;
            mins[j][k] = (line1 == LINE_YES) ? 1 : 0;

            int dline_index = dline_index_from_face(f, k);
            auto line2 = static_cast<LineState>(state.lines[f->edges[k]->index]);
            k = (k + 1 >= N) ? 0 : k + 1;

            int tmp = 2;
            if (line1 == LINE_NO) --tmp;
            if (line2 == LINE_NO) --tmp;
            if (tmp == 2 && is_atmostone(dlines, dline_index))
                tmp = 1;
            maxs[j][k] = tmp;

            tmp = 0;
            if (line1 == LINE_YES) ++tmp;
            if (line2 == LINE_YES) ++tmp;
            if (tmp == 0 && is_atleastone(dlines, dline_index))
                tmp = 1;
            mins[j][k] = tmp;
        }

        for (int m = 3; m < N; ++m) {
            for (int j = 0; j < N; ++j) {
                int k = j + m; if (k >= N) k -= N;
                int u = j + 1; if (u >= N) u -= N;
                int v = j + 2; if (v >= N) v -= N;
                maxs[j][k] = std::min(maxs[j][u] + maxs[u][k], maxs[j][v] + maxs[v][k]);
                mins[j][k] = std::max(mins[j][u] + mins[u][k], mins[j][v] + mins[v][k]);
            }
        }

        for (int j = 0; j < N; ++j) {
            int line_index = f->edges[j]->index;
            if (state.lines[line_index] != LINE_UNKNOWN)
                continue;
            int k = (j + 1 >= N) ? 0 : j + 1;

            if (mins[k][j] > clue) {
                solver_status = SOLVER_MISTAKE;
                return DIFF_EASY;
            }
            if (mins[k][j] == clue) {
                solver_set_line(line_index, LINE_NO);
                min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
            }
            if (maxs[k][j] < clue - 1) {
                solver_status = SOLVER_MISTAKE;
                return DIFF_EASY;
            }
            if (maxs[k][j] == clue - 1) {
                solver_set_line(line_index, LINE_YES);
                min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
            }

            if (diff >= DIFF_TRICKY) {
                if (state.lines[f->edges[k]->index] != LINE_UNKNOWN)
                    continue;
                int dline_index = dline_index_from_face(f, k);
                k = (k + 1 >= N) ? 0 : k + 1;

                if (mins[k][j] > clue - 2) {
                    if (set_atmostone(dlines, dline_index))
                        min_diff = std::min(min_diff, static_cast<int>(DIFF_NORMAL));
                }
                if (maxs[k][j] < clue) {
                    if (set_atleastone(dlines, dline_index))
                        min_diff = std::min(min_diff, static_cast<int>(DIFF_NORMAL));
                }
            }
        }
    }

    if (min_diff < DIFF_NORMAL)
        return min_diff;

    for (int i = 0; i < g->num_dots; ++i) {
        const grid_dot *d = g->dots[i];
        int N = d->order;
        if (dot_solved[i])
            continue;
        int yes = dot_yes_count[i];
        int no = dot_no_count[i];
        int unknown = N - yes - no;

        for (int j = 0; j < N; ++j) {
            int k = (j + 1 >= N) ? 0 : j + 1;
            int dline_index = dline_index_from_dot(d, j);
            int line1_index = d->edges[j]->index;
            int line2_index = d->edges[k]->index;
            auto line1 = static_cast<LineState>(state.lines[line1_index]);
            auto line2 = static_cast<LineState>(state.lines[line2_index]);

            if (line1 == LINE_NO || line2 == LINE_NO) {
                if (set_atmostone(dlines, dline_index))
                    min_diff = std::min(min_diff, static_cast<int>(DIFF_NORMAL));
            }
            if (line1 == LINE_YES || line2 == LINE_YES) {
                if (set_atleastone(dlines, dline_index))
                    min_diff = std::min(min_diff, static_cast<int>(DIFF_NORMAL));
            }
            if (is_atmostone(dlines, dline_index)) {
                if (line1 == LINE_YES && line2 == LINE_UNKNOWN) {
                    solver_set_line(line2_index, LINE_NO);
                    min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
                }
                if (line2 == LINE_YES && line1 == LINE_UNKNOWN) {
                    solver_set_line(line1_index, LINE_NO);
                    min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
                }
            }
            if (is_atleastone(dlines, dline_index)) {
                if (line1 == LINE_NO && line2 == LINE_UNKNOWN) {
                    solver_set_line(line2_index, LINE_YES);
                    min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
                }
                if (line2 == LINE_NO && line1 == LINE_UNKNOWN) {
                    solver_set_line(line1_index, LINE_YES);
                    min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
                }
            }
            if (line1 != LINE_UNKNOWN || line2 != LINE_UNKNOWN)
                continue;

            if (yes == 0 && unknown == 2) {
                if (is_atmostone(dlines, dline_index)) {
                    solver_set_line(line1_index, LINE_NO);
                    solver_set_line(line2_index, LINE_NO);
                    min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
                }
                if (is_atleastone(dlines, dline_index)) {
                    solver_set_line(line1_index, LINE_YES);
                    solver_set_line(line2_index, LINE_YES);
                    min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
                }
            }
            if (yes == 1) {
                if (set_atmostone(dlines, dline_index))
                    min_diff = std::min(min_diff, static_cast<int>(DIFF_NORMAL));
                if (unknown == 2 && set_atleastone(dlines, dline_index))
                    min_diff = std::min(min_diff, static_cast<int>(DIFF_NORMAL));
            }

            if (diff >= DIFF_TRICKY && is_atleastone(dlines, dline_index)) {
                for (int opp = 0; opp < N; ++opp) {
                    if (opp == j || opp == j + 1 || opp == j - 1) continue;
                    if (j == 0 && opp == N - 1) continue;
                    if (j == N - 1 && opp == 0) continue;
                    if (set_atmostone(dlines, dline_index_from_dot(d, opp)))
                        min_diff = std::min(min_diff, static_cast<int>(DIFF_NORMAL));
                }
                if (yes == 0 && is_atmostone(dlines, dline_index)) {
                    if (unknown == 3) {
                        for (int opp = 0; opp < N; ++opp) {
                            if (opp == j || opp == k) continue;
                            int opp_index = d->edges[opp]->index;
                            if (state.lines[opp_index] == LINE_UNKNOWN) {
                                solver_set_line(opp_index, LINE_YES);
                                min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
                            }
                        }
                    } else if (unknown == 4) {
                        if (dline_set_opp_atleastone(d, j))
                            min_diff = std::min(min_diff, static_cast<int>(DIFF_NORMAL));
                    }
                }
            }
        }
    }
    return min_diff;
}

int SolverState::linedsf_deductions() {
    const grid *g = state.game_grid.get();
    int min_diff = DIFF_MAX;

    for (int i = 0; i < g->num_faces; ++i) {
        if (face_solved[i])
            continue;
        int clue = state.clues[i];
        if (clue < 0)
            continue;

        int N = g->faces[i]->order;
        int yes = face_yes_count[i];
        if (yes + 1 == clue) {
            if (face_setall_identical(i, LINE_NO))
                min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
        }
        int no = face_no_count[i];
        if (no + 1 == N - clue) {
            if (face_setall_identical(i, LINE_YES))
                min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
        }

        yes = face_yes_count[i];
        int unknown = N - no - yes;
        min_diff = std::min(min_diff, parity_deductions(g->faces[i]->edges,
                                                        (clue - yes) % 2, unknown));
    }

    for (int i = 0; i < g->num_dots; ++i) {
        const grid_dot *d = g->dots[i];
        int N = d->order;
        for (int j = 0; j < N; ++j) {
            int dline_index = dline_index_from_dot(d, j);
            int line1_index = d->edges[j]->index;
            if (state.lines[line1_index] != LINE_UNKNOWN)
                continue;
            int j2 = (j + 1 == N) ? 0 : j + 1;
            int line2_index = d->edges[j2]->index;
            if (state.lines[line2_index] != LINE_UNKNOWN)
                continue;

            bool inv1 = false, inv2 = false;
            int can1 = linedsf->canonify_flip(line1_index, inv1);
            int can2 = linedsf->canonify_flip(line2_index, inv2);
            if (can1 == can2 && inv1 != inv2) {
                if (set_atmostone(dlines, dline_index))
                    min_diff = std::min(min_diff, static_cast<int>(DIFF_NORMAL));
                if (set_atleastone(dlines, dline_index))
                    min_diff = std::min(min_diff, static_cast<int>(DIFF_NORMAL));
                continue;
            }
            if (is_atmostone(dlines, dline_index) && is_atleastone(dlines, dline_index)) {
                if (merge_lines(line1_index, line2_index, true))
                    min_diff = std::min(min_diff, static_cast<int>(DIFF_HARD));
            }
        }

        int yes = dot_yes_count[i];
        int no = dot_no_count[i];
        int unknown = N - yes - no;
        min_diff = std::min(min_diff, parity_deductions(d->edges, yes % 2, unknown));
    }

    for (int i = 0; i < g->num_edges; ++i) {
        bool inv = false;
        int can = linedsf->canonify_flip(i, inv);
        if (can == i)
            continue;
        auto s = static_cast<LineState>(state.lines[can]);
        if (s != LINE_UNKNOWN) {
            if (solver_set_line(i, inv ? opp_line(s) : s))
                min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
        } else {
            s = static_cast<LineState>(state.lines[i]);
            if (s != LINE_UNKNOWN) {
                if (solver_set_line(can, inv ? opp_line(s) : s))
                    min_diff = std::min(min_diff, static_cast<int>(DIFF_EASY));
            }
        }
    }

    return min_diff;
}

int SolverState::loop_deductions() {
    const grid *g = state.game_grid.get();
    int edgecount = 0, clues = 0, satclues = 0, sm1clues = 0;

    for (int i = 0; i < g->num_edges; ++i) {
        if (state.lines[i] == LINE_YES) {
            merge_dots(i);
            ++edgecount;
        }
    }

    for (int i = 0; i < g->num_faces; ++i) {
        int c = state.clues[i];
        if (c >= 0) {
            int o = face_yes_count[i];
            if (o == c) ++satclues;
            else if (o == c - 1) ++sm1clues;
            ++clues;
        }
    }

    int shortest_chainlen = g->num_dots;
    for (int i = 0; i < g->num_dots; ++i) {
        int dots_connected = looplen[dotdsf.canonify(i)];
        if (dots_connected > 1)
            shortest_chainlen = std::min(shortest_chainlen, dots_connected);
    }

    assert(solver_status == SOLVER_INCOMPLETE);

    if (satclues == clues && shortest_chainlen == edgecount) {
        solver_status = SOLVER_SOLVED;
        return DIFF_EASY;
    }

    bool progress = false;
    for (int i = 0; i < g->num_edges; ++i) {
        const grid_edge *e = g->edges[i];
        if (state.lines[i] != LINE_UNKNOWN)
            continue;

        int eqclass = dotdsf.canonify(e->dot1->index);
        if (eqclass != dotdsf.canonify(e->dot2->index))
            continue;

        LineState val = LINE_NO;
        if (looplen[eqclass] == edgecount + 1) {
            int sm1_nearby = 0;
            if (e->face1) {
                int f = e->face1->index;
                int c = state.clues[f];
                if (c >= 0 && face_yes_count[f] == c - 1)
                    ++sm1_nearby;
            }
            if (e->face2) {
                int f = e->face2->index;
                int c = state.clues[f];
                if (c >= 0 && face_yes_count[f] == c - 1)
                    ++sm1_nearby;
            }
            if (sm1clues == sm1_nearby && sm1clues + satclues == clues)
                val = LINE_YES;
        }

        progress = solver_set_line(i, val);
        assert(progress);
        if (val == LINE_YES) {
            solver_status = SOLVER_AMBIGUOUS;
            break;
        }
    }

    return progress ? DIFF_EASY : DIFF_MAX;
}

namespace {

struct SolverStep {
    int (SolverState::*fn)();
    int diff;
};

constexpr std::array<SolverStep, 4> kSolvers = {{
    {&SolverState::trivial_deductions, DIFF_EASY},
    {&SolverState::dline_deductions,   DIFF_NORMAL},
    {&SolverState::linedsf_deductions, DIFF_HARD},
    {&SolverState::loop_deductions,    DIFF_EASY},
}};

} // namespace

SolverState SolverState::solve_game_rec() const {
    SolverState sstate = *this;
    int i = 0;
    int threshold_diff = 0;
    int threshold_index = 0;

    while (i < static_cast<int>(kSolvers.size())) {
        if (sstate.solver_status == SOLVER_MISTAKE)
            return sstate;
        if (sstate.solver_status == SOLVER_SOLVED ||
            sstate.solver_status == SOLVER_AMBIGUOUS)
            break;

        if ((kSolvers[i].diff >= threshold_diff || i >= threshold_index) &&
            kSolvers[i].diff <= sstate.diff) {
            int next_diff = (sstate.*kSolvers[i].fn)();
            if (next_diff != DIFF_MAX) {
                threshold_diff = next_diff;
                threshold_index = i;
                i = 0;
                continue;
            }
        }
        ++i;
    }

    if (sstate.solver_status == SOLVER_SOLVED ||
        sstate.solver_status == SOLVER_AMBIGUOUS) {
        std::replace(sstate.state.lines.begin(), sstate.state.lines.end(),
                     static_cast<char>(LINE_UNKNOWN), static_cast<char>(LINE_NO));
    }

    return sstate;
}

void State::add_full_clues(Random rs) {
    grid *g = game_grid.get();
    std::vector<char> board(static_cast<std::size_t>(g->num_faces));

    generate_loop(g, board.data(), rs.raw(), nullptr, nullptr);

    auto face_colour_of = [&](const grid_face *f) noexcept -> int {
        return f ? static_cast<int>(board[static_cast<std::size_t>(f->index)])
                 : static_cast<int>(FACE_BLACK);
    };

    std::fill(clues.begin(), clues.end(), static_cast<signed char>(0));
    for (int i = 0; i < g->num_edges; ++i) {
        const grid_edge *e = g->edges[i];
        const grid_face *f1 = e->face1;
        const grid_face *f2 = e->face2;
        int c1 = face_colour_of(f1);
        int c2 = face_colour_of(f2);
        assert(c1 != FACE_GREY);
        assert(c2 != FACE_GREY);
        if (c1 != c2) {
            if (f1) clues[f1->index]++;
            if (f2) clues[f2->index]++;
        }
    }
}

bool State::game_has_unique_soln(int diff) const {
    SolverState sstate(*this, diff);
    SolverState sstate_new = sstate.solve_game_rec();
    assert(sstate_new.solver_status != SOLVER_MISTAKE);
    return sstate_new.solver_status == SOLVER_SOLVED;
}

State State::remove_clues(Random rs, int diff) const {
    int num_faces = game_grid->num_faces;
    State ret = *this;
    std::vector<int> face_list(static_cast<std::size_t>(num_faces));
    for (int n = 0; n < num_faces; ++n)
        face_list[n] = n;
    rs.shuffle(std::span<int>(face_list));

    for (int n = 0; n < num_faces; ++n) {
        signed char saved = ret.clues[face_list[n]];
        ret.clues[face_list[n]] = -1;
        if (!ret.game_has_unique_soln(diff))
            ret.clues[face_list[n]] = saved;
    }
    return ret;
}

bool State::check_completion() {
    const grid *g = game_grid.get();
    enum { COMP_NONE, COMP_LOOP, COMP_PATH, COMP_SILLY, COMP_EMPTY };

    std::fill(line_errors.begin(), line_errors.end(), false);

    DisjointSet dsf(g->num_dots);
    for (int i = 0; i < g->num_edges; ++i) {
        if (lines[i] == LINE_YES) {
            const grid_edge *e = g->edges[i];
            dsf.merge(e->dot1->index, e->dot2->index);
        }
    }

    std::vector<int> component_state(static_cast<std::size_t>(g->num_dots));
    for (int i = 0; i < g->num_dots; ++i)
        component_state[i] = (dsf.canonify(i) == i) ? COMP_LOOP : COMP_NONE;

    for (int i = 0; i < g->num_dots; ++i) {
        int comp = dsf.canonify(i);
        int yes = dot_order(i, LINE_YES);
        int unknown = dot_order(i, LINE_UNKNOWN);
        if ((yes == 1 && unknown == 0) || yes >= 3) {
            const grid_dot *d = g->dots[i];
            for (int j = 0; j < d->order; ++j) {
                int e = d->edges[j]->index;
                if (lines[e] == LINE_YES)
                    line_errors[e] = true;
            }
            component_state[comp] = COMP_SILLY;
        } else if (yes == 0) {
            component_state[comp] = COMP_EMPTY;
        } else if (yes == 1) {
            if (component_state[comp] != COMP_SILLY)
                component_state[comp] = COMP_PATH;
        }
    }

    int nsilly = 0, nloop = 0, npath = 0;
    int total_pathsize = 0;
    int largest_comp = -1, largest_size = -1;
    for (int i = 0; i < g->num_dots; ++i) {
        if (component_state[i] == COMP_SILLY) {
            ++nsilly;
        } else if (component_state[i] == COMP_PATH) {
            total_pathsize += dsf.component_size(i);
            npath = 1;
        } else if (component_state[i] == COMP_LOOP) {
            ++nloop;
            int this_size = dsf.component_size(i);
            if (this_size > largest_size) {
                largest_comp = i;
                largest_size = this_size;
            }
        }
    }
    if (largest_size < total_pathsize) {
        largest_comp = -1;
        largest_size = total_pathsize;
    }

    if (nloop > 0 && nloop + npath > 1) {
        for (int i = 0; i < g->num_edges; ++i) {
            if (lines[i] == LINE_YES) {
                int comp = dsf.canonify(g->edges[i]->dot1->index);
                if ((component_state[comp] == COMP_PATH && largest_comp != -1) ||
                    (component_state[comp] == COMP_LOOP && comp != largest_comp))
                    line_errors[i] = true;
            }
        }
    }

    if (nloop == 1 && npath == 0 && nsilly == 0) {
        bool ret = true;
        for (int i = 0; i < g->num_faces; ++i) {
            int c = clues[i];
            if (c >= 0 && face_order(i, LINE_YES) != c) {
                ret = false;
                break;
            }
        }
        exactly_one_loop = true;
        return ret;
    }

    exactly_one_loop = false;
    return false;
}

/* ----------------------------------------------------------------------
 * Drawing helpers
 */

void DrawState::grid_to_screen(const grid *g,
                               int grid_x, int grid_y, int &x, int &y) const noexcept {
    x = (grid_x - g->lowest_x) * tilesize / g->tilesize + border_for(tilesize);
    y = (grid_y - g->lowest_y) * tilesize / g->tilesize + border_for(tilesize);
}

void DrawState::face_text_pos(const grid *g, grid_face *f, int &xret, int &yret) {
    int faceindex = f->index;
    if (textx[faceindex] >= 0) {
        xret = textx[faceindex];
        yret = texty[faceindex];
        return;
    }
    f->find_incentre();
    grid_to_screen(g, f->ix, f->iy, textx[faceindex], texty[faceindex]);
    xret = textx[faceindex];
    yret = texty[faceindex];
}

void DrawState::face_text_bbox(const grid *g, grid_face *f,
                               int &x, int &y, int &w, int &h) {
    int xx = 0, yy = 0;
    face_text_pos(g, f, xx, yy);
    x = xx - tilesize * 5 / 4 - 1;
    y = yy - tilesize / 4 - 3;
    w = tilesize * 5 / 2 + 2;
    h = tilesize / 2 + 5;
}

void DrawState::edge_bbox(const grid *g, const grid_edge *e,
                          int &x, int &y, int &w, int &h) const noexcept {
    int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    grid_to_screen(g, e->dot1->x, e->dot1->y, x1, y1);
    grid_to_screen(g, e->dot2->x, e->dot2->y, x2, y2);
    int margin = (tilesize + 15) / 16;
    int xmin = std::min(x1, x2) - margin;
    int xmax = std::max(x1, x2) + margin;
    int ymin = std::min(y1, y2) - margin;
    int ymax = std::max(y1, y2) + margin;
    x = xmin;
    y = ymin;
    w = xmax - xmin + 1;
    h = ymax - ymin + 1;
}

void DrawState::dot_bbox(const grid *g, const grid_dot *d,
                         int &x, int &y, int &w, int &h) const noexcept {
    int x1 = 0, y1 = 0;
    grid_to_screen(g, d->x, d->y, x1, y1);
    int margin = (tilesize * 5 + 63) / 64;
    x = x1 - margin;
    y = y1 - margin;
    w = 2 * margin + 1;
    h = 2 * margin + 1;
}

namespace {

void redraw_clue(Drawing dr, DrawState &ds, const State &state, int i) {
    const grid *g = state.game_grid.get();
    grid_face *f = g->faces[i];
    int x = 0, y = 0;
    ds.face_text_pos(g, f, x, y);
    int col = ds.clue_error[i] ? COL_MISTAKE :
              ds.clue_satisfied[i] ? COL_SATISFIED : COL_FOREGROUND;
    dr.text(x, y, FONT_VARIABLE, ds.tilesize / 2,
            ALIGN_VCENTRE | ALIGN_HCENTRE, col, std::to_string(state.clues[i]));
}

constexpr std::array<int, 5> kLineRedrawPhases = {
    COL_FAINT, COL_LINEUNKNOWN, COL_FOREGROUND, COL_HIGHLIGHT, COL_MISTAKE
};

void redraw_line(Drawing dr, const DrawState &ds, const UI &ui,
                 const State &state, int i, int phase) {
    const grid *g = state.game_grid.get();
    const grid_edge *e = g->edges[i];

    int line_colour = COL_FOREGROUND;
    if (state.line_errors[i])
        line_colour = COL_MISTAKE;
    else if (state.lines[i] == LINE_UNKNOWN)
        line_colour = COL_LINEUNKNOWN;
    else if (state.lines[i] == LINE_NO)
        line_colour = COL_FAINT;
    else if (ds.flashing)
        line_colour = COL_HIGHLIGHT;

    if (line_colour != kLineRedrawPhases[static_cast<std::size_t>(phase)])
        return;

    int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    ds.grid_to_screen(g, e->dot1->x, e->dot1->y, x1, y1);
    ds.grid_to_screen(g, e->dot2->x, e->dot2->y, x2, y2);

    if (line_colour == COL_FAINT) {
        if (ui.draw_faint_lines)
            dr.thick_line(static_cast<float>(ds.tilesize / 24.0),
                          x1 + 0.5f, y1 + 0.5f, x2 + 0.5f, y2 + 0.5f,
                          line_colour);
    } else {
        dr.thick_line(static_cast<float>(ds.tilesize * 3 / 32.0),
                      x1 + 0.5f, y1 + 0.5f, x2 + 0.5f, y2 + 0.5f,
                      line_colour);
    }
}

void redraw_dot(Drawing dr, const DrawState &ds, const State &state, int i) {
    const grid *g = state.game_grid.get();
    const grid_dot *d = g->dots[i];
    int x = 0, y = 0;
    ds.grid_to_screen(g, d->x, d->y, x, y);
    dr.circle(x, y, static_cast<int>(ds.tilesize * 2.5 / 32.0),
              COL_FOREGROUND, COL_FOREGROUND);
}

constexpr bool boxes_intersect(int x0, int y0, int w0, int h0,
                               int x1, int y1, int w1, int h1) noexcept {
    return (x0 < x1 + w1 && x1 < x0 + w0 && y0 < y1 + h1 && y1 < y0 + h0);
}

void redraw_in_rect(Drawing dr, DrawState &ds, const UI &ui, const State &state,
                    int x, int y, int w, int h) {
    const grid *g = state.game_grid.get();
    {
        auto clip_guard = dr.scoped_clip(x, y, w, h);
        dr.rect(x, y, w, h, COL_BACKGROUND);

        int bx = 0, by = 0, bw = 0, bh = 0;
        for (int i = 0; i < g->num_faces; ++i) {
            if (state.clues[i] >= 0) {
                ds.face_text_bbox(g, g->faces[i], bx, by, bw, bh);
                if (boxes_intersect(x, y, w, h, bx, by, bw, bh))
                    redraw_clue(dr, ds, state, i);
            }
        }
        for (int phase = 0; phase < static_cast<int>(kLineRedrawPhases.size()); ++phase) {
            for (int i = 0; i < g->num_edges; ++i) {
                ds.edge_bbox(g, g->edges[i], bx, by, bw, bh);
                if (boxes_intersect(x, y, w, h, bx, by, bw, bh))
                    redraw_line(dr, ds, ui, state, i, phase);
            }
        }
        for (int i = 0; i < g->num_dots; ++i) {
            ds.dot_bbox(g, g->dots[i], bx, by, bw, bh);
            if (boxes_intersect(x, y, w, h, bx, by, bw, bh))
                redraw_dot(dr, ds, state, i);
        }
    }
    dr.update(x, y, w, h);
}

void add_preset_with_title(PresetMenu *menu, const PresetSpec &spec) {
    auto p = std::make_unique<Params>(spec.w, spec.h, spec.diff, spec.type);
    std::string title = std::to_string(spec.h) + "x" + std::to_string(spec.w) + " " +
                        kGridNames[static_cast<std::size_t>(spec.type)] + " - " +
                        kDiffNames[static_cast<std::size_t>(spec.diff)];
    menu->add_preset(std::move(title), std::move(p));
}

} // namespace

class LoopyGame final : public Game {
public:
    const char *name() const override { return "Loopy"; }
    const char *winhelp_topic() const override { return "games.loopy"; }
    const char *htmlhelp_topic() const override { return "loopy"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool has_preset_menu() const override { return true; }
    bool can_configure() const override { return true; }
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &gp) const override {
        return static_cast<const Params &>(gp).type == 0;
    }
    bool has_prefs() const override { return true; }
    bool can_print() const override { return true; }
    bool can_print_in_colour() const override { return false; }
    int flags() const override { return STYLUS_SUPPORT; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>();
    }

    std::unique_ptr<PresetMenu> preset_menu() const override {
        auto top = std::make_unique<PresetMenu>();
        for (const auto &spec : kPresetsTop)
            add_preset_with_title(top.get(), spec);

        PresetMenu *more = top->add_submenu("More...");
        for (const auto &spec : kPresetsMore)
            add_preset_with_title(more, spec);

        return top;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &params = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();

        params.h = params.w = std::atoi(p);
        params.diff = DIFF_EASY;
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            params.h = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        }
        if (*p == 't') {
            ++p;
            params.type = std::atoi(p);
            while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        }
        if (*p == 'd') {
            ++p;
            for (int i = 0; i < DIFF_MAX; ++i)
                if (*p == kDiffChars[static_cast<std::size_t>(i)])
                    params.diff = i;
            if (*p) ++p;
        }
    }

    std::string encode_params(const GameParams &gp, bool full) const override {
        const auto &p = static_cast<const Params &>(gp);
        std::string out = std::to_string(p.w) + "x" + std::to_string(p.h) +
                          "t" + std::to_string(p.type);
        if (full) {
            out.push_back('d');
            out.push_back(kDiffChars[static_cast<std::size_t>(p.diff)]);
        }
        return out;
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::integer("Width", p.w),
            ConfigField::integer("Height", p.h),
            ConfigField::choices("Grid type", kGridConfigs, p.type),
            ConfigField::choices("Difficulty", kDiffConfig, p.diff),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            std::atoi(cfg[0].sval.c_str()),
            std::atoi(cfg[1].sval.c_str()),
            cfg[3].selected,
            cfg[2].selected);
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        if (p.type < 0 || p.type >= NUM_GRID_TYPES)
            return "Illegal grid type";
        const auto &lim = kGridSizeLimits[static_cast<std::size_t>(p.type)];
        if (p.w < lim.amin || p.h < lim.amin)
            return lim.aerr;
        if (p.w < lim.omin && p.h < lim.omin)
            return lim.oerr;
        if (const char *err = Grid::validate_params(kGridTypes[static_cast<std::size_t>(p.type)],
                                                    p.w, p.h))
            return err;
        assert(p.diff < DIFF_MAX);
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        std::optional<std::string> grid_desc = Grid::new_desc(
            kGridTypes[static_cast<std::size_t>(params.type)],
            params.w, params.h, rs.raw());

        State state;
        state.game_grid = make_loopy_grid(params, grid_desc ? grid_desc->c_str() : nullptr);
        int num_faces = state.game_grid->num_faces;
        int num_edges = state.game_grid->num_edges;
        state.clues.resize(static_cast<std::size_t>(num_faces));
        state.lines.assign(static_cast<std::size_t>(num_edges), LINE_UNKNOWN);
        state.line_errors.assign(static_cast<std::size_t>(num_edges), false);
        state.grid_type = params.type;

        while (true) {
            std::fill(state.lines.begin(), state.lines.end(), static_cast<char>(LINE_UNKNOWN));
            std::fill(state.line_errors.begin(), state.line_errors.end(), false);
            state.solved = false;
            state.cheated = false;

            do {
                state.add_full_clues(rs);
            } while (!state.game_has_unique_soln(params.diff));

            state = state.remove_clues(rs, params.diff);

            if (params.diff > 0 && state.game_has_unique_soln(params.diff - 1))
                continue;
            break;
        }

        std::string game_desc = state.state_to_text();
        std::string retval = grid_desc ? (*grid_desc + kGridDescSep + game_desc) : game_desc;
        assert(!validate_desc(params, retval));
        return retval;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        auto grid_desc = extract_grid_desc(desc);
        if (const char *err = Grid::validate_desc(
                kGridTypes[static_cast<std::size_t>(params.type)],
                params.w, params.h, grid_desc ? grid_desc->c_str() : nullptr))
            return err;

        auto g = make_loopy_grid(params, grid_desc ? grid_desc->c_str() : nullptr);
        int count = 0;
        for (char ch : desc) {
            if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z')) {
                ++count;
            } else if (ch >= 'a') {
                count += ch - 'a' + 1;
            } else {
                return "Unknown character in description";
            }
        }

        if (count < g->num_faces) return "Description too short for board size";
        if (count > g->num_faces) return "Description too long for board size";
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        auto grid_desc = extract_grid_desc(desc);

        auto state = std::make_unique<State>();
        state->game_grid = make_loopy_grid(params, grid_desc ? grid_desc->c_str() : nullptr);
        int num_faces = state->game_grid->num_faces;
        int num_edges = state->game_grid->num_edges;

        state->clues.resize(static_cast<std::size_t>(num_faces));
        state->lines.assign(static_cast<std::size_t>(num_edges), LINE_UNKNOWN);
        state->line_errors.assign(static_cast<std::size_t>(num_edges), false);
        state->grid_type = params.type;

        int empties_to_make = 0;
        std::size_t dp = 0;
        for (int i = 0; i < num_faces; ++i) {
            if (empties_to_make) {
                --empties_to_make;
                state->clues[i] = -1;
                continue;
            }
            assert(dp < desc.size());
            char ch = desc[dp++];
            int n = ch - '0';
            int n2 = ch - 'A' + 10;
            if (n >= 0 && n < 10) {
                state->clues[i] = static_cast<signed char>(n);
            } else if (n2 >= 10 && n2 < 36) {
                state->clues[i] = static_cast<signed char>(n2);
            } else {
                n = ch - 'a' + 1;
                assert(n > 0);
                state->clues[i] = -1;
                empties_to_make = n - 1;
            }
        }

        return state;
    }

    std::optional<std::string> solve(const GameState &orig, const GameState &,
                                     const char *, const char **) const override {
        const auto &state = static_cast<const State &>(orig);
        SolverState sstate(state, DIFF_MAX);
        SolverState new_sstate = sstate.solve_game_rec();
        return new_sstate.state.encode_solve_move();
    }

    std::string text_format(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        const grid *g = state.game_grid.get();
        assert(state.grid_type == 0);

        const grid_face *f = g->faces[0];
        assert(f->order == 4);
        int cell_size = std::abs(f->dots[0]->x - f->dots[2]->x);
        int w = (g->highest_x - g->lowest_x) / cell_size;
        int h = (g->highest_y - g->lowest_y) / cell_size;

        int W = 2 * w + 2;
        int H = 2 * h + 1;
        std::string ret(static_cast<std::size_t>(W * H), ' ');
        for (int y = 0; y < H; ++y)
            ret[static_cast<std::size_t>(y * W + W - 1)] = '\n';

        for (int i = 0; i < g->num_edges; ++i) {
            const grid_edge *e = g->edges[i];
            int x1 = (e->dot1->x - g->lowest_x) / cell_size;
            int x2 = (e->dot2->x - g->lowest_x) / cell_size;
            int y1 = (e->dot1->y - g->lowest_y) / cell_size;
            int y2 = (e->dot2->y - g->lowest_y) / cell_size;
            int x = x1 + x2;
            int y = y1 + y2;
            switch (state.lines[i]) {
                case LINE_YES:
                    ret[static_cast<std::size_t>(y * W + x)] = (y1 == y2) ? '-' : '|';
                    break;
                case LINE_NO:
                    ret[static_cast<std::size_t>(y * W + x)] = 'x';
                    break;
                case LINE_UNKNOWN:
                    break;
                default:
                    assert(!"Illegal line state");
            }
        }

        for (int i = 0; i < g->num_faces; ++i) {
            f = g->faces[i];
            assert(f->order == 4);
            int x1 = (f->dots[0]->x - g->lowest_x) / cell_size;
            int x2 = (f->dots[2]->x - g->lowest_x) / cell_size;
            int y1 = (f->dots[0]->y - g->lowest_y) / cell_size;
            int y2 = (f->dots[2]->y - g->lowest_y) / cell_size;
            ret[static_cast<std::size_t>((y1 + y2) * W + (x1 + x2))] = clue_to_char(state.clues[i]);
        }

        return ret;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        auto ui = std::make_unique<UI>();
        legacy_prefs_override(*ui);
        return ui;
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        auto &ui = static_cast<UI &>(gui);
        return {
            ConfigField::boolean("Draw excluded grid lines faintly",
                                 ui.draw_faint_lines, "draw-faint-lines"),
            ConfigField::choices("Auto-follow unique paths of edges",
                                 ":No:Based on grid only:Based on grid and game state",
                                 ui.autofollow, "auto-follow", ":off:fixed:adaptive"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        auto &ui = static_cast<UI &>(gui);
        ui.draw_faint_lines = cfg[PREF_DRAW_FAINT_LINES].bval;
        ui.autofollow = cfg[PREF_AUTO_FOLLOW].selected;
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        const auto &ui = *static_cast<const UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        grid *g = state.game_grid.get();
        bool stylus = (button & MOD_STYLUS) != 0;

        button = STRIP_BUTTON_MODIFIERS(button);

        x -= border_for(ds.tilesize);
        y -= border_for(ds.tilesize);
        x = x * g->tilesize / ds.tilesize + g->lowest_x;
        y = y * g->tilesize / ds.tilesize + g->lowest_y;

        grid_edge *e = g->nearest_edge(x, y);
        if (!e)
            return MoveResult::none();

        int i = e->index;
        auto old_state = static_cast<LineState>(state.lines[i]);
        char button_char = ' ';

        switch (button) {
            case LEFT_BUTTON:
                switch (old_state) {
                    case LINE_UNKNOWN: button_char = 'y'; break;
                    case LINE_YES: button_char = stylus ? 'n' : 'u'; break;
                    case LINE_NO: button_char = 'u'; break;
                }
                break;
            case MIDDLE_BUTTON:
                button_char = 'u';
                break;
            case RIGHT_BUTTON:
                switch (old_state) {
                    case LINE_UNKNOWN: button_char = 'n'; break;
                    case LINE_NO: button_char = stylus ? 'y' : 'u'; break;
                    case LINE_YES: button_char = 'u'; break;
                }
                break;
            default:
                return MoveResult::none();
        }

        std::string movebuf = std::to_string(i);
        movebuf.push_back(button_char);

        if (ui.autofollow != UI::AF_OFF) {
            bool loop_closed = false;
            for (int dotid = 0; dotid < 2 && !loop_closed; ++dotid) {
                grid_dot *dot = (dotid == 0) ? e->dot1 : e->dot2;
                grid_edge *e_this = e;

                while (true) {
                    int n_found = 0;
                    grid_edge *e_next = nullptr;
                    for (int j = 0; j < dot->order; ++j) {
                        grid_edge *e_candidate = dot->edges[j];
                        int i_candidate = e_candidate->index;
                        if (e_candidate != e_this &&
                            (ui.autofollow == UI::AF_FIXED ||
                             state.lines[i] == LINE_NO ||
                             state.lines[i_candidate] != LINE_NO)) {
                            e_next = e_candidate;
                            ++n_found;
                        }
                    }

                    if (n_found != 1 || state.lines[e_next->index] != state.lines[i])
                        break;

                    if (e_next == e) {
                        loop_closed = true;
                        break;
                    }

                    dot = (e_next->dot1 != dot) ? e_next->dot1 : e_next->dot2;
                    e_this = e_next;
                    movebuf += std::to_string(e_this->index);
                    movebuf.push_back(button_char);
                }
            }
        }

        return MoveResult::move(std::move(movebuf));
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move_sv) const override {
        const auto &state = static_cast<const State &>(gs);
        auto newstate = std::make_unique<State>(state);

        std::string mstr(move_sv);
        const char *move = mstr.c_str();

        if (move[0] == 'S') {
            ++move;
            newstate->cheated = true;
        }

        while (*move) {
            int i = std::atoi(move);
            if (i < 0 || i >= newstate->game_grid->num_edges)
                return nullptr;
            move += std::strspn(move, "1234567890");
            switch (*move++) {
                case 'y': newstate->lines[i] = LINE_YES; break;
                case 'n': newstate->lines[i] = LINE_NO; break;
                case 'u': newstate->lines[i] = LINE_UNKNOWN; break;
                default: return nullptr;
            }
        }

        if (newstate->check_completion())
            newstate->solved = true;

        return newstate;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *,
                      int &x, int &y) const override {
        const auto &params = static_cast<const Params &>(gp);
        int g_tilesize = 0, grid_width = 0, grid_height = 0;
        Grid::compute_size(kGridTypes[static_cast<std::size_t>(params.type)],
                           params.w, params.h, &g_tilesize, &grid_width, &grid_height);
        x = grid_width * tilesize / g_tilesize + 2 * border_for(tilesize) + 1;
        y = grid_height * tilesize / g_tilesize + 2 * border_for(tilesize) + 1;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &,
                  int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3];
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND]  = {bg[0], bg[1], bg[2]};
        ret[COL_FOREGROUND]  = {0.0f, 0.0f, 0.0f};
        ret[COL_LINEUNKNOWN] = {bg[0] * 0.9f, bg[1] * 0.9f, 0.0f};
        ret[COL_HIGHLIGHT]   = {1.0f, 1.0f, 1.0f};
        ret[COL_MISTAKE]     = {1.0f, 0.0f, 0.0f};
        ret[COL_SATISFIED]   = {0.0f, 0.0f, 0.0f};
        ret[COL_FAINT]       = {bg[0] * 0.9f, bg[1] * 0.9f, bg[2] * 0.9f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        int num_faces = state.game_grid->num_faces;
        int num_edges = state.game_grid->num_edges;

        auto ds = std::make_unique<DrawState>();
        ds->lines.assign(static_cast<std::size_t>(num_edges), LINE_UNKNOWN);
        ds->clue_error.assign(static_cast<std::size_t>(num_faces), false);
        ds->clue_satisfied.assign(static_cast<std::size_t>(num_faces), false);
        ds->textx.assign(static_cast<std::size_t>(num_faces), -1);
        ds->texty.assign(static_cast<std::size_t>(num_faces), -1);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds, const GameState *,
                const GameState &new_gs, int, const GameUI *gui,
                float, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto &ui = *static_cast<const UI *>(gui);
        const grid *g = state.game_grid.get();
        int border = border_for(ds.tilesize);

        bool redraw_everything = !ds.started;
        std::array<int, kRedrawObjectsLimit> edges{}, faces{};
        int nedges = 0, nfaces = 0;

        for (int i = 0; i < g->num_faces; ++i) {
            int n = state.clues[i];
            if (n < 0) continue;
            int sides = g->faces[i]->order;
            int yes_order = state.face_order(i, LINE_YES);
            int no_order = state.exactly_one_loop
                               ? (sides - yes_order)
                               : state.face_order(i, LINE_NO);
            bool clue_mistake = (yes_order > n || no_order > (sides - n));
            bool clue_satisfied = (yes_order == n && no_order == (sides - n));

            if (clue_mistake != ds.clue_error[i] ||
                clue_satisfied != ds.clue_satisfied[i]) {
                ds.clue_error[i] = clue_mistake;
                ds.clue_satisfied[i] = clue_satisfied;
                if (nfaces == kRedrawObjectsLimit)
                    redraw_everything = true;
                else
                    faces[nfaces++] = i;
            }
        }

        bool flash_changed = false;
        if (flashtime > 0.0f &&
            (flashtime <= kFlashTime / 3.0f || flashtime >= kFlashTime * 2.0f / 3.0f)) {
            flash_changed = !ds.flashing;
            ds.flashing = true;
        } else {
            flash_changed = ds.flashing;
            ds.flashing = false;
        }

        for (int i = 0; i < g->num_edges; ++i) {
            char new_ds = state.line_errors[i] ? static_cast<char>(DS_LINE_ERROR)
                                               : state.lines[i];
            if (new_ds != ds.lines[i] || (flash_changed && state.lines[i] == LINE_YES)) {
                ds.lines[i] = new_ds;
                if (nedges == kRedrawObjectsLimit)
                    redraw_everything = true;
                else
                    edges[nedges++] = i;
            }
        }

        if (redraw_everything) {
            int w = (g->highest_x - g->lowest_x) * ds.tilesize / g->tilesize;
            int h = (g->highest_y - g->lowest_y) * ds.tilesize / g->tilesize;
            redraw_in_rect(dr, ds, ui, state, 0, 0, w + 2 * border + 1, h + 2 * border + 1);
        } else {
            for (int i = 0; i < nfaces; ++i) {
                int x = 0, y = 0, w = 0, h = 0;
                ds.face_text_bbox(g, g->faces[faces[i]], x, y, w, h);
                redraw_in_rect(dr, ds, ui, state, x, y, w, h);
            }
            for (int i = 0; i < nedges; ++i) {
                int x = 0, y = 0, w = 0, h = 0;
                ds.edge_bbox(g, g->edges[edges[i]], x, y, w, h);
                redraw_in_rect(dr, ds, ui, state, x, y, w, h);
            }
        }

        ds.started = true;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        if (!oldstate.solved && newstate.solved &&
            !oldstate.cheated && !newstate.cheated)
            return kFlashTime;
        return 0.0f;
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).solved ? +1 : 0;
    }

    void print_size(const GameParams &gp, const GameUI *gui,
                    float *x, float *y) const override {
        int pw = 0, ph = 0;
        compute_size(gp, 700, gui, pw, ph);
        *x = pw / 100.0f;
        *y = ph / 100.0f;
    }

    void print(Drawing dr, const GameState &gs, const GameUI *,
               int tilesize) const override {
        const auto &state = static_cast<const State &>(gs);
        const grid *g = state.game_grid.get();
        int ink = dr.print_mono_colour( 0);

        DrawState ds;
        ds.tilesize = tilesize;
        ds.textx.assign(static_cast<std::size_t>(g->num_faces), -1);
        ds.texty.assign(static_cast<std::size_t>(g->num_faces), -1);

        for (int i = 0; i < g->num_dots; ++i) {
            int x = 0, y = 0;
            ds.grid_to_screen(g, g->dots[i]->x, g->dots[i]->y, x, y);
            dr.circle(x, y, ds.tilesize / 15, ink, ink);
        }

        for (int i = 0; i < g->num_faces; ++i) {
            if (state.clues[i] >= 0) {
                int x = 0, y = 0;
                ds.face_text_pos(g, g->faces[i], x, y);
                dr.text(x, y, FONT_VARIABLE, ds.tilesize / 2,
                        ALIGN_VCENTRE | ALIGN_HCENTRE, ink,
                        std::to_string(state.clues[i]));
            }
        }

        for (int i = 0; i < g->num_edges; ++i) {
            int thickness = (state.lines[i] == LINE_YES) ? 30 : 150;
            const grid_edge *e = g->edges[i];
            int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
            ds.grid_to_screen(g, e->dot1->x, e->dot1->y, x1, y1);
            ds.grid_to_screen(g, e->dot2->x, e->dot2->y, x2, y2);
            if (state.lines[i] == LINE_YES) {
                double d = std::hypot(static_cast<double>(x1 - x2),
                                      static_cast<double>(y1 - y2));
                double dx = ((x2 - x1) / d) * ds.tilesize / thickness;
                double dy = ((y2 - y1) / d) * ds.tilesize / thickness;
                std::array<int, 8> points = {
                    x1 + static_cast<int>(dy), y1 - static_cast<int>(dx),
                    x1 - static_cast<int>(dy), y1 + static_cast<int>(dx),
                    x2 - static_cast<int>(dy), y2 + static_cast<int>(dx),
                    x2 + static_cast<int>(dy), y2 - static_cast<int>(dx),
                };
                dr.polygon(points, ink, ink);
            } else {
                constexpr int divisions = 6;
                for (int j = 1; j < divisions; ++j) {
                    int x = (x1 * (divisions - j) + x2 * j) / divisions;
                    int y = (y1 * (divisions - j) + y2 * j) / divisions;
                    dr.circle(x, y, ds.tilesize / thickness, ink, ink);
                }
            }
        }
    }
};

} // namespace puzzles::loopy_game

PUZZLES_REGISTER_GAME(loopy, puzzles::loopy_game::LoopyGame)

#ifdef STANDALONE_SOLVER

int main(int argc, char **argv) {
    using namespace puzzles::loopy_game;
    LoopyGame game;
    const char *progname = argv[0];
    char *id = nullptr;
    bool grade = false;

    while (--argc > 0) {
        char *p = *++argv;
        if (std::string_view(p) == "-g") {
            grade = true;
        } else if (*p == '-') {
            std::fprintf(stderr, "%s: unrecognised option `%s'\n", progname, p);
            return 1;
        } else {
            id = p;
        }
    }

    if (!id) {
        std::fprintf(stderr, "usage: %s [-g | -v] <game_id>\n", progname);
        return 1;
    }

    char *desc = std::strchr(id, ':');
    if (!desc) {
        std::fprintf(stderr, "%s: game id expects a colon in it\n", progname);
        return 1;
    }
    *desc++ = '\0';

    auto gp = game.default_params();
    game.decode_params(*gp, id);
    if (const char *err = game.validate_desc(*gp, desc)) {
        std::fprintf(stderr, "%s: %s\n", progname, err);
        return 1;
    }
    auto gs = game.new_game(nullptr, *gp, desc);
    const auto &s = static_cast<const State &>(*gs);

    int ret = -1;
    int diff = 0;
    for (; diff < DIFF_MAX; ++diff) {
        SolverState sstate(s, diff);
        SolverState sstate_new = sstate.solve_game_rec();

        if (sstate_new.solver_status == SOLVER_MISTAKE)
            ret = 0;
        else if (sstate_new.solver_status == SOLVER_SOLVED)
            ret = 1;
        else
            ret = 2;

        if (ret < 2)
            break;
    }

    if (diff == DIFF_MAX) {
        if (grade)
            std::printf("Difficulty rating: harder than Hard, or ambiguous\n");
        else
            std::printf("Unable to find a unique solution\n");
    } else if (grade) {
        if (ret == 0)
            std::printf("Difficulty rating: impossible (no solution exists)\n");
        else if (ret == 1)
            std::printf("Difficulty rating: %s\n",
                        kDiffNames[static_cast<std::size_t>(diff)]);
    } else {
        SolverState sstate(s, diff);
        SolverState sstate_new = sstate.solve_game_rec();

        if (sstate_new.solver_status == SOLVER_MISTAKE) {
            std::printf("Puzzle is inconsistent\n");
        } else {
            assert(sstate_new.solver_status == SOLVER_SOLVED);
            if (s.grid_type == 0)
                std::fputs(game.text_format(sstate_new.state).c_str(), stdout);
            else
                std::printf("Unable to output non-square grids\n");
        }
    }

    return 0;
}

#endif
