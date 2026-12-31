# Native achievements (Phase 20F-3)

Native in-game MetaAchievements wire support for client build 22469132.

## Messages
- `843` (`ServerRequestGetPendingMetaAchievements`, header only) -> `3802` (`ClientOnReceiveRewardPendingMetaAchievements`, header + `list<u32>`).
- `3092` (`ServerRequestMetaAchievementsSummary`, header only) -> `1679` (`ClientReceiveMetaAchievementsSummaryInformation`, header + `list<u32>` + `list<pair<u32, u32>>` + `list<u32>`).
- `3794` (`ServerRequestMetaAchievementsProgressForCategory`, header + `u32` category) -> `3800` (`ClientReceiveMetaAchievementsProgress`, header + `map<u32, u32>` + `list<u32>`).
- `3227` (`ServerRequestClearPendingMetaAchievements`, header + `bool`) -> clears the session's pending MetaAchievement list.
- `3801` (`ClientMetaAchievementsUnlocked`, header + `list<u32>`) -> pushed when an achievement is unlocked during play.

## Live-test flippable constants (`apps/backend/src/server/rep/achievement_messages.h`)
- `kAchievementIdHashLowercase` (default `true`): lower-case CRC-32 via `quest_crc`.
- `kAchievementsSummaryUnlockedInFirstList` (default `false`): selects which `list<u32>` in `1679` carries unlocked CRCs.
- `kAchievementsSummaryMinimalEmpty` (default `false`): minimal empty `1679` fallback.
- `kAchievementsProgressIncludeMapEntries` (default `true`): includes `(crc, 1)` entries in the `3800` progress map.
