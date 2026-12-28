/*
 * nullfe.cpp: Null front-end stubs for standalone solver and test binaries.
 */

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

#include "puzzles.h"

struct blitter {
    char dummy;
};

namespace puzzles {

struct DrawingState::Impl {};

DrawingState::DrawingState(DrawingBackend *, midend *) {}
DrawingState::~DrawingState() = default;
void DrawingState::draw_text(int, int, int, int, int, int, const char *) {}
void DrawingState::draw_text_outline(int, int, int, int, int, int, int, const char *) {}
void DrawingState::draw_rect(int, int, int, int, int) {}
void DrawingState::draw_rect_outline(int, int, int, int, int) {}
void DrawingState::draw_rect_corners(int, int, int, int) {}
#ifndef STANDALONE_POLYGON
void DrawingState::draw_line(int, int, int, int, int) {}
#endif
void DrawingState::draw_thick_line(float, float, float, float, float, int) {}
void DrawingState::draw_polygon(const int *, int, int, int) {}
void DrawingState::draw_circle(int, int, int, int, int) {}
char *DrawingState::text_fallback(const char *const *strings, int) {
    return dup_cstr(strings[0]);
}
void DrawingState::clip(int, int, int, int) {}
void DrawingState::unclip() {}
void DrawingState::start_draw() {}
void DrawingState::draw_update(int, int, int, int) {}
void DrawingState::end_draw() {}
blitter *DrawingState::blitter_new(int, int) { return new blitter{}; }
void DrawingState::blitter_free(blitter *bl) { delete bl; }
void DrawingState::blitter_save(blitter *, int, int) {}
void DrawingState::blitter_load(blitter *, int, int) {}
int DrawingState::print_mono_colour(int) { return 0; }
int DrawingState::print_grey_colour(float) { return 0; }
int DrawingState::print_hatched_colour(int) { return 0; }
int DrawingState::print_rgb_mono_colour(float, float, float, int) { return 0; }
int DrawingState::print_rgb_grey_colour(float, float, float, float) { return 0; }
int DrawingState::print_rgb_hatched_colour(float, float, float, int) { return 0; }
void DrawingState::print_line_width(int) {}
void DrawingState::print_line_dotted(bool) {}
void DrawingState::status_bar(const char *) {}

void Document::add_puzzle(const game *, game_params *,
                          game_ui *, game_state *, game_state *) {}

} // namespace puzzles

void frontend_default_colour(frontend *, float *) {}
void get_random_seed(void **randseed, int *randseedsize) {
    auto *c = new unsigned char[1]{0};
    *c = 0;
    *randseed = c;
    *randseedsize = 1;
}
void deactivate_timer(frontend *) {}
void activate_timer(frontend *) {}

void fatal(const char *fmt, ...) {
    va_list ap;
    std::fprintf(stderr, "fatal error: ");
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fprintf(stderr, "\n");
    std::exit(1);
}

#ifdef DEBUGGING
void debug_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stdout, fmt, ap);
    va_end(ap);
}
#endif
