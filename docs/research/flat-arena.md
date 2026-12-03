# A flat, empty arena

What a real empty chessboard map would need. Static reading of the US executable and the disc's file list; nothing here has been run. The current arena in Blackout Development repaints a real mission instead.

## No spare level

The disc holds levels 00, 01 and 03–08, all of them campaign missions. There is no unused or test map to load.

## Level collision

The world object (`*0x2D45D4`) holds two level meshes at `+0x49D0`, stride `0x880`, active while the byte at mesh `+0x38` is set. The tree is at `[[mesh+0x0C]+0x08]`. The line walk is `0xD2BF0`.

| Tree offset | Content |
| --- | --- |
| `+0x00`, `+0x10` | Bounds, minimum and maximum |
| `+0x20` | Branch nodes |
| `+0x24` | Leaf records, 16 bytes each |
| `+0x28` | Root type, used when the 16-bit value at `+0x2A` is 0. `0xFF` is a branch, anything else a leaf |
| `+0x2C` | Non-zero selects compressed leaves (`0xD1D10`), zero float leaves (`0xD0C50`) |

A float leaf record is: first polygon (`+0x00`), vertex array of x, y, z floats (`+0x04`), polygon stride (byte `+0x0C`), count (byte `+0x0D`). A polygon starts with three vertex index bytes and a fourth that is `0xFF` for a triangle.

So a flat floor looks easy to author: a tree whose root is one float leaf holding one quad. Still to check:

- The volume query (`0xD28C0`, callback `0x1BEAC0`) reads the same tree in the same way.
- Which queries character movement uses (`0xD2BF0` also has callers around `0x1D3AF0`–`0x1D4770`).
- The separate parts tested by `0x1C78D0` (4 entries at mesh `+0x700`, stride `0x60`), and objects in the broadphase.
- Meshes must be replaced again whenever a unit streams in.

## What is drawn

This is the open part. [Unit draw records](../map-lighting.md) are partly known (bounds, primitive, index count, index pointer), but not the function that walks them, the vertex formats or the shader constants. An empty map needs the level's draws suppressed and a floor drawn with a matching camera and depth. Either needs those decoded and checked on screen.

## Navigation

AI paths come from the original map (Kynapse). On a replaced floor they would still route around walls that are gone, until that data is decoded too.

## Order of work

1. Find the level draw function; suppress it and confirm on screen what is left.
2. Replace the collision trees with a floor; walk and shoot on it.
3. Draw the chessboard floor.
4. Check how the AI moves, then decide whether navigation data is worth decoding.
