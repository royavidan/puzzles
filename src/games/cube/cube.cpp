/*
 * cube.cpp: Cube game.
 */

#include "puzzles/game.hpp"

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
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace puzzles::cube_game {

constexpr int kMaxVertices = 20;
constexpr int kMaxFaces = 20;
constexpr int kMaxOrder = 4;

struct Solid {
    int nvertices;
    std::array<float, kMaxVertices * 3> vertices;
    int order;
    int nfaces;
    std::array<int, kMaxFaces * kMaxOrder> faces;
    std::array<float, kMaxFaces * 3> normals;
    float shear;
    float border;
};

constexpr Solid kTetrahedron = {
    4,
    {
        0.0f, -0.57735026919f, -0.20412414523f,
        -0.5f, 0.28867513459f, -0.20412414523f,
        0.0f, -0.0f, 0.6123724357f,
        0.5f, 0.28867513459f, -0.20412414523f,
    },
    3, 4,
    {
        0,2,1, 3,1,2, 2,0,3, 1,3,0
    },
    {
        -0.816496580928f, -0.471404520791f, 0.333333333334f,
        0.0f, 0.942809041583f, 0.333333333333f,
        0.816496580928f, -0.471404520791f, 0.333333333334f,
        0.0f, 0.0f, -1.0f,
    },
    0.0f, 0.3f
};

constexpr Solid kCube = {
    8,
    {
        -0.5f,-0.5f,-0.5f, -0.5f,-0.5f,+0.5f,
        -0.5f,+0.5f,-0.5f, -0.5f,+0.5f,+0.5f,
        +0.5f,-0.5f,-0.5f, +0.5f,-0.5f,+0.5f,
        +0.5f,+0.5f,-0.5f, +0.5f,+0.5f,+0.5f,
    },
    4, 6,
    {
        0,1,3,2, 1,5,7,3, 5,4,6,7, 4,0,2,6, 0,4,5,1, 3,7,6,2
    },
    {
        -1.0f,0.0f,0.0f, 0.0f,0.0f,+1.0f,
        +1.0f,0.0f,0.0f, 0.0f,0.0f,-1.0f,
        0.0f,-1.0f,0.0f, 0.0f,+1.0f,0.0f
    },
    0.3f, 0.5f
};

constexpr Solid kOctahedron = {
    6,
    {
        -0.5f, -0.28867513459472505f, 0.4082482904638664f,
        0.5f, 0.28867513459472505f, -0.4082482904638664f,
        -0.5f, 0.28867513459472505f, -0.4082482904638664f,
        0.5f, -0.28867513459472505f, 0.4082482904638664f,
        0.0f, -0.57735026918945009f, -0.4082482904638664f,
        0.0f, 0.57735026918945009f, 0.4082482904638664f,
    },
    3, 8,
    {
        4,0,2, 0,5,2, 0,4,3, 5,0,3, 1,4,2, 5,1,2, 4,1,3, 1,5,3
    },
    {
        -0.816496580928f, -0.471404520791f, -0.333333333334f,
        -0.816496580928f, 0.471404520791f, 0.333333333334f,
        0.0f, -0.942809041583f, 0.333333333333f,
        0.0f, 0.0f, 1.0f,
        0.0f, 0.0f, -1.0f,
        0.0f, 0.942809041583f, -0.333333333333f,
        0.816496580928f, -0.471404520791f, -0.333333333334f,
        0.816496580928f, 0.471404520791f, 0.333333333334f,
    },
    0.0f, 0.5f
};

constexpr Solid kIcosahedron = {
    12,
    {
        0.0f, 0.57735026919f, 0.75576131408f,
        0.0f, -0.93417235896f, 0.17841104489f,
        0.0f, 0.93417235896f, -0.17841104489f,
        0.0f, -0.57735026919f, -0.75576131408f,
        -0.5f, -0.28867513459f, 0.75576131408f,
        -0.5f, 0.28867513459f, -0.75576131408f,
        0.5f, -0.28867513459f, 0.75576131408f,
        0.5f, 0.28867513459f, -0.75576131408f,
        -0.80901699437f, 0.46708617948f, 0.17841104489f,
        0.80901699437f, 0.46708617948f, 0.17841104489f,
        -0.80901699437f, -0.46708617948f, -0.17841104489f,
        0.80901699437f, -0.46708617948f, -0.17841104489f,
    },
    3, 20,
    {
        8,0,2,  0,9,2,  1,10,3, 11,1,3,  0,4,6,
        4,1,6,  5,2,7,  3,5,7,  4,8,10,  8,5,10,
        9,6,11, 7,9,11,  0,8,4,  9,0,6,  10,1,4,
        1,11,6, 8,2,5,  2,9,7,  3,10,5, 11,3,7,
    },
    {
        -0.356822089773f, 0.87267799625f, 0.333333333333f,
        0.356822089773f, 0.87267799625f, 0.333333333333f,
        -0.356822089773f, -0.87267799625f, -0.333333333333f,
        0.356822089773f, -0.87267799625f, -0.333333333333f,
        -0.0f, 0.0f, 1.0f,
        0.0f, -0.666666666667f, 0.745355992501f,
        0.0f, 0.666666666667f, -0.745355992501f,
        0.0f, 0.0f, -1.0f,
        -0.934172358963f, -0.12732200375f, 0.333333333333f,
        -0.934172358963f, 0.12732200375f, -0.333333333333f,
        0.934172358963f, -0.12732200375f, 0.333333333333f,
        0.934172358963f, 0.12732200375f, -0.333333333333f,
        -0.57735026919f, 0.333333333334f, 0.745355992501f,
        0.57735026919f, 0.333333333334f, 0.745355992501f,
        -0.57735026919f, -0.745355992501f, 0.333333333334f,
        0.57735026919f, -0.745355992501f, 0.333333333334f,
        -0.57735026919f, 0.745355992501f, -0.333333333334f,
        0.57735026919f, 0.745355992501f, -0.333333333334f,
        -0.57735026919f, -0.333333333334f, -0.745355992501f,
        0.57735026919f, -0.333333333334f, -0.745355992501f,
    },
    0.0f, 0.8f
};

enum SolidType {
    TETRAHEDRON,
    CUBE,
    OCTAHEDRON,
    ICOSAHEDRON
};

constexpr std::array<const Solid *, 4> kSolids = {
    &kTetrahedron, &kCube, &kOctahedron, &kIcosahedron
};

enum Colour {
    COL_BACKGROUND,
    COL_BORDER,
    COL_BLUE,
    NCOLOURS
};

enum Direction {
    LEFT, RIGHT, UP, DOWN, UP_LEFT, UP_RIGHT, DOWN_LEFT, DOWN_RIGHT
};

constexpr int kPreferredGridScale = 48;
constexpr float kRollTime = 0.13f;

constexpr float sq(float x) noexcept { return x * x; }
constexpr bool approx_eq(float x, float y) noexcept { return sq(x - y) < 0.1f; }

inline void matmul(float *ra, const float *mat, const float *a) noexcept {
    float xx = a[0], yy = a[1], zz = a[2];
    ra[0] = mat[0] * xx + mat[3] * yy + mat[6] * zz;
    ra[1] = mat[1] * xx + mat[4] * yy + mat[7] * zz;
    ra[2] = mat[2] * xx + mat[5] * yy + mat[8] * zz;
}

struct GridSquare {
    float x = 0.0f, y = 0.0f;
    int npoints = 0;
    std::array<float, 8> points{};
    std::array<int, 8> directions{};
    bool flip = false;
    int tetra_class = 0;
};

struct Params : Cloneable<Params, GameParams> {
    int solid = CUBE;
    int d1 = 4;
    int d2 = 4;

    Params() = default;
    Params(int solid_, int d1_, int d2_) : solid(solid_), d1(d1_), d2(d2_) {}
};

struct State : Cloneable<State, GameState> {
    Params params;
    const Solid *solid = nullptr;
    std::vector<int> facecolours;
    std::shared_ptr<const std::vector<GridSquare>> squares;
    std::vector<bool> bluemask;
    int current = 0;
    std::array<int, 2> sgkey{};
    std::array<int, 2> dgkey{};
    std::array<int, 2> spkey{};
    std::array<int, 2> dpkey{};
    int previous = 0;
    float angle = 0.0f;
    int completed = 0;
    int movecount = 0;

    bool get_square(int i) const { return bluemask[static_cast<std::size_t>(i)]; }
    void set_square(int i, bool val) { bluemask[static_cast<std::size_t>(i)] = val; }
    int nsquares() const noexcept { return static_cast<int>(squares->size()); }
    const GridSquare &square(int i) const { return (*squares)[static_cast<std::size_t>(i)]; }
};

struct UI : GameUI {};

struct DrawState : GameDrawState {
    float gridscale = 0.0f;
    int ox = 0;
    int oy = 0;
};

namespace {

template <typename Fn>
void enum_grid_squares(const Params &params, Fn &&callback) {
    const Solid *solid = kSolids[static_cast<std::size_t>(params.solid)];

    if (solid->order == 4) {
        for (int y = 0; y < params.d2; ++y) {
            for (int x = 0; x < params.d1; ++x) {
                GridSquare sq{};
                sq.x = static_cast<float>(x);
                sq.y = static_cast<float>(y);
                sq.points = {
                    x - 0.5f, y - 0.5f,
                    x - 0.5f, y + 0.5f,
                    x + 0.5f, y + 0.5f,
                    x + 0.5f, y - 0.5f
                };
                sq.npoints = 4;
                sq.directions[LEFT]  = 0x03;
                sq.directions[RIGHT] = 0x0C;
                sq.directions[UP]    = 0x09;
                sq.directions[DOWN]  = 0x06;
                callback(sq);
            }
        }
    } else {
        int firstix = -1;
        float theight = static_cast<float>(std::sqrt(3.0) / 2.0);

        for (int row = 0; row < params.d1 + params.d2; ++row) {
            int other = (row < params.d2) ? +1 : -1;
            int rowlen = (row < params.d2) ? (row + params.d1)
                                           : (2 * params.d2 + params.d1 - row);

            /* Down-pointing triangles */
            for (int i = 0; i < rowlen; ++i) {
                GridSquare sq{};
                int ix = 2 * i - (rowlen - 1);
                float x = ix * 0.5f;
                float y = theight * row;
                sq.x = x;
                sq.y = y + theight / 3.0f;
                sq.points = {
                    x - 0.5f, y,
                    x, y + theight,
                    x + 0.5f, y,
                    0.0f, 0.0f
                };
                sq.npoints = 3;

                sq.directions[LEFT]  = 0x03;
                sq.directions[RIGHT] = 0x06;
                sq.directions[UP]    = 0x05;
                sq.directions[DOWN]  = 0;
                sq.directions[UP_LEFT] = sq.directions[UP_RIGHT] = sq.directions[UP];
                sq.directions[DOWN_LEFT] = sq.directions[LEFT];
                sq.directions[DOWN_RIGHT] = sq.directions[RIGHT];
                sq.flip = true;

                if (firstix < 0)
                    firstix = ix & 3;
                ix -= firstix;
                sq.tetra_class = ((row + (ix & 1)) & 2) ^ (ix & 3);
                callback(sq);
            }

            /* Up-pointing triangles */
            for (int i = 0; i < rowlen + other; ++i) {
                GridSquare sq{};
                int ix = 2 * i - (rowlen + other - 1);
                float x = ix * 0.5f;
                float y = theight * row;
                sq.x = x;
                sq.y = y + 2.0f * theight / 3.0f;
                sq.points = {
                    x + 0.5f, y + theight,
                    x, y,
                    x - 0.5f, y + theight,
                    0.0f, 0.0f
                };
                sq.npoints = 3;

                sq.directions[LEFT]  = 0x06;
                sq.directions[RIGHT] = 0x03;
                sq.directions[DOWN]  = 0x05;
                sq.directions[UP]    = 0;
                sq.directions[DOWN_LEFT] = sq.directions[DOWN_RIGHT] = sq.directions[DOWN];
                sq.directions[UP_LEFT] = sq.directions[LEFT];
                sq.directions[UP_RIGHT] = sq.directions[RIGHT];
                sq.flip = false;

                if (firstix < 0)
                    firstix = (ix - 1) & 3;
                ix -= firstix;
                sq.tetra_class = ((row + (ix & 1)) & 2) ^ (ix & 3);
                callback(sq);
            }
        }
    }
}

int grid_area(int d1, int d2, int order) noexcept {
    if (order == 4)
        return d1 * d2;
    return d1 * d1 + d2 * d2 + 4 * d1 * d2;
}

int lowest_face(const Solid &solid) noexcept {
    int best = 0;
    float zmin = 0.0f;
    for (int i = 0; i < solid.nfaces; ++i) {
        float z = 0.0f;
        for (int j = 0; j < solid.order; ++j) {
            int f = solid.faces[static_cast<std::size_t>(i * solid.order + j)];
            z += solid.vertices[static_cast<std::size_t>(f * 3 + 2)];
        }
        if (i == 0 || zmin > z) {
            zmin = z;
            best = i;
        }
    }
    return best;
}

bool align_poly(const Solid &solid, const GridSquare &gsq, int *pkey) noexcept {
    float zmin = 0.0f;
    int flip = gsq.flip ? -1 : +1;

    for (int i = 0; i < solid.nvertices; ++i) {
        float vz = solid.vertices[static_cast<std::size_t>(i * 3 + 2)];
        if (zmin > vz)
            zmin = vz;
    }

    for (int j = 0; j < gsq.npoints; ++j) {
        int matches = 0;
        int index = -1;
        for (int i = 0; i < solid.nvertices; ++i) {
            float dist = 0.0f;
            dist += sq(solid.vertices[static_cast<std::size_t>(i * 3 + 0)] * flip -
                       gsq.points[static_cast<std::size_t>(j * 2 + 0)] + gsq.x);
            dist += sq(solid.vertices[static_cast<std::size_t>(i * 3 + 1)] * flip -
                       gsq.points[static_cast<std::size_t>(j * 2 + 1)] + gsq.y);
            dist += sq(solid.vertices[static_cast<std::size_t>(i * 3 + 2)] - zmin);

            if (dist < 0.1f) {
                ++matches;
                index = i;
            }
        }
        if (matches != 1 || index < 0)
            return false;
        pkey[j] = index;
    }
    return true;
}

void flip_poly(Solid &solid, bool flip) noexcept {
    if (!flip) return;
    for (int i = 0; i < solid.nvertices; ++i) {
        solid.vertices[static_cast<std::size_t>(i * 3 + 0)] *= -1.0f;
        solid.vertices[static_cast<std::size_t>(i * 3 + 1)] *= -1.0f;
    }
    for (int i = 0; i < solid.nfaces; ++i) {
        solid.normals[static_cast<std::size_t>(i * 3 + 0)] *= -1.0f;
        solid.normals[static_cast<std::size_t>(i * 3 + 1)] *= -1.0f;
    }
}

Solid transform_poly(const Solid &solid, bool flip, int key0, int key1, float angle) {
    Solid ret = solid;
    flip_poly(ret, flip);

    float vx = ret.vertices[static_cast<std::size_t>(key1 * 3 + 0)] -
               ret.vertices[static_cast<std::size_t>(key0 * 3 + 0)];
    float vy = ret.vertices[static_cast<std::size_t>(key1 * 3 + 1)] -
               ret.vertices[static_cast<std::size_t>(key0 * 3 + 1)];
    assert(approx_eq(vx * vx + vy * vy, 1.0f));

    std::array<float, 9> vmatrix = {
         vx, -vy, 0.0f,
         vy,  vx, 0.0f,
        0.0f, 0.0f, 1.0f
    };

    float ax = std::cos(angle);
    float ay = std::sin(angle);
    std::array<float, 9> amatrix = {
        1.0f, 0.0f, 0.0f,
        0.0f,   ax,  -ay,
        0.0f,   ay,   ax
    };

    std::array<float, 9> vmatrix2 = vmatrix;
    vmatrix2[1] = vy;
    vmatrix2[3] = -vy;

    for (int i = 0; i < ret.nvertices; ++i) {
        float *v = ret.vertices.data() + 3 * i;
        matmul(v, vmatrix.data(), v);
        matmul(v, amatrix.data(), v);
        matmul(v, vmatrix2.data(), v);
    }
    for (int i = 0; i < ret.nfaces; ++i) {
        float *n = ret.normals.data() + 3 * i;
        matmul(n, vmatrix.data(), n);
        matmul(n, amatrix.data(), n);
        matmul(n, vmatrix2.data(), n);
    }

    return ret;
}

int find_move_dest(const State &from, int direction, int *skey, int *dkey) {
    const GridSquare &cur = from.square(from.current);
    int mask = cur.directions[static_cast<std::size_t>(direction)];
    if (mask == 0)
        return -1;

    std::array<float, 4> points{};
    int j = 0;
    for (int i = 0; i < cur.npoints; ++i) {
        if (mask & (1 << i)) {
            points[static_cast<std::size_t>(j * 2)]     = cur.points[static_cast<std::size_t>(i * 2)];
            points[static_cast<std::size_t>(j * 2 + 1)] = cur.points[static_cast<std::size_t>(i * 2 + 1)];
            skey[j] = i;
            ++j;
        }
    }
    assert(j == 2);

    int nsq = from.nsquares();
    for (int i = 0; i < nsq; ++i) {
        if (i == from.current) continue;
        const GridSquare &cand = from.square(i);
        int match = 0;
        for (int k = 0; k < cand.npoints; ++k) {
            float d0 = sq(cand.points[static_cast<std::size_t>(k * 2)] - points[0]) +
                       sq(cand.points[static_cast<std::size_t>(k * 2 + 1)] - points[1]);
            if (d0 < 0.1f)
                dkey[match++] = k;
            float d1 = sq(cand.points[static_cast<std::size_t>(k * 2)] - points[2]) +
                       sq(cand.points[static_cast<std::size_t>(k * 2 + 1)] - points[3]);
            if (d1 < 0.1f)
                dkey[match++] = k;
        }
        if (match == 2)
            return i;
    }
    return -1;
}

struct BBox {
    float l = 0.0f, r = 0.0f, u = 0.0f, d = 0.0f;
};

void extend_bbox(BBox &bb, const GridSquare &gsq) noexcept {
    for (int i = 0; i < gsq.npoints; ++i) {
        float px = gsq.points[static_cast<std::size_t>(i * 2)];
        float py = gsq.points[static_cast<std::size_t>(i * 2 + 1)];
        if (bb.l > px) bb.l = px;
        if (bb.r < px) bb.r = px;
        if (bb.u > py) bb.u = py;
        if (bb.d < py) bb.d = py;
    }
}

BBox find_bbox(const Params &params) {
    float bound = 2.0f * (params.d1 + params.d2);
    BBox bb{bound, -bound, bound, -bound};
    enum_grid_squares(params, [&](const GridSquare &gsq) { extend_bbox(bb, gsq); });
    return bb;
}

int xsize(float gs, const BBox &bb, const Solid &solid) noexcept {
    return static_cast<int>((bb.r - bb.l + 2.0f * solid.border) * gs);
}

int ysize(float gs, const BBox &bb, const Solid &solid) noexcept {
    return static_cast<int>((bb.d - bb.u + 2.0f * solid.border) * gs);
}

} // namespace

class CubeGame final : public Game {
public:
    const char *name() const override { return "Cube"; }
    const char *winhelp_topic() const override { return "games.cube"; }
    const char *htmlhelp_topic() const override { return "cube"; }
    int preferred_tilesize() const override { return kPreferredGridScale; }
    bool can_configure() const override { return true; }
    bool wants_statusbar() const override { return true; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>(CUBE, 4, 4);
    }

    std::vector<Preset> presets() const override {
        std::vector<Preset> out;
        out.push_back({"Cube",        std::make_unique<Params>(CUBE, 4, 4)});
        out.push_back({"Tetrahedron", std::make_unique<Params>(TETRAHEDRON, 1, 2)});
        out.push_back({"Octahedron",  std::make_unique<Params>(OCTAHEDRON, 2, 2)});
        out.push_back({"Icosahedron", std::make_unique<Params>(ICOSAHEDRON, 3, 3)});
        return out;
    }

    void decode_params(GameParams &gp, std::string_view sv) const override {
        auto &ret = static_cast<Params &>(gp);
        std::string s(sv);
        const char *p = s.c_str();
        switch (*p) {
            case 't': ret.solid = TETRAHEDRON; ++p; break;
            case 'c': ret.solid = CUBE;        ++p; break;
            case 'o': ret.solid = OCTAHEDRON;  ++p; break;
            case 'i': ret.solid = ICOSAHEDRON; ++p; break;
            default: break;
        }
        ret.d1 = ret.d2 = std::atoi(p);
        while (*p && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (*p == 'x') {
            ++p;
            ret.d2 = std::atoi(p);
        }
    }

    std::string encode_params(const GameParams &gp, bool) const override {
        const auto &p = static_cast<const Params &>(gp);
        assert(p.solid >= 0 && p.solid < 4);
        return std::string(1, "tcoi"[p.solid]) + std::to_string(p.d1) + "x" + std::to_string(p.d2);
    }

    std::vector<ConfigField> configure(const GameParams &gp) const override {
        const auto &p = static_cast<const Params &>(gp);
        return {
            ConfigField::choices("Type of solid", ":Tetrahedron:Cube:Octahedron:Icosahedron", p.solid),
            ConfigField::integer("Width / top", p.d1),
            ConfigField::integer("Height / bottom", p.d2),
        };
    }

    std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &cfg) const override {
        return std::make_unique<Params>(
            cfg[0].selected,
            std::atoi(cfg[1].sval.c_str()),
            std::atoi(cfg[2].sval.c_str()));
    }

    const char *validate_params(const GameParams &gp, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        if (params.solid < 0 || params.solid >= static_cast<int>(kSolids.size()))
            return "Unrecognised solid type";

        if (params.d1 < 0 || params.d2 < 0)
            return "Grid dimensions may not be negative";

        const Solid &solid = *kSolids[static_cast<std::size_t>(params.solid)];
        if (solid.order == 4) {
            if (params.d1 <= 1 || params.d2 <= 1)
                return "Both grid dimensions must be greater than one";
            if (params.d2 > INT_MAX / params.d1)
                return "Grid area must not be unreasonably large";
        } else {
            if (params.d1 <= 0 && params.d2 <= 0)
                return "At least one grid dimension must be greater than zero";

            if ((params.d1 > 0 && params.d1 > INT_MAX / params.d1) ||
                (params.d2 > 0 &&
                 params.d2 > (INT_MAX - params.d1 * params.d1) / params.d2) ||
                (params.d2 > 0 &&
                 params.d1 * params.d2 > (INT_MAX - params.d1 * params.d1 -
                                          params.d2 * params.d2) / params.d2))
                return "Grid area must not be unreasonably large";
        }

        int nclasses = (params.solid == TETRAHEDRON) ? 4
                     : (params.solid == OCTAHEDRON)  ? 2
                                                     : 1;
        std::array<int, 4> classes{};
        enum_grid_squares(params, [&](const GridSquare &gsq) {
            int thisclass = (nclasses == 4) ? gsq.tetra_class
                          : (nclasses == 2) ? static_cast<int>(gsq.flip)
                                            : 0;
            classes[static_cast<std::size_t>(thisclass)]++;
        });

        for (int i = 0; i < nclasses; ++i) {
            if (classes[static_cast<std::size_t>(i)] < solid.nfaces / nclasses)
                return "Not enough grid space to place all blue faces";
        }

        if (grid_area(params.d1, params.d2, solid.order) < solid.nfaces + 1)
            return "Not enough space to place the solid on an empty square";

        return nullptr;
    }

    std::string new_desc(const GameParams &gp, Random rs,
                         std::optional<std::string> &, bool) const override {
        const auto &params = static_cast<const Params &>(gp);
        const Solid &solid = *kSolids[static_cast<std::size_t>(params.solid)];
        int area = grid_area(params.d1, params.d2, solid.order);
        int nclasses = (params.solid == TETRAHEDRON) ? 4
                     : (params.solid == OCTAHEDRON)  ? 2
                                                     : 1;

        std::array<std::vector<int>, 4> class_squares;
        int squareindex = 0;
        enum_grid_squares(params, [&](const GridSquare &gsq) {
            int thisclass = (nclasses == 4) ? gsq.tetra_class
                          : (nclasses == 2) ? static_cast<int>(gsq.flip)
                                            : 0;
            class_squares[static_cast<std::size_t>(thisclass)].push_back(squareindex++);
        });

        int facesperclass = solid.nfaces / nclasses;
        for (int i = 0; i < nclasses; ++i)
            assert(static_cast<int>(class_squares[static_cast<std::size_t>(i)].size()) >= facesperclass);
        assert(squareindex == area);

        std::vector<bool> flags(static_cast<std::size_t>(area), false);
        for (int i = 0; i < nclasses; ++i) {
            auto &vec = class_squares[static_cast<std::size_t>(i)];
            for (int j = 0; j < facesperclass; ++j) {
                std::size_t n = static_cast<std::size_t>(rs.upto(static_cast<unsigned long>(vec.size())));
                assert(!flags[static_cast<std::size_t>(vec[n])]);
                flags[static_cast<std::size_t>(vec[n])] = true;
                vec.erase(vec.begin() + static_cast<std::ptrdiff_t>(n));
            }
        }

        std::string desc;
        desc.reserve(static_cast<std::size_t>(area / 4 + 16));
        std::vector<int> nonblue;
        nonblue.reserve(static_cast<std::size_t>(area));
        int j = 0, k = 8;
        for (int i = 0; i < area; ++i) {
            if (flags[static_cast<std::size_t>(i)]) {
                j |= k;
            } else {
                nonblue.push_back(i);
            }
            k >>= 1;
            if (!k) {
                desc.push_back("0123456789ABCDEF"[j]);
                k = 8;
                j = 0;
            }
        }
        if (k != 8)
            desc.push_back("0123456789ABCDEF"[j]);

        int start = nonblue[static_cast<std::size_t>(rs.upto(static_cast<unsigned long>(nonblue.size())))];
        desc.push_back(',');
        desc += std::to_string(start);
        return desc;
    }

    const char *validate_desc(const GameParams &gp, std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        int area = grid_area(params.d1, params.d2, kSolids[static_cast<std::size_t>(params.solid)]->order);
        std::size_t nhex = static_cast<std::size_t>((area + 3) / 4);

        for (std::size_t j = 0; j < nhex; ++j) {
            if (j >= desc.size())
                return "Not enough hex digits at start of string";
            char c = desc[j];
            if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'))
                continue;
            return "Not enough hex digits at start of string";
        }

        if (nhex >= desc.size() || desc[nhex] != ',')
            return "Expected ',' after hex digits";

        std::size_t i = nhex + 1;
        if (i >= desc.size())
            return "Expected decimal integer after ','";
        for (; i < desc.size(); ++i) {
            if (desc[i] < '0' || desc[i] > '9')
                return "Expected decimal integer after ','";
        }
        return nullptr;
    }

    std::unique_ptr<GameState> new_game(midend *, const GameParams &gp,
                                        std::string_view desc) const override {
        const auto &params = static_cast<const Params &>(gp);
        auto state = std::make_unique<State>();
        state->params = params;
        state->solid = kSolids[static_cast<std::size_t>(params.solid)];

        int area = grid_area(params.d1, params.d2, state->solid->order);
        auto squares = std::make_shared<std::vector<GridSquare>>();
        squares->reserve(static_cast<std::size_t>(area));
        enum_grid_squares(params, [&](const GridSquare &gsq) { squares->push_back(gsq); });
        assert(static_cast<int>(squares->size()) == area);
        state->squares = std::move(squares);

        state->facecolours.assign(static_cast<std::size_t>(state->solid->nfaces), 0);
        state->bluemask.assign(static_cast<std::size_t>(area), false);

        std::string dstr(desc);
        const char *p = dstr.c_str();
        int j = 8, v = 0;
        for (int i = 0; i < area; ++i) {
            if (j == 8) {
                v = *p++;
                if (v >= '0' && v <= '9')
                    v -= '0';
                else if (v >= 'A' && v <= 'F')
                    v -= 'A' - 10;
                else if (v >= 'a' && v <= 'f')
                    v -= 'a' - 10;
                else
                    break;
            }
            if (v & j)
                state->set_square(i, true);
            j >>= 1;
            if (j == 0)
                j = 8;
        }

        if (*p == ',')
            ++p;

        state->current = std::atoi(p);
        if (state->current < 0 || state->current >= area)
            state->current = 0;

        std::array<int, 4> pkey{};
        bool aligned = align_poly(*state->solid, state->square(state->current), pkey.data());
        assert(aligned);
        (void)aligned;

        state->dpkey = {pkey[0], pkey[1]};
        state->spkey = {pkey[0], pkey[1]};
        state->dgkey = {0, 1};
        state->sgkey = {0, 1};
        state->previous = state->current;
        state->angle = 0.0f;
        state->completed = 0;
        state->movecount = 0;

        return state;
    }

    std::unique_ptr<GameUI> new_ui(const GameState &) const override {
        return std::make_unique<UI>();
    }

    MoveResult interpret_move(const GameState &gs, GameUI *,
                              const GameDrawState &gds,
                              int x, int y, int button) const override {
        const auto &state = static_cast<const State &>(gs);
        const auto &ds = static_cast<const DrawState &>(gds);

        button = button & (~MOD_MASK | MOD_NUM_KEYPAD);

        int direction = LEFT;
        if (button == CURSOR_UP || button == (MOD_NUM_KEYPAD | '8'))
            direction = UP;
        else if (button == CURSOR_DOWN || button == (MOD_NUM_KEYPAD | '2'))
            direction = DOWN;
        else if (button == CURSOR_LEFT || button == (MOD_NUM_KEYPAD | '4'))
            direction = LEFT;
        else if (button == CURSOR_RIGHT || button == (MOD_NUM_KEYPAD | '6'))
            direction = RIGHT;
        else if (button == (MOD_NUM_KEYPAD | '7'))
            direction = UP_LEFT;
        else if (button == (MOD_NUM_KEYPAD | '1'))
            direction = DOWN_LEFT;
        else if (button == (MOD_NUM_KEYPAD | '9'))
            direction = UP_RIGHT;
        else if (button == (MOD_NUM_KEYPAD | '3'))
            direction = DOWN_RIGHT;
        else if (button == LEFT_BUTTON) {
            const GridSquare &cur = state.square(state.current);
            int cx = static_cast<int>(cur.x * ds.gridscale) + ds.ox;
            int cy = static_cast<int>(cur.y * ds.gridscale) + ds.oy;

            if (x == cx && y == cy)
                return MoveResult::no_effect();

            double angle = std::atan2(static_cast<double>(y - cy), static_cast<double>(x - cx));
            if (cur.npoints == 4) {
                if (std::fabs(angle) > 3.0 * PI / 4.0)
                    direction = LEFT;
                else if (std::fabs(angle) < PI / 4.0)
                    direction = RIGHT;
                else if (angle > 0.0)
                    direction = DOWN;
                else
                    direction = UP;
            } else if (cur.directions[UP] == 0) {
                if (angle < -PI / 2.0 || angle > 5.0 * PI / 6.0)
                    direction = LEFT;
                else if (angle > PI / 6.0)
                    direction = DOWN;
                else
                    direction = RIGHT;
            } else {
                assert(cur.directions[DOWN] == 0);
                if (angle > PI / 2.0 || angle < -5.0 * PI / 6.0)
                    direction = LEFT;
                else if (angle < -PI / 6.0)
                    direction = UP;
                else
                    direction = RIGHT;
            }
        } else {
            return MoveResult::unused();
        }

        const GridSquare &cur = state.square(state.current);
        int mask = cur.directions[static_cast<std::size_t>(direction)];
        if (mask == 0)
            return MoveResult::no_effect();

        if (direction > DOWN) {
            for (int i = LEFT; i <= DOWN; ++i) {
                if (cur.directions[static_cast<std::size_t>(i)] == mask) {
                    direction = i;
                    break;
                }
            }
            assert(direction <= DOWN);
        }

        std::array<int, 2> skey{}, dkey{};
        if (find_move_dest(state, direction, skey.data(), dkey.data()) < 0)
            return MoveResult::no_effect();

        if (direction == LEFT)  return MoveResult::move("L");
        if (direction == RIGHT) return MoveResult::move("R");
        if (direction == UP)    return MoveResult::move("U");
        if (direction == DOWN)  return MoveResult::move("D");
        return MoveResult::no_effect();
    }

    std::unique_ptr<GameState> execute_move(const GameState &gs,
                                            std::string_view move) const override {
        const auto &from = static_cast<const State &>(gs);
        if (move.empty())
            return nullptr;

        int direction = LEFT;
        switch (move[0]) {
            case 'L': direction = LEFT; break;
            case 'R': direction = RIGHT; break;
            case 'U': direction = UP; break;
            case 'D': direction = DOWN; break;
            default: return nullptr;
        }

        std::array<int, 2> skey{}, dkey{};
        int dest = find_move_dest(from, direction, skey.data(), dkey.data());
        if (dest < 0)
            return nullptr;

        auto ret = std::make_unique<State>(from);
        ret->current = dest;

        std::array<int, 2> pkey{};
        {
            std::array<int, 4> all_pkey{};
            align_poly(*from.solid, from.square(from.current), all_pkey.data());
            pkey[0] = all_pkey[static_cast<std::size_t>(skey[0])];
            pkey[1] = all_pkey[static_cast<std::size_t>(skey[1])];
        }

        float angle = 0.0f;
        {
            std::array<int, 2> f{};
            int nf = 0;
            for (int i = 0; i < from.solid->nfaces; ++i) {
                int match = 0;
                for (int j = 0; j < from.solid->order; ++j) {
                    int fv = from.solid->faces[static_cast<std::size_t>(i * from.solid->order + j)];
                    if (fv == pkey[0] || fv == pkey[1])
                        ++match;
                }
                if (match == 2) {
                    assert(nf < 2);
                    f[static_cast<std::size_t>(nf++)] = i;
                }
            }
            assert(nf == 2);

            float dp = 0.0f;
            for (int i = 0; i < 3; ++i) {
                dp += from.solid->normals[static_cast<std::size_t>(f[0] * 3 + i)] *
                      from.solid->normals[static_cast<std::size_t>(f[1] * 3 + i)];
            }
            angle = std::acos(dp);
        }

        if (from.solid->order == 4 && direction == UP)
            angle = -angle;

        std::array<int, 4> aligned_pkey{};
        Solid poly = transform_poly(*from.solid, from.square(from.current).flip,
                                    pkey[0], pkey[1], angle);
        flip_poly(poly, from.square(ret->current).flip);
        bool success = align_poly(poly, from.square(ret->current), aligned_pkey.data());

        if (!success) {
            angle = -angle;
            poly = transform_poly(*from.solid, from.square(from.current).flip,
                                  pkey[0], pkey[1], angle);
            flip_poly(poly, from.square(ret->current).flip);
            success = align_poly(poly, from.square(ret->current), aligned_pkey.data());
        }
        assert(success);
        (void)success;

        {
            std::vector<int> newcolours(static_cast<std::size_t>(from.solid->nfaces), -1);
            for (int i = 0; i < from.solid->nfaces; ++i) {
                int nmatch = 0;
                for (int j = 0; j < poly.nfaces; ++j) {
                    float dist = 0.0f;
                    for (int k = 0; k < 3; ++k) {
                        dist += sq(poly.normals[static_cast<std::size_t>(j * 3 + k)] -
                                   from.solid->normals[static_cast<std::size_t>(i * 3 + k)]);
                    }
                    if (approx_eq(dist, 0.0f)) {
                        ++nmatch;
                        newcolours[static_cast<std::size_t>(i)] = ret->facecolours[static_cast<std::size_t>(j)];
                    }
                }
                assert(nmatch == 1);
            }
            for (int c : newcolours)
                assert(c != -1);
            ret->facecolours = std::move(newcolours);
        }

        ret->movecount++;

        if (!ret->completed) {
            int lf = lowest_face(*from.solid);
            int old_face = ret->facecolours[static_cast<std::size_t>(lf)];
            ret->facecolours[static_cast<std::size_t>(lf)] = ret->get_square(ret->current) ? 1 : 0;
            ret->set_square(ret->current, old_face != 0);

            int nblue = 0;
            for (int c : ret->facecolours)
                if (c) ++nblue;
            if (nblue == ret->solid->nfaces)
                ret->completed = ret->movecount;
        }

        {
            std::array<int, 4> dp{};
            bool ok = align_poly(*ret->solid, ret->square(ret->current), dp.data());
            assert(ok);
            (void)ok;
            ret->dpkey = {dp[0], dp[1]};
            ret->dgkey = {0, 1};
        }

        ret->spkey = pkey;
        ret->sgkey = skey;
        ret->previous = from.current;
        ret->angle = angle;
        return ret;
    }

    void compute_size(const GameParams &gp, int tilesize,
                      const GameUI *, int &x, int &y) const override {
        const auto &params = static_cast<const Params &>(gp);
        BBox bb = find_bbox(params);
        const Solid &solid = *kSolids[static_cast<std::size_t>(params.solid)];
        x = xsize(static_cast<float>(tilesize), bb, solid);
        y = ysize(static_cast<float>(tilesize), bb, solid);
    }

    void set_size(Drawing, GameDrawState &gds,
                  const GameParams &gp, int tilesize) const override {
        auto &ds = static_cast<DrawState &>(gds);
        const auto &params = static_cast<const Params &>(gp);
        BBox bb = find_bbox(params);
        const Solid &solid = *kSolids[static_cast<std::size_t>(params.solid)];
        ds.gridscale = static_cast<float>(tilesize);
        ds.ox = static_cast<int>(-(bb.l - solid.border) * ds.gridscale);
        ds.oy = static_cast<int>(-(bb.u - solid.border) * ds.gridscale);
    }

    std::vector<RGB> colours(frontend *fe) const override {
        std::vector<RGB> ret(NCOLOURS);
        float bg[3];
        frontend_default_colour(fe, bg);
        ret[COL_BACKGROUND] = {bg[0], bg[1], bg[2]};
        ret[COL_BORDER]     = {0.0f, 0.0f, 0.0f};
        ret[COL_BLUE]       = {0.0f, 0.0f, 1.0f};
        return ret;
    }

    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &) const override {
        return std::make_unique<DrawState>();
    }

    void redraw(Drawing dr, GameDrawState &gds,
                const GameState *old_gs, const GameState &new_gs,
                int dir, const GameUI *,
                float animtime, float) const override {
        const auto &ds = static_cast<const DrawState &>(gds);
        const auto *oldstate = static_cast<const State *>(old_gs);
        const auto *state = &static_cast<const State &>(new_gs);

        BBox bb = find_bbox(state->params);
        int w = xsize(ds.gridscale, bb, *state->solid);
        int h = ysize(ds.gridscale, bb, *state->solid);

        dr.rect(0, 0, w, h, COL_BACKGROUND);

        if (dir < 0) {
            assert(oldstate);
            std::swap(oldstate, state);
            animtime = kRollTime - animtime;
        }

        float angle = 0.0f;
        int square = 0;
        const int *pkey = nullptr;
        const int *gkey = nullptr;

        if (!oldstate) {
            oldstate = state;
            angle = 0.0f;
            square = state->current;
            pkey = state->dpkey.data();
            gkey = state->dgkey.data();
        } else {
            angle = state->angle * animtime / kRollTime;
            square = state->previous;
            pkey = state->spkey.data();
            gkey = state->sgkey.data();
        }
        state = oldstate;

        int nsq = state->nsquares();
        for (int i = 0; i < nsq; ++i) {
            const GridSquare &gsq = state->square(i);
            std::array<int, 8> coords{};
            for (int j = 0; j < gsq.npoints; ++j) {
                coords[static_cast<std::size_t>(2 * j)] =
                    static_cast<int>(gsq.points[static_cast<std::size_t>(2 * j)] * ds.gridscale) + ds.ox;
                coords[static_cast<std::size_t>(2 * j + 1)] =
                    static_cast<int>(gsq.points[static_cast<std::size_t>(2 * j + 1)] * ds.gridscale) + ds.oy;
            }
            dr.polygon(std::span<const int>(coords.data(), static_cast<std::size_t>(gsq.npoints * 2)),
                       state->get_square(i) ? COL_BLUE : COL_BACKGROUND, COL_BORDER);
        }

        const GridSquare &cur = state->square(square);
        Solid poly = transform_poly(*state->solid, cur.flip, pkey[0], pkey[1], angle);

        std::array<float, 3> t{};
        for (int i = 0; i < 3; ++i) {
            float tc = 0.0f;
            for (int j = 0; j < 2; ++j) {
                float grid_coord = (i < 2)
                    ? cur.points[static_cast<std::size_t>(gkey[j] * 2 + i)]
                    : 0.0f;
                tc += grid_coord - poly.vertices[static_cast<std::size_t>(pkey[j] * 3 + i)];
            }
            t[static_cast<std::size_t>(i)] = tc / 2.0f;
        }
        for (int i = 0; i < poly.nvertices; ++i)
            for (int j = 0; j < 3; ++j)
                poly.vertices[static_cast<std::size_t>(i * 3 + j)] += t[static_cast<std::size_t>(j)];

        for (int i = 0; i < poly.nfaces; ++i) {
            std::array<float, 8> points{};
            std::array<int, 8> coords{};

            for (int j = 0; j < poly.order; ++j) {
                int f = poly.faces[static_cast<std::size_t>(i * poly.order + j)];
                points[static_cast<std::size_t>(j * 2)] =
                    poly.vertices[static_cast<std::size_t>(f * 3 + 0)] -
                    poly.vertices[static_cast<std::size_t>(f * 3 + 2)] * poly.shear;
                points[static_cast<std::size_t>(j * 2 + 1)] =
                    poly.vertices[static_cast<std::size_t>(f * 3 + 1)] -
                    poly.vertices[static_cast<std::size_t>(f * 3 + 2)] * poly.shear;
            }

            for (int j = 0; j < poly.order; ++j) {
                coords[static_cast<std::size_t>(j * 2)] =
                    static_cast<int>(std::floor(points[static_cast<std::size_t>(j * 2)] * ds.gridscale)) + ds.ox;
                coords[static_cast<std::size_t>(j * 2 + 1)] =
                    static_cast<int>(std::floor(points[static_cast<std::size_t>(j * 2 + 1)] * ds.gridscale)) + ds.oy;
            }

            float v1x = points[2] - points[0];
            float v1y = points[3] - points[1];
            float v2x = points[4] - points[2];
            float v2y = points[5] - points[3];
            if (v1x * v2y - v1y * v2x <= 0.0f)
                continue;

            dr.polygon(std::span<const int>(coords.data(), static_cast<std::size_t>(poly.order * 2)),
                       state->facecolours[static_cast<std::size_t>(i)] ? COL_BLUE : COL_BACKGROUND,
                       COL_BORDER);
        }

        dr.update(0, 0, w, h);

        std::string statusbuf = (state->completed ? "COMPLETED! Moves: " : "Moves: ") +
                                std::to_string(state->completed ? state->completed : state->movecount);
        dr.status_bar(statusbuf);
    }

    float anim_length(const GameState &, const GameState &, int, GameUI *) const override {
        return kRollTime;
    }

    void get_cursor_location(const GameUI &, const GameDrawState &gds,
                             const GameState &gs, const GameParams &gp,
                             int *x, int *y, int *w, int *h) const override {
        const auto &ds = static_cast<const DrawState &>(gds);
        const auto &state = static_cast<const State &>(gs);
        const auto &params = static_cast<const Params &>(gp);

        float bound = 2.0f * (params.d1 + params.d2);
        BBox bb{bound, -bound, bound, -bound};
        extend_bbox(bb, state.square(state.current));

        *x = static_cast<int>(bb.l * ds.gridscale) + ds.ox;
        *y = static_cast<int>(bb.u * ds.gridscale) + ds.oy;
        *w = static_cast<int>((bb.r - bb.l) * ds.gridscale);
        *h = static_cast<int>((bb.d - bb.u) * ds.gridscale);
    }

    int status(const GameState &gs) const override {
        return static_cast<const State &>(gs).completed ? +1 : 0;
    }
};

} // namespace puzzles::cube_game

PUZZLES_REGISTER_GAME(cube, puzzles::cube_game::CubeGame)
