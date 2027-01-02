# Chat (Phases 20F-1, 21A, 21B)

The client sends a chat line as message `1291`. The server relays supported channels as message `293` (and whisper errors as `1886`):

| Channel | ID | Receivers |
| --- | --- | --- |
| Area | 0 | The sender and online sessions in the same world or instance within 100 meters (3D distance). |
| Global | 2 | The sender and every other online session, including sessions in instances. |
| Company (Guild) | 3 | Company members (empty until Phase 21H wires companies). |
| Group | 7 | The sender and online sessions in the same non-zero group (empty when ungrouped; full party system in Phase 21D). |
| Whisper | 11 | The sender and the named online character (case-insensitive). Offline, unknown, or blocked targets return `1886` (`ReceiveLocalizedSystemChatMessage`, System channel 12) to the sender. |
| Recruitment | 14 | The sender and every other online session. |
| Faction | 17 | The sender and every online session in the same faction (unaligned characters send to nobody). |

Social block lists (Phase 21C) are enforced across all channels: a blocked sender's public/channel lines are hidden from the blocker, and whispers are refused in either direction.

The sender id and name always come from the character of the sending session. The message must address that character's Chat component.

Each line holds 1 to 320 bytes of text with no control characters. Each session can relay 5 lines in any 5 seconds; further lines are dropped. Malformed messages and unsupported channels are dropped. Chat text is never stored on disk, and whispers are never written to `social-capture.log`. Item links attached to a line are accepted by the parser but are not forwarded.

## Capture of unhandled social messages

Unhandled messages of known group, company, trade, invitation, title and achievement types, sent by a session in the world, are written to `<data directory>/logs/social-capture.log`. On Linux the file is readable and writable only by its owner. Each entry keeps at most 256 bytes, and the file stops growing at 2 MiB. Login, authentication and chat messages are not captured.

Capture is enabled by default when the private backend starts. Set `SOULWARDEN_SOCIAL_CAPTURE=0` before starting the backend to disable it.

## Related social systems (Phases 20F-2 – 20F-6, 21C)

- [Titles](titles.md) (Phase 20F-2) — native title selection and unlock lists.
- [Achievements](achievements.md) (Phase 20F-3) — native achievement lists, tracking, clear, and unlocks.
- [Groups](groups.md) (Phase 20F-4) — solo-offline replies for native group actions.
- [Player Trade](trade.md) (Phase 20F-5) — solo-offline replies for direct player trade requests.
- [Companies](companies.md) (Phase 20F-6) — native company window replies.
- Friends & Block List (Phase 21C) — persisted friends, invites, blocks (schema v36), and LAN online status.
