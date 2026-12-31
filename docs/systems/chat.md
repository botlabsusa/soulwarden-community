# Chat (Phase 20F-1)

The client sends a chat line as message 1291. The server relays only two channels, as message 293:

| Channel | Receivers |
| --- | --- |
| Global (2) | The sender and every other online session, including sessions in instances. |
| Area (0) | The sender and the online sessions in the same world or instance within 100 meters (3D distance). The 100 m range is a local choice, not a decoded retail value. |

The sender id and name always come from the character of the sending session. The message must address that character's Chat component.

Each line holds 1 to 320 bytes of text with no control characters. Each session can relay 5 lines in any 5 seconds; further lines are dropped. Malformed messages are dropped. Whispers (11) and every other channel are dropped: they are neither relayed nor captured. The text of chat lines is not stored. Item links attached to a line are accepted by the parser but are not forwarded.

## Capture of unhandled social messages

Unhandled messages of known group, company, trade, invitation, title and achievement types, sent by a session in the world, are written to \`<data directory>/logs/social-capture.log\`. On Linux the file is readable and writable only by its owner. Each entry keeps at most 256 bytes, and the file stops growing at 2 MiB. Login, authentication and chat messages are not captured.

Capture is enabled by default when the private backend starts. Set \`SOULWARDEN_SOCIAL_CAPTURE=0\` before starting the backend to disable it.

## Related social systems (Phases 20F-2 – 20F-6)

The remaining native social windows were wired in follow-up Phase 20F stages so none of them hang in solo or small-group play:

- [Titles](titles.md) (Phase 20F-2) — native title selection and unlock lists.
- [Achievements](achievements.md) (Phase 20F-3) — native achievement lists, tracking, clear, and unlocks.
- [Groups](groups.md) (Phase 20F-4) — solo-offline replies for native group actions.
- [Player Trade](trade.md) (Phase 20F-5) — solo-offline replies for direct player trade requests.
- [Companies](companies.md) (Phase 20F-6) — solo-offline replies for native company queries and actions.

The wire layouts were read from the client and cross-checked against BlightedEmu, \`crates/nw-messages/src/social/chat.rs\` (https://github.com/BlightedEmu/blighted-emu/blob/main/crates/nw-messages/src/social/chat.rs), which is licensed AGPL-3.0-or-later. None of its code was copied. The game client has not yet been used to verify chat with this server.
