#ifndef PUZZLES_DRAWING_HPP
#define PUZZLES_DRAWING_HPP

#include "puzzles.h"

#include <span>
#include <string>
#include <string_view>

namespace puzzles {

class Drawing {
public:
    explicit Drawing(DrawingState *dr) noexcept : dr_(dr) {}

    class ClipGuard {
    public:
        ClipGuard(DrawingState *dr, int x, int y, int w, int h) : dr_(dr) {
            dr_->clip(x, y, w, h);
        }
        ~ClipGuard() { dr_->unclip(); }
        ClipGuard(const ClipGuard &) = delete;
        ClipGuard &operator=(const ClipGuard &) = delete;
    private:
        DrawingState *dr_;
    };

    class DrawGuard {
    public:
        explicit DrawGuard(DrawingState *dr) : dr_(dr) { dr_->start_draw(); }
        ~DrawGuard() { dr_->end_draw(); }
        DrawGuard(const DrawGuard &) = delete;
        DrawGuard &operator=(const DrawGuard &) = delete;
    private:
        DrawingState *dr_;
    };

    void text(int x, int y, int fonttype, int fontsize, int align,
              int colour, const char *str) const {
        dr_->draw_text(x, y, fonttype, fontsize, align, colour, str);
    }

    void text(int x, int y, int fonttype, int fontsize, int align,
              int colour, const std::string &str) const {
        dr_->draw_text(x, y, fonttype, fontsize, align, colour, str.c_str());
    }

    void text_outline(int x, int y, int fonttype, int fontsize, int align,
                      int text_colour, int outline_colour, const char *str) const {
        dr_->draw_text_outline(x, y, fonttype, fontsize, align,
                               text_colour, outline_colour, str);
    }

    void rect(int x, int y, int w, int h, int colour) const {
        dr_->draw_rect(x, y, w, h, colour);
    }

    void rect_outline(int x, int y, int w, int h, int colour) const {
        dr_->draw_rect_outline(x, y, w, h, colour);
    }

    void rect_corners(int cx, int cy, int r, int colour) const {
        dr_->draw_rect_corners(cx, cy, r, colour);
    }

    void line(int x1, int y1, int x2, int y2, int colour) const {
        dr_->draw_line(x1, y1, x2, y2, colour);
    }

    void thick_line(float thickness, float x1, float y1, float x2, float y2,
                    int colour) const {
        dr_->draw_thick_line(thickness, x1, y1, x2, y2, colour);
    }

    void polygon(std::span<const int> coords, int fillcolour, int outlinecolour) const {
        dr_->draw_polygon(coords.data(), static_cast<int>(coords.size() / 2),
                          fillcolour, outlinecolour);
    }

    void circle(int cx, int cy, int radius, int fillcolour, int outlinecolour) const {
        dr_->draw_circle(cx, cy, radius, fillcolour, outlinecolour);
    }

    void update(int x, int y, int w, int h) const {
        dr_->draw_update(x, y, w, h);
    }

    void status_bar(const char *str) const { dr_->status_bar(str); }
    void status_bar(const std::string &str) const { dr_->status_bar(str.c_str()); }

    std::string text_fallback(std::span<const char *const> candidates) const {
        char *raw = dr_->text_fallback(candidates.data(), static_cast<int>(candidates.size()));
        std::string out(raw ? raw : "");
        delete[] raw;
        return out;
    }

    blitter *blitter_new(int w, int h) const { return dr_->blitter_new(w, h); }
    void blitter_free(blitter *bl) const { dr_->blitter_free(bl); }
    void blitter_save(blitter *bl, int x, int y) const { dr_->blitter_save(bl, x, y); }
    void blitter_load(blitter *bl, int x, int y) const { dr_->blitter_load(bl, x, y); }

    int print_mono_colour(int grey) const { return dr_->print_mono_colour(grey); }
    int print_grey_colour(float grey) const { return dr_->print_grey_colour(grey); }
    int print_hatched_colour(int hatch) const { return dr_->print_hatched_colour(hatch); }
    int print_rgb_mono_colour(float r, float g, float b, int mono) const {
        return dr_->print_rgb_mono_colour(r, g, b, mono);
    }
    int print_rgb_grey_colour(float r, float g, float b, float grey) const {
        return dr_->print_rgb_grey_colour(r, g, b, grey);
    }
    int print_rgb_hatched_colour(float r, float g, float b, int hatch) const {
        return dr_->print_rgb_hatched_colour(r, g, b, hatch);
    }
    void print_line_width(int width) const { dr_->print_line_width(width); }
    void print_line_dotted(bool dotted) const { dr_->print_line_dotted(dotted); }

    [[nodiscard]] ClipGuard scoped_clip(int x, int y, int w, int h) const {
        return ClipGuard(dr_, x, y, w, h);
    }

    [[nodiscard]] DrawGuard scoped_draw() const {
        return DrawGuard(dr_);
    }

    DrawingState *raw() const noexcept { return dr_; }

private:
    DrawingState *dr_;
};

} // namespace puzzles

#endif // PUZZLES_DRAWING_HPP
