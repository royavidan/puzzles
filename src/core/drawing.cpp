/*
 * drawing.cpp: Intermediary between the drawing interface as
 * presented to the back end, and that implemented by the front end.
 */

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "puzzles.h"

namespace {

struct PrintColour {
    int hatch;
    int hatch_when; // 0=never, 1=only-in-b&w, 2=always
    float r, g, b;
    float grey;
};

struct DrawingInternal {
    struct drawing pub;
    std::vector<PrintColour> colours;
    float scale = 1.0f;
    midend *me = nullptr;
    std::optional<std::string> laststatus;
};

inline DrawingInternal *as_internal(drawing *dr) {
    return reinterpret_cast<DrawingInternal *>(dr);
}

constexpr int kDrawingApiVersion = 1;

int add_print_colour(drawing *dr, float r, float g, float b,
                     float grey, int hatch, int hatch_when) {
    auto *dri = as_internal(dr);
    int idx = static_cast<int>(dri->colours.size());
    dri->colours.push_back({hatch, hatch_when, r, g, b, grey});
    return idx;
}

} // namespace

extern "C" {

drawing *drawing_new(const drawing_api *api, midend *me, void *handle) {
    if (api->version != kDrawingApiVersion) {
        fatal("Drawing API version mismatch: expected: %d, actual: %d\n",
              kDrawingApiVersion, api->version);
        return nullptr;
    }
    auto *dri = new DrawingInternal{};
    dri->pub.api = api;
    dri->pub.handle = handle;
    dri->me = me;
    return &dri->pub;
}

void drawing_free(drawing *dr) {
    delete as_internal(dr);
}

void draw_text(drawing *dr, int x, int y, int fonttype, int fontsize,
               int align, int colour, const char *text) {
    as_internal(dr)->pub.api->draw_text(dr, x, y, fonttype, fontsize, align, colour, text);
}

void draw_rect(drawing *dr, int x, int y, int w, int h, int colour) {
    as_internal(dr)->pub.api->draw_rect(dr, x, y, w, h, colour);
}

void draw_line(drawing *dr, int x1, int y1, int x2, int y2, int colour) {
    as_internal(dr)->pub.api->draw_line(dr, x1, y1, x2, y2, colour);
}

void draw_thick_line(drawing *dr, float thickness,
                     float x1, float y1, float x2, float y2, int colour) {
    auto *dri = as_internal(dr);
    if (thickness < 1.0f)
        thickness = 1.0f;
    if (dri->pub.api->draw_thick_line) {
        dri->pub.api->draw_thick_line(dr, thickness, x1, y1, x2, y2, colour);
    } else {
        float len = std::sqrt((x2 - x1) * (x2 - x1) + (y2 - y1) * (y2 - y1));
        float tvhatx = (x2 - x1) / len * (thickness / 2.0f - 0.2f);
        float tvhaty = (y2 - y1) / len * (thickness / 2.0f - 0.2f);
        int p[8] = {
            static_cast<int>(x1 - tvhaty), static_cast<int>(y1 + tvhatx),
            static_cast<int>(x2 - tvhaty), static_cast<int>(y2 + tvhatx),
            static_cast<int>(x2 + tvhaty), static_cast<int>(y2 - tvhatx),
            static_cast<int>(x1 + tvhaty), static_cast<int>(y1 - tvhatx),
        };
        dri->pub.api->draw_polygon(dr, p, 4, colour, colour);
    }
}

void draw_polygon(drawing *dr, const int *coords, int npoints,
                  int fillcolour, int outlinecolour) {
    as_internal(dr)->pub.api->draw_polygon(dr, coords, npoints, fillcolour, outlinecolour);
}

void draw_circle(drawing *dr, int cx, int cy, int radius,
                 int fillcolour, int outlinecolour) {
    as_internal(dr)->pub.api->draw_circle(dr, cx, cy, radius, fillcolour, outlinecolour);
}

void draw_update(drawing *dr, int x, int y, int w, int h) {
    auto *dri = as_internal(dr);
    if (dri->pub.api->draw_update)
        dri->pub.api->draw_update(dr, x, y, w, h);
}

void clip(drawing *dr, int x, int y, int w, int h) {
    as_internal(dr)->pub.api->clip(dr, x, y, w, h);
}

void unclip(drawing *dr) {
    as_internal(dr)->pub.api->unclip(dr);
}

void start_draw(drawing *dr) {
    as_internal(dr)->pub.api->start_draw(dr);
}

void end_draw(drawing *dr) {
    as_internal(dr)->pub.api->end_draw(dr);
}

char *text_fallback(drawing *dr, const char *const *strings, int nstrings) {
    auto *dri = as_internal(dr);
    if (dr && dri->pub.api->text_fallback)
        return dri->pub.api->text_fallback(dr, strings, nstrings);

    for (int i = 0; i < nstrings; ++i) {
        const char *p = strings[i];
        while (*p && !(static_cast<unsigned char>(*p) & 0x80))
            ++p;
        if (!*p)
            return dupstr(strings[i]);
    }
    assert(!"Should never get here");
    return nullptr;
}

void status_bar(drawing *dr, const char *text) {
    auto *dri = as_internal(dr);
    if (!dri->pub.api->status_bar)
        return;

    assert(dri->me);
    char *rewritten = midend_rewrite_statusbar(dri->me, text);
    if (!dri->laststatus || *dri->laststatus != rewritten) {
        dri->pub.api->status_bar(dr, rewritten);
        dri->laststatus = rewritten;
    }
    sfree(rewritten);
}

blitter *blitter_new(drawing *dr, int w, int h) {
    return as_internal(dr)->pub.api->blitter_new(dr, w, h);
}

void blitter_free(drawing *dr, blitter *bl) {
    as_internal(dr)->pub.api->blitter_free(dr, bl);
}

void blitter_save(drawing *dr, blitter *bl, int x, int y) {
    as_internal(dr)->pub.api->blitter_save(dr, bl, x, y);
}

void blitter_load(drawing *dr, blitter *bl, int x, int y) {
    as_internal(dr)->pub.api->blitter_load(dr, bl, x, y);
}

void print_begin_doc(drawing *dr, int pages) {
    as_internal(dr)->pub.api->begin_doc(dr, pages);
}

void print_begin_page(drawing *dr, int number) {
    as_internal(dr)->pub.api->begin_page(dr, number);
}

void print_begin_puzzle(drawing *dr, float xm, float xc,
                        float ym, float yc, int pw, int ph, float wmm,
                        float scale) {
    auto *dri = as_internal(dr);
    dri->scale = scale;
    dri->colours.clear();
    dri->pub.api->begin_puzzle(dr, xm, xc, ym, yc, pw, ph, wmm);
}

void print_end_puzzle(drawing *dr) {
    auto *dri = as_internal(dr);
    dri->pub.api->end_puzzle(dr);
    dri->scale = 1.0f;
}

void print_end_page(drawing *dr, int number) {
    as_internal(dr)->pub.api->end_page(dr, number);
}

void print_end_doc(drawing *dr) {
    as_internal(dr)->pub.api->end_doc(dr);
}

void print_get_colour(drawing *dr, int colour, bool printing_in_colour,
                      int *hatch, float *r, float *g, float *b) {
    auto *dri = as_internal(dr);
    assert(colour >= 0 && colour < static_cast<int>(dri->colours.size()));
    const auto &c = dri->colours[static_cast<std::size_t>(colour)];
    if (c.hatch_when == 2 || (c.hatch_when == 1 && !printing_in_colour)) {
        *hatch = c.hatch;
    } else {
        *hatch = -1;
        if (printing_in_colour) {
            *r = c.r;
            *g = c.g;
            *b = c.b;
        } else {
            *r = *g = *b = c.grey;
        }
    }
}

int print_mono_colour(drawing *dr, int grey) {
    float g = static_cast<float>(grey);
    return add_print_colour(dr, g, g, g, g, -1, 0);
}

int print_grey_colour(drawing *dr, float grey) {
    return add_print_colour(dr, grey, grey, grey, grey, -1, 0);
}

int print_hatched_colour(drawing *dr, int hatch) {
    return add_print_colour(dr, 0, 0, 0, 0, hatch, 2);
}

int print_rgb_mono_colour(drawing *dr, float r, float g, float b, int grey) {
    return add_print_colour(dr, r, g, b, static_cast<float>(grey), -1, 0);
}

int print_rgb_grey_colour(drawing *dr, float r, float g, float b, float grey) {
    return add_print_colour(dr, r, g, b, grey, -1, 0);
}

int print_rgb_hatched_colour(drawing *dr, float r, float g, float b, int hatch) {
    return add_print_colour(dr, r, g, b, 0, hatch, 1);
}

void print_line_width(drawing *dr, int width) {
    auto *dri = as_internal(dr);
    dri->pub.api->line_width(dr, std::sqrt(dri->scale) * static_cast<float>(width));
}

void print_line_dotted(drawing *dr, bool dotted) {
    as_internal(dr)->pub.api->line_dotted(dr, dotted);
}

} // extern "C"
