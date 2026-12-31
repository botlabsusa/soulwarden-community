# Companies / Guilds (Native Solo-Offline)

Implemented in Phase 20F-6 (`server/rep/company_messages.h/.cpp`, `RepSession::handle_company_request`).
Company directory queries (`3639` -> `3610`, `3633`/`3635`/`3638` -> `1410`) echo the client's 16-byte `requestId` with an empty list; name checks (`3632` -> `2386`) echo `requestId` + name; create (`3611` -> `3542`), invites (`3613` -> `195`), leave (`3543` -> `3600`), refresh (`5492` no-op), and management requests (`3087`) respond cleanly without hanging. See `native-specs/companies.md`.
