/*
 * nullgame.cpp: Minimal C++ template defining the null game (in which no
 * moves are permitted and nothing is ever drawn). Use as a starting point
 * for new C++ games.
 */

#include "puzzles/game.hpp"

namespace puzzles::nullgame_impl {

struct Params : Cloneable<Params, GameParams> {};
struct State : Cloneable<State, GameState> {};
struct DrawState : GameDrawState {
    int tilesize = 0;
};

class NullGame final : public Game {
public:
    const char *name() const override { return "Null Game"; }
    int preferred_tilesize() const override { return 20; }

    std::unique_ptr<GameParams> default_params() const override {
        return std::make_unique<Params>();
    }
    void decode_params(GameParams &, std::string_view) const override {}
    std::string encode_params(const GameParams &, bool) const override { return "FIXME"; }
    const char *validate_params(const GameParams &, bool) const override { return nullptr; }

    std::string new_desc(const GameParams &, Random, std::optional<std::string> &, bool) const override {
        return "FIXME";
    }
    const char *validate_desc(const GameParams &, std::string_view) const override { return nullptr; }
    std::unique_ptr<GameState> new_game(midend *, const GameParams &, std::string_view) const override {
        return std::make_unique<State>();
    }

    MoveResult interpret_move(const GameState &, GameUI *, const GameDrawState &,
                              int, int, int) const override {
        return MoveResult::none();
    }
    std::unique_ptr<GameState> execute_move(const GameState &, std::string_view) const override {
        return nullptr;
    }

    void compute_size(const GameParams &, int tilesize, const GameUI *, int &x, int &y) const override {
        x = y = 10 * tilesize;
    }
    void set_size(Drawing, GameDrawState &ds, const GameParams &, int tilesize) const override {
        static_cast<DrawState &>(ds).tilesize = tilesize;
    }
    std::vector<RGB> colours(frontend *fe) const override {
        float bg[3];
        frontend_default_colour(fe, bg);
        return {{bg[0], bg[1], bg[2]}};
    }
    std::unique_ptr<GameDrawState> new_drawstate(Drawing, const GameState &) const override {
        return std::make_unique<DrawState>();
    }
    void redraw(Drawing, GameDrawState &, const GameState *, const GameState &,
                int, const GameUI *, float, float) const override {}
    int status(const GameState &) const override { return 0; }
};

} // namespace puzzles::nullgame_impl

PUZZLES_REGISTER_GAME(nullgame, puzzles::nullgame_impl::NullGame)
