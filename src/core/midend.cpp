/*
 * midend.cpp: general middle fragment sitting between the
 * platform-specific front end and game-specific back end.
 * Maintains a move list, takes care of Undo and Redo commands, and
 * processes standard keystrokes for undo/redo/new/quit.
 */

#include <algorithm>
#include <cassert>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "puzzles/game.hpp"

namespace {

constexpr const char *SERIALISE_MAGIC = "Simon Tatham's Portable Puzzle Collection";
constexpr const char *SERIALISE_VERSION = "1";

enum class DefMode { Params, Seed, Desc };
enum class MoveType { NewGame, Move, Solve, Restart };
enum class GenMode { GotSeed, GotDesc, GotNothing };

constexpr bool is_special(MoveType type) noexcept {
    return type != MoveType::Move;
}

struct ConfigDeleter {
    void operator()(config_item *cfg) const noexcept {
        if (cfg) free_cfg(cfg);
    }
};

struct StateEntry {
    std::unique_ptr<puzzles::GameState> state;
    std::string movestr;
    MoveType movetype = MoveType::NewGame;
};

struct SerialiseBufReadCtx {
    const std::string *ser = nullptr;
    std::size_t len = 0;
    std::size_t pos = 0;
};

/*
 * Structure storing all the decoded data from reading a serialised
 * game. We keep it in one of these while we check its sanity, and
 * only once we're completely satisfied do we install it all in the
 * midend structure proper.
 */
struct DeserialiseData {
    std::optional<std::string> seed;
    std::optional<std::string> parstr;
    std::optional<std::string> cparstr;
    std::optional<std::string> desc;
    std::optional<std::string> privdesc;
    std::optional<std::string> auxinfo;
    std::optional<std::string> uistr;
    float elapsed = 0.0f;
    std::unique_ptr<puzzles::GameParams> params;
    std::unique_ptr<puzzles::GameParams> cparams;
    std::unique_ptr<puzzles::GameUI> ui;
    std::vector<StateEntry> states;
    int nstates = 0;
    int statepos = -1;
};

std::string make_env_name(const char *game_name, std::string_view suffix) {
    std::string out;
    out.reserve(std::strlen(game_name) + suffix.size());
    auto append_clean = [&out](std::string_view sv) {
        for (unsigned char ch : sv) {
            if (!std::isspace(ch))
                out.push_back(static_cast<char>(std::toupper(ch)));
        }
    };
    append_clean(game_name);
    append_clean(suffix);
    return out;
}

void assert_printable_ascii(std::string_view s) {
    /* Assert that s is entirely printable ASCII, and hence safe for
     * writing in a save file. */
    for (char c : s)
        assert(c >= 32 && c < 127);
}

bool is_printable_ascii(std::string_view s) noexcept {
    for (char c : s) {
        if (c < 32 || c >= 127)
            return false;
    }
    return true;
}

void midend_serialise_buf_write(void *ctx, const void *buf, int len) {
    auto *ser = static_cast<std::string *>(ctx);
    assert(len >= 0);
    ser->append(static_cast<const char *>(buf), static_cast<std::size_t>(len));
}

bool midend_serialise_buf_read(void *ctx, void *buf, int len) {
    auto *rctx = static_cast<SerialiseBufReadCtx *>(ctx);
    if (len < 0 || static_cast<std::size_t>(len) > rctx->len - rctx->pos)
        return false;
    std::memcpy(buf, rctx->ser->data() + rctx->pos, static_cast<std::size_t>(len));
    rctx->pos += static_cast<std::size_t>(len);
    return true;
}

} // namespace

struct puzzles::Midend::Impl {
    puzzles::Midend *owner = nullptr;
    frontend *fe = nullptr;
    std::unique_ptr<puzzles::RandomState> random;
    const puzzles::Game *ourgame = nullptr;

    std::unique_ptr<puzzles::PresetMenu> presets;
    std::vector<std::optional<std::string>> encoded_presets;

    /*
     * `desc` and `privdesc` deserve a comment.
     *
     * `desc` is the game description as presented to the user when
     * they ask for Game -> Specific. `privdesc`, if present, is a
     * different game description used to reconstruct the initial
     * game_state when de-serialising. If privdesc is absent, `desc`
     * is used for both.
     *
     * For almost all games, `privdesc` is absent and never used. The
     * exception (as usual) is Mines: the initial game state has no
     * squares open at all, but after the first click `desc` is
     * rewritten to describe a game state with an initial click and
     * thus a bunch of squares open. If we used that desc to
     * serialise and deserialise, then the initial game state after
     * deserialisation would look unlike the initial game state
     * beforehand, and worse still execute_move() might fail on the
     * attempted first click. So `privdesc` is also used in this
     * case, to provide a game description describing the same
     * fixed mine layout _but_ no initial click.
     */
    std::optional<std::string> desc;
    std::optional<std::string> privdesc;
    std::optional<std::string> seedstr;
    std::optional<std::string> aux_info;
    GenMode genmode = GenMode::GotNothing;

    std::vector<StateEntry> states;
    int statepos = 0;

    std::string newgame_undo;
    std::string newgame_redo;
    bool newgame_can_store_undo = false;

    std::unique_ptr<puzzles::GameParams> params;
    std::unique_ptr<puzzles::GameParams> curparams;

    /* `dr` must outlive `drawstate`. */
    std::unique_ptr<puzzles::DrawingState> dr;
    std::unique_ptr<puzzles::GameDrawState> drawstate;
    bool first_draw = true;
    std::unique_ptr<puzzles::GameUI> ui;

    std::unique_ptr<puzzles::GameState> oldstate;
    float anim_time = 0.0f;
    float anim_pos = 0.0f;
    float flash_time = 0.0f;
    float flash_pos = 0.0f;
    int dir = 0;

    bool timing = false;
    float elapsed = 0.0f;
    std::optional<std::string> laststatus;

    int pressed_mouse_button = 0;

    std::string be_prefs;

    int preferred_tilesize = 0;
    double preferred_tilesize_dpr = 1.0;
    int tilesize = 0;
    int winwidth = 0;
    int winheight = 0;

    void (*game_id_change_notify_function)(void *) = nullptr;
    void *game_id_change_notify_ctx = nullptr;

    bool one_key_shortcuts = true;
    bool dark_mode = false;
};

using MidendImpl = puzzles::Midend::Impl;

static void midend_serialise(MidendImpl *me,
                             void (*write)(void *ctx, const void *buf, int len),
                             void *wctx);
static void midend_new_game(MidendImpl *me);
static void midend_redraw(MidendImpl *me);
static void midend_stop_anim(MidendImpl *me);
static void midend_reset_tilesize(MidendImpl *me);
static const char *midend_solve(MidendImpl *me);

namespace {

/*
 * Forward declarations of internal helpers.
 */
const char *midend_deserialise_internal(
    MidendImpl *me, bool (*read)(void *ctx, void *buf, int len), void *rctx,
    const char *(*check)(void *ctx, MidendImpl *, const DeserialiseData *),
    void *cctx);
void midend_serialise_prefs(
    MidendImpl *me, puzzles::GameUI *ui,
    void (*write)(void *ctx, const void *buf, int len), void *wctx);
const char *midend_deserialise_prefs(
    MidendImpl *me, puzzles::GameUI *ui,
    bool (*read)(void *ctx, void *buf, int len), void *rctx);
config_item *midend_get_prefs(MidendImpl *me, puzzles::GameUI *ui);
void midend_set_prefs(MidendImpl *me, puzzles::GameUI *ui, config_item *all_prefs);
void midend_apply_prefs(MidendImpl *me, puzzles::GameUI *ui);

std::unique_ptr<puzzles::GameUI> make_temp_ui(const MidendImpl *me) {
    if (!me->states.empty() && me->states[0].state)
        return me->ourgame->new_ui(*me->states[0].state);
    const puzzles::GameState *volatile null_state = nullptr;
    return me->ourgame->new_ui(*null_state);
}

void midend_purge_states(MidendImpl *me) {
    if (static_cast<int>(me->states.size()) > me->statepos)
        me->states.resize(static_cast<std::size_t>(me->statepos));
    me->newgame_redo.clear();
}

void midend_free_game(MidendImpl *me) {
    me->states.clear();
    me->statepos = 0;
    me->drawstate.reset();
}

void midend_size_new_drawstate(MidendImpl *me) {
    /*
     * Don't even bother, if we haven't worked out our tile size
     * anyway yet.
     */
    if (me->tilesize > 0) {
        me->ourgame->compute_size(*me->params, me->tilesize, me->ui.get(),
                                  me->winwidth, me->winheight);
        if (me->drawstate) {
            me->ourgame->set_size(puzzles::Drawing(me->dr.get()), *me->drawstate,
                                  *me->params, me->tilesize);
        }
    }
}

/*
 * There is no one correct way to convert tilesizes between device
 * pixel ratios, because there's only a loosely-defined relationship
 * between tilesize and the actual size of a puzzle. We define this
 * function as the canonical conversion function so everything in the
 * midend will be consistent.
 */
int convert_tilesize(MidendImpl *me, int old_tilesize,
                     double old_dpr, double new_dpr) {
    if (new_dpr == old_dpr)
        return old_tilesize;

    auto defaults = me->ourgame->default_params();
    int x = 0, y = 0;
    me->ourgame->compute_size(*defaults, old_tilesize, me->ui.get(), x, y);
    x = static_cast<int>(x * (new_dpr / old_dpr));
    y = static_cast<int>(y * (new_dpr / old_dpr));

    int lo = 1, hi = 1;
    int rx = 0, ry = 0;
    do {
        hi *= 2;
        me->ourgame->compute_size(*defaults, hi, me->ui.get(), rx, ry);
    } while (rx <= x && ry <= y);

    while (hi - lo > 1) {
        int mid = (hi + lo) / 2;
        me->ourgame->compute_size(*defaults, mid, me->ui.get(), rx, ry);
        if (rx <= x && ry <= y)
            lo = mid;
        else
            hi = mid;
    }

    return lo;
}

std::string encode_params(const MidendImpl *me, const puzzles::GameParams &params, bool full) {
    std::string encoded = me->ourgame->encode_params(params, full);
    /* Assert that the params consist of printable ASCII containing
     * neither '#' nor ':'. */
    for (char c : encoded)
        assert(c >= 32 && c < 127 && c != '#' && c != ':');
    return encoded;
}

void midend_set_timer(MidendImpl *me) {
    me->timing = (me->ourgame->is_timed() && me->statepos > 0 &&
                  me->ourgame->timing_state(*me->states[me->statepos - 1].state,
                                            me->ui.get()));
    if (me->timing || me->flash_time > 0.0f || me->anim_time > 0.0f)
        activate_timer(me->fe);
    else
        deactivate_timer(me->fe);
}

struct NewgameUndoCheckCtx {
    bool refused = false;
};

const char *newgame_undo_deserialise_check(
    void *vctx, MidendImpl *me, const DeserialiseData *data) {
    auto *ctx = static_cast<NewgameUndoCheckCtx *>(vctx);

    /*
     * Undoing a New Game operation is only permitted if it doesn't
     * change the game parameters. We check both params and cparams,
     * to be as safe as possible.
     */
    if (encode_params(me, *me->params, true) !=
        encode_params(me, *data->params, true)) {
        ctx->refused = true;
        return "Undoing this new-game operation would change params";
    }

    if (encode_params(me, *me->curparams, true) !=
        encode_params(me, *data->cparams, true)) {
        ctx->refused = true;
        return "Undoing this new-game operation would change params";
    }

    return nullptr;
}

bool midend_undo_or_redo_newgame(MidendImpl *me, std::string &from_buf, std::string &to_buf) {
    std::string serbuf;
    midend_serialise(me, midend_serialise_buf_write, &serbuf);

    SerialiseBufReadCtx rctx{&from_buf, from_buf.size(), 0};
    NewgameUndoCheckCtx cctx;
    const char *deserialise_error = midend_deserialise_internal(
        me, midend_serialise_buf_read, &rctx,
        newgame_undo_deserialise_check, &cctx);
    if (cctx.refused)
        return false;

    assert(!deserialise_error);
    (void)deserialise_error;

    from_buf.clear();
    to_buf = std::move(serbuf);
    return true;
}

bool midend_undo(MidendImpl *me) {
    if (me->statepos > 1) {
        if (me->ui) {
            me->ourgame->changed_state(*me->ui,
                                       *me->states[me->statepos - 1].state,
                                       *me->states[me->statepos - 2].state);
        }
        me->statepos--;
        me->dir = -1;
        return true;
    } else if (!me->newgame_undo.empty()) {
        return midend_undo_or_redo_newgame(me, me->newgame_undo, me->newgame_redo);
    }
    return false;
}

bool midend_redo(MidendImpl *me) {
    if (me->statepos < static_cast<int>(me->states.size())) {
        if (me->ui) {
            me->ourgame->changed_state(*me->ui,
                                       *me->states[me->statepos - 1].state,
                                       *me->states[me->statepos].state);
        }
        me->statepos++;
        me->dir = +1;
        return true;
    } else if (!me->newgame_redo.empty()) {
        return midend_undo_or_redo_newgame(me, me->newgame_redo, me->newgame_undo);
    }
    return false;
}

void midend_finish_move(MidendImpl *me) {
    /*
     * We do not flash if the later of the two states is special.
     * This covers both forward Solve moves and backward (undone)
     * Restart moves.
     */
    const int nstates = static_cast<int>(me->states.size());
    if ((me->oldstate || me->statepos > 1) &&
        ((me->dir > 0 && !is_special(me->states[me->statepos - 1].movetype)) ||
         (me->dir < 0 && me->statepos < nstates &&
          !is_special(me->states[me->statepos].movetype)))) {
        const puzzles::GameState &prev = me->oldstate
            ? *me->oldstate
            : *me->states[me->statepos - 2].state;
        float flashtime = me->ourgame->flash_length(
            prev,
            *me->states[me->statepos - 1].state,
            me->oldstate ? me->dir : +1,
            me->ui.get());
        if (flashtime > 0.0f) {
            me->flash_pos = 0.0f;
            me->flash_time = flashtime;
        }
    }

    me->oldstate.reset();
    me->anim_pos = me->anim_time = 0.0f;
    me->dir = 0;

    midend_set_timer(me);
}

int midend_really_process_key(MidendImpl *me, int x, int y, int button) {
    auto oldstate = me->states[me->statepos - 1].state->clone();
    MoveType type = MoveType::Move;
    bool gottype = false;
    int ret = PKR_NO_EFFECT;

    if ((me->ourgame->flags() & STYLUS_SUPPORT) &&
        (IS_MOUSE_DOWN(STRIP_BUTTON_MODIFIERS(button)) ||
         IS_MOUSE_DRAG(STRIP_BUTTON_MODIFIERS(button)) ||
         IS_MOUSE_RELEASE(STRIP_BUTTON_MODIFIERS(button)))) {
#ifdef STYLUS_BASED
        button |= MOD_STYLUS;
#endif
    } else {
        button &= ~MOD_STYLUS;
    }

    puzzles::MoveResult mr = puzzles::MoveResult::none();
    if (!IS_UI_FAKE_KEY(button)) {
        mr = me->ourgame->interpret_move(
            *me->states[me->statepos - 1].state,
            me->ui.get(), *me->drawstate, x, y, button);
    }

    if (mr.kind == puzzles::MoveResult::Kind::None ||
        mr.kind == puzzles::MoveResult::Kind::Unused) {
        if ((me->one_key_shortcuts && (button == 'n' || button == 'N')) ||
            button == '\x0E' || button == UI_NEWGAME) {
            midend_new_game(me);
            midend_redraw(me);
            return PKR_SOME_EFFECT; /* never animate */
        } else if ((me->one_key_shortcuts && (button == 'u' || button == 'U')) ||
                   button == '*' || button == '\x1A' || button == '\x1F' ||
                   button == UI_UNDO) {
            midend_stop_anim(me);
            type = me->states[me->statepos - 1].movetype;
            gottype = true;
            if (!midend_undo(me))
                return PKR_NO_EFFECT;
            ret = PKR_SOME_EFFECT;
        } else if ((me->one_key_shortcuts && (button == 'r' || button == 'R')) ||
                   button == '#' || button == '\x12' || button == '\x19' ||
                   button == UI_REDO) {
            midend_stop_anim(me);
            if (!midend_redo(me))
                return PKR_NO_EFFECT;
            ret = PKR_SOME_EFFECT;
        } else if ((button == '\x13' || button == UI_SOLVE) &&
                   me->ourgame->can_solve()) {
            ret = PKR_SOME_EFFECT;
            if (midend_solve(me))
                return ret;
        } else if ((me->one_key_shortcuts && (button == 'q' || button == 'Q')) ||
                   button == '\x11' || button == UI_QUIT) {
            return PKR_QUIT;
        } else {
            return PKR_UNUSED;
        }
    } else if (mr.kind == puzzles::MoveResult::Kind::NoEffect) {
        return PKR_NO_EFFECT;
    } else {
        ret = PKR_SOME_EFFECT;
        if (mr.kind == puzzles::MoveResult::Kind::UiUpdate) {
            midend_redraw(me);
            midend_set_timer(me);
            return ret;
        }

        assert_printable_ascii(mr.move_str);
        auto s = me->ourgame->execute_move(
            *me->states[me->statepos - 1].state, mr.move_str);
        assert(s != nullptr);
        if (!s)
            return ret;

        midend_stop_anim(me);
        midend_purge_states(me);
        me->states.push_back({std::move(s), std::move(mr.move_str), MoveType::Move});
        me->statepos = static_cast<int>(me->states.size());
        me->dir = +1;
        if (me->ui) {
            me->ourgame->changed_state(*me->ui,
                                       *me->states[me->statepos - 2].state,
                                       *me->states[me->statepos - 1].state);
        }
    }

    if (!gottype)
        type = me->states[me->statepos - 1].movetype;

    /*
     * See if this move requires an animation.
     */
    float anim_time = 0.0f;
    if (is_special(type) && !(type == MoveType::Solve &&
                              (me->ourgame->flags() & SOLVE_ANIMATES))) {
        anim_time = 0.0f;
    } else {
        anim_time = me->ourgame->anim_length(
            *oldstate,
            *me->states[me->statepos - 1].state,
            me->dir, me->ui.get());
    }

    me->oldstate = std::move(oldstate);
    if (anim_time > 0.0f) {
        me->anim_time = anim_time;
    } else {
        me->anim_time = 0.0f;
        midend_finish_move(me);
    }
    me->anim_pos = 0.0f;

    midend_redraw(me);
    midend_set_timer(me);

    return ret;
}

char *preset_menu_add_from_user_env(
    MidendImpl *me, puzzles::PresetMenu *menu, char *p, bool top_level) {
    while (*p) {
        char *name = p;
        while (*p && *p != ':') p++;
        if (*p) *p++ = '\0';
        char *val = p;
        while (*p && *p != ':') p++;
        if (*p) *p++ = '\0';

        if (std::strcmp(val, "#") == 0) {
            if (*name) {
                puzzles::PresetMenu *submenu = menu->add_submenu(name);
                p = preset_menu_add_from_user_env(me, submenu, p, false);
            } else {
                if (!top_level)
                    return p;
            }
            continue;
        }

        auto preset = me->ourgame->default_params();
        me->ourgame->decode_params(*preset, val);

        if (me->ourgame->validate_params(*preset, true))
            continue; /* Drop this one from the list. */

        menu->add_preset(name, std::move(preset));
    }

    return p;
}

void preset_menu_alloc_ids(int &next_id, puzzles::PresetMenu *menu) {
    for (auto &entry : menu->entries)
        entry.id = next_id++;
    for (auto &entry : menu->entries) {
        if (entry.submenu)
            preset_menu_alloc_ids(next_id, entry.submenu.get());
    }
}

void preset_menu_encode_params(MidendImpl *me, puzzles::PresetMenu *menu) {
    for (auto &entry : menu->entries) {
        if (entry.params) {
            me->encoded_presets[entry.id] =
                encode_params(me, *entry.params, true);
        } else if (entry.submenu) {
            preset_menu_encode_params(me, entry.submenu.get());
        }
    }
}

const char *midend_game_id_int(MidendImpl *me, const char *id, DefMode defmode) {
    std::optional<std::string> par;
    const char *desc = std::strchr(id, ':');
    const char *seed = std::strchr(id, '#');

    if (desc && (!seed || desc < seed)) {
        par.emplace(id, static_cast<std::size_t>(desc - id));
        desc++;
        seed = nullptr;
    } else if (seed && (!desc || seed < desc)) {
        par.emplace(id, static_cast<std::size_t>(seed - id));
        seed++;
        desc = nullptr;
    } else {
        if (defmode == DefMode::Seed) {
            seed = id;
            desc = nullptr;
        } else if (defmode == DefMode::Desc) {
            desc = id;
            seed = nullptr;
        } else {
            par.emplace(id);
            seed = desc = nullptr;
        }
    }

    /*
     * We must be reasonably careful here not to modify anything in
     * `me` until we have finished validating things. This function
     * must either return an error and do nothing to the midend, or
     * return success and do everything; nothing in between is
     * acceptable.
     */
    std::unique_ptr<puzzles::GameParams> newcurparams;
    std::unique_ptr<puzzles::GameParams> newparams;

    if (par.has_value()) {
        if (desc)
            newcurparams = me->params->clone();
        else
            newcurparams = me->ourgame->default_params();

        me->ourgame->decode_params(*newcurparams, *par);
        if (const char *error = me->ourgame->validate_params(*newcurparams, desc == nullptr))
            return error;

        /*
         * Now filter only the persistent parts of this state into
         * the long-term params structure, unless we've _only_
         * received a params string in which case the whole lot is
         * persistent.
         */
        if (seed || desc) {
            newparams = me->params->clone();
            std::string tmpstr = encode_params(me, *newcurparams, false);
            me->ourgame->decode_params(*newparams, tmpstr);
        } else {
            newparams = newcurparams->clone();
        }
    }

    const puzzles::GameParams &params_for_desc = newparams ? *newparams : *me->params;
    if (desc) {
        if (const char *error = me->ourgame->validate_desc(params_for_desc, desc))
            return error;
    }

    /*
     * Now we've got past all possible error points. Update the
     * midend itself.
     */
    if (par.has_value()) {
        me->params = std::move(newparams);
        me->curparams = std::move(newcurparams);
    }

    me->desc.reset();
    me->privdesc.reset();
    me->seedstr.reset();

    if (desc) {
        me->desc = desc;
        me->genmode = GenMode::GotDesc;
        me->aux_info.reset();
    }

    if (seed) {
        me->seedstr = seed;
        me->genmode = GenMode::GotSeed;
    }

    me->newgame_can_store_undo = false;

    return nullptr;
}

/*
 * Internal version of midend_deserialise, taking an extra check
 * function to be called just before beginning to install things in
 * the midend.
 *
 * Like midend_deserialise proper, this function returns nullptr on
 * success, or an error message.
 */
const char *midend_deserialise_internal(
    MidendImpl *me, bool (*read)(void *ctx, void *buf, int len), void *rctx,
    const char *(*check)(void *ctx, MidendImpl *, const DeserialiseData *),
    void *cctx) {
    DeserialiseData data;
    int gotstates = 0;
    bool started = false;

    /* Initially all errors give the same report */
    const char *ret = "Data does not appear to be a saved game file";

    /*
     * Loop round and round reading one key/value pair at a time
     * from the serialised stream, until we have enough game states
     * to finish.
     */
    while (data.nstates <= 0 || data.statepos < 0 ||
           gotstates < data.nstates - 1) {
        char key[9], c;

        do {
            if (!read(rctx, key, 1))
                return ret; /* unexpected EOF */
        } while (key[0] == '\r' || key[0] == '\n');

        if (!read(rctx, key + 1, 8))
            return ret; /* unexpected EOF */

        if (key[8] != ':') {
            if (started)
                ret = "Data was incorrectly formatted for a saved game file";
            return ret;
        }
        std::size_t keylen = std::strcspn(key, ": ");
        assert(keylen <= 8);
        key[keylen] = '\0';

        int len = 0;
        while (true) {
            if (!read(rctx, &c, 1))
                return ret; /* unexpected EOF */

            if (c == ':') {
                break;
            } else if (c >= '0' && c <= '9' && len < (INT_MAX - 10) / 10) {
                len = (len * 10) + (c - '0');
            } else {
                if (started)
                    ret = "Data was incorrectly formatted for a saved game file";
                return ret;
            }
        }

        std::string val(static_cast<std::size_t>(len), '\0');
        if (len > 0 && !read(rctx, val.data(), len))
            return ret; /* unexpected EOF */

        /* Validate that all values (apart from SEED) are printable ASCII. */
        if (std::strcmp(key, "SEED") != 0 && !is_printable_ascii(val))
            return "Forbidden characters in saved game file";

        if (!started) {
            if (std::strcmp(key, "SAVEFILE") != 0 || val != SERIALISE_MAGIC)
                return ret;
            /* Now most errors are this one, unless otherwise specified */
            ret = "Saved data ended unexpectedly";
            started = true;
        } else {
            if (std::strcmp(key, "VERSION") == 0) {
                if (val != SERIALISE_VERSION)
                    return "Cannot handle this version of the saved game file format";
            } else if (std::strcmp(key, "GAME") == 0) {
                if (val != me->ourgame->name())
                    return "Save file is from a different game";
            } else if (std::strcmp(key, "PARAMS") == 0) {
                data.parstr = std::move(val);
            } else if (std::strcmp(key, "CPARAMS") == 0) {
                data.cparstr = std::move(val);
            } else if (std::strcmp(key, "HEXSEED") == 0) {
                int blen = static_cast<int>(val.size()) / 2;
                unsigned char *tmp = hex2bin(val.c_str(), blen);
                data.seed.emplace(reinterpret_cast<const char *>(tmp),
                                  static_cast<std::size_t>(blen));
                delete[] tmp;
            } else if (std::strcmp(key, "SEED") == 0) {
                data.seed = std::move(val);
            } else if (std::strcmp(key, "DESC") == 0) {
                data.desc = std::move(val);
            } else if (std::strcmp(key, "PRIVDESC") == 0) {
                data.privdesc = std::move(val);
            } else if (std::strcmp(key, "AUXINFO") == 0) {
                int blen = static_cast<int>(val.size()) / 2;
                unsigned char *tmp = hex2bin(val.c_str(), blen);
                obfuscate_bitmap(tmp, blen * 8, true);
                data.auxinfo.emplace(reinterpret_cast<const char *>(tmp),
                                     static_cast<std::size_t>(blen));
                delete[] tmp;
            } else if (std::strcmp(key, "UI") == 0) {
                data.uistr = std::move(val);
            } else if (std::strcmp(key, "TIME") == 0) {
                data.elapsed = static_cast<float>(std::atof(val.c_str()));
            } else if (std::strcmp(key, "NSTATES") == 0) {
                if (!data.states.empty())
                    return "Two state counts provided in save file";
                data.nstates = std::atoi(val.c_str());
                if (data.nstates <= 0)
                    return "Number of states in save file was negative";
                data.states.resize(static_cast<std::size_t>(data.nstates));
            } else if (std::strcmp(key, "STATEPOS") == 0) {
                data.statepos = std::atoi(val.c_str());
            } else if (std::strcmp(key, "MOVE") == 0 ||
                       std::strcmp(key, "SOLVE") == 0 ||
                       std::strcmp(key, "RESTART") == 0) {
                if (data.states.empty())
                    return "No state count provided in save file";
                if (data.statepos < 0)
                    return "No game position provided in save file";
                gotstates++;
                assert(gotstates < data.nstates);
                if (std::strcmp(key, "MOVE") == 0)
                    data.states[gotstates].movetype = MoveType::Move;
                else if (std::strcmp(key, "SOLVE") == 0)
                    data.states[gotstates].movetype = MoveType::Solve;
                else
                    data.states[gotstates].movetype = MoveType::Restart;
                data.states[gotstates].movestr = std::move(val);
            }
        }
    }

    data.params = me->ourgame->default_params();
    if (!data.parstr)
        return "Long-term parameters in save file are missing";
    me->ourgame->decode_params(*data.params, *data.parstr);
    if (me->ourgame->validate_params(*data.params, true))
        return "Long-term parameters in save file are invalid";

    data.cparams = me->ourgame->default_params();
    if (!data.cparstr)
        return "Short-term parameters in save file are missing";
    me->ourgame->decode_params(*data.cparams, *data.cparstr);
    if (me->ourgame->validate_params(*data.cparams, false))
        return "Short-term parameters in save file are invalid";

    if (data.seed && me->ourgame->validate_params(*data.cparams, true)) {
        /*
         * The seed's no use with this version, but we can perfectly
         * well use the rest of the data.
         */
        data.seed.reset();
    }

    if (!data.desc)
        return "Game description in save file is missing";
    if (me->ourgame->validate_desc(*data.cparams, *data.desc))
        return "Game description in save file is invalid";

    if (data.privdesc && me->ourgame->validate_desc(*data.cparams, *data.privdesc))
        return "Game private description in save file is invalid";

    if (data.statepos < 1 || data.statepos > data.nstates)
        return "Game position in save file is out of range";

    if (data.states.empty())
        return "No state count provided in save file";

    if (data.privdesc) {
        data.states[0].state = me->ourgame->new_game(me->owner, *data.cparams, *data.privdesc);
        if (me->ourgame->has_public_desc())
            me->ourgame->set_public_desc(*data.states[0].state, *data.desc);
    } else {
        data.states[0].state = me->ourgame->new_game(me->owner, *data.cparams, *data.desc);
    }

    for (int i = 1; i < data.nstates; ++i) {
        assert(data.states[i].movetype != MoveType::NewGame);
        switch (data.states[i].movetype) {
          case MoveType::Move:
          case MoveType::Solve:
            data.states[i].state = me->ourgame->execute_move(
                *data.states[i - 1].state, data.states[i].movestr);
            if (!data.states[i].state)
                return "Save file contained an invalid move";
            break;
          case MoveType::Restart:
            if (me->ourgame->validate_desc(*data.cparams, data.states[i].movestr))
                return "Save file contained an invalid restart move";
            data.states[i].state = me->ourgame->new_game(
                me->owner, *data.cparams, data.states[i].movestr);
            break;
          case MoveType::NewGame:
            break;
        }
    }

    data.ui = me->ourgame->new_ui(*data.states[0].state);
    midend_apply_prefs(me, data.ui.get());
    if (data.uistr && data.ui) {
        me->ourgame->decode_ui(*data.ui, *data.uistr,
                               *data.states[data.statepos - 1].state);
    }

    /*
     * Run the externally provided check function, and abort if it
     * returns an error message.
     */
    if (check) {
        if (const char *err = check(cctx, me, &data))
            return err;
    }

    /*
     * Now we've run out of possible error conditions, so we're
     * ready to install the deserialised data into the midend.
     */
    me->desc = std::move(data.desc);
    me->privdesc = std::move(data.privdesc);
    me->seedstr = std::move(data.seed);
    me->aux_info = std::move(data.auxinfo);
    me->genmode = GenMode::GotNothing;

    me->states = std::move(data.states);
    me->statepos = data.statepos;

    me->newgame_undo.clear();
    me->newgame_redo.clear();

    me->params = std::move(data.params);
    me->curparams = std::move(data.cparams);

    me->oldstate.reset();
    me->anim_time = me->anim_pos = me->flash_time = me->flash_pos = 0.0f;
    me->dir = 0;

    me->ui = std::move(data.ui);
    me->elapsed = data.elapsed;
    me->pressed_mouse_button = 0;

    midend_set_timer(me);

    me->drawstate = me->ourgame->new_drawstate(
        puzzles::Drawing(me->dr.get()), *me->states[me->statepos - 1].state);
    me->first_draw = true;
    midend_size_new_drawstate(me);

    if (me->game_id_change_notify_function)
        me->game_id_change_notify_function(me->game_id_change_notify_ctx);

    return nullptr; /* success! */
}

void midend_apply_prefs(MidendImpl *me, puzzles::GameUI *ui) {
    SerialiseBufReadCtx rctx{&me->be_prefs, me->be_prefs.size(), 0};
    const char *err = midend_deserialise_prefs(
        me, ui, midend_serialise_buf_read, &rctx);
    /* This should have come from our own serialise function, so
     * it should never be invalid. */
    assert(!err && "Bad internal serialisation of preferences");
    (void)err;
}

config_item *midend_get_prefs(MidendImpl *me, puzzles::GameUI *ui) {
    std::vector<puzzles::ConfigField> fields;
    fields.push_back(puzzles::ConfigField::boolean(
        "Keyboard shortcuts without Ctrl", me->one_key_shortcuts,
        "one-key-shortcuts"));

    if (me->ourgame->has_prefs()) {
        std::vector<puzzles::ConfigField> be_fields;
        if (ui) {
            be_fields = me->ourgame->get_prefs(*ui);
        } else if (me->ui) {
            be_fields = me->ourgame->get_prefs(*me->ui);
        } else {
            auto tmp_ui = make_temp_ui(me);
            if (tmp_ui)
                be_fields = me->ourgame->get_prefs(*tmp_ui);
        }
        for (auto &f : be_fields)
            fields.push_back(std::move(f));
    }

    return puzzles::detail::to_c_config(fields);
}

void midend_set_prefs(MidendImpl *me, puzzles::GameUI *ui, config_item *all_prefs) {
    me->one_key_shortcuts = all_prefs[0].u.boolean.bval;

    std::unique_ptr<puzzles::GameUI> tmpui;
    if (me->ourgame->has_prefs()) {
        if (!ui) {
            tmpui = make_temp_ui(me);
            ui = tmpui.get();
        }
        if (ui)
            me->ourgame->set_prefs(*ui, puzzles::detail::from_c_config(all_prefs + 1));
    }

    me->be_prefs.clear();
    midend_serialise_prefs(me, ui, midend_serialise_buf_write, &me->be_prefs);
}

void midend_serialise_prefs(
    MidendImpl *me, puzzles::GameUI *ui,
    void (*write)(void *ctx, const void *buf, int len), void *wctx) {
    std::unique_ptr<config_item, ConfigDeleter> cfg(midend_get_prefs(me, ui));
    assert(cfg != nullptr);

    for (int i = 0; cfg.get()[i].type != C_END; ++i) {
        config_item *it = &cfg.get()[i];

        /* Expect keywords to be made up only of simple characters */
        assert(it->kw[std::strspn(it->kw, "abcdefghijklmnopqrstuvwxyz-")] == '\0');

        write(wctx, it->kw, static_cast<int>(std::strlen(it->kw)));
        write(wctx, "=", 1);

        switch (it->type) {
          case C_BOOLEAN:
            if (it->u.boolean.bval)
                write(wctx, "true", 4);
            else
                write(wctx, "false", 5);
            break;
          case C_STRING: {
            const char *p = it->u.string.sval;
            while (*p) {
                char c = *p++;
                write(wctx, &c, 1);
                if (c == '\n')
                    write(wctx, " ", 1);
            }
            break;
          }
          case C_CHOICES: {
            int n = it->u.choices.selected;
            const char *p = it->u.choices.choicekws;
            char sepstr[2] = {*p++, '\0'};

            while (n > 0) {
                const char *q = std::strchr(p, sepstr[0]);
                assert(q != nullptr && "Value out of range in C_CHOICES");
                p = q + 1;
                n--;
            }

            write(wctx, p, static_cast<int>(std::strcspn(p, sepstr)));
            break;
          }
        }

        write(wctx, "\n", 1);
    }
}

const char *midend_deserialise_prefs(
    MidendImpl *me, puzzles::GameUI *ui,
    bool (*read)(void *ctx, void *buf, int len), void *rctx) {
    std::unique_ptr<config_item, ConfigDeleter> cfg(midend_get_prefs(me, ui));
    std::string buf;
    const char *errmsg = nullptr;
    char read_char = '\0';
    char ungot_char = '\0';
    bool have_ungot_a_char = false;
    bool eof = false;

    while (!eof) {
        if (have_ungot_a_char) {
            read_char = ungot_char;
            have_ungot_a_char = false;
        } else {
            if (!read(rctx, &read_char, 1))
                break; /* EOF at line start == success */
        }

        if (read_char == '#' || read_char == '\n') {
            /* Skip comment or blank line */
            while (read_char != '\n') {
                if (!read(rctx, &read_char, 1)) {
                    eof = true;
                    break;
                }
            }
            continue;
        }

        buf.clear();
        while (true) {
            buf.push_back(read_char);
            if (!read(rctx, &read_char, 1)) {
                errmsg = "Partial line at end of preferences file";
                break;
            }
            if (read_char == '\n') {
                errmsg = "Expected '=' after keyword";
                break;
            }
            if (read_char == '=')
                break;
        }
        if (errmsg)
            break;

        config_item *it = nullptr;
        for (int i = 0; cfg.get()[i].type != C_END; ++i) {
            if (buf == cfg.get()[i].kw)
                it = &cfg.get()[i];
        }

        buf.clear();
        while (true) {
            if (!read(rctx, &read_char, 1)) {
                eof = true;
                break;
            } else if (read_char == '\n') {
                if (read(rctx, &read_char, 1)) {
                    if (read_char == ' ') {
                        buf.push_back('\n');
                        continue;
                    } else {
                        ungot_char = read_char;
                        have_ungot_a_char = true;
                        break;
                    }
                } else {
                    eof = true;
                    break;
                }
            } else {
                buf.push_back(read_char);
            }
        }

        if (!it) {
            /* Tolerate unknown keywords from other versions of the game. */
            continue;
        }

        switch (it->type) {
          case C_BOOLEAN:
            if (buf == "true")
                it->u.boolean.bval = true;
            else if (buf == "false")
                it->u.boolean.bval = false;
            else
                errmsg = "Value for boolean was not 'true' or 'false'";
            break;
          case C_STRING:
            delete[] it->u.string.sval;
            it->u.string.sval = puzzles::detail::dup_std_string(buf);
            break;
          case C_CHOICES: {
            int n = 0;
            bool found = false;
            const char *p = it->u.choices.choicekws;
            char sepstr[2] = {*p, '\0'};

            while (*p++) {
                std::size_t len = std::strcspn(p, sepstr);
                if (buf.size() == len && std::memcmp(p, buf.data(), len) == 0) {
                    it->u.choices.selected = n;
                    found = true;
                    break;
                }
                p += len;
                n++;
            }

            if (!found)
                errmsg = "Invalid value for enumeration";
            break;
          }
        }
        if (errmsg)
            break;
    }

    if (!errmsg)
        midend_set_prefs(me, ui, cfg.get());

    return errmsg;
}

} // namespace


static void midend_reset_tilesize(MidendImpl *me) {
    me->preferred_tilesize = me->ourgame->preferred_tilesize();
    me->preferred_tilesize_dpr = 1.0;

    /*
     * Allow an environment-based override for the default tile
     * size by defining a variable along the lines of
     * `NET_TILESIZE=15'.
     */
    std::string env_name = make_env_name(me->ourgame->name(), "_TILESIZE");
    int ts = 0;
    if (const char *e = std::getenv(env_name.c_str());
        e && std::sscanf(e, "%d", &ts) == 1 && ts > 0) {
        me->preferred_tilesize = ts;
    }
}


static const game *midend_which_game(MidendImpl *me) {
    return me->ourgame;
}


static void midend_size(MidendImpl *me, int *x, int *y, bool user_size,
                 double device_pixel_ratio) {
    /*
     * We can't set the size on the same drawstate twice. So if
     * we've already sized one drawstate, we must throw it away and
     * create a new one.
     */
    if (me->drawstate && me->tilesize > 0) {
        me->drawstate = me->ourgame->new_drawstate(
            puzzles::Drawing(me->dr.get()), *me->states[0].state);
        me->first_draw = true;
    }

    int lo = 1, hi = 1;
    int rx = 0, ry = 0;

    if (user_size) {
        do {
            hi *= 2;
            me->ourgame->compute_size(*me->params, hi, me->ui.get(), rx, ry);
        } while (rx <= *x && ry <= *y);
    } else {
        hi = convert_tilesize(me, me->preferred_tilesize,
                              me->preferred_tilesize_dpr,
                              device_pixel_ratio) + 1;
    }

    while (hi - lo > 1) {
        int mid = (hi + lo) / 2;
        me->ourgame->compute_size(*me->params, mid, me->ui.get(), rx, ry);
        if (rx <= *x && ry <= *y)
            lo = mid;
        else
            hi = mid;
    }

    me->tilesize = lo;
    if (user_size) {
        /* If the user requested a change in size, make it permanent. */
        me->preferred_tilesize = me->tilesize;
        me->preferred_tilesize_dpr = device_pixel_ratio;
    }
    midend_size_new_drawstate(me);
    *x = me->winwidth;
    *y = me->winheight;
}

static int midend_tilesize(MidendImpl *me) {
    return me->tilesize;
}

static void midend_set_params(MidendImpl *me, game_params *params) {
    me->params = params->clone();
}

static game_params *midend_get_params(MidendImpl *me) {
    return me->params->clone().release();
}

static void midend_force_redraw(MidendImpl *me) {
    me->drawstate = me->ourgame->new_drawstate(
        puzzles::Drawing(me->dr.get()), *me->states[0].state);
    me->first_draw = true;
    midend_size_new_drawstate(me);
    midend_redraw(me);
}

static void midend_new_game(MidendImpl *me) {
    me->newgame_undo.clear();
    if (me->newgame_can_store_undo) {
        /*
         * Serialise the whole of the game that we're about to
         * supersede, so that the 'New Game' action can be undone
         * later.
         */
        midend_purge_states(me);
        midend_serialise(me, midend_serialise_buf_write, &me->newgame_undo);
    }

    midend_stop_anim(me);
    midend_free_game(me);

    assert(me->states.empty());

    if (me->genmode == GenMode::GotDesc) {
        me->genmode = GenMode::GotNothing;
    } else {
        if (me->genmode == GenMode::GotSeed) {
            me->genmode = GenMode::GotNothing;
        } else {
            /*
             * Generate a new random seed. 15 digits comes to about
             * 48 bits, which should be more than enough.
             */
            std::string newseed(15, '0');
            newseed[0] = static_cast<char>('1' + me->random->upto(9));
            for (std::size_t i = 1; i < 15; ++i)
                newseed[i] = static_cast<char>('0' + me->random->upto(10));
            me->seedstr = std::move(newseed);
            me->curparams = me->params->clone();
        }

        me->desc.reset();
        me->privdesc.reset();
        me->aux_info.reset();

        puzzles::RandomState rs(me->seedstr->c_str(), static_cast<int>(me->seedstr->size()));
        me->desc = me->ourgame->new_desc(
            *me->curparams, puzzles::Random(rs),
            me->aux_info, me->dr != nullptr);
        assert_printable_ascii(*me->desc);
        me->privdesc.reset();
    }

    auto init_state = me->ourgame->new_game(me->owner, *me->params, *me->desc);

    /*
     * As part of our commitment to self-testing, test the aux
     * string to make sure nothing ghastly went wrong.
     */
    if (me->ourgame->can_solve() && me->aux_info) {
        const char *msg = nullptr;
        auto movestr = me->ourgame->solve(*init_state, *init_state,
                                          me->aux_info->c_str(), &msg);
        assert(movestr.has_value() && !msg);
        auto s = me->ourgame->execute_move(*init_state, *movestr);
        assert(s != nullptr);
    }

    me->states.push_back({std::move(init_state), {}, MoveType::NewGame});
    me->statepos = 1;
    me->drawstate = me->ourgame->new_drawstate(
        puzzles::Drawing(me->dr.get()), *me->states[0].state);
    me->first_draw = true;
    midend_size_new_drawstate(me);
    me->elapsed = 0.0f;
    me->flash_pos = me->flash_time = 0.0f;
    me->anim_pos = me->anim_time = 0.0f;
    me->ui = me->ourgame->new_ui(*me->states[0].state);
    midend_apply_prefs(me, me->ui.get());
    midend_set_timer(me);
    me->pressed_mouse_button = 0;

    if (me->game_id_change_notify_function)
        me->game_id_change_notify_function(me->game_id_change_notify_ctx);

    me->newgame_can_store_undo = true;
}

static const char *midend_load_prefs(
    MidendImpl *me, bool (*read)(void *ctx, void *buf, int len), void *rctx) {
    return midend_deserialise_prefs(me, nullptr, read, rctx);
}

static void midend_save_prefs(MidendImpl *me,
                       void (*write)(void *ctx, const void *buf, int len),
                       void *wctx) {
    midend_serialise_prefs(me, nullptr, write, wctx);
}

static bool midend_can_undo(MidendImpl *me) {
    return me->statepos > 1 || !me->newgame_undo.empty();
}

static bool midend_can_redo(MidendImpl *me) {
    return me->statepos < static_cast<int>(me->states.size()) || !me->newgame_redo.empty();
}

static void midend_stop_anim(MidendImpl *me) {
    if (me->oldstate || me->anim_time != 0.0f) {
        midend_finish_move(me);
        midend_redraw(me);
    }
}

static void midend_restart_game(MidendImpl *me) {
    assert(me->statepos >= 1);
    if (me->statepos == 1)
        return; /* no point doing anything at all! */

    /*
     * During restart, we reconstruct the game from the (public)
     * game description rather than from states[0], because that
     * way Mines gets slightly more sensible behaviour (restart
     * goes to _after_ the first click so you don't have to
     * remember where you clicked).
     */
    auto s = me->ourgame->new_game(me->owner, *me->params, *me->desc);

    midend_stop_anim(me);
    midend_purge_states(me);
    me->states.push_back({std::move(s), *me->desc, MoveType::Restart});
    me->statepos = static_cast<int>(me->states.size());
    if (me->ui) {
        me->ourgame->changed_state(*me->ui,
                                   *me->states[me->statepos - 2].state,
                                   *me->states[me->statepos - 1].state);
    }
    me->flash_pos = me->flash_time = 0.0f;
    midend_finish_move(me);
    midend_redraw(me);
    midend_set_timer(me);
}

static int midend_process_key(MidendImpl *me, int x, int y, int button) {
    int ret = PKR_UNUSED;
    int stylus = button & MOD_STYLUS;
    button &= ~MOD_STYLUS;

    if (IS_MOUSE_DRAG(button) || IS_MOUSE_RELEASE(button)) {
        if (me->pressed_mouse_button) {
            stylus = me->pressed_mouse_button & MOD_STYLUS;
            if (IS_MOUSE_DRAG(button)) {
                button = static_cast<int>(STRIP_BUTTON_MODIFIERS(me->pressed_mouse_button)) +
                         (LEFT_DRAG - LEFT_BUTTON);
            } else {
                button = static_cast<int>(STRIP_BUTTON_MODIFIERS(me->pressed_mouse_button)) +
                         (LEFT_RELEASE - LEFT_BUTTON);
            }
        } else {
            return ret; /* ignore it */
        }
    } else if (IS_MOUSE_DOWN(button) && me->pressed_mouse_button) {
        /*
         * If the new button has lower priority than the old one,
         * don't bother doing this.
         */
        if (me->ourgame->flags() &
            BUTTON_BEATS((me->pressed_mouse_button & ~MOD_STYLUS), button)) {
            return ret; /* just ignore it */
        }

        /*
         * Fabricate a button-up for the previously pressed button.
         */
        int ret2 = midend_really_process_key(
            me, x, y, me->pressed_mouse_button + (LEFT_RELEASE - LEFT_BUTTON));
        ret = std::min(ret, ret2);
    }

    /* Canonicalise CTRL+ASCII. */
    if ((button & MOD_CTRL) &&
        STRIP_BUTTON_MODIFIERS(button) >= 0x40 &&
        STRIP_BUTTON_MODIFIERS(button) < 0x80) {
        button = button & (0x1f | (MOD_MASK & ~MOD_CTRL));
    }
    /* Special handling to make CTRL+SHFT+Z into REDO. */
    if ((button & (~MOD_MASK | MOD_SHFT)) == (MOD_SHFT | '\x1A'))
        button = UI_REDO;
    /* interpret_move() expects CTRL and SHFT only on cursor keys and TAB. */
    if (!IS_CURSOR_MOVE(STRIP_BUTTON_MODIFIERS(button))) {
        if ((button & MOD_CTRL) && STRIP_BUTTON_MODIFIERS(button) >= 0x20)
            return PKR_UNUSED;
        if (STRIP_BUTTON_MODIFIERS(button) != '\t')
            button &= ~(MOD_CTRL | MOD_SHFT);
    }
    /* interpret_move() expects NUM_KEYPAD only on numbers. */
    if (STRIP_BUTTON_MODIFIERS(button) < '0' ||
        STRIP_BUTTON_MODIFIERS(button) > '9') {
        button &= ~MOD_NUM_KEYPAD;
    }
    /* Translate keyboard presses to cursor selection. */
    if (button == '\n' || button == '\r')
        button = CURSOR_SELECT;
    if (button == ' ')
        button = CURSOR_SELECT2;
    /* Normalise both backspace characters (8 and 127) to \b. */
    if (button == '\177')
        button = '\b';

    /* Send on the event we originally received. */
    int ret2 = midend_really_process_key(me, x, y, button | stylus);
    ret = std::min(ret, ret2);

    /* Update the currently pressed button. */
    if (IS_MOUSE_RELEASE(button))
        me->pressed_mouse_button = 0;
    else if (IS_MOUSE_DOWN(button))
        me->pressed_mouse_button = button | stylus;

    return ret;
}

static key_label *midend_request_keys(MidendImpl *me, int *n) {
    key_label *keys = nullptr;
    int nkeys = 0;

    if (me->ourgame->has_request_keys()) {
        auto vec = me->ourgame->request_keys(*me->params);
        nkeys = static_cast<int>(vec.size());
        if (nkeys > 0) {
            keys = new key_label[nkeys]{};
            for (int i = 0; i < nkeys; ++i) {
                keys[i].button = vec[i].button;
                if (vec[i].label.has_value())
                    keys[i].label = puzzles::detail::dup_std_string(*vec[i].label);
                else
                    keys[i].label = button2label(vec[i].button);
            }
        }
    }

    if (n)
        *n = nkeys;

    return keys;
}

static const char *midend_current_key_label(MidendImpl *me, int button) {
    assert(IS_CURSOR_SELECT(button));
    if (!me->ui || me->statepos <= 0)
        return "";
    return me->ourgame->current_key_label(
        *me->ui, *me->states[me->statepos - 1].state, button);
}

static void midend_redraw(MidendImpl *me) {
    assert(me->dr != nullptr);

    if (me->statepos > 0 && me->drawstate) {
        bool first_draw = me->first_draw;
        me->first_draw = false;

        puzzles::Drawing dr(me->dr.get());
        auto guard = dr.scoped_draw();

        if (first_draw)
            dr.rect(0, 0, me->winwidth, me->winheight, 0);

        if (me->oldstate && me->anim_time > 0.0f && me->anim_pos < me->anim_time) {
            assert(me->dir != 0);
            me->ourgame->redraw(dr, *me->drawstate, me->oldstate.get(),
                                *me->states[me->statepos - 1].state, me->dir,
                                me->ui.get(), me->anim_pos, me->flash_pos);
        } else {
            me->ourgame->redraw(dr, *me->drawstate, nullptr,
                                *me->states[me->statepos - 1].state, +1,
                                me->ui.get(), 0.0f, me->flash_pos);
        }

        if (first_draw)
            dr.update(0, 0, me->winwidth, me->winheight);
    }
}

static void midend_freeze_timer(MidendImpl *me, float tprop) {
    me->anim_pos = me->anim_time * tprop;
    midend_redraw(me);
    deactivate_timer(me->fe);
}

static void midend_timer(MidendImpl *me, float tplus) {
    bool need_redraw = (me->anim_time > 0.0f || me->flash_time > 0.0f);

    me->anim_pos += tplus;
    if (me->anim_pos >= me->anim_time || me->anim_time == 0.0f || !me->oldstate) {
        if (me->anim_time > 0.0f)
            midend_finish_move(me);
    }

    me->flash_pos += tplus;
    if (me->flash_pos >= me->flash_time || me->flash_time == 0.0f)
        me->flash_pos = me->flash_time = 0.0f;

    if (need_redraw)
        midend_redraw(me);

    if (me->timing) {
        float oldelapsed = me->elapsed;
        me->elapsed += tplus;
        if (static_cast<int>(oldelapsed) != static_cast<int>(me->elapsed)) {
            me->dr->status_bar(
                me->laststatus ? me->laststatus->c_str() : "");
        }
    }

    midend_set_timer(me);
}

static float srgb_to_linear(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

static float linear_to_srgb(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return (c <= 0.0031308f) ? (12.92f * c) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
}

static void oklab_to_linear_rgb(float L, float a, float b, float &r, float &g, float &bl) {
    float l_ = L + 0.3963377774f * a + 0.2158037573f * b;
    float m_ = L - 0.1055613458f * a - 0.0638541728f * b;
    float s_ = L - 0.0894841775f * a - 1.2914855480f * b;

    float l = l_ * l_ * l_;
    float m = m_ * m_ * m_;
    float s = s_ * s_ * s_;

    r  = +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
    g  = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
    bl = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;
}

static void apply_dark_theme_colour(puzzles::RGB &col) {
    float lr = srgb_to_linear(col.r);
    float lg = srgb_to_linear(col.g);
    float lb = srgb_to_linear(col.b);

    float l = 0.4122214708f * lr + 0.5363325363f * lg + 0.0514459929f * lb;
    float m = 0.2119034982f * lr + 0.6806995451f * lg + 0.1073969566f * lb;
    float s = 0.0883024619f * lr + 0.2817188376f * lg + 0.6299787005f * lb;

    float l_ = std::cbrt(l);
    float m_ = std::cbrt(m);
    float s_ = std::cbrt(s);

    float L = 0.2104542553f * l_ + 0.7936177850f * m_ - 0.0040720468f * s_;
    float A = 1.9779984951f * l_ - 2.4285922050f * m_ + 0.4505937099f * s_;
    float B = 0.0259040371f * l_ + 0.7827717662f * m_ - 0.8086757660f * s_;

    /*
     * Perceptual lightness inversion:
     * - Achromatic colors (background, grid, ink, bevels) invert cleanly from
     *   [0, 1] -> [0.94, 0.22], so black ink becomes crisp off-white (#ececec)
     *   and light grey background (~0.9) becomes comfortable charcoal (#262626).
     * - Chromatic colors smoothly lift their floor to 0.45 while remaining
     *   strictly monotonic in L, so saturated bright colors (e.g. yellow) stay
     *   vivid and distinct without losing contrast against off-white ink.
     */
    float C = std::sqrt(A * A + B * B);
    float L_inv = 0.94f - 0.72f * L;
    float L_chrom = 0.45f + (L_inv - 0.22f) * ((0.86f - 0.45f) / (0.94f - 0.22f));
    float w = std::clamp((C - 0.04f) / 0.12f, 0.0f, 1.0f);
    float L_dark = L_inv * (1.0f - w) + L_chrom * w;

    float rr = 0.0f, gg = 0.0f, bb = 0.0f;
    oklab_to_linear_rgb(L_dark, A, B, rr, gg, bb);

    auto in_gamut = [](float r, float g, float b) {
        return r >= -1e-4f && r <= 1.0001f &&
               g >= -1e-4f && g <= 1.0001f &&
               b >= -1e-4f && b <= 1.0001f;
    };

    if (!in_gamut(rr, gg, bb)) {
        float lo = 0.0f, hi = 1.0f;
        for (int iter = 0; iter < 14; ++iter) {
            float mid = 0.5f * (lo + hi);
            float tr = 0.0f, tg = 0.0f, tb = 0.0f;
            oklab_to_linear_rgb(L_dark, A * mid, B * mid, tr, tg, tb);
            if (in_gamut(tr, tg, tb))
                lo = mid;
            else
                hi = mid;
        }
        oklab_to_linear_rgb(L_dark, A * lo, B * lo, rr, gg, bb);
    }

    col.r = linear_to_srgb(rr);
    col.g = linear_to_srgb(gg);
    col.b = linear_to_srgb(bb);
}

static float *midend_colours(MidendImpl *me, int *ncolours) {
    auto cols = me->ourgame->colours(me->fe);
    int n = static_cast<int>(cols.size());
    assert(n >= 1);
    *ncolours = n;

    if (me->dark_mode) {
        for (auto &c : cols)
            apply_dark_theme_colour(c);
    }

    float *ret = new float[n * 3];

    /*
     * Allow environment-based overrides for the standard
     * colours by defining variables along the lines of
     * `NET_COLOUR_4=6000c0'.
     */
    for (int i = 0; i < n; ++i) {
        ret[i * 3 + 0] = cols[i].r;
        ret[i * 3 + 1] = cols[i].g;
        ret[i * 3 + 2] = cols[i].b;

        std::string env_name = make_env_name(me->ourgame->name(),
                                             "_COLOUR_" + std::to_string(i));
        unsigned int r = 0, g = 0, b = 0;
        if (const char *e = std::getenv(env_name.c_str());
            e && std::sscanf(e, "%2x%2x%2x", &r, &g, &b) == 3) {
            ret[i * 3 + 0] = r / 255.0f;
            ret[i * 3 + 1] = g / 255.0f;
            ret[i * 3 + 2] = b / 255.0f;
        }
        assert(0.0f <= ret[i * 3 + 0] && ret[i * 3 + 0] <= 1.0f);
        assert(0.0f <= ret[i * 3 + 1] && ret[i * 3 + 1] <= 1.0f);
        assert(0.0f <= ret[i * 3 + 2] && ret[i * 3 + 2] <= 1.0f);
    }

    return ret;
}

namespace puzzles {

PresetMenu *PresetMenu::add_submenu(std::string title) {
    PresetMenuEntry entry;
    entry.title = std::move(title);
    entry.submenu = std::make_unique<PresetMenu>();
    PresetMenu *raw = entry.submenu.get();
    entries.push_back(std::move(entry));
    return raw;
}

void PresetMenu::add_preset(std::string title, std::unique_ptr<GameParams> params) {
    PresetMenuEntry entry;
    entry.title = std::move(title);
    entry.params = std::move(params);
    entries.push_back(std::move(entry));
}

GameParams *PresetMenu::lookup_by_id(int id) {
    for (auto &entry : entries) {
        if (id == entry.id)
            return entry.params.get();
        if (entry.submenu) {
            if (GameParams *retd = entry.submenu->lookup_by_id(id))
                return retd;
        }
    }
    return nullptr;
}

} // namespace puzzles

static puzzles::PresetMenu *midend_get_presets(MidendImpl *me, int *id_limit) {
    if (me->presets) {
        if (id_limit)
            *id_limit = static_cast<int>(me->encoded_presets.size());
        return me->presets.get();
    }

    if (me->ourgame->has_preset_menu()) {
        /* Hierarchical menu provided by the game backend */
        me->presets = me->ourgame->preset_menu();
    } else {
        /* Simple one-level menu */
        me->presets = std::make_unique<puzzles::PresetMenu>();
        for (auto &p : me->ourgame->presets()) {
            me->presets->add_preset(std::move(p.title), std::move(p.params));
        }
    }

    /*
     * Allow user extensions to the preset list by defining an
     * environment variable <gamename>_PRESETS.
     */
    std::string env_name = make_env_name(me->ourgame->name(), "_PRESETS");
    if (const char *e = std::getenv(env_name.c_str())) {
        std::string copy(e);
        preset_menu_add_from_user_env(me, me->presets.get(), copy.data(), true);
    }

    /*
     * Finalise the menu: allocate an integer id to each entry, and
     * store string encodings of the presets' parameters in
     * me->encoded_presets.
     */
    int next_id = 0;
    preset_menu_alloc_ids(next_id, me->presets.get());
    me->encoded_presets.assign(static_cast<std::size_t>(next_id), std::nullopt);
    preset_menu_encode_params(me, me->presets.get());

    if (id_limit)
        *id_limit = next_id;
    return me->presets.get();
}

static int midend_which_preset(MidendImpl *me) {
    std::string encoding = encode_params(me, *me->params, true);
    for (std::size_t i = 0; i < me->encoded_presets.size(); ++i) {
        if (me->encoded_presets[i].has_value() && *me->encoded_presets[i] == encoding)
            return static_cast<int>(i);
    }
    return -1;
}

static bool midend_wants_statusbar(MidendImpl *me) {
    return me->ourgame->wants_statusbar();
}

static void midend_request_id_changes(MidendImpl *me, void (*notify)(void *), void *ctx) {
    me->game_id_change_notify_function = notify;
    me->game_id_change_notify_ctx = ctx;
}

static bool midend_get_cursor_location(MidendImpl *me,
                                int *x_out, int *y_out,
                                int *w_out, int *h_out) {
    int x = -1, y = -1, w = 1, h = 1;

    if (me->ui && me->drawstate && me->statepos > 0) {
        me->ourgame->get_cursor_location(
            *me->ui,
            *me->drawstate,
            *me->states[me->statepos - 1].state,
            *me->params,
            &x, &y, &w, &h);
    }

    if (x == -1 && y == -1)
        return false;

    if (x_out) *x_out = x;
    if (y_out) *y_out = y;
    if (w_out) *w_out = w;
    if (h_out) *h_out = h;
    return true;
}

static void midend_supersede_game_desc(MidendImpl *me, const char *desc,
                                const char *privdesc) {
    assert_printable_ascii(desc);
    if (privdesc)
        assert_printable_ascii(privdesc);
    me->desc = desc;
    if (privdesc)
        me->privdesc = privdesc;
    else
        me->privdesc.reset();
    if (me->game_id_change_notify_function)
        me->game_id_change_notify_function(me->game_id_change_notify_ctx);
}

static config_item *midend_get_config(MidendImpl *me, int which, char **wintitle) {
    assert(wintitle != nullptr);
    std::string gname = me->ourgame->name();

    switch (which) {
      case CFG_SETTINGS:
        *wintitle = puzzles::detail::dup_std_string(gname + " configuration");
        return puzzles::detail::to_c_config(me->ourgame->configure(*me->params));
      case CFG_SEED:
      case CFG_DESC: {
        if (!me->curparams)
            return nullptr;
        *wintitle = puzzles::detail::dup_std_string(
            gname + (which == CFG_SEED ? " random selection" : " game selection"));

        config_item *ret = new config_item[2]{};
        ret[0].type = C_STRING;
        ret[0].kw = nullptr;
        ret[0].name = (which == CFG_SEED) ? "Game random seed" : "Game ID";

        std::string parstr = encode_params(me, *me->curparams, which == CFG_SEED);
        std::string val = parstr;
        if (which == CFG_DESC) {
            val.push_back(':');
            if (me->desc)
                val += *me->desc;
        } else {
            val.push_back('#');
            if (me->seedstr)
                val += *me->seedstr;
        }
        ret[0].u.string.sval = puzzles::detail::dup_std_string(val);

        ret[1].type = C_END;
        ret[1].name = nullptr;
        ret[1].kw = nullptr;
        return ret;
      }
      case CFG_PREFS:
        *wintitle = puzzles::detail::dup_std_string(gname + " preferences");
        return midend_get_prefs(me, nullptr);
    }

    assert(!"We shouldn't be here");
    return nullptr;
}

static const char *midend_game_id(MidendImpl *me, const char *id) {
    return midend_game_id_int(me, id, DefMode::Params);
}

static char *midend_get_game_id(MidendImpl *me) {
    assert(me->desc.has_value());
    std::string id = encode_params(me, *me->curparams, false);
    id.push_back(':');
    id += *me->desc;
    return puzzles::detail::dup_std_string(id);
}

static char *midend_get_random_seed(MidendImpl *me) {
    if (!me->seedstr)
        return nullptr;
    std::string s = encode_params(me, *me->curparams, true);
    s.push_back('#');
    s += *me->seedstr;
    return puzzles::detail::dup_std_string(s);
}

static const char *midend_set_config(MidendImpl *me, int which, config_item *cfg) {
    switch (which) {
      case CFG_SETTINGS: {
        auto params = me->ourgame->custom_params(puzzles::detail::from_c_config(cfg));
        if (const char *error = me->ourgame->validate_params(*params, true))
            return error;
        me->params = std::move(params);
        break;
      }
      case CFG_SEED:
      case CFG_DESC: {
        if (const char *error = midend_game_id_int(
                me, cfg[0].u.string.sval,
                which == CFG_SEED ? DefMode::Seed : DefMode::Desc)) {
            return error;
        }
        break;
      }
      case CFG_PREFS:
        midend_set_prefs(me, me->ui.get(), cfg);
        break;
    }

    return nullptr;
}

static bool midend_can_format_as_text_now(MidendImpl *me) {
    if (me->ourgame->can_format_as_text_ever())
        return me->ourgame->can_format_as_text_now(*me->params);
    return false;
}

static char *midend_text_format(MidendImpl *me) {
    if (me->ourgame->can_format_as_text_ever() && me->statepos > 0 &&
        me->ourgame->can_format_as_text_now(*me->params)) {
        return puzzles::detail::dup_std_string(
            me->ourgame->text_format(*me->states[me->statepos - 1].state));
    }
    return nullptr;
}

static const char *midend_solve(MidendImpl *me) {
    if (!me->ourgame->can_solve())
        return "This game does not support the Solve operation";

    if (me->statepos < 1)
        return "No game set up to solve"; /* _shouldn't_ happen! */

    const char *msg = nullptr;
    auto movestr = me->ourgame->solve(
        *me->states[0].state,
        *me->states[me->statepos - 1].state,
        me->aux_info ? me->aux_info->c_str() : nullptr,
        &msg);
    if (!movestr.has_value()) {
        if (!msg)
            msg = "Solve operation failed";
        return msg;
    }
    assert_printable_ascii(*movestr);
    auto s = me->ourgame->execute_move(
        *me->states[me->statepos - 1].state, *movestr);
    assert(s != nullptr);

    midend_stop_anim(me);
    midend_purge_states(me);
    me->states.push_back({std::move(s), std::move(*movestr), MoveType::Solve});
    me->statepos = static_cast<int>(me->states.size());
    if (me->ui) {
        me->ourgame->changed_state(*me->ui,
                                   *me->states[me->statepos - 2].state,
                                   *me->states[me->statepos - 1].state);
    }
    me->dir = +1;
    if (me->ourgame->flags() & SOLVE_ANIMATES) {
        me->oldstate = me->states[me->statepos - 2].state->clone();
        me->anim_time = me->ourgame->anim_length(
            *me->states[me->statepos - 2].state,
            *me->states[me->statepos - 1].state,
            +1, me->ui.get());
        me->anim_pos = 0.0f;
    } else {
        me->anim_time = 0.0f;
        midend_finish_move(me);
    }
    if (me->dr)
        midend_redraw(me);
    midend_set_timer(me);
    return nullptr;
}

static int midend_status(MidendImpl *me) {
    if (me->statepos == 0)
        return +1;
    return me->ourgame->status(*me->states[me->statepos - 1].state);
}

static char *midend_rewrite_statusbar(MidendImpl *me, const char *text) {
    /*
     * An important special case is that we are occasionally called
     * with our own laststatus, to update the timer.
     */
    if (!me->laststatus || me->laststatus->c_str() != text)
        me->laststatus = text;

    if (me->ourgame->is_timed()) {
        char timebuf[100];
        int sec = static_cast<int>(me->elapsed);
        int min = sec / 60;
        sec %= 60;
        std::snprintf(timebuf, sizeof(timebuf), "[%d:%02d] ", min, sec);
        return puzzles::detail::dup_std_string(std::string(timebuf) + *me->laststatus);
    }
    return puzzles::detail::dup_std_string(*me->laststatus);
}

static void midend_serialise(MidendImpl *me,
                      void (*write)(void *ctx, const void *buf, int len),
                      void *wctx) {
    auto wr = [&](const char *header, std::string_view str) {
        char lbuf[9];
        char hbuf[80];
        copy_left_justified(lbuf, sizeof(lbuf), header);
        std::snprintf(hbuf, sizeof(hbuf), "%s:%d:", lbuf, static_cast<int>(str.size()));
        assert_printable_ascii(hbuf);
        write(wctx, hbuf, static_cast<int>(std::strlen(hbuf)));
        assert_printable_ascii(str);
        write(wctx, str.data(), static_cast<int>(str.size()));
        write(wctx, "\n", 1);
    };

    wr("SAVEFILE", SERIALISE_MAGIC);
    wr("VERSION", SERIALISE_VERSION);
    wr("GAME", me->ourgame->name());

    if (me->params)
        wr("PARAMS", encode_params(me, *me->params, true));

    if (me->curparams)
        wr("CPARAMS", encode_params(me, *me->curparams, true));

    if (me->seedstr) {
        if (!is_printable_ascii(*me->seedstr)) {
            char *hexseed = bin2hex(
                reinterpret_cast<const unsigned char *>(me->seedstr->data()),
                static_cast<int>(me->seedstr->size()));
            wr("HEXSEED", hexseed);
            delete[] hexseed;
        } else {
            wr("SEED", *me->seedstr);
        }
    }
    if (me->desc)
        wr("DESC", *me->desc);
    if (me->privdesc)
        wr("PRIVDESC", *me->privdesc);

    if (me->aux_info) {
        int len = static_cast<int>(me->aux_info->size());
        std::vector<unsigned char> s1(
            reinterpret_cast<const unsigned char *>(me->aux_info->data()),
            reinterpret_cast<const unsigned char *>(me->aux_info->data()) + len);
        obfuscate_bitmap(s1.data(), len * 8, false);
        char *s2 = bin2hex(s1.data(), len);
        wr("AUXINFO", s2);
        delete[] s2;
    }

    if (me->ui && me->ourgame->has_encode_ui()) {
        if (auto s = me->ourgame->encode_ui(*me->ui); s.has_value())
            wr("UI", *s);
    }

    if (me->ourgame->is_timed()) {
        char buf[80];
        std::snprintf(buf, sizeof(buf), "%g", me->elapsed);
        wr("TIME", buf);
    }

    {
        int nstates = static_cast<int>(me->states.size());
        wr("NSTATES", std::to_string(nstates));
        assert(me->statepos >= 1 && me->statepos <= nstates);
        wr("STATEPOS", std::to_string(me->statepos));
    }

    for (std::size_t i = 1; i < me->states.size(); ++i) {
        assert(me->states[i].movetype != MoveType::NewGame);
        switch (me->states[i].movetype) {
          case MoveType::Move:
            wr("MOVE", me->states[i].movestr);
            break;
          case MoveType::Solve:
            wr("SOLVE", me->states[i].movestr);
            break;
          case MoveType::Restart:
            wr("RESTART", me->states[i].movestr);
            break;
          case MoveType::NewGame:
            break;
        }
    }
}

static const char *midend_deserialise(
    MidendImpl *me, bool (*read)(void *ctx, void *buf, int len), void *rctx) {
    return midend_deserialise_internal(me, read, rctx, nullptr, nullptr);
}

const char *identify_game(char **name,
                          bool (*read)(void *ctx, void *buf, int len),
                          void *rctx) {
    bool started = false;
    const char *ret = "Data does not appear to be a saved game file";
    *name = nullptr;

    while (true) {
        char key[9], c;

        do {
            if (!read(rctx, key, 1))
                return ret; /* unexpected EOF */
        } while (key[0] == '\r' || key[0] == '\n');

        if (!read(rctx, key + 1, 8))
            return ret; /* unexpected EOF */

        if (key[8] != ':') {
            if (started)
                ret = "Data was incorrectly formatted for a saved game file";
            return ret;
        }
        std::size_t keylen = std::strcspn(key, ": ");
        assert(keylen <= 8);
        key[keylen] = '\0';

        int len = 0;
        while (true) {
            if (!read(rctx, &c, 1))
                return ret; /* unexpected EOF */

            if (c == ':') {
                break;
            } else if (c >= '0' && c <= '9' && len < (INT_MAX - 10) / 10) {
                len = (len * 10) + (c - '0');
            } else {
                if (started)
                    ret = "Data was incorrectly formatted for a saved game file";
                return ret;
            }
        }

        std::string val(static_cast<std::size_t>(len), '\0');
        if (len > 0 && !read(rctx, val.data(), len))
            return ret; /* unexpected EOF */

        if (!started) {
            if (std::strcmp(key, "SAVEFILE") != 0 || val != SERIALISE_MAGIC)
                return ret;
            ret = "Saved data ended unexpectedly";
            started = true;
        } else {
            if (std::strcmp(key, "VERSION") == 0) {
                if (val != SERIALISE_VERSION)
                    return "Cannot handle this version of the saved game file format";
            } else if (std::strcmp(key, "GAME") == 0) {
                *name = puzzles::detail::dup_std_string(val);
                return nullptr;
            }
        }
    }
}

static const char *midend_print_puzzle(MidendImpl *me, document *doc, bool with_soln) {
    if (me->statepos < 1)
        return "No game set up to print"; /* _shouldn't_ happen! */

    std::unique_ptr<puzzles::GameState> soln;
    if (with_soln) {
        if (!me->ourgame->can_solve())
            return "This game does not support the Solve operation";

        const char *msg = "Solve operation failed";
        auto movestr = me->ourgame->solve(
            *me->states[0].state,
            *me->states[me->statepos - 1].state,
            me->aux_info ? me->aux_info->c_str() : nullptr,
            &msg);
        if (!movestr.has_value())
            return msg;

        soln = me->ourgame->execute_move(
            *me->states[me->statepos - 1].state, *movestr);
        assert(soln != nullptr);
    }

    /*
     * This call passes over ownership of the two game_states, the
     * game_params and the game_ui.
     */
    auto ui = me->ourgame->new_ui(*me->states[0].state);
    midend_apply_prefs(me, ui.get());
    doc->add_puzzle(me->ourgame,
                    me->curparams->clone().release(),
                    ui.release(),
                        me->states[0].state->clone().release(),
                        soln.release());

    return nullptr;
}



namespace puzzles {

Midend::Midend(frontend *fe, const game *ourgame, DrawingBackend *drbackend)
    : impl_(std::make_unique<Impl>()) {
    impl_->owner = this;
    void *randseed = nullptr;
    int randseedsize = 0;

    ::get_random_seed(&randseed, &randseedsize);

    impl_->fe = fe;
    impl_->ourgame = ourgame;
    impl_->random = std::make_unique<RandomState>(
        static_cast<const char *>(randseed), randseedsize);
    delete[] static_cast<unsigned char *>(randseed);

    impl_->params = ourgame->default_params();

    std::string env_name = make_env_name(impl_->ourgame->name(), "_DEFAULT");
    if (const char *e = std::getenv(env_name.c_str()))
        impl_->ourgame->decode_params(*impl_->params, e);

    if (drbackend)
        impl_->dr = std::make_unique<DrawingState>(drbackend, this);

    midend_reset_tilesize(impl_.get());
}

Midend::~Midend() = default;

const game *Midend::which_game() const { return midend_which_game(impl_.get()); }
void Midend::set_params(game_params *params) { midend_set_params(impl_.get(), params); }
game_params *Midend::get_params() const { return midend_get_params(impl_.get()); }
void Midend::size(int *x, int *y, bool user_size, double device_pixel_ratio) {
    midend_size(impl_.get(), x, y, user_size, device_pixel_ratio);
}
void Midend::reset_tilesize() { midend_reset_tilesize(impl_.get()); }
void Midend::new_game() { midend_new_game(impl_.get()); }
void Midend::restart_game() { midend_restart_game(impl_.get()); }
void Midend::stop_anim() { midend_stop_anim(impl_.get()); }
int Midend::process_key(int x, int y, int button) { return midend_process_key(impl_.get(), x, y, button); }
key_label *Midend::request_keys(int *nkeys) { return midend_request_keys(impl_.get(), nkeys); }
const char *Midend::current_key_label(int button) { return midend_current_key_label(impl_.get(), button); }
void Midend::force_redraw() { midend_force_redraw(impl_.get()); }
void Midend::redraw() { midend_redraw(impl_.get()); }
float *Midend::colours(int *ncolours) { return midend_colours(impl_.get(), ncolours); }
void Midend::set_dark_mode(bool dark) { impl_->dark_mode = dark; }
bool Midend::is_dark_mode() const { return impl_->dark_mode; }
void Midend::freeze_timer(float tprop) { midend_freeze_timer(impl_.get(), tprop); }
void Midend::timer(float tplus) { midend_timer(impl_.get(), tplus); }
PresetMenu *Midend::get_presets(int *id_limit) { return midend_get_presets(impl_.get(), id_limit); }
int Midend::which_preset() { return midend_which_preset(impl_.get()); }
bool Midend::wants_statusbar() const { return midend_wants_statusbar(impl_.get()); }
config_item *Midend::get_config(int which, char **wintitle) { return midend_get_config(impl_.get(), which, wintitle); }
const char *Midend::set_config(int which, config_item *cfg) { return midend_set_config(impl_.get(), which, cfg); }
const char *Midend::game_id(const char *id) { return midend_game_id(impl_.get(), id); }
char *Midend::get_game_id() { return midend_get_game_id(impl_.get()); }
char *Midend::get_random_seed() { return midend_get_random_seed(impl_.get()); }
bool Midend::can_format_as_text_now() const { return midend_can_format_as_text_now(impl_.get()); }
char *Midend::text_format() { return midend_text_format(impl_.get()); }
const char *Midend::solve() { return midend_solve(impl_.get()); }
int Midend::status() const { return midend_status(impl_.get()); }
bool Midend::can_undo() const { return midend_can_undo(impl_.get()); }
bool Midend::can_redo() const { return midend_can_redo(impl_.get()); }
void Midend::supersede_game_desc(const char *desc, const char *privdesc) {
    midend_supersede_game_desc(impl_.get(), desc, privdesc);
}
char *Midend::rewrite_statusbar(const char *text) { return midend_rewrite_statusbar(impl_.get(), text); }
void Midend::serialise(void (*write)(void *ctx, const void *buf, int len), void *wctx) {
    midend_serialise(impl_.get(), write, wctx);
}
const char *Midend::deserialise(bool (*read)(void *ctx, void *buf, int len), void *rctx) {
    return midend_deserialise(impl_.get(), read, rctx);
}
const char *Midend::load_prefs(bool (*read)(void *ctx, void *buf, int len), void *rctx) {
    return midend_load_prefs(impl_.get(), read, rctx);
}
void Midend::save_prefs(void (*write)(void *ctx, const void *buf, int len), void *wctx) {
    midend_save_prefs(impl_.get(), write, wctx);
}
void Midend::request_id_changes(void (*notify)(void *), void *ctx) {
    midend_request_id_changes(impl_.get(), notify, ctx);
}
bool Midend::get_cursor_location(int *x, int *y, int *w, int *h) {
    return midend_get_cursor_location(impl_.get(), x, y, w, h);
}
const char *Midend::print_puzzle(document *doc, bool with_soln) {
    return midend_print_puzzle(impl_.get(), doc, with_soln);
}
int Midend::tilesize() const { return midend_tilesize(impl_.get()); }

} // namespace puzzles
