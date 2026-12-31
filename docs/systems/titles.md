# Native player titles (Phase 20F-2)

Native in-game player titles wire support for client build 22469132.

## Messages
- `2474` (`SocialComponentServerFacet_RequestSetTitle`, client -> server): 16-byte facet header + `u32` title CRC (0 clears equipped title). Validates against unlocked Title achievements, persists to `character_titles`, and replicates `SocialReplicatedState` (`4176`) group 0 field 0.
- `1600` (`SocialComponentServerFacet_RequestReportPlayer`, client -> server): logged on receipt; accepted as Set Title only when total payload is exactly 20 bytes (header + `u32`). Non-20-byte payloads are ignored.
- `4143` (`SocialComponentServerFacet_SendAvailableTitlesToClient`, client -> server, header only): answered with `4147`.
- `4144` (`SocialComponentServerFacet_ClearNewTitles`, client -> server, header only): clears the session's newly unlocked title badge list.
- `4146` (`SocialComponentClientFacet_OnTitleUnlock`, server -> client): 16-byte header + `u32` title CRC, sent when a Title achievement is newly unlocked.
- `4147` (`SocialComponentClientFacet_ReceiveAvailableTitles`, server -> client): 16-byte header + two `u32` lists (`+0x40` then `+0x20`).

## Live-test flippable constants
- `world::kTitleIdHashLowercase` (`apps/backend/src/world/titles.h`, default `true`): hashes Title achievement ids lower-cased (`quest_crc`).
- `server::rep::kTitles4147NewListFirst` (`apps/backend/src/server/rep/titles_messages.h`, default `true`): writes the "new" list first (`+0x40`) and the available list second (`+0x20`) in `4147`.
