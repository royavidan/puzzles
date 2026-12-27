#ifndef PUZZLES_ANDROID_HPP
#define PUZZLES_ANDROID_HPP

#include <jni.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "puzzles/game.hpp"

struct blitter {
    int id = -1;
    int w = 0;
    int h = 0;
};

struct frontend final : public puzzles::DrawingBackend {
    JavaVM *jvm = nullptr;
    jobject bridge = nullptr; /* GlobalRef to com.sgtpuzzles.app.NativeBridge */

    /* Cached JNI method IDs on NativeBridge */
    jmethodID mid_draw_rect = nullptr;
    jmethodID mid_draw_line = nullptr;
    jmethodID mid_draw_thick_line = nullptr;
    jmethodID mid_draw_poly = nullptr;
    jmethodID mid_draw_circle = nullptr;
    jmethodID mid_draw_text = nullptr;
    jmethodID mid_clip = nullptr;
    jmethodID mid_unclip = nullptr;
    jmethodID mid_start_draw = nullptr;
    jmethodID mid_end_draw = nullptr;
    jmethodID mid_draw_update = nullptr;
    jmethodID mid_blitter_new = nullptr;
    jmethodID mid_blitter_free = nullptr;
    jmethodID mid_blitter_save = nullptr;
    jmethodID mid_blitter_load = nullptr;
    jmethodID mid_set_status_bar = nullptr;
    jmethodID mid_set_palette = nullptr;
    jmethodID mid_set_timer_active = nullptr;
    jmethodID mid_on_recent_type = nullptr;
    jmethodID mid_on_state_changed = nullptr;

    const game *ourgame = nullptr;
    std::unique_ptr<puzzles::Midend> me;
    std::vector<std::string> preset_titles;
    std::string prefs_dir;
    bool dark_mode = false;
    int next_blitter_id = 1;
    int canvas_w = 0;
    int canvas_h = 0;
    double dpr = 1.0;
    std::mutex mtx;

    JNIEnv *env() const noexcept;
    void cache_methods(JNIEnv *e, jclass cls);
    void upload_palette(JNIEnv *e);
    void record_current_type(JNIEnv *e);
    void notify_state_changed(JNIEnv *e);
    void index_presets();
    void load_game_prefs();
    std::string save_game_prefs();

    /* puzzles::DrawingBackend overrides */
    void draw_text(int x, int y, int fonttype, int fontsize,
                   int align, int colour, const char *text) override;
    void draw_rect(int x, int y, int w, int h, int colour) override;
    void draw_line(int x1, int y1, int x2, int y2, int colour) override;
    bool draw_thick_line(float thickness, float x1, float y1,
                         float x2, float y2, int colour) override;
    void draw_polygon(const int *coords, int npoints,
                      int fillcolour, int outlinecolour) override;
    void draw_circle(int cx, int cy, int radius,
                     int fillcolour, int outlinecolour) override;
    void draw_update(int x, int y, int w, int h) override;
    void clip(int x, int y, int w, int h) override;
    void unclip() override;
    void start_draw() override;
    void end_draw() override;
    bool has_status_bar() const override { return true; }
    void status_bar(const char *text) override;
    blitter *blitter_new(int w, int h) override;
    void blitter_free(blitter *bl) override;
    void blitter_save(blitter *bl, int x, int y) override;
    void blitter_load(blitter *bl, int x, int y) override;
};

#endif // PUZZLES_ANDROID_HPP
