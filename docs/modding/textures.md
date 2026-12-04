# Textures

Runtime can replace the textures the game draws and write the originals to disk. `<blackout/Textures.hpp>` needs Runtime 2.20.0. The [texture-swap](examples/texture-swap/src/Mod.cpp) example publishes a dump, a folder and a source.

## Make a texture pack

1. Dump the originals. Publish a dump with a switch of your own and turn it on:

   ```cpp
   blackout::TextureDump::publish(*api, dumpEnabled); // bool dumpEnabled()
   ```

   Runtime writes every texture on the disc to `data/mods/<mod-id>/textures/`, named after its folder and its name there, such as `levels/level_00/Wallbase1.png`. It does this while it has nothing else to load. Textures the game makes while running go to `other/<width>x<height>.<key>.png` as you play. When different textures share a name, each adds its key: `Wallbase1.<key>.png`. Identical copies in different folders are hard links of one file, so editing one edits them all, unless your editor replaces the file when it saves.
2. Edit the images you want. Their size may change.
3. Put them at the same paths in your project's `assets/textures/`, and publish the folder:

   ```cpp
   blackout::TextureFolder::publish(*api, directory); // directory as BlackoutLoad receives it
   ```

4. List the files in your `blackout_add_package` assets so they are packaged.

## Which textures a file replaces

A file replaces one texture, and every identical copy of it in the game.

| File | Replaces |
| --- | --- |
| `levels/level_00/Wallbase1.png` | the disc texture of that path |
| `levels/level_00/Wallbase1.0123456789abcdef.png` | the texture with the key that ends the name |
| `Wallbase1.png`, at a path the disc doesn't have | every disc texture of that name |

A path without a key also covers all textures that share that path's name. To give one file to many textures, list them in `remap.json` at the folder's root. A target is a disc path, a bare name or a 16-digit key, without an extension:

```json
{
  "shared/rust.dds": ["levels/level_01/metal_rust1", "metal_rust2", "0123456789abcdef"]
}
```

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

## Replacement files chosen by code

A cache that fills while the game runs publishes `blackout::TextureFiles` and lets Runtime read the files:

```cpp
bool path(const blackout::TextureInfo& texture, char* path, std::size_t size); // render thread: answer quickly
std::uint64_t revision(); // new value: drop what was loaded, such as after deleting files
std::uint64_t arrivals(); // new value: files were added, so ask again for textures without one

constexpr blackout::TextureFiles s_Cache{ 0, path, revision, arrivals };

// in BlackoutLoad
s_Cache.publish(*api, "cache");
```

Raise `arrivals` in batches, about once a second. Textures that already have a replacement keep it.

## The textures on the disc

To work through the game's textures without waiting for them to be drawn, acquire the catalog:

```cpp
blackout::ServiceRef<blackout::TextureCatalog> catalog(*api, blackout::TextureCatalogService);
for (std::uint32_t i = 0; i < catalog->count(); ++i)
{
    blackout::CatalogTexture texture;
    if (catalog->get(i, texture))
        ; // texture.Key, Width, Height, Paths[0 .. PathCount)
}
```

Each entry is one distinct texture with every path it has on the disc, so work done once covers all its copies. `catalog->read(i, receiver, receive)` delivers its largest level as BGRA8. The first call reads the whole disc: call from a thread of your own. Before Runtime 2.29.0 the keys of paletted textures, every lightmap among them, matched nothing the game draws. The [Texture Upscaler](https://github.com/raonygamer/blackout-mods/tree/main/packages/blackout-texture-upscaler) mod uses the catalog and `TextureFiles` together.

Pages the game builds while running are not on the disc, so they are not in the catalog. Menu and HUD art is stored on the disc as `TexturePage` atlases, and that is what you replace.

## What a texture is used for

The disc holds more than pictures: baked lightmaps and reflection images are textures too, and processing them like pictures damages the lighting. Ask before rewriting textures in bulk:

```cpp
blackout::ServiceRef<blackout::TextureUsages> usages(*api, blackout::TextureUsageService);
blackout::TextureUsage usage;
if (usages && usages->get(i, usage) && usage.Roles & blackout::TextureRole::Colour &&
    !(usage.Roles & (blackout::TextureRole::Lightmap | blackout::TextureRole::Reflection)))
    ; // safe to treat as a picture
```

| Role | Meaning |
| --- | --- |
| `Colour` | A surface's picture |
| `Lightmap` | Baked light laid out for particular geometry. It is data, whatever it looks like |
| `Reflection` | An image shiny surfaces reflect |
| `ReflectionMask` | The alpha gates a reflection, so keep its values |

Roles come from every material of the levels, models and weapons on the disc, before anything is drawn. A texture shared by several materials has all their roles. `Roles` is 0 when no such material uses the texture, as with the interface and particle effects: leave those alone unless you know what they hold. `Levels` is the number of mips the game stores. A replacement with `Levels + log2(scale)` mips keeps the game's smallest level, so it filters the way the original does. Needs Runtime 2.22.0.

## What to expect

- The original is drawn until its replacement is ready, so textures may change a moment after they first appear.
- When several candidates match a texture, the highest priority wins. A candidate that fails passes to the next.
- Textures the game keeps rewriting, render targets, video frames, cube maps and volume textures are never replaced or dumped. Neither are textures that hold data for a custom material, such as Runtime's scalable fonts.
- Everything you publish is removed when your mod unloads, and the originals return.
- Larger replacements cost video memory. Prefer compressed DDS for a full pack, and keep sources selective.
- Dumped textures are the game's own artwork. Don't distribute them unchanged, and package only images you may share.

---

[Contents](README.md) · Previous: [HUD and input](hud-and-input.md) · Next: [Services](services.md)
