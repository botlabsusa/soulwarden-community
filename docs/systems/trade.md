# Player-to-Player Trade (Native Solo-Offline)

Implemented in Phase 20F-5 (`server/rep/trade_messages.h/.cpp`, `RepSession::handle_trade_request`).
All six `P2PTradeComponentServerFacet` messages (`122`, `1437`, `4202`, `5263`, `495`, `4252`) are validated against the player's own entity/facet and answered with their verified client-22469132 `0x26d52a0` replies (`4253`, `688`, `3364`, `5264`, `4254`, `2179`) so no solo trade action hangs. See `native-specs/trade.md`.
