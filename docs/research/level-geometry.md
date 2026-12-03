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
- Which units the game holds in memory at a given moment.
