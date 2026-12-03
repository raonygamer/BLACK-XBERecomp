# Limits on live characters

What would have to change to have more enemies alive at once. Static analysis of the US executable; nothing was run. Related: [enemy-ai.md](enemy-ai.md).

## The limits

| Pool | Size | Set up at | When it is full |
| --- | --- | --- | --- |
| Live characters, player included | 16 | `0x1E6BAB` | `0x1DF440` removes an existing character to make room |
| AI brains | 16 | `0x14270`, `0x1AE8D0`, free list `0x190E00` | `0x1AF880` creates nothing and returns 0 |
| Middleware agents for AI characters | 16 | `0x1AE766` | `0x1899F0` writes through a null pointer |
| Middleware agents for the player | 1 | `0x1AE783` | |
| Physics bodies | 20 | `0x000DF400`, array on `*0x2D45F4` | `0x1DF440` returns 0, which `0x1AF880` does not check |
| Entity objects | 32 | `0x1E69B0` | |
| Dying characters (state 1) | 8 | `0x1E6C3D` | `0x1DA240` removes one |
| Dead characters (state 2) | 8 | `0x1E6CFA` | `0x1E68B0` removes one |
| Per-character slots in the AI manager (`+0xFA8`, 32-bit mask) | 32 | `0x190E00` | |

**The player takes one of the 16 live slots**, so at most 15 AI characters (enemies and squadmates) can be alive beside the player. This is read from `0x1DF340`, the creation path reached from the level script, which adds its entity to the live list and fills a controller on the entity world itself. That it creates the player is inferred.

## The entity world

`*0x2D1980`, `0x8540` bytes, allocated in `0x20BC40`.

| Offset | Content |
| --- | --- |
| `+0x00A0` | 32 entity objects, stride `0x3C0` |
| `+0x79A0` | List of all 32 |
| `+0x79B0` | Live list, 16 |
| `+0x79C0` | Dying list, 8 |
| `+0x79D0` | Dead list, 8 |
| `+0x7A20` | 44 character type records, stride `0x40` |

Each list is four words: flags, capacity, count, pointer array. 32 = 16 + 8 + 8. The entities are embedded with other fields behind them, so their array cannot grow in place either.

When the live list is full, `0x1C4A90` chooses by score which character to remove, and with this list's flags passes over entities whose group (`+0x39C`) is 0.

The physics bodies are `0x50` bytes each from `+0x2320`, with their in-use bytes at `+0x2960` directly behind. Dead characters give theirs back (`0x1E68B0`); dying ones appear to keep them. A second table at `0x2ED418` maps middleware bodies back to these records.

## Creating a character

`0x1AF880` takes a brain from the free list (manager `+0x22CDC`, next pointer at brain `+0x1F00`), calls `0x1DF440` for the entity, then `0x1D21F0` initialises the brain. `0x1CC980` returns a brain to the list; it is reached only indirectly, and when that happens relative to death was not determined.

## Code that walks the brain array

27 routines use the stride `0x1FE0` (35 entry points in the translated code, some overlapping):

`0x14270` `0x183170` `0x189280` `0x1892C0` `0x18B530` `0x18C900` `0x18FC10` `0x190D10` `0x190E00` `0x197F70` `0x197FC0` `0x198000` `0x1A2230` `0x1A22B0` `0x1AB600` `0x1AB920` `0x1AD040` `0x1AD120` `0x1AD800` `0x1ADDF0` `0x1AE850` `0x1AE8D0` `0x1B3420` `0x1B3D00` `0x1C4440` `0x1C47D0`

Routines that are handed a brain pointer are not listed. They keep working while the layout is unchanged.

Searching for the stride or the base `+0x2B00` alone does not show every constant to change:

| Form | Examples |
| --- | --- |
| Base folded with a field | `0x2B88`, `0x2B8C`, `0x2B90`, `0x3200`, `0x3320`, `0x3360`, `0x3380`, `0x34E0`, `0x37A8`, `0x37D0`, `0x3814`, `0x49C4`, `0x4A04` |
| End of the array | `0x1FE00` (`0x1FE00` = 16 × `0x1FE0`) |
| Unrolled loop | `0x190E00` builds the free list with a count of 4, four brains at a time, using `0x3EE0` to `0x7F80` |
| Plain counts | `0x10` |

## 16-bit masks of brains

30 routines build or read masks with one bit per brain. `0x1AB600`, `0x1C4440` and `0x1D5990` touch the brains' own proximity masks (`+0x1F08`, `+0x1F0A`). Many of the others set bits in other objects, mostly at `+0x1C` or `+0x20`:

`0x183EE0` `0x183F00` `0x185E70` `0x185EB0` `0x189280` `0x189300` `0x189320` `0x189340` `0x18B060` `0x193020` `0x193260` `0x197370` `0x197390` `0x19E730` `0x19E7E0` `0x1A1760` `0x1A17C0` `0x1A1820` `0x1A1930` `0x1A6690` `0x1A6830` `0x1A6B30` `0x1A6D30` `0x1A6F70` `0x1A7300` `0x1A7640` `0x1AB600` `0x1ACE40` `0x1C4440` `0x1D5990`

The objects holding them were not all identified; claimed points in tactical zones are one (`0x1A6830`).

## Raising the number

Having more than 15 AI characters alive needs, together:

1. A larger brain array, or a moved one, with its free list and the references above.
2. Wider brain masks, including those in other objects, whose layouts must be learned first.
3. A longer live list and more entity objects, and per-character slots beyond 32 if the total passes it.
4. More middleware agents, and possibly a larger middleware heap (`0x40000` bytes, `0x1AE7CC`).
5. More physics bodies.

## Not examined

- Animation, rendering, weapon and effect pools.
- Internal limits of the Kynapse and RenderWare middleware.
- Memory budgets of the heaps these allocations come from.
- How much of the frame time 16 characters already use.
