/*
 * list.cpp: List of pointers to puzzle Game instances for combined builds.
 */

#include "puzzles/game.hpp"

#define GAME(x) &x,
const puzzles::Game *gamelist[] = {
#include "generated-games.h"
};
#undef GAME

const int gamecount = static_cast<int>(lenof(gamelist));
