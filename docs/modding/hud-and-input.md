# HUD and input

## Drawing on the HUD

Publish a `blackout::HUDLayer` under `hud.layer.<your mod ID>`:

```cpp
#include <blackout/HUDLayer.hpp>

bool visible() { return true; }

void draw(const blackout::HUDCanvas& canvas)
{
    canvas.rectangle(20, 20, 120, 26, 0.0f, 0.5f);          // x, y, width, height, tint, alpha
    canvas.text("HELLO", 28, 24, 18, 1.0f, 1.0f);           // text, x, y, size, tint, alpha
}

static constexpr blackout::HUDLayer s_Layer{ visible, draw };
api->publishService("hud.layer.my-mod", &s_Layer);
```

- The frame is 480 units high and `canvas.Width` units wide, so layouts follow the aspect ratio.
- Tint is grey from 0 to 1. `text` adds a shadow, `plainText` does not, `measure(text, size)` returns a width.
- The canvas is valid only during `draw`. Layers are drawn in service name order.
- A layer that belongs to the game's own HUD, such as subtitles, goes under `hud.game.<your mod ID>` instead (Runtime 2.32.0). Those are drawn before the others and, while the pause menu is up, beneath it.

## Panels and tabbed menus

Runtime Interface draws interactive panels that follow the mouse, keyboard and controller. Take them from `<blackout/HUDPanels.hpp>` and call them from a layer's `draw`:

| Service | Offers |
| --- | --- |
| `blackout::HUDPanelsService` | A list of actions, choices and sliders, and a small notice |
| `blackout::HUDTabPanelsService` (Runtime 2.21.0) | The same with a tab bar and `PanelControl::Header` section titles |

```cpp
blackout::ServiceRef<blackout::HUDTabPanels> s_Tabs; // { *api, blackout::HUDTabPanelsService }
std::array<blackout::PanelState, 2> s_States{};      // one for each tab
std::size_t s_Tab{};
bool s_God{};

void draw(const blackout::HUDCanvas& canvas)
{
    static constexpr const char* s_Names[]{ "Player", "World" };
    const blackout::PanelRow rows[]{
        { "CHEATS", nullptr, "", blackout::PanelControl::Header, false },
        { "Invulnerable", s_God ? "ON" : "OFF", "Hits do no damage." },
    };
    const auto result = s_Tabs->draw(canvas, { s_Names, 2, s_Tab }, { "My menu", rows, 2, "Q/E: switch tab" }, s_States[s_Tab]);
    if (result.Event == blackout::PanelEvent::Tab)
    {
        s_Tab = result.Choice;
        s_States[s_Tab].Sampled = false; // a held key must not repeat into the new tab
    }
    else if (result.Event == blackout::PanelEvent::Activate && result.Row == 1)
        s_God = !s_God;
}
```

- A `PanelResult` reports one event for one row: `Activate`, `Select` (`Choice`), `SetFraction` (`Fraction`), `Close`, or `Tab`.
- The panel keeps no pointers after `draw` returns, so rows can be built every frame.
- Pair the panel with an input capture (below) that blocks the game and shows the cursor.
- `draw` is not the game's thread: queue changes to game memory and apply them in the frame event.

## Keys and mouse

Publish a `blackout::InputCapture` from `<blackout/InputCapture.hpp>` under `input.capture.<mod-id>` to handle an overlay or alternate control mode. Runtime offers key presses and relative mouse movement to active providers in service-name order until one consumes the event. Keyboard rebinding has priority. Use the repeat flag to distinguish a new key press from a held key.

Starting with bootstrap ABI 5, polling keyboard or controller hardware has no side effects on shortcut routing. A native binding screen can publish a `blackout::InputReservation` for its screen ID. Its callback runs on the menu thread and returns true from activation until the binding completes or is cancelled. Runtime exposes the active screen’s state through `InputReservationService` and releases it when the screen leaves.

For a bindable keyboard shortcut, publish a `blackout::KeyboardShortcut` under `input.keyboard.shortcut.<mod-id>`. Its `press` callback receives the physical binding code on the first keydown after rebinding and input capture have had priority. Return true to consume the shortcut. Handling a shortcut preserves mouse capture.

`BlocksGame` suppresses player input while the tool is active. `ShowsCursor` requests the window cursor. These queries can run on different threads from the event handlers, so synchronize shared state and keep the callbacks short. Individual callbacks may be null.

The window thread consults an optional `blackout::WindowCursor` provider when displaying the menu pointer. Its `apply(frameHeight)` operation receives the presented viewport height in pixels. Return true after selecting the native cursor for that thread. Returning false requests the system arrow. Runtime Interface publishes this service when custom artwork is available. Keep cached cursor handles valid while displayed and release them during teardown. See `<blackout/WindowCursor.hpp>`.

```cpp
bool key(int virtualKey, bool repeated)
{
    if (virtualKey != VK_F8)
        return false;
    if (!repeated)
        s_Hidden = !s_Hidden;
    return true; // consumed: the game does not see it
}

static constexpr blackout::InputCapture s_Capture{ key, nullptr, nullptr, nullptr }; // key, motion, blocks game, shows cursor
api->publishService("input.capture.my-mod", &s_Capture);
```

The [level timer example](examples/level-timer/src/Mod.cpp) puts both together with settings.

---

[Contents](README.md) · Previous: [Translations, movies and fonts](translations-and-assets.md) · Next: [Textures](textures.md)
