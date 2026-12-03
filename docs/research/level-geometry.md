# Level geometry

How a unit's static geometry is stored, as a source for a ray traced scene. Read from the US disc with a script and checked by drawing the result; the running game was not involved.

## Layout of `Unit_NN.bin`

The unit header has the zones' offset at `+0x1C` and their count (16 bits) at `+0x90`. A zone is `0x30` bytes, with its batches at `+0x10` (relative to the zone) and their count at `+0x14`.

A zone batch is `0x24` bytes:

| Offset | Content |
| --- | --- |
| `+0x04` | Material, relative to the zone |
| `+0x08` | Vertex batch: a Direct3D vertex buffer (common, data at `+0x0C`, lock) |
| `+0x14` | Draw records |
| `+0x18` | Draw record count |
| `+0x1C` | Vertex stride |

The data and draw offsets are relative to `+0x08` of the zone batch.

A draw record is `0x30` bytes: maximum XYZ, minimum XYZ at `+0x10`, primitive type at `+0x20`, index count (low 16 bits) at `+0x24`, and the offset of 16-bit indices, relative to the record, at `+0x28`. A vertex starts with its position as three floats, in world space, with Y up.

## What was checked

| Across all 42 units | |
| --- | --- |
| Batches | 4615 (stride 28: 3956, stride 24: 575, stride 36: 84) |
| Draw records | 5519, all triangle strips (primitive 6) |
| Triangles, degenerate ones left out | 1,660,930 |
| Vertices outside their draw record's bounds | 0 |

All seven units of Naszran Town drawn together form the level: terrain, trenches, walls, buildings and trees. Blended batches (material byte 1 and `0x0E`) were left out of the picture.

## Not covered

- Scenery placed as instances of models, and meshes scattered by a unit's `+0x40` section.
- Moving and destructible objects, characters and weapons.
- Additive geometry.

## Which units are loaded

The world (`*0x2D45D4`) has two streaming slots of `0x880` bytes at `+0x49D0` and `+0x5250`:

| Offset | Content |
| --- | --- |
| `+0x00` | State; `0x1C` once the unit is loaded and in use |
| `+0x04` | Requested unit |
| `+0x08` | Loaded unit, negative for none |
| `+0x0C` | Address of the unit data |

`0x1EB7F0` runs the state machine, `0x1EB1F0` unloads and `0x1D6200` receives a finished read. Loading turns the offsets above into addresses (`0x1D3290`, `0x16130`, `0x1605D0`); a vertex buffer's data field becomes a physical address.

The Ray Tracing mod reads the slots and this layout. Its parser gives the same 1,565,482 solid triangles for the 42 units, blended and cut out batches left out, when the fix-up is replayed on the disc files. In level 03 the traced scene matched the game's depth across the visible world.

## Draw order of a frame

The display (`*0x2D67F4`) holds sorted draw lists of `0x18` bytes from `+0xCA6C`, drawn by `0x176F60`. The frame function calls it in this order (`0x1EE930`…`0x1EEB30`):

| List | Content seen in a level 03 frame |
| --- | --- |
| 0 | Opaque world and characters |
| 5 | First-person weapon and arms |
| 1 | A few opaque draws sharing one texture |
| 2 | Blended geometry without depth writes |
| 6 | Drawn after particle calls |

List 5 is drawn in that place unless the word at `+0x830D4` of `*0x2D1990` is 1; then it comes last. It uses the same viewport and depth range as the world, so its pixels cannot be told apart in the depth buffer afterwards. Scene passes therefore run just before list 5, or after list 2 when the weapon comes last.
