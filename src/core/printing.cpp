/*
 * printing.cpp: Cross-platform printing manager. Handles document
 * setup and layout.
 */

#include <algorithm>
#include <cassert>
#include <vector>

#include "puzzles/game.hpp"

struct PuzzleEntry {
    const puzzles::Game *game_ptr = nullptr;
    std::unique_ptr<puzzles::GameParams> par;
    std::unique_ptr<puzzles::GameUI> ui;
    std::unique_ptr<puzzles::GameState> st;
    std::unique_ptr<puzzles::GameState> st2;
};

struct document {
    int pw = 0;
    int ph = 0;
    std::vector<PuzzleEntry> puzzles;
    bool got_solns = false;
    mutable std::vector<float> colwid;
    mutable std::vector<float> rowht;
    float userscale = 1.0f;

    document(int pw_, int ph_, float scale_)
        : pw(pw_), ph(ph_), colwid(pw_, 0.0f), rowht(ph_, 0.0f), userscale(scale_) {}
};

namespace {

void get_puzzle_size(const document *doc, const PuzzleEntry &pz,
                     float &w, float &h, float &scale) {
    float ww = 0.0f, hh = 0.0f;
    auto ui = pz.game_ptr->new_ui(*pz.st);
    pz.game_ptr->print_size(*pz.par, ui.get(), &ww, &hh);

    scale = doc->userscale;
    w = ww * scale;
    h = hh * scale;
}

} // namespace

extern "C" {

document *document_new(int pw, int ph, float userscale) {
    return new document(pw, ph, userscale);
}

void document_free(document *doc) {
    delete doc;
}

void document_add_puzzle(document *doc, const game *g, game_params *par,
                         game_ui *ui, game_state *st, game_state *st2) {
    doc->puzzles.push_back({
        g,
        std::unique_ptr<puzzles::GameParams>(par),
        std::unique_ptr<puzzles::GameUI>(ui),
        std::unique_ptr<puzzles::GameState>(st),
        std::unique_ptr<puzzles::GameState>(st2),
    });
    if (st2)
        doc->got_solns = true;
}

int document_npages(const document *doc) {
    int ppp = doc->pw * doc->ph;
    int npuzzles = static_cast<int>(doc->puzzles.size());
    int pages = (npuzzles + ppp - 1) / ppp;
    int passes = doc->got_solns ? 2 : 1;
    return pages * passes;
}

void document_begin(const document *doc, drawing *dr) {
    print_begin_doc(dr, document_npages(doc));
}

void document_end(const document *, drawing *dr) {
    print_end_doc(dr);
}

void document_print_page(const document *doc, drawing *dr, int page_nr) {
    int ppp = doc->pw * doc->ph;
    int npuzzles = static_cast<int>(doc->puzzles.size());
    int pages = (npuzzles + ppp - 1) / ppp;

    int page = 0, pass = 0;
    if (page_nr < pages) {
        page = page_nr;
        pass = 0;
    } else {
        assert(doc->got_solns);
        page = page_nr - pages;
        pass = 1;
    }
    int pageno = page_nr + 1;
    int offset = page * ppp;
    int n = std::min(ppp, npuzzles - offset);

    print_begin_page(dr, pageno);

    std::fill(doc->colwid.begin(), doc->colwid.end(), 0.0f);
    std::fill(doc->rowht.begin(), doc->rowht.end(), 0.0f);

    for (int i = 0; i < n; ++i) {
        const auto &pz = doc->puzzles[static_cast<std::size_t>(offset + i)];
        int x = i % doc->pw, y = i / doc->pw;
        float w, h, scale;
        get_puzzle_size(doc, pz, w, h, scale);
        doc->colwid[x] = std::max(doc->colwid[x], w);
        doc->rowht[y] = std::max(doc->rowht[y], h);
    }

    float colsum = 0.0f, rowsum = 0.0f;
    for (float w : doc->colwid) colsum += w;
    for (float h : doc->rowht) rowsum += h;

    for (int i = 0; i < n; ++i) {
        const auto &pz = doc->puzzles[static_cast<std::size_t>(offset + i)];
        int x = i % doc->pw, y = i / doc->pw;
        if (pass == 1 && !pz.st2)
            continue;

        float xm = static_cast<float>(x + 1) / static_cast<float>(doc->pw + 1);
        float xc = -xm * colsum;
        float ym = static_cast<float>(y + 1) / static_cast<float>(doc->ph + 1);
        float yc = -ym * rowsum;

        for (int j = 0; j < x; ++j) xc += doc->colwid[j];
        for (int j = 0; j < y; ++j) yc += doc->rowht[j];

        float w, h, scale;
        get_puzzle_size(doc, pz, w, h, scale);
        xc += (doc->colwid[x] - w) / 2.0f;
        yc += (doc->rowht[y] - h) / 2.0f;

        int tilesize = 512;
        int pixw = 0, pixh = 0;
        pz.game_ptr->compute_size(*pz.par, tilesize, pz.ui.get(), pixw, pixh);
        print_begin_puzzle(dr, xm, xc, ym, yc, pixw, pixh, w, scale);
        pz.game_ptr->print(puzzles::Drawing(dr), pass == 0 ? *pz.st : *pz.st2, pz.ui.get(), tilesize);
        print_end_puzzle(dr);
    }

    print_end_page(dr, pageno);
}

void document_print(const document *doc, drawing *dr) {
    int pages = document_npages(doc);
    print_begin_doc(dr, pages);
    for (int page = 0; page < pages; ++page)
        document_print_page(doc, dr, page);
    print_end_doc(dr);
}

} // extern "C"
