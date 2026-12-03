# Shot tracing, collision and spread

Static analysis of the US executable and `GlobData.bin`; nothing was run.

## How a bullet is traced

The shots followed are zero-width line tests, with one routine (`0x1DAFF0`) keeping the nearest hit. The fire routine is `0x1DBD50`.

| Shooter | Method | Query mask |
| --- | --- | --- |
| Player | A travelling bullet (`0x1DB7B0`, pool of 16, 2 s). The static hit is found when fired (`0x1DB600`); each frame sweeps the segment just covered (`0x1E26E0`) | 3, then `0x54` |
| Enemy within 20 m | Instant trace and hit | `0x1F` (player crosshair `0x57`) |
| Enemy beyond 20 m | Instant trace, delayed by distance ÷ speed (`0x1BAA40`, `0x1E1630`), re-traced about ±1 m around the point | |

- Per-frame segments are continuous, so faster rounds do not skip through characters.
- Faster rounds shorten the enemy delay: at 100 m from about 0.7 s to 0.11 s at 910 m/s.
- Penetration restarts 0.1 m past the surface (`0x1DB910`).
- Ricochets depend on each weapon's angle cosine, chance and count.

## Query mask

| Bits | Tests |
| --- | --- |
| 1 | Two level meshes at world (`0x2D45D4`) `+0x49D0`, stride `0x880`, KD-tree walk at `0xD2BF0` |
| `0x6F` | Broadphase (`0xCFEB0`, callback `0x1CDDE0`). Entity type `+0xC4`: 1 character, 2 player, 3/4/7 objects |
| `0x10` | An additional type-0 pass |

## Collision precision

| Target | Geometry | Precision |
| --- | --- | --- |
| Level | Triangle meshes in a KD-tree (`0xCCB30`) | One-sided, barycentric tolerance 1e-5. Compressed vertices (`0x205A0`) are an int8 cell × 500 plus u16 × 1000/65536, about 1.5 cm steps. There is also a float format |
| Characters | RenderWare volume line query on the aggregate at entity `+0xB8`/`+0xBC` (`0x1CD0E0`) | Separate from the visible mesh. Volume shapes were not dumped |
| Character extras | Up to 8 boxes at entity `+0x258` | Nearer hit wins. Purpose unidentified |

Entity `+0x384` appears to be the alive/dead state (0 alive). An earlier reading called it a team field.

## Player accuracy (`0x1CEF40`)

A shot goes exactly where aimed if any applies:

1. Aim assist holds a lock: 90% for pistols and Magnum, 30% shotguns, 20% others. Blackout skips aim assist when it is off or the keyboard is active.
2. Accurate-round chance: 20% for most weapons, 25% shotguns (per pellet), 30% AK-47.
3. First round of a burst (single-pellet weapons).
4. The crosshair is on a character (single-pellet weapons).

So with anything but a shotgun, aiming directly at an enemy removes spread.

Spread is off-centre: each axis uses `(u² − 0.5) × spread`, so shots cluster low and to one side by a sixth of the spread value on average.

Aim update is at `0x1DC910`, aim assist at `0x1DCDAB` with callback `0x1BB400`. Weapon object (entity `+0x29C`): `+0x04` crosshair or lock target, `+0x10` aim point, `+0x20` lock point, `+0x3C` locked, `+0xD8` state, `+0xDC` cooldown, `+0xE0` sustained-fire time, `+0xE4` spread multiplier, `+0xE8` level weapon, `+0xEC` definition, `+0xF0` owner, `+0xF4` slot, `+0x108` silencer flag (inferred).

## Spread values

0.1 means each axis can deviate by up to about 2.9°. "a → b / t" grows from a to b over t seconds of continuous fire.

| Weapon | Player | Enemy | Player range |
| --- | --- | --- | --- |
| DC3 Elite, Glock | 0 → 0.30 / 10 s | 0 → 0.30 / 10 s | 60 m |
| Magnum | 0 | 0 → 0.30 / 10 s | 70 m |
| SPAS-12, Remington | 0.10 (9 pellets) | 0.10 (3 pellets) | 25 m |
| Uzi | 0.10 → 0.20 / 0.5 s | same | 30 m |
| MAC-10 | 0.10 → 0.16 / 0.5 s | 0.10 | 30 m |
| P90 | 0.10 → 0.16 / 0.5 s | 0 | 30 m |
| MP5 | 0.065 → 0.125 / 0.5 s | 0.10 → 0.16 / 0.5 s | 1000 m |
| G36C, both M16s | 0.01 → 0.04 / 0.2 s | 0 → 0.06 / 0.2 s | 60 m |
| AK-47 | 0.03 → 0.06 / 0.2 s | 0.06 | 60 m |
| M249 | 0.06 | 0 | 100 m |
| WA2000 | 0 | 0 | 1000 m |

The spread multiplier starts at 1.0 (`0x1C2857`). The AI sets it to 0.5 for squadmates while engaging and 0 when firing at a fixed point, and restores 1.0 afterwards (`0x194440`, `0x1A7F20`).

## Enemy accuracy

Enemy shots get none of the player's exact-shot rules. Their error comes from where the AI aims plus the enemy spread above, and a per-burst flag decides whether hits can damage the player. See [enemy-ai.md](enemy-ai.md).

The executable has a `MaxInaccuracy` setting in the middleware's `CShooterAgent` (`0x488D0`), with no data found that sets it.
