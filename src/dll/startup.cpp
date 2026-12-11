#include "startup.h"

#include "audio.h"
#include "game.h"
#include "hook.h"
#include "il2cpp.h"
#include "log.h"
#include "mod.h"
#include "nodes.h"
#include "online.h"
#include "songlib.h"

namespace startup {

void run() {
    LOG("IL2CPP runtime initialized");
    if (!il2cpp::bind(mod::game_assembly())) {
        LOG("mod disabled: IL2CPP API incomplete");
        return;
    }
    if (!game::init_common()) {
        LOG("mod disabled: core game types not found (game update?)");
        return;
    }
    if (!online::install()) {
        hook::remove_all();
        LOG("mod disabled: online safety hooks could not be installed, so custom songs stay off");
        return;
    }
    if (!nodes::install() || !songlib::install() || !audio::install()) {
        hook::remove_all();
        LOG("mod disabled: custom song hooks could not be installed (game update?)");
        return;
    }
    songlib::start_scan();  // runs alongside the game's own startup; the library load waits for it
    LOG("startup complete");
}

}  // namespace startup
