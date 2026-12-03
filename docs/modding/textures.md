# Textures

Runtime can replace the textures the game draws and write the originals to disk. `<blackout/Textures.hpp>` needs Runtime 2.19.0. The [texture-swap](examples/texture-swap/src/Mod.cpp) example does all three things below.

## Make a texture pack

1. Dump the originals. Publish a dump with a switch of your own, turn it on and play the parts you want to change:

   ```cpp
   blackout::TextureDump::publish(*api, dumpEnabled); // bool dumpEnabled()
   ```

   Each texture is written once, as `data/mods/<mod-id>/textures/<width>x<height>_<key>.png`.
2. Edit the images you want. Keep the file name. The size may change.
3. Put them in your project's `assets/textures/`, in any subfolders, and publish the folder:

   ```cpp
   blackout::TextureFolder::publish(*api, directory); // directory as BlackoutLoad receives it
   ```

4. List the files in your `blackout_add_package` assets so they are packaged.

A file replaces the texture whose key ends its name, so `door_0123456789abcdef.dds` works as well as the dumped name. The key is a hash of the pixels the game stores.

| Format | Notes |
| --- | --- |
| DDS: BC1, BC2, BC3, BC7 | compressed colour textures. Smallest and fastest to load. Include mips |
| DDS: BC4 | compressed single channel, drawn as opaque grey |
| DDS: BC5 | compressed red and green channels. Blue reads as 0 |
| DDS: BC6H | compressed HDR colour, opaque. Values above 1 reach the game's shaders |
| DDS: BGRA8, RGBA8 | uncompressed. Include mips |
| PNG | Runtime makes the mips. Four times the memory of BC3 or BC7 or more |

Compressed files go to video memory as they are. Their width and height must be multiples of 4. Both the older FourCC headers (`DXT1` to `DXT5`, `ATI1`, `ATI2`, `BC4U`, `BC5U`) and the `DX10` header are read, and sRGB variants load as their plain formats. The original console had only BC1 to BC3. The others work because the PC renderer draws replacements. Images may be up to 8192 pixels on a side. `publish` takes an optional folder name and priority. `publishDirectory` takes any directory, such as one under your mod's data folder.

## Make textures in code

A source produces images when asked, for filtering, upscaling or generating:

```cpp
bool wants(const blackout::TextureInfo& texture);   // render thread: decide from size, format and key
bool load(const blackout::TextureInfo& texture, const blackout::TextureImage& original,
          const blackout::TextureOutput& output);   // texture thread: slow work belongs here

constexpr blackout::TextureSource s_Source{ 0, wants, load };

// in BlackoutLoad
s_Source.publish(*api, "my-source");
```

`original` holds every level the game has, as BGRA8. Deliver one result with `output.submitBGRA(width, height, pixels, pitch)`, or `output.submit(image)` for BC1 to BC7 data and your own mips. Return `false` to leave the texture to the next candidate. A source that depends on settings sets the fourth member, `Revision`, and returns a new number after a change. Runtime then asks again.

## What to expect

- The original is drawn until its replacement is ready, so textures may change a moment after they first appear.
- When several candidates match a texture, the highest priority wins. A candidate that fails passes to the next.
- Textures the game keeps rewriting, render targets, video frames, cube maps and volume textures are never replaced or dumped. Neither are textures that hold data for a custom material, such as Runtime's scalable fonts.
- Everything you publish is removed when your mod unloads, and the originals return.
- Larger replacements cost video memory. Prefer compressed DDS for a full pack, and keep sources selective.
- Dumped textures are the game's own artwork. Don't distribute them unchanged, and package only images you may share.

---

[Contents](README.md) · Previous: [HUD and input](hud-and-input.md) · Next: [Services](services.md)
