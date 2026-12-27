/*
 * android.cpp: Modern C++20 JNI frontend for Simon Tatham's Portable
 * Puzzle Collection on Android.
 *
 * Implements puzzles::DrawingBackend and exposes a single COMBINED
 * shared library (`libpuzzles.so`) consumed by com.sgtpuzzles.app.NativeBridge.
 */

#include "android.hpp"

#include <algorithm>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#ifdef __ANDROID__
#include <android/log.h>
#define LOG_TAG "PuzzlesNative"
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#else
#define LOGE(...) do { std::fprintf(stderr, __VA_ARGS__); std::fputc('\n', stderr); } while (0)
#endif

namespace {

std::string jstring_to_std(JNIEnv *e, jstring js) {
    if (!js) return {};
    const char *chars = e->GetStringUTFChars(js, nullptr);
    if (!chars) return {};
    std::string out(chars);
    e->ReleaseStringUTFChars(js, chars);
    return out;
}

std::string extract_choice_name(const char *choicenames, int selected) {
    if (!choicenames || !*choicenames || selected < 0)
        return {};
    char sep = *choicenames++;
    int idx = 0;
    while (*choicenames) {
        const char *end = std::strchr(choicenames, sep);
        if (idx == selected) {
            return end ? std::string(choicenames, static_cast<std::size_t>(end - choicenames))
                       : std::string(choicenames);
        }
        if (!end) break;
        choicenames = end + 1;
        ++idx;
    }
    return {};
}

std::string short_field_name(const char *name) {
    if (!name) return {};
    std::string s(name);
    if (auto pos = s.find(" ("); pos != std::string::npos)
        s.erase(pos);
    return s;
}

std::string format_custom_params(const game *g, const game_params &cur,
                                 const std::string &fallback) {
    if (!g || !g->can_configure())
        return fallback;
    auto fields = g->configure(cur);
    if (fields.empty())
        return fallback;

    auto def_params = g->default_params();
    auto def_fields = def_params ? g->configure(*def_params)
                                 : std::vector<puzzles::ConfigField>{};
    bool has_def = (def_fields.size() == fields.size());

    auto starts_with = [](const char *s, const char *prefix) {
        return s && std::strncmp(s, prefix, std::strlen(prefix)) == 0;
    };

    std::vector<std::string> parts;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        const auto &f = fields[i];
        if (f.type == puzzles::ConfigField::Type::String) {
            if (i + 1 < fields.size() &&
                fields[i + 1].type == puzzles::ConfigField::Type::String &&
                ((starts_with(f.name, "Width") &&
                  starts_with(fields[i + 1].name, "Height")) ||
                 (starts_with(f.name, "Columns") &&
                  starts_with(fields[i + 1].name, "Rows")))) {
                parts.push_back(f.sval + "x" + fields[i + 1].sval);
                ++i;
                continue;
            }
            if (f.sval.empty())
                continue;
            if (has_def && def_fields[i].sval == f.sval && f.sval == "0")
                continue;
            std::string label = short_field_name(f.name);
            parts.push_back(label.empty() ? f.sval : (label + ": " + f.sval));
        } else if (f.type == puzzles::ConfigField::Type::Choices) {
            std::string choice = extract_choice_name(f.choicenames, f.selected);
            if (choice.empty())
                continue;
            if (has_def && def_fields[i].selected == f.selected &&
                choice == "None")
                continue;
            parts.push_back(std::move(choice));
        } else if (f.type == puzzles::ConfigField::Type::Boolean) {
            if (has_def && def_fields[i].bval == f.bval)
                continue;
            std::string label = short_field_name(f.name);
            if (!label.empty())
                parts.push_back(f.bval ? label : ("No " + label));
        }
    }

    if (parts.empty())
        return fallback;

    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out += ' ';
        out += parts[i];
    }
    return out;
}

void collect_preset_titles(const puzzles::PresetMenu *menu,
                           std::vector<std::string> &titles) {
    if (!menu) return;
    for (const auto &entry : menu->entries) {
        if (entry.params) {
            if (entry.id >= 0) {
                auto idx = static_cast<std::size_t>(entry.id);
                if (titles.size() <= idx)
                    titles.resize(idx + 1);
                titles[idx] = entry.title;
            }
        } else if (entry.submenu) {
            collect_preset_titles(entry.submenu.get(), titles);
        }
    }
}

void flatten_preset_menu(const puzzles::PresetMenu *menu, int depth,
                         std::vector<std::string> &out) {
    if (!menu) return;
    for (const auto &entry : menu->entries) {
        if (entry.params) {
            out.push_back("P\t" + std::to_string(entry.id) + "\t" +
                          std::to_string(depth) + "\t" + entry.title);
        } else if (entry.submenu) {
            out.push_back("S\t" + std::to_string(depth) + "\t" + entry.title);
            flatten_preset_menu(entry.submenu.get(), depth + 1, out);
        }
    }
}

struct BufReadCtx {
    const char *data;
    std::size_t len;
    std::size_t pos;
};

bool buf_read(void *ctx, void *buf, int len) {
    auto *r = static_cast<BufReadCtx *>(ctx);
    if (len < 0 || r->pos + static_cast<std::size_t>(len) > r->len)
        return false;
    std::memcpy(buf, r->data + r->pos, static_cast<std::size_t>(len));
    r->pos += static_cast<std::size_t>(len);
    return true;
}

void string_write(void *ctx, const void *buf, int len) {
    auto *s = static_cast<std::string *>(ctx);
    s->append(static_cast<const char *>(buf), static_cast<std::size_t>(len));
}

frontend *from_handle(jlong handle) {
    return reinterpret_cast<frontend *>(static_cast<std::intptr_t>(handle));
}

jobjectArray to_jstring_array(JNIEnv *e, const std::vector<std::string> &items) {
    jclass str_cls = e->FindClass("java/lang/String");
    jobjectArray arr = e->NewObjectArray(static_cast<jsize>(items.size()), str_cls, nullptr);
    for (std::size_t i = 0; i < items.size(); ++i) {
        jstring s = e->NewStringUTF(items[i].c_str());
        e->SetObjectArrayElement(arr, static_cast<jsize>(i), s);
        e->DeleteLocalRef(s);
    }
    e->DeleteLocalRef(str_cls);
    return arr;
}

} // namespace

/* ----------------------------------------------------------------------
 * Platform hooks required by core/midend.cpp
 */

void fatal(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    LOGE("FATAL: %s", buf);
    std::abort();
}

void frontend_default_colour(frontend *, float *output) {
    output[0] = output[1] = output[2] = 0.9f;
}

void get_random_seed(void **randseed, int *randseedsize) {
    auto *seed = new std::uint64_t[2];
    std::random_device rd;
    seed[0] = (static_cast<std::uint64_t>(rd()) << 32) ^ rd();
    seed[1] = static_cast<std::uint64_t>(std::time(nullptr)) ^
              (static_cast<std::uint64_t>(rd()) << 16);
    *randseed = seed;
    *randseedsize = static_cast<int>(sizeof(std::uint64_t) * 2);
}

void activate_timer(frontend *fe) {
    if (!fe) return;
    if (JNIEnv *e = fe->env())
        e->CallVoidMethod(fe->bridge, fe->mid_set_timer_active, JNI_TRUE);
}

void deactivate_timer(frontend *fe) {
    if (!fe) return;
    if (JNIEnv *e = fe->env())
        e->CallVoidMethod(fe->bridge, fe->mid_set_timer_active, JNI_FALSE);
}

/* ----------------------------------------------------------------------
 * frontend methods & DrawingBackend overrides
 */

JNIEnv *frontend::env() const noexcept {
    if (!jvm) return nullptr;
    JNIEnv *e = nullptr;
    if (jvm->GetEnv(reinterpret_cast<void **>(&e), JNI_VERSION_1_6) != JNI_OK)
        return nullptr;
    return e;
}

void frontend::cache_methods(JNIEnv *e, jclass cls) {
    mid_draw_rect        = e->GetMethodID(cls, "drawRect", "(IIIII)V");
    mid_draw_line        = e->GetMethodID(cls, "drawLine", "(IIIII)V");
    mid_draw_thick_line  = e->GetMethodID(cls, "drawThickLine", "(FFFFFI)V");
    mid_draw_poly        = e->GetMethodID(cls, "drawPoly", "([III)V");
    mid_draw_circle      = e->GetMethodID(cls, "drawCircle", "(IIIII)V");
    mid_draw_text        = e->GetMethodID(cls, "drawText", "(IIIIIILjava/lang/String;)V");
    mid_clip             = e->GetMethodID(cls, "clip", "(IIII)V");
    mid_unclip           = e->GetMethodID(cls, "unclip", "()V");
    mid_start_draw       = e->GetMethodID(cls, "startDraw", "()V");
    mid_end_draw         = e->GetMethodID(cls, "endDraw", "()V");
    mid_draw_update      = e->GetMethodID(cls, "drawUpdate", "(IIII)V");
    mid_blitter_new      = e->GetMethodID(cls, "blitterNew", "(III)V");
    mid_blitter_free     = e->GetMethodID(cls, "blitterFree", "(I)V");
    mid_blitter_save     = e->GetMethodID(cls, "blitterSave", "(III)V");
    mid_blitter_load     = e->GetMethodID(cls, "blitterLoad", "(III)V");
    mid_set_status_bar   = e->GetMethodID(cls, "setStatusBar", "(Ljava/lang/String;)V");
    mid_set_palette      = e->GetMethodID(cls, "setPalette", "([I)V");
    mid_set_timer_active = e->GetMethodID(cls, "setTimerActive", "(Z)V");
    mid_on_recent_type   = e->GetMethodID(cls, "onRecentType",
                                          "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V");
    mid_on_state_changed = e->GetMethodID(cls, "onStateChanged", "(ZZI)V");
}

void frontend::upload_palette(JNIEnv *e) {
    if (!me || !e) return;
    int ncolours = 0;
    float *cols = me->colours(&ncolours);
    std::vector<jint> argb(static_cast<std::size_t>(ncolours));
    for (int i = 0; i < ncolours; ++i) {
        int r = std::clamp(static_cast<int>(0.5f + 255.0f * cols[i * 3 + 0]), 0, 255);
        int g = std::clamp(static_cast<int>(0.5f + 255.0f * cols[i * 3 + 1]), 0, 255);
        int b = std::clamp(static_cast<int>(0.5f + 255.0f * cols[i * 3 + 2]), 0, 255);
        argb[static_cast<std::size_t>(i)] =
            static_cast<jint>((0xFFu << 24) | (static_cast<unsigned>(r) << 16) |
                              (static_cast<unsigned>(g) << 8) | static_cast<unsigned>(b));
    }
    delete[] cols;

    jintArray jarr = e->NewIntArray(ncolours);
    e->SetIntArrayRegion(jarr, 0, ncolours, argb.data());
    e->CallVoidMethod(bridge, mid_set_palette, jarr);
    e->DeleteLocalRef(jarr);
}

void frontend::index_presets() {
    preset_titles.clear();
    if (!me) return;
    int id_limit = 0;
    auto *menu = me->get_presets(&id_limit);
    collect_preset_titles(menu, preset_titles);
}

void frontend::record_current_type(JNIEnv *e) {
    if (!me || !ourgame || !e) return;
    std::unique_ptr<game_params> cur(me->get_params());
    std::string encoded = ourgame->encode_params(*cur, true);
    int preset = me->which_preset();
    std::string label =
        (preset >= 0 && preset < static_cast<int>(preset_titles.size()) &&
         !preset_titles[static_cast<std::size_t>(preset)].empty())
            ? preset_titles[static_cast<std::size_t>(preset)]
            : format_custom_params(ourgame, *cur, encoded);

    jstring jgame = e->NewStringUTF(ourgame->name());
    jstring jenc = e->NewStringUTF(encoded.c_str());
    jstring jlbl = e->NewStringUTF(label.c_str());
    e->CallVoidMethod(bridge, mid_on_recent_type, jgame, jenc, jlbl);
    e->DeleteLocalRef(jgame);
    e->DeleteLocalRef(jenc);
    e->DeleteLocalRef(jlbl);
}

void frontend::notify_state_changed(JNIEnv *e) {
    if (!me || !e) return;
    e->CallVoidMethod(bridge, mid_on_state_changed,
                      me->can_undo() ? JNI_TRUE : JNI_FALSE,
                      me->can_redo() ? JNI_TRUE : JNI_FALSE,
                      static_cast<jint>(me->status()));
}

void frontend::load_game_prefs() {
    if (!me || !ourgame || prefs_dir.empty()) return;
    char *raw = make_prefs_path(prefs_dir.c_str(), "/", ourgame, ".conf");
    if (!raw) return;
    std::string path(raw);
    delete[] raw;

    std::ifstream in(path, std::ios::binary);
    if (!in) return;
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string data = ss.str();
    BufReadCtx ctx{data.data(), data.size(), 0};
    me->load_prefs(buf_read, &ctx);
}

std::string frontend::save_game_prefs() {
    if (!me || !ourgame || prefs_dir.empty()) return {};
    char *raw = make_prefs_path(prefs_dir.c_str(), "/", ourgame, ".conf");
    if (!raw) return "Could not determine preferences path";
    std::string path(raw);
    delete[] raw;

    std::string out;
    me->save_prefs(string_write, &out);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return "Unable to write preferences file";
    f.write(out.data(), static_cast<std::streamsize>(out.size()));
    return {};
}

void frontend::draw_text(int x, int y, int fonttype, int fontsize,
                         int align, int colour, const char *text) {
    if (JNIEnv *e = env()) {
        jstring js = e->NewStringUTF(text ? text : "");
        e->CallVoidMethod(bridge, mid_draw_text, x, y, fonttype, fontsize, align, colour, js);
        e->DeleteLocalRef(js);
    }
}

void frontend::draw_rect(int x, int y, int w, int h, int colour) {
    if (JNIEnv *e = env())
        e->CallVoidMethod(bridge, mid_draw_rect, x, y, w, h, colour);
}

void frontend::draw_line(int x1, int y1, int x2, int y2, int colour) {
    if (JNIEnv *e = env())
        e->CallVoidMethod(bridge, mid_draw_line, x1, y1, x2, y2, colour);
}

bool frontend::draw_thick_line(float thickness, float x1, float y1,
                               float x2, float y2, int colour) {
    if (JNIEnv *e = env()) {
        e->CallVoidMethod(bridge, mid_draw_thick_line, thickness, x1, y1, x2, y2, colour);
        return true;
    }
    return false;
}

void frontend::draw_polygon(const int *coords, int npoints,
                            int fillcolour, int outlinecolour) {
    if (JNIEnv *e = env()) {
        jsize n = static_cast<jsize>(npoints * 2);
        jintArray arr = e->NewIntArray(n);
        e->SetIntArrayRegion(arr, 0, n, reinterpret_cast<const jint *>(coords));
        e->CallVoidMethod(bridge, mid_draw_poly, arr, fillcolour, outlinecolour);
        e->DeleteLocalRef(arr);
    }
}

void frontend::draw_circle(int cx, int cy, int radius,
                           int fillcolour, int outlinecolour) {
    if (JNIEnv *e = env())
        e->CallVoidMethod(bridge, mid_draw_circle, cx, cy, radius, fillcolour, outlinecolour);
}

void frontend::draw_update(int x, int y, int w, int h) {
    if (JNIEnv *e = env())
        e->CallVoidMethod(bridge, mid_draw_update, x, y, w, h);
}

void frontend::clip(int x, int y, int w, int h) {
    if (JNIEnv *e = env())
        e->CallVoidMethod(bridge, mid_clip, x, y, w, h);
}

void frontend::unclip() {
    if (JNIEnv *e = env())
        e->CallVoidMethod(bridge, mid_unclip);
}

void frontend::start_draw() {
    if (JNIEnv *e = env())
        e->CallVoidMethod(bridge, mid_start_draw);
}

void frontend::end_draw() {
    if (JNIEnv *e = env())
        e->CallVoidMethod(bridge, mid_end_draw);
}

void frontend::status_bar(const char *text) {
    if (JNIEnv *e = env()) {
        jstring js = e->NewStringUTF(text ? text : "");
        e->CallVoidMethod(bridge, mid_set_status_bar, js);
        e->DeleteLocalRef(js);
    }
}

blitter *frontend::blitter_new(int w, int h) {
    auto *bl = new blitter{next_blitter_id++, w, h};
    if (JNIEnv *e = env())
        e->CallVoidMethod(bridge, mid_blitter_new, bl->id, w, h);
    return bl;
}

void frontend::blitter_free(blitter *bl) {
    if (!bl) return;
    if (JNIEnv *e = env())
        e->CallVoidMethod(bridge, mid_blitter_free, bl->id);
    delete bl;
}

void frontend::blitter_save(blitter *bl, int x, int y) {
    if (!bl) return;
    if (JNIEnv *e = env())
        e->CallVoidMethod(bridge, mid_blitter_save, bl->id, x, y);
}

void frontend::blitter_load(blitter *bl, int x, int y) {
    if (!bl) return;
    if (JNIEnv *e = env())
        e->CallVoidMethod(bridge, mid_blitter_load, bl->id, x, y);
}

/* ----------------------------------------------------------------------
 * JNI entry points for com.sgtpuzzles.app.NativeBridge
 */

extern "C" {

JNIEXPORT jobjectArray JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeListGames(JNIEnv *e, jclass) {
    std::vector<std::string> items;
    items.reserve(static_cast<std::size_t>(gamecount));
    for (int i = 0; i < gamecount; ++i) {
        const game *g = gamelist[i];
        items.push_back(std::string(g->name()) + "\t" +
                        (g->can_solve() ? "1" : "0") + "\t" +
                        (g->can_configure() ? "1" : "0") + "\t" +
                        (g->wants_statusbar() ? "1" : "0"));
    }
    return to_jstring_array(e, items);
}

JNIEXPORT jlong JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeCreate(JNIEnv *e, jclass,
                                                 jobject bridge_obj,
                                                 jstring prefs_dir_str) {
    auto *fe = new frontend();
    e->GetJavaVM(&fe->jvm);
    fe->bridge = e->NewGlobalRef(bridge_obj);
    fe->prefs_dir = jstring_to_std(e, prefs_dir_str);
    jclass cls = e->GetObjectClass(bridge_obj);
    fe->cache_methods(e, cls);
    e->DeleteLocalRef(cls);
    return static_cast<jlong>(reinterpret_cast<std::intptr_t>(fe));
}

JNIEXPORT void JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeDestroy(JNIEnv *e, jclass, jlong handle) {
    frontend *fe = from_handle(handle);
    if (!fe) return;
    {
        std::lock_guard<std::mutex> lock(fe->mtx);
        fe->me.reset();
    }
    if (fe->bridge)
        e->DeleteGlobalRef(fe->bridge);
    delete fe;
}

JNIEXPORT jboolean JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeLoadGame(JNIEnv *e, jclass,
                                                   jlong handle,
                                                   jint game_index,
                                                   jboolean dark_mode) {
    frontend *fe = from_handle(handle);
    if (!fe || game_index < 0 || game_index >= gamecount)
        return JNI_FALSE;
    std::lock_guard<std::mutex> lock(fe->mtx);
    fe->ourgame = gamelist[game_index];
    fe->dark_mode = (dark_mode == JNI_TRUE);
    fe->me = std::make_unique<puzzles::Midend>(fe, fe->ourgame, fe);
    fe->load_game_prefs();
    fe->me->set_dark_mode(fe->dark_mode);
    fe->index_presets();
    fe->me->new_game();
    fe->upload_palette(e);
    fe->notify_state_changed(e);
    return JNI_TRUE;
}

JNIEXPORT jintArray JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeResize(JNIEnv *e, jclass,
                                                 jlong handle,
                                                 jint width_px,
                                                 jint height_px,
                                                 jdouble dpr) {
    frontend *fe = from_handle(handle);
    jint out[2] = {0, 0};
    if (fe && fe->me && width_px > 0 && height_px > 0) {
        std::lock_guard<std::mutex> lock(fe->mtx);
        int w = width_px;
        int h = height_px;
        fe->dpr = (dpr > 0.0) ? dpr : 1.0;
        fe->me->size(&w, &h, true, fe->dpr);
        fe->canvas_w = w;
        fe->canvas_h = h;
        out[0] = w;
        out[1] = h;
    }
    jintArray arr = e->NewIntArray(2);
    e->SetIntArrayRegion(arr, 0, 2, out);
    return arr;
}

JNIEXPORT void JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeRedraw(JNIEnv *, jclass,
                                                 jlong handle, jboolean force) {
    frontend *fe = from_handle(handle);
    if (!fe || !fe->me) return;
    std::lock_guard<std::mutex> lock(fe->mtx);
    if (force == JNI_TRUE)
        fe->me->force_redraw();
    else
        fe->me->redraw();
}

JNIEXPORT jint JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeSendKey(JNIEnv *e, jclass,
                                                  jlong handle,
                                                  jint x, jint y, jint key) {
    frontend *fe = from_handle(handle);
    if (!fe || !fe->me) return PKR_NO_EFFECT;
    std::lock_guard<std::mutex> lock(fe->mtx);
    int res = fe->me->process_key(x, y, key);
    fe->notify_state_changed(e);
    return static_cast<jint>(res);
}

JNIEXPORT void JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeTimerTick(JNIEnv *e, jclass,
                                                    jlong handle, jfloat dt) {
    frontend *fe = from_handle(handle);
    if (!fe || !fe->me) return;
    std::lock_guard<std::mutex> lock(fe->mtx);
    fe->me->timer(dt);
    fe->notify_state_changed(e);
}

JNIEXPORT void JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeNewGame(JNIEnv *e, jclass, jlong handle) {
    frontend *fe = from_handle(handle);
    if (!fe || !fe->me) return;
    std::lock_guard<std::mutex> lock(fe->mtx);
    fe->me->new_game();
    fe->me->redraw();
    fe->notify_state_changed(e);
}

JNIEXPORT void JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeRestartGame(JNIEnv *e, jclass, jlong handle) {
    frontend *fe = from_handle(handle);
    if (!fe || !fe->me) return;
    std::lock_guard<std::mutex> lock(fe->mtx);
    fe->me->restart_game();
    fe->notify_state_changed(e);
}

JNIEXPORT void JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeUndo(JNIEnv *e, jclass, jlong handle) {
    frontend *fe = from_handle(handle);
    if (!fe || !fe->me) return;
    std::lock_guard<std::mutex> lock(fe->mtx);
    fe->me->process_key(0, 0, UI_UNDO);
    fe->notify_state_changed(e);
}

JNIEXPORT void JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeRedo(JNIEnv *e, jclass, jlong handle) {
    frontend *fe = from_handle(handle);
    if (!fe || !fe->me) return;
    std::lock_guard<std::mutex> lock(fe->mtx);
    fe->me->process_key(0, 0, UI_REDO);
    fe->notify_state_changed(e);
}

JNIEXPORT jstring JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeSolve(JNIEnv *e, jclass, jlong handle) {
    frontend *fe = from_handle(handle);
    if (!fe || !fe->me) return nullptr;
    std::lock_guard<std::mutex> lock(fe->mtx);
    const char *err = fe->me->solve();
    fe->notify_state_changed(e);
    return err ? e->NewStringUTF(err) : nullptr;
}

JNIEXPORT void JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeSetDarkMode(JNIEnv *e, jclass,
                                                      jlong handle, jboolean dark) {
    frontend *fe = from_handle(handle);
    if (!fe || !fe->me) return;
    std::lock_guard<std::mutex> lock(fe->mtx);
    fe->dark_mode = (dark == JNI_TRUE);
    fe->me->set_dark_mode(fe->dark_mode);
    fe->upload_palette(e);
    fe->me->force_redraw();
}

JNIEXPORT jobjectArray JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeGetPresets(JNIEnv *e, jclass, jlong handle) {
    frontend *fe = from_handle(handle);
    std::vector<std::string> items;
    if (fe && fe->me) {
        std::lock_guard<std::mutex> lock(fe->mtx);
        int id_limit = 0;
        auto *menu = fe->me->get_presets(&id_limit);
        flatten_preset_menu(menu, 0, items);
        if (fe->ourgame && fe->ourgame->can_configure())
            items.emplace_back("C");
    }
    return to_jstring_array(e, items);
}

JNIEXPORT jint JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeGetCurrentPreset(JNIEnv *, jclass, jlong handle) {
    frontend *fe = from_handle(handle);
    if (!fe || !fe->me) return -1;
    std::lock_guard<std::mutex> lock(fe->mtx);
    return static_cast<jint>(fe->me->which_preset());
}

JNIEXPORT void JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeSelectPreset(JNIEnv *e, jclass,
                                                       jlong handle, jint preset_id) {
    frontend *fe = from_handle(handle);
    if (!fe || !fe->me) return;
    std::lock_guard<std::mutex> lock(fe->mtx);
    int id_limit = 0;
    auto *menu = fe->me->get_presets(&id_limit);
    if (game_params *p = menu ? menu->lookup_by_id(preset_id) : nullptr) {
        fe->me->set_params(p);
        fe->me->new_game();
        fe->record_current_type(e);
        fe->notify_state_changed(e);
    }
}

JNIEXPORT jboolean JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeSelectParams(JNIEnv *e, jclass,
                                                       jlong handle, jstring params_str) {
    frontend *fe = from_handle(handle);
    if (!fe || !fe->me || !fe->ourgame) return JNI_FALSE;
    std::string encoded = jstring_to_std(e, params_str);
    std::lock_guard<std::mutex> lock(fe->mtx);
    auto params = fe->ourgame->default_params();
    fe->ourgame->decode_params(*params, encoded.c_str());
    if (fe->ourgame->validate_params(*params, true))
        return JNI_FALSE;
    fe->me->set_params(params.get());
    fe->me->new_game();
    fe->record_current_type(e);
    fe->notify_state_changed(e);
    return JNI_TRUE;
}

JNIEXPORT jobjectArray JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeGetConfig(JNIEnv *e, jclass,
                                                    jlong handle, jint which) {
    frontend *fe = from_handle(handle);
    std::vector<std::string> items;
    if (fe && fe->me) {
        std::lock_guard<std::mutex> lock(fe->mtx);
        char *title = nullptr;
        config_item *cfg = fe->me->get_config(which, &title);
        items.emplace_back(title ? title : "");
        delete[] title;
        if (cfg) {
            for (int i = 0; cfg[i].type != C_END; ++i) {
                std::string name = cfg[i].name ? cfg[i].name : "";
                switch (cfg[i].type) {
                  case C_STRING:
                    items.push_back("S\t" + name + "\t" +
                                    (cfg[i].u.string.sval ? cfg[i].u.string.sval : ""));
                    break;
                  case C_BOOLEAN:
                    items.push_back("B\t" + name + "\t" +
                                    (cfg[i].u.boolean.bval ? "1" : "0"));
                    break;
                  case C_CHOICES:
                    items.push_back("C\t" + name + "\t" +
                                    std::to_string(cfg[i].u.choices.selected) + "\t" +
                                    (cfg[i].u.choices.choicenames ? cfg[i].u.choices.choicenames : ""));
                    break;
                }
            }
            free_cfg(cfg);
        }
    }
    return to_jstring_array(e, items);
}

JNIEXPORT jstring JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeApplyConfig(JNIEnv *e, jclass,
                                                      jlong handle, jint which,
                                                      jobjectArray values) {
    frontend *fe = from_handle(handle);
    if (!fe || !fe->me) return nullptr;
    std::lock_guard<std::mutex> lock(fe->mtx);

    char *title = nullptr;
    config_item *cfg = fe->me->get_config(which, &title);
    delete[] title;
    if (!cfg) return nullptr;

    jsize nvals = values ? e->GetArrayLength(values) : 0;
    for (int i = 0; cfg[i].type != C_END && i < nvals; ++i) {
        auto js = static_cast<jstring>(e->GetObjectArrayElement(values, i));
        std::string val = jstring_to_std(e, js);
        e->DeleteLocalRef(js);
        switch (cfg[i].type) {
          case C_STRING:
            delete[] cfg[i].u.string.sval;
            cfg[i].u.string.sval = dup_cstr(val.c_str());
            break;
          case C_BOOLEAN:
            cfg[i].u.boolean.bval = (val == "1" || val == "true");
            break;
          case C_CHOICES:
            cfg[i].u.choices.selected = std::atoi(val.c_str());
            break;
        }
    }

    const char *err = fe->me->set_config(which, cfg);
    free_cfg(cfg);
    if (err)
        return e->NewStringUTF(err);

    if (which == CFG_PREFS) {
        std::string save_err = fe->save_game_prefs();
        if (!save_err.empty())
            return e->NewStringUTF(save_err.c_str());
        fe->me->force_redraw();
    } else {
        fe->me->new_game();
        if (which == CFG_SETTINGS)
            fe->record_current_type(e);
    }
    fe->notify_state_changed(e);
    return nullptr;
}

JNIEXPORT jobjectArray JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeRequestKeys(JNIEnv *e, jclass, jlong handle) {
    frontend *fe = from_handle(handle);
    std::vector<std::string> items;
    if (fe && fe->me) {
        std::lock_guard<std::mutex> lock(fe->mtx);
        int nkeys = 0;
        if (key_label *keys = fe->me->request_keys(&nkeys)) {
            for (int i = 0; i < nkeys; ++i) {
                std::string label = keys[i].label ? keys[i].label : "";
                if (label.empty() && keys[i].button >= 32 && keys[i].button < 127)
                    label.push_back(static_cast<char>(keys[i].button));
                items.push_back(std::to_string(keys[i].button) + "\t" + label);
                delete[] keys[i].label;
            }
            delete[] keys;
        }
    }
    return to_jstring_array(e, items);
}

JNIEXPORT jstring JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeSerialise(JNIEnv *e, jclass, jlong handle) {
    frontend *fe = from_handle(handle);
    if (!fe || !fe->me) return nullptr;
    std::lock_guard<std::mutex> lock(fe->mtx);
    std::string data;
    fe->me->serialise(string_write, &data);
    return e->NewStringUTF(data.c_str());
}

JNIEXPORT jstring JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeDeserialise(JNIEnv *e, jclass,
                                                      jlong handle, jstring saved_state) {
    frontend *fe = from_handle(handle);
    if (!fe || !fe->me) return nullptr;
    std::string data = jstring_to_std(e, saved_state);
    std::lock_guard<std::mutex> lock(fe->mtx);
    BufReadCtx ctx{data.data(), data.size(), 0};
    const char *err = fe->me->deserialise(buf_read, &ctx);
    if (!err) {
        fe->me->force_redraw();
        fe->notify_state_changed(e);
    }
    return err ? e->NewStringUTF(err) : nullptr;
}

JNIEXPORT jintArray JNICALL
Java_com_sgtpuzzles_app_NativeBridge_nativeGetCapabilities(JNIEnv *e, jclass, jlong handle) {
    frontend *fe = from_handle(handle);
    jint out[6] = {0, 0, 0, 0, 0, 0};
    if (fe && fe->me && fe->ourgame) {
        std::lock_guard<std::mutex> lock(fe->mtx);
        out[0] = fe->me->can_undo() ? 1 : 0;
        out[1] = fe->me->can_redo() ? 1 : 0;
        out[2] = fe->ourgame->can_solve() ? 1 : 0;
        out[3] = fe->ourgame->can_configure() ? 1 : 0;
        out[4] = fe->me->wants_statusbar() ? 1 : 0;
        out[5] = fe->me->status();
    }
    jintArray arr = e->NewIntArray(6);
    e->SetIntArrayRegion(arr, 0, 6, out);
    return arr;
}

} // extern "C"
