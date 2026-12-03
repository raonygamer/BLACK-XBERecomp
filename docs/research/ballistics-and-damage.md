# Ballistics and damage

Static analysis of the US executable and `GlobData.bin`. Nothing here was measured in the running game. Game units are metres and seconds.

## Round speeds

| Projectile | Speed |
| --- | --- |
| Player bullets | 144 m/s, expiring after 2 s |
| Player sniper rifle | 288 m/s |
| Enemy bullets | Instant up to 20 m. Beyond that the impact is delayed by distance ÷ 144 s |
| Rocket (RPG) | 26 m/s at launch |
| Grenade launcher | 50 m/s at launch (26 in the AI block) |

Player bullets start at `0x1DB7B0` (pool of 16, stride `0x90`). Enemy delayed impacts go through `0x1BAA40`. Whether rockets or grenades change speed after launch was not checked.

## Weapon definitions

Definitions start at `GlobData.bin` offset `0x1BF330`, stride `0x1E0`, in this order: PST SHG SNR SMG ASR AK1 RPG GRL SM3 P90 HVY MGN M16 RM1 GK1 MP1 BNS. Level weapon records (stride `0x20`, offsets relative to each record) start at `0x1BF110`; `+0x1C` is the weapon category.

Each definition starts with two fire-parameter blocks, player at `+0` and AI at `+0x30`:

| Offset | Field |
| --- | --- |
| `+0x00` | Pellets |
| `+0x04` | Maximum ricochets |
| `+0x08` | Spread |
| `+0x0C` | Ricochet angle cosine |
| `+0x10` | Ricochet chance |
| `+0x14` | Range |
| `+0x18` | Power (launch speed for rockets and grenades) |
| `+0x20` | Time between bullets |
| `+0x24` | Time between bursts |
| `+0x28` | Spread added under sustained fire |
| `+0x2C` | Time to reach it |

Further fields: `+0x60` clip, `+0x64` projectile type (6 is the sniper), `+0x74` accurate-round chance, `+0xA4` assist cone, `+0xA8` assist exact-shot chance, `+0xAC` assist range, `+0x1A0` AI firing rhythm (see [enemy-ai.md](enemy-ai.md)).

| Weapon (code) | Pellets | Clip | Player range (m) | Max rounds/min (player) | Player Power | Enemy Power |
| --- | --- | --- | --- | --- | --- | --- |
| Pistol (PST) | 1 | 15 | 60 | 200 | 26 | 26 |
| Glock (GK1) | 1 | 12 | 60 | 200 | 26 | 26 |
| Magnum (MGN) | 1 | 6 | 70 | 33 | 70 | 100 |
| Shotgun (SHG) | 9 (enemy 3) | 6 | 25 (enemy 20) | 46 | 38 | 133.3 |
| Shotgun (RM1) | 9 (enemy 3) | 8 | 25 (enemy 20) | 36 | 38 | 133.3 |
| SMG | 1 | 90 | 30 | 1500 | 26 | 26 |
| MP (MP1) | 1 | 80 | 1000 | 1200 | 26 | 26 |
| SMG (SM3) | 1 | 70 | 30 | 1053 | 26 | 13 |
| P90 | 1 | 100 | 30 | 1500 | 26 | 13 |
| Assault rifle (ASR) | 1 | 70 | 60 | 882 | 26 | 26 |
| AK (AK1) | 1 | 60 | 60 | 845 | 26 | 26 |
| M16 | 1 | 95 | 60 | 882 | 26 | 26 |
| Bonus rifle (BNS) | 1 | 95 | 60 | 882 | 26 | 26 |
| Heavy MG (HVY) | 1 | 150 | 100 | 600 | 100 | 70 |
| Sniper (SNR) | 1 | 5 | 1000 | 30 | 500 | 200 |
| RPG | 1 | 1 | 1000 | 17 | speed | speed |
| Grenade launcher (GRL) | 1 | 1 | 1000 | 18 | speed | speed |

Enemy range is 1000 m for everything except the shotguns.

## Player damage to enemies

The weapon's Power mostly does not matter. Every enemy has 100 health, and a table built at `0x1BC6E0` sets damage per weapon and enemy type: damage = 102 ÷ N.

Body hits to kill (shotguns count pellets). `a / b` is front / back.

| Weapon | REG | SOL | SHK | LRG | SHD | COM | ELT |
| --- | --- | --- | --- | --- | --- | --- | --- |
| PST | 2 / 1 | 3 / 2 | 8 | 2 | 16 / 1 | 3 / 2 | 5 |
| GK1 | 2 / 1 | 3 / 2 | 7 | 2 | 14 / 1 | 2 | 5 |
| MGN | 1 | 1 | 2 | 1 | 3 / 1 | 1 | 2 |
| SHG | 2 | 3 | 11 | 3 | 22 / 1 | 5 | 10 |
| RM1 | 2 | 3 | 13 | 3 | 26 / 1 | 7 | 13 |
| SMG, SM3 | 3 | 5 | 30 | 5 | 59 / 1 | 14 | 20 |
| MP1 | 3 | 5 | 30 | 7 | 59 / 1 | 14 | 20 |
| P90 | 4 / 3 | 7 | 30 | 5 | 59 / 2 | 14 | 20 |
| ASR, AK1, BNS | 4 | 9 | 30 | 9 | 59 / 2 | 14 | 20 |
| M16 | 4 | 9 | 30 | 9 | 59 / 1 | 14 | 20 |
| HVY | 3 | 6 | 16 | 6 | 32 / 1 | 10 | 15 |
| SNR | 1 | 1 | 1 | 1 | 1 | 1 | 1 |

The type meanings are read from their codes: regular, soldier, shock, large, shield, commando, elite.

- No limb multipliers or distance falloff were found: only head against body, and front against back.
- A weapon flag that appears to be the silencer multiplies body damage by 0.7.
- REG, SOL, LRG and COM die to one headshot; SOL also loses the helmet.
- SHK from the front needs 2 pistol headshots, 3 from shotguns, SMGs, rifles and HVY, and 1 from MGN, BNS or SNR. From behind, 1.
- SHD needs 1 headshot (SNR), 3 (pistols, MGN), 5 (shotguns, SMG, SM3, MP1, HVY, BNS), 6 (M16) or 7 (P90, ASR, AK1). The shield blocks hits.
- ELT dies to a headshot only from MGN, BNS or SNR. Its armour piece also wears down by weapon Power, apparently 2400 points in total.

## Enemy damage to the player

Player health is 1200 on the first two difficulty settings and 750 on the last two. Damage per bullet is the enemy Power. Player damage is applied at `0x1ED990`.

| Enemy Power | Weapons | Hits to kill (1200 / 750) |
| --- | --- | --- |
| 13 | SM3, P90 | 93 / 58 |
| 26 | Pistols, SMG, MP1, rifles | 47 / 29 |
| 70 | HVY | 18 / 11 |
| 100 | MGN | 12 / 8 |
| 200 | SNR | 6 / 4 |
| 133.3 × 3 pellets | Shotguns, falling to zero at 20 m | 3 / 2 point-blank blasts |

A burst can also be flagged harmless to the player; see [enemy-ai.md](enemy-ai.md).

## Explosions

Damage falls linearly to zero at the edge of the radius.

| Explosive | Max damage | Radius | Kills a 100-health enemy within | Max against the player (×0.8) |
| --- | --- | --- | --- | --- |
| Rocket | 442 | 7 m | about 5.4 m | 354 |
| Grenade | 364 | 6.5 m | about 4.7 m | 291 |

## Not confirmed

- One firing state turns off the headshot rules, and one player state makes every hit lethal. Neither was identified.
- Some scripted characters are invincible.
