# Retail game research

Notes from reading the recompiled code and data of the US executable (SHA-1 `c5bfed25449c8212d7a976f15246e87ead57713f`). Addresses are guest addresses. Weapon values come from `GlobData.bin` on a player's own disc.

Everything here is static analysis unless a page says it was seen in the running game. Treat behaviour descriptions as readings of the code, and check them before building on them.

| Page | Covers |
| --- | --- |
| [ballistics-and-damage.md](ballistics-and-damage.md) | Round speeds, weapon table, damage to enemies and to the player, explosions |
| [collision-and-accuracy.md](collision-and-accuracy.md) | How shots are traced, collision geometry, player and enemy spread |
| [enemy-ai.md](enemy-ai.md) | AI brains, perception, targeting, firing behaviours, grenades, fixed pools |
| [character-limits.md](character-limits.md) | What limits the number of live characters, and the code that depends on it |
| [insane-difficulty.md](insane-difficulty.md) | Design notes for a coordinated-enemy difficulty |
| [materials-and-textures.md](materials-and-textures.md) | Material classes, texture slots, where materials are stored, lightmaps |
| [level-geometry.md](level-geometry.md) | How a unit stores its static geometry, checked across every level |
| [sun-direction.md](sun-direction.md) | The sky dome, moons, and sun directions recovered from lightmaps, shafts and moons |
| [flat-arena.md](flat-arena.md) | What an empty chessboard map would need: level collision format, drawing, navigation |

Lighting notes are in [../map-lighting.md](../map-lighting.md).
