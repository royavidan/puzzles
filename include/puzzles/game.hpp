#ifndef PUZZLES_GAME_HPP
#define PUZZLES_GAME_HPP

#include "puzzles.h"
#include "puzzles/drawing.hpp"
#include "puzzles/random.hpp"

#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace puzzles {

struct GameParams {
    virtual ~GameParams() = default;
    virtual std::unique_ptr<GameParams> clone() const = 0;
};

struct GameState {
    virtual ~GameState() = default;
    virtual std::unique_ptr<GameState> clone() const = 0;
};

struct GameUI {
    virtual ~GameUI() = default;
};

struct GameDrawState {
    virtual ~GameDrawState() = default;
};

template <typename Derived, typename Base>
struct Cloneable : Base {
    std::unique_ptr<Base> clone() const override {
        return std::make_unique<Derived>(static_cast<const Derived &>(*this));
    }
};

struct RGB {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
};

struct PresetMenu;

struct PresetMenuEntry {
    std::string title;
    std::unique_ptr<GameParams> params;
    std::unique_ptr<PresetMenu> submenu;
    int id = 0;
};

struct PresetMenu {
    std::vector<PresetMenuEntry> entries;

    PresetMenu *add_submenu(std::string title);
    void add_preset(std::string title, std::unique_ptr<GameParams> params);
    GameParams *lookup_by_id(int id);
};

struct Preset {
    std::string title;
    std::unique_ptr<GameParams> params;
};

struct ConfigField {
    enum class Type { String, Choices, Boolean };

    const char *name = nullptr;
    const char *kw = nullptr;
    Type type = Type::String;
    std::string sval;
    const char *choicenames = nullptr;
    const char *choicekws = nullptr;
    int selected = 0;
    bool bval = false;

    static ConfigField text(const char *name, std::string value, const char *kw = nullptr) {
        ConfigField f;
        f.name = name;
        f.kw = kw;
        f.type = Type::String;
        f.sval = std::move(value);
        return f;
    }

    static ConfigField integer(const char *name, int value, const char *kw = nullptr) {
        return text(name, std::to_string(value), kw);
    }

    static ConfigField choices(const char *name, const char *choicenames, int selected,
                               const char *kw = nullptr, const char *choicekws = nullptr) {
        ConfigField f;
        f.name = name;
        f.kw = kw;
        f.type = Type::Choices;
        f.choicenames = choicenames;
        f.choicekws = choicekws;
        f.selected = selected;
        return f;
    }

    static ConfigField boolean(const char *name, bool value, const char *kw = nullptr) {
        ConfigField f;
        f.name = name;
        f.kw = kw;
        f.type = Type::Boolean;
        f.bval = value;
        return f;
    }
};

inline void fill_highlight(frontend *fe, std::vector<RGB> &cols,
                           int bg, int hi, int lo) {
    std::vector<float> flat(cols.size() * 3, 0.0f);
    game_mkhighlight(fe, flat.data(), bg, hi, lo);
    for (std::size_t i = 0; i < cols.size(); ++i)
        cols[i] = {flat[i * 3], flat[i * 3 + 1], flat[i * 3 + 2]};
}

struct KeyLabel {
    std::optional<std::string> label;
    int button = 0;
};

struct MoveResult {
    enum class Kind { None, Move, UiUpdate, NoEffect, Unused };

    Kind kind = Kind::None;
    std::string move_str;

    static MoveResult none() { return {Kind::None, {}}; }
    static MoveResult ui_update() { return {Kind::UiUpdate, {}}; }
    static MoveResult no_effect() { return {Kind::NoEffect, {}}; }
    static MoveResult unused() { return {Kind::Unused, {}}; }
    static MoveResult move(std::string s) { return {Kind::Move, std::move(s)}; }

    static MoveResult from_legacy(char *r) {
        if (r == MOVE_UI_UPDATE) return ui_update();
        if (r == MOVE_NO_EFFECT) return no_effect();
        if (r == MOVE_UNUSED) return unused();
        if (r == nullptr) return none();
        std::string s(r);
        delete[] r;
        return move(std::move(s));
    }
};

inline std::vector<int> domino_layout_vec(int w, int h, Random rs) {
    int *raw = ::domino_layout(w, h, rs.raw());
    std::vector<int> out(raw, raw + static_cast<std::size_t>(w * h));
    delete[] raw;
    return out;
}

inline std::string format_g(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%g", v);
    return std::string(buf);
}

class Game {
public:
    virtual ~Game() = default;

    // Metadata
    virtual const char *name() const = 0;
    virtual const char *winhelp_topic() const { return nullptr; }
    virtual const char *htmlhelp_topic() const { return nullptr; }
    virtual int preferred_tilesize() const = 0;
    virtual bool can_configure() const { return false; }
    virtual bool can_solve() const { return false; }
    virtual bool can_format_as_text_ever() const { return false; }
    virtual bool can_print() const { return false; }
    virtual bool can_print_in_colour() const { return false; }
    virtual bool wants_statusbar() const { return false; }
    virtual bool is_timed() const { return false; }
    virtual int flags() const { return 0; }

    // Parameters & presets
    virtual bool has_preset_menu() const { return false; }
    virtual std::unique_ptr<PresetMenu> preset_menu() const { return nullptr; }
    virtual std::unique_ptr<GameParams> default_params() const = 0;
    virtual std::vector<Preset> presets() const { return {}; }
    virtual void decode_params(GameParams &params, std::string_view str) const = 0;
    virtual std::string encode_params(const GameParams &params, bool full) const = 0;
    virtual const char *validate_params(const GameParams &params, bool full) const = 0;

    virtual std::vector<ConfigField> configure(const GameParams &) const { return {}; }
    virtual std::unique_ptr<GameParams> custom_params(const std::vector<ConfigField> &) const {
        return default_params();
    }

    // Generation & state lifecycle
    virtual std::string new_desc(const GameParams &params, Random rs,
                                 std::optional<std::string> &aux,
                                 bool interactive) const = 0;
    virtual const char *validate_desc(const GameParams &params, std::string_view desc) const = 0;
    virtual std::unique_ptr<GameState> new_game(midend *me, const GameParams &params,
                                                std::string_view desc) const = 0;
    virtual bool has_public_desc() const { return false; }
    virtual void set_public_desc(GameState &, std::string_view) const {}

    // Solver & text format (optional)
    virtual std::optional<std::string> solve(const GameState &, const GameState &,
                                             const char *, const char **error) const {
        if (error) *error = "Not implemented";
        return std::nullopt;
    }
    virtual bool can_format_as_text_now(const GameParams &) const { return false; }
    virtual std::string text_format(const GameState &) const { return {}; }

    // UI & preferences (optional)
    virtual bool has_prefs() const { return false; }
    virtual std::vector<ConfigField> get_prefs(GameUI &) const { return {}; }
    virtual void set_prefs(GameUI &, const std::vector<ConfigField> &) const {}
    virtual std::unique_ptr<GameUI> new_ui(const GameState &) const { return nullptr; }
    virtual bool has_encode_ui() const { return false; }
    virtual std::optional<std::string> encode_ui(const GameUI &) const { return std::nullopt; }
    virtual void decode_ui(GameUI &, std::string_view, const GameState &) const {}
    virtual bool has_request_keys() const { return false; }
    virtual std::vector<KeyLabel> request_keys(const GameParams &) const { return {}; }
    virtual void changed_state(GameUI &, const GameState &, const GameState &) const {}
    virtual const char *current_key_label(const GameUI &, const GameState &, int) const {
        return "";
    }
    virtual void get_cursor_location(const GameUI &, const GameDrawState &,
                                     const GameState &, const GameParams &,
                                     int *, int *, int *, int *) const {}

    // Gameplay
    virtual MoveResult interpret_move(const GameState &state, GameUI *ui,
                                      const GameDrawState &ds,
                                      int x, int y, int button) const = 0;
    virtual std::unique_ptr<GameState> execute_move(const GameState &state,
                                                    std::string_view move) const = 0;

    // Rendering
    virtual void compute_size(const GameParams &params, int tilesize,
                              const GameUI *ui, int &x, int &y) const = 0;
    virtual void set_size(Drawing dr, GameDrawState &ds,
                          const GameParams &params, int tilesize) const = 0;
    virtual std::vector<RGB> colours(frontend *fe) const = 0;
    virtual std::unique_ptr<GameDrawState> new_drawstate(Drawing dr,
                                                         const GameState &state) const = 0;
    virtual void redraw(Drawing dr, GameDrawState &ds,
                        const GameState *oldstate, const GameState &newstate,
                        int dir, const GameUI *ui,
                        float anim_time, float flash_time) const = 0;
    virtual float anim_length(const GameState &, const GameState &, int, GameUI *) const {
        return 0.0f;
    }
    virtual float flash_length(const GameState &, const GameState &, int, GameUI *) const {
        return 0.0f;
    }
    virtual int status(const GameState &state) const = 0;

    // Printing & timing (optional)
    virtual void print_size(const GameParams &, const GameUI *, float *, float *) const {}
    virtual void print(Drawing, const GameState &, const GameUI *, int) const {}
    virtual bool timing_state(const GameState &, GameUI *) const { return false; }
};

namespace detail {

inline char *dup_std_string(const std::string &s) {
    char *out = new char[s.size() + 1];
    std::memcpy(out, s.c_str(), s.size() + 1);
    return out;
}

inline config_item *to_c_config(const std::vector<ConfigField> &fields) {
    auto *ret = new config_item[fields.size() + 1]{};
    for (std::size_t i = 0; i < fields.size(); ++i) {
        ret[i].name = fields[i].name;
        ret[i].kw = fields[i].kw;
        switch (fields[i].type) {
            case ConfigField::Type::String:
                ret[i].type = C_STRING;
                ret[i].u.string.sval = dup_std_string(fields[i].sval);
                break;
            case ConfigField::Type::Choices:
                ret[i].type = C_CHOICES;
                ret[i].u.choices.choicenames = fields[i].choicenames;
                ret[i].u.choices.choicekws = fields[i].choicekws;
                ret[i].u.choices.selected = fields[i].selected;
                break;
            case ConfigField::Type::Boolean:
                ret[i].type = C_BOOLEAN;
                ret[i].u.boolean.bval = fields[i].bval;
                break;
        }
    }
    ret[fields.size()].name = nullptr;
    ret[fields.size()].kw = nullptr;
    ret[fields.size()].type = C_END;
    return ret;
}

inline std::vector<ConfigField> from_c_config(const config_item *cfg) {
    std::vector<ConfigField> fields;
    for (int i = 0; cfg[i].type != C_END; ++i) {
        ConfigField f;
        f.name = cfg[i].name;
        switch (cfg[i].type) {
            case C_STRING:
                f.type = ConfigField::Type::String;
                f.sval = cfg[i].u.string.sval ? cfg[i].u.string.sval : "";
                break;
            case C_CHOICES:
                f.type = ConfigField::Type::Choices;
                f.choicenames = cfg[i].u.choices.choicenames;
                f.selected = cfg[i].u.choices.selected;
                break;
            case C_BOOLEAN:
                f.type = ConfigField::Type::Boolean;
                f.bval = cfg[i].u.boolean.bval;
                break;
        }
        fields.push_back(std::move(f));
    }
    return fields;
}

} // namespace detail

} // namespace puzzles

#ifdef COMBINED
#define PUZZLES_REGISTER_GAME(c_symbol, GameClass) \
    static const GameClass c_symbol##_instance{};  \
    extern const ::puzzles::Game &c_symbol;        \
    const ::puzzles::Game &c_symbol = c_symbol##_instance;
#else
#define PUZZLES_REGISTER_GAME(c_symbol, GameClass) \
    static const GameClass thegame_instance{};     \
    extern const ::puzzles::Game &thegame;         \
    const ::puzzles::Game &thegame = thegame_instance;
#endif

#endif // PUZZLES_GAME_HPP
