# A flat, empty arena

What a real empty chessboard map would need. Static reading of the US executable and the disc's files; nothing here has been run in the game. Blackout Development 1.10.0 builds an experimental flat arena from it.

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

So a flat floor is a tree whose root is one float leaf holding a quad, once facing each way. A polygon `[a, b, c, d]` is the triangles `(a, b, c)` and `(c, b, d)`. The volume query (`0xD28C0`) walks the same tree and reads float leaves with `0xD0690`.

Not covered: the separate parts tested by `0x1C78D0` (4 entries at mesh `+0x700`, stride `0x60`), objects in the broadphase, and whether anything else collides with the level.

## What is drawn

| Address | Role | Convention |
| --- | --- | --- |
| `0x176F60` | Sorts and draws one queue of batches (loop at `0x176F7A`) | Queue in ESI |
| `0x172EB0` | Draws one vertex batch: (batch, data, material, constants, data) | `ret 0x14` |
| `0x173650` | Moving objects, drawn through `0x172EB0` | `ret 0x04` |
| `0x177000` | Instanced scenery of each level mesh (mesh `+0x270` in EAX) | `ret` |
| `0x175E90` | Additive level geometry (list at world `+0x5B40`, count at `+0x5B80`) | `ret 0x04` |

A batch is `0x24` bytes: a Direct3D vertex buffer (common, data, lock), draw records at `+0x0C`, record count at `+0x10`, stride at `+0x14`. In unit files the offsets are relative to the batch. Draw records are `0x30` bytes: maximum, minimum, primitive (`+0x20`), index count (`+0x24`), indices (`+0x28`, relative to the record in the file).

In `levels/level_00/Unit_01.bin`, 743 batches match this shape: 492 with stride 28, 250 with stride 24, 1 with 32. A stride-28 vertex is position (three floats) and two texture coordinate pairs; the second looks like a lightmap coordinate. The material's second byte holds blend (`0x0E`) and cut-out (`0x20`) flags.

That level batches reach `0x172EB0` through the queues, and characters do not, is inferred and not confirmed on screen.

## Navigation

AI paths come from the original map (Kynapse). On a replaced floor they would still route around walls that are gone, until that data is decoded too.

## To check in the game

1. What remains on screen with the level hidden, including that characters and weapons still draw.
2. That the floor draws, and how its light looks (it borrows one point of a level lightmap).
3. Walking, shooting and spawning on the floor.
4. How the AI moves, then whether navigation data is worth decoding.
