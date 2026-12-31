# Mounts, Riding & Mount Races (Phases 5–6, 14B, 15)

Mounts unlock at **Level 20** (starting with **Moonshadow**) and scale with the **Riding** trade skill up to **rank 250**.

## Core Mount Mechanics

- **Unlocks & Selection:** Characters can unlock and switch between mounts (including **Moonshadow**, **Bloodfeast**, and **Yae Hua**) and open mount reward boxes from quests (Phase 14B).
- **Riding Skill & Speed Tiers:** Riding progresses from rank 0 to 250 (`mount_rules::kRidingCap`), granting progressive movement-speed bonuses and sprint multipliers when mounted.
- **Combat Rules:** Mounting is tracked per character (`MountRuntimeState`) with combat-lockout tracking so characters cannot remount while actively in combat.
- **Daily Vittles Feeding:** Characters can feed their mount **Vittles** (T1–T4) up to **3 times per day** for Riding XP.

## Mount Races (Phase 15)

- **Course Completion (`taskquickcourse`):** Timed mount race quests (`taskquickcourse`) are supported end-to-end, validating course checkpoints and awarding Riding XP and quest rewards on completion.
- **Riding XP Float Fix (Phase 15):** Fixed floating-point truncation in Riding XP awards so race and Vittles XP consistently advance Riding rank.

## Admin Inspection & Control

Host controls are exposed under `/admin/v1/mounts` (used by the Admin Launcher's Phase 5 & 6 tab):
- `GET /admin/v1/mounts` — returns `MountStatusSnapshot` (unlocked mounts, active mount, mounted/sprinting/in-combat flags, Riding rank/points/cap, speed bonus, daily feeds used).
- `POST /admin/v1/mounts` — unlock a mount, select active mount, summon/ride, sprint, dismount, or feed Vittles (T1–T4).
