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

namespace puzzles {

struct PrintColour {
    int hatch;
    int hatch_when; // 0=never, 1=only-in-b&w, 2=always
    float r, g, b;
    float grey;
};

struct DrawingState::Impl {
    DrawingBackend *backend = nullptr;
    midend *me = nullptr;
    std::vector<PrintColour> colours;
    float scale = 1.0f;
    std::optional<std::string> laststatus;

    int add_print_colour(float r, float g, float b,
                         float grey, int hatch, int hatch_when) {
        int idx = static_cast<int>(colours.size());
        colours.push_back({hatch, hatch_when, r, g, b, grey});
        return idx;
    }
};

DrawingState::DrawingState(DrawingBackend *backend, midend *me)
    : impl_(std::make_unique<Impl>()) {
    impl_->backend = backend;
    impl_->me = me;
}

DrawingState::~DrawingState() = default;

void DrawingState::draw_text(int x, int y, int fonttype, int fontsize,
                             int align, int colour, const char *text) {
    impl_->backend->draw_text(x, y, fonttype, fontsize, align, colour, text);
}

void DrawingState::draw_text_outline(int x, int y, int fonttype, int fontsize,
                                     int align, int text_colour, int outline_colour,
                                     const char *text) {
    if (outline_colour > -1) {
        draw_text(x - 1, y, fonttype, fontsize, align, outline_colour, text);
        draw_text(x + 1, y, fonttype, fontsize, align, outline_colour, text);
        draw_text(x, y - 1, fonttype, fontsize, align, outline_colour, text);
        draw_text(x, y + 1, fonttype, fontsize, align, outline_colour, text);
    }
    draw_text(x, y, fonttype, fontsize, align, text_colour, text);
}

void DrawingState::draw_rect(int x, int y, int w, int h, int colour) {
    impl_->backend->draw_rect(x, y, w, h, colour);
}

void DrawingState::draw_rect_outline(int x, int y, int w, int h, int colour) {
    int coords[8] = {x, y, x, y + h - 1, x + w - 1, y + h - 1, x + w - 1, y};
    draw_polygon(coords, 4, -1, colour);
}

void DrawingState::draw_rect_corners(int cx, int cy, int r, int col) {
    draw_line(cx - r, cy - r, cx - r, cy - r / 2, col);
    draw_line(cx - r, cy - r, cx - r / 2, cy - r, col);
    draw_line(cx - r, cy + r, cx - r, cy + r / 2, col);
    draw_line(cx - r, cy + r, cx - r / 2, cy + r, col);
    draw_line(cx + r, cy - r, cx + r, cy - r / 2, col);
    draw_line(cx + r, cy - r, cx + r / 2, cy - r, col);
    draw_line(cx + r, cy + r, cx + r, cy + r / 2, col);
    draw_line(cx + r, cy + r, cx + r / 2, cy + r, col);
}

void DrawingState::draw_line(int x1, int y1, int x2, int y2, int colour) {
    impl_->backend->draw_line(x1, y1, x2, y2, colour);
}

void DrawingState::draw_thick_line(float thickness, float x1, float y1,
                                   float x2, float y2, int colour) {
    if (thickness < 1.0f)
        thickness = 1.0f;
    if (!impl_->backend->draw_thick_line(thickness, x1, y1, x2, y2, colour)) {
        float len = std::sqrt((x2 - x1) * (x2 - x1) + (y2 - y1) * (y2 - y1));
        float tvhatx = (x2 - x1) / len * (thickness / 2.0f - 0.2f);
        float tvhaty = (y2 - y1) / len * (thickness / 2.0f - 0.2f);
        int p[8] = {
            static_cast<int>(x1 - tvhaty), static_cast<int>(y1 + tvhatx),
            static_cast<int>(x2 - tvhaty), static_cast<int>(y2 + tvhatx),
            static_cast<int>(x2 + tvhaty), static_cast<int>(y2 - tvhatx),
            static_cast<int>(x1 + tvhaty), static_cast<int>(y1 - tvhatx),
        };
        draw_polygon(p, 4, colour, colour);
    }
}

void DrawingState::draw_polygon(const int *coords, int npoints,
                                int fillcolour, int outlinecolour) {
#ifdef USE_DRAW_POLYGON_FALLBACK
    draw_polygon_fallback(coords, npoints, fillcolour, outlinecolour);
#else
    impl_->backend->draw_polygon(coords, npoints, fillcolour, outlinecolour);
#endif
}

void DrawingState::draw_circle(int cx, int cy, int radius,
                               int fillcolour, int outlinecolour) {
    impl_->backend->draw_circle(cx, cy, radius, fillcolour, outlinecolour);
}

void DrawingState::draw_update(int x, int y, int w, int h) {
    impl_->backend->draw_update(x, y, w, h);
}

void DrawingState::clip(int x, int y, int w, int h) {
    impl_->backend->clip(x, y, w, h);
}

void DrawingState::unclip() {
    impl_->backend->unclip();
}

void DrawingState::start_draw() {
    impl_->backend->start_draw();
}

void DrawingState::end_draw() {
    impl_->backend->end_draw();
}

char *DrawingState::text_fallback(const char *const *strings, int nstrings) {
    if (impl_->backend) {
        if (char *res = impl_->backend->text_fallback(strings, nstrings))
            return res;
    }

    for (int i = 0; i < nstrings; ++i) {
        const char *p = strings[i];
        while (*p && !(static_cast<unsigned char>(*p) & 0x80))
            ++p;
        if (!*p)
            return dup_cstr(strings[i]);
    }
    assert(!"Should never get here");
    return nullptr;
}

void DrawingState::status_bar(const char *text) {
    if (!impl_->backend->has_status_bar())
        return;

    assert(impl_->me);
    char *rewritten = impl_->me->rewrite_statusbar(text);
    if (!impl_->laststatus || *impl_->laststatus != rewritten) {
        impl_->backend->status_bar(rewritten);
        impl_->laststatus = rewritten;
    }
    delete[] rewritten;
}

blitter *DrawingState::blitter_new(int w, int h) {
    return impl_->backend->blitter_new(w, h);
}

void DrawingState::blitter_free(blitter *bl) {
    impl_->backend->blitter_free(bl);
}

void DrawingState::blitter_save(blitter *bl, int x, int y) {
    impl_->backend->blitter_save(bl, x, y);
}

void DrawingState::blitter_load(blitter *bl, int x, int y) {
    impl_->backend->blitter_load(bl, x, y);
}

void DrawingState::print_begin_doc(int pages) {
    impl_->backend->begin_doc(pages);
}

void DrawingState::print_begin_page(int number) {
    impl_->backend->begin_page(number);
}

void DrawingState::print_begin_puzzle(float xm, float xc,
                                      float ym, float yc, int pw, int ph,
                                      float wmm, float scale) {
    impl_->scale = scale;
    impl_->colours.clear();
    impl_->backend->begin_puzzle(xm, xc, ym, yc, pw, ph, wmm);
}

void DrawingState::print_end_puzzle() {
    impl_->backend->end_puzzle();
    impl_->scale = 1.0f;
}

void DrawingState::print_end_page(int number) {
    impl_->backend->end_page(number);
}

void DrawingState::print_end_doc() {
    impl_->backend->end_doc();
}

void DrawingState::print_get_colour(int colour, bool printing_in_colour,
                                    int *hatch, float *r, float *g, float *b) const {
    assert(colour >= 0 && colour < static_cast<int>(impl_->colours.size()));
    const auto &c = impl_->colours[static_cast<std::size_t>(colour)];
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

int DrawingState::print_mono_colour(int grey) {
    float g = static_cast<float>(grey);
    return impl_->add_print_colour(g, g, g, g, -1, 0);
}

int DrawingState::print_grey_colour(float grey) {
    return impl_->add_print_colour(grey, grey, grey, grey, -1, 0);
}

int DrawingState::print_hatched_colour(int hatch) {
    return impl_->add_print_colour(0, 0, 0, 0, hatch, 2);
}

int DrawingState::print_rgb_mono_colour(float r, float g, float b, int grey) {
    return impl_->add_print_colour(r, g, b, static_cast<float>(grey), -1, 0);
}

int DrawingState::print_rgb_grey_colour(float r, float g, float b, float grey) {
    return impl_->add_print_colour(r, g, b, grey, -1, 0);
}

int DrawingState::print_rgb_hatched_colour(float r, float g, float b, int hatch) {
    return impl_->add_print_colour(r, g, b, 0, hatch, 1);
}

void DrawingState::print_line_width(int width) {
    impl_->backend->line_width(std::sqrt(impl_->scale) * static_cast<float>(width));
}

void DrawingState::print_line_dotted(bool dotted) {
    impl_->backend->line_dotted(dotted);
}

} // namespace puzzles
