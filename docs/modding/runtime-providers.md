# Writing a Runtime provider

Ordinary mods do not need this page. It describes the boundary between the host and the Runtime provider, for people replacing or extending Runtime itself.

## Selection

Startup recognizes the boolean manifest field `is_runtime`. The host looks only at direct children of `mods/` and `mods/bundled/` and negotiates the selected DLL’s `BlackoutQueryRuntime` export using `<blackout/Runtime.hpp>`. The current host asks for bootstrap ABI 8. A provider can supply the optional `AcceptsPackage` callback to validate its directory before startup. When validation fails, the host logs the reason and tries the next candidate. The selected provider registers its own package and initializes its subsystems before ordinary dependent modules. Ordinary modules omit `is_runtime`.

The default release bundles Runtime 2.x at `mods/bundled/blackout-runtime/`. It publishes the original subsystem service identifiers directly from its DLL. Configure with `-DBLACKOUT_BUNDLED_MODS=` to supply the provider separately. A launch without a compatible provider shows a warning and allows the player to continue.

A runtime manifest can list former package UUIDs in `supersedes`. Runtime skips these legacy directories during discovery, including separately installed copies. New consumers declare their dependency on `blackout-runtime` and acquire only the services they use.

On ABI 8 hosts a provider may publish `blackout::HDRGrading` (`render.hdr.grading.1`) and `blackout::TargetResampling` (`render.sampling.targets.1`). Without them the renderer outputs ungraded HDR and reads targets without widening. `blackout::GamepadTransport` (`input.gamepad.transport.2`) describes controller models, and the provider decides which have a touchpad.

## Display output

Runtime owns monitor selection, pending changes and saved preferences. To apply a selection from a runtime provider, acquire `blackout::PresentationService` from `<blackout/Presentation.hpp>` and call `placeWindow` with the display device name, window mode and output dimensions. Zero width and height select the monitor’s desktop resolution. An empty or unavailable device name selects the primary monitor.

Placement runs on the window thread. A new request replaces any request still in the queue. To obtain the applied aspect ratio and scaled render height, use `blackout::RasterLayers::dimensions()`. The values track the window when the user moves it between monitors.

## Decoding video into a mod-owned buffer

Acquire `blackout::BufferedVideoDecoderService` from `<blackout/VideoDecoder.hpp>`. Keep the service lease alive until you have closed the stream and released its output storage. Call `openOnDevice` with the renderer’s D3D12 device, or use `Streams.open` for BGRA pixels. A successful open reads the stream metadata. The first `Frame` result confirms that hardware decoding produced a usable frame.

Zero-initialize a `VideoFrameTarget`. For CPU output, supply `Context` and a `Reserve` callback that returns a writable buffer of at least the requested size. For GPU output, supply the device and the addresses of your persistent `GPUStorage`, `DestroyStorage`, `RGBA`, `Ready`, and `FenceValue` variables. Start the storage handle at null. Providing both forms allows Runtime to deliver pixels when surface presentation is unavailable.

Call `nextInto` on a worker thread. On `Frame`, consume the returned BGRA pixels or wait on the supplied D3D12 fence before sampling the RGBA texture. Keep each destination out of reuse until its consumer has finished, including outstanding GPU reads. A `Skipped` result means the decoded timestamp predates your requested minimum. `End` marks EOF and `Error` reports failure. Only `Frame` publishes frame data. After the last use, call the returned `DestroyStorage` on each allocated GPU storage handle and close the stream through `Streams.close`.

## Keyboard and input

Acquire `blackout::GuestInspection` under `GuestInspectionService` to visit samples of running guest threads. Each callback receives the thread ID, guest stack bounds and integer registers. To inspect a stack, check ESP against the bounds and copy the desired words with `api.readGuest`. Use `isCodeAddress` to identify words in the translated code range. Threads continue running while sampled, so candidate addresses are diagnostic hints.

A mod can acquire `blackout::RenderTraceControl` under `RenderTraceControlService` and call `request()` from any thread. The render thread passes the request to its trace provider on the next frame. Multiple pending requests coalesce.

A renderer diagnostic module can publish `blackout::RenderTrace` under `RenderTraceService`. Returning true from `begin` subscribes it for one frame. Draws expose the guest and effective sampler state, vertex and shader constants, and submitted lights. Request shader source by stage and key. Use `TraceReadback` during a callback to inspect a resident render target. Borrowed target handles, draw data and pixel buffers expire when the callback returns.

On hosts using bootstrap ABI 7 or later, Runtime Input selects the first held control from the active controller’s full-precision physical pressures. Existing consumers can continue using `GamepadSource::pressed()` or `GamepadHardware::pressed()`.

On bootstrap ABI 6, Runtime processes native window messages directly. It publishes the same keyboard, pointer, text input, and gamepad services for consumers. The host supplies physical controller samples and the presented viewport dimensions.

Bootstrap ABI 3 forwards physical controller reports to `blackout::PortMapping` (`input.ports.mapping.1`). Its `map` operation receives a port context and an in/out report. When requested, fill the physical button snapshot after a newly connected controller's triggers settle and before applying bindings. The logical report goes to the Xbox port. Return true when the active input source changes so the host can refresh the cursor. The same provider routes rumble. With no provider, the port reports its physical state.

The host reports desktop, gamepad and pointer activity to `blackout::InputActivity` (`input.activity.1`). The provider selects the active input source and gamepad and tells the host which synthetic mouse events and button states to suppress. Event and polling callbacks may run on different threads.

Runtime merges `blackout::KeyboardPad` (`input.keyboard.pad.1`) with the first controller port and suspends held inputs when desktop input is unavailable. Keyboard menu navigation, text entry, and pause bindings share this mapping. A held pause key keeps its key-down action until release. Mods editing player bindings use `blackout::KeyboardBindings`. Runtime retains the keyboard and controller service tables used by ABI 2 hosts.

## Camera, pointer and menus

The host supplies the current SDL gamepad family and device ID through `blackout::ActiveGamepad` (`input.gamepad.active.1`). Runtime publishes `blackout::GamepadPrompts` (`interface.gamepad.prompts.1`). Call `physical(index)` for a physical button or `action(index)` for the player's current binding. Each returns a borrowed label and artwork identifier. Runtime provides the artwork lookup through `graphics.sprite.atlas.1` and the inline UTF-8 glyph mapping through `graphics.sprite.font.1`. Check the result before inserting a glyph and use the binding label when artwork is unavailable. Runtime updates the legends on the active retail movie during its frame event.

Runtime translates the desktop pointer into retail menu commands after the guest samples its controller. It uses the movie's focus links, choice lists, stage transforms and clip bounds for hovering, clicking, wheel navigation and slider dragging. A fullscreen Runtime page takes ownership of the pointer for its lifetime. The retail controller input for a tick takes precedence over pointer navigation.

A replacement runtime can publish `blackout::MovieInputPass` under `menu.movie.input.1` to receive this instruction boundary. Its frame and member tables are borrowed for one call. The host supplies `blackout::WindowPointer` under `input.pointer.window.1` for cursor mode, viewport coordinates and accumulated wheel notches, and `blackout::SceneSnapshot` under `graphics.scene.snapshot.1` to hold and release the scene behind the pause menu. From Runtime 2.32.0 the host also supplies `blackout::FrameRepeat` under `graphics.frame.repeat.1`, which leaves the picture on screen in place of the frame being drawn; Runtime asks for it while the next menu page loads, for half a second at most.

The host exposes unscaled relative mouse counts through `blackout::RelativePointer` under `input.pointer.relative.1`. Poll once per gameplay look update. A poll consumes the accumulated counts. Use `blocked()` to check whether a capture provider has taken gameplay input. The bundled Runtime drains both mouse and gyro motion during capture so closing an overlay cannot replay that movement.

Runtime Input intercepts the retail controller update through the guest hook API. Mods that need to capture controls can use the input capture service above.

---

[Contents](README.md) · Previous: [Troubleshooting](troubleshooting.md)
