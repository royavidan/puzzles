/*
 * fuzzpuzz.cpp: Fuzzing frontend to all puzzles.
 */

#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef __AFL_FUZZ_TESTCASE_LEN
# include <unistd.h>
#endif

#include "puzzles/game.hpp"

#ifdef __AFL_FUZZ_INIT
__AFL_FUZZ_INIT();
#endif

#ifdef HAVE_HF_ITER
extern "C" int HF_ITER(unsigned char **, size_t *);
#endif

extern "C" int LLVMFuzzerTestOneInput(unsigned char *data, size_t size);

namespace {

const char *fuzz_one(bool (*readfn)(void *, void *, int), void *rctx,
                     void (*rewindfn)(void *),
                     void (*writefn)(void *, const void *, int),
                     void *wctx) {
    char *gamename = nullptr;
    const char *err = identify_game(&gamename, readfn, rctx);
    if (err != nullptr)
        return err;

    const puzzles::Game *ourgame = nullptr;
    for (int i = 0; i < gamecount; ++i) {
        if (std::strcmp(gamename, gamelist[i]->name()) == 0) {
            ourgame = gamelist[i];
            break;
        }
    }
    sfree(gamename);
    if (!ourgame)
        return "Game not recognised";

    static const drawing_api drapi = {1, nullptr, nullptr, nullptr, nullptr, nullptr,
                                      nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                                      nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                                      nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                                      nullptr, nullptr};
    midend *me = midend_new(nullptr, ourgame, &drapi, nullptr);

    rewindfn(rctx);
    err = midend_deserialise(me, readfn, rctx);
    if (err != nullptr) {
        midend_free(me);
        return err;
    }
    int w = INT_MAX, h = INT_MAX;
    midend_size(me, &w, &h, false, 1);
    midend_redraw(me);
    midend_serialise(me, writefn, wctx);
    midend_free(me);
    return nullptr;
}

#if defined(__AFL_FUZZ_TESTCASE_LEN) || defined(HAVE_HF_ITER) || !defined(OMIT_MAIN)
void savefile_write(void *wctx, const void *buf, int len) {
    std::fwrite(buf, 1, static_cast<std::size_t>(len), static_cast<FILE *>(wctx));
}
#endif

struct MemRead {
    const unsigned char *buf;
    std::size_t pos;
    std::size_t len;
};

bool mem_read(void *wctx, void *buf, int len) {
    auto *ctx = static_cast<MemRead *>(wctx);
    if (ctx->pos + static_cast<std::size_t>(len) > ctx->len)
        return false;
    std::memcpy(buf, ctx->buf + ctx->pos, static_cast<std::size_t>(len));
    ctx->pos += static_cast<std::size_t>(len);
    return true;
}

void mem_rewind(void *wctx) {
    static_cast<MemRead *>(wctx)->pos = 0;
}

void null_write(void *, const void *, int) {}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(unsigned char *data, size_t size) {
    MemRead ctx{data, 0, size};
    fuzz_one(mem_read, &ctx, mem_rewind, null_write, nullptr);
    return 0;
}

#if defined(__AFL_FUZZ_TESTCASE_LEN) || defined(HAVE_HF_ITER)
static const char *fuzz_one_mem(unsigned char *data, size_t size) {
    MemRead ctx{data, 0, size};
    return fuzz_one(mem_read, &ctx, mem_rewind, savefile_write, stdout);
}
#endif

#ifdef OMIT_MAIN
#elif defined(__AFL_FUZZ_TESTCASE_LEN)
int main(int argc, char **argv) {
    int ret = 0;
    if (argc != 1) {
        std::fprintf(stderr, "usage: %s\n", argv[0]);
        return 1;
    }
#ifdef __AFL_HAVE_MANUAL_CONTROL
    __AFL_INIT();
#endif
    while (__AFL_LOOP(10000)) {
        const char *err = fuzz_one_mem(__AFL_FUZZ_TESTCASE_BUF, __AFL_FUZZ_TESTCASE_LEN);
        if (err) {
            std::fprintf(stderr, "%s\n", err);
            ret = 1;
        } else {
            ret = 0;
        }
    }
    return ret;
}
#elif defined(HAVE_HF_ITER)
int main(int argc, char **argv) {
    if (argc != 1) {
        std::fprintf(stderr, "usage: %s\n", argv[0]);
        return 1;
    }
    while (true) {
        unsigned char *testcase_buf = nullptr;
        size_t testcase_len = 0;
        HF_ITER(&testcase_buf, &testcase_len);
        fuzz_one_mem(testcase_buf, testcase_len);
    }
}
#else
static bool savefile_read(void *wctx, void *buf, int len) {
    return std::fread(buf, 1, static_cast<std::size_t>(len), static_cast<FILE *>(wctx)) ==
           static_cast<std::size_t>(len);
}

static void savefile_rewind(void *wctx) {
    std::rewind(static_cast<FILE *>(wctx));
}

int main(int argc, char **argv) {
    if (argc != 1) {
        std::fprintf(stderr, "usage: %s\n", argv[0]);
        return 1;
    }
#ifdef __AFL_HAVE_MANUAL_CONTROL
    __AFL_INIT();
#endif
    const char *err = fuzz_one(savefile_read, stdin, savefile_rewind, savefile_write, stdout);
    if (err) {
        std::fprintf(stderr, "%s\n", err);
        return 1;
    }
    return 0;
}
#endif
