# Groups & Group Finder (Native Solo-Offline)

Implemented in Phase 20F-4 (`server/rep/group_messages.h/.cpp`, `RepSession::handle_group_request`).

## Behavior
- **Group Finder**: `5461` -> `5459` (0 joinable lobbies per activity), `5463` -> `5458` (0 lobbies for selected activity), `1960` -> `3461` (empty lobby list, empty page token, `hasMore = false`), `1147` -> `1730` (not found), `3509` -> `1089` (clean solo failure), `1683` -> `3459` (removed ok).
- **Solo Group Actions**: `3492` (invite) and group-edit requests (`2196`, `3502`, `3504`, `3505`, `3507`) return `3453 OnReceivedErrorMessage` cleanly instead of hanging. `5390` (choose role), `2252` (leave), `2407`/`3486`/`3490`/`3491` (pings), and `3495`/`3471` (invite reply/withdraw) are handled cleanly with own-entity facet validation.
- See `native-specs/groups.md` for full client 22469132 wire verification and flippable constants.
