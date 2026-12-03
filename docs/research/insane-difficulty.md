# Design notes: an INSANE difficulty

Ideas for coordinated enemies, building on [enemy-ai.md](enemy-ai.md). Nothing here is implemented.

## Approach

Keep the retail state machine as the body (moving, aiming, animating) and add a squad commander in a mod that assigns roles and permissions. Leave scripted enemies alone until their orders finish.

## Constraints

- No enemy grenades.
- Intelligence without cheating: delayed shared knowledge, beliefs that can be wrong, audible callouts, and retained walking fire and old-movement aiming so that moving well still helps.

## Coordination

- Roles reassigned as members die.
- Suppress, then move.
- Staggered reloads.
- Pin and flank, crossfire at wide angles, rush a stationary or reloading player, watch exits, destroy destructible cover.
- Shared knowledge arrives after a delay; killing the spotter matters.
- Search the last known position when contact is lost.
- Press when the player reloads nearby; fall back when pinned, hurt or alone.

## Roles by type and weapon

Scored rather than fixed, so another member fills a missing role.

| Enemy | Preferred role |
| --- | --- |
| Shield (SHD) | Vanguard that gives others cover |
| Large (LRG) | Anchor |
| Elite or COM | Leader or flanker |
| Machine gun | Pinning fire |
| Assault rifle | Pinning fire or crossfire |
| SMG | Flanker |
| Shotgun | Rusher, often behind the shield |
| Sniper | Overwatch on exits |
| RPG | Hold back and punish staying in one cover |
| Pistol | Follower behind the shield |

## Shield formation

- Up to two followers stand beyond the bearer from the player, in a short column the player's view cannot easily pass.
- They lean out one at a time, and hold fire when the bearer is in the way.
- The bearer turns at a limited rate, so a quick sidestep opens a gap.
- When the bearer dies, followers hesitate and take new roles.
- Fire from a second angle makes followers abandon the shield for real cover.
- In narrow spaces the column collapses or breaks up.

## To confirm first

- Whether the move-to-destination routine accepts computed points and follows a moving one.
- Shield collision, and whether bullets pass through the bearer.
- Lean and crouch animations per type.
- Movement and cover selection.

## Order of work

1. Development tools: an arena, spawning, target control, free camera and live brain state. Written in Blackout Development 1.9.0; not yet checked in the game.
2. Decode movement, zones and cover.
3. A first commander with firing turns and staggered reloads; one shield bearer and one follower.
4. Flanking, crossfire, rushing and searching.
