#include "game/game_api.h"

namespace bvr::game {
namespace {
GameHooks& storage() { static GameHooks h; return h; }   // function-local: safe from any static-init order
}
void set_hooks(const GameHooks& hooks) { storage() = hooks; }
const GameHooks& hooks() { return storage(); }
} // namespace bvr::game
