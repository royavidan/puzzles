/*
 * ps.cpp: PostScript printing functions.
 */

#include <algorithm>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "puzzles.h"

namespace puzzles {

void PostScriptWriter::printf_out(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(fp_, fmt, ap);
    va_end(ap);
}

void PostScriptWriter::fill(int colour) {
    int hatch = -1;
    float r = 0, g = 0, b = 0;
    dr_->print_get_colour(colour, colour_, &hatch, &r, &g, &b);

    if (hatch < 0) {
        if (colour_)
            printf_out("%g %g %g setrgbcolor fill\n", r, g, b);
        else
            printf_out("%g setgray fill\n", r);
    } else {
        printf_out("gsave clip\nnewpath\n");
        if (hatch == HATCH_VERT || hatch == HATCH_PLUS)
            printf_out("0 %g %d {\n  0 moveto 0 %d rlineto\n} for\n",
                       hatchspace_, gamewidth_, gameheight_);
        if (hatch == HATCH_HORIZ || hatch == HATCH_PLUS)
            printf_out("0 %g %d {\n  0 exch moveto %d 0 rlineto\n} for\n",
                       hatchspace_, gameheight_, gamewidth_);
        if (hatch == HATCH_SLASH || hatch == HATCH_X)
            printf_out("%d %g %d {\n  0 moveto %d dup rlineto\n} for\n",
                       -gameheight_, hatchspace_ * ROOT2,
                       gamewidth_, std::max(gamewidth_, gameheight_));
        if (hatch == HATCH_BACKSLASH || hatch == HATCH_X)
            printf_out("0 %g %d {\n  0 moveto %d neg dup neg rlineto\n} for\n",
                       hatchspace_ * ROOT2, gamewidth_ + gameheight_,
                       std::max(gamewidth_, gameheight_));
        printf_out("0 setgray %g setlinewidth stroke grestore\n", hatchthick_);
    }
}

void PostScriptWriter::setcolour_internal(int colour, const char *suffix) {
    int hatch = -1;
    float r = 0, g = 0, b = 0;
    dr_->print_get_colour(colour, colour_, &hatch, &r, &g, &b);
    assert(hatch < 0);
    if (colour_)
        printf_out("%g %g %g setrgbcolor%s\n", r, g, b, suffix);
    else
        printf_out("%g setgray%s\n", r, suffix);
}

void PostScriptWriter::setcolour(int colour) { setcolour_internal(colour, ""); }
void PostScriptWriter::stroke(int colour) { setcolour_internal(colour, " stroke"); }

void PostScriptWriter::draw_text(int x, int y, int fonttype,
                                 int fontsize, int align, int colour, const char *text) {
    y = ytop_ - y;
    setcolour(colour);
    printf_out("/%s findfont %d scalefont setfont\n",
               fonttype == FONT_FIXED ? "Courier-L1" : "Helvetica-L1", fontsize);
    if (align & ALIGN_VCENTRE) {
        printf_out("newpath 0 0 moveto (X) true charpath flattenpath"
                   " pathbbox\n"
                   "3 -1 roll add 2 div %d exch sub %d exch moveto pop pop\n",
                   y, x);
    } else {
        printf_out("%d %d moveto\n", x, y);
    }
    printf_out("(");
    while (*text) {
        if (*text == '\\' || *text == '(' || *text == ')')
            printf_out("\\");
        printf_out("%c", *text);
        ++text;
    }
    printf_out(") ");
    if (align & (ALIGN_HCENTRE | ALIGN_HRIGHT))
        printf_out("dup stringwidth pop %sneg 0 rmoveto ",
                   (align & ALIGN_HCENTRE) ? "2 div " : "");
    printf_out("show\n");
}

void PostScriptWriter::draw_rect(int x, int y, int w, int h, int colour) {
    y = ytop_ - y;
    printf_out("newpath %g %g moveto %d 0 rlineto 0 %d rlineto"
               " %d 0 rlineto closepath\n", x - 0.5, y + 0.5, w, -h, -w);
    fill(colour);
}

void PostScriptWriter::draw_line(int x1, int y1, int x2, int y2, int colour) {
    printf_out("newpath %d %d moveto %d %d lineto\n",
               x1, ytop_ - y1, x2, ytop_ - y2);
    stroke(colour);
}

void PostScriptWriter::draw_polygon(const int *coords, int npoints,
                                    int fillcolour, int outlinecolour) {
    printf_out("newpath %d %d moveto\n", coords[0], ytop_ - coords[1]);
    for (int i = 1; i < npoints; ++i)
        printf_out("%d %d lineto\n", coords[i * 2], ytop_ - coords[i * 2 + 1]);
    printf_out("closepath\n");
    if (fillcolour >= 0) {
        printf_out("gsave\n");
        fill(fillcolour);
        printf_out("grestore\n");
    }
    stroke(outlinecolour);
}

void PostScriptWriter::draw_circle(int cx, int cy, int radius,
                                   int fillcolour, int outlinecolour) {
    printf_out("newpath %d %d %d 0 360 arc closepath\n", cx, ytop_ - cy, radius);
    if (fillcolour >= 0) {
        printf_out("gsave\n");
        fill(fillcolour);
        printf_out("grestore\n");
    }
    stroke(outlinecolour);
}

void PostScriptWriter::unclip() {
    assert(clipped_);
    printf_out("grestore\n");
    clipped_ = false;
}

void PostScriptWriter::clip(int x, int y, int w, int h) {
    if (clipped_)
        unclip();
    y = ytop_ - y;
    printf_out("gsave\n");
    printf_out("newpath %g %g moveto %d 0 rlineto 0 %d rlineto"
               " %d 0 rlineto closepath\n", x - 0.5, y + 0.5, w, -h, -w);
    printf_out("clip\n");
    clipped_ = true;
}

void PostScriptWriter::line_width(float width) {
    printf_out("%g setlinewidth\n", width);
}

void PostScriptWriter::line_dotted(bool dotted) {
    printf_out(dotted ? "[ currentlinewidth 3 mul ] 0 setdash\n"
                      : "[ ] 0 setdash\n");
}

char *PostScriptWriter::text_fallback(const char *const *strings, int nstrings) {
    for (int i = 0; i < nstrings; ++i) {
        const char *p = strings[i];
        bool ok = true;
        while (*p) {
            if (static_cast<unsigned char>(*p) >= 0x80) {
                ok = false;
                break;
            }
            ++p;
        }
        if (ok)
            return dup_cstr(strings[i]);
    }
    assert(!"Should never reach here");
    return nullptr;
}

void PostScriptWriter::begin_doc(int pages) {
    std::fputs("%!PS-Adobe-3.0\n", fp_);
    std::fputs("%%Creator: Simon Tatham's Portable Puzzle Collection\n", fp_);
    std::fputs("%%DocumentData: Clean7Bit\n", fp_);
    std::fputs("%%LanguageLevel: 1\n", fp_);
    std::fprintf(fp_, "%%%%Pages: %d\n", pages);
    std::fputs("%%DocumentNeededResources:\n", fp_);
    std::fputs("%%+ font Helvetica\n", fp_);
    std::fputs("%%+ font Courier\n", fp_);
    std::fputs("%%EndComments\n", fp_);
    std::fputs("%%BeginSetup\n", fp_);
    std::fputs("%%IncludeResource: font Helvetica\n", fp_);
    std::fputs("%%IncludeResource: font Courier\n", fp_);
    std::fputs("/Helvetica findfont dup length dict begin { 1 index /FID ne {def} {pop pop} ifelse } forall /Encoding ISOLatin1Encoding def currentdict end /Helvetica-L1 exch definefont pop\n", fp_);
    std::fputs("/Courier findfont dup length dict begin { 1 index /FID ne {def} {pop pop} ifelse } forall /Encoding ISOLatin1Encoding def currentdict end /Courier-L1 exch definefont pop\n", fp_);
    std::fputs("%%EndSetup\n", fp_);
}

void PostScriptWriter::begin_page(int number) {
    std::fprintf(fp_, "%%%%Page: %d %d\ngsave save\n%g dup scale\n",
                 number, number, 72.0 / 25.4);
}

void PostScriptWriter::begin_puzzle(float xm, float xc,
                                    float ym, float yc, int pw, int ph, float wmm) {
    std::fprintf(fp_,
                 "gsave\n"
                 "clippath flattenpath pathbbox pop pop translate\n"
                 "clippath flattenpath pathbbox 4 2 roll pop pop\n"
                 "exch %g mul %g add exch %g mul %g add translate\n"
                 "%g dup scale\n"
                 "%g %g translate\n",
                 xm, xc, ym, yc, wmm / pw, -pw / 2.0, -ph / 2.0);
    ytop_ = ph;
    clipped_ = false;
    gamewidth_ = pw;
    gameheight_ = ph;
    hatchthick_ = 0.2f * pw / wmm;
    hatchspace_ = 1.0f * pw / wmm;
}

void PostScriptWriter::end_puzzle() {
    std::fputs("grestore\n", fp_);
}

void PostScriptWriter::end_page(int) {
    std::fputs("restore grestore showpage\n", fp_);
}

void PostScriptWriter::end_doc() {
    std::fputs("%%EOF\n", fp_);
}

PostScriptWriter::PostScriptWriter(FILE *outfile, bool colour)
    : fp_(outfile), colour_(colour), dr_(std::make_unique<DrawingState>(this)) {}

PostScriptWriter::~PostScriptWriter() = default;

} // namespace puzzles
