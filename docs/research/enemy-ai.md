# Enemy and squadmate AI

Static analysis of the US executable and `GlobData.bin`; nothing was run.

## Structure

- The AI manager (`*0x2D1988`, `0x22D10` bytes) is allocated once at startup (`0x20BC40`) and constructed at `0x14270`.
- It holds 16 brains at `+0x2B00`, stride `0x1FE0` (constructor `0x145A0`). Enemies and squadmates share them.
- Per-frame update: `0x1E5F70` → `0x1E5EF0` (skips entities whose `+0x384` is 2) → `0x1E5DE0`, then aiming (`0x1A0BA0`, entities whose `+0x384` is 0).
- Each brain runs a pushdown state machine with 74 states. The table is filled at `0x1829F0`; the stack lives at brain `+0xED0`.
- Pathfinding is Kynapse (RenderWare AI) middleware, with game classes such as `CBkRwAICustomPathfinder`.

### State stack (relative to brain `+0xED0`)

| Offset | Content |
| --- | --- |
| `+0x000` | State IDs; `0x4A` means none |
| `+0x020` | Per-level entries, stride `0x94` |
| `+0x4C0` | Depth |
| `+0x4C4` | Pending events, stride `0x1C`, count at `+0x710` |
| `+0x714` | Owning brain |
| `+0x718` | 74 state object pointers |
| `+0x840` | The state objects |

`0x1874E0` pushes a state, `0x1873A0` posts an event, `0x195A00` updates, `0x18D8D0` offers each event from the top state downwards until a handler accepts it, and `0x187290` pops finished states.

State virtual methods used: `+0x08` update, `+0x0C` enter, `+0x10` exit, `+0x14` child finished, `+0x18` handle event, `+0x1C` periodic timer.

State 4 is the grenade throw. States that start an engagement (`0x1A80A0`) include `0x0D`, `0x0F`, `0x11`–`0x15`, `0x27`, `0x28`, `0x2B` (fixed point), `0x2C`, `0x2F`, `0x32`, `0x34`, `0x38`, `0x45` and `0x49`. Most other states are unnamed.

### Brain fields

| Offset | Content |
| --- | --- |
| `+0x008C` | Character entity |
| `+0x0160` | 3 target records, stride `0x60`; selected index at `+0x280` (brain-relative) |
| `+0x02A0` | Engagement object; behaviours at `+0x390`…`+0x3A4`, active at `+0x3A8` |
| `+0x0660` | Aim state (aim vector `+0x20`, controller `+0x44`) |
| `+0x0700` | Awareness: alert level `+0x30`, state `+0x64` |
| `+0x0B40` | Navigation |
| `+0x0CA8` | Character type |
| `+0x0CB8`…`+0x0CC4` | Grenade minimum range, maximum range, cooldown, enabled |
| `+0x0ED0` | State stack |
| `+0x1F04` | Brain index |
| `+0x1F08`, `+0x1F0A` | 16-bit masks of brains within 10 m and 5 m (`0x1C4440`, one brain per frame) |
| `+0x1FA0` | Level-script event queue |

Character types: `0x1D` `BC1_MAT`, `0x1E` `BC1_TOM`, `0x1F` `BC1_CAE` (squadmates); `0x24` REG, `0x25` SOL, `0x26` SHK, `0x27` LRG, `0x28` SHD, `0x29` COM, `0x2A` ELT. Names are at `0x288A10`.

## Perception

- Gunfire hearing (`0x19FEA0`, table `0x289120`): unsilenced is full within 10 m and fades to zero at 100 m; silenced fades from 1 m to 10 m. Per-level multipliers apply, and the shooter's own group counts half.
- A brain with no target copies targets known by group mates within 10 m (`0x1AB600`, `0x1AB3E0`).
- Squadmates add whoever hurts the player to their targets (`0x1ED990` → `0x1A8AE0`).
- Target records keep the ID, visibility (`+0x06`), score (`+0x0C`), time seen (`+0x10`), an awareness meter (`+0x14`), distance (`+0x18`), last known position (`+0x20`) and a stationary anchor and timer (`+0x40`, `+0x50`).
- How the visibility flag of a character target is set by line-of-sight tests was not found.

## Target choice (`0x193CF0`)

Weight tables: squadmates `0x289410`, default `0x289444`, LRG `0x289478`. Main weights for a regular enemy:

| Factor | Score |
| --- | --- |
| Visible | +50 |
| Seen recently | up to +35 |
| Closeness (fades out by 30 m) | up to +100 |
| Is targeting me | +100 |
| Is the player | +75 |
| Current target | +50 |
| Not engageable for over 0.5 s | down to −200 |

Fixed-point targets of type 1 score far above everything. Squadmates avoid enemies another squadmate already has (−30) and put less priority on LRG (−75).

## Firing

The behaviour is chosen by weapon (`0x193770`):

| Index | Brain offset | Used for | Update |
| --- | --- | --- | --- |
| 0 | `+0x2D0` | Automatic weapons | `0x1A9400` |
| 1 | `+0x3A0` | Semi-automatic, shotguns, fixed points | `0x1A9360` |
| 2 | `+0x410` | RPG | `0x1A9260` |
| 3 | `+0x4A0` | Sniper | `0x1ABFC0` |
| 4, 5 | `+0x530`, `+0x5B0` | Sweeping fire; selector not found | `0x1A9150`, `0x1A9070` |

Each behaviour cycles three phases (`0x180DC0`): aim, fire, pause.

Rhythm comes from the AI block at weapon definition `+0x1A0`: `+0x00`/`+0x04` burst minimum and maximum, `+0x08`/`+0x0C` pause minimum and maximum (`+0x0C` is also the semi-automatic shot interval), `+0x10` automatic, `+0x11` scale bursts by distance.

| Weapon | Rhythm |
| --- | --- |
| Automatic | Bursts 0.2–1.0 s, pauses 0.1–0.8 s. Beyond 15 m bursts tend to shorten (factor 225 ÷ distance², randomised) |
| Machine gun | Bursts 2–5 s, pauses 0.3–1.0 s |
| Semi-automatic, shotgun | At least 0.8 s between shots (shotguns 1.0 s) |

### Aim

- After a gap in firing, an automatic burst starts about 0.5 m short and to a random side, then converges (`0x1A2A60`, tracker `0x191050`).
- A normal burst aims at a position extrapolated from the target's movement roughly 0.35–0.7 s earlier (`0x18FEF0`).
- The sniper's offsets cycle through a table at `0x2897C4`. The first shot after 10 s without firing aims about 1.3 m low.

### Harmless bursts

Each burst rolls a chance (`0x189E40`) that sets the controller's `+0x4D` byte to 0. Such bursts aim at the exact position and do not damage the player (`0x1ED990`). The chance defaults to 0. A level-script command (`0x1B9800`) sets it to 1 − a value, together with a radius inside which every burst can hurt. Level values were not extracted.

## Grenades

The code throws only at the player (`0x1AB780`, state 4), if spawn data enables it, within the spawn's distance limits, after a clear arc test and a cooldown, aiming 4 m short. Whether any retail level enables it was not checked. The project owner reports that retail enemies do not throw grenades and the code is unused.

## Spawning and orders

The level spawn command (`0x1B2640`, wrapped by `0x1B2750`…`0x1B2970`) creates the character (`0x1AF880`) and applies group, orders and grenade settings. `0x1A6830` moves a character to a point of a tactical zone and marks it claimed with a 16-bit mask.

## Control points

Used by the Development mod's tools.

| Address | Use | Convention |
| --- | --- | --- |
| `0x1E5F70` | A brain's update; skipping it freezes the character | Brain in ECX |
| `0x193CF0` | Scores one target record; editing record `+0x0C` afterwards steers the choice | Record in EDI, target list on the stack |
| `0x1A7930` | Adds a target. Rejects live members of the same group (entity `+0x39C`) | (target list, target ID, 1) on the stack |
| `0x1CCCA0` | Places a character | Entity in ESI, aligned x, y, z, heading in EBX |
| `0x1B2640` | The spawn command; replaying a captured call spawns another | Record in ESI, 11 stack arguments |

Brain `+0x1FD0` set to 1 removes the character. The new entity keeps a pointer to its spawn record (`+0x31C`), so a replay needs a record that outlives it.

## Fixed pools

| Pool | Limit | Basis |
| --- | --- | --- |
| AI brains | 16 | Constructor loop |
| Travelling player bullets | 16 | Pool layout |
| Targets per brain | 3 | Loops and layout |
| Squadmates told when the player is hurt | up to 4 | Loop |
| State stack depth | about 8 | Inferred from layout |

References found by scanning the code for brain-pool constants (hits were not reviewed one by one, and mid-function entry points inflate the counts):

| Pattern | Functions |
| --- | --- |
| Stride `0x1FE0` | 35 |
| Base `+0x2B00` | 21 |
| Following object `+0x22900` | 10 |
| Masks `+0x1F08`/`+0x1F0A` | 4 |
| Brain index `+0x1F04` | 36 |

The brain array cannot grow in place. Masks outside the brain are best found by following reads of the brain index.

## Not decoded

- Most of the 74 states.
- Movement and cover selection.
- Line-of-sight visibility updates.
- Per-level script values.
