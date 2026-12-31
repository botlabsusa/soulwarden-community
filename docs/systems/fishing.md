# Fishing (Phases 10, 14B)

Soulwarden implements the *New World* `FishingComponent` minigame state machine on the backend, supporting fresh and salt water pools, bait consumption, fishing hotspots, and per-character personal bests.

## State Machine (`FishingPhase`)

Each active fishing session transitions through the retail `FishingComponent` phases:
1. `none` — not fishing
2. `equipped` — fishing pole equipped / fishing stance entered
3. `baitBoxOpen` — bait selection menu open
4. `casting` — cast in progress (records bobber `WorldPosition`, `waterTypeId`, and `castDistanceMeters`)
5. `waitingForBite` — bobber in water waiting for a bite
6. `biteWindow` — hook window active
7. `hooked` — fish hooked
8. `reeling` — tension/reeling phase
9. `caught` — catch resolved, item granted to inventory, Fishing XP awarded, and personal-best weight/length updated

## Pools, Bait & Hotspots

- **Water Types & Bait:** Resolves catchable tables from game data based on water type (e.g., `FreshWater_Shallow`, deep, and salt water pools) and equipped bait (`baitId`, `baitCrc`, category), validating that equipped bait exists in the player's bag.
- **Hotspot Targeting (Phase 14B):** Tracks whether the active cast lands in a fishing hotspot (`inHotspot`), advancing hotspot quest tasks (`TaskFishingHotspotAny`) and applying hotspot loot tables.
- **Personal Bests:** Tracks `totalCatches` and per-species `personalBestLbs` weights and lengths per character.

## Admin Inspection & Control

Host testing and inspection routes are exposed under `/admin/v1/fishing`:
- `GET /admin/v1/fishing` — inspect a character's current fishing session state, bait, total catches, and personal bests.
- `POST /admin/v1/fishing` — drive fishing actions (stance, equip bait, cast, hook, reel, catch) for diagnostics and testing.
