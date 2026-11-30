// Menu animations off: a page's slide in and slide out play through in one tick. The Flash player is stepped a frame
// at a time, as a slow tick steps it (0x1106A1), so the actions and sounds on every frame still run.
#include <algorithm>
#include <cmath>

#include "common/options.h"
#include "game/flash.h"
#include "game/layout.h"
#include "game/menu_icons.h"
#include "xdk/hle.h"

using namespace kernel;
using namespace layout;

namespace {

constexpr uint32_t kFlashTick = 0x112520;  // cdecl (ms): steps the player once per frame time passed
constexpr uint32_t kMenuNumber = 0x120840;  // eax level, ecx variable; (ui): its value on that level as an integer
constexpr uint32_t kCharacterFrameMs = 0x24;
constexpr uint32_t kPlayingOut = 2;  // kPageLeaving while Main plays out
constexpr int kMaxSteps = 150;  // past every page's intro, press start's Main stops on frame 124

bool g_intro_done = false;  // the page's intro was played through

// the frame time the player steps by, the movie its tick reads (0x11065F)
uint32_t FrameMs() {
    uint32_t movies = R32(R32(flash::kPlayer) + flash::kPlayerMovies);
    uint32_t first = movies ? R32(R32(movies) + flash::kClipNext) : 0;
    if (flash::Type(first) != flash::kMovie) return 0;
    uint32_t data = R32(first + flash::kClipData);
    return R32(R32(data + flash::kDataCharacter) + kCharacterFrameMs);
}

bool Playing(uint32_t clip) {
    if (flash::Type(clip) != flash::kSprite) return false;
    return R32(R32(clip + flash::kClipData) + flash::kDataFlags) & flash::kDataPlaying;
}

int MenuNumber(X86Context& ctx, uint32_t ui, const char* name) {
    ctx.eax = flash::kMenuLevel;
    ctx.ecx = flash::Text(name);
    return int(CallGuest(ctx, kMenuNumber, {ui}));
}

// the game's own test (0x1245B0): Main on its last frame
bool PlayedOut(X86Context& ctx, uint32_t ui) {
    return MenuNumber(ctx, ui, "Main._currentframe") == MenuNumber(ctx, ui, "Main._totalframes");
}

// Main slides in and stops; its TextAnim fades the buttons in after
bool IntroPlaying(X86Context& ctx) {
    uint32_t main = flash::Member(ctx, flash::Level(flash::kMenuLevel), "Main");
    return Playing(main) || Playing(flash::Member(ctx, main, "TextAnim"));
}

bool Animating(X86Context& ctx, uint32_t ui) {
    uint32_t release = R32(ui + kPageLeaving);
    if (release == kPlayingOut) return !PlayedOut(ctx, ui);
    return release == 0 && !g_intro_done && IntroPlaying(ctx);
}

// the frames stepped
int PlayThrough(X86Context& ctx, uint32_t ui, uint32_t frame_ms) {
    int steps = 0;
    while (steps < kMaxSteps && Animating(ctx, ui)) {
        CallGuest(ctx, kFlashTick, {frame_ms});
        steps++;
    }
    return steps;
}

}  // namespace

// ebp the front end, ecx the ms its Flash player tick is about to step
void MenuAnimations(X86Context& ctx, uint8_t*) {
    uint32_t ui = ctx.ebp;
    bool running = R32(flash::kPlayerReady) == 1 && R32(flash::kPlayer) && R32(ui + kPageReady) == kPageRunning;
    if (!running) g_intro_done = false;
    if (!running) return;
    if (game::Opt().menu_animations) {
        const char* page = static_cast<const char*>(HostPtr(ui + kPageName));
        auto timing = mods::Service<mods::FrontendTiming>("frontend.timing.1");
        if (timing && _stricmp(page, "PressStart") == 0 && !R32(ui + kPageLeaving) && !R32(ui + kPageAsked)) {
            X86Context lookup = ctx;
            if (IntroPlaying(lookup)) {
                // Advance the title reveal at six times its normal rate. Bound the extra work after a long tick.
                ctx.ecx = timing->advance(ctx.ecx);
            }
        }
        return;
    }
    uint32_t frame_ms = FrameMs();
    if (!frame_ms) return;
    X86Context saved = ctx;
    int steps = PlayThrough(ctx, ui, frame_ms);
    if (R32(ui + kPageLeaving) != 0) g_intro_done = false;
    else if (!IntroPlaying(ctx)) g_intro_done = true;
    ctx = saved;
    // a played out Main stays on its last frame until the next page loads
    if (steps) ctx.ecx = 0;
}

// The two stock side panels share the same rail artwork across the front end.
// Its broad vertical stroke is at depth 9, or inside depth 7 on the mirrored panel.
static void AlignMenuRails(X86Context& ctx, uint32_t main) {
    using namespace flash;
    uint32_t bar = Member(ctx, main, "ButtonSelector");
    if (Type(bar) != kSprite || R32(R32(bar + kClipData) + kDataFrame) != 9) return;
    for (bool left : {true, false}) {
        uint32_t arm = ChildAtDepth(bar, left ? 3 : 5);
        uint32_t tick = ChildAtDepth(bar, left ? 9 : 7);
        float line[4];
        if (!arm || !tick || !game::ClipBox(ctx, arm, line) || line[2] - line[0] < 5.f) continue;
        float outer = line[left ? 0 : 2], inner = line[left ? 2 : 0];
        for (uint32_t panel = FirstChild(main); panel; panel = R32(panel + kClipNext)) {
            if (Type(panel) != kSprite || *Name(panel)) continue;
            for (uint32_t stroke : {ChildAtDepth(panel, 9), ChildAtDepth(ChildAtDepth(panel, 7), 1)}) {
                float rail[4];
                if (!stroke || !game::ClipBox(ctx, stroke, rail)) continue;
                float width = rail[2] - rail[0];
                if (width < 3 || width > 8 || rail[3] - rail[1] < 400 || line[1] < rail[1] || line[3] > rail[3]) continue;
                float edge = rail[left ? 2 : 0];
                // Only correct a junction authored at this stroke. Long arms can run offscreen.
                if (std::abs(edge - outer) > width || std::abs(edge - outer) < 0.025f) continue;
                float factor = (edge - inner) / (outer - inner);
                float pivot = G<float>(tick + kClipX);
                float& x = G<float>(arm + kClipX);
                x = pivot + (x - pivot) * factor;
                G<float>(arm + kClipScaleX) *= factor;
                break;
            }
        }
    }
}

void LayoutOptionsFlashes(X86Context& ctx, uint32_t main);
void LayoutQuitFlash(X86Context& ctx, uint32_t main);

// Frame scripts have placed their clips. Apply the layout before this frame is drawn.
X86_EXTERN_FUNC(__imp__sub_00112520);
X86_FUNC(sub_00112520) {
    __imp__sub_00112520(ctx, base);
    X86Context lookup = ctx;
    uint32_t main = flash::Member(lookup, flash::Level(flash::kMenuLevel), "Main");
    if (!main) return;
    if (mods::Service("frontend.timing.1")) AlignMenuRails(lookup, main);
    LayoutOptionsFlashes(lookup, main);
    if (mods::Service("frontend.timing.1")) LayoutQuitFlash(lookup, main);
}
