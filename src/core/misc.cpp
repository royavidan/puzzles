/*
 * misc.cpp: Miscellaneous helpful functions.
 */

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "puzzles/game.hpp"

extern "C" {

char MOVE_UI_UPDATE[] = "";
char MOVE_NO_EFFECT[] = "";
char MOVE_UNUSED[] = "";

void free_cfg(config_item *cfg) {
    for (config_item *i = cfg; i->type != C_END; ++i)
        if (i->type == C_STRING)
            sfree(i->u.string.sval);
    sfree(cfg);
}

void free_keys(key_label *keys, int nkeys) {
    for (int i = 0; i < nkeys; ++i)
        sfree(keys[i].label);
    sfree(keys);
}

void obfuscate_bitmap(unsigned char *bmp, int bits, bool decode) {
    int bytes = (bits + 7) / 8;
    int firsthalf = bytes / 2;
    int secondhalf = bytes - firsthalf;

    struct Step {
        unsigned char *seedstart;
        int seedlen;
        unsigned char *targetstart;
        int targetlen;
    } steps[2];

    steps[decode ? 1 : 0] = {bmp + firsthalf, secondhalf, bmp, firsthalf};
    steps[decode ? 0 : 1] = {bmp, firsthalf, bmp + firsthalf, secondhalf};

    for (int i = 0; i < 2; ++i) {
        SHA_State base, final_state;
        unsigned char digest[20];
        char numberbuf[80];
        int digestpos = 20, counter = 0;

        SHA_Init(&base);
        SHA_Bytes(&base, steps[i].seedstart, steps[i].seedlen);

        for (int j = 0; j < steps[i].targetlen; ++j) {
            if (digestpos >= 20) {
                std::sprintf(numberbuf, "%d", counter++);
                final_state = base;
                SHA_Bytes(&final_state, numberbuf, static_cast<int>(std::strlen(numberbuf)));
                SHA_Final(&final_state, digest);
                digestpos = 0;
            }
            steps[i].targetstart[j] ^= digest[digestpos++];
        }

        if (bits % 8)
            bmp[bits / 8] &= 0xFF & (0xFF00 >> (bits % 8));
    }
}

char *bin2hex(const unsigned char *in, int inlen) {
    char *ret = snewn(inlen * 2 + 1, char);
    char *p = ret;
    for (int i = 0; i < inlen * 2; ++i) {
        int v = in[i / 2];
        if (i % 2 == 0) v >>= 4;
        *p++ = "0123456789abcdef"[v & 0xF];
    }
    *p = '\0';
    return ret;
}

unsigned char *hex2bin(const char *in, int outlen) {
    auto *ret = snewn(outlen, unsigned char);
    std::memset(ret, 0, static_cast<std::size_t>(outlen));
    for (int i = 0; i < outlen * 2; ++i) {
        int c = in[i];
        int v = 0;
        assert(c != 0);
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        ret[i / 2] |= static_cast<unsigned char>(v << (4 * (1 - (i % 2))));
    }
    return ret;
}

char *fgetline(FILE *fp) {
    std::string line;
    char buf[512];
    while (std::fgets(buf, sizeof(buf), fp)) {
        line += buf;
        if (!line.empty() && line.back() == '\n')
            break;
    }
    if (line.empty())
        return nullptr;
    return dupstr(line.c_str());
}

int getenv_bool(const char *name, int dflt) {
    char *env = std::getenv(name);
    if (!env) return dflt;
    return std::strchr("yYtT", env[0]) ? true : false;
}

static float colour_distance(const float a[3], const float b[3]) {
    return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) +
                     (a[1] - b[1]) * (a[1] - b[1]) +
                     (a[2] - b[2]) * (a[2] - b[2]));
}

void colour_mix(const float src1[3], const float src2[3], float p, float dst[3]) {
    for (int i = 0; i < 3; ++i)
        dst[i] = src1[i] * (1.0f - p) + src2[i] * p;
}

void game_mkhighlight_specific(frontend *, float *ret,
                               int background, int highlight, int lowlight) {
    static constexpr float black[3] = {0.0f, 0.0f, 0.0f};
    static constexpr float white[3] = {1.0f, 1.0f, 1.0f};
    const float k = std::sqrt(3.0f) / 6.0f;
    float db = 0.0f;

    if (lowlight >= 0) {
        db = colour_distance(&ret[background * 3], black);
        if (db < k) {
            for (int i = 0; i < 3; ++i) ret[lowlight * 3 + i] = black[i];
            if (db == 0.0f)
                colour_mix(black, white, k / std::sqrt(3.0f), &ret[background * 3]);
            else
                colour_mix(black, &ret[background * 3], k / db, &ret[background * 3]);
        } else {
            colour_mix(&ret[background * 3], black, k / db, &ret[lowlight * 3]);
        }
    }
    if (highlight >= 0) {
        float dw = colour_distance(&ret[background * 3], white);
        if (dw < k) {
            for (int i = 0; i < 3; ++i) ret[highlight * 3 + i] = white[i];
            if (dw == 0.0f)
                colour_mix(white, black, k / std::sqrt(3.0f), &ret[background * 3]);
            else
                colour_mix(white, &ret[background * 3], k / dw, &ret[background * 3]);
            if (lowlight >= 0)
                colour_mix(&ret[background * 3], black, k / db, &ret[lowlight * 3]);
        } else {
            colour_mix(&ret[background * 3], white, k / dw, &ret[highlight * 3]);
        }
    }
}

void game_mkhighlight(frontend *fe, float *ret,
                      int background, int highlight, int lowlight) {
    frontend_default_colour(fe, &ret[background * 3]);
    game_mkhighlight_specific(fe, ret, background, highlight, lowlight);
}

void swap_regions(void *av, void *bv, size_t size) {
    char tmpbuf[512];
    auto *a = static_cast<char *>(av);
    auto *b = static_cast<char *>(bv);
    while (size > 0) {
        std::size_t thislen = std::min(size, sizeof(tmpbuf));
        std::memcpy(tmpbuf, a, thislen);
        std::memcpy(a, b, thislen);
        std::memcpy(b, tmpbuf, thislen);
        a += thislen;
        b += thislen;
        size -= thislen;
    }
}

void shuffle(void *array, int nelts, int eltsize, random_state *rs) {
    auto *carray = static_cast<char *>(array);
    for (int i = nelts; i-- > 1;) {
        int j = static_cast<int>(random_upto(rs, static_cast<unsigned long>(i + 1)));
        if (j != i)
            swap_regions(carray + eltsize * i, carray + eltsize * j, static_cast<std::size_t>(eltsize));
    }
}

void draw_rect_outline(drawing *dr, int x, int y, int w, int h, int colour) {
    int coords[8] = {x, y, x, y + h - 1, x + w - 1, y + h - 1, x + w - 1, y};
    draw_polygon(dr, coords, 4, -1, colour);
}

void draw_rect_corners(drawing *dr, int cx, int cy, int r, int col) {
    draw_line(dr, cx - r, cy - r, cx - r, cy - r / 2, col);
    draw_line(dr, cx - r, cy - r, cx - r / 2, cy - r, col);
    draw_line(dr, cx - r, cy + r, cx - r, cy + r / 2, col);
    draw_line(dr, cx - r, cy + r, cx - r / 2, cy + r, col);
    draw_line(dr, cx + r, cy - r, cx + r, cy - r / 2, col);
    draw_line(dr, cx + r, cy - r, cx + r / 2, cy - r, col);
    draw_line(dr, cx + r, cy + r, cx + r, cy + r / 2, col);
    draw_line(dr, cx + r, cy + r, cx + r / 2, cy + r, col);
}

int compare_integers(const void *av, const void *bv) {
    int a = *static_cast<const int *>(av);
    int b = *static_cast<const int *>(bv);
    return (a < b) ? -1 : (a > b ? +1 : 0);
}

char *move_cursor(int button, int *x, int *y, int maxw, int maxh, bool wrap,
                  bool *visible) {
    int dx = 0, dy = 0, ox = *x, oy = *y;
    switch (button) {
        case CURSOR_UP:    dy = -1; break;
        case CURSOR_DOWN:  dy = +1; break;
        case CURSOR_RIGHT: dx = +1; break;
        case CURSOR_LEFT:  dx = -1; break;
        default:           return MOVE_UNUSED;
    }
    if (wrap) {
        *x = (*x + dx + maxw) % maxw;
        *y = (*y + dy + maxh) % maxh;
    } else {
        *x = std::clamp(*x + dx, 0, maxw - 1);
        *y = std::clamp(*y + dy, 0, maxh - 1);
    }
    if (visible && !*visible) {
        *visible = true;
        return MOVE_UI_UPDATE;
    }
    return (*x != ox || *y != oy) ? MOVE_UI_UPDATE : MOVE_NO_EFFECT;
}

int c2pos(int w, int h, int cx, int cy) {
    if (cy == -1) return cx;
    if (cx == w) return w + cy;
    if (cy == h) return w + h + (w - cx - 1);
    if (cx == -1) return w + h + w + (h - cy - 1);
    assert(!"invalid cursor pos!");
    return -1;
}

int c2diff(int w, int h, int cx, int cy, int button) {
    int diff = 0;
    assert(IS_CURSOR_MOVE(button));
    if (cy == -1) diff = (button == CURSOR_RIGHT) ? +1 : (button == CURSOR_LEFT) ? -1 : diff;
    if (cy == h)  diff = (button == CURSOR_RIGHT) ? -1 : (button == CURSOR_LEFT) ? +1 : diff;
    if (cx == -1) diff = (button == CURSOR_UP) ? +1 : (button == CURSOR_DOWN) ? -1 : diff;
    if (cx == w)  diff = (button == CURSOR_UP) ? -1 : (button == CURSOR_DOWN) ? +1 : diff;

    if (button == CURSOR_LEFT && cx == w && (cy == 0 || cy == h - 1)) diff = (cy == 0) ? -1 : +1;
    if (button == CURSOR_RIGHT && cx == -1 && (cy == 0 || cy == h - 1)) diff = (cy == 0) ? +1 : -1;
    if (button == CURSOR_DOWN && cy == -1 && (cx == 0 || cx == w - 1)) diff = (cx == 0) ? -1 : +1;
    if (button == CURSOR_UP && cy == h && (cx == 0 || cx == w - 1)) diff = (cx == 0) ? +1 : -1;
    return diff;
}

void pos2c(int w, int h, int pos, int *cx, int *cy) {
    int perim = 2 * (w + h);
    pos = (pos + perim) % perim;
    if (pos < w) { *cx = pos; *cy = -1; return; }
    pos -= w;
    if (pos < h) { *cx = w; *cy = pos; return; }
    pos -= h;
    if (pos < w) { *cx = w - pos - 1; *cy = h; return; }
    pos -= w;
    if (pos < h) { *cx = -1; *cy = h - pos - 1; return; }
    assert(!"invalid pos, huh?");
}

void draw_text_outline(drawing *dr, int x, int y, int fonttype,
                       int fontsize, int align,
                       int text_colour, int outline_colour, const char *text) {
    if (outline_colour > -1) {
        draw_text(dr, x - 1, y, fonttype, fontsize, align, outline_colour, text);
        draw_text(dr, x + 1, y, fonttype, fontsize, align, outline_colour, text);
        draw_text(dr, x, y - 1, fonttype, fontsize, align, outline_colour, text);
        draw_text(dr, x, y + 1, fonttype, fontsize, align, outline_colour, text);
    }
    draw_text(dr, x, y, fonttype, fontsize, align, text_colour, text);
}

void copy_left_justified(char *buf, size_t sz, const char *str) {
    std::size_t len = std::strlen(str);
    assert(sz > 0 && len <= sz - 1);
    std::memset(buf, ' ', sz - 1);
    std::memcpy(buf, str, len);
    buf[sz - 1] = 0;
}

char *button2label(int button) {
    if (('A' <= button && button <= 'Z') ||
        ('a' <= button && button <= 'z') ||
        ('0' <= button && button <= '9')) {
        char str[2] = {static_cast<char>(button), '\0'};
        return dupstr(str);
    }
    switch (button) {
        case CURSOR_UP:     return dupstr("Up");
        case CURSOR_DOWN:   return dupstr("Down");
        case CURSOR_LEFT:   return dupstr("Left");
        case CURSOR_RIGHT:  return dupstr("Right");
        case CURSOR_SELECT: return dupstr("Select");
        case '\b':          return dupstr("Clear");
        default:            fatal("unknown generic key");
    }
    return nullptr;
}

char *make_prefs_path(const char *dir, const char *sep,
                      const game *g, const char *suffix) {
    if (!dir || !sep || !g || !suffix)
        return nullptr;
    std::string path = dir;
    path += sep;
    for (const char *q = g->name(); *q; ++q)
        if (*q != ' ')
            path.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*q))));
    path += suffix;
    return dupstr(path.c_str());
}

int n_times_root_k(int n_signed, int k) {
    int sign = n_signed < 0 ? -1 : +1;
    unsigned n = static_cast<unsigned>(n_signed * sign);
    unsigned x = 0, r = 0, m = 0;
    for (unsigned bitpos = UINT_MAX & ~(UINT_MAX >> 1); bitpos; bitpos >>= 1) {
        unsigned b = (n & bitpos) ? 1U : 0U;
        assert(x * x + r == static_cast<unsigned>(k) * m * m);
        assert(r < 2 * x + 1);
        unsigned a = 0;
        for (;; ++a) {
            unsigned pos = 4 * r + static_cast<unsigned>(k) * b * (4 * m + 1);
            unsigned neg = 4 * a * x + a * a;
            if (pos < neg) break;
        }
        --a;
        r = 4 * r + b * static_cast<unsigned>(k) * (4 * m + 1) - (4 * a * x + a * a);
        m = 2 * m + b;
        x = 2 * x + a;
    }
    if (r > x) ++x;
    if (sign == +1) return static_cast<int>(x);
    return INT_MIN + static_cast<int>(-x - static_cast<unsigned>(INT_MIN));
}

} // extern "C"
