#include "mods/lifecycle/ModManager.hpp"
// Developer shortcut through the game's own StartNewMission callback. This is
// deliberately opt-in and does not change the saved skip-intro/menu settings.
#include <cstdlib>
#include <cstring>

#include "core/log.h"
#include "game/layout.h"
#include "game/test_mission.h"
#include "xdk/hle.h"

namespace game {

bool TestMissionEnabled() {
#ifdef BLACK_DISABLE_DEBUG_TOOLS
    return false;
#endif
    static const bool enabled = [] {
        const char* value = std::getenv("BLACK_TEST_MISSION");
        return value && std::strcmp(value, "1") == 0;
    }();
    return enabled && bool(mods::Service("debug.controls.1"));
}

void TestMissionTick(X86Context& ctx) {
    using namespace kernel;
    using namespace layout;
    if (!TestMissionEnabled()) return;

    static bool requested = false;
    static bool reported = false;
    if (!reported) {
        LOGR("test mission: waiting for the front end to initialize");
        reported = true;
    }
    if (requested) return;

    const uint32_t game = R32(kGame);
    const uint32_t ui = R32(kUi);
    if (!game || !ui || R32(game + kGameState) != game + kFrontEnd ||
        !G<uint8_t>(ui + kUiReady) || R32(ui + kPageReady) != kPageRunning ||
        R32(ui + kPageAsked) || R32(ui + kPageLeaving))
        return;

    // Registered in the UI callback table by the front end at 0x20F461.
    // It selects level 0, stage 1, then uses the same film/loader transition as
    // the menu. Waiting for registration avoids entering a partially built UI.
    constexpr uint32_t kStartNewMission = 0x20DEF0;
    bool registered = false;
    for (uint32_t i = 0; i < 0x6E; ++i)
        registered |= R32(ui + 8 + i * 8) == kStartNewMission;
    if (!registered) return;

    // Press Start normally binds a controller and the game's input map before
    // any mission can run. A fresh profile has neither yet. Let the game's
    // own press-start handler select controller 0 using a one-call input pulse;
    // restore the button state immediately, then give the front end one tick.
    constexpr uint32_t kInputMap = 0x2F3BD4;
    if (!R32(kInputMap)) {
        constexpr uint32_t kControllers = 0x2D45E8;
        constexpr uint32_t kFirstController = 0x518;
        constexpr uint32_t kPressedButtons = 0xA8;
        constexpr uint32_t kBindStartController = 0x11A750;
        uint32_t inputs = R32(kControllers);
        if (!inputs) return;
        uint32_t controller = inputs + kFirstController;
        if (!R32(controller + 0x0C)) return;
        const X86Context saved = ctx;
        uint16_t pressed = G<uint16_t>(controller + kPressedButtons);
        G<uint16_t>(controller + kPressedButtons) = 0x10;  // Start
        CallGuest(ctx, kBindStartController, {});
        G<uint16_t>(controller + kPressedButtons) = pressed;
        ctx = saved;
        if (R32(kInputMap)) LOGR("test mission: initialized the controller through Press Start");
        return;
    }

    // Level 2 is absent from the retail image. Accept only installed campaign IDs.
    uint8_t level = 0;
    if (const char* value = std::getenv("BLACK_TEST_LEVEL")) {
        if (value[0] >= '0' && value[0] <= '8' && value[0] != '2' && value[1] == '\0')
            level = uint8_t(value[0] - '0');
        else LOGR("test mission: invalid BLACK_TEST_LEVEL; using level 0");
    }
    requested = true;
    LOGR("test mission: starting level %u, stage 1", unsigned(level));
    const X86Context saved = ctx;
    if (level == 0) {
        CallGuest(ctx, kStartNewMission, {0});
    } else {
        // The original StartNewMission writes these three bytes then tail-calls
        // 0x20DE00. Select the requested level before that same film/loader path.
        G<uint8_t>(game + 0x2020C) = level;
        G<uint8_t>(game + 0x2020D) = 1;
        G<uint8_t>(game + 0x2020E) = 1;
        CallGuest(ctx, 0x20DE00, {0});
    }
    ctx = saved;
}

}  // namespace game
