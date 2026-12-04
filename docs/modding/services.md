# Services

A service is a table of function pointers published under a versioned name. Runtime offers its features this way, and mods can offer theirs.

## Using a service

```cpp
#include <blackout/GameImage.hpp>
#include <blackout/ServiceRef.hpp>

blackout::ServiceRef<blackout::GameImage> image(*api, blackout::GameImageService);
if (image)
    api->log(image->GuestSHA1);
```

A `ServiceRef` pins the provider while it exists. Use a local for one call, or a member or file variable for the mod's lifetime and call `reset()` in `BlackoutUnload`. Always test it before use.

## Offering a service

The public header, which other mods compile against:

```cpp
#pragma once
#include <cstdint>

namespace example
{
    // The interface other mods compile against. Keep a published layout as it is: a change takes a new service version.
    struct SessionClock
    {
        std::uint64_t (*Seconds)();

        std::uint64_t seconds() const
        {
            return Seconds();
        }
    };

    inline constexpr char SessionClockService[] = "session-clock.time.1";
}
```

The provider publishes a table with static storage:

```cpp
static constexpr example::SessionClock s_Service{ seconds };
return api->publishService(example::SessionClockService, &s_Service);
```

A consumer names the provider in `dependencies`, so it loads first and cannot be disabled underneath it. The [session clock](examples/session-clock) and [session report](examples/session-report) examples are a complete pair.

Version rules: the number at the end of the name stands for the table's layout. Publish a new name when the layout changes, and keep the old one while mods use it.

## Runtime's services

Headers live in `mod-sdk/include/blackout/`. Each declares its service name beside its interface. `blackout::ServiceDirectory` lists the services published under a prefix.

## Drawing with the renderer

Publish one of these to record Direct3D 12 commands each frame. Both run on the render thread, so read game memory elsewhere and hand the results over.

| Prefix | Header | When | Over |
| --- | --- | --- | --- |
| `render.scene.1.` | `<blackout/ScenePass.hpp>` | Over the world, before the first-person weapon and the interface | The scene's colour and depth, with the camera it was drawn with |
| `render.preview.1.` | `<blackout/PreviewPass.hpp>` | Over a level view Runtime draws for the menus' window | The view's colour and depth as a scene pass finds them, and its opaque geometry on the GPU |
| `render.output.1.` | `<blackout/OutputPass.hpp>` | Over the finished frame | The BGRA8 output |
| `render.output.2.` | `<blackout/OutputPass.hpp>` | Over the finished frame, before `render.output.1.` | The BGRA8 output, whose descriptor is `Target` |
| `render.upscale.1` | `<blackout/Upscaling.hpp>` | Once the scene is finished, before the interface | The scene at render size with its depth and motion, and an output at window size |

In play the game draws the weapon right after the opaque world, and a scene pass runs in between: the weapon is in neither image, and blended geometry and the few lists the game draws after the weapon follow the pass. When the game draws the weapon last, the pass runs after the whole world.

A scene pass may find the images multisampled (`Samples`) and larger than the game's own resolution. The camera is the view and projection the world was drawn with, so a pass can turn a depth value back into a world position. Passes run in the order of their service names, at most once per presented frame, and not for views the game draws into smaller targets.

The window beside DISPLAY and GRAPHICS shows the game's own world in the pause menu, where scene passes run as in play. Its other views, in the title menu and after NEXT VIEW, are drawn by Runtime from the disc, and only preview passes run over them. A preview pass gets a `SceneFrame` with the same conventions as a scene pass, RGBA8 colour and the game's depth format, cleared to `MaxDepth` where the sky shows, after every surface of the view is drawn. `Geometry` lends the view's opaque surfaces as a triangle list in a GPU buffer that can be built into an acceleration structure where it lies; it stays unchanged while `Revision` does. `Frame` skips a number when the view changes, so history kept across frames starts again. Keep a pass's resources apart from those of the scene pass: both can run in one frame. This needs Runtime 2.30.0.

An output pass that draws into images of its own publishes under `blackout::TargetOutputPassPrefix` and binds `OutputFrame::Target` again before it composes over the output. Other frames do not carry that field. This needs Runtime 2.28.0 and a host of the same date; an older host never runs these passes.

Upload memory from `allocate` lasts for the frame. Give everything else the GPU may still be reading to `retain` before releasing it.

### Upscalers

One module publishes `render.upscale.1`. Its `RenderRatio` may set the render resolution in place of the player's RENDER SCALE. Before a frame that follows one with a world, the host asks its `Plan` for a camera jitter and a texture mip bias; it is not asked while the render resolution exceeds the window's. The world's depth tested draws are then offset by the jitter, scene passes receive a camera that matches, and `Record` runs once when the interface starts, or at presentation without one. The interface is drawn over the output at window resolution.

Motion vectors cover camera movement. The first-person weapon is told apart by depth and reports none. Characters and other moving objects report the motion of a still surface. Needs Runtime 2.27.0 and a host of the same date.

---

[Contents](README.md) · Previous: [Textures](textures.md) · Next: [Working with game memory](game-memory.md)
