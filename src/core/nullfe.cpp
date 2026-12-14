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

extern "C" {

void frontend_default_colour(frontend *, float *) {}
void get_random_seed(void **randseed, int *randseedsize) {
    char *c = snewn(1, char);
    *c = 0;
    *randseed = c;
    *randseedsize = 1;
}
void deactivate_timer(frontend *) {}
void activate_timer(frontend *) {}
drawing *drawing_new(const drawing_api *, midend *, void *) { return new drawing{}; }
void drawing_free(drawing *dr) { delete dr; }
void draw_text(drawing *, int, int, int, int, int, int, const char *) {}
void draw_rect(drawing *, int, int, int, int, int) {}
#ifndef STANDALONE_POLYGON
void draw_line(drawing *, int, int, int, int, int) {}
#endif
void draw_thick_line(drawing *, float, float, float, float, float, int) {}
void draw_polygon(drawing *, const int *, int, int, int) {}
void draw_circle(drawing *, int, int, int, int, int) {}
char *text_fallback(drawing *, const char *const *strings, int) {
    return dupstr(strings[0]);
}
void clip(drawing *, int, int, int, int) {}
void unclip(drawing *) {}
void start_draw(drawing *) {}
void draw_update(drawing *, int, int, int, int) {}
void end_draw(drawing *) {}
blitter *blitter_new(drawing *, int, int) { return new blitter{}; }
void blitter_free(drawing *, blitter *bl) { delete bl; }
void blitter_save(drawing *, blitter *, int, int) {}
void blitter_load(drawing *, blitter *, int, int) {}
int print_mono_colour(drawing *, int) { return 0; }
int print_grey_colour(drawing *, float) { return 0; }
int print_hatched_colour(drawing *, int) { return 0; }
int print_rgb_mono_colour(drawing *, float, float, float, int) { return 0; }
int print_rgb_grey_colour(drawing *, float, float, float, float) { return 0; }
int print_rgb_hatched_colour(drawing *, float, float, float, int) { return 0; }
void print_line_width(drawing *, int) {}
void print_line_dotted(drawing *, bool) {}
void status_bar(drawing *, const char *) {}
void document_add_puzzle(document *, const game *, game_params *,
                         game_ui *, game_state *, game_state *) {}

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

} // extern "C"
