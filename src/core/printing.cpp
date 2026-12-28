/*
 * printing.cpp: Cross-platform printing manager. Handles document
 * setup and layout.
 */

#include <algorithm>
#include <cassert>
#include <vector>

#include "puzzles/game.hpp"

namespace puzzles {

struct PuzzleEntry {
    const Game *game_ptr = nullptr;
    std::unique_ptr<GameParams> par;
    std::unique_ptr<GameUI> ui;
    std::unique_ptr<GameState> st;
    std::unique_ptr<GameState> st2;
};

struct Document::Impl {
    int pw = 0;
    int ph = 0;
    std::vector<PuzzleEntry> puzzles;
    bool got_solns = false;
    mutable std::vector<float> colwid;
    mutable std::vector<float> rowht;
    float userscale = 1.0f;

    Impl(int pw_, int ph_, float scale_)
        : pw(pw_), ph(ph_), colwid(pw_, 0.0f), rowht(ph_, 0.0f), userscale(scale_) {}

    void get_puzzle_size(const PuzzleEntry &pz,
                         float &w, float &h, float &scale) const {
        float ww = 0.0f, hh = 0.0f;
        auto ui = pz.game_ptr->new_ui(*pz.st);
        pz.game_ptr->print_size(*pz.par, ui.get(), &ww, &hh);

        scale = userscale;
        w = ww * scale;
        h = hh * scale;
    }
};

Document::Document(int pw, int ph, float userscale)
    : impl_(std::make_unique<Impl>(pw, ph, userscale)) {}

Document::~Document() = default;

void Document::add_puzzle(const game *g, game_params *par,
                          game_ui *ui, game_state *st, game_state *st2) {
    impl_->puzzles.push_back({
        g,
        std::unique_ptr<GameParams>(par),
        std::unique_ptr<GameUI>(ui),
        std::unique_ptr<GameState>(st),
        std::unique_ptr<GameState>(st2),
    });
    if (st2)
        impl_->got_solns = true;
}

int Document::npages() const {
    int ppp = impl_->pw * impl_->ph;
    int npuzzles = static_cast<int>(impl_->puzzles.size());
    int pages = (npuzzles + ppp - 1) / ppp;
    int passes = impl_->got_solns ? 2 : 1;
    return pages * passes;
}

void Document::begin(drawing *dr) const {
    dr->print_begin_doc(npages());
}

void Document::end(drawing *dr) const {
    dr->print_end_doc();
}

void Document::print_page(drawing *dr, int page_nr) const {
    int ppp = impl_->pw * impl_->ph;
    int npuzzles = static_cast<int>(impl_->puzzles.size());
    int pages = (npuzzles + ppp - 1) / ppp;

    int page = 0, pass = 0;
    if (page_nr < pages) {
        page = page_nr;
        pass = 0;
    } else {
        assert(impl_->got_solns);
        page = page_nr - pages;
        pass = 1;
    }
    int pageno = page_nr + 1;
    int offset = page * ppp;
    int n = std::min(ppp, npuzzles - offset);

    dr->print_begin_page(pageno);

    std::fill(impl_->colwid.begin(), impl_->colwid.end(), 0.0f);
    std::fill(impl_->rowht.begin(), impl_->rowht.end(), 0.0f);

    for (int i = 0; i < n; ++i) {
        const auto &pz = impl_->puzzles[static_cast<std::size_t>(offset + i)];
        int x = i % impl_->pw, y = i / impl_->pw;
        float w, h, scale;
        impl_->get_puzzle_size(pz, w, h, scale);
        impl_->colwid[x] = std::max(impl_->colwid[x], w);
        impl_->rowht[y] = std::max(impl_->rowht[y], h);
    }

    float colsum = 0.0f, rowsum = 0.0f;
    for (float w : impl_->colwid) colsum += w;
    for (float h : impl_->rowht) rowsum += h;

    for (int i = 0; i < n; ++i) {
        const auto &pz = impl_->puzzles[static_cast<std::size_t>(offset + i)];
        int x = i % impl_->pw, y = i / impl_->pw;
        if (pass == 1 && !pz.st2)
            continue;

        float xm = static_cast<float>(x + 1) / static_cast<float>(impl_->pw + 1);
        float xc = -xm * colsum;
        float ym = static_cast<float>(y + 1) / static_cast<float>(impl_->ph + 1);
        float yc = -ym * rowsum;

        for (int j = 0; j < x; ++j) xc += impl_->colwid[j];
        for (int j = 0; j < y; ++j) yc += impl_->rowht[j];

        float w, h, scale;
        impl_->get_puzzle_size(pz, w, h, scale);
        xc += (impl_->colwid[x] - w) / 2.0f;
        yc += (impl_->rowht[y] - h) / 2.0f;

        int tilesize = 512;
        int pixw = 0, pixh = 0;
        pz.game_ptr->compute_size(*pz.par, tilesize, pz.ui.get(), pixw, pixh);
        dr->print_begin_puzzle(xm, xc, ym, yc, pixw, pixh, w, scale);
        pz.game_ptr->print(Drawing(dr), pass == 0 ? *pz.st : *pz.st2, pz.ui.get(), tilesize);
        dr->print_end_puzzle();
    }

    dr->print_end_page(pageno);
}

void Document::print(drawing *dr) const {
    int pages = npages();
    dr->print_begin_doc(pages);
    for (int page = 0; page < pages; ++page)
        print_page(dr, page);
    dr->print_end_doc();
}

} // namespace puzzles
