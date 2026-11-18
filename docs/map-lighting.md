# Retail map lighting inspection

Inspected all eight installed maps: 42 Unit v24 files and eight LevelDat v17 headers. Level 02 is absent. Mission labels below follow the map content; numerical directory order is not campaign order.

| Map ID | Mission | Units | Additive materials | Additive draws | Moon/Sun bindings |
|---|---|---:|---:|---:|---:|
| 00 | Veblensk City Streets | 1 | 5 | 5 | 0 |
| 01 | Treneska Border Crossing | 5 | 13 | 20 | 3 |
| 03 | Naszran Foundry | 5 | 16 | 49 | 0 |
| 04 | Tivliz Asylum | 7 | 9 | 20 | 0 |
| 05 | Naszran Town | 7 | 13 | 26 | 0 |
| 06 | Vratska Dockyard | 7 | 12 | 59 | 4 |
| 07 | Graznei Bridge | 3 | 19 | 48 | 0 |
| 08 | Spetriniv Gulag | 7 | 64 | 78 | 0 |

## Confirmed records

Unit texture dictionaries identify seven moon bindings: three in Treneska (units 01, 03, 05) and four in Dockyard (units 01, 03, 05, 07). Their draw bounds locate the moon geometry. Dockyard names its texture `MOON` and uses binding tag `0x01000000`, whereas Treneska uses `Moon` and `0x01001000`. The runtime parser now accepts both variants and ASCII case differences. All four Dockyard placements have center (-270.642, 383.631, 567.951). No exact Sun/Moon binding was found in the other six maps; this does not mean those maps have no visible sun.

The inventory also records all eight LevelDat v17 files, eight StLevel v10 files and 42 StUnit v3 files. Stage files are inventoried by size/version only; their lighting semantics have not been decoded. They must not be parsed as Unit v24 geometry.

| Map ID | Additive draws intersecting unit bounds | Outside unit bounds |
|---|---:|---:|
| 00 | 5 | 0 |
| 01 | 15 | 5 |
| 03 | 18 | 31 |
| 04 | 10 | 10 |
| 05 | 13 | 13 |
| 06 | 8 | 51 |
| 07 | 24 | 24 |
| 08 | 71 | 7 |

These are geometric overlap counts, not confirmed shaft/glow classifications. In particular, Dockyard has 51 out-of-unit additive draws: blanket removal would discard substantial authored geometry. Texture-name searches also find ordinary lamp and structural beam textures; names containing `light` or `beam` are not evidence of a celestial source.

Additive bindings 0x0100050a and 0x0100150a have draw descriptors at +0x10. Each descriptor is 0x30 bytes: maximum XYZ, minimum XYZ, primitive 6, index count, relative index pointer. The preceding material float4 values at -0x30 and -0x20 match captured vertex constants c-75/c-74. The scalar at -0x10 matches c-73. The remaining bytes beside that scalar are not interpreted.

Treneska Unit_01 binding 0x54aec0 contains a distant moon halo (951 indices), with scalar 9999 and alpha/strength 0.99. Binding 0x550510 contains four local shaft draws (825, 460, 712, 573 indices), scalar 30. The old renderer suppression removed all five in capture 185041; the halo should not have been classified as a shaft. The map-record check now preserves distant and ambiguous signatures.

Foundry has distant additive groups at Unit_01:0x28fe30 (8 draws), Unit_03:0x1d4820 (5), Unit_05:0x52bed0 (14). All use start color (1, 0.9411765, 0.7843138, 5.5), end color (0.5019608, 0.2509804, 0, 0), scalar 500000. These are strong candidates for the bright horizon removed in the RT comparison. Matching the exact comparison frame is still required to prove which draws contributed.

Long scalar values alone do not identify celestial glows: Streets has a scalar-1000 draw centered within the playable area; Bridge has many scalar-5000 local draws. Do not use a scalar threshold as a universal replacement rule.

LevelDat +0x354..0x38c feeds postprocessing/filter/color controls in the native code (including 0x1EE359). These values are not a verified sun direction. The meaning of the 0x1000 difference between the two additive binding tags remains unverified.

## Reproduce

```sh
python tools/inspect_map_lighting.py assets --output .local/all-map-lighting.json
```

The JSON records every matched material, texture name, descriptor offset, bounds, color and scalar. The scanner validates descriptor bounds and index spans. It inventories these known record types, not every possible light representation or animated/stage-specific effect. No game assets are modified or included in this document.

## Renderer follow-up

The renderer now checks material constants and index counts against native map records and only replaces matches whose bounds intersect the owning unit. A distant match vetoes replacement even if another local record has the same signature. Unknown records remain visible. This protects celestial and horizon glow geometry conservatively; it is not a full semantic classification of local light fixtures. Trace a source direction from the appropriate sky object or authored beam geometry per map; do not assign one global angle or use all glow bounds as a point light. Runtime capture validation is still needed before claiming the RT brightness and angle are fixed.

## Runtime validation

Headless Foundry capture `out/test-headless/captures/192754` retains three visible distant glow draws with scalar 500000 while replacing eight local additive draws. The parser test inventories all 305 draws across all 42 units, including all 27 distant Foundry glows. Low-resolution RT timings remain about 3.9 ms AS build, 4.2 ms tracing, 0.07 ms composite. Camera-dependent angle and scattering fidelity remain unresolved.

## Audit validation

The celestial parser test now reads all eight maps and checks three Treneska plus four Dockyard placements. Synthetic checks cover uppercase names, both binding variants, rejection of `Moonlight`, malformed data and camera translation. All three scene-light test targets and the retail additive inventory pass. This verifies record extraction; it does not establish correct visual alignment or scattering in every map. The renderer still uses the manual direction on the six maps without a verified celestial binding, and its RT sun color is selected from a fixed warm/white setting rather than decoded map illumination.
