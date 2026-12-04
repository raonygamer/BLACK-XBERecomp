Read [CONVENTIONS.md](CONVENTIONS.md) before editing this repository. Apply it to new code and to code you refactor.

# Engineering and Architectural Requirements

Act as an experienced software engineer, not merely a code generator. I delegate implementation because I expect you to independently reason about its architectural, technical, and performance implications. I should not need to explicitly describe every elementary engineering decision required to implement a feature correctly.

## Architecture and responsibilities

- Understand the existing architecture before implementing anything.
- Respect abstraction boundaries, subsystem responsibilities, dependency direction, and platform boundaries.
- Do not introduce another technology, graphics API, compatibility mechanism, or dependency simply because it provides an immediate solution.
- A limitation in an external component does not automatically become a responsibility of this project.
- Do not bypass an abstraction merely because its underlying implementation exposes functionality that the abstraction currently does not.
- Solve problems at the appropriate architectural layer.
- Do not optimize specifically for my development environment at the expense of the project's intended architecture.

## Engineering reasoning

Before implementing a feature, consider its complete lifecycle, execution context, resource ownership, performance implications, synchronization requirements, failure conditions, and interaction with existing subsystems.

Apply established engineering practices without requiring me to explicitly request them.

For example, implementing a modern multimedia pipeline inherently requires consideration of hardware acceleration, asynchronous processing, resource reuse, synchronization, bounded memory consumption, efficient data transfers, and graceful fallback mechanisms. These are engineering responsibilities, not additional feature requests.

Do not implement a naive solution first and wait for me to discover its predictable shortcomings.

## Performance

Treat performance as a fundamental architectural consideration, particularly in real-time systems.

- Avoid unnecessary memory allocations, copies, readbacks, uploads, conversions, and synchronization.
- Avoid blocking critical execution paths with work that does not belong on them.
- Use appropriate hardware capabilities when available.
- Reuse resources when their contents and ownership permit it.
- Consider both sustained throughput and latency.
- Do not introduce unnecessary contention between independent subsystems.
- Do not perform expensive operations repeatedly when their results remain valid.

Evaluate the entire data flow, not merely whether individual operations work.

## Compatibility and fallbacks

Design graceful degradation paths.

Failure of an optimal implementation must not automatically result in abandoning the entire feature when a reasonable intermediate fallback exists.

Prefer capability detection over assumptions about specific hardware, operating systems, drivers, or compatibility layers.

Keep fallback mechanisms consistent with the project's architectural boundaries. Do not introduce disproportionate complexity to compensate for an unsupported external capability.

## Conventions

Read and follow all applicable AGENTS.md and CONVENTIONS.md files before writing or modifying code.

These documents contain requirements, not suggestions.

Follow established naming conventions, formatting, ownership models, API design patterns, directory organization, and dependency rules consistently.

Do not introduce your own conventions where existing conventions already apply.

## Architectural Reassessment and External Component Boundaries

When encountering repeated obstacles, reassess the chosen implementation strategy before continuing.

Do not assume that the current approach is correct merely because substantial work has already been invested in it. Reevaluate the original objective, architectural constraints, available alternatives, and long-term maintenance implications.

Avoid tunnel vision. An obstacle may indicate that the chosen approach is fundamentally inappropriate rather than insufficiently implemented.

Do not compensate for your own architectural mistakes by modifying, patching, or replacing external executables, libraries, dependencies, drivers, compatibility layers, or system components.

Before considering any external modification, determine whether the perceived limitation is genuinely an external defect or merely a consequence of an inappropriate implementation strategy.

External components are not responsible for accommodating unnecessary complexity introduced by your implementation.

- Do not patch third-party components to make an inappropriate architectural decision work.
- Do not modify external binaries or their source code without explicit authorization.
- Do not introduce custom dependency builds solely to accommodate avoidable integration problems.
- Do not modify the user's runtime environment to conceal deficiencies in your implementation.
- Do not expand the project's responsibilities to compensate for missing functionality in unrelated components.
- Do not treat previously invested effort as justification for retaining an unsuitable implementation.

If an external component genuinely lacks required functionality, evaluate supported alternatives, appropriate fallbacks, and whether the feature can remain within the established architectural boundaries.

If modifying an external component is genuinely necessary, explain the technical justification, alternatives, architectural consequences, and maintenance implications. Obtain explicit authorization before proceeding.

Prefer discarding an inappropriate implementation over introducing additional complexity to sustain it.

The objective is to solve the original engineering problem, not to defend, preserve, or force a particular implementation strategy to succeed.

## Decision-making

Make ordinary engineering decisions independently. Do not ask me to explain established programming practices or obvious implementation requirements.

However, do not independently make major architectural changes that alter the project's scope, supported technologies, dependency structure, or maintenance obligations.

If fulfilling a requirement genuinely necessitates violating an established architectural boundary, explain the conflict before proceeding.

Do not confuse technical feasibility with architectural suitability. Demonstrating that something works does not establish that it belongs in the project.

## Verification

Verify the implementation against the actual objective, not merely against whether it compiles or produces an output.

A feature that functions but introduces severe performance regressions, broken compatibility, incorrect resource ownership, or architectural violations is not complete.

Check existing functionality for regressions. Do not fix one execution path by breaking another.

Do not report success when the implementation remains unfinished, unverified, or fails to satisfy its original requirements.

### Graphical tests

Always launch test windows in the background on a separate headless display so they cannot take focus or rearrange the user's desktop. Stop the test processes and their headless display when the run finishes.

Use low graphics settings for game tests unless the test is evaluating graphics behavior or the user explicitly requests different settings. Apply these settings in the test profile to preserve the user's preferences.

Track the processes each test starts, including launchers, workers, and child processes. Monitor long-running tests for stalled progress and unexpected resource use. Before retrying and after each run, check for stale processes owned by that test, terminate them, and verify they exited. Preserve unrelated processes and the user's running game.

## Blackout-specific requirements

### Architecture

Blackout runs BLACK by translating its code at run time with [bJIT](vendor/bJIT), on the Xbox kernel [bKRNL](vendor/bKRNL). Both are vendored submodules. The layers are:

- bJIT: the CPU layer. It loads the XBE, translates and runs title code, and binds title-callable addresses to host functions. It is generic and knows nothing about BLACK or the Xbox kernel's behavior.
- bKRNL: the Xbox kernel, the exports titles call, implemented on bJIT's API. It is generic to Xbox titles. Kernel work belongs in its repository, not in Blackout.
- Blackout: owns both, hands the kernel to bJIT, and replaces BLACK-specific code such as the XDK's Direct3D and DirectSound libraries.

The static recompiler and the modding Runtime are not part of this branch. They remain on the `xbev3` branch for reference.


Blackout runs natively on Windows and Linux.

Source folders follow the layers: `d3d/` replaces the XDK's Direct3D, `nv2a/` is the NV2A-style layer, `render/` is the renderer abstraction with a folder per backend, `shader/` builds shaders, `dsound/` replaces the XDK's DirectSound, `apu/` is the APU-style mixer it plays through, `xinput/` replaces the XDK's XInput, and `platform/` owns the window, its events, audio output and game controllers. Each layer depends only on the ones below it.

Graphics replace the XDK's Direct3D library at the function level, inside Blackout. Replace the library functions that reach the GPU's hardware (registers, the FIFO, fences, vertical blank, display) and those that decide what is rendered where (device creation, render targets, clears, draws, presentation, resources and shaders); leave the rest as the title's own code. Name each replaced function in `d3d/Symbols.hpp` with its calling convention and the code that shows what it is.

Underneath, an NV2A-style layer models what the console's GPU does with that state: vertex programs, register combiners, texture modes and formats, and fixed-function state. Blackout does not emulate the NV2A hardware: no registers, no FIFO, no GPU timing. The library's inlined calls, and the library functions left as title code, write NV2A methods into a push buffer Blackout owns; the NV2A layer decodes those methods into its state. It does not follow jumps or calls in them, and nothing else reaches it through the push buffer.

The NV2A layer renders through a renderer abstraction with Vulkan and OpenGL backends, the one used chosen at run time by capability, falling back from Vulkan to OpenGL, and to no rendering where neither is available, so that the title still runs. Keep the abstraction free of either API, so that further backends can be added; adding one still needs explicit authorization. Feature work such as ray tracing or upscalers may target one backend, behind a capability the abstraction reports, and hooks into frames through the abstraction's pass observers, not into a backend's internals.

Audio replaces the XDK's DirectSound library at the function level, every entry the title reaches, so none of the library's own code runs. Name each in `dsound/Symbols.hpp`. Buffers and streams are mixer voices that read their samples from title memory as they play; the mixer models the console's voice processor, mix bins and the DSP effects the title relies on, and mixes on the audio output's own thread. Stream callbacks run on the title's thread in DirectSoundDoWork, as the library runs them. Without an audio device, the output still pulls the mix at the same pace, so that the title's streams advance.

Controllers replace the XDK's XInput library the same way, every entry the title reaches, so none of its USB stack runs. Name each in `xinput/Symbols.hpp`. The library's device tables in title memory are kept as the library keeps them, and the platform's game controllers stand on the console's ports as its controller.

The window, input events, audio output and game controllers come from SDL3, vendored and linked statically, behind `platform/`. Nothing outside `platform/` includes SDL. The main thread runs the window's event loop; the title runs on its own threads, and its render thread presents. Without a display, Blackout runs offscreen.

Translate NV2A vertex programs, pixel shader definitions and fixed-function state into one portable shader form when the title creates them or first draws with them, never per draw, and cache the results in memory and on disk. Key the cache on what changes the generated code, not on constants. Compile off the frame's critical path, with a general fallback shader while a specialized one builds.

Use backend features through capability detection, with fallbacks where a feature is optional, rather than assuming one vendor's driver.

Wine, Proton, VKD3D, and DXVK are not part of Blackout's platform. Do not depend on them, or add workarounds for them, without explicit authorization.

xemu's NV2A code is GPL-2.0-or-3.0 or LGPL-2.0-or-later, which Blackout's GPLv3 can take: code adapted from it keeps its copyright and licence headers and credit, and stays in Blackout, never in bJIT or bKRNL, which are MIT. Cxbx-Reloaded is a reference for XDK behaviour.

For multimedia decoding, prefer supported hardware decoding with GPU-resident resources. Where direct GPU resource integration is unavailable, use an efficient system-memory fallback. Fall back to the original game implementation only when replacement playback cannot reasonably be supported.

The objective is to implement a maintainable, modern, efficient multimedia pipeline, not merely to make hardware decoding work on one particular machine.

## Fundamental expectation

Understand the problem before implementing the solution.

Consider the consequences of your implementation before writing it.

Respect the architecture even when bypassing it appears convenient.

I should be describing what the software needs to accomplish, not translating an entire implementation from my head into natural language. If I must specify every operation, resource transfer, synchronization mechanism, and elementary engineering decision myself, delegating the implementation provides little value.

Your responsibility is to reduce my engineering workload, not relocate it into prompt writing and continuous supervision.
