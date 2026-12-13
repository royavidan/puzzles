#include "puzzles/tdq.hpp"
#include "puzzles.h"

struct tdq {
    puzzles::TodoQueue impl;
    explicit tdq(int n) : impl(n) {}
};

extern "C" {

tdq *tdq_new(int n) { return new tdq(n); }
void tdq_free(tdq *q) { delete q; }
void tdq_add(tdq *q, int k) { q->impl.add(k); }
int tdq_remove(tdq *q) { return q->impl.remove(); }
void tdq_fill(tdq *q) { q->impl.fill(); }

} // extern "C"
