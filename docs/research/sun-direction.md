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

The bright side of the clouds above the horizon, by azimuth:

| Level | Bright side | Light from the other sources |
| --- | --- | --- |
| 00 | 190 | about 30 |
| 01 | 334 | 132–173 |
| 03, 05, 08 (one shared texture) | 289 | 172–255, 122–179, 72 |
| 04 | 113 | about 262 |
| 06 | 174, weak | 120 |
| 07 | 212 | 300 |

It is not aligned with the light, so the painted sky is not used as a source.

## Moons

Treneska (level 01) and Dockyard (level 06) have moon meshes in their units. Seen from the world origin:

| Level | Unit | Azimuth | Elevation |
| --- | --- | --- | --- |
| 01 | `Unit_01` | 131 | 34 |
| 01 | `Unit_03` | 161 | 33 |
| 01 | `Unit_05` | 166 | 20 |
| 06 | `Unit_01`, `03`, `05`, `07` | 116 | 31 |

Treneska moves its moon between units, so the direction is chosen per unit, not per level.

## Light shafts and distant glows

Material class `0x0A` is additive geometry. Two kinds point at the light:

- **Shafts:** the long edges of a shaft mesh run along its beam. Edges longer than 2 m and within 6 degrees of each other were grouped; a group holding most of the length gives a direction.
- **Distant glows:** flat sheets hundreds of metres out, with a range value of 500 or more in the material (`-0x10`). Their azimuth is seen from the unit.

| Level, unit | Shafts (azimuth/elevation) | Distant glow (azimuth) |
| --- | --- | --- |
| 01 `Unit_01`, `03`, `04`, `05` | 132/31, 153/43, 165/51, 169–178/34–40 | moons, above |
| 03 `Unit_01`, `03`, `05` | 173/38, 243/28, about 240–260 | 192–196, 265–272, 253–265 |
| 05 `Unit_01`, `02`, `03` | 164/14, 166/33, 161/13 | 144–157 (`Unit_03`) |
| 05 `Unit_05`, `07` | 114–119/18–42, 180/47 | 117–132, 119–150 |
| 06 `Unit_01`, `04` | 127–129/18–45, 111/26 | moon |
| 07 `Unit_01`–`03` | 260–330/22–30 | 301–307 |
| 08 `Unit_01`, `03` | 70–77/8–17, 150/39 | 74–77, elevation 14–16 (`Unit_01`) |

Small shafts indoors (levels 00 and 04, lamps elsewhere) point in unrelated directions.

## Fitting the lightmaps

The alpha of a lightmap holds baked light (see [materials-and-textures.md](materials-and-textures.md)). Method:

1. Take pairs of points less than 2 m apart, on surfaces facing the same way, whose lightmap alpha differs by more than a threshold (0.12 and 0.3 of full scale).
2. For every candidate direction (2 degree steps), trace from both points through the level's solid triangles.
3. Where exactly one point of a pair sees the light, check that it is the brighter one.
4. Pick the direction that explains the most pairs beyond chance.

Pairs close together share ambient light and lamps, so shadow edges dominate. Blended and cut out geometry, instanced and scattered scenery are not traced. The lightmap coordinates are the second pair of a vertex with stride 28 or more.

## Lightmap results

"Agrees" is the share of pairs split by the direction where the lit point is the brighter one, at the 0.12 threshold.

| Level | Unit | Azimuth | Elevation | Agrees |
| --- | --- | --- | --- | --- |
| 00 | `Unit_01` | 28–34 | 10–50 | 83% |
| 01 | `Unit_02`–`04` | 136–138 | 32–42 | 79–98% |
| 01 | `Unit_05` | 170–186 | 36–38 | 91% |
| 03 | `Unit_01` | 158–172 | 36–40 | 89% |
| 03 | `Unit_02` | 228–234 | 22–24 | 96% |
| 03 | `Unit_03` | 254 | 28 | 88% |
| 04 | `Unit_01` | 254–262 | 26–40 | 79% |
| 05 | `Unit_01`, `03` | 164 | 20–26 | 80–87% |
| 05 | `Unit_02` | 152 | 30 | 82% |
| 05 | `Unit_05` | 124 | 48 | 94% |
| 05 | `Unit_07` | 178 | 52 | 91% |
| 06 | `Unit_01`, `03` | 118–130 | 42–48 | 93–94% |
| 07 | `Unit_01`, `02` | 300–304 | 4–20 | 88–95% |
| 08 | `Unit_01` | 72 | 48 | 97% (99% at 0.3) |

Units not listed gave too few shadow edges or no consistent answer.

## Combined directions

The lightmaps are what the game's shadows were baked with; shafts, glows and moons are independent checks. "Firm" means at least two kinds of source agree in azimuth within about 15 degrees, or one is overwhelming.

| Level | Unit | Azimuth | Elevation | Confidence |
| --- | --- | --- | --- | --- |
| 00 | `Unit_01` | 30 | 35 | Weak: lightmaps only, elevation open |
| 01 | `Unit_01` | 132 | 33 | Firm (moon, shafts) |
| 01 | `Unit_02` | 138 | 32 | Fair (lightmaps) |
| 01 | `Unit_03` | 145 | 40 | Firm |
| 01 | `Unit_04` | 150 | 45 | Fair: shafts and lightmaps 29 degrees apart |
| 01 | `Unit_05` | 173 | 36 | Firm |
| 03 | `Unit_01` | 172 | 37 | Firm |
| 03 | `Unit_02` | 230 | 23 | Fair (lightmaps) |
| 03 | `Unit_03` | 252 | 28 | Firm |
| 03 | `Unit_05` | 252 | 20 | Fair (glow, shafts) |
| 04 | `Unit_01` | 262 | 30 | Weak: interior |
| 05 | `Unit_01` | 164 | 20 | Firm |
| 05 | `Unit_02` | 158 | 31 | Firm |
| 05 | `Unit_03` | 163 | 18 | Firm |
| 05 | `Unit_05` | 122 | 45 | Firm |
| 05 | `Unit_07` | 179 | 50 | Firm |
| 06 | all outdoor | 120 | 35 | Firm in azimuth (moon, shafts, lightmaps) |
| 07 | `Unit_01`–`03` | 301 | 22 | Firm |
| 08 | `Unit_01` | 72 | 48 | Firm in azimuth. The glow and shafts are much lower (about 14) than the baked shadows |
| 08 | `Unit_03` | 152 | 35 | Fair |

Units not listed have no direction yet.

Elevation is less certain than azimuth. Nothing here was compared with shadows in the running game.
