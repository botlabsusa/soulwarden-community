# PvP: Open-World Flagging, Forts, Instanced Matches & Native Queues (Phases 17–18, 20A–20B, 20P)

PvP in Soulwarden Community Edition is **strictly opt-in**. Unflagged players are never hostile to other players, cannot take player damage, and cannot capture Fort Control Points. Queuing for or entering an instanced PvP match never auto-flags a player for open-world PvP.

## Open-World PvP & Fort Control Points (Phases 17A–17B, 20A)

- **Flagging:** Characters with a chosen faction can toggle their open-world PvP flag via the native in-game toggle (Phase 20P), the guest launcher `POST /v1/pvp/flag` endpoint (Phase 20A), or the admin launcher.
- **Immunity & Combat:** Only mutually flagged players of opposing factions can damage each other in open-world PvP. Unflagged solo PvE characters remain completely immune.
- **PvP Faction Missions:** Flagged characters can pick up and turn in PvP faction missions alongside standard PvE faction missions.
- **39 Fort Control Points (Phase 17B):** All 39 territory Fort Control Points support capture progress and ownership for flagged players.

## Instanced PvP Modes & Reward Crates (Phases 17C, 18A–18E, 20B-2)

- **Supported Modes:**
  - **3v3 Arena** (`Arena3v3`)
  - **Outpost Rush** (`OutpostRush`)
  - **War** (`War`, spawning at **Brightwood Fortress** as of Phase 18E)
  - **Capture the Flag** (`CaptureTheFlag`)
- **Reward Crates (Phases 18B, 20B-2):** Match completion awards tiered PvP reward crates across 3v3 Arena, Outpost Rush, War, and Capture the Flag.
- **Guest Launcher Endpoints (Phase 18C, 20A):**
  - `GET /v1/pvp/status` — returns current open-world flag state, match state, and live queue counts per mode
  - `POST /v1/pvp/flag` — sets the caller's open-world PvP flag
  - `POST /v1/pvp/join` — joins a match queue for the caller's active in-world character
  - `POST /v1/pvp/leave` — leaves the caller's active match queue

---

## Native In-Game PvP Flag & Match Queues (Phase 20P)

The native in-game PvP flag toggle and match queues share `world::Factions` and `world::Instances` with the existing launcher `/v1/pvp` routes (`GET /v1/pvp/status`, `POST /v1/pvp/flag`, `POST /v1/pvp/join`, `POST /v1/pvp/leave`). Open-world PvP remains strictly opt-in: unflagged players are never hostile, and queuing or entering a match never auto-flags open-world PvP.

## Fixed `FactionComponentReplicatedState` (3152, slot 49)

Fixed the field-index bug in `server/rep/states/faction_state.cpp` against client build `22469132`:
- **Group 1 (owner):** `0 = pvpFlagPending` (bool), `1 = notifyPending` (bool), `2 = pvpFlagPendingEndTime` (u64 BE), `3 = lastFactionChangeTimepoint` (u64 BE), `4 = factionChangeCount` (u16 BE), `5 = ffaPendingEndTime` (u64 BE).
- **Group 2 (owner + observers):** `0 = faction` (u8), `1 = pvpFlag` (bool), `2 = hasSanctuary` (bool), `3 = ffaFlag` (bool).
- `Factions::tick()` tracks settlement transitions and updates `inSanctuary` so `hasSanctuary` replicates even for players who have never flagged.

## Flag Toggle Messages

- `2525 RequestTogglePvpFlag` (header only, 16 bytes) and `1129 RequestEnablePvpFlagFromClient` (header only, 16 bytes) route to `Factions::request_pvp_flag(..., ffa=false, forceImmediate=false)`.
- Inside sanctuary: flagging ON and OFF are immediate. Outside sanctuary: flagging ON is refused (`notInSanctuary`), unflagging starts the 30 s pending timer, and a repeated `2525` outside sanctuary preserves the running timer and resends `3152`.

## Match Queues & State 3312

| Direction | Type | Name | Notes |
|---|---:|---|---|
| C -> S | `3109` | `RequestJoinQueueForGameMode` | `modeCrc:u32`, `group:bool`; maps to `Instances::queue_pvp_mode` (`minPlayers=2`) |
| C -> S | `1066` | `RequestLeaveQueueForGameMode` | `modeCrc:u32`, `group:bool`; queue-only leave -> `4970` |
| C -> S | `2385` | `RequestLeaveQueueForAllGameModes` | `bool`, `bool`; queue-only leave -> `4970` |
| C -> S | `5741` | `AcceptMatchmakingServiceMatch` | `matchId:string`, `accept:bool`; accepts/declines pending match offer |
| C -> S | `6254` / `6322` | Activity queue requests | Deferred: logged and ignored |
| S -> C | `4970` | `OnLeftQueueForGameModeMsg` | `modeCrc:u32`, `reason:u32 (1)` |
| S -> C | `3310` | `OnQueueForGameModeFailedMsg` | `reason:u32` (sent on unknown CRC or refused join) |
| S -> C | `3312` | `GameModeParticipantReplicatedState` | Group 0 field 2 `queuingForGameModes` (21-byte entries); Group 1 fields 0..4 match offer |

Mode CRCs: `Arena3v3` (`0x1FAD9D42`), `OutpostRush` (`0x91B99A18`), `OutpostRush_NoPerks` (`0x131032EF`, mapped to `OutpostRush`), `CaptureTheFlag` (`0x930FCE8F`), `War` (`0x6C12ED31`).

## Unverified / Live-Test Items

- `3152` group 1 field 1 (`notifyPending`) exact client meaning and whether the client sends `2525`, `1129`, or both.
- `3312` `queuingForGameModes` join-time epoch (Unix ns vs 2000-01-01 ns) and trailing bool (currently `1`) for the wait timer UI.
- `3312` group 1 match-ready status sequence (`10` -> `1` -> `5`) and whether direct `3109` queues expect an accept prompt or immediate entry.
- Whether any mode redirects from `3109` to deferred `6254`/`6322` at runtime.

