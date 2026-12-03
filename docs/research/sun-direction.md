# Sun direction

Where each level's sun (or moon) comes from, as the light for ray traced sun shadows. Read and computed from the US disc with scripts; the running game was not involved.

Directions are given as azimuth and elevation in degrees. The unit vector towards the light, in world space with Y up, is `(cos(el)·cos(az), sin(el), cos(el)·sin(az))`.

## No stored direction found

| Looked at | Result |
| --- | --- |
| `LevelDat.bin` header | Gamma, fog and colour grading (`+0x354`…`+0x38C`), no direction |
| Sky (`0x1BF240`, `0x1709C0`) | A dome built in code, with the level's `clouds` and `gradient` textures and no per-level rotation |
| RenderWare lights (`0x46A30`) | The game walks the world's light list for some geometry; no code that adds a world sun was found |
| Float triples in level, stage and unit files | Vectors near a fitted direction either differ between hits or repeat in every level's files, so they are shared model data |

A direction stored in another form, such as a pair of angles, would not have been seen by the last search. The light that matters for matching the game is baked into the lightmaps, and it can be recovered from them.

## The sky

`0x1709C0` draws the dome around the camera. A vertex at azimuth `a` is at `x = cos(a)`, `z = sin(a)` and has `u = a / 2π`, so a column of the 1024×256 `clouds` texture is a compass direction. The horizon is at `v = 0.766` and the top of the dome at `v = 0.016` (`0x170C80`).

Levels 03, 05 and 08 share one cloud texture, with a broad bright area at roughly azimuth 180–280. Their lightmaps do not agree on one direction (see below), so the painted sky is not a reliable source.

## Moons

Treneska (level 01) and Dockyard (level 06) have moon meshes in their units. Seen from the world origin:

| Level | Unit | Azimuth | Elevation |
| --- | --- | --- | --- |
| 01 | `Unit_01` | 131 | 34 |
| 01 | `Unit_03` | 161 | 33 |
| 01 | `Unit_05` | 166 | 20 |
| 06 | `Unit_01`, `03`, `05`, `07` | 116 | 31 |

Treneska moves its moon between units, so the direction is chosen per unit, not per level.

## Fitting the lightmaps

The alpha of a lightmap holds baked light (see [materials-and-textures.md](materials-and-textures.md)). Method:

1. Take pairs of points less than 2 m apart, on surfaces facing the same way, whose lightmap alpha differs by more than a threshold (0.12 and 0.3 of full scale).
2. For every candidate direction (2 degree steps), trace from both points through the level's solid triangles.
3. Where exactly one point of a pair sees the light, check that it is the brighter one.
4. Pick the direction that explains the most pairs beyond chance.

Pairs close together share ambient light and lamps, so shadow edges dominate. Blended and cut out geometry, instanced and scattered scenery are not traced. The lightmap coordinates are the second pair of a vertex with stride 28 or more.

## Results

"Agrees" is the share of pairs split by the direction where the lit point is the brighter one, at the 0.12 threshold. "Firm" means both thresholds give nearly the same direction.

| Level | Unit | Azimuth | Elevation | Agrees | Confidence |
| --- | --- | --- | --- | --- | --- |
| 08 | `Unit_01` | 72 | 48 | 97% | Firm; 99% at the 0.3 threshold |
| 05 | `Unit_01` | 164 | 26 | 87% | Firm |
| 05 | `Unit_03` | 164 | 20 | 80% | Firm |
| 05 | `Unit_05` | 124 | 48 | 94% | Firm |
| 05 | `Unit_07` | 178 | 52 | 91% | Firm |
| 03 | `Unit_03` | 254 | 28 | 88% | Firm |
| 03 | `Unit_02` | 230 | 23 | 96% | Firm, from few pairs |
| 03 | `Unit_01` | 158–172 | 36–40 | 89% | Fair |
| 01 | `Unit_02`–`04` | 137 | 32–42 | 79–98% | Fair; near the `Unit_01` moon |
| 01 | `Unit_05` | 170–186 | 36–38 | 91% | Fair; near the `Unit_05` moon in azimuth |
| 00 | `Unit_01` | 28–34 | 10–50 | 83% | Azimuth only |
| 07 | `Unit_01`, `02` | 301 | 4–20 | 88–95% | Weak: overcast, few pairs |
| 06 | all | 96–136 | unclear | 81–98% | Night with many lamps; use the moon |
| 04 | all | unclear | unclear | | Mostly interiors |

Units not listed gave too few shadow edges or no consistent answer.

Elevation is less certain than azimuth. Nothing here was compared with shadows in the running game.
