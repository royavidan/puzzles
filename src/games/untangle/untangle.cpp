/*
 * untangle.cpp: Game about planar graphs. You are given a graph
 * represented by points and straight lines, with some lines
 * crossing; your task is to drag the points into a configuration
 * where none of the lines cross.
 *
 * Cloned from a Flash game called `Planarity', by John Tantalo.
 */

#include "puzzles/game.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::untangle_game {

constexpr int kPreferredTileSize = 64;
constexpr float kFlashTime = 0.30f;
constexpr float kAnimTime = 0.13f;
#ifndef EDITOR
constexpr float kSolveAnimTime = 0.50f;
constexpr int kMaxDegree = 4;
#endif
constexpr int kPointDensity = 3;

enum Colour {
    COL_SYSBACKGROUND,
    COL_BACKGROUND,
    COL_LINE,
    COL_CROSSEDLINE,
    COL_OUTLINE,
    COL_POINT,
    COL_DRAGPOINT,
    COL_CURSORPOINT,
    COL_NEIGHBOUR,
    COL_FLASH1,
    COL_FLASH2,
    NCOLOURS
};

enum PrefItem {
    PREF_SNAP_TO_GRID,
    PREF_SHOW_CROSSED_EDGES,
    PREF_VERTEX_STYLE,
    N_PREF_ITEMS
};

enum class DragType {
    MovePoint,
    ToggleEdge
};

struct Point {
    long x = 0;
    long y = 0;
    long d = 1;
};

struct Edge {
    int a = 0;
    int b = 0;

    bool operator==(const Edge &) const = default;
    auto operator<=>(const Edge &) const = default;
};

struct Graph {
    std::set<Edge> edges;

    void add_edge(int a, int b) {
        assert(a != b);
        edges.insert({std::min(a, b), std::max(a, b)});
    }

#ifdef EDITOR
    void del_edge(int a, int b) {
        assert(a != b);
        edges.erase({std::min(a, b), std::max(a, b)});
    }
#endif

    bool has_edge(int a, int b) const {
        assert(a != b);
        return edges.contains({std::min(a, b), std::max(a, b)});
    }
};

struct Params : Cloneable<Params, GameParams> {
    int n = 10;

    Params() = default;
    explicit Params(int n_) : n(n_) {}
};

struct State : Cloneable<State, GameState> {
    Params params;
    int w = 0;
    int h = 0;
    std::vector<Point> pts;
    std::shared_ptr<Graph> graph;
#ifndef EDITOR
    std::vector<int> crosses;
    bool completed = false;
    bool cheated = false;
    bool just_solved = false;
#endif

    State() = default;

#ifdef EDITOR
    State(const State &other)
        : Cloneable<State, GameState>(other),
          params(other.params),
          w(other.w),
          h(other.h),
          pts(other.pts),
          graph(other.graph ? std::make_shared<Graph>(*other.graph) : nullptr) {}

    State &operator=(const State &other) {
        if (this != &other) {
            params = other.params;
            w = other.w;
            h = other.h;
            pts = other.pts;
            graph = other.graph ? std::make_shared<Graph>(*other.graph) : nullptr;
        }
        return *this;
    }
#endif
};

struct UI : GameUI {
    int dragpoint = -1;
    int cursorpoint = -1;
    Point newpoint;
    bool just_dragged = false;
    bool just_moved = false;
    float anim_length = kAnimTime;
    DragType dragtype = DragType::MovePoint;

    bool snap_to_grid = false;
    bool show_crossed_edges = false;
    bool vertex_numbers = false;
};

struct DrawState : GameDrawState {
    long tilesize = 0;
    int bg = -1;
    int dragpoint = -1;
    int cursorpoint = -1;
    std::vector<long> x;
    std::vector<long> y;

    int circle_radius() const noexcept { return static_cast<int>(tilesize / 8); }
    int drag_threshold() const noexcept { return circle_radius() * 2; }
};

namespace {

#ifndef EDITOR

inline int sign64(std::int64_t v) noexcept {
    return (v < 0) ? -1 : (v == 0 ? 0 : +1);
}

inline std::int64_t dotprod64(long a, long b, long p, long q) noexcept {
    return static_cast<std::int64_t>(a) * b + static_cast<std::int64_t>(p) * q;
}

bool cross(Point a1, Point a2, Point b1, Point b2) noexcept {
    long b1x = b1.x * a1.d - a1.x * b1.d;
    long b1y = b1.y * a1.d - a1.y * b1.d;
    long b2x = b2.x * a1.d - a1.x * b2.d;
    long b2y = b2.y * a1.d - a1.y * b2.d;
    long px = a1.y * a2.d - a2.y * a1.d;
    long py = a2.x * a1.d - a1.x * a2.d;
    std::int64_t d1 = dotprod64(b1x, px, b1y, py);
    std::int64_t d2 = dotprod64(b2x, px, b2y, py);
    if ((sign64(d1) > 0 && sign64(d2) > 0) ||
        (sign64(d1) < 0 && sign64(d2) < 0))
        return false;

    if (sign64(d1) == 0 && sign64(d2) == 0) {
        px = a2.x * a1.d - a1.x * a2.d;
        py = a2.y * a1.d - a1.y * a2.d;
        d1 = dotprod64(b1x, px, b1y, py);
        d2 = dotprod64(b2x, px, b2y, py);
        if (sign64(d1) < 0 && sign64(d2) < 0)
            return false;
        std::int64_t d3 = dotprod64(px, px, py, py);
        if (d1 > d3 && d2 > d3)
            return false;
    }

    b1x = a1.x * b1.d - b1.x * a1.d;
    b1y = a1.y * b1.d - b1.y * a1.d;
    b2x = a2.x * b1.d - b1.x * a2.d;
    b2y = a2.y * b1.d - b1.y * a2.d;
    px = b1.y * b2.d - b2.y * b1.d;
    py = b2.x * b1.d - b1.x * b2.d;
    d1 = dotprod64(b1x, px, b1y, py);
    d2 = dotprod64(b2x, px, b2y, py);
    if ((sign64(d1) > 0 && sign64(d2) > 0) ||
        (sign64(d1) < 0 && sign64(d2) < 0))
        return false;

    return true;
}

struct Vertex {
    int param = 0;
    int vindex = 0;

    bool operator==(const Vertex &) const = default;
    auto operator<=>(const Vertex &) const = default;
};

#endif // !EDITOR

unsigned long squarert(unsigned long n) noexcept {
    unsigned long d = n;
    unsigned long a = 0;
    unsigned long b = 1UL << 30;
    do {
        a >>= 1;
        unsigned long di = 2 * a + b;
        if (di <= d) {
            d -= di;
            a += b;
        }
        b >>= 2;
    } while (b);
    return a;
}

int coord_limit(int n) noexcept {
    return static_cast<int>(squarert(static_cast<unsigned long>(n) * kPointDensity));
}

void make_circle(std::vector<Point> &pts, int n, int w) {
    long d = kPreferredTileSize;
    long c = d * w / 2;
    long r = d * w * 3 / 7;

    for (int i = 0; i < n; ++i) {
        double angle = i * 2.0 * PI / n;
        double x = r * std::sin(angle);
        double y = -r * std::cos(angle);
        pts[i].x = static_cast<long>(c + x + 0.5);
        pts[i].y = static_cast<long>(c + y + 0.5);
        pts[i].d = d;
    }
}

std::string encode_graph(const Params *params, const std::set<Edge> &edges,
                         const std::vector<long> *mapping) {
    std::vector<Edge> ea;
    ea.reserve(edges.size());
    for (const Edge &e : edges) {
        int ma = mapping ? static_cast<int>((*mapping)[e.a]) : e.a;
        int mb = mapping ? static_cast<int>((*mapping)[e.b]) : e.b;
        ea.push_back({std::min(ma, mb), std::max(ma, mb)});
    }
    std::sort(ea.begin(), ea.end());

    std::string ret;
    if (params)
        ret += std::to_string(params->n) + ":";

    for (std::size_t i = 0; i < ea.size(); ++i) {
        if (i > 0) ret.push_back(',');
        ret += std::to_string(ea[i].a) + "-" + std::to_string(ea[i].b);
    }
    return ret;
}

#ifndef EDITOR
void mark_crossings(State &state) {
    bool ok = true;
    std::fill(state.crosses.begin(), state.crosses.end(), 0);

    int i = 0;
    for (auto it = state.graph->edges.begin(); it != state.graph->edges.end(); ++it, ++i) {
        int j = i + 1;
        for (auto it2 = std::next(it); it2 != state.graph->edges.end(); ++it2, ++j) {
            if (it2->a == it->a || it2->a == it->b ||
                it2->b == it->a || it2->b == it->b)
                continue;
            if (cross(state.pts[it2->a], state.pts[it2->b],
                      state.pts[it->a], state.pts[it->b])) {
                ok = false;
                state.crosses[i] = state.crosses[j] = 1;
            }
        }
    }

    if (ok)
        state.completed = true;
}
#endif

void place_dragged_point(const State &state, UI &ui, const DrawState &ds, int x, int y) {
    if (ui.snap_to_grid) {
        int d = state.params.n - 1;
        long gx = d * x / (state.w * ds.tilesize);
        long gy = d * y / (state.h * ds.tilesize);
        ui.newpoint.x = (gx * 2 + 1) * state.w;
        ui.newpoint.y = (gy * 2 + 1) * state.h;
        ui.newpoint.d = d * 2;
    } else {
        ui.newpoint.x = x;
        ui.newpoint.y = y;
        ui.newpoint.d = ds.tilesize;
    }
}

float normsq(Point pt) noexcept {
    return static_cast<float>((pt.x * pt.x + pt.y * pt.y) / (pt.d * pt.d));
}

int point_under_mouse(const State &state, const DrawState &ds, int x, int y) noexcept {
    int n = state.params.n;
    int best = -1;
    long bestd = 0;

    for (int i = 0; i < n; ++i) {
        long px = state.pts[i].x * ds.tilesize / state.pts[i].d;
        long py = state.pts[i].y * ds.tilesize / state.pts[i].d;
        long dx = px - x;
        long dy = py - y;
        long d = dx * dx + dy * dy;

        if (best == -1 || bestd > d) {
            best = i;
            bestd = d;
        }
    }

    long thresh = ds.drag_threshold();
    if (bestd <= thresh * thresh)
        return best;
    return -1;
}

Point mix(Point a, Point b, float distance) noexcept {
    Point ret;
    ret.d = a.d * b.d;
    ret.x = static_cast<long>(a.x * b.d + distance * (b.x * a.d - a.x * b.d));
    ret.y = static_cast<long>(a.y * b.d + distance * (b.y * a.d - a.y * b.d));
    return ret;
}

std::string format_point_move(int p, Point pt) {
    return "P" + std::to_string(p) + ":" + std::to_string(pt.x) + "," +
           std::to_string(pt.y) + "/" + std::to_string(pt.d);
}

} // namespace

class UntangleGame final : public Game {
public:
    const char *name() const override { return "Untangle"; }
    const char *winhelp_topic() const override { return "games.untangle"; }
    const char *htmlhelp_topic() const override { return "untangle"; }
    int preferred_tilesize() const override { return kPreferredTileSize; }
    bool can_configure() const override { return true; }
#ifndef EDITOR
    bool can_solve() const override { return true; }
    bool can_format_as_text_ever() const override { return false; }
#else
    bool can_solve() const override { return false; }
    bool can_format_as_text_ever() const override { return true; }
    bool can_format_as_text_now(const GameParams &) const override { return true; }
#endif
    bool has_prefs() const override { return true; }
    bool wants_statusbar() const override { return false; }
    bool is_timed() const override { return false; }
    int flags() const override {
#ifdef EDITOR
        return SOLVE_ANIMATES | REQUIRE_RBUTTON;
#else
        return SOLVE_ANIMATES;
#endif
    }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(10);
    }

    std::vector<Preset> presets() const override {
        static constexpr std::array<int, 5> kCounts = {6, 10, 15, 20, 25};
        std::vector<Preset> out;
        out.reserve(kCounts.size());
        for (int n : kCounts)
            out.push_back({std::to_string(n) + " points", std::make_unique<Params>(n)});
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        std::string s(sv);
        static_cast<Params &>(gp).n = std::atoi(s.c_str());
    }

    std::string encode_params(const GameParams &gp, bool) const override {
        return std::to_string(static_cast<const Params &>(gp).n);
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        return {
            ConfigField::integer("Number of points", static_cast<const Params &>(gp).n),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(std::atoi(cfg[0].sval.c_str()));
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
#ifndef EDITOR
        if (params.n < 4)
            return "Number of points must be at least four";
#else
        if (params.n < 1)
            return "Number of points must be at least one";
#endif
        if (params.n > INT_MAX / 3)
            return "Number of points must not be unreasonably large";
        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &aux, bool) const override {
#ifndef EDITOR
        const auto &params = static_cast<const Params &>(gp);
        int n = params.n;
        long w = coord_limit(n);
        long h = w;

        std::vector<Point> pts(static_cast<std::size_t>(n));
        {
            std::vector<long> tmp(static_cast<std::size_t>(w * h));
            for (long i = 0; i < w * h; ++i)
                tmp[i] = i;
            rs.shuffle(std::span<long>(tmp));
            for (int i = 0; i < n; ++i) {
                pts[i].x = tmp[i] % w;
                pts[i].y = tmp[i] / w;
                pts[i].d = 1;
            }
        }

        std::vector<Vertex> vs(static_cast<std::size_t>(n));
        std::set<Vertex> vertices;
        for (int i = 0; i < n; ++i) {
            vs[i] = {0, i};
            vertices.insert(vs[i]);
        }

        Graph graph;
        std::vector<Vertex> vlist;
        vlist.reserve(static_cast<std::size_t>(n));

        while (true) {
            bool added = false;

            for (auto it = vertices.begin(); it != vertices.end(); ++it) {
                int j = it->vindex;
                if (it->param >= kMaxDegree)
                    break;

                vlist.clear();
                for (auto kt = std::next(it); kt != vertices.end(); ++kt) {
                    int ki = kt->vindex;
                    if (kt->param >= kMaxDegree || graph.has_edge(ki, j))
                        continue;

                    long dx = pts[ki].x - pts[j].x;
                    long dy = pts[ki].y - pts[j].y;
                    vlist.push_back({static_cast<int>(dx * dx + dy * dy), ki});
                }

                std::sort(vlist.begin(), vlist.end());

                bool found = false;
                for (const Vertex &cand : vlist) {
                    int ki = cand.vindex;

                    bool blocked = false;
                    for (int p = 0; p < n; ++p) {
                        if (p != ki && p != j && cross(pts[ki], pts[j], pts[p], pts[p])) {
                            blocked = true;
                            break;
                        }
                    }
                    if (blocked) continue;

                    for (const Edge &e : graph.edges) {
                        if (e.a != ki && e.a != j && e.b != ki && e.b != j &&
                            cross(pts[ki], pts[j], pts[e.a], pts[e.b])) {
                            blocked = true;
                            break;
                        }
                    }
                    if (blocked) continue;

                    graph.add_edge(j, ki);
                    added = true;
                    found = true;
                    vertices.erase(vs[j]);
                    vs[j].param++;
                    vertices.insert(vs[j]);
                    vertices.erase(vs[ki]);
                    vs[ki].param++;
                    vertices.insert(vs[ki]);
                    break;
                }

                if (found)
                    break;
            }

            if (!added)
                break;
        }

        std::vector<long> tmp(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i)
            tmp[i] = i;

        std::vector<Point> pts2(static_cast<std::size_t>(n));
        make_circle(pts2, n, static_cast<int>(w));

        while (true) {
            rs.shuffle(std::span<long>(tmp));
            bool found_crossing = false;
            for (auto it = graph.edges.begin(); it != graph.edges.end() && !found_crossing; ++it) {
                for (auto it2 = std::next(it); it2 != graph.edges.end(); ++it2) {
                    if (it2->a == it->a || it2->a == it->b ||
                        it2->b == it->a || it2->b == it->b)
                        continue;
                    if (cross(pts2[tmp[it2->a]], pts2[tmp[it2->b]],
                              pts2[tmp[it->a]], pts2[tmp[it->b]])) {
                        found_crossing = true;
                        break;
                    }
                }
            }
            if (found_crossing)
                break;
        }

        std::string ret = encode_graph(nullptr, graph.edges, &tmp);

        for (int i = 0; i < n; ++i) {
            long j = tmp[i];
            pts2[j] = pts[i];
            if (pts2[j].d & 1) {
                pts2[j].x *= 2;
                pts2[j].y *= 2;
                pts2[j].d *= 2;
            }
            pts2[j].x += pts2[j].d / 2;
            pts2[j].y += pts2[j].d / 2;
        }

        std::string auxstr = "S";
        for (int i = 0; i < n; ++i) {
            auxstr.push_back(';');
            auxstr += format_point_move(i, pts2[i]);
        }
        aux = std::move(auxstr);

        return ret;
#else
        (void)gp;
        (void)rs;
        (void)aux;
        return "";
#endif
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc_sv) const override {
        const auto &params = static_cast<const Params &>(gp);
        std::string dstr(desc_sv);
        const char *desc = dstr.c_str();

        while (*desc) {
            int a = std::atoi(desc);
            if (a < 0 || a >= params.n)
                return "Number out of range in game description";
            while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
            if (*desc != '-')
                return "Expected '-' after number in game description";
            ++desc;
            int b = std::atoi(desc);
            if (b < 0 || b >= params.n)
                return "Number out of range in game description";
            while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
            if (*desc) {
                if (*desc != ',')
                    return "Expected ',' after number in game description";
                ++desc;
            }
            if (a == b)
                return "Node linked to itself in game description";
        }

        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc_sv) const override {
        const auto &params = static_cast<const Params &>(gp);
        int n = params.n;
        auto state = std::make_unique<State>();
        state->params = params;
        state->w = state->h = coord_limit(n);
        state->pts.resize(static_cast<std::size_t>(n));
        make_circle(state->pts, n, state->w);
        state->graph = std::make_shared<Graph>();

        std::string dstr(desc_sv);
        const char *desc = dstr.c_str();
        while (*desc) {
            int a = std::atoi(desc);
            assert(a >= 0 && a < params.n);
            while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
            assert(*desc == '-');
            ++desc;
            int b = std::atoi(desc);
            assert(b >= 0 && b < params.n);
            while (*desc && std::isdigit(static_cast<unsigned char>(*desc))) ++desc;
            if (*desc) {
                assert(*desc == ',');
                ++desc;
            }
            state->graph->add_edge(a, b);
        }

#ifndef EDITOR
        state->crosses.resize(state->graph->edges.size(), 0);
        mark_crossings(*state);
#endif
        return state;
    }

#ifndef EDITOR
    std::optional<std::string> solve(const GameState &orig_gs, const GameState &curr_gs,
                                     const char *aux, const char **error) const override {
        const auto &state = static_cast<const State &>(orig_gs);
        const auto &currstate = static_cast<const State &>(curr_gs);
        int n = state.params.n;

        if (!aux) {
            *error = "Solution not known for this puzzle";
            return std::nullopt;
        }

        std::vector<Point> pts(static_cast<std::size_t>(n));
        ++aux; // eat 'S'
        for (int i = 0; i < n; ++i) {
            int p = 0, k = 0;
            long x = 0, y = 0, d = 0;
            int scanned = std::sscanf(aux, ";P%d:%ld,%ld/%ld%n", &p, &x, &y, &d, &k);
            if (scanned != 4 || p != i) {
                *error = "Internal error: aux_info badly formatted";
                return std::nullopt;
            }
            pts[i] = {x, y, d};
            aux += k;
        }

        int besti = -1;
        float bestd = 0.0f;
        std::array<int, 4> matrix{};

        for (int i = 0; i < 8; ++i) {
            matrix = {0, 0, 0, 0};
            matrix[i & 1] = (i & 2) ? +1 : -1;
            matrix[3 - (i & 1)] = (i & 4) ? +1 : -1;

            float d = 0.0f;
            float cx = static_cast<float>(currstate.w) / 2.0f;
            float cy = static_cast<float>(currstate.h) / 2.0f;
            for (int j = 0; j < n; ++j) {
                float px = static_cast<float>(pts[j].x) / pts[j].d - cx;
                float py = static_cast<float>(pts[j].y) / pts[j].d - cy;
                float sx = static_cast<float>(currstate.pts[j].x) / currstate.pts[j].d;
                float sy = static_cast<float>(currstate.pts[j].y) / currstate.pts[j].d;

                float ox = matrix[0] * px + matrix[1] * py + cx;
                float oy = matrix[2] * px + matrix[3] * py + cy;
                float dx = ox - sx;
                float dy = oy - sy;
                d += dx * dx + dy * dy;
            }

            if (besti < 0 || bestd > d) {
                besti = i;
                bestd = d;
            }
        }

        assert(besti >= 0);

        matrix = {0, 0, 0, 0};
        matrix[besti & 1] = (besti & 2) ? +1 : -1;
        matrix[3 - (besti & 1)] = (besti & 4) ? +1 : -1;

        std::string ret = "S";
        float cx = static_cast<float>(currstate.w) / 2.0f;
        float cy = static_cast<float>(currstate.h) / 2.0f;

        for (int i = 0; i < n; ++i) {
            float px = static_cast<float>(pts[i].x) / pts[i].d - cx;
            float py = static_cast<float>(pts[i].y) / pts[i].d - cy;
            float ox = matrix[0] * px + matrix[1] * py + cx;
            float oy = matrix[2] * px + matrix[3] * py + cy;

            pts[i].d = 2;
            pts[i].x = static_cast<long>(ox * pts[i].d + 0.5f);
            pts[i].y = static_cast<long>(oy * pts[i].d + 0.5f);

            ret.push_back(';');
            ret += format_point_move(i, pts[i]);
        }

        return ret;
    }
#else
    std::string text_format(const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        return encode_graph(&state.params, state.graph->edges, nullptr);
    }
#endif

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        return std::make_unique<UI>();
    }

    std::vector<ConfigField> get_prefs(GameUI &gui) const override {
        const auto &ui = static_cast<const UI &>(gui);
        return {
            ConfigField::boolean("Snap points to a grid", ui.snap_to_grid, "snap-to-grid"),
            ConfigField::boolean("Show edges that cross another edge", ui.show_crossed_edges,
                                 "show-crossed-edges"),
            ConfigField::choices("Display style for vertices", ":Circles:Numbers",
                                 ui.vertex_numbers ? 1 : 0, "vertex-style", ":circle:number"),
        };
    }

    void set_prefs(GameUI &gui, const std::vector<ConfigField> &cfg) const override {
        auto &ui = static_cast<UI &>(gui);
        ui.snap_to_grid = cfg[PREF_SNAP_TO_GRID].bval;
        ui.show_crossed_edges = cfg[PREF_SHOW_CROSSED_EDGES].bval;
        ui.vertex_numbers = (cfg[PREF_VERTEX_STYLE].selected != 0);
    }

    void changed_state(GameUI &gui, const GameState &, const GameState &) const override {
        auto &ui = static_cast<UI &>(gui);
        ui.dragpoint = -1;
        ui.just_moved = ui.just_dragged;
        ui.just_dragged = false;
    }

    MoveResult interpret_move(const GameState &gs, GameUI *gui,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        auto &ui = *static_cast<UI *>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        int n = state.params.n;

        if (IS_MOUSE_DOWN(button)) {
            int p = point_under_mouse(state, ds, x, y);
            if (p >= 0) {
                ui.dragtype = DragType::MovePoint;
#ifdef EDITOR
                if (button == RIGHT_BUTTON)
                    ui.dragtype = DragType::ToggleEdge;
#endif
                ui.dragpoint = p;
                ui.cursorpoint = -1;
                if (ui.dragtype == DragType::MovePoint)
                    place_dragged_point(state, ui, ds, x, y);
                return MoveResult::ui_update();
            }
            return MoveResult::no_effect();
        } else if (IS_MOUSE_DRAG(button) && ui.dragpoint >= 0 &&
                   ui.dragtype == DragType::MovePoint) {
            place_dragged_point(state, ui, ds, x, y);
            return MoveResult::ui_update();
        } else if (IS_MOUSE_RELEASE(button) && ui.dragpoint >= 0 &&
                   ui.dragtype == DragType::MovePoint) {
            int p = ui.dragpoint;
            ui.dragpoint = -1;
            ui.cursorpoint = -1;

            if (ui.newpoint.x < 0 ||
                ui.newpoint.x >= static_cast<long>(state.w) * ui.newpoint.d ||
                ui.newpoint.y < 0 ||
                ui.newpoint.y >= static_cast<long>(state.h) * ui.newpoint.d)
                return MoveResult::ui_update();

            ui.just_dragged = true;
            return MoveResult::move(format_point_move(p, ui.newpoint));
#ifdef EDITOR
        } else if (IS_MOUSE_DRAG(button) && ui.dragpoint >= 0 &&
                   ui.dragtype == DragType::ToggleEdge) {
            ui.cursorpoint = point_under_mouse(state, ds, x, y);
            return MoveResult::ui_update();
        } else if (IS_MOUSE_RELEASE(button) && ui.dragpoint >= 0 &&
                   ui.dragtype == DragType::ToggleEdge) {
            int p = ui.dragpoint;
            int q = point_under_mouse(state, ds, x, y);
            ui.dragpoint = -1;
            ui.cursorpoint = -1;

            if (q < 0 || p == q)
                return MoveResult::ui_update();

            std::string mv = "E";
            mv.push_back(state.graph->has_edge(p, q) ? 'D' : 'A');
            mv += std::to_string(p) + "," + std::to_string(q);
            return MoveResult::move(std::move(mv));
#endif
        } else if (IS_MOUSE_DRAG(button)) {
            return MoveResult::no_effect();
        } else if (IS_MOUSE_RELEASE(button)) {
            assert(ui.dragpoint == -1);
            return MoveResult::no_effect();
        } else if (IS_CURSOR_MOVE(button)) {
            if (ui.dragpoint < 0) {
                int best = -1;
                float bestd = 0.0f;

                if (ui.cursorpoint < 0)
                    ui.cursorpoint = 0;

                Point cur = state.pts[ui.cursorpoint];

                for (int i = 0; i < n; ++i) {
                    if (i == ui.cursorpoint)
                        continue;

                    Point p = state.pts[i];
                    Point delta;
                    delta.x = p.x * cur.d - cur.x * p.d;
                    delta.y = p.y * cur.d - cur.y * p.d;
                    delta.d = cur.d * p.d;

                    if (delta.x == 0 && delta.y == 0)
                        continue;

                    bool right_direction = false;
                    switch (button) {
                        case CURSOR_UP:
                            right_direction = (delta.y <= -delta.x) && (delta.y <= delta.x);
                            break;
                        case CURSOR_DOWN:
                            right_direction = (delta.y >= -delta.x) && (delta.y >= delta.x);
                            break;
                        case CURSOR_LEFT:
                            right_direction = (delta.y >= delta.x) && (delta.y <= -delta.x);
                            break;
                        case CURSOR_RIGHT:
                            right_direction = (delta.y <= delta.x) && (delta.y >= -delta.x);
                            break;
                    }

                    if (!right_direction)
                        continue;

                    float distsq = normsq(delta);
                    if (best == -1 || distsq < bestd) {
                        best = i;
                        bestd = distsq;
                    }
                }

                if (best >= 0) {
                    ui.cursorpoint = best;
                    return MoveResult::ui_update();
                }
            } else {
                int movement_increment = static_cast<int>(ds.tilesize / 2);
                int dx = 0, dy = 0;

                switch (button) {
                    case CURSOR_UP:    dy = -movement_increment; break;
                    case CURSOR_DOWN:  dy = movement_increment; break;
                    case CURSOR_LEFT:  dx = -movement_increment; break;
                    case CURSOR_RIGHT: dx = movement_increment; break;
                    default: break;
                }

                place_dragged_point(state, ui, ds,
                                    static_cast<int>(ui.newpoint.x * ds.tilesize / ui.newpoint.d + dx),
                                    static_cast<int>(ui.newpoint.y * ds.tilesize / ui.newpoint.d + dy));
                return MoveResult::ui_update();
            }
        } else if (button == CURSOR_SELECT) {
            if (ui.dragpoint < 0 && ui.cursorpoint >= 0) {
                ui.dragtype = DragType::MovePoint;
                ui.dragpoint = ui.cursorpoint;
                ui.cursorpoint = -1;
                ui.newpoint.x = state.pts[ui.dragpoint].x * ds.tilesize / state.pts[ui.dragpoint].d;
                ui.newpoint.y = state.pts[ui.dragpoint].y * ds.tilesize / state.pts[ui.dragpoint].d;
                ui.newpoint.d = ds.tilesize;
                return MoveResult::ui_update();
            } else if (ui.dragpoint >= 0) {
                int p = ui.dragpoint;
                ui.cursorpoint = ui.dragpoint;
                ui.dragpoint = -1;

                if (ui.newpoint.x < 0 ||
                    ui.newpoint.x >= static_cast<long>(state.w) * ui.newpoint.d ||
                    ui.newpoint.y < 0 ||
                    ui.newpoint.y >= static_cast<long>(state.h) * ui.newpoint.d)
                    return MoveResult::ui_update();

                ui.just_dragged = true;
                return MoveResult::move(format_point_move(p, ui.newpoint));
            } else if (ui.cursorpoint < 0) {
                ui.cursorpoint = 0;
                return MoveResult::ui_update();
            }
        } else if (STRIP_BUTTON_MODIFIERS(button) == CURSOR_SELECT2 ||
                   STRIP_BUTTON_MODIFIERS(button) == '\t') {
            if (ui.dragpoint >= 0)
                return MoveResult::no_effect();
            if (ui.cursorpoint < 0) {
                ui.cursorpoint = 0;
                return MoveResult::ui_update();
            }
            assert(ui.cursorpoint >= 0);
            int direction = (button & MOD_SHFT) ? -1 : 1;
            ui.cursorpoint = (ui.cursorpoint + direction + state.params.n) % state.params.n;
            return MoveResult::ui_update();
        }

        return MoveResult::unused();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move_sv) const override {
        const auto &state = static_cast<const State &>(gs);
        int n = state.params.n;
        auto ret = std::make_unique<State>(state);

#ifndef EDITOR
        ret->just_solved = false;
#endif

        std::string mstr(move_sv);
        const char *move = mstr.c_str();

#ifdef EDITOR
        if (*move == 'E') {
            bool add = false;
            ++move;
            if (*move == 'A')
                add = true;
            else if (*move == 'D')
                add = false;
            else
                return nullptr;

            ++move;
            int a = std::atoi(move);
            while (*move && std::isdigit(static_cast<unsigned char>(*move))) ++move;

            if (*move != ',')
                return nullptr;
            ++move;

            int b = std::atoi(move);
            if (a >= 0 && a < n && b >= 0 && b < n && a != b) {
                if (add)
                    ret->graph->add_edge(a, b);
                else
                    ret->graph->del_edge(a, b);
                return ret;
            }
            return nullptr;
        }
#endif

        while (*move) {
#ifndef EDITOR
            if (*move == 'S') {
                ++move;
                if (*move == ';') ++move;
                ret->cheated = ret->just_solved = true;
            }
#endif
            int p = 0, k = 0;
            long x = 0, y = 0, d = 0;
            if (*move == 'P' &&
                std::sscanf(move + 1, "%d:%ld,%ld/%ld%n", &p, &x, &y, &d, &k) == 4 &&
                p >= 0 && p < n && d > 0) {
                ret->pts[p] = {x, y, d};
                move += k + 1;
                if (*move == ';') ++move;
            } else {
                return nullptr;
            }
        }

#ifndef EDITOR
        mark_crossings(*ret);
#endif
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize, const GameUI *,
                      int &x, int &y) const override {
        x = y = coord_limit(static_cast<const Params &>(gp).n) * tilesize;
    }

    void set_size(Drawing, GameDrawState &gds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(gds).tilesize = tilesize;
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        fill_highlight(fe, ret, COL_BACKGROUND, -1, COL_SYSBACKGROUND);
        ret[COL_LINE] = {0.0f, 0.0f, 0.0f};
        ret[COL_CROSSEDLINE] = {1.0f, 0.0f, 0.0f};
        ret[COL_OUTLINE] = {0.0f, 0.0f, 0.0f};
        ret[COL_POINT] = {0.0f, 0.0f, 1.0f};
        ret[COL_DRAGPOINT] = {1.0f, 1.0f, 1.0f};
        ret[COL_CURSORPOINT] = {0.5f, 0.5f, 0.5f};
        ret[COL_NEIGHBOUR] = {1.0f, 0.0f, 0.0f};
        ret[COL_FLASH1] = {0.5f, 0.5f, 0.5f};
        ret[COL_FLASH2] = {1.0f, 1.0f, 1.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &gs) const override {
        const auto &state = static_cast<const State &>(gs);
        auto ds = std::make_unique<DrawState>();
        ds->x.assign(static_cast<std::size_t>(state.params.n), -1);
        ds->y.assign(static_cast<std::size_t>(state.params.n), -1);
        return ds;
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *old_gs, const GameState &new_gs,
                int, const GameUI *gui, float animtime, float flashtime) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &state = static_cast<const State &>(new_gs);
        const auto *oldstate = static_cast<const State *>(old_gs);
        const auto &ui = *static_cast<const UI *>(gui);

        int bg;
        if (flashtime == 0.0f)
            bg = COL_BACKGROUND;
        else if (static_cast<int>(flashtime * 4.0f / kFlashTime) % 2 == 0)
            bg = COL_FLASH1;
        else
            bg = COL_FLASH2;

        bool points_moved = false;
        for (int i = 0; i < state.params.n; ++i) {
            Point p = state.pts[i];

            if (ui.dragpoint == i && ui.dragtype == DragType::MovePoint)
                p = ui.newpoint;

            if (oldstate)
                p = mix(oldstate->pts[i], p, animtime / ui.anim_length);

            long x = p.x * ds.tilesize / p.d;
            long y = p.y * ds.tilesize / p.d;

            if (ds.x[i] != x || ds.y[i] != y)
                points_moved = true;

            ds.x[i] = x;
            ds.y[i] = y;
        }

#ifdef EDITOR
        bool edges_changed = oldstate && (oldstate->graph->edges != state.graph->edges);
#endif

        if (ds.bg == bg &&
            ds.dragpoint == ui.dragpoint &&
            ds.cursorpoint == ui.cursorpoint &&
#ifdef EDITOR
            !edges_changed &&
#endif
            !points_moved)
            return;

        ds.dragpoint = ui.dragpoint;
        ds.cursorpoint = ui.cursorpoint;
        ds.bg = bg;

        int w = 0, h = 0;
        compute_size(state.params, static_cast<int>(ds.tilesize), gui, w, h);
        dr.rect(0, 0, w, h, bg);

#ifndef EDITOR
        int ei = 0;
#endif
        for (const Edge &e : state.graph->edges) {
#ifndef EDITOR
            int colour = (ui.show_crossed_edges &&
                          (oldstate ? oldstate : &state)->crosses[ei++])
                         ? COL_CROSSEDLINE : COL_LINE;
#else
            int colour = COL_LINE;
#endif
            dr.line(static_cast<int>(ds.x[e.a]), static_cast<int>(ds.y[e.a]),
                    static_cast<int>(ds.x[e.b]), static_cast<int>(ds.y[e.b]),
                    colour);
        }

        static constexpr std::array<int, 4> kDrawOrder = {
            COL_POINT,
            COL_NEIGHBOUR,
            COL_CURSORPOINT,
            COL_DRAGPOINT
        };

        for (int thisc : kDrawOrder) {
            for (int i = 0; i < state.params.n; ++i) {
                int c;
                if (ui.dragpoint == i) {
                    c = COL_DRAGPOINT;
                } else if (ui.cursorpoint == i) {
                    c = COL_CURSORPOINT;
                } else if (ui.dragpoint >= 0 && state.graph->has_edge(ui.dragpoint, i)) {
                    c = COL_NEIGHBOUR;
                } else {
                    c = COL_POINT;
                }

                if (c == thisc) {
                    int px = static_cast<int>(ds.x[i]);
                    int py = static_cast<int>(ds.y[i]);
                    if (ui.vertex_numbers) {
                        dr.circle(px, py, ds.drag_threshold(), bg, bg);
                        dr.text(px, py, FONT_VARIABLE, ds.drag_threshold() * 3 / 2,
                                ALIGN_VCENTRE | ALIGN_HCENTRE, c, std::to_string(i));
                    } else {
                        dr.circle(px, py, ds.circle_radius(), c, COL_OUTLINE);
                    }
                }
            }
        }

        dr.update(0, 0, w, h);
    }

    float anim_length(const GameState &old_gs, const GameState &new_gs,
                      int dir, GameUI *gui) const override {
        auto &ui = *static_cast<UI *>(gui);
        if (ui.just_moved)
            return 0.0f;
#ifndef EDITOR
        const auto &ref = static_cast<const State &>(dir < 0 ? old_gs : new_gs);
        ui.anim_length = ref.just_solved ? kSolveAnimTime : kAnimTime;
#else
        (void)old_gs;
        (void)new_gs;
        (void)dir;
        ui.anim_length = kAnimTime;
#endif
        return ui.anim_length;
    }

    float flash_length(const GameState &old_gs, const GameState &new_gs,
                       int, GameUI *) const override {
#ifndef EDITOR
        const auto &oldstate = static_cast<const State &>(old_gs);
        const auto &newstate = static_cast<const State &>(new_gs);
        if (!oldstate.completed && newstate.completed &&
            !oldstate.cheated && !newstate.cheated)
            return kFlashTime;
#else
        (void)old_gs;
        (void)new_gs;
#endif
        return 0.0f;
    }

    void get_cursor_location(const GameUI &gui, const GameDrawState &gds,
                             const GameState &gs, const GameParams &,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ui = static_cast<const UI &>(gui);
        const auto &ds = static_cast<const DrawState &>(gds);
        const auto &state = static_cast<const State &>(gs);

        Point pt;
        if (ui.dragpoint >= 0 && ui.dragtype == DragType::MovePoint)
            pt = ui.newpoint;
        else if (ui.cursorpoint >= 0)
            pt = state.pts[ui.cursorpoint];
        else
            return;

        int cx = static_cast<int>(ds.tilesize * pt.x / pt.d);
        int cy = static_cast<int>(ds.tilesize * pt.y / pt.d);
        int r = ds.circle_radius();

        *x = cx - r;
        *y = cy - r;
        *w = *h = 2 * r + 1;
    }

    int status(const GameState &gs) const override {
#ifdef EDITOR
        (void)gs;
        return 0;
#else
        return static_cast<const State &>(gs).completed ? +1 : 0;
#endif
    }
};

} // namespace puzzles::untangle_game

PUZZLES_REGISTER_GAME(untangle, puzzles::untangle_game::UntangleGame)
