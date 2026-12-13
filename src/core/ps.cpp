/*
 * ps.cpp: PostScript printing functions.
 */

#include <algorithm>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "puzzles.h"

struct psdata {
    FILE *fp = nullptr;
    bool colour = false;
    int ytop = 0;
    bool clipped = false;
    float hatchthick = 0.0f;
    float hatchspace = 0.0f;
    int gamewidth = 0;
    int gameheight = 0;
    drawing *dr = nullptr;
};

namespace {

void ps_printf(psdata *ps, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(ps->fp, fmt, ap);
    va_end(ap);
}

void ps_fill(psdata *ps, int colour) {
    int hatch = -1;
    float r = 0, g = 0, b = 0;
    print_get_colour(ps->dr, colour, ps->colour, &hatch, &r, &g, &b);

    if (hatch < 0) {
        if (ps->colour)
            ps_printf(ps, "%g %g %g setrgbcolor fill\n", r, g, b);
        else
            ps_printf(ps, "%g setgray fill\n", r);
    } else {
        ps_printf(ps, "gsave clip\nnewpath\n");
        if (hatch == HATCH_VERT || hatch == HATCH_PLUS)
            ps_printf(ps, "0 %g %d {\n  0 moveto 0 %d rlineto\n} for\n",
                      ps->hatchspace, ps->gamewidth, ps->gameheight);
        if (hatch == HATCH_HORIZ || hatch == HATCH_PLUS)
            ps_printf(ps, "0 %g %d {\n  0 exch moveto %d 0 rlineto\n} for\n",
                      ps->hatchspace, ps->gameheight, ps->gamewidth);
        if (hatch == HATCH_SLASH || hatch == HATCH_X)
            ps_printf(ps, "%d %g %d {\n  0 moveto %d dup rlineto\n} for\n",
                      -ps->gameheight, ps->hatchspace * ROOT2,
                      ps->gamewidth, std::max(ps->gamewidth, ps->gameheight));
        if (hatch == HATCH_BACKSLASH || hatch == HATCH_X)
            ps_printf(ps, "0 %g %d {\n  0 moveto %d neg dup neg rlineto\n} for\n",
                      ps->hatchspace * ROOT2, ps->gamewidth + ps->gameheight,
                      std::max(ps->gamewidth, ps->gameheight));
        ps_printf(ps, "0 setgray %g setlinewidth stroke grestore\n", ps->hatchthick);
    }
}

void ps_setcolour_internal(psdata *ps, int colour, const char *suffix) {
    int hatch = -1;
    float r = 0, g = 0, b = 0;
    print_get_colour(ps->dr, colour, ps->colour, &hatch, &r, &g, &b);
    assert(hatch < 0);
    if (ps->colour)
        ps_printf(ps, "%g %g %g setrgbcolor%s\n", r, g, b, suffix);
    else
        ps_printf(ps, "%g setgray%s\n", r, suffix);
}

void ps_setcolour(psdata *ps, int colour) { ps_setcolour_internal(ps, colour, ""); }
void ps_stroke(psdata *ps, int colour) { ps_setcolour_internal(ps, colour, " stroke"); }

void ps_draw_text(drawing *dr, int x, int y, int fonttype,
                  int fontsize, int align, int colour, const char *text) {
    auto *ps = GET_HANDLE_AS_TYPE(dr, psdata);
    y = ps->ytop - y;
    ps_setcolour(ps, colour);
    ps_printf(ps, "/%s findfont %d scalefont setfont\n",
              fonttype == FONT_FIXED ? "Courier-L1" : "Helvetica-L1", fontsize);
    if (align & ALIGN_VCENTRE) {
        ps_printf(ps, "newpath 0 0 moveto (X) true charpath flattenpath"
                      " pathbbox\n"
                      "3 -1 roll add 2 div %d exch sub %d exch moveto pop pop\n",
                  y, x);
    } else {
        ps_printf(ps, "%d %d moveto\n", x, y);
    }
    ps_printf(ps, "(");
    while (*text) {
        if (*text == '\\' || *text == '(' || *text == ')')
            ps_printf(ps, "\\");
        ps_printf(ps, "%c", *text);
        ++text;
    }
    ps_printf(ps, ") ");
    if (align & (ALIGN_HCENTRE | ALIGN_HRIGHT))
        ps_printf(ps, "dup stringwidth pop %sneg 0 rmoveto show\n",
                  (align & ALIGN_HCENTRE) ? "2 div " : "");
    else
        ps_printf(ps, "show\n");
}

void ps_draw_rect(drawing *dr, int x, int y, int w, int h, int colour) {
    auto *ps = GET_HANDLE_AS_TYPE(dr, psdata);
    y = ps->ytop - y;
    ps_printf(ps, "newpath %g %g moveto %d 0 rlineto 0 %d rlineto"
                  " %d 0 rlineto closepath\n", x - 0.5, y + 0.5, w, -h, -w);
    ps_fill(ps, colour);
}

void ps_draw_line(drawing *dr, int x1, int y1, int x2, int y2, int colour) {
    auto *ps = GET_HANDLE_AS_TYPE(dr, psdata);
    ps_printf(ps, "newpath %d %d moveto %d %d lineto\n",
              x1, ps->ytop - y1, x2, ps->ytop - y2);
    ps_stroke(ps, colour);
}

void ps_draw_polygon(drawing *dr, const int *coords, int npoints,
                     int fillcolour, int outlinecolour) {
    auto *ps = GET_HANDLE_AS_TYPE(dr, psdata);
    ps_printf(ps, "newpath %d %d moveto\n", coords[0], ps->ytop - coords[1]);
    for (int i = 1; i < npoints; ++i)
        ps_printf(ps, "%d %d lineto\n", coords[i * 2], ps->ytop - coords[i * 2 + 1]);
    ps_printf(ps, "closepath\n");
    if (fillcolour >= 0) {
        ps_printf(ps, "gsave\n");
        ps_fill(ps, fillcolour);
        ps_printf(ps, "grestore\n");
    }
    ps_stroke(ps, outlinecolour);
}

void ps_draw_circle(drawing *dr, int cx, int cy, int radius,
                    int fillcolour, int outlinecolour) {
    auto *ps = GET_HANDLE_AS_TYPE(dr, psdata);
    ps_printf(ps, "newpath %d %d %d 0 360 arc closepath\n", cx, ps->ytop - cy, radius);
    if (fillcolour >= 0) {
        ps_printf(ps, "gsave\n");
        ps_fill(ps, fillcolour);
        ps_printf(ps, "grestore\n");
    }
    ps_stroke(ps, outlinecolour);
}

void ps_unclip(drawing *dr) {
    auto *ps = GET_HANDLE_AS_TYPE(dr, psdata);
    assert(ps->clipped);
    ps_printf(ps, "grestore\n");
    ps->clipped = false;
}

void ps_clip(drawing *dr, int x, int y, int w, int h) {
    auto *ps = GET_HANDLE_AS_TYPE(dr, psdata);
    if (ps->clipped)
        ps_unclip(dr);
    y = ps->ytop - y;
    ps_printf(ps, "gsave\n");
    ps_printf(ps, "newpath %g %g moveto %d 0 rlineto 0 %d rlineto"
                  " %d 0 rlineto closepath\nclip\n", x - 0.5, y + 0.5, w, -h, -w);
    ps->clipped = true;
}

void ps_line_width(drawing *dr, float width) {
    ps_printf(GET_HANDLE_AS_TYPE(dr, psdata), "%g setlinewidth\n", width);
}

void ps_line_dotted(drawing *dr, bool dotted) {
    ps_printf(GET_HANDLE_AS_TYPE(dr, psdata),
              dotted ? "[ currentlinewidth 3 mul ] 0 setdash\n"
                     : "[ ] 0 setdash\n");
}

char *ps_text_fallback(drawing *, const char *const *strings, int nstrings) {
    std::size_t maxlen = 0;
    for (int i = 0; i < nstrings; ++i)
        maxlen = std::max(maxlen, std::strlen(strings[i]));

    char *ret = snewn(maxlen + 1, char);
    for (int i = 0; i < nstrings; ++i) {
        const char *p = strings[i];
        char *q = ret;
        while (*p) {
            int c = static_cast<unsigned char>(*p++);
            if (c < 0x80) {
                *q++ = static_cast<char>(c);
            } else if ((c == 0xC2 || c == 0xC3) && (*p & 0xC0) == 0x80) {
                *q++ = static_cast<char>((c << 6) | (*p++ & 0x3F));
            } else {
                break;
            }
        }
        if (!*p) {
            *q = '\0';
            return ret;
        }
    }
    sfree(ret);
    assert(!"Should never reach here");
    return nullptr;
}

void ps_begin_doc(drawing *dr, int pages) {
    auto *ps = GET_HANDLE_AS_TYPE(dr, psdata);
    std::fputs("%!PS-Adobe-3.0\n", ps->fp);
    std::fputs("%%Creator: Simon Tatham's Portable Puzzle Collection\n", ps->fp);
    std::fputs("%%DocumentData: Clean7Bit\n", ps->fp);
    std::fputs("%%LanguageLevel: 1\n", ps->fp);
    std::fprintf(ps->fp, "%%%%Pages: %d\n", pages);
    std::fputs("%%DocumentNeededResources:\n%%+ font Helvetica\n%%+ font Courier\n%%EndComments\n", ps->fp);
    std::fputs("%%BeginSetup\n%%IncludeResource: font Helvetica\n%%IncludeResource: font Courier\n%%EndSetup\n", ps->fp);
    std::fputs("%%BeginProlog\n", ps->fp);
    std::fputs("/Helvetica findfont dup maxlength dict dup begin exch "
               "{1 index /FID ne {def} {pop pop} ifelse} forall "
               "/Encoding ISOLatin1Encoding def /FontName /Helvetica-L1 def "
               "FontName end exch definefont\n", ps->fp);
    std::fputs("/Courier findfont dup maxlength dict dup begin exch "
               "{1 index /FID ne {def} {pop pop} ifelse} forall "
               "/Encoding ISOLatin1Encoding def /FontName /Courier-L1 def "
               "FontName end exch definefont\n", ps->fp);
    std::fputs("%%EndProlog\n", ps->fp);
}

void ps_begin_page(drawing *dr, int number) {
    auto *ps = GET_HANDLE_AS_TYPE(dr, psdata);
    std::fprintf(ps->fp, "%%%%Page: %d %d\ngsave save\n%g dup scale\n",
                 number, number, 72.0 / 25.4);
}

void ps_begin_puzzle(drawing *dr, float xm, float xc,
                     float ym, float yc, int pw, int ph, float wmm) {
    auto *ps = GET_HANDLE_AS_TYPE(dr, psdata);
    std::fprintf(ps->fp,
                 "gsave\n"
                 "clippath flattenpath pathbbox pop pop translate\n"
                 "clippath flattenpath pathbbox 4 2 roll pop pop\n"
                 "exch %g mul %g add exch dup %g mul %g add sub translate\n"
                 "%g dup scale\n"
                 "0 -%d translate\n",
                 xm, xc, ym, yc, wmm / pw, ph);
    ps->ytop = ph;
    ps->clipped = false;
    ps->gamewidth = pw;
    ps->gameheight = ph;
    ps->hatchthick = 0.2f * pw / wmm;
    ps->hatchspace = 1.0f * pw / wmm;
}

void ps_end_puzzle(drawing *dr) {
    std::fputs("grestore\n", GET_HANDLE_AS_TYPE(dr, psdata)->fp);
}

void ps_end_page(drawing *dr, int) {
    std::fputs("restore grestore showpage\n", GET_HANDLE_AS_TYPE(dr, psdata)->fp);
}

void ps_end_doc(drawing *dr) {
    std::fputs("%%EOF\n", GET_HANDLE_AS_TYPE(dr, psdata)->fp);
}

const drawing_api ps_drawing = {
    1,
    ps_draw_text,
    ps_draw_rect,
    ps_draw_line,
    ps_draw_polygon,
    ps_draw_circle,
    nullptr,
    ps_clip,
    ps_unclip,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    ps_begin_doc,
    ps_begin_page,
    ps_begin_puzzle,
    ps_end_puzzle,
    ps_end_page,
    ps_end_doc,
    ps_line_width,
    ps_line_dotted,
    ps_text_fallback,
    nullptr,
};

} // namespace

extern "C" {

psdata *ps_init(FILE *outfile, bool colour) {
    auto *ps = new psdata{};
    ps->fp = outfile;
    ps->colour = colour;
    ps->dr = drawing_new(&ps_drawing, nullptr, ps);
    return ps;
}

void ps_free(psdata *ps) {
    drawing_free(ps->dr);
    delete ps;
}

drawing *ps_drawing_api(psdata *ps) {
    return ps->dr;
}

} // extern "C"
