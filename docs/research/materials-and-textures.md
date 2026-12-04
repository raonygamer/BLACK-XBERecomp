# Materials and textures

Static analysis of the US executable and the disc. Runtime's classifier (`packages/blackout-runtime/src/textures/usage/`) reads these structures. Nothing was checked in the running game.

## Texture header

0x64 bytes. The float at `+0x40` is a mip LOD bias: the bind routine (`0xB2B10`) copies it into the stage's bias state. Most textures use -1.5.

## Material classes

A material's first byte selects its class. The renderer keeps the class objects in a table at `+0xCEC0` (filled at `0x157DB0`). Each class has a bind routine and fix-up routines for its texture slots.

| Class | Bind | Slots | Notes |
| --- | --- | --- | --- |
| 0, 2, 5, 12, 15 | `0x1712F0`, `0x171670`, `0x171920`, `0x1711D0`, `0x171290` | `+4` colour | 12 is water |
| 1 | `0x1714F0` | `+4` lightmap, `+8` colour | Most level geometry |
| 4, 7 | `0x171550`, `0x1716F0` | `+4` colour | Also bind `GunReflectMap` |
| 8 | `0x171350` | `+4` lightmap, `+8` colour, `+12` reflection | Reflective ground. That the colour's alpha gates the reflection is inferred from the textures |
| 10 | | none | |

Class 9 (`0x171210`) also binds `GunReflectMap` but appears nowhere on the disc.

## Where materials are

| File | Fix-up | Textures | Models | Level geometry |
| --- | --- | --- | --- | --- |
| `Unit_NN.bin` | `0x1D3290` | `+0x24` | `+0x20` | zones at `+0x1C`, count at `+0x90` |
| `StUnit` | `0x1DAF10` | | block at `+0x08`, models at block `+0x20` | |
| `StLevel.bin` | `0xB6030` | | `+0x14`, and a block at `+0x0C` | |
| `fpguns/*.db` | `0x207710` | `+0x04` | block at 0 | |
| `guns*.bin` | `0xB5F20` | `+0x00` | `+0x04` | |
| `LevelDat.bin` | `0x1D6EF0` | `+0x390`–`+0x398` | `+0x39C` | |

- A model's material slot is a 1-based index into the model's texture names.
- A zone is 0x30 bytes. Its batches (0x24 bytes each) point at their material, at batch `+4`, relative to the zone. A slot there holds the texture's offset relative to the material.
- A unit's `+0x40` section scatters a mesh with one texture by name.
- A zone's `+0x18` section names a texture over the defaults `Glass_Ref` and `Glass_Ref2`. The names mix reflection images and surface pictures, so its meaning is unconfirmed and the classifier ignores it.

## Coverage

2021 distinct textures: 1411 surface pictures, 348 lightmaps, 5 reflection images, 257 unused by any described material (interface, particle effects, sky backdrops, glass reflections). All 348 lightmaps carry `SB` in their names, but a few ordinary textures do too, so names are not used.

## Palettes

A paletted texture's header gives at `+0x14` the offset of a `D3DPalette` header, not of the colours: `Common`, whose top two bits hold the size code (256 colours, halved per step), then `Data`. Both offsets count from the texture header. The renderer takes the colours past the palette's size as zero, and texture keys hash all 256.

## Lightmaps

256×256 paletted atlases, usually with one mip. Alpha holds baked light: its shadow edges match a single direction traced through the level ([sun-direction.md](sun-direction.md)). The colour channels' exact meaning is unknown.
