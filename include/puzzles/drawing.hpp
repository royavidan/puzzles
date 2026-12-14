#ifndef PUZZLES_DRAWING_HPP
#define PUZZLES_DRAWING_HPP

#include "puzzles.h"

#include <span>
#include <string>
#include <string_view>

namespace puzzles {

class Drawing {
public:
    explicit Drawing(::drawing *dr) noexcept : dr_(dr) {}

    class ClipGuard {
    public:
        ClipGuard(::drawing *dr, int x, int y, int w, int h) : dr_(dr) {
            ::clip(dr_, x, y, w, h);
        }
        ~ClipGuard() { ::unclip(dr_); }
        ClipGuard(const ClipGuard &) = delete;
        ClipGuard &operator=(const ClipGuard &) = delete;
    private:
        ::drawing *dr_;
    };

    class DrawGuard {
    public:
        explicit DrawGuard(::drawing *dr) : dr_(dr) { ::start_draw(dr_); }
        ~DrawGuard() { ::end_draw(dr_); }
        DrawGuard(const DrawGuard &) = delete;
        DrawGuard &operator=(const DrawGuard &) = delete;
    private:
        ::drawing *dr_;
    };

    void text(int x, int y, int fonttype, int fontsize, int align,
              int colour, const char *str) const {
        ::draw_text(dr_, x, y, fonttype, fontsize, align, colour, str);
    }

    void text(int x, int y, int fonttype, int fontsize, int align,
              int colour, const std::string &str) const {
        ::draw_text(dr_, x, y, fonttype, fontsize, align, colour, str.c_str());
    }

    void rect(int x, int y, int w, int h, int colour) const {
        ::draw_rect(dr_, x, y, w, h, colour);
    }

    void rect_outline(int x, int y, int w, int h, int colour) const {
        ::draw_rect_outline(dr_, x, y, w, h, colour);
    }

    void rect_corners(int cx, int cy, int r, int colour) const {
        ::draw_rect_corners(dr_, cx, cy, r, colour);
    }

    void line(int x1, int y1, int x2, int y2, int colour) const {
        ::draw_line(dr_, x1, y1, x2, y2, colour);
    }

    void thick_line(float thickness, float x1, float y1, float x2, float y2,
                    int colour) const {
        ::draw_thick_line(dr_, thickness, x1, y1, x2, y2, colour);
    }

    void polygon(std::span<const int> coords, int fillcolour, int outlinecolour) const {
        ::draw_polygon(dr_, coords.data(), static_cast<int>(coords.size() / 2),
                       fillcolour, outlinecolour);
    }

    void circle(int cx, int cy, int radius, int fillcolour, int outlinecolour) const {
        ::draw_circle(dr_, cx, cy, radius, fillcolour, outlinecolour);
    }

    void update(int x, int y, int w, int h) const {
        ::draw_update(dr_, x, y, w, h);
    }

    void status_bar(const char *str) const { ::status_bar(dr_, str); }
    void status_bar(const std::string &str) const { ::status_bar(dr_, str.c_str()); }

    [[nodiscard]] ClipGuard scoped_clip(int x, int y, int w, int h) const {
        return ClipGuard(dr_, x, y, w, h);
    }

    [[nodiscard]] DrawGuard scoped_draw() const {
        return DrawGuard(dr_);
    }

    ::drawing *raw() const noexcept { return dr_; }

private:
    ::drawing *dr_;
};

} // namespace puzzles

#endif // PUZZLES_DRAWING_HPP
