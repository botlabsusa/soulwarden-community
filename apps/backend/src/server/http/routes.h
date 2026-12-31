#pragma once

#include "server/http/router.h"
#include "server/http/services.h"

namespace soulwarden::backend::server::http {

/** Channel service: region list and public API endpoints. */
void register_channel_routes(Router& router);

/** Amazon Games account token service. */
void register_omni_routes(Router& router, const Services& services);

/** Javelin HTTP gateway. */
void register_gateway_routes(Router& router, const Services& services);

/**
 * The entitlement service of the Amazon Games SDK (stage 1.1b, entitlement_routes.cpp): the entitlements of the account of
 * the token (GET) and the sync (POST), from the grant policy of world/ownership.h.
 */
void register_entitlement_routes(Router& router, const Services& services);

/** Host of the remote configuration documents of the client (an S3 bucket in the original service). */
inline constexpr const char* kRemoteConfigurationHost = "ags-javelin-remote-config.s3.amazonaws.com";
/**
 * Path of the one document that the backend has: the gameplay settings of the product (the
 * Steam application of the game), for each client version.
 */
inline constexpr const char* kGameplayConfigurationPath =
    "/applications/publicGameplay/configuration-sets/ProductId/STEAM_APP_ID.1063730/versionless";
/**
 * The document. It sets registered settings of the client. The client reads the body only
 * when the reply has its length (the HTTP writer gives it): 99 bytes.
 *   - javelin.enable-client-authoritative-melee true: the client reports its melee contacts (protocol notes 2.3).
 *   - Stage DG3: javelin.enable-dungeon-group-restriction false (registered with true at 0x617DFA9): the entry screen of an
 *     expedition does not ask for MinGroupSize (3) of the mode (research dungeons.md 3.2; decision D7: one player can enter).
 */
inline constexpr const char* kMeleeReportDocument =
    R"({"javelin.enable-client-authoritative-melee":true,"javelin.enable-dungeon-group-restriction":false})";

/** Switches of the AWS routes. */
struct AwsOptions {
    /**
     * The reply to the request for the gameplay configuration document has the document. Off:
     * the reply is "no such key", as for each other document, and the client reports no melee
     * contact (backend option --no-melee-report).
     */
    bool meleeReport{true};
};

/** AWS SDK service endpoints. */
void register_aws_routes(Router& router, const AwsOptions& options);

/**
 * Development commands for the world (management routes: a request with a service host gets
 * 403). The backend program adds them only with the option --dev-commands, which needs the
 * harness gate.
 */
void register_dev_routes(Router& router, const Services& services);

class AdminAccess;

/** Names of the admin routes that the tool window calls at an interval (request_handler.h). */
inline constexpr const char* kAdminStateRoute = "admin.state";
inline constexpr const char* kAdminCatalogRoute = "admin.catalog_items";
inline constexpr const char* kAdminCreatureCatalogRoute = "admin.catalog_creatures";
inline constexpr const char* kAdminPlaceCatalogRoute = "admin.catalog_places";
inline constexpr const char* kAdminPresetCatalogRoute = "admin.catalog_presets";

/**
 * The admin interface for the tool window of the game hook (admin_routes.cpp): the state of a
 * character of the account of a token with the creatures near it, commands for it, the item
 * search, and the search of the creature kinds. The routes need
 * no harness gate. A request needs a token of `access`, which must live as long as the router.
 */
void register_admin_routes(Router& router, const Services& services, const AdminAccess& access);

/// Public guest auth (/v1/auth/...) and whitelisted Soulwarden client manifest/patcher (/v1/client/...).
void register_guest_routes(Router& router, const Services& services);

/// Phase 18C: friend-safe guest PvP endpoints (guest_pvp_routes.cpp): /v1/pvp/join, /v1/pvp/leave, /v1/pvp/status.
void register_guest_pvp_routes(Router& router, const Services& services);
/// Phase 20C: friend-safe guest Trading Post and storage routes: GET/POST /v1/market, GET/POST /v1/storage.
void register_guest_market_routes(Router& router, const Services& services);

/// Phase 19A: bug reports (bug_report_routes.cpp): POST /v1/bugreports (guest session).
void register_bug_report_guest_routes(Router& router, const Services& services);

/// Phase 19A: admin bug report routes (bug_report_routes.cpp): /admin/v1/bugreports...
void register_bug_report_admin_routes(Router& router, const Services& services, const AdminAccess& access);

/// Phase 19A: clears the bug report rate limiter (tests only).
void reset_bug_report_rate_limiter_for_tests();

} // namespace soulwarden::backend::server::http
